#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <vector>

namespace onix360::kernel {

enum class WaitResult : std::uint8_t { Acquired, Blocked, InvalidObject };

// Deterministic guest synchronization objects. They coordinate guest thread
// IDs only; they do not create host mutexes, events, or OS scheduler threads.
class KernelSynchronization {
public:
    struct EventSnapshot {
        std::uint32_t id{};
        bool manual_reset{};
        bool signaled{};
        std::vector<std::uint32_t> waiters;
        std::vector<std::uint32_t> granted_waiters;
    };
    struct SemaphoreSnapshot {
        std::uint32_t id{};
        std::uint32_t count{};
        std::uint32_t maximum_count{};
        std::vector<std::uint32_t> waiters;
        std::vector<std::uint32_t> granted_waiters;
    };
    struct Snapshot {
        std::uint32_t next_id{1};
        std::vector<EventSnapshot> events;
        std::vector<SemaphoreSnapshot> semaphores;
    };

    [[nodiscard]] Snapshot capture_snapshot() const {
        Snapshot snapshot;
        snapshot.next_id = next_id_;
        for (const auto& [id, event] : events_)
            snapshot.events.push_back({id, event.manual_reset, event.signaled,
                std::vector<std::uint32_t>(event.waiters.begin(), event.waiters.end()),
                std::vector<std::uint32_t>(event.granted_waiters.begin(),
                    event.granted_waiters.end())});
        for (const auto& [id, semaphore] : semaphores_)
            snapshot.semaphores.push_back({id, semaphore.count,
                semaphore.maximum_count,
                std::vector<std::uint32_t>(semaphore.waiters.begin(), semaphore.waiters.end()),
                std::vector<std::uint32_t>(semaphore.granted_waiters.begin(),
                    semaphore.granted_waiters.end())});
        return snapshot;
    }

    // Restores both object types atomically after validating IDs, counters,
    // and waiter uniqueness. Cross-check waiter IDs against the scheduler
    // when restoring the enclosing kernel snapshot.
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (snapshot.next_id == 0) return false;
        std::map<std::uint32_t, Event> restored_events;
        std::map<std::uint32_t, Semaphore> restored_semaphores;
        std::uint32_t max_id = 0;
        for (const auto& item : snapshot.events) {
            if (item.id == 0 || item.id >= snapshot.next_id ||
                restored_semaphores.contains(item.id)) return false;
            std::map<std::uint32_t, bool> seen;
            Event event{item.manual_reset, item.signaled, {}, {}};
            for (const auto waiter : item.waiters) {
                if (waiter == 0 || !seen.emplace(waiter, true).second) return false;
                event.waiters.push_back(waiter);
            }
            for (const auto granted : item.granted_waiters) {
                if (granted == 0 || !seen.emplace(granted, true).second) return false;
                event.granted_waiters.push_back(granted);
            }
            // A signaled event cannot retain queued waiters: manual-reset
            // signaling releases the entire queue, while auto-reset signaling
            // either grants one waiter or stores the signal for a future wait.
            if ((item.manual_reset && !event.granted_waiters.empty()) ||
                (event.signaled && !event.waiters.empty())) return false;
            if (!restored_events.emplace(item.id, std::move(event)).second) return false;
            if (item.id > max_id) max_id = item.id;
        }
        for (const auto& item : snapshot.semaphores) {
            if (item.id == 0 || item.id >= snapshot.next_id ||
                item.maximum_count == 0 || item.count > item.maximum_count ||
                restored_events.contains(item.id)) return false;
            std::map<std::uint32_t, bool> seen;
            Semaphore semaphore{item.count, item.maximum_count, {}, {}};
            for (const auto waiter : item.waiters) {
                if (waiter == 0 || !seen.emplace(waiter, true).second) return false;
                semaphore.waiters.push_back(waiter);
            }
            for (const auto granted : item.granted_waiters) {
                if (granted == 0 || !seen.emplace(granted, true).second) return false;
                semaphore.granted_waiters.push_back(granted);
            }
            const auto outstanding = static_cast<std::uint64_t>(item.count) +
                static_cast<std::uint64_t>(item.granted_waiters.size());
            // Positive available count and queued waiters cannot coexist:
            // wait_semaphore consumes the count before it queues a thread.
            if (outstanding > item.maximum_count ||
                (item.count != 0 && !item.waiters.empty())) return false;
            if (!restored_semaphores.emplace(item.id, std::move(semaphore)).second)
                return false;
            if (item.id > max_id) max_id = item.id;
        }
        if (max_id >= snapshot.next_id) return false;
        next_id_ = snapshot.next_id;
        events_.swap(restored_events);
        semaphores_.swap(restored_semaphores);
        return true;
    }
    [[nodiscard]] std::optional<std::uint32_t> create_event(
        bool manual_reset, bool initially_signaled = false) {
        if (next_id_ == 0xFFFFFFFFU) return std::nullopt;
        const auto id = next_id_++;
        events_.emplace(id, Event{manual_reset, initially_signaled, {}, {}});
        return id;
    }

    [[nodiscard]] std::optional<std::uint32_t> create_semaphore(
        std::uint32_t initial_count, std::uint32_t maximum_count) {
        if (maximum_count == 0 || initial_count > maximum_count ||
            next_id_ == 0xFFFFFFFFU) return std::nullopt;
        const auto id = next_id_++;
        semaphores_.emplace(id, Semaphore{initial_count, maximum_count, {}, {}});
        return id;
    }

    [[nodiscard]] WaitResult wait_event(std::uint32_t id, std::uint32_t thread_id) {
        auto it = events_.find(id);
        if (it == events_.end() || thread_id == 0) return WaitResult::InvalidObject;
        auto& event = it->second;
        const auto granted = std::find(event.granted_waiters.begin(),
            event.granted_waiters.end(), thread_id);
        if (granted != event.granted_waiters.end()) {
            event.granted_waiters.erase(granted);
            return WaitResult::Acquired;
        }
        if (event.signaled) {
            if (!event.manual_reset) event.signaled = false;
            return WaitResult::Acquired;
        }
        if (std::find(event.waiters.begin(), event.waiters.end(), thread_id) ==
            event.waiters.end()) event.waiters.push_back(thread_id);
        return WaitResult::Blocked;
    }

    [[nodiscard]] std::vector<std::uint32_t> set_event(std::uint32_t id) {
        std::vector<std::uint32_t> released;
        auto it = events_.find(id);
        if (it == events_.end()) return released;
        auto& event = it->second;
        if (event.manual_reset) {
            event.signaled = true;
            released.assign(event.waiters.begin(), event.waiters.end());
            event.waiters.clear();
        } else if (!event.waiters.empty()) {
            const auto waiter = event.waiters.front();
            event.waiters.pop_front();
            event.granted_waiters.push_back(waiter);
            released.push_back(waiter);
            event.signaled = false;
        } else {
            event.signaled = true;
        }
        return released;
    }

    [[nodiscard]] bool has_event(std::uint32_t id) const noexcept {
        return events_.contains(id);
    }

    [[nodiscard]] bool has_semaphore(std::uint32_t id) const noexcept {
        return semaphores_.contains(id);
    }

    [[nodiscard]] std::optional<bool> event_signaled(std::uint32_t id) const noexcept {
        const auto it = events_.find(id);
        if (it == events_.end()) return std::nullopt;
        return it->second.signaled;
    }

    [[nodiscard]] std::optional<std::size_t> event_waiter_count(
        std::uint32_t id) const noexcept {
        const auto it = events_.find(id);
        if (it == events_.end()) return std::nullopt;
        return it->second.waiters.size();
    }

    [[nodiscard]] std::optional<std::size_t> semaphore_waiter_count(
        std::uint32_t id) const noexcept {
        const auto it = semaphores_.find(id);
        if (it == semaphores_.end()) return std::nullopt;
        return it->second.waiters.size();
    }
    [[nodiscard]] std::optional<std::vector<std::uint32_t>> event_waiters(
        std::uint32_t id) const {
        const auto it = events_.find(id);
        if (it == events_.end()) return std::nullopt;
        return std::vector<std::uint32_t>(it->second.waiters.begin(),
            it->second.waiters.end());
    }

    [[nodiscard]] std::optional<std::vector<std::uint32_t>> semaphore_waiters(
        std::uint32_t id) const {
        const auto it = semaphores_.find(id);
        if (it == semaphores_.end()) return std::nullopt;
        return std::vector<std::uint32_t>(it->second.waiters.begin(),
            it->second.waiters.end());
    }

    [[nodiscard]] bool close_event(std::uint32_t id) noexcept {
        const auto it = events_.find(id);
        if (it == events_.end() || !it->second.waiters.empty() ||
            !it->second.granted_waiters.empty()) return false;
        events_.erase(it);
        return true;
    }

    [[nodiscard]] bool close_semaphore(std::uint32_t id) noexcept {
        const auto it = semaphores_.find(id);
        if (it == semaphores_.end() || !it->second.waiters.empty() ||
            !it->second.granted_waiters.empty()) return false;
        semaphores_.erase(it);
        return true;
    }

    [[nodiscard]] bool reset_event(std::uint32_t id) noexcept {
        auto it = events_.find(id);
        if (it == events_.end()) return false;
        it->second.signaled = false;
        return true;
    }

    [[nodiscard]] WaitResult wait_semaphore(std::uint32_t id, std::uint32_t thread_id) {
        auto it = semaphores_.find(id);
        if (it == semaphores_.end() || thread_id == 0) return WaitResult::InvalidObject;
        auto& semaphore = it->second;
        const auto granted = std::find(semaphore.granted_waiters.begin(),
            semaphore.granted_waiters.end(), thread_id);
        if (granted != semaphore.granted_waiters.end()) {
            semaphore.granted_waiters.erase(granted);
            return WaitResult::Acquired;
        }
        if (semaphore.count != 0) {
            --semaphore.count;
            return WaitResult::Acquired;
        }
        if (std::find(semaphore.waiters.begin(), semaphore.waiters.end(), thread_id) ==
            semaphore.waiters.end()) semaphore.waiters.push_back(thread_id);
        return WaitResult::Blocked;
    }

    [[nodiscard]] std::optional<std::vector<std::uint32_t>> release_semaphore(
        std::uint32_t id, std::uint32_t release_count = 1) {
        auto it = semaphores_.find(id);
        if (it == semaphores_.end() || release_count == 0) return std::nullopt;
        auto& semaphore = it->second;
        const auto outstanding = static_cast<std::uint64_t>(semaphore.count) +
            static_cast<std::uint64_t>(semaphore.granted_waiters.size());
        if (outstanding > semaphore.maximum_count ||
            release_count > semaphore.maximum_count - outstanding)
            return std::nullopt;
        std::vector<std::uint32_t> released;
        for (std::uint32_t n = 0; n < release_count; ++n) {
            if (!semaphore.waiters.empty()) {
                const auto waiter = semaphore.waiters.front();
                semaphore.waiters.pop_front();
                semaphore.granted_waiters.push_back(waiter);
                released.push_back(waiter);
            } else {
                ++semaphore.count;
            }
        }
        return released;
    }

    void cancel_thread(std::uint32_t thread_id) noexcept {
        for (auto& [id, event] : events_) {
            (void)id;
            event.waiters.erase(std::remove(event.waiters.begin(), event.waiters.end(), thread_id),
                                event.waiters.end());
            event.granted_waiters.erase(
                std::remove(event.granted_waiters.begin(), event.granted_waiters.end(), thread_id),
                event.granted_waiters.end());
        }
        for (auto& [id, semaphore] : semaphores_) {
            (void)id;
            semaphore.waiters.erase(
                std::remove(semaphore.waiters.begin(), semaphore.waiters.end(), thread_id),
                semaphore.waiters.end());
            semaphore.granted_waiters.erase(
                std::remove(semaphore.granted_waiters.begin(),
                    semaphore.granted_waiters.end(), thread_id),
                semaphore.granted_waiters.end());
        }
    }

    [[nodiscard]] std::optional<std::uint32_t> semaphore_count(std::uint32_t id) const noexcept {
        const auto it = semaphores_.find(id);
        if (it == semaphores_.end()) return std::nullopt;
        return it->second.count;
    }

private:
    struct Event {
        bool manual_reset{};
        bool signaled{};
        std::deque<std::uint32_t> waiters;
        std::deque<std::uint32_t> granted_waiters;
    };
    struct Semaphore {
        std::uint32_t count{};
        std::uint32_t maximum_count{};
        std::deque<std::uint32_t> waiters;
        std::deque<std::uint32_t> granted_waiters;
    };
    std::uint32_t next_id_{1};
    std::map<std::uint32_t, Event> events_;
    std::map<std::uint32_t, Semaphore> semaphores_;
};

} // namespace onix360::kernel
