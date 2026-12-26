#pragma once
#include "onix360/cpu/xenon_state.hpp"
#include "onix360/kernel/xex_import_resolver.hpp"
#include "onix360/kernel/kernel_heap.hpp"
#include "onix360/kernel/kernel_thread_scheduler.hpp"
#include "onix360/kernel/kernel_synchronization.hpp"
#include "onix360/storage/guest_file_system.hpp"
#include "onix360/kernel/xbox360_export_metadata.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <new>
#include <stdexcept>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>
#include <string>

namespace onix360::kernel {

// Small host-backed system-call table and guest-visible PowerPC SC stubs.
// This is a development bridge, not a complete xboxkrnl/xam implementation.
class KernelRuntime {
public:
    using Handler = void (*)(cpu::XenonThreadState&) noexcept;
    using ContextHandler = void (*)(cpu::XenonThreadState&, void*) noexcept;

    [[nodiscard]] bool register_service(std::uint16_t id, Handler handler) {
        return handler && services_.emplace(id, handler).second;
    }
    [[nodiscard]] bool register_context_service(std::uint16_t id, ContextHandler handler,
                                                void* context) {
        return handler && context && context_services_.emplace(
            id, ContextService{handler, context}).second;
    }
    [[nodiscard]] bool dispatch(cpu::XenonThreadState& state) const noexcept {
        const auto id = static_cast<std::uint16_t>(state.gpr[0] & 0xFFFFU);
        return dispatch_service(id, state);
    }

    // Cooperative guest-thread lifecycle; scheduling occurs at explicit
    // guest yield/block/termination boundaries, never on arbitrary host timing.
    [[nodiscard]] bool set_default_guest_stack_size(std::uint32_t bytes) noexcept {
        constexpr std::uint32_t minimum = 16U * 1024U;
        constexpr std::uint32_t maximum = 16U * 1024U * 1024U;
        if (bytes < minimum || bytes > maximum) return false;
        default_guest_stack_size_ = bytes;
        return true;
    }
    [[nodiscard]] std::uint32_t default_guest_stack_size() const noexcept {
        return default_guest_stack_size_;
    }
    [[nodiscard]] std::optional<std::uint32_t> create_guest_thread(
        const cpu::XenonThreadState& initial, std::uint8_t priority = 16) {
        return threads_.create(initial, priority);
    }
    [[nodiscard]] std::optional<std::uint32_t> adopt_current_guest_thread(
        const cpu::XenonThreadState& live, std::uint8_t priority = 16) {
        return threads_.adopt_current(live, priority);
    }

    // Adopt the XEX boot context only after installing a real guest stack.
    // The stack is owned by the same heap/map registry as ExCreateThread
    // stacks, so normal thread termination releases it through the same path.
    [[nodiscard]] bool adopt_current_guest_thread_with_stack(
        const cpu::XenonThreadState& live, std::uint32_t stack_size,
        std::uint32_t virtual_base, std::uint32_t return_address = 0,
        std::uint8_t priority = 16) {
        if (!thread_heap_ || !thread_ram_ || !thread_address_space_ ||
            !thread_heap_->valid() || threads_.current_id() ||
            stack_size < 16U * 1024U ||
            (stack_size % memory::PhysicalMemory::page_size) != 0U ||
            (virtual_base % memory::PhysicalMemory::page_size) != 0U ||
            virtual_base >= 0x7F000000U ||
            stack_size > 0x7F000000U - virtual_base)
            return false;

        const std::uint32_t alignment =
            (stack_size & 0xF000U) != 0U
                ? static_cast<std::uint32_t>(memory::PhysicalMemory::page_size)
                : 64U * 1024U;
        const auto physical_base = thread_heap_->allocate(stack_size, alignment);
        if (!physical_base) return false;

        std::vector<memory::AddressSpace::PageMapping> mappings;
        try {
            mappings.reserve(stack_size / memory::PhysicalMemory::page_size);
            for (std::uint32_t offset = 0; offset < stack_size;
                 offset += static_cast<std::uint32_t>(memory::PhysicalMemory::page_size))
                mappings.push_back({static_cast<std::uint64_t>(virtual_base) + offset,
                    static_cast<std::uint64_t>(*physical_base) + offset, 3U});
        } catch (...) {
            (void)thread_heap_->release(*physical_base);
            return false;
        }
        if (thread_address_space_->map_pages(mappings) != memory::MemoryResult::Ok) {
            (void)thread_heap_->release(*physical_base);
            return false;
        }

        auto initial = live;
        initial.gpr[1] = (static_cast<std::uint64_t>(virtual_base) +
            stack_size - 16U) & ~std::uint64_t{15U};
        // A retail XEX entry is the start routine of the boot thread. If it
        // returns, control must reach the same guest-side thread-exit thunk
        // used by ExCreateThread rather than branching to address zero.
        initial.lr = return_address;
        const auto thread_id = threads_.adopt_current(initial, priority);
        if (!thread_id) {
            (void)thread_heap_->release_mapped_pages(
                *thread_address_space_, virtual_base, *physical_base, stack_size);
            return false;
        }
        bool registered = false;
        try {
            registered = guest_thread_stacks_.emplace(*thread_id,
                GuestThreadStack{*physical_base, virtual_base, stack_size}).second;
        } catch (...) {
            registered = false;
        }
        if (!registered) {
            (void)threads_.terminate_current(initial);
            (void)thread_heap_->release_mapped_pages(
                *thread_address_space_, virtual_base, *physical_base, stack_size);
            return false;
        }
        return true;
    }
    [[nodiscard]] bool schedule_guest_thread(cpu::XenonThreadState& live) noexcept {
        return threads_.schedule(live);
    }
    [[nodiscard]] bool yield_guest_thread(cpu::XenonThreadState& live) noexcept {
        return threads_.yield(live);
    }
    [[nodiscard]] bool block_guest_thread(cpu::XenonThreadState& live) noexcept {
        return threads_.block_current(live);
    }
    [[nodiscard]] bool unblock_guest_thread(std::uint32_t id) noexcept {
        return threads_.unblock(id);
    }
    [[nodiscard]] bool suspend_guest_thread(
        std::uint32_t id, cpu::XenonThreadState& live) noexcept {
        return threads_.suspend(id, live);
    }
    [[nodiscard]] bool resume_guest_thread(std::uint32_t id) noexcept {
        return threads_.resume(id);
    }
    [[nodiscard]] bool set_guest_thread_priority(
        std::uint32_t id, std::uint8_t priority) noexcept {
        return threads_.set_priority(id, priority);
    }
    [[nodiscard]] bool terminate_guest_thread(cpu::XenonThreadState& live) noexcept {
        const auto current = threads_.current_id();
        if (!current || !release_owned_critical_sections(*current)) return false;
        synchronization_.cancel_thread(*current);
        if (!threads_.terminate_current(live)) return false;
        const auto stack = guest_thread_stacks_.find(*current);
        if (stack != guest_thread_stacks_.end()) {
            if (thread_heap_ && thread_address_space_)
                (void)thread_heap_->release_mapped_pages(*thread_address_space_,
                    stack->second.virtual_base, stack->second.physical_base,
                    stack->second.size);
            guest_thread_stacks_.erase(stack);
        }
        return true;
    }
    struct PoolTagStatistics {
        std::uint32_t tag{};
        std::size_t live_allocations{};
        std::uint64_t live_bytes{};
    };
    [[nodiscard]] PoolTagStatistics pool_tag_statistics(std::uint32_t tag) const noexcept {
        PoolTagStatistics stats{};
        stats.tag = tag;
        for (const auto& [address, allocation] : tagged_allocations_) {
            (void)address;
            if (allocation.second == tag) {
                ++stats.live_allocations;
                stats.live_bytes += allocation.first;
            }
        }
        return stats;
    }

    [[nodiscard]] const KernelThreadScheduler& thread_scheduler() const noexcept {
        return threads_;
    }

    struct GuestApc {
        std::uint32_t routine{};
        std::uint32_t normal_context{};
        std::uint32_t system_argument1{};
        std::uint32_t system_argument2{};
    };
    static constexpr std::uint32_t kStatusUserApc = 0x000000C0U;
    static constexpr std::uint64_t kApcReturnSentinel = 0xFFFFFFFCULL;

    // Queue a normal APC for a guest thread. Delivery is deferred to an
    // alertable wait or the next safe guest-dispatch boundary.
    [[nodiscard]] bool queue_guest_apc(std::uint32_t thread_id, GuestApc apc) {
        const auto* thread = threads_.find(thread_id);
        if (!thread || thread->status == ThreadStatus::Terminated ||
            apc.routine == 0U || (apc.routine & 3U) != 0U) return false;
        try { pending_apcs_[thread_id].push_back(apc); }
        catch (...) { return false; }
        if (alertable_apc_waiters_.contains(thread_id) &&
            thread->status == ThreadStatus::Blocked) {
            synchronization_.cancel_thread(thread_id);
            (void)threads_.wake_timed_or_blocked(thread_id, kStatusUserApc);
        }
        return true;
    }

    [[nodiscard]] bool dispatch_pending_guest_apc(cpu::XenonThreadState& live) {
        const auto current = threads_.current_id();
        if (!current || active_apcs_.contains(*current) ||
            !alertable_apc_waiters_.contains(*current)) return false;
        auto queue = pending_apcs_.find(*current);
        if (queue == pending_apcs_.end() || queue->second.empty()) return false;
        const auto apc = queue->second.front();
        auto continuation = live;
        continuation.pc += 4U;
        continuation.gpr[3] = kStatusUserApc;
        try { active_apcs_.emplace(*current, continuation); }
        catch (...) { return false; }
        queue->second.pop_front();
        if (queue->second.empty()) pending_apcs_.erase(queue);
        alertable_apc_waiters_.erase(*current);
        live.gpr[3] = apc.normal_context;
        live.gpr[4] = apc.system_argument1;
        live.gpr[5] = apc.system_argument2;
        live.lr = kApcReturnSentinel;
        live.pc = apc.routine;
        return true;
    }

    [[nodiscard]] bool complete_guest_apc(cpu::XenonThreadState& live) noexcept {
        const auto current = threads_.current_id();
        if (!current || live.pc != kApcReturnSentinel) return false;
        const auto saved = active_apcs_.find(*current);
        if (saved == active_apcs_.end()) return false;
        live = saved->second;
        active_apcs_.erase(saved);
        return true;
    }


    struct Snapshot {
        KernelThreadScheduler::Snapshot threads;
        KernelSynchronization::Snapshot synchronization;
        std::map<std::uint32_t, std::uint32_t> guest_event_objects;
        std::map<std::uint32_t, std::uint32_t> guest_semaphore_objects;
        std::map<std::uint32_t, std::vector<std::uint32_t>> critical_section_waiters;
        std::set<std::uint32_t> critical_sections;
        std::set<std::uint32_t> alertable_apc_waiters;
        std::map<std::uint32_t, std::deque<GuestApc>> pending_apcs;
        std::map<std::uint32_t, cpu::XenonThreadState> active_apcs;
    };

    [[nodiscard]] Snapshot capture_snapshot() const {
        return Snapshot{threads_.capture_snapshot(),
                        synchronization_.capture_snapshot(), guest_event_objects_,
                        guest_semaphore_objects_, critical_section_waiters_, critical_sections_,
                        alertable_apc_waiters_, pending_apcs_, active_apcs_};
    }

    // Restore scheduler and synchronization as one transaction. Every waiter
    // must reference an existing blocked guest thread before either subsystem
    // is replaced.
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        KernelThreadScheduler restored_threads;
        KernelSynchronization restored_synchronization;
        if (!restored_threads.restore_snapshot(snapshot.threads) ||
            !restored_synchronization.restore_snapshot(snapshot.synchronization))
            return false;
        const auto is_blocked_thread = [&](std::uint32_t id) {
            const auto* thread = restored_threads.find(id);
            return thread && thread->status == ThreadStatus::Blocked;
        };
        const auto is_ready_thread = [&](std::uint32_t id) {
            const auto* thread = restored_threads.find(id);
            return thread && thread->status == ThreadStatus::Ready;
        };
        std::map<std::uint32_t, bool> referenced_waiters;
        const auto validate_waiter = [&](std::uint32_t id, bool granted) {
            if (!referenced_waiters.emplace(id, true).second) return false;
            return granted ? is_ready_thread(id) : is_blocked_thread(id);
        };
        for (const auto& event : snapshot.synchronization.events) {
            for (const auto waiter : event.waiters)
                if (!validate_waiter(waiter, false)) return false;
            for (const auto granted : event.granted_waiters)
                if (!validate_waiter(granted, true)) return false;
        }
        for (const auto& semaphore : snapshot.synchronization.semaphores) {
            for (const auto waiter : semaphore.waiters)
                if (!validate_waiter(waiter, false)) return false;
            for (const auto granted : semaphore.granted_waiters)
                if (!validate_waiter(granted, true)) return false;
        }
        for (const auto& [guest_address, event_id] : snapshot.guest_event_objects) {
            if (guest_address == 0 || (guest_address & 3U) != 0U ||
                !restored_synchronization.has_event(event_id)) return false;
        }
        for (const auto& [guest_address, semaphore_id] : snapshot.guest_semaphore_objects) {
            if (guest_address == 0 || (guest_address & 3U) != 0U ||
                !restored_synchronization.has_semaphore(semaphore_id)) return false;
        }
        for (const auto address : snapshot.critical_sections)
            if (address == 0U || (address & 3U) != 0U) return false;
        for (const auto& [guest_address, waiters] : snapshot.critical_section_waiters) {
            if (!snapshot.critical_sections.contains(guest_address) || waiters.empty())
                return false;
            for (const auto waiter : waiters)
                if (!validate_waiter(waiter, false)) return false;
        }

        // APC state is part of the guest thread continuation. Reject dangling
        // thread IDs, malformed routine addresses and active continuations
        // that do not belong to the scheduler's currently running thread.
        for (const auto id : snapshot.alertable_apc_waiters) {
            if (!is_blocked_thread(id)) return false;
        }
        for (const auto& [id, queue] : snapshot.pending_apcs) {
            const auto* thread = restored_threads.find(id);
            if (!thread || thread->status == ThreadStatus::Terminated || queue.empty())
                return false;
            for (const auto& apc : queue)
                if (apc.routine == 0U || (apc.routine & 3U) != 0U) return false;
        }
        for (const auto& [id, continuation] : snapshot.active_apcs) {
            const auto* thread = restored_threads.find(id);
            if (!thread || thread->status != ThreadStatus::Running ||
                !snapshot.threads.current || *snapshot.threads.current != id ||
                continuation.pc > 0xFFFFFFFFULL) return false;
        }

        // Stage every allocating container before touching live scheduler or
        // synchronization state. The final swaps are non-allocating with the
        // standard allocators, so allocation failure cannot leave a half
        // restored kernel runtime.
        decltype(guest_event_objects_) restored_guest_event_objects;
        decltype(guest_semaphore_objects_) restored_guest_semaphore_objects;
        decltype(critical_section_waiters_) restored_critical_section_waiters;
        decltype(critical_sections_) restored_critical_sections;
        decltype(alertable_apc_waiters_) restored_alertable_apc_waiters;
        decltype(pending_apcs_) restored_pending_apcs;
        decltype(active_apcs_) restored_active_apcs;
        try {
            restored_guest_event_objects = snapshot.guest_event_objects;
            restored_guest_semaphore_objects = snapshot.guest_semaphore_objects;
            restored_critical_section_waiters = snapshot.critical_section_waiters;
            restored_critical_sections = snapshot.critical_sections;
            restored_alertable_apc_waiters = snapshot.alertable_apc_waiters;
            restored_pending_apcs = snapshot.pending_apcs;
            restored_active_apcs = snapshot.active_apcs;
        } catch (...) {
            return false;
        }

        threads_ = std::move(restored_threads);
        synchronization_ = std::move(restored_synchronization);
        guest_event_objects_.swap(restored_guest_event_objects);
        guest_semaphore_objects_.swap(restored_guest_semaphore_objects);
        critical_section_waiters_.swap(restored_critical_section_waiters);
        critical_sections_.swap(restored_critical_sections);
        alertable_apc_waiters_.swap(restored_alertable_apc_waiters);
        pending_apcs_.swap(restored_pending_apcs);
        active_apcs_.swap(restored_active_apcs);
        return true;
    }

    // Publish an already validated snapshot without rebuilding containers.
    // Service registries, host callbacks, heap bindings and guest memory
    // bindings stay attached to the live runtime; only snapshotted state moves.
    void swap_snapshot_state(KernelRuntime& other) noexcept {
        using std::swap;
        swap(threads_, other.threads_);
        swap(synchronization_, other.synchronization_);
        guest_event_objects_.swap(other.guest_event_objects_);
        guest_semaphore_objects_.swap(other.guest_semaphore_objects_);
        critical_section_waiters_.swap(other.critical_section_waiters_);
        critical_sections_.swap(other.critical_sections_);
        alertable_apc_waiters_.swap(other.alertable_apc_waiters_);
        pending_apcs_.swap(other.pending_apcs_);
        active_apcs_.swap(other.active_apcs_);
    }

    [[nodiscard]] std::optional<std::uint32_t> create_guest_event(
        bool manual_reset, bool initially_signaled = false) {
        return synchronization_.create_event(manual_reset, initially_signaled);
    }
    [[nodiscard]] std::optional<std::uint32_t> create_guest_semaphore(
        std::uint32_t initial_count, std::uint32_t maximum_count) {
        return synchronization_.create_semaphore(initial_count, maximum_count);
    }
    [[nodiscard]] WaitResult wait_guest_semaphore_object(
        std::uint32_t semaphore_id, cpu::XenonThreadState& live) {
        const auto current = threads_.current_id();
        if (!current) return WaitResult::InvalidObject;
        const auto result = synchronization_.wait_semaphore(semaphore_id, *current);
        if (result == WaitResult::Blocked && !threads_.block_current(live)) {
            synchronization_.cancel_thread(*current);
            return WaitResult::InvalidObject;
        }
        if (result == WaitResult::Blocked && current)
            (void)threads_.set_saved_return(*current, 0U);
        return result;
    }
    [[nodiscard]] WaitResult wait_guest_event(
        std::uint32_t event_id, cpu::XenonThreadState& live) {
        const auto current = threads_.current_id();
        if (!current) return WaitResult::InvalidObject;
        const auto result = synchronization_.wait_event(event_id, *current);
        if (result == WaitResult::Blocked && !threads_.block_current(live)) {
            synchronization_.cancel_thread(*current);
            return WaitResult::InvalidObject;
        }
        if (result == WaitResult::Blocked && current)
            (void)threads_.set_saved_return(*current, 0U);
        return result;
    }

    [[nodiscard]] WaitResult wait_guest_event_until(
        std::uint32_t event_id, cpu::XenonThreadState& live,
        std::uint64_t deadline_100ns) {
        const auto current = threads_.current_id();
        if (!current) return WaitResult::InvalidObject;
        const auto result = synchronization_.wait_event(event_id, *current);
        if (result == WaitResult::Blocked &&
            !threads_.block_current_until(live, deadline_100ns)) {
            synchronization_.cancel_thread(*current);
            return WaitResult::InvalidObject;
        }
        if (result == WaitResult::Blocked && current)
            (void)threads_.set_saved_return(*current, 0x00000102U);
        return result;
    }

    [[nodiscard]] WaitResult wait_guest_semaphore_until(
        std::uint32_t semaphore_id, cpu::XenonThreadState& live,
        std::uint64_t deadline_100ns) {
        const auto current = threads_.current_id();
        if (!current) return WaitResult::InvalidObject;
        const auto result = synchronization_.wait_semaphore(semaphore_id, *current);
        if (result == WaitResult::Blocked &&
            !threads_.block_current_until(live, deadline_100ns)) {
            synchronization_.cancel_thread(*current);
            return WaitResult::InvalidObject;
        }
        if (result == WaitResult::Blocked && current)
            (void)threads_.set_saved_return(*current, 0x00000102U);
        return result;
    }

    void advance_guest_time(std::uint64_t instructions) noexcept {
        const auto expired = threads_.advance_guest_instructions(instructions);
        for (const auto id : expired) {
            synchronization_.cancel_thread(id);
            alertable_apc_waiters_.erase(id);
        }
    }

    [[nodiscard]] bool advance_idle_guest_time() noexcept {
        const auto expired = threads_.advance_idle_to_next_deadline();
        if (expired.empty()) return false;
        for (const auto id : expired) {
            synchronization_.cancel_thread(id);
            alertable_apc_waiters_.erase(id);
        }
        return true;
    }

    [[nodiscard]] bool delay_current_guest_thread(
        cpu::XenonThreadState& live, std::int64_t relative_100ns) noexcept {
        const auto deadline = threads_.relative_deadline(relative_100ns);
        if (!deadline) return false;
        return threads_.block_current_until(live, *deadline);
    }
    // KeDelayExecutionThread (xboxkrnl ordinal 0x005A). The guest ABI is
    // ProcessorMode, Alertable, Interval*. Intervals use signed NT 100-ns
    // units: negative is relative, positive is an absolute virtual deadline.
    [[nodiscard]] bool register_guest_delay_execution_thread_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        memory::PhysicalMemory& ram) {
        if (thread_ram_ != &ram || !thread_address_space_ ||
            service_id > 0x7FFFU || services_.contains(service_id) ||
            context_services_.contains(service_id) ||
            imports_.has_export("xboxkrnl.exe", 0x005AU)) return false;
        return register_context_function_export("xboxkrnl.exe", 0x005AU,
            service_id, guest_thunk,
            &KernelRuntime::guest_delay_execution_thread_service, this, ram);
    }

    [[nodiscard]] bool set_guest_event(std::uint32_t event_id) {
        const auto waiters = synchronization_.event_waiters(event_id);
        if (!waiters) return false;
        for (const auto id : *waiters) {
            const auto* thread = threads_.find(id);
            if (!thread || thread->status != ThreadStatus::Blocked) return false;
        }
        const auto released = synchronization_.set_event(event_id);
        for (const auto id : released) {
            alertable_apc_waiters_.erase(id);
            if (!threads_.wake_timed_or_blocked(id, 0U)) return false;
        }
        return true;
    }
    [[nodiscard]] bool reset_guest_event(std::uint32_t event_id) noexcept {
        return synchronization_.reset_event(event_id);
    }
    [[nodiscard]] bool close_guest_event(std::uint32_t event_id) noexcept {
        return synchronization_.close_event(event_id);
    }

    // Guest ABI bridge for the Xbox notification/synchronization event subset.
    // Guest object identity is an emulator-owned ID, never a host pointer.
    [[nodiscard]] bool register_guest_event_exports(
        std::uint16_t first_service, std::uint32_t first_thunk,
        memory::PhysicalMemory& ram) {
        if (first_service > 0x7FFDU || first_thunk == 0 ||
            (first_thunk & 3U) != 0 || thread_ram_ != &ram ||
            !thread_address_space_) return false;
        const std::array<std::pair<std::uint16_t,std::uint16_t>,4> exports{{
            {0x0070U, first_service},
            {0x009DU, static_cast<std::uint16_t>(first_service + 1U)},
            {0x008FU, static_cast<std::uint16_t>(first_service + 2U)},
            {0x00B0U, static_cast<std::uint16_t>(first_service + 3U)}}};
        for (const auto& item : exports)
            if (services_.contains(item.second) || context_services_.contains(item.second) ||
                imports_.has_export("xboxkrnl.exe", item.first)) return false;
        if (!register_context_function_export("xboxkrnl.exe", 0x0070U,
                exports[0].second, first_thunk,
                &KernelRuntime::guest_initialize_event_service, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x009DU,
                exports[1].second, first_thunk + 0x10U,
                &KernelRuntime::guest_set_event_service, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x008FU,
                exports[2].second, first_thunk + 0x20U,
                &KernelRuntime::guest_reset_event_service, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x00B0U,
                exports[3].second, first_thunk + 0x30U,
                &KernelRuntime::guest_wait_for_single_object_service, this, ram)) {
            for (const auto& item : exports) {
                context_services_.erase(item.second);
                services_.erase(item.second);
                export_services_.erase(make_export_key("xboxkrnl.exe", item.first));
            }
            return false;
        }
        return true;
    }
    [[nodiscard]] bool close_guest_semaphore(std::uint32_t semaphore_id) noexcept {
        return synchronization_.close_semaphore(semaphore_id);
    }
    [[nodiscard]] WaitResult wait_guest_semaphore(
        std::uint32_t semaphore_id, cpu::XenonThreadState& live) {
        const auto current = threads_.current_id();
        if (!current) return WaitResult::InvalidObject;
        const auto result = synchronization_.wait_semaphore(semaphore_id, *current);
        if (result == WaitResult::Blocked && !threads_.block_current(live)) {
            // Keep scheduler and synchronization state consistent if the
            // scheduler cannot transition the current thread to Blocked.
            synchronization_.cancel_thread(*current);
            return WaitResult::InvalidObject;
        }
        return result;
    }
    [[nodiscard]] bool release_guest_semaphore(
        std::uint32_t semaphore_id, std::uint32_t count = 1) {
        const auto waiters = synchronization_.semaphore_waiters(semaphore_id);
        if (!waiters || count == 0) return false;
        std::uint32_t to_wake = count;
        for (const auto id : *waiters) {
            if (to_wake == 0) break;
            const auto* thread = threads_.find(id);
            if (!thread || thread->status != ThreadStatus::Blocked) return false;
            --to_wake;
        }
        const auto released = synchronization_.release_semaphore(semaphore_id, count);
        if (!released) return false;
        for (const auto id : *released) {
            alertable_apc_waiters_.erase(id);
            if (!threads_.wake_timed_or_blocked(id, 0U)) return false;
        }
        return true;
    }

    // Guest semaphore object ABI. The guest object stores only an opaque
    // emulator-owned ID; it never contains a host pointer or host handle.
    [[nodiscard]] bool register_guest_semaphore_exports(
        std::uint16_t first_service, std::uint32_t first_thunk,
        memory::PhysicalMemory& ram) {
        if (first_service > 0x7FFDU || first_thunk == 0 ||
            (first_thunk & 3U) != 0 || thread_ram_ != &ram ||
            !thread_address_space_) return false;
        const std::array<std::pair<std::uint16_t,std::uint16_t>,2> exports{{
            {0x0074U, first_service}, {0x0088U,
                static_cast<std::uint16_t>(first_service + 1U)}}};
        for (const auto& item : exports)
            if (services_.contains(item.second) || context_services_.contains(item.second) ||
                imports_.has_export("xboxkrnl.exe", item.first)) return false;
        if (!register_context_function_export("xboxkrnl.exe", 0x0074U,
                exports[0].second, first_thunk,
                &KernelRuntime::guest_initialize_semaphore_service, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x0088U,
                exports[1].second, first_thunk + 0x10U,
                &KernelRuntime::guest_release_semaphore_service, this, ram)) {
            for (const auto& item : exports) {
                context_services_.erase(item.second);
                services_.erase(item.second);
                export_services_.erase(make_export_key("xboxkrnl.exe", item.first));
            }
            return false;
        }
        return true;
    }

    // Frontends mount verified game/content files; guest code receives only
    // bounded handles and cannot address arbitrary host filesystem paths.
    [[nodiscard]] storage::GuestFileSystem& guest_file_system() noexcept {
        return guest_files_;
    }
    [[nodiscard]] const storage::GuestFileSystem& guest_file_system() const noexcept {
        return guest_files_;
    }
    // Register a host implementation and its guest-callable export as one
    // operation. If trampoline creation fails, roll back the service entry so
    // the runtime cannot advertise an export that has no dispatch target.
    [[nodiscard]] bool register_function_export(
        std::string library, std::uint16_t ordinal, std::uint16_t service_id,
        std::uint32_t guest_address, Handler handler,
        memory::PhysicalMemory& ram) {
        if (!handler || service_id > 0x7FFFU ||
            !register_service(service_id, handler))
            return false;
        const auto key = make_export_key(library, ordinal);
        if (emit_trampoline(library, ordinal, service_id, guest_address, ram)) {
            export_services_.emplace(key, service_id);
            return true;
        }
        services_.erase(service_id);
        return false;
    }

    // Context-aware variant for guest APIs that need access to the owning
    // machine and guest memory. Context lifetime must exceed the runtime binding.
    [[nodiscard]] bool register_context_function_export(
        std::string_view library, std::uint16_t ordinal,
        std::uint16_t service_id, std::uint32_t guest_address,
        ContextHandler handler, void* context, memory::PhysicalMemory& ram) {
        const auto* metadata = find_export_metadata(library, ordinal);
        if (!metadata || metadata->kind != ExportMetadataKind::Function ||
            !handler || !context || service_id > 0x7FFFU ||
            services_.contains(service_id) || context_services_.contains(service_id) ||
            imports_.has_export(library, ordinal) ||
            !register_context_service(service_id, handler, context))
            return false;
        if (emit_trampoline(std::string(metadata->library), ordinal,
                            service_id, guest_address, ram)) {
            export_services_.emplace(make_export_key(library, ordinal), service_id);
            return true;
        }
        context_services_.erase(service_id);
        return false;
    }

    // Bind a caller-supplied, implemented host handler to an ordinal from
    // the source-verified metadata subset. Metadata alone never creates a
    // callable export; the handler and guest trampoline are both required.
    [[nodiscard]] bool register_known_function_export(
        std::string_view library, std::uint16_t ordinal,
        std::uint16_t service_id, std::uint32_t guest_address,
        Handler handler, memory::PhysicalMemory& ram) {
        const auto* metadata = find_export_metadata(library, ordinal);
        if (!metadata || metadata->kind != ExportMetadataKind::Function ||
            !handler)
            return false;
        return register_function_export(std::string(metadata->library), ordinal,
            service_id, guest_address, handler, ram);
    }

    // ExGetXConfigSetting is used by retail titles during startup (for
    // language, country and video configuration). It writes only to guest
    // buffers validated through the active address space.
    [[nodiscard]] bool register_xconfig_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        memory::PhysicalMemory& ram) {
        if (!thread_ram_ || !thread_address_space_ || thread_ram_ != &ram)
            return false;
        return register_context_function_export(
            "xboxkrnl.exe", 0x0010, service_id, guest_thunk,
            &KernelRuntime::guest_xconfig_service, this, ram);
    }

    [[nodiscard]] bool emit_trampoline(std::string library, std::uint16_t ordinal,
        std::uint16_t service_id, std::uint32_t guest_address,
        memory::PhysicalMemory& ram) {
        if (service_id > 0x7FFFU || guest_address == 0 ||
            imports_.has_export(library, ordinal) ||
            ram.check_access(guest_address, 12, memory::Access::Write) != memory::MemoryResult::Ok)
            return false;
        const std::uint32_t words[3] = {
            0x38000000U | service_id, // li r0, service_id
            0x44000002U,              // sc
            0x4E800020U               // blr
        };
        std::array<std::uint8_t,12> bytes{};
        for (unsigned w=0;w<3;++w) for(unsigned b=0;b<4;++b)
            bytes[w*4U+b]=static_cast<std::uint8_t>(words[w] >> (24U-b*8U));
        if (ram.write(guest_address, bytes) != memory::MemoryResult::Ok) return false;
        return imports_.register_export({std::move(library),ordinal,guest_address,
                                         ImportKind::Function});
    }
    [[nodiscard]] bool dispatch_import_thunk(
        std::uint64_t guest_pc, cpu::XenonThreadState& state) const noexcept {
        // Xenon XEX virtual addresses are 32-bit. Do not truncate a corrupt
        // 64-bit PC into a valid thunk address and accidentally invoke a
        // kernel service belonging to an unrelated guest location.
        if (guest_pc > UINT32_MAX) return false;
        const auto thunk = thunk_services_.find(static_cast<std::uint32_t>(guest_pc));
        if (thunk == thunk_services_.end()) return false;
        return dispatch_service(thunk->second, state);
    }

    // Register the source-listed pool exports against a bounded guest heap.
    // Export ordinals are metadata-checked; service IDs are emulator-internal.
    [[nodiscard]] bool register_kernel_heap_exports(
        KernelHeap& heap, std::uint16_t allocate_service,
        std::uint16_t free_service, std::uint32_t allocate_thunk,
        std::uint32_t free_thunk, memory::PhysicalMemory& ram) {
        if (!heap.valid() || allocate_service == free_service || heap_ ||
            allocate_service > 0x7FFFU || free_service > 0x7FFFU ||
            services_.contains(allocate_service) || services_.contains(free_service) ||
            context_services_.contains(allocate_service) || context_services_.contains(free_service) ||
            imports_.has_export("xboxkrnl.exe", 0x0009) ||
            imports_.has_export("xboxkrnl.exe", 0x000F) ||
            ram.check_access(allocate_thunk, 12, memory::Access::Write) != memory::MemoryResult::Ok ||
            ram.check_access(free_thunk, 12, memory::Access::Write) != memory::MemoryResult::Ok)
            return false;
        heap_ = &heap;
        allocate_pool_service_ = allocate_service;
        free_pool_service_ = free_service;
        if (!register_context_function_export("xboxkrnl.exe", 0x0009,
                allocate_service, allocate_thunk,
                &KernelRuntime::guest_ex_allocate_pool_service, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x000F,
                free_service, free_thunk,
                &KernelRuntime::guest_ex_free_pool_service, this, ram)) {
            heap_ = nullptr;
            services_.erase(allocate_service);
            services_.erase(free_service);
            export_services_.erase(make_export_key("xboxkrnl.exe", 0x0009));
            export_services_.erase(make_export_key("xboxkrnl.exe", 0x000F));
            return false;
        }
        return true;
    }

    // Register ExAllocatePoolWithTag as a distinct source-listed export.
    // The tag is accepted per the guest ABI; allocation accounting remains
    // address/size based until per-tag diagnostics are implemented.
    [[nodiscard]] bool register_kernel_heap_tagged_export(
        KernelHeap& heap, std::uint16_t service_id,
        std::uint32_t guest_thunk, memory::PhysicalMemory& ram) {
        if (!heap.valid() || heap_ != &heap || service_id > 0x7FFFU ||
            services_.contains(service_id) ||
            imports_.has_export("xboxkrnl.exe", 0x000A) ||
            ram.check_access(guest_thunk, 12, memory::Access::Write) != memory::MemoryResult::Ok)
            return false;
        tagged_allocate_pool_service_ = service_id;
        if (!register_context_function_export("xboxkrnl.exe", 0x000A,
                service_id, guest_thunk,
                &KernelRuntime::guest_ex_allocate_pool_with_tag_service, this, ram)) {
            tagged_allocate_pool_service_.reset();
            return false;
        }
        return true;
    }

    // Register ExCreateThread and a private guest return thunk. Thread
    // stacks are page-backed by KernelHeap and mapped into the guest address
    // space; scheduling remains cooperative and never creates host threads.
    [[nodiscard]] bool register_kernel_thread_exports(
        KernelHeap& heap, std::uint16_t create_service,
        std::uint16_t exit_service, std::uint32_t create_export_stub,
        std::uint32_t exit_thunk_guest, memory::PhysicalMemory& ram,
        memory::AddressSpace& address_space) {
        if (!heap.valid() || (heap_ && heap_ != &heap) ||
            create_service == exit_service ||
            create_service > 0x7FFFU || exit_service > 0x7FFFU ||
            services_.contains(create_service) || services_.contains(exit_service) ||
            context_services_.contains(create_service) ||
            context_services_.contains(exit_service) ||
            imports_.has_export("xboxkrnl.exe", 0x000D) ||
            guest_thread_create_service_ ||
            (exit_thunk_guest & 3U) != 0)
            return false;

        const auto exit_mapping = address_space.translate_range(
            exit_thunk_guest, 8, memory::Access::Write, ram);
        if (exit_mapping.result != memory::MemoryResult::Ok ||
            address_space.translate_range(exit_thunk_guest, 8,
                memory::Access::Execute, ram).result != memory::MemoryResult::Ok)
            return false;

        thread_heap_ = &heap;
        thread_ram_ = &ram;
        thread_address_space_ = &address_space;
        thread_exit_thunk_guest_ = exit_thunk_guest;
        thread_exit_service_ = exit_service;

        if (!register_context_service(exit_service,
                &KernelRuntime::guest_thread_exit_service, this)) {
            clear_thread_export_context();
            return false;
        }

        const std::array<std::uint8_t, 8> exit_code{
            0x44, 0x00, 0x00, 0x42, // sc 2: terminate current guest thread
            0x48, 0x00, 0x00, 0x00  // b . if no runnable thread remains
        };
        if (ram.write(exit_mapping.physical_address, exit_code) !=
                memory::MemoryResult::Ok ||
            !thunk_services_.emplace(exit_thunk_guest, exit_service).second) {
            context_services_.erase(exit_service);
            clear_thread_export_context();
            return false;
        }
        if (!register_context_function_export("xboxkrnl.exe", 0x000D,
                create_service, create_export_stub,
                &KernelRuntime::guest_create_thread_service, this, ram)) {
            thunk_services_.erase(exit_thunk_guest);
            context_services_.erase(exit_service);
            clear_thread_export_context();
            return false;
        }
        guest_thread_create_service_ = create_service;
        return true;
    }

    // Register the retail NtAllocateVirtualMemory export. Guest pointers are
    // translated through the active Xenon address space; all allocations are
    // page-backed by the bounded kernel heap and rolled back on writeback failure.
    [[nodiscard]] bool register_nt_allocate_virtual_memory_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        KernelHeap& heap, memory::PhysicalMemory& ram,
        memory::AddressSpace& address_space) {
        if (!heap.valid() || !thread_ram_ || thread_ram_ != &ram ||
            thread_address_space_ != &address_space || virtual_memory_service_ ||
            services_.contains(service_id) || context_services_.contains(service_id) ||
            imports_.has_export("xboxkrnl.exe", 0x00CC)) return false;
        virtual_memory_heap_ = &heap;
        virtual_memory_service_ = service_id;
        if (!register_context_function_export("xboxkrnl.exe", 0x00CC,
                service_id, guest_thunk,
                &KernelRuntime::guest_nt_allocate_virtual_memory_service, this, ram)) {
            virtual_memory_heap_ = nullptr;
            virtual_memory_service_.reset();
            return false;
        }
        return true;
    }

    // NtFreeVirtualMemory is paired with the tracked allocation registry populated
    // by NtAllocateVirtualMemory. Only whole-region MEM_RELEASE is supported;
    // partial decommit is rejected until per-page reserve/commit state exists.
    [[nodiscard]] bool register_nt_free_virtual_memory_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        memory::PhysicalMemory& ram, memory::AddressSpace& address_space) {
        if (!virtual_memory_heap_ || !virtual_memory_service_ ||
            thread_ram_ != &ram || thread_address_space_ != &address_space ||
            service_id > 0x7FFFU || services_.contains(service_id) ||
            context_services_.contains(service_id) ||
            imports_.has_export("xboxkrnl.exe", 0x00DCU))
            return false;
        virtual_memory_free_service_ = service_id;
        if (!register_context_function_export("xboxkrnl.exe", 0x00DCU,
                service_id, guest_thunk,
                &KernelRuntime::guest_nt_free_virtual_memory_service, this, ram)) {
            virtual_memory_free_service_.reset();
            return false;
        }
        return true;
    }

    // NtProtectVirtualMemory changes access on committed guest pages. The
    // page-table update is atomic and execute permissions remain unavailable.
    [[nodiscard]] bool register_nt_protect_virtual_memory_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        memory::PhysicalMemory& ram, memory::AddressSpace& address_space) {
        if (!virtual_memory_heap_ || !virtual_memory_service_ ||
            thread_ram_ != &ram || thread_address_space_ != &address_space ||
            service_id > 0x7FFFU || services_.contains(service_id) ||
            context_services_.contains(service_id) ||
            imports_.has_export("xboxkrnl.exe", 0x00E1U))
            return false;
        if (!register_context_function_export("xboxkrnl.exe", 0x00E1U,
                service_id, guest_thunk,
                &KernelRuntime::guest_nt_protect_virtual_memory_service, this, ram))
            return false;
        return true;
    }

    // NtQueryVirtualMemory reports the committed protection run containing
    // a guest address. The result is bounded by the tracked allocation and
    // split at page-permission changes.
    [[nodiscard]] bool register_nt_query_virtual_memory_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        memory::PhysicalMemory& ram, memory::AddressSpace& address_space) {
        if (!virtual_memory_heap_ || !virtual_memory_service_ ||
            thread_ram_ != &ram || thread_address_space_ != &address_space ||
            service_id > 0x7FFFU || services_.contains(service_id) ||
            context_services_.contains(service_id) ||
            imports_.has_export("xboxkrnl.exe", 0x00EEU))
            return false;
        return register_context_function_export("xboxkrnl.exe", 0x00EEU,
            service_id, guest_thunk,
            &KernelRuntime::guest_nt_query_virtual_memory_service, this, ram);
    }

    // Retail titles query the current process type during startup.
    // X_PROCTYPE_USER is the normal executable process context (value 1).
    [[nodiscard]] bool register_ke_get_current_process_type_export(
        std::uint16_t service_id, std::uint32_t guest_thunk,
        memory::PhysicalMemory& ram) {
        return register_known_function_export("xboxkrnl.exe", 0x0066,
            service_id, guest_thunk,
            &KernelRuntime::guest_get_current_process_type_service, ram);
    }

    // Critical sections share the guest ABI state with the title while
    // the FIFO waiter queue remains emulator-owned and snapshot-safe.
    [[nodiscard]] WaitResult enter_guest_critical_section(
        std::uint32_t address, cpu::XenonThreadState& live) {
        const auto current = threads_.current_id();
        const auto current_id = current.value_or(1U);
        std::array<std::uint32_t, 7> words{};
        if (address == 0U || (address & 3U) != 0U ||
            !read_guest_critical_section(address, words))
            return WaitResult::InvalidObject;
        auto lock_count = static_cast<std::int32_t>(words[4]);
        if (words[6] == current_id && words[6] != 0U) {
            if (words[5] == UINT32_MAX || lock_count == INT32_MAX)
                return WaitResult::InvalidObject;
            ++words[5];
            ++lock_count;
            words[4] = static_cast<std::uint32_t>(lock_count);
            return write_guest_critical_section(address, words)
                ? WaitResult::Acquired : WaitResult::InvalidObject;
        }
        if (words[6] == 0U && lock_count == -1) {
            words[4] = 0U;
            words[5] = 1U;
            words[6] = current_id;
            return write_guest_critical_section(address, words)
                ? WaitResult::Acquired : WaitResult::InvalidObject;
        }
        // Legacy direct dispatch has no scheduler thread to suspend. Preserve
        // its historical owner-ID fallback for uncontended/recursive use,
        // but never enqueue a fabricated thread ID or report a blocked wait.
        if (!current) return WaitResult::InvalidObject;
        try {
            auto& waiters = critical_section_waiters_[address];
            if (std::find(waiters.begin(), waiters.end(), *current) != waiters.end())
                return WaitResult::Blocked;
            waiters.push_back(*current);
            if (!threads_.block_current(live)) {
                waiters.pop_back();
                if (waiters.empty()) critical_section_waiters_.erase(address);
                return WaitResult::InvalidObject;
            }
        } catch (...) {
            const auto queue = critical_section_waiters_.find(address);
            if (queue != critical_section_waiters_.end() && queue->second.empty())
                critical_section_waiters_.erase(queue);
            return WaitResult::InvalidObject;
        }
        (void)threads_.set_saved_return(*current, 0U);
        return WaitResult::Blocked;
    }

    [[nodiscard]] bool leave_guest_critical_section(
        std::uint32_t address) noexcept {
        const auto current_id = threads_.current_id().value_or(1U);
        std::array<std::uint32_t, 7> words{};
        if (address == 0U || (address & 3U) != 0U ||
            !read_guest_critical_section(address, words) ||
            words[6] != current_id || words[5] == 0U)
            return false;
        if (words[5] > 1U) {
            --words[5];
            words[4] = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(words[4]) - 1);
            return write_guest_critical_section(address, words);
        }
        auto queue = critical_section_waiters_.find(address);
        if (queue == critical_section_waiters_.end() || queue->second.empty()) {
            words[4] = 0xFFFFFFFFU;
            words[5] = 0U;
            words[6] = 0U;
            return write_guest_critical_section(address, words);
        }
        const auto next = queue->second.front();
        const auto* waiter = threads_.find(next);
        if (!waiter || waiter->status != ThreadStatus::Blocked) return false;
        words[4] = 0U;
        words[5] = 1U;
        words[6] = next;
        if (!write_guest_critical_section(address, words)) return false;
        queue->second.erase(queue->second.begin());
        if (queue->second.empty()) critical_section_waiters_.erase(queue);
        return threads_.wake_timed_or_blocked(next, 0U);
    }

    // RTL critical sections use a 28-byte Xbox dispatch-header layout.
    // Contended acquisition blocks the guest thread and transfers ownership
    // directly to the oldest waiter when the owner leaves.
    [[nodiscard]] bool register_critical_section_exports(
        std::uint16_t first_service, std::uint32_t first_thunk,
        memory::PhysicalMemory& ram) {
        if (first_service > 0x7FFBU || first_thunk == 0 ||
            (first_thunk & 3U) != 0) return false;
        const std::array<std::pair<std::uint16_t,std::uint16_t>,4> exports{{
            {0x0125U, first_service}, {0x012EU, static_cast<std::uint16_t>(first_service + 1U)},
            {0x012FU, static_cast<std::uint16_t>(first_service + 2U)},
            {0x0130U, static_cast<std::uint16_t>(first_service + 3U)}}};
        for (const auto& item : exports)
            if (services_.contains(item.second) || context_services_.contains(item.second) ||
                imports_.has_export("xboxkrnl.exe", item.first)) return false;
        const auto base = first_thunk;
        if (!register_context_function_export("xboxkrnl.exe", 0x0125,
                exports[0].second, base, &KernelRuntime::guest_enter_critical_section, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x012E,
                exports[1].second, base + 0x10U, &KernelRuntime::guest_initialize_critical_section, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x012F,
                exports[2].second, base + 0x20U, &KernelRuntime::guest_initialize_critical_section_spin, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x0130,
                exports[3].second, base + 0x30U, &KernelRuntime::guest_leave_critical_section, this, ram)) {
            for (const auto& item : exports) {
                context_services_.erase(item.second);
                services_.erase(item.second);
                export_services_.erase(make_export_key("xboxkrnl.exe", item.first));
            }
            return false;
        }
        return true;
    }

    // Sandboxed synchronous file access for title content mounted by the
    // frontend. Guest handles are opaque IDs; paths are resolved only inside
    // GuestFileSystem and never reach the host filesystem.
    [[nodiscard]] bool register_guest_file_exports(
        std::uint16_t first_service, std::uint32_t first_thunk,
        memory::PhysicalMemory& ram) {
        if (first_service > 0x7FFCU || first_thunk == 0 ||
            (first_thunk & 3U) != 0 || thread_ram_ != &ram ||
            !thread_address_space_) return false;
        const std::array<std::pair<std::uint16_t,std::uint16_t>,4> exports{{
            {0x00CFU, first_service}, // NtClose
            {0x00DFU, static_cast<std::uint16_t>(first_service + 1U)}, // NtOpenFile
            {0x00E8U, static_cast<std::uint16_t>(first_service + 2U)}, // NtQueryInformationFile
            {0x00F0U, static_cast<std::uint16_t>(first_service + 3U)}}}; // NtReadFile
        for (const auto& item : exports)
            if (services_.contains(item.second) || context_services_.contains(item.second) ||
                imports_.has_export("xboxkrnl.exe", item.first)) return false;
        const auto rollback = [&]() {
            for (const auto& item : exports) {
                context_services_.erase(item.second);
                services_.erase(item.second);
                export_services_.erase(make_export_key("xboxkrnl.exe", item.first));
            }
        };
        if (!register_context_function_export("xboxkrnl.exe", 0x00CFU,
                exports[0].second, first_thunk,
                &KernelRuntime::guest_nt_close_file, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x00DFU,
                exports[1].second, first_thunk + 0x10U,
                &KernelRuntime::guest_nt_open_file, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x00E8U,
                exports[2].second, first_thunk + 0x20U,
                &KernelRuntime::guest_nt_query_information_file, this, ram) ||
            !register_context_function_export("xboxkrnl.exe", 0x00F0U,
                exports[3].second, first_thunk + 0x30U,
                &KernelRuntime::guest_nt_read_file, this, ram)) {
            rollback();
            return false;
        }
        return true;
    }

    // Resolve guest-virtual XEX imports as one transaction. Validate every
    // registered service and executable thunk mapping before the resolver
    // writes any guest bytes; stage dispatch entries before committing patches.
    [[nodiscard]] ImportResolveError resolve_imports_virtual(
        std::span<const XexImport> imports,
        const memory::AddressSpace& address_space,
        memory::PhysicalMemory& ram,
        std::string* failed_library = nullptr,
        std::uint32_t* failed_ordinal = nullptr,
        std::uint64_t* failed_translation_address = nullptr,
        memory::MemoryResult* failed_translation_result = nullptr) {
        try {
        auto staged_thunks = thunk_services_;
        for (const auto& item : imports) {
            if (item.kind != ImportKind::Function) continue;
            const auto service = export_services_.find(
                make_export_key(item.library, item.ordinal));
            if (service == export_services_.end()) {
                if (failed_library) *failed_library = item.library;
                if (failed_ordinal) *failed_ordinal = item.ordinal;
                return ImportResolveError::MissingExport;
            }
            const auto executable = address_space.translate_range(
                item.thunk_address, 16, memory::Access::Execute, ram);
            if (executable.result != memory::MemoryResult::Ok) {
                if (failed_library) *failed_library = item.library;
                if (failed_ordinal) *failed_ordinal = item.ordinal;
                if (failed_translation_address) *failed_translation_address = item.thunk_address;
                if (failed_translation_result) *failed_translation_result = executable.result;
                return ImportResolveError::TranslationFailed;
            }
            const auto key = static_cast<std::uint32_t>(item.thunk_address);
            if (!staged_thunks.emplace(key, service->second).second) {
                if (failed_library) *failed_library = item.library;
                if (failed_ordinal) *failed_ordinal = item.ordinal;
                return ImportResolveError::DuplicateThunk;
            }
        }
        const auto result = imports_.resolve_virtual(imports, address_space, ram,
            failed_translation_address, failed_translation_result);
        if (result != ImportResolveError::None) return result;
        thunk_services_.swap(staged_thunks);
        return ImportResolveError::None;
        } catch (const std::bad_alloc&) {
            return ImportResolveError::ResourceExhausted;
        } catch (const std::length_error&) {
            return ImportResolveError::ResourceExhausted;
        }
    }

    [[nodiscard]] ImportResolveError resolve_imports(
        std::span<const XexImport> imports, memory::PhysicalMemory& ram) {
        // Do not patch guest code unless every function import has a real
        // registered host implementation that can be dispatched by thunk PC.
        for (const auto& item : imports) {
            if (item.kind == ImportKind::Function &&
                export_services_.find(make_export_key(item.library, item.ordinal)) ==
                    export_services_.end())
                return ImportResolveError::MissingExport;
        }
        const auto result = imports_.resolve(imports, ram);
        if (result != ImportResolveError::None) return result;
        for (const auto& item : imports) {
            if (item.kind == ImportKind::Function) {
                const auto service = export_services_.find(
                    make_export_key(item.library, item.ordinal));
                if (service != export_services_.end())
                    thunk_services_[static_cast<std::uint32_t>(item.thunk_address)] =
                        service->second;
            }
        }
        return ImportResolveError::None;
    }

private:
    struct GuestThreadStack {
        std::uint32_t physical_base{};
        std::uint32_t virtual_base{};
        std::uint32_t size{};
    };
    struct GuestVirtualAllocation {
        std::uint32_t physical_base{};
        std::uint32_t size{};
        std::uint8_t permissions{};
    };

    [[nodiscard]] std::optional<std::uint32_t> guest_event_id(
        std::uint32_t guest_address) const noexcept {
        const auto it = guest_event_objects_.find(guest_address);
        return it == guest_event_objects_.end()
            ? std::nullopt : std::optional<std::uint32_t>{it->second};
    }

    static void guest_delay_execution_thread_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        constexpr std::uint32_t status_success = 0x00000000U;
        constexpr std::uint32_t status_invalid_parameter = 0xC000000DU;
        constexpr std::uint32_t status_access_violation = 0xC0000005U;
        const auto processor_mode = static_cast<std::uint32_t>(state.gpr[3]);
        const auto alertable = static_cast<std::uint32_t>(state.gpr[4]);
        const auto interval_address = static_cast<std::uint32_t>(state.gpr[5]);
        if (processor_mode > 1U || alertable > 1U || interval_address == 0U) {
            state.gpr[3] = status_invalid_parameter;
            return;
        }
        std::uint32_t high = 0U, low = 0U;
        if (!self.read_guest_u32(interval_address, high) ||
            !self.read_guest_u32(static_cast<std::uint64_t>(interval_address) + 4U, low)) {
            state.gpr[3] = status_access_violation;
            return;
        }
        const auto interval = static_cast<std::int64_t>(
            (static_cast<std::uint64_t>(high) << 32U) | low);
        std::optional<std::uint64_t> deadline;
        if (interval < 0) deadline = self.threads_.relative_deadline(interval);
        else if (interval == 0) deadline = self.threads_.virtual_time_100ns();
        else deadline = self.threads_.absolute_deadline(interval);
        if (!deadline) {
            state.gpr[3] = status_invalid_parameter;
            return;
        }
        const auto current = self.threads_.current_id();
        if (!current) {
            state.gpr[3] = status_invalid_parameter;
            return;
        }
        if (alertable != 0U) {
            try { self.alertable_apc_waiters_.insert(*current); }
            catch (...) { state.gpr[3] = 0xC0000017U; return; }
            if (self.dispatch_pending_guest_apc(state)) return;
        }
        if (*deadline <= self.threads_.virtual_time_100ns()) {
            if (alertable != 0U) self.alertable_apc_waiters_.erase(*current);
            state.gpr[3] = status_success;
            return;
        }
        state.gpr[3] = status_success;
        if (!self.threads_.block_current_until(state, *deadline, status_success)) {
            self.alertable_apc_waiters_.erase(*current);
            state.gpr[3] = status_invalid_parameter;
            return;
        }
        // The saved thread context carries STATUS_SUCCESS on timeout; the
        // common APC wake path replaces it with STATUS_USER_APC when required.
    }

    static void guest_initialize_event_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto address = static_cast<std::uint32_t>(state.gpr[3]);
        const auto type = static_cast<std::uint32_t>(state.gpr[4]);
        const auto initial = static_cast<std::uint32_t>(state.gpr[5]);
        if (address == 0 || (address & 3U) != 0U || type > 1U ||
            !self.thread_ram_ || !self.thread_address_space_ ||
            self.thread_address_space_->translate_range(address, 16,
                memory::Access::Write, *self.thread_ram_).result != memory::MemoryResult::Ok) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        if (self.guest_event_objects_.contains(address)) {
            state.gpr[3] = 0xC0000035U;
            return;
        }
        const auto event = self.create_guest_event(type == 0U, initial != 0U);
        if (!event) { state.gpr[3] = 0xC0000017U; return; }
        const bool written = self.write_guest_u32(address, type) &&
            self.write_guest_u32(address + 4U, initial != 0U ? 1U : 0U) &&
            self.write_guest_u32(address + 8U, 0U) &&
            self.write_guest_u32(address + 12U, 0U);
        if (!written) {
            (void)self.close_guest_event(*event);
            state.gpr[3] = 0xC000000DU;
            return;
        }
        self.guest_event_objects_.emplace(address, *event);
        state.gpr[3] = 0U;
    }

    static void guest_set_event_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto address = static_cast<std::uint32_t>(state.gpr[3]);
        const auto event = self.guest_event_id(address);
        std::uint32_t previous = 0;
        if (!event || !self.read_guest_u32(address + 4U, previous)) {
            state.gpr[3] = 0xC0000008U;
            return;
        }
        if (!self.set_guest_event(*event)) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        const auto signaled = self.synchronization_.event_signaled(*event);
        if (!signaled || !self.write_guest_u32(address + 4U, *signaled ? 1U : 0U)) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        state.gpr[3] = previous;
    }

    static void guest_reset_event_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto address = static_cast<std::uint32_t>(state.gpr[3]);
        const auto event = self.guest_event_id(address);
        std::uint32_t previous = 0;
        if (!event || !self.read_guest_u32(address + 4U, previous)) {
            state.gpr[3] = 0xC0000008U;
            return;
        }
        if (!self.reset_guest_event(*event) ||
            !self.write_guest_u32(address + 4U, 0U)) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        state.gpr[3] = previous;
    }

    // KeWaitForSingleObject bridge for guest event objects. The current
    // scheduler is cooperative: an infinite, non-alertable wait blocks the
    // calling guest thread and resumes it when KeSetEvent releases the waiter.
    // Finite timeouts and alertable waits are rejected until timer/APC delivery
    // is implemented rather than being silently treated as infinite waits.
    static void guest_wait_for_single_object_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto object = static_cast<std::uint32_t>(state.gpr[3]);
        const auto alertable = static_cast<std::uint32_t>(state.gpr[6]);
        const auto timeout_address = static_cast<std::uint32_t>(state.gpr[7]);
        const auto event = self.guest_event_id(object);
        const auto semaphore = self.guest_semaphore_objects_.find(object);
        const auto current_thread = self.threads_.current_id();
        if (alertable != 0U && current_thread) {
            try { self.alertable_apc_waiters_.insert(*current_thread); }
            catch (...) { state.gpr[3] = 0xC0000017U; return; }
            if (self.dispatch_pending_guest_apc(state)) return;
        }
        std::optional<std::uint64_t> deadline;
        if (timeout_address != 0U) {
            std::uint32_t high = 0, low = 0;
            if (!self.read_guest_u32(timeout_address, high) ||
                !self.read_guest_u32(timeout_address + 4U, low)) {
                state.gpr[3] = 0xC0000005U; // STATUS_ACCESS_VIOLATION
                return;
            }
            const auto signed_timeout = static_cast<std::int64_t>(
                (static_cast<std::uint64_t>(high) << 32U) | low);
            // NT timeouts are signed 100-ns intervals: negative values are
            // relative durations, positive values are absolute deadlines.
            // The scheduler currently exposes a deterministic session epoch;
            // this supports absolute deadlines in that epoch, not wall-clock RTC.
            if (signed_timeout < 0) {
                deadline = self.threads_.relative_deadline(signed_timeout);
            } else if (signed_timeout == 0) {
                deadline = self.threads_.virtual_time_100ns();
            } else {
                deadline = self.threads_.absolute_deadline(signed_timeout);
            }
            if (!deadline) {
                state.gpr[3] = 0xC000000DU; // STATUS_INVALID_PARAMETER
                return;
            }
            if (*deadline <= self.threads_.virtual_time_100ns()) {
                if (current_thread) self.alertable_apc_waiters_.erase(*current_thread);
                state.gpr[3] = 0x00000102U; // STATUS_TIMEOUT
                return;
            }
        }
        const auto result = event
            ? (deadline ? self.wait_guest_event_until(*event, state, *deadline)
                        : self.wait_guest_event(*event, state))
            : (semaphore != self.guest_semaphore_objects_.end()
                ? (deadline ? self.wait_guest_semaphore_until(
                    semaphore->second, state, *deadline)
                    : self.wait_guest_semaphore_object(semaphore->second, state))
                : WaitResult::InvalidObject);
        switch (result) {
        case WaitResult::Acquired:
            if (current_thread) self.alertable_apc_waiters_.erase(*current_thread);
            state.gpr[3] = 0U; // STATUS_SUCCESS
            return;
        case WaitResult::Blocked:
            // The scheduler has switched the live CPU context. The waiting
            // thread's saved GPR3 already contains its eventual return status.
            return;
        case WaitResult::InvalidObject:
        default:
            if (current_thread) self.alertable_apc_waiters_.erase(*current_thread);
            state.gpr[3] = 0xC0000008U; // STATUS_INVALID_HANDLE
            return;
        }
    }

    static void guest_initialize_semaphore_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto address = static_cast<std::uint32_t>(state.gpr[3]);
        const auto initial = static_cast<std::uint32_t>(state.gpr[4]);
        const auto maximum = static_cast<std::uint32_t>(state.gpr[5]);
        if (address == 0U || (address & 3U) != 0U ||
            maximum == 0U || initial > maximum ||
            !self.thread_ram_ || !self.thread_address_space_ ||
            self.thread_address_space_->translate_range(address, 8U,
                memory::Access::Write, *self.thread_ram_).result != memory::MemoryResult::Ok ||
            self.guest_semaphore_objects_.contains(address)) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        const auto semaphore = self.create_guest_semaphore(initial, maximum);
        if (!semaphore) { state.gpr[3] = 0xC0000017U; return; }
        if (!self.write_guest_u32(address, *semaphore) ||
            !self.write_guest_u32(address + 4U, maximum)) {
            (void)self.close_guest_semaphore(*semaphore);
            state.gpr[3] = 0xC000000DU;
            return;
        }
        self.guest_semaphore_objects_.emplace(address, *semaphore);
        state.gpr[3] = 0U;
    }

    static void guest_release_semaphore_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto address = static_cast<std::uint32_t>(state.gpr[3]);
        const auto adjustment = static_cast<std::uint32_t>(state.gpr[4]);
        const auto found = self.guest_semaphore_objects_.find(address);
        if (found == self.guest_semaphore_objects_.end() || adjustment == 0U) {
            state.gpr[3] = 0xC0000008U;
            return;
        }
        const auto previous_count = self.synchronization_.semaphore_count(found->second);
        if (!previous_count) {
            state.gpr[3] = 0xC0000008U;
            return;
        }
        const auto previous_count_output = static_cast<std::uint32_t>(state.gpr[5]);
        if (previous_count_output != 0U &&
            (!self.thread_ram_ || !self.thread_address_space_ ||
             !can_write_guest_bytes(previous_count_output, 4U,
                 *self.thread_address_space_, *self.thread_ram_))) {
            state.gpr[3] = 0xC0000005U;
            return;
        }
        // KeReleaseSemaphore returns the count before the release. Do not
        // derive it from the caller's output buffer or publish it before the
        // semaphore operation succeeds.
        if (!self.release_guest_semaphore(found->second, adjustment)) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        if (previous_count_output != 0U &&
            !self.write_guest_u32(previous_count_output, *previous_count)) {
            state.gpr[3] = 0xC0000005U;
            return;
        }
        state.gpr[3] = *previous_count;
    }

    [[nodiscard]] static std::optional<std::uint32_t>
    find_guest_stack_virtual_base(std::uint32_t size,
        const memory::AddressSpace& address_space) noexcept {
        constexpr std::uint32_t first = 0x70000000U;
        constexpr std::uint32_t limit = 0x7F000000U;
        constexpr std::uint32_t granularity = 64U * 1024U;
        constexpr std::uint32_t page = static_cast<std::uint32_t>(
            memory::PhysicalMemory::page_size);
        if (size == 0U || size > limit - first) return std::nullopt;
        for (std::uint32_t base = first; base <= limit - size;
             base += granularity) {
            bool available = true;
            for (std::uint32_t offset = 0; offset < size; offset += page) {
                if (address_space.has_page_mapping(
                        static_cast<std::uint64_t>(base) + offset)) {
                    available = false;
                    break;
                }
            }
            if (available) return base;
            if (base > limit - granularity) break;
        }
        return std::nullopt;
    }

    void clear_thread_export_context() noexcept {
        thread_heap_ = nullptr;
        thread_ram_ = nullptr;
        thread_address_space_ = nullptr;
        thread_exit_thunk_guest_ = 0;
        thread_exit_service_ = 0;
    }

    [[nodiscard]] static bool translate_guest_write(
        std::uint64_t guest_address, std::uint64_t& physical_address,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) noexcept {
        const auto translated = address_space.translate_range(
            guest_address, 4, memory::Access::Write, ram);
        if (translated.result == memory::MemoryResult::Ok) {
            physical_address = translated.physical_address;
            return true;
        }
        if (ram.check_access(guest_address, 4, memory::Access::Write) ==
            memory::MemoryResult::Ok) {
            physical_address = guest_address;
            return true;
        }
        return false;
    }

    [[nodiscard]] static bool write_guest_u32(
        std::uint64_t guest_address, std::uint32_t value,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) noexcept {
        if (guest_address == 0) return true;
        std::uint64_t physical = 0;
        if (!translate_guest_write(guest_address, physical, address_space, ram))
            return false;
        const std::array<std::uint8_t, 4> bytes{
            static_cast<std::uint8_t>(value >> 24U),
            static_cast<std::uint8_t>(value >> 16U),
            static_cast<std::uint8_t>(value >> 8U),
            static_cast<std::uint8_t>(value)};
        return ram.write(physical, bytes) == memory::MemoryResult::Ok;
    }

    [[nodiscard]] static bool guest_read_c_string_path(
        std::uint32_t object_attributes, std::string& path,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) {
        std::uint32_t unicode_string = 0;
        if (!read_guest_u32(static_cast<std::uint64_t>(object_attributes) + 8U,
                            unicode_string, address_space, ram) || !unicode_string)
            return false;
        std::array<std::uint8_t,8> descriptor{};
        if (!read_guest_bytes(unicode_string, descriptor, address_space, ram)) return false;
        const auto length = static_cast<std::uint16_t>((descriptor[0] << 8U) | descriptor[1]);
        const auto buffer = (static_cast<std::uint32_t>(descriptor[4]) << 24U) |
            (static_cast<std::uint32_t>(descriptor[5]) << 16U) |
            (static_cast<std::uint32_t>(descriptor[6]) << 8U) | descriptor[7];
        if (!length || (length & 1U) || length > 1024U || !buffer) return false;
        std::vector<std::uint8_t> wide(length);
        if (!read_guest_bytes(buffer, wide, address_space, ram)) return false;
        path.clear();
        for (std::size_t i=0;i<wide.size();i+=2U) {
            const auto ch=static_cast<std::uint16_t>((wide[i]<<8U)|wide[i+1U]);
            if (ch > 0x7FU || ch == 0U) return false;
            path.push_back(static_cast<char>(ch));
        }
        for (auto& ch : path)
            if (ch == '\\') ch = '/';
        while (path.starts_with("/")) path.erase(path.begin());
        constexpr std::array<std::string_view,4> prefixes{
            "device/cdrom0/", "game:", "game/", "dvd:"};
        for (const auto prefix : prefixes) {
            if (path.starts_with(prefix)) {
                path.erase(0, prefix.size());
                break;
            }
        }
        if (path.starts_with("??/")) path.erase(0,3);
        if (path.starts_with("game/")) path.erase(0,5);
        if (path.empty() || path.find("..") != std::string::npos) return false;
        path.insert(0, "game/");
        return true;
    }

    static void guest_nt_open_file(cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self=*static_cast<KernelRuntime*>(opaque);
        if (!self.thread_ram_ || !self.thread_address_space_) { state.gpr[3]=0xC0000001U; return; }
        const auto out=static_cast<std::uint32_t>(state.gpr[3]);
        const auto oa=static_cast<std::uint32_t>(state.gpr[5]);
        const auto iosb=static_cast<std::uint32_t>(state.gpr[6]);
        std::string path;
        if (!out || !iosb || !guest_read_c_string_path(oa,path,*self.thread_address_space_,*self.thread_ram_)) {
            state.gpr[3]=0xC0000033U; return;
        }
        const auto h=self.guest_files_.open(path,storage::GuestFileMode::ReadOnly);
        if (!h) { state.gpr[3]=0xC0000034U; return; }
        const std::array<std::uint8_t,8> io{};
        if (!write_guest_u32(out,*h,*self.thread_address_space_,*self.thread_ram_) ||
            !write_guest_bytes(iosb,io,*self.thread_address_space_,*self.thread_ram_)) {
            (void)self.guest_files_.close(*h); state.gpr[3]=0xC000000DU; return;
        }
        state.gpr[3]=0U;
    }

    static void guest_nt_close_file(cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self=*static_cast<KernelRuntime*>(opaque);
        state.gpr[3]=self.guest_files_.close(static_cast<std::uint32_t>(state.gpr[3]))?0U:0xC0000008U;
    }

    static void guest_nt_read_file(cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self=*static_cast<KernelRuntime*>(opaque);
        if (!self.thread_ram_ || !self.thread_address_space_) {
            state.gpr[3]=0xC0000001U; return;
        }
        // NTAPI NtReadFile(FileHandle, Event, ApcRoutine, ApcContext,
        // IoStatusBlock, Buffer, Length, ByteOffset, Key). PPC r3-r11.
        const auto handle=static_cast<std::uint32_t>(state.gpr[3]);
        const auto iosb=static_cast<std::uint32_t>(state.gpr[7]);
        const auto buffer=static_cast<std::uint32_t>(state.gpr[8]);
        const auto length=static_cast<std::uint32_t>(state.gpr[9]);
        const auto offset_ptr=static_cast<std::uint32_t>(state.gpr[10]);
        if (!iosb || (!buffer && length) || length>16U*1024U*1024U ||
            !can_write_guest_bytes(iosb, 8U, *self.thread_address_space_, *self.thread_ram_) ||
            (length != 0U && !can_write_guest_bytes(
                buffer, length, *self.thread_address_space_, *self.thread_ram_))) {
            state.gpr[3]=0xC000000DU; return;
        }
        if (offset_ptr) {
            std::array<std::uint8_t,8> ob{};
            if (!read_guest_bytes(offset_ptr,ob,*self.thread_address_space_,*self.thread_ram_)) {
                state.gpr[3]=0xC000000DU; return;
            }
            std::uint64_t offset=0;
            for (const auto byte : ob) offset=(offset<<8U)|byte;
            if (offset>(std::numeric_limits<std::int64_t>::max)() ||
                !self.guest_files_.seek(handle,static_cast<std::int64_t>(offset),
                    storage::GuestSeekOrigin::Begin)) {
                state.gpr[3]=0xC000000DU; return;
            }
        }
        std::vector<std::uint8_t> bytes;
        try { bytes.resize(length); }
        catch (...) { state.gpr[3]=0xC0000017U; return; }
        const auto count=self.guest_files_.read(handle,bytes);
        if (!count) { state.gpr[3]=0xC0000008U; return; }
        if (*count && !write_guest_bytes(buffer,
            std::span<const std::uint8_t>(bytes.data(),static_cast<std::size_t>(*count)),
            *self.thread_address_space_,*self.thread_ram_)) {
            state.gpr[3]=0xC000000DU; return;
        }
        const auto n=static_cast<std::uint32_t>(*count);
        const std::array<std::uint8_t,8> io{
            0,0,0,0,static_cast<std::uint8_t>(n>>24U),
            static_cast<std::uint8_t>(n>>16U),static_cast<std::uint8_t>(n>>8U),
            static_cast<std::uint8_t>(n)};
        if (!write_guest_bytes(iosb,io,*self.thread_address_space_,*self.thread_ram_)) {
            state.gpr[3]=0xC000000DU; return;
        }
        state.gpr[3]=0U;
    }

    static void guest_nt_query_information_file(cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self=*static_cast<KernelRuntime*>(opaque);
        if (!self.thread_ram_ || !self.thread_address_space_) { state.gpr[3]=0xC0000001U; return; }
        const auto h=static_cast<std::uint32_t>(state.gpr[3]);
        const auto iosb=static_cast<std::uint32_t>(state.gpr[4]);
        const auto out=static_cast<std::uint32_t>(state.gpr[5]);
        const auto cap=static_cast<std::uint32_t>(state.gpr[6]);
        const auto cls=static_cast<std::uint32_t>(state.gpr[7]);
        const auto size=self.guest_files_.file_size(h);
        if (!size || !iosb || !out) { state.gpr[3]=0xC0000008U; return; }
        std::vector<std::uint8_t> info;
        if (cls==5U) {
            info.assign(24U,0U);
            for(unsigned i=0;i<8U;++i) { info[i]=static_cast<std::uint8_t>(*size>>(56U-i*8U)); info[8U+i]=info[i]; }
            info[19]=1U;
        } else if (cls==4U) info.assign(40U,0U);
        else { state.gpr[3]=0xC0000003U; return; }
        if (cap<info.size() || !write_guest_bytes(out,info,*self.thread_address_space_,*self.thread_ram_)) {
            state.gpr[3]=0xC0000023U; return;
        }
        const auto n=static_cast<std::uint32_t>(info.size());
        const std::array<std::uint8_t,8> io{0,0,0,0,static_cast<std::uint8_t>(n>>24U),
            static_cast<std::uint8_t>(n>>16U),static_cast<std::uint8_t>(n>>8U),static_cast<std::uint8_t>(n)};
        if (!write_guest_bytes(iosb,io,*self.thread_address_space_,*self.thread_ram_)) { state.gpr[3]=0xC000000DU; return; }
        state.gpr[3]=0U;
    }

    [[nodiscard]] static bool read_guest_bytes(
        std::uint64_t guest_address, std::span<std::uint8_t> output,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) noexcept {
        if (guest_address == 0 || output.empty()) return false;
        const auto translated = address_space.translate_range(
            guest_address, output.size(), memory::Access::Read, ram);
        if (translated.result == memory::MemoryResult::Ok)
            return ram.read(translated.physical_address, output) == memory::MemoryResult::Ok;
        if (ram.check_access(guest_address, output.size(), memory::Access::Read) ==
            memory::MemoryResult::Ok)
            return ram.read(guest_address, output) == memory::MemoryResult::Ok;
        return false;
    }

    [[nodiscard]] static bool read_guest_u32(
        std::uint64_t address, std::uint32_t& value,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) noexcept {
        std::array<std::uint8_t,4> b{};
        if (!read_guest_bytes(address, b, address_space, ram)) return false;
        value = (static_cast<std::uint32_t>(b[0]) << 24U) |
                (static_cast<std::uint32_t>(b[1]) << 16U) |
                (static_cast<std::uint32_t>(b[2]) << 8U) | b[3];
        return true;
    }

    [[nodiscard]] static bool can_write_guest_bytes(
        std::uint64_t guest_address, std::size_t size,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) noexcept {
        if (guest_address == 0 || size == 0) return false;
        if (address_space.translate_range(
                guest_address, size, memory::Access::Write, ram).result ==
                memory::MemoryResult::Ok)
            return true;
        return ram.check_access(guest_address, size, memory::Access::Write) ==
            memory::MemoryResult::Ok;
    }

    [[nodiscard]] static bool write_guest_bytes(
        std::uint64_t guest_address, std::span<const std::uint8_t> bytes,
        memory::AddressSpace& address_space, memory::PhysicalMemory& ram) noexcept {
        if (guest_address == 0 || bytes.empty()) return false;
        const auto translated = address_space.translate_range(
            guest_address, bytes.size(), memory::Access::Write, ram);
        if (translated.result == memory::MemoryResult::Ok)
            return ram.write(translated.physical_address, bytes) == memory::MemoryResult::Ok;
        if (ram.check_access(guest_address, bytes.size(), memory::Access::Write) ==
            memory::MemoryResult::Ok)
            return ram.write(guest_address, bytes) == memory::MemoryResult::Ok;
        return false;
    }

    // ExAllocatePool / ExAllocatePoolWithTag use the Xenon PPC ABI:
    // r3=PoolType, r4=NumberOfBytes, r5=Tag (tagged variant).
    // Only pool classes with matching allocator guarantees are accepted.
    static std::optional<std::uint32_t> allocate_guest_pool(
        KernelRuntime& self, std::uint32_t pool_type, std::uint32_t bytes,
        std::optional<std::uint32_t> tag) noexcept {
        if (!self.heap_ || !self.heap_->valid() || bytes == 0U)
            return std::nullopt;
        std::uint32_t alignment = 16U;
        if (pool_type == 4U) alignment = 128U; // cache-aligned pool
        else if (pool_type != 0U && pool_type != 1U)
            return std::nullopt; // contiguous/reserved classes are not emulated
        const auto address = self.heap_->allocate(bytes, alignment);
        if (!address) return std::nullopt;
        try {
            if (!self.pool_allocations_.emplace(*address, bytes).second) {
                (void)self.heap_->release(*address);
                return std::nullopt;
            }
            if (tag && !self.tagged_allocations_.emplace(
                    *address, std::pair<std::uint32_t,std::uint32_t>{bytes, *tag}).second) {
                self.pool_allocations_.erase(*address);
                (void)self.heap_->release(*address);
                return std::nullopt;
            }
        } catch (...) {
            self.pool_allocations_.erase(*address);
            self.tagged_allocations_.erase(*address);
            (void)self.heap_->release(*address);
            return std::nullopt;
        }
        return address;
    }

    static void guest_ex_allocate_pool_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto pool_type = static_cast<std::uint32_t>(state.gpr[3]);
        const auto bytes = static_cast<std::uint32_t>(state.gpr[4]);
        const auto address = allocate_guest_pool(self, pool_type, bytes, std::nullopt);
        state.gpr[3] = address ? *address : 0U;
    }

    static void guest_ex_allocate_pool_with_tag_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto pool_type = static_cast<std::uint32_t>(state.gpr[3]);
        const auto bytes = static_cast<std::uint32_t>(state.gpr[4]);
        const auto tag = static_cast<std::uint32_t>(state.gpr[5]);
        const auto address = allocate_guest_pool(self, pool_type, bytes, tag);
        state.gpr[3] = address ? *address : 0U;
    }

    static void guest_ex_free_pool_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        const auto address = static_cast<std::uint32_t>(state.gpr[3]);
        if (!self.heap_ || address == 0U) return;
        const auto allocation = self.pool_allocations_.find(address);
        if (allocation == self.pool_allocations_.end()) return;
        if (self.heap_->release(address)) {
            self.pool_allocations_.erase(allocation);
            self.tagged_allocations_.erase(address);
        }
    }

    [[nodiscard]] std::size_t pool_allocation_count() const noexcept {
        return pool_allocations_.size();
    }

    static void guest_xconfig_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& runtime = *static_cast<KernelRuntime*>(opaque);
        if (!runtime.thread_ram_ || !runtime.thread_address_space_) {
            state.gpr[3] = 0xC0000001U;
            return;
        }
        const auto category = static_cast<std::uint16_t>(state.gpr[3]);
        const auto setting = static_cast<std::uint16_t>(state.gpr[4]);
        const auto buffer = static_cast<std::uint32_t>(state.gpr[5]);
        const auto buffer_size = static_cast<std::uint16_t>(state.gpr[6]);
        const auto required_size_ptr = static_cast<std::uint32_t>(state.gpr[7]);

        std::array<std::uint8_t, 4> value{};
        std::size_t value_size = 0;
        if (category == 0x0002U && setting == 0x0002U) {
            value = {0x00, 0x00, 0x10, 0x00}; // secured AV region
            value_size = 4;
        } else if (category == 0x0003U) {
            switch (setting) {
            case 0x0001: case 0x0002: case 0x0003: case 0x0004:
            case 0x0005: case 0x0006: case 0x0007:
            case 0x000C:
                value_size = 4; // time-zone and retail flags default to zero
                break;
            case 0x0009:
                value = {0x00, 0x00, 0x00, 0x09}; // Portuguese
                value_size = 4;
                break;
            case 0x000A:
                value = {0x00, 0x04, 0x00, 0x00}; // 480p/video flags
                value_size = 4;
                break;
            case 0x000E:
                value[0] = 13U; // Brazil
                value_size = 1;
                break;
            default:
                state.gpr[3] = 0xC000000FU; // STATUS_INVALID_PARAMETER_2
                return;
            }
        } else {
            state.gpr[3] = 0xC000000DU; // STATUS_INVALID_PARAMETER_1
            return;
        }

        if (buffer == 0) {
            if (buffer_size != 0) {
                state.gpr[3] = 0xC000000DU; // invalid buffer argument
                return;
            }
        } else {
            if (buffer_size < value_size) {
                state.gpr[3] = 0xC0000023U; // STATUS_BUFFER_TOO_SMALL
                return;
            }
            if (!write_guest_bytes(buffer,
                    std::span<const std::uint8_t>(value.data(), value_size),
                    *runtime.thread_address_space_, *runtime.thread_ram_)) {
                state.gpr[3] = 0xC0000005U; // STATUS_ACCESS_VIOLATION
                return;
            }
        }
        if (required_size_ptr != 0 &&
            !write_guest_u32(required_size_ptr, static_cast<std::uint32_t>(value_size),
                *runtime.thread_address_space_, *runtime.thread_ram_)) {
            state.gpr[3] = 0xC0000005U;
            return;
        }
        state.gpr[3] = 0; // STATUS_SUCCESS
    }

    static void guest_create_thread_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& runtime = *static_cast<KernelRuntime*>(opaque);
        if (!runtime.thread_heap_ || !runtime.thread_ram_ ||
            !runtime.thread_address_space_ || !runtime.thread_heap_->valid()) {
            state.gpr[3] = 0xC0000001U; // STATUS_UNSUCCESSFUL
            return;
        }

        // The boot thread may not yet be represented in the cooperative
        // scheduler. Adopt it before creating a child so later yields can
        // restore the caller instead of replacing its live CPU context.
        if (!runtime.threads_.current_id() &&
            !runtime.adopt_current_guest_thread(state, 16U)) {
            state.gpr[3] = 0xC0000017U; // STATUS_NO_MEMORY
            return;
        }

        const auto handle_out = state.gpr[3];
        const auto requested_stack = state.gpr[4];
        const auto thread_id_out = state.gpr[5];
        // Xbox 360 ExCreateThread ABI:
        // r6=XapiThreadStartup, r7=StartAddress, r8=StartContext,
        // r9=CreationFlags. The processor is not an argument here.
        const auto xapi_startup = state.gpr[6];
        const auto start_routine = state.gpr[7];
        const auto start_context = state.gpr[8];
        const auto creation_flags = state.gpr[9];
        constexpr std::uint32_t page_size =
            static_cast<std::uint32_t>(memory::PhysicalMemory::page_size);
        // Xenia's MmCreateKernelStack aligns the stack extent to 4 KiB;
        // stacks whose size has no 4 KiB remainder in the 64 KiB nibble
        // use 64 KiB base alignment, otherwise 4 KiB base alignment.
        constexpr std::uint32_t minimum_stack = 16U * 1024U;
        const std::uint32_t default_stack = runtime.default_guest_stack_size_;
        constexpr std::uint32_t maximum_stack = 16U * 1024U * 1024U;

        if (start_routine == 0 || start_routine > UINT32_MAX ||
            xapi_startup > UINT32_MAX || creation_flags != 0 ||
            requested_stack > maximum_stack ||
            (handle_out == 0 && thread_id_out == 0)) {
            state.gpr[3] = 0xC000000DU; // STATUS_INVALID_PARAMETER
            return;
        }
        std::uint64_t stack_size64 = requested_stack == 0
            ? default_stack : requested_stack;
        stack_size64 = (stack_size64 + page_size - 1U) &
            ~static_cast<std::uint64_t>(page_size - 1U);
        stack_size64 = (std::max)(stack_size64,
            static_cast<std::uint64_t>(minimum_stack));
        if (stack_size64 > maximum_stack) {
            state.gpr[3] = 0xC000000DU;
            return;
        }
        const auto stack_size = static_cast<std::uint32_t>(stack_size64);
        const auto executable_entry = xapi_startup != 0 ? xapi_startup : start_routine;
        if (runtime.thread_address_space_->translate_range(
                executable_entry, 4, memory::Access::Execute,
                *runtime.thread_ram_).result != memory::MemoryResult::Ok ||
            (xapi_startup != 0 &&
             runtime.thread_address_space_->translate_range(
                start_routine, 4, memory::Access::Execute,
                *runtime.thread_ram_).result != memory::MemoryResult::Ok)) {
            state.gpr[3] = 0xC0000005U; // STATUS_ACCESS_VIOLATION
            return;
        }

        std::uint64_t handle_physical = 0;
        std::uint64_t id_physical = 0;
        if ((handle_out != 0 && !translate_guest_write(handle_out,
                handle_physical, *runtime.thread_address_space_, *runtime.thread_ram_)) ||
            (thread_id_out != 0 && !translate_guest_write(thread_id_out,
                id_physical, *runtime.thread_address_space_, *runtime.thread_ram_))) {
            state.gpr[3] = 0xC0000005U; // STATUS_ACCESS_VIOLATION
            return;
        }

        // Give every stack a distinct virtual range derived from its
        // actual physical allocation. Using heap_->base() here aliases all
        // guest thread stacks at one VA and makes the second creation fail.
        const std::uint32_t stack_alignment =
            (stack_size & 0xF000U) != 0U ? page_size : 64U * 1024U;
        const auto physical_base = runtime.thread_heap_->allocate(
            stack_size, stack_alignment);
        if (!physical_base) {
            state.gpr[3] = 0xC0000017U; // STATUS_NO_MEMORY
            return;
        }
        // Find a free guest stack window independently of its physical
        // backing. Physical heap placement must not dictate a virtual address.
        const auto virtual_base_candidate =
            runtime.find_guest_stack_virtual_base(stack_size,
                *runtime.thread_address_space_);
        if (!virtual_base_candidate) {
            (void)runtime.thread_heap_->release(*physical_base);
            state.gpr[3] = 0xC0000017U;
            return;
        }
        const auto virtual_base = *virtual_base_candidate;
        std::vector<memory::AddressSpace::PageMapping> stack_mappings;
        try {
            stack_mappings.reserve(stack_size / page_size);
            for (std::uint32_t offset = 0; offset < stack_size; offset += page_size)
                stack_mappings.push_back({virtual_base + offset,
                    static_cast<std::uint64_t>(*physical_base) + offset, 3U});
        } catch (...) {
            (void)runtime.thread_heap_->release(*physical_base);
            state.gpr[3] = 0xC0000017U;
            return;
        }
        if (runtime.thread_address_space_->map_pages(stack_mappings) !=
                memory::MemoryResult::Ok) {
            // AddressSpace::map_pages validates the full batch before
            // mutation. On collision it has installed nothing; unmapping
            // matching VAs here would destroy mappings owned by another
            // subsystem, so only release this attempt's physical allocation.
            (void)runtime.thread_heap_->release(*physical_base);
            state.gpr[3] = 0xC0000017U;
            return;
        }

        cpu::XenonThreadState initial{};
        const auto entry_point = xapi_startup != 0 ? xapi_startup : start_routine;
        initial.reset(entry_point);
        initial.gpr[1] = (static_cast<std::uint64_t>(virtual_base) +
            stack_size - 16U) & ~std::uint64_t{15U};
        if (xapi_startup != 0) {
            initial.gpr[3] = start_routine;
            initial.gpr[4] = start_context;
        } else {
            initial.gpr[3] = start_context;
        }
        initial.lr = runtime.thread_exit_thunk_guest_;
        const auto thread_id = runtime.create_guest_thread(initial, 16U);
        if (!thread_id) {
            (void)runtime.thread_heap_->release_mapped_pages(
                *runtime.thread_address_space_, virtual_base, *physical_base, stack_size);
            state.gpr[3] = 0xC0000017U;
            return;
        }
        // The service is noexcept: container allocation must not be allowed
        // to escape and terminate the emulator. Keep scheduler, stack mapping,
        // and ownership registry transactional if registry insertion fails.
        bool stack_registered = false;
        try {
            stack_registered = runtime.guest_thread_stacks_.emplace(*thread_id,
                GuestThreadStack{*physical_base, virtual_base, stack_size}).second;
        } catch (...) {
            stack_registered = false;
        }
        if (!stack_registered) {
            (void)runtime.threads_.discard_ready_thread(*thread_id);
            (void)runtime.thread_heap_->release_mapped_pages(
                *runtime.thread_address_space_, virtual_base, *physical_base, stack_size);
            state.gpr[3] = 0xC0000017U; // STATUS_NO_MEMORY
            return;
        }

        const std::array<std::uint8_t, 4> id_bytes{
            static_cast<std::uint8_t>(*thread_id >> 24U),
            static_cast<std::uint8_t>(*thread_id >> 16U),
            static_cast<std::uint8_t>(*thread_id >> 8U),
            static_cast<std::uint8_t>(*thread_id)};
        const bool handle_written = handle_out == 0 ||
            runtime.thread_ram_->write(handle_physical, id_bytes) ==
                memory::MemoryResult::Ok;
        const bool id_written = thread_id_out == 0 ||
            runtime.thread_ram_->write(id_physical, id_bytes) ==
                memory::MemoryResult::Ok;
        if (!handle_written || !id_written) {
            // Do not leave an unreachable runnable thread behind when the
            // guest cannot receive its handle/ID. Roll back both scheduler
            // visibility and the stack mapping as one failed API operation.
            (void)runtime.threads_.discard_ready_thread(*thread_id);
            runtime.guest_thread_stacks_.erase(*thread_id);
            (void)runtime.thread_heap_->release_mapped_pages(
                *runtime.thread_address_space_, virtual_base, *physical_base, stack_size);
            state.gpr[3] = 0xC0000005U; // STATUS_ACCESS_VIOLATION
            return;
        }
        state.gpr[3] = 0U; // STATUS_SUCCESS
    }

    static void guest_thread_exit_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& runtime = *static_cast<KernelRuntime*>(opaque);
        if (!runtime.terminate_guest_thread(state))
            state.gpr[3] = 0xC0000001U;
    }

    [[nodiscard]] static constexpr bool is_supported_pool_type(
        std::uint64_t pool_type) noexcept {
        return pool_type == 0U || pool_type == 1U ||
               pool_type == 4U || pool_type == 5U || pool_type == 6U;
    }
    [[nodiscard]] static constexpr bool is_cache_aligned_pool_type(
        std::uint64_t pool_type) noexcept {
        return pool_type == 4U || pool_type == 5U || pool_type == 6U;
    }

    [[nodiscard]] bool dispatch_service(std::uint16_t id,
        cpu::XenonThreadState& state) const noexcept {
        if (heap_ && id == allocate_pool_service_) {
            const auto pool_type = state.gpr[3];
            const auto bytes = state.gpr[4];
            // The current guest allocator implements the basic and cache-aligned
            // pool classes. Must-succeed/contiguous variants are rejected
            // until their Xbox-specific allocation guarantees are modeled.
            if (!is_supported_pool_type(pool_type) || bytes == 0 || bytes > UINT32_MAX) {
                state.gpr[3] = 0;
                return true;
            }
            const auto alignment = is_cache_aligned_pool_type(pool_type) ? 128U : 16U;
            const auto result = heap_->allocate(static_cast<std::uint32_t>(bytes), alignment);
            state.gpr[3] = result ? *result : 0U;
            return true;
        }
        if (heap_ && tagged_allocate_pool_service_ &&
            id == *tagged_allocate_pool_service_) {
            const auto pool_type = state.gpr[3];
            const auto bytes = state.gpr[4];
            if (!is_supported_pool_type(pool_type) || bytes == 0 || bytes > UINT32_MAX) {
                state.gpr[3] = 0;
                return true;
            }
            const auto alignment = is_cache_aligned_pool_type(pool_type) ? 128U : 16U;
            const auto result = heap_->allocate(static_cast<std::uint32_t>(bytes), alignment);
            if (!result) {
                state.gpr[3] = 0;
                return true;
            }
            try {
                if (!tagged_allocations_.emplace(*result,
                    std::pair<std::uint32_t,std::uint32_t>{
                        static_cast<std::uint32_t>(bytes), state.gpr[5]}).second) {
                    (void)heap_->release(*result);
                    state.gpr[3] = 0;
                    return true;
                }
            } catch (...) {
                (void)heap_->release(*result);
                state.gpr[3] = 0;
                return true;
            }
            state.gpr[3] = *result;
            return true;
        }
        if (heap_ && id == free_pool_service_) {
            const auto address = static_cast<std::uint32_t>(state.gpr[3]);
            if (heap_->release(address)) tagged_allocations_.erase(address);
            return true;
        }
        if (virtual_memory_service_ && id == *virtual_memory_service_) {
            guest_nt_allocate_virtual_memory_service(state, const_cast<KernelRuntime*>(this));
            return true;
        }
        const auto context_it = context_services_.find(id);
        if (context_it != context_services_.end()) {
            context_it->second.handler(state, context_it->second.context);
            return true;
        }
        const auto it = services_.find(id);
        if (it == services_.end()) return false;
        it->second(state);
        return true;
    }

    [[nodiscard]] bool read_guest_u32(std::uint64_t address,
        std::uint32_t& value) const noexcept {
        if (!thread_ram_ || !thread_address_space_) return false;
        const auto translated = thread_address_space_->translate_range(
            address, 4, memory::Access::Read, *thread_ram_);
        if (translated.result != memory::MemoryResult::Ok) return false;
        std::array<std::uint8_t,4> bytes{};
        if (thread_ram_->read(translated.physical_address, bytes) != memory::MemoryResult::Ok)
            return false;
        value = (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
        return true;
    }
    [[nodiscard]] bool write_guest_u32(std::uint64_t address,
        std::uint32_t value) const noexcept {
        if (!thread_ram_ || !thread_address_space_) return false;
        const auto translated = thread_address_space_->translate_range(
            address, 4, memory::Access::Write, *thread_ram_);
        if (translated.result != memory::MemoryResult::Ok) return false;
        const std::array<std::uint8_t,4> bytes{
            static_cast<std::uint8_t>(value >> 24U),
            static_cast<std::uint8_t>(value >> 16U),
            static_cast<std::uint8_t>(value >> 8U),
            static_cast<std::uint8_t>(value)};
        return thread_ram_->write(translated.physical_address, bytes) == memory::MemoryResult::Ok;
    }
    static void guest_nt_allocate_virtual_memory_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        constexpr std::uint32_t status_success = 0x00000000U;
        constexpr std::uint32_t status_invalid_parameter = 0xC000000DU;
        constexpr std::uint32_t status_no_memory = 0xC0000017U;
        constexpr std::uint32_t status_access_denied = 0xC0000022U;
        constexpr std::uint32_t mem_commit = 0x00001000U;
        constexpr std::uint32_t mem_reserve = 0x00002000U;
        constexpr std::uint32_t mem_top_down = 0x00100000U;
        constexpr std::uint32_t mem_private = 0x00020000U;
        constexpr std::uint32_t mem_nozero = 0x00800000U;
        constexpr std::uint32_t mem_heap = 0x40000000U;
        constexpr std::uint32_t mem_large_pages = 0x20000000U;
        constexpr std::uint32_t mem_16mb_pages = 0x80000000U;
        constexpr std::uint32_t mem_reset = 0x00080000U;
        constexpr std::uint32_t page_readonly = 0x02U;
        constexpr std::uint32_t page_readwrite = 0x04U;
        constexpr std::uint32_t page_execute = 0x10U;
        constexpr std::uint32_t page_execute_read = 0x20U;
        constexpr std::uint32_t page_execute_readwrite = 0x40U;
        auto fail = [&](std::uint32_t status) { state.gpr[3] = status; };
        // Xenon is a 32-bit guest: PowerPC load-immediate sequences may
        // leave guest pointers sign-extended in the host's 64-bit GPR slots.
        // Normalize pointer arguments before address-space translation.
        const auto base_address_pointer = static_cast<std::uint32_t>(state.gpr[4]);
        const auto region_size_pointer = static_cast<std::uint32_t>(state.gpr[6]);
        if (!self.virtual_memory_heap_ || !self.thread_ram_ ||
            !self.thread_address_space_ ||
            static_cast<std::uint32_t>(state.gpr[3]) != 0xFFFFFFFFU ||
            state.gpr[5] != 0 || base_address_pointer == 0 || region_size_pointer == 0) {
            fail(status_invalid_parameter); return;
        }
        std::uint32_t requested_base = 0, requested_size = 0;
        if (!self.read_guest_u32(base_address_pointer, requested_base) ||
            !self.read_guest_u32(region_size_pointer, requested_size) || requested_size == 0 ||
            requested_size > 64U * 1024U * 1024U) {
            fail(status_invalid_parameter); return;
        }
        const auto allocation = static_cast<std::uint32_t>(state.gpr[7]);
        if ((allocation & (mem_commit | mem_reserve | mem_reset)) == 0 ||
            (allocation & mem_reset) != 0 || (allocation & mem_16mb_pages) != 0 ||
            (allocation & ~(mem_commit | mem_reserve | mem_top_down |
                           mem_private | mem_nozero | mem_large_pages | mem_heap)) != 0) {
            fail(status_invalid_parameter); return;
        }
        const auto protection = static_cast<std::uint32_t>(state.gpr[8]);
        std::uint8_t permissions = 0;
        if (protection == page_readonly) permissions = 1U;
        else if (protection == page_readwrite) permissions = 3U;
        else if (protection == page_execute) permissions = 4U;
        else if (protection == page_execute_read) permissions = 5U;
        else if (protection == page_execute_readwrite) permissions = 7U;
        else { fail(status_access_denied); return; }
        constexpr std::uint32_t page = static_cast<std::uint32_t>(memory::PhysicalMemory::page_size);
        // X_MEM_LARGE_PAGES selects 64 KiB granularity for allocations whose
        // base is chosen by the kernel. A caller-supplied base uses the page
        // size of its existing guest heap (4 KiB in this runtime).
        const std::uint32_t allocation_page =
            requested_base == 0 && (allocation & mem_large_pages) != 0
                ? 64U * 1024U : page;
        const std::uint64_t rounded64 =
            (static_cast<std::uint64_t>(requested_size) + allocation_page - 1U) &
            ~(static_cast<std::uint64_t>(allocation_page) - 1U);
        if (rounded64 == 0 || rounded64 > 64U * 1024U * 1024U) {
            fail(status_invalid_parameter); return;
        }
        const auto rounded = static_cast<std::uint32_t>(rounded64);

        // MEM_COMMIT against an existing reservation maps only the requested
        // pages. Already committed pages remain intact; decommitted pages
        // reuse their original physical backing instead of allocating a second
        // heap block.
        if ((allocation & mem_commit) != 0U && (allocation & mem_reserve) == 0U) {
            if (requested_base == 0U) { fail(status_invalid_parameter); return; }
            const auto commit_base = requested_base & ~(page - 1U);
            const auto offset = static_cast<std::uint64_t>(requested_base) - commit_base;
            const auto span = offset + requested_size;
            if (span > std::numeric_limits<std::uint32_t>::max()) {
                fail(status_invalid_parameter); return;
            }
            const auto commit_size64 = (span + page - 1U) & ~(static_cast<std::uint64_t>(page) - 1U);
            if (commit_size64 == 0U || commit_size64 > std::numeric_limits<std::uint32_t>::max() ||
                static_cast<std::uint64_t>(commit_base) + commit_size64 > 0x100000000ULL) {
                fail(status_invalid_parameter); return;
            }
            const auto commit_size = static_cast<std::uint32_t>(commit_size64);
            auto owner_it = self.virtual_allocations_.upper_bound(commit_base);
            if (owner_it == self.virtual_allocations_.begin()) {
                fail(status_invalid_parameter); return;
            }
            --owner_it;
            const auto owner_base = owner_it->first;
            const auto owner_end = static_cast<std::uint64_t>(owner_base) + owner_it->second.size;
            if (commit_base < owner_base ||
                static_cast<std::uint64_t>(commit_base) + commit_size > owner_end) {
                fail(status_invalid_parameter); return;
            }
            std::vector<memory::AddressSpace::PageMapping> new_pages;
            try {
                new_pages.reserve(commit_size / page);
                for (std::uint32_t offset_in_range = 0; offset_in_range < commit_size;
                     offset_in_range += page) {
                    const auto va = static_cast<std::uint64_t>(commit_base) + offset_in_range;
                    const auto expected_pa = static_cast<std::uint64_t>(owner_it->second.physical_base) +
                        (va - owner_base);
                    const auto existing = self.thread_address_space_->query_page_mapping(va);
                    if (existing) {
                        if (existing->physical_address != expected_pa) {
                            fail(status_access_denied); return;
                        }
                        continue;
                    }
                    if (self.thread_address_space_->has_page_mapping(va)) {
                        fail(status_access_denied); return;
                    }
                    new_pages.push_back({va, expected_pa, permissions});
                }
            } catch (...) {
                fail(status_no_memory); return;
            }
            if ((allocation & mem_nozero) == 0U) {
                std::array<std::uint8_t, memory::PhysicalMemory::page_size> zeroes{};
                for (const auto& mapping : new_pages) {
                    if (self.thread_ram_->write(mapping.physical_address, zeroes) !=
                        memory::MemoryResult::Ok) {
                        fail(status_no_memory); return;
                    }
                }
            }
            if (self.thread_address_space_->map_pages(new_pages) != memory::MemoryResult::Ok) {
                fail(status_no_memory); return;
            }
            if (!self.write_guest_u32(base_address_pointer, commit_base) ||
                !self.write_guest_u32(region_size_pointer, commit_size)) {
                fail(status_invalid_parameter); return;
            }
            fail(status_success);
            return;
        }

        std::uint32_t base = requested_base == 0 ? 0U : (requested_base & ~(page - 1U));
        if (base == 0) {
            constexpr std::uint32_t low = 0x70000000U;
            constexpr std::uint32_t high = 0x7F000000U;
            bool found = false;
            if ((allocation & mem_top_down) != 0) {
                for (std::uint64_t candidate = high; candidate >= low + rounded; candidate -= allocation_page) {
                    const auto start = static_cast<std::uint32_t>(candidate - rounded);
                    bool free = true;
                    for (std::uint32_t off = 0; off < rounded; off += page)
                        if (self.thread_address_space_->has_page_mapping(static_cast<std::uint64_t>(start) + off)) { free = false; break; }
                    if (free) { base = start; found = true; break; }
                    if (candidate < low + rounded + allocation_page) break;
                }
            } else {
                for (std::uint64_t candidate = low; candidate + rounded <= high; candidate += allocation_page) {
                    bool free = true;
                    for (std::uint32_t off = 0; off < rounded; off += page)
                        if (self.thread_address_space_->has_page_mapping(candidate + off)) { free = false; break; }
                    if (free) { base = static_cast<std::uint32_t>(candidate); found = true; break; }
                }
            }
            if (!found) { fail(status_no_memory); return; }
        } else {
            if (static_cast<std::uint64_t>(base) + rounded > 0x100000000ULL) {
                fail(status_invalid_parameter); return;
            }
            for (std::uint32_t off = 0; off < rounded; off += page)
                if (self.thread_address_space_->has_page_mapping(static_cast<std::uint64_t>(base) + off)) {
                    fail(status_access_denied); return;
                }
        }
        const auto physical = self.virtual_memory_heap_->allocate_mapped_pages(
            *self.thread_address_space_, base, rounded, permissions);
        if (!physical) { fail(status_no_memory); return; }
        if ((allocation & mem_nozero) == 0) {
            std::array<std::uint8_t, memory::PhysicalMemory::page_size> zeroes{};
            bool zeroed = true;
            for (std::uint32_t offset = 0; offset < rounded;
                 offset += static_cast<std::uint32_t>(zeroes.size())) {
                if (self.thread_ram_->write(
                        static_cast<std::uint64_t>(*physical) + offset, zeroes) !=
                    memory::MemoryResult::Ok) {
                    zeroed = false;
                    break;
                }
            }
            if (!zeroed) {
                (void)self.virtual_memory_heap_->release_mapped_pages(
                    *self.thread_address_space_, base, *physical, rounded);
                fail(status_no_memory); return;
            }
        }
        try {
            if (!self.virtual_allocations_.emplace(
                    base, GuestVirtualAllocation{*physical, rounded, permissions}).second) {
                (void)self.virtual_memory_heap_->release_mapped_pages(
                    *self.thread_address_space_, base, *physical, rounded);
                fail(status_no_memory); return;
            }
        } catch (...) {
            (void)self.virtual_memory_heap_->release_mapped_pages(
                *self.thread_address_space_, base, *physical, rounded);
            fail(status_no_memory); return;
        }
        if (!self.write_guest_u32(base_address_pointer, base) ||
            !self.write_guest_u32(region_size_pointer, rounded)) {
            self.virtual_allocations_.erase(base);
            (void)self.virtual_memory_heap_->release_mapped_pages(
                *self.thread_address_space_, base, *physical, rounded);
            fail(status_access_denied); return;
        }
        fail(status_success);
    }

    static void guest_nt_query_virtual_memory_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        constexpr std::uint32_t status_success = 0x00000000U;
        constexpr std::uint32_t status_invalid_parameter = 0xC000000DU;
        constexpr std::uint32_t status_access_violation = 0xC0000005U;
        constexpr std::uint32_t mem_commit = 0x00001000U;
        constexpr std::uint32_t mem_reserve = 0x00002000U;
        constexpr std::uint32_t mem_private = 0x00020000U;
        constexpr std::uint32_t page_noaccess = 0x01U;
        constexpr std::uint32_t page_readonly = 0x02U;
        constexpr std::uint32_t page_readwrite = 0x04U;
        constexpr std::uint32_t page_execute = 0x10U;
        constexpr std::uint32_t page_execute_read = 0x20U;
        constexpr std::uint32_t page_execute_readwrite = 0x40U;
        constexpr std::uint32_t page_size = static_cast<std::uint32_t>(memory::AddressSpace::page_size);
        if (!self.virtual_memory_heap_ || !self.thread_ram_ ||
            !self.thread_address_space_ ||
            state.gpr[3] > std::numeric_limits<std::uint32_t>::max() ||
            state.gpr[4] > std::numeric_limits<std::uint32_t>::max()) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto query_address = static_cast<std::uint32_t>(state.gpr[3]);
        const auto output_address = static_cast<std::uint32_t>(state.gpr[4]);
        if (query_address == 0U || output_address == 0U || (output_address & 3U) != 0U) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto allocation_it = self.virtual_allocations_.upper_bound(query_address);
        if (allocation_it == self.virtual_allocations_.begin()) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto owner = std::prev(allocation_it);
        const auto allocation_base = owner->first;
        const auto allocation_end = static_cast<std::uint64_t>(allocation_base) + owner->second.size;
        if (query_address < allocation_base || query_address >= allocation_end) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto page_base = query_address & ~(page_size - 1U);
        const auto page_state = [&self](std::uint64_t address, bool& committed,
                                         std::uint8_t& permissions) noexcept {
            const auto mapping = self.thread_address_space_->query_page_mapping(address);
            if (mapping) {
                committed = true;
                permissions = mapping->permissions;
                return true;
            }
            // A BAT mapping may hide the software page-table entry. It is not
            // safe to report such a page as merely reserved.
            if (self.thread_address_space_->has_page_mapping(address)) return false;
            committed = false;
            permissions = 0U;
            return true;
        };
        bool committed = false;
        std::uint8_t permissions = 0U;
        if (!page_state(page_base, committed, permissions)) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        std::uint64_t region_base = page_base;
        std::uint64_t region_end = static_cast<std::uint64_t>(page_base) + page_size;
        while (region_base > allocation_base) {
            bool previous_committed = false;
            std::uint8_t previous_permissions = 0U;
            if (!page_state(region_base - page_size, previous_committed, previous_permissions) ||
                previous_committed != committed ||
                (committed && previous_permissions != permissions)) break;
            region_base -= page_size;
        }
        while (region_end < allocation_end) {
            bool next_committed = false;
            std::uint8_t next_permissions = 0U;
            if (!page_state(region_end, next_committed, next_permissions) ||
                next_committed != committed ||
                (committed && next_permissions != permissions)) break;
            region_end += page_size;
        }
        const auto to_protection = [](std::uint8_t access) noexcept -> std::uint32_t {
            if ((access & 4U) != 0U)
                return (access & 2U) != 0U ? page_execute_readwrite :
                       (access & 1U) != 0U ? page_execute_read : page_execute;
            if ((access & 2U) != 0U) return page_readwrite;
            if ((access & 1U) != 0U) return page_readonly;
            return page_noaccess;
        };
        const auto output = static_cast<std::uint64_t>(output_address);
        if (output > 0xFFFFFFFFULL - 27U ||
            !can_write_guest_bytes(output, 28U, *self.thread_address_space_, *self.thread_ram_)) {
            state.gpr[3] = status_access_violation; return;
        }
        // X_MEMORY_BASIC_INFORMATION is seven big-endian ULONG fields.
        // A decommitted page remains part of its allocation: report RESERVE,
        // with no current protection, rather than misreporting it as invalid.
        const std::array<std::uint32_t,7> fields{{
            static_cast<std::uint32_t>(region_base), allocation_base,
            to_protection(owner->second.permissions),
            static_cast<std::uint32_t>(region_end - region_base),
            committed ? mem_commit : mem_reserve,
            committed ? to_protection(permissions) : 0U,
            mem_private}};
        std::array<std::uint8_t,28> bytes{};
        for (std::size_t i = 0; i < fields.size(); ++i) {
            bytes[i * 4U] = static_cast<std::uint8_t>(fields[i] >> 24U);
            bytes[i * 4U + 1U] = static_cast<std::uint8_t>(fields[i] >> 16U);
            bytes[i * 4U + 2U] = static_cast<std::uint8_t>(fields[i] >> 8U);
            bytes[i * 4U + 3U] = static_cast<std::uint8_t>(fields[i]);
        }
        const auto translated = self.thread_address_space_->translate_range(
            output, bytes.size(), memory::Access::Write, *self.thread_ram_);
        if (translated.result != memory::MemoryResult::Ok ||
            self.thread_ram_->write(translated.physical_address, bytes) != memory::MemoryResult::Ok) {
            state.gpr[3] = status_access_violation; return;
        }
        state.gpr[3] = status_success;
    }

    static void guest_nt_protect_virtual_memory_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        constexpr std::uint32_t status_success = 0x00000000U;
        constexpr std::uint32_t status_invalid_parameter = 0xC000000DU;
        constexpr std::uint32_t status_access_denied = 0xC0000022U;
        constexpr std::uint32_t page_noaccess = 0x01U;
        constexpr std::uint32_t page_readonly = 0x02U;
        constexpr std::uint32_t page_readwrite = 0x04U;
        constexpr std::uint32_t page_execute = 0x10U;
        constexpr std::uint32_t page_execute_read = 0x20U;
        constexpr std::uint32_t page_execute_readwrite = 0x40U;
        if (!self.thread_ram_ || !self.thread_address_space_ ||
            state.gpr[7] != 0U || state.gpr[3] == 0U || state.gpr[4] == 0U) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        std::uint32_t requested_base = 0U, requested_size = 0U;
        if (!self.read_guest_u32(state.gpr[3], requested_base) ||
            !self.read_guest_u32(state.gpr[4], requested_size) || requested_size == 0U) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto protection = static_cast<std::uint32_t>(state.gpr[5]);
        // Guest permission bits are read=1, write=2 and execute=4. Keep the
        // Windows/Xbox PAGE_* values explicit rather than treating their
        // numeric values as an access mask.
        std::uint8_t permissions = 0U;
        if (protection == page_noaccess) permissions = 0U;
        else if (protection == page_readonly) permissions = 1U;
        else if (protection == page_readwrite) permissions = 3U;
        else if (protection == page_execute) permissions = 4U;
        else if (protection == page_execute_read) permissions = 5U;
        else if (protection == page_execute_readwrite) permissions = 7U;
        else { state.gpr[3] = status_access_denied; return; }

        constexpr std::uint32_t page = static_cast<std::uint32_t>(memory::AddressSpace::page_size);
        const auto base = requested_base & ~(page - 1U);
        const auto offset = requested_base - base;
        const auto span64 = static_cast<std::uint64_t>(offset) + requested_size;
        if (span64 > std::numeric_limits<std::uint32_t>::max()) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto rounded64 = (span64 + page - 1U) & ~(static_cast<std::uint64_t>(page) - 1U);
        if (rounded64 == 0U || rounded64 > std::numeric_limits<std::uint32_t>::max() ||
            static_cast<std::uint64_t>(base) + rounded64 > 0x100000000ULL) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto rounded = static_cast<std::uint32_t>(rounded64);
        const auto allocation = self.virtual_allocations_.upper_bound(base);
        if (allocation == self.virtual_allocations_.begin()) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto owner = std::prev(allocation);
        const auto allocation_end = static_cast<std::uint64_t>(owner->first) + owner->second.size;
        if (base < owner->first || static_cast<std::uint64_t>(base) + rounded > allocation_end) {
            state.gpr[3] = status_invalid_parameter; return;
        }

        const auto overlaps = [base, rounded](std::uint64_t address) {
            return address < static_cast<std::uint64_t>(base) + rounded &&
                   address + 4U > base;
        };
        const auto old_pointer_value = state.gpr[6];
        if (old_pointer_value > std::numeric_limits<std::uint32_t>::max()) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        const auto old_ptr = static_cast<std::uint32_t>(old_pointer_value);
        const auto word_ranges_overlap = [](std::uint64_t left, std::uint64_t right) {
            return left < right + 4U && right < left + 4U;
        };
        const bool output_alias =
            word_ranges_overlap(state.gpr[3], state.gpr[4]) ||
            (old_ptr != 0U &&
             (word_ranges_overlap(state.gpr[3], old_ptr) ||
              word_ranges_overlap(state.gpr[4], old_ptr)));
        const bool unaligned_output =
            ((state.gpr[3] | state.gpr[4] | old_ptr) & 3U) != 0U;
        if (output_alias || unaligned_output ||
            overlaps(state.gpr[3]) || overlaps(state.gpr[4]) ||
            (old_ptr != 0U && overlaps(old_ptr)) ||
            !can_write_guest_bytes(state.gpr[3], 4U, *self.thread_address_space_, *self.thread_ram_) ||
            !can_write_guest_bytes(state.gpr[4], 4U, *self.thread_address_space_, *self.thread_ram_) ||
            (old_ptr != 0U && !can_write_guest_bytes(
                old_ptr, 4U, *self.thread_address_space_, *self.thread_ram_))) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        std::uint8_t old_permissions = 0U;
        if (!self.thread_address_space_->protect_range(base, rounded, permissions, old_permissions)) {
            state.gpr[3] = status_access_denied; return;
        }
        const auto old_protection = (old_permissions & 4U) != 0U ?
            ((old_permissions & 2U) != 0U ? page_execute_readwrite :
             (old_permissions & 1U) != 0U ? page_execute_read : page_execute) :
            (old_permissions == 0U ? page_noaccess :
             (old_permissions & 2U) != 0U ? page_readwrite : page_readonly);
        if (!self.write_guest_u32(state.gpr[3], base) ||
            !self.write_guest_u32(state.gpr[4], rounded) ||
            (old_ptr != 0U && !self.write_guest_u32(old_ptr, old_protection))) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        state.gpr[3] = status_success;
    }

    static void guest_nt_free_virtual_memory_service(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        constexpr std::uint32_t status_success = 0x00000000U;
        constexpr std::uint32_t status_invalid_parameter = 0xC000000DU;
        constexpr std::uint32_t status_access_violation = 0xC0000005U;
        constexpr std::uint32_t status_memory_not_allocated = 0xC00000A0U;
        constexpr std::uint32_t status_no_memory = 0xC0000017U;
        constexpr std::uint32_t mem_decommit = 0x00004000U;
        constexpr std::uint32_t mem_release = 0x00008000U;
        constexpr std::uint32_t page = static_cast<std::uint32_t>(memory::AddressSpace::page_size);
        // ABI: BaseAddress*, RegionSize*, FreeType, DebugMemory.
        if (!self.virtual_memory_heap_ || !self.thread_ram_ ||
            !self.thread_address_space_ || state.gpr[6] != 0U ||
            state.gpr[3] == 0U || state.gpr[4] == 0U ||
            state.gpr[3] == state.gpr[4]) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        std::uint32_t requested_base = 0U, requested_size = 0U;
        if (!self.read_guest_u32(state.gpr[3], requested_base) ||
            !self.read_guest_u32(state.gpr[4], requested_size)) {
            state.gpr[3] = status_access_violation; return;
        }
        if (requested_base == 0U) {
            state.gpr[3] = status_memory_not_allocated; return;
        }
        const auto free_type = static_cast<std::uint32_t>(state.gpr[5]);
        if (free_type != mem_decommit && free_type != mem_release) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        if (free_type == mem_release && requested_size != 0U) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        auto allocation = self.virtual_allocations_.upper_bound(requested_base);
        if (allocation == self.virtual_allocations_.begin()) {
            state.gpr[3] = status_invalid_parameter; return;
        }
        --allocation;
        const auto allocation_base = allocation->first;
        const auto allocation_size = allocation->second.size;
        const auto allocation_end = static_cast<std::uint64_t>(allocation_base) + allocation_size;
        const auto overlaps_allocation = [](std::uint64_t address,
                                             std::uint64_t base_address,
                                             std::uint64_t size) {
            return address < base_address + size && address + 4U > base_address;
        };
        if (overlaps_allocation(state.gpr[3], allocation_base, allocation_size) ||
            overlaps_allocation(state.gpr[4], allocation_base, allocation_size) ||
            !can_write_guest_bytes(state.gpr[3], 4U, *self.thread_address_space_, *self.thread_ram_) ||
            !can_write_guest_bytes(state.gpr[4], 4U, *self.thread_address_space_, *self.thread_ram_)) {
            state.gpr[3] = status_access_violation; return;
        }

        std::uint32_t result_base = allocation_base;
        std::uint32_t result_size = allocation_size;
        if (free_type == mem_decommit) {
            if (requested_size == 0U || requested_base >= allocation_end) {
                state.gpr[3] = status_invalid_parameter; return;
            }
            const auto page_base = requested_base & ~(page - 1U);
            const auto offset = static_cast<std::uint64_t>(requested_base) - page_base;
            const auto span = offset + requested_size;
            if (span > std::numeric_limits<std::uint32_t>::max()) {
                state.gpr[3] = status_invalid_parameter; return;
            }
            const auto rounded64 = (span + page - 1U) & ~(static_cast<std::uint64_t>(page) - 1U);
            if (rounded64 == 0U || static_cast<std::uint64_t>(page_base) + rounded64 > allocation_end ||
                page_base < allocation_base) {
                state.gpr[3] = status_invalid_parameter; return;
            }
            const auto rounded = static_cast<std::uint32_t>(rounded64);
            std::vector<memory::AddressSpace::PageMapping> mappings;
            try {
                mappings.reserve(rounded / page);
                for (std::uint32_t offset_in_range = 0; offset_in_range < rounded;
                     offset_in_range += page) {
                    const auto va = static_cast<std::uint64_t>(page_base) + offset_in_range;
                    const auto mapping = self.thread_address_space_->query_page_mapping(va);
                    const auto expected_pa = static_cast<std::uint64_t>(allocation->second.physical_base) +
                        (va - allocation_base);
                    if (!mapping || mapping->physical_address != expected_pa) {
                        state.gpr[3] = status_invalid_parameter; return;
                    }
                    mappings.push_back(*mapping);
                }
            } catch (...) {
                state.gpr[3] = status_no_memory; return;
            }
            // Discard committed contents before revoking guest access. Physical
            // pages remain owned by the reservation until MEM_RELEASE.
            std::array<std::uint8_t, memory::PhysicalMemory::page_size> zeroes{};
            for (std::uint32_t offset_in_range = 0; offset_in_range < rounded;
                 offset_in_range += page) {
                const auto pa = static_cast<std::uint64_t>(allocation->second.physical_base) +
                    (static_cast<std::uint64_t>(page_base) - allocation_base) + offset_in_range;
                if (self.thread_ram_->write(pa, zeroes) != memory::MemoryResult::Ok) {
                    state.gpr[3] = status_access_violation; return;
                }
            }
            if (!self.thread_address_space_->unmap_pages_exact(mappings)) {
                state.gpr[3] = 0xC0000001U; return;
            }
            result_base = page_base;
            result_size = rounded;
        } else {
            if (requested_base != allocation_base) {
                state.gpr[3] = status_invalid_parameter; return;
            }
            if (!self.virtual_memory_heap_->release_mapped_pages(
                    *self.thread_address_space_, allocation_base,
                    allocation->second.physical_base, allocation_size)) {
                state.gpr[3] = 0xC0000001U; return;
            }
            self.virtual_allocations_.erase(allocation);
        }
        if (!self.write_guest_u32(state.gpr[3], result_base) ||
            !self.write_guest_u32(state.gpr[4], result_size)) {
            state.gpr[3] = status_access_violation; return;
        }
        state.gpr[3] = status_success;
    }

    [[nodiscard]] bool read_guest_critical_section(
        std::uint64_t address, std::array<std::uint32_t,7>& words) const noexcept {
        if (address > 0xFFFFFFE3ULL) return false;
        for (std::size_t i = 0; i < words.size(); ++i)
            if (!read_guest_u32(address + i * 4U, words[i])) return false;
        return true;
    }
    [[nodiscard]] bool write_guest_critical_section(
        std::uint64_t address, const std::array<std::uint32_t,7>& words) const noexcept {
        if (address > 0xFFFFFFE3ULL) return false;
        for (std::size_t i = 0; i < words.size(); ++i)
            if (!write_guest_u32(address + i * 4U, words[i])) return false;
        return true;
    }
    static void guest_initialize_critical_section(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        std::array<std::uint32_t,7> words{};
        words[0] = 0x01000000U; words[4] = 0xFFFFFFFFU;
        if (!self.write_guest_critical_section(state.gpr[3], words)) {
            state.gpr[3] = 0xC0000005U;
            return;
        }
        try {
            self.critical_sections_.insert(static_cast<std::uint32_t>(state.gpr[3]));
            state.gpr[3] = 0U;
        } catch (...) {
            state.gpr[3] = 0xC0000017U;
        }
    }
    static void guest_initialize_critical_section_spin(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        std::array<std::uint32_t,7> words{};
        const auto spin = static_cast<std::uint32_t>(state.gpr[4]);
        const auto rounded = std::min<std::uint32_t>((spin + 255U) >> 8U, 255U);
        words[0] = 0x01000000U | (rounded << 16U);
        words[4] = 0xFFFFFFFFU;
        if (!self.write_guest_critical_section(state.gpr[3], words)) {
            state.gpr[3] = 0xC0000005U;
            return;
        }
        try {
            self.critical_sections_.insert(static_cast<std::uint32_t>(state.gpr[3]));
            state.gpr[3] = 0U;
        } catch (...) {
            state.gpr[3] = 0xC0000017U;
        }
    }
    static void guest_enter_critical_section(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        (void)self.enter_guest_critical_section(
            static_cast<std::uint32_t>(state.gpr[3]), state);
    }
    static void guest_leave_critical_section(
        cpu::XenonThreadState& state, void* opaque) noexcept {
        auto& self = *static_cast<KernelRuntime*>(opaque);
        if (!self.leave_guest_critical_section(
                static_cast<std::uint32_t>(state.gpr[3])))
            state.gpr[3] = 0xC0000005U;
    }

    [[nodiscard]] bool release_owned_critical_sections(
        std::uint32_t thread_id) noexcept {
        for (const auto address : critical_sections_) {
            std::array<std::uint32_t, 7> words{};
            if (!read_guest_critical_section(address, words)) return false;
            if (words[6] != thread_id) continue;
            auto queue = critical_section_waiters_.find(address);
            if (queue == critical_section_waiters_.end() || queue->second.empty()) {
                words[4] = 0xFFFFFFFFU; words[5] = 0U; words[6] = 0U;
                if (!write_guest_critical_section(address, words)) return false;
                continue;
            }
            const auto next = queue->second.front();
            const auto* waiter = threads_.find(next);
            if (!waiter || waiter->status != ThreadStatus::Blocked) return false;
            words[4] = 0U; words[5] = 1U; words[6] = next;
            if (!write_guest_critical_section(address, words) ||
                !threads_.wake_timed_or_blocked(next, 0U)) return false;
            queue->second.erase(queue->second.begin());
            if (queue->second.empty()) critical_section_waiters_.erase(queue);
        }
        for (auto it = critical_section_waiters_.begin();
             it != critical_section_waiters_.end();) {
            auto& queue = it->second;
            queue.erase(std::remove(queue.begin(), queue.end(), thread_id), queue.end());
            if (queue.empty()) it = critical_section_waiters_.erase(it);
            else ++it;
        }
        return true;
    }

    static void guest_get_current_process_type_service(
        cpu::XenonThreadState& state) noexcept {
        state.gpr[3] = 1U; // X_PROCTYPE_USER, matching the retail kernel default.
    }

    [[nodiscard]] static std::string make_export_key(
        std::string_view library, std::uint16_t ordinal) {
        std::string key;
        key.reserve(library.size() + 8);
        for (const unsigned char ch : library)
            key.push_back(static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch));
        key.push_back('#');
        key.push_back(static_cast<char>(ordinal >> 8));
        key.push_back(static_cast<char>(ordinal));
        return key;
    }

    struct ContextService { ContextHandler handler{}; void* context{}; };
    std::set<std::uint32_t> alertable_apc_waiters_;
    std::map<std::uint32_t,std::deque<GuestApc>> pending_apcs_;
    std::map<std::uint32_t,cpu::XenonThreadState> active_apcs_;
    KernelHeap* heap_{};
    KernelHeap* thread_heap_{};
    memory::PhysicalMemory* thread_ram_{};
    memory::AddressSpace* thread_address_space_{};
    std::uint32_t thread_exit_thunk_guest_{};
    std::uint32_t default_guest_stack_size_{64U * 1024U};
    std::uint16_t thread_exit_service_{};
    std::optional<std::uint16_t> guest_thread_create_service_{};
    std::map<std::uint32_t, GuestThreadStack> guest_thread_stacks_;
    std::map<std::uint32_t, std::uint32_t> guest_event_objects_;
    std::map<std::uint32_t, std::uint32_t> guest_semaphore_objects_;
    std::map<std::uint32_t, std::vector<std::uint32_t>> critical_section_waiters_;
    std::set<std::uint32_t> critical_sections_;
    KernelThreadScheduler threads_{};
    KernelSynchronization synchronization_{};
    storage::GuestFileSystem guest_files_{};
    std::uint16_t allocate_pool_service_{};
    std::uint16_t free_pool_service_{};
    std::optional<std::uint16_t> tagged_allocate_pool_service_{};
    KernelHeap* virtual_memory_heap_{};
    std::optional<std::uint16_t> virtual_memory_service_{};
    std::optional<std::uint16_t> virtual_memory_free_service_{};
    std::map<std::uint32_t, GuestVirtualAllocation> virtual_allocations_;
    // address -> (allocation size, caller-supplied pool tag)
    mutable std::map<std::uint32_t,std::pair<std::uint32_t,std::uint32_t>> tagged_allocations_;
    std::map<std::uint32_t,std::uint32_t> pool_allocations_;
    std::map<std::uint16_t,Handler> services_;
    std::map<std::uint16_t,ContextService> context_services_;
    std::map<std::string,std::uint16_t> export_services_;
    std::map<std::uint32_t,std::uint16_t> thunk_services_;
    XexImportResolver imports_;
};
} // namespace onix360::kernel
