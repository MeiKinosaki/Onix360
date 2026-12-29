#pragma once

#include "onix360/cpu/xenon_state.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <algorithm>
#include <limits>
#include <iterator>
#include <map>
#include <optional>
#include <vector>

namespace onix360::kernel {

enum class ThreadStatus : std::uint8_t { Ready, Running, Blocked, Suspended, Terminated };

struct KernelThread {
    std::uint32_t id{};
    std::uint8_t priority{};
    ThreadStatus status{ThreadStatus::Ready};
    cpu::XenonThreadState context{};
};

// Deterministic priority-based cooperative scheduler. Equal-priority threads
// retain FIFO order. Contexts are guest CPU states; this class does not create
// host threads or claim preemptive Xbox scheduling.
class KernelThreadScheduler {
public:
    // Save-state input must not be able to restore an effectively unbounded
    // host-side thread table. The normal runtime default remains 256 threads.
    static constexpr std::size_t maximum_capacity = 4096U;
    struct Snapshot {
        std::size_t capacity{};
        std::uint32_t next_id{1};
        std::vector<KernelThread> threads;
        std::vector<std::uint32_t> ready_order;
        std::vector<std::pair<std::uint64_t, std::uint32_t>> timed_waiters;
        std::uint64_t virtual_time_100ns{};
        std::uint64_t cycle_remainder{};
        std::optional<std::uint32_t> current;
    };

    explicit KernelThreadScheduler(std::size_t capacity = 256) noexcept
        : capacity_((std::min)(capacity, maximum_capacity)) {}

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    [[nodiscard]] Snapshot capture_snapshot() const {
        Snapshot snapshot;
        snapshot.capacity = capacity_;
        snapshot.next_id = next_id_;
        snapshot.threads.reserve(threads_.size());
        for (const auto& [id, thread] : threads_) {
            (void)id;
            snapshot.threads.push_back(thread);
        }
        snapshot.ready_order.assign(ready_.begin(), ready_.end());
        snapshot.timed_waiters.reserve(timed_waiters_.size());
        for (const auto& [deadline, id] : timed_waiters_)
            snapshot.timed_waiters.emplace_back(deadline, id);
        snapshot.virtual_time_100ns = virtual_time_100ns_;
        snapshot.cycle_remainder = cycle_remainder_;
        snapshot.current = current_;
        return snapshot;
    }

    // Validate the complete scheduler graph before replacing live state.
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (snapshot.next_id == 0 || snapshot.capacity > maximum_capacity ||
            snapshot.cycle_remainder >= 320U ||
            snapshot.threads.size() > snapshot.capacity ||
            snapshot.ready_order.size() > snapshot.threads.size())
            return false;

        std::map<std::uint32_t, KernelThread> restored_threads;
        std::size_t running_count = 0;
        for (const auto& thread : snapshot.threads) {
            if (thread.id == 0 || thread.id >= snapshot.next_id ||
                static_cast<std::uint8_t>(thread.status) >
                    static_cast<std::uint8_t>(ThreadStatus::Terminated) ||
                !restored_threads.emplace(thread.id, thread).second)
                return false;
            if (thread.status == ThreadStatus::Running) ++running_count;
        }

        std::deque<std::uint32_t> restored_ready;
        std::map<std::uint32_t, bool> seen_ready;
        for (const auto id : snapshot.ready_order) {
            const auto it = restored_threads.find(id);
            if (it == restored_threads.end() ||
                it->second.status != ThreadStatus::Ready ||
                !seen_ready.emplace(id, true).second)
                return false;
            restored_ready.push_back(id);
        }
        for (const auto& [id, thread] : restored_threads) {
            if ((thread.status == ThreadStatus::Ready) != seen_ready.contains(id))
                return false;
        }

        if (snapshot.current) {
            const auto it = restored_threads.find(*snapshot.current);
            if (it == restored_threads.end() ||
                it->second.status != ThreadStatus::Running || running_count != 1)
                return false;
        } else if (running_count != 0) {
            return false;
        }

        std::multimap<std::uint64_t, std::uint32_t> restored_timers;
        std::map<std::uint32_t, bool> timed_ids;
        for (const auto& [deadline, id] : snapshot.timed_waiters) {
            const auto thread = restored_threads.find(id);
            if (deadline == 0 || thread == restored_threads.end() ||
                thread->second.status != ThreadStatus::Blocked ||
                !timed_ids.emplace(id, true).second) return false;
            restored_timers.emplace(deadline, id);
        }
        capacity_ = snapshot.capacity;
        next_id_ = snapshot.next_id;
        threads_.swap(restored_threads);
        ready_.swap(restored_ready);
        timed_waiters_.swap(restored_timers);
        virtual_time_100ns_ = snapshot.virtual_time_100ns;
        cycle_remainder_ = snapshot.cycle_remainder;
        current_ = snapshot.current;
        return true;
    }

    // Adopt the machine's boot/current context into the cooperative
    // scheduler so creating a child thread never loses the caller context.
    [[nodiscard]] std::optional<std::uint32_t> adopt_current(
        const cpu::XenonThreadState& live_context, std::uint8_t priority = 16) {
        if (current_ || threads_.size() >= capacity_ ||
            next_id_ == std::numeric_limits<std::uint32_t>::max())
            return std::nullopt;
        const auto id = next_id_++;
        KernelThread thread{};
        thread.id = id;
        thread.priority = priority;
        thread.status = ThreadStatus::Running;
        thread.context = live_context;
        try {
            if (!threads_.emplace(id, thread).second) return std::nullopt;
        } catch (...) {
            return std::nullopt;
        }
        current_ = id;
        return id;
    }

    [[nodiscard]] std::optional<std::uint32_t> create(
        const cpu::XenonThreadState& initial, std::uint8_t priority = 16) {
        if (threads_.size() >= capacity_ ||
            next_id_ == std::numeric_limits<std::uint32_t>::max())
            return std::nullopt;
        const auto id = next_id_++;
        KernelThread thread{};
        thread.id = id;
        thread.priority = priority;
        thread.status = ThreadStatus::Ready;
        thread.context = initial;
        try {
            if (!threads_.emplace(id, thread).second) return std::nullopt;
            try {
                ready_.push_back(id);
            } catch (...) {
                threads_.erase(id);
                return std::nullopt;
            }
        } catch (...) {
            return std::nullopt;
        }
        return id;
    }

    [[nodiscard]] bool yield(cpu::XenonThreadState& live_context) noexcept {
        if (current_) {
            auto it = threads_.find(*current_);
            if (it == threads_.end() || it->second.status != ThreadStatus::Running)
                return false;
            try {
                ready_.push_back(it->first);
            } catch (...) {
                return false;
            }
            it->second.context = live_context;
            it->second.status = ThreadStatus::Ready;
            current_.reset();
        }
        return schedule(live_context);
    }

    [[nodiscard]] bool schedule(cpu::XenonThreadState& live_context) noexcept {
        if (current_) return false;
        while (!ready_.empty()) {
            auto selected = ready_.end();
            std::uint8_t best_priority = 0;
            for (auto it = ready_.begin(); it != ready_.end(); ++it) {
                const auto thread = threads_.find(*it);
                if (thread == threads_.end() ||
                    thread->second.status != ThreadStatus::Ready) continue;
                if (selected == ready_.end() ||
                    thread->second.priority > best_priority) {
                    selected = it;
                    best_priority = thread->second.priority;
                }
            }
            if (selected == ready_.end()) {
                ready_.clear();
                return false;
            }
            const auto id = *selected;
            ready_.erase(selected);
            auto thread = threads_.find(id);
            thread->second.status = ThreadStatus::Running;
            current_ = id;
            live_context = thread->second.context;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool block_current(cpu::XenonThreadState& live_context) noexcept {
        if (!current_) return false;
        auto it = threads_.find(*current_);
        if (it == threads_.end() || it->second.status != ThreadStatus::Running)
            return false;
        it->second.context = live_context;
        it->second.status = ThreadStatus::Blocked;
        current_.reset();
        (void)schedule(live_context);
        return true;
    }

    [[nodiscard]] bool unblock(std::uint32_t id) noexcept {
        auto it = threads_.find(id);
        if (it == threads_.end() || it->second.status != ThreadStatus::Blocked)
            return false;
        try {
            ready_.push_back(id);
        } catch (...) {
            return false;
        }
        // A synchronization wake-up wins over a pending timeout. Remove the
        // timer only after queue insertion succeeds, preserving failure atomicity.
        (void)cancel_timer(id);
        it->second.status = ThreadStatus::Ready;
        return true;
    }

    [[nodiscard]] std::vector<std::uint32_t> expire_timers(
        std::uint64_t now_100ns) noexcept {
        std::vector<std::uint32_t> expired;
        auto end = timed_waiters_.upper_bound(now_100ns);
        // Reserve the notification list before mutating scheduler state. If
        // allocation fails, leave every due timer and blocked thread intact
        // so the next scheduler pass can retry without a half-woken thread.
        const auto due_count = static_cast<std::size_t>(
            std::distance(timed_waiters_.begin(), end));
        try {
            expired.reserve(due_count);
        } catch (...) {
            return expired;
        }
        for (auto it = timed_waiters_.begin(); it != end; ) {
            const auto id = it->second;
            const auto thread = threads_.find(id);
            if (thread != threads_.end() && thread->second.status == ThreadStatus::Blocked) {
                try {
                    ready_.push_back(id);
                } catch (...) {
                    break;
                }
                thread->second.status = ThreadStatus::Ready;
                thread->second.context.gpr[3] = 0x00000102U; // STATUS_TIMEOUT
                expired.push_back(id); // Capacity was reserved above.
            }
            it = timed_waiters_.erase(it);
        }
        return expired;
    }

    [[nodiscard]] std::optional<std::uint64_t> next_timer_deadline() const noexcept {
        if (timed_waiters_.empty()) return std::nullopt;
        return timed_waiters_.begin()->first;
    }

    // One Xenon guest instruction advances the deterministic virtual clock by
    // one cycle-equivalent. At 3.2 GHz, 320 such ticks equal one 100 ns unit.
    [[nodiscard]] std::vector<std::uint32_t> advance_guest_instructions(
        std::uint64_t instructions) noexcept {
        constexpr std::uint64_t ticks_per_100ns = 320U;
        if (instructions > std::numeric_limits<std::uint64_t>::max() - cycle_remainder_)
            instructions = std::numeric_limits<std::uint64_t>::max() - cycle_remainder_;
        const auto accumulated = cycle_remainder_ + instructions;
        const auto elapsed = accumulated / ticks_per_100ns;
        cycle_remainder_ = accumulated % ticks_per_100ns;
        if (elapsed > std::numeric_limits<std::uint64_t>::max() - virtual_time_100ns_)
            virtual_time_100ns_ = std::numeric_limits<std::uint64_t>::max();
        else
            virtual_time_100ns_ += elapsed;
        return expire_timers(virtual_time_100ns_);
    }

    [[nodiscard]] std::uint64_t virtual_time_100ns() const noexcept {
        return virtual_time_100ns_;
    }

    [[nodiscard]] std::vector<std::uint32_t> advance_idle_to_next_deadline() noexcept {
        if (timed_waiters_.empty()) return {};
        virtual_time_100ns_ = std::max(virtual_time_100ns_, timed_waiters_.begin()->first);
        cycle_remainder_ = 0;
        return expire_timers(virtual_time_100ns_);
    }

    // NT relative intervals are negative 100 ns durations. Absolute
    // intervals are positive system-time deadlines. This emulator currently
    // uses a deterministic virtual system-time epoch (zero at session start);
    // it does not claim wall-clock/Xenon RTC synchronization.
    [[nodiscard]] std::optional<std::uint64_t> relative_deadline(
        std::int64_t relative_100ns) const noexcept {
        if (relative_100ns >= 0) return std::nullopt;
        const auto duration = static_cast<std::uint64_t>(-(relative_100ns + 1)) + 1U;
        if (duration > std::numeric_limits<std::uint64_t>::max() - virtual_time_100ns_)
            return std::nullopt;
        return virtual_time_100ns_ + duration;
    }

    [[nodiscard]] std::optional<std::uint64_t> absolute_deadline(
        std::int64_t absolute_100ns) const noexcept {
        if (absolute_100ns <= 0) return std::nullopt;
        const auto deadline = static_cast<std::uint64_t>(absolute_100ns);
        return deadline <= virtual_time_100ns_ ? virtual_time_100ns_ : deadline;
    }

    [[nodiscard]] bool wake_timed_or_blocked(std::uint32_t id,
                                              std::uint64_t status) noexcept {
        const auto thread = threads_.find(id);
        if (thread == threads_.end() || thread->second.status != ThreadStatus::Blocked)
            return false;
        // Let unblock() publish the ready-queue entry before it cancels the
        // timer or changes the thread state. If queue allocation fails, the
        // original timeout and blocked state must remain available for retry.
        if (!unblock(id)) return false;
        thread->second.context.gpr[3] = status;
        return true;
    }

    [[nodiscard]] bool block_current_until(
        cpu::XenonThreadState& live_context, std::uint64_t deadline_100ns,
        std::uint64_t timeout_status = 0x00000102U) noexcept {
        if (deadline_100ns == 0 || !current_) return false;
        const auto id = *current_;
        auto it = threads_.find(id);
        if (it == threads_.end() || it->second.status != ThreadStatus::Running)
            return false;
        it->second.context = live_context;
        it->second.context.gpr[3] = timeout_status;
        it->second.status = ThreadStatus::Blocked;
        current_.reset();
        try {
            timed_waiters_.emplace(deadline_100ns, id);
        } catch (...) {
            it->second.status = ThreadStatus::Running;
            current_ = id;
            return false;
        }
        (void)schedule(live_context);
        return true;
    }

    // Suspend a runnable thread without destroying its architectural context.
    // Suspending the current thread performs an immediate cooperative handoff.
    [[nodiscard]] bool suspend(std::uint32_t id,
                               cpu::XenonThreadState& live_context) noexcept {
        auto it = threads_.find(id);
        if (it == threads_.end() ||
            (it->second.status != ThreadStatus::Ready &&
             it->second.status != ThreadStatus::Running))
            return false;
        if (current_ && *current_ == id) {
            it->second.context = live_context;
            it->second.status = ThreadStatus::Suspended;
            current_.reset();
            (void)schedule(live_context);
            return true;
        }
        const auto queued = std::find(ready_.begin(), ready_.end(), id);
        if (queued == ready_.end()) return false;
        ready_.erase(queued);
        it->second.status = ThreadStatus::Suspended;
        return true;
    }

    // Resume is intentionally valid only for Suspended threads. Blocked
    // threads must be released by the synchronization object they await.
    [[nodiscard]] bool resume(std::uint32_t id) noexcept {
        auto it = threads_.find(id);
        if (it == threads_.end() || it->second.status != ThreadStatus::Suspended)
            return false;
        try {
            ready_.push_back(id);
        } catch (...) {
            return false;
        }
        it->second.status = ThreadStatus::Ready;
        return true;
    }

    [[nodiscard]] bool set_priority(std::uint32_t id,
                                    std::uint8_t priority) noexcept {
        auto it = threads_.find(id);
        if (it == threads_.end() || it->second.status == ThreadStatus::Terminated)
            return false;
        it->second.priority = priority;
        return true;
    }

    // Roll back a newly-created thread before it becomes runnable. This is
    // used when a kernel API cannot publish its output handle/ID to guest RAM.
    [[nodiscard]] bool discard_ready_thread(std::uint32_t id) noexcept {
        const auto thread = threads_.find(id);
        if (thread == threads_.end() || thread->second.status != ThreadStatus::Ready)
            return false;
        const auto queued = std::find(ready_.begin(), ready_.end(), id);
        if (queued == ready_.end()) return false;
        ready_.erase(queued);
        threads_.erase(thread);
        return true;
    }

    [[nodiscard]] bool terminate_current(cpu::XenonThreadState& live_context) noexcept {
        (void)live_context;
        if (!current_) return false;
        auto it = threads_.find(*current_);
        if (it == threads_.end() || it->second.status != ThreadStatus::Running)
            return false;
        it->second.status = ThreadStatus::Terminated;
        current_.reset();
        (void)schedule(live_context);
        return true;
    }

    [[nodiscard]] const KernelThread* find(std::uint32_t id) const noexcept {
        const auto it = threads_.find(id);
        return it == threads_.end() ? nullptr : &it->second;
    }
    [[nodiscard]] bool set_saved_return(std::uint32_t id,
                                        std::uint64_t value) noexcept {
        const auto it = threads_.find(id);
        if (it == threads_.end() || it->second.status == ThreadStatus::Terminated)
            return false;
        it->second.context.gpr[3] = value;
        return true;
    }
    [[nodiscard]] bool cancel_timer(std::uint32_t id) noexcept {
        for (auto it = timed_waiters_.begin(); it != timed_waiters_.end(); ++it) {
            if (it->second == id) {
                timed_waiters_.erase(it);
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] std::optional<std::uint32_t> current_id() const noexcept {
        return current_;
    }
    [[nodiscard]] std::size_t thread_count() const noexcept { return threads_.size(); }
    [[nodiscard]] std::size_t ready_count() const noexcept { return ready_.size(); }

private:
    std::size_t capacity_{};
    std::uint32_t next_id_{1};
    std::map<std::uint32_t, KernelThread> threads_;
    std::deque<std::uint32_t> ready_;
    std::multimap<std::uint64_t, std::uint32_t> timed_waiters_;
    std::uint64_t virtual_time_100ns_{};
    std::uint64_t cycle_remainder_{};
    std::optional<std::uint32_t> current_;
};

} // namespace onix360::kernel
