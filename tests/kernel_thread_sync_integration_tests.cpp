#include "onix360/kernel/kernel_runtime.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

    kernel::KernelRuntime no_current_runtime;
    cpu::XenonThreadState no_current_live{};
    const auto orphan_event = no_current_runtime.create_guest_event(false, false);
    const auto orphan_semaphore = no_current_runtime.create_guest_semaphore(0U, 1U);
    check(orphan_event && orphan_semaphore &&
          no_current_runtime.wait_guest_event(*orphan_event, no_current_live) ==
              kernel::WaitResult::InvalidObject &&
          no_current_runtime.wait_guest_semaphore(*orphan_semaphore, no_current_live) ==
              kernel::WaitResult::InvalidObject &&
          no_current_runtime.capture_snapshot().synchronization.events.front().waiters.empty() &&
          no_current_runtime.capture_snapshot().synchronization.semaphores.front().waiters.empty(),
          "rejects waits without a current guest thread without orphaning waiters");

    kernel::KernelRuntime runtime;
    cpu::XenonThreadState live{};
    live.reset(0x82001000U);
    const auto parent = runtime.adopt_current_guest_thread(live, 16U);
    check(parent.has_value(), "adopts boot guest thread");

    cpu::XenonThreadState worker{};
    worker.reset(0x82002000U);
    worker.gpr[3] = 0x12345678U;
    const auto worker_id = runtime.create_guest_thread(worker, 16U);
    check(worker_id.has_value(), "creates worker guest thread");
    check(runtime.yield_guest_thread(live) && live.pc == 0x82002000U,
          "scheduler switches from parent to worker");

    const auto event = runtime.create_guest_event(true, false);
    check(event.has_value(), "creates manual-reset guest event");
    live.pc = 0x82002004U;
    check(runtime.wait_guest_event(*event, live) == kernel::WaitResult::Blocked &&
          runtime.thread_scheduler().current_id() == parent &&
          live.pc == 0x82001000U,
          "event wait blocks worker and restores parent context");

    check(runtime.set_guest_event(*event) &&
          runtime.thread_scheduler().find(*worker_id)->status ==
              kernel::ThreadStatus::Ready,
          "setting event makes blocked worker ready");
    live.pc = 0x82001004U;
    check(runtime.yield_guest_thread(live) && live.pc == 0x82002004U,
          "yield resumes the unblocked worker");
    check(runtime.wait_guest_event(*event, live) == kernel::WaitResult::Acquired,
          "resumed worker consumes manual-reset event signal");

    const auto semaphore = runtime.create_guest_semaphore(0U, 2U);
    check(semaphore.has_value(), "creates guest semaphore");
    live.pc = 0x82002008U;
    check(runtime.wait_guest_semaphore(*semaphore, live) ==
              kernel::WaitResult::Blocked &&
          runtime.thread_scheduler().current_id() == parent,
          "semaphore wait blocks worker and schedules parent");
    check(runtime.release_guest_semaphore(*semaphore) &&
          runtime.thread_scheduler().find(*worker_id)->status ==
              kernel::ThreadStatus::Ready,
          "semaphore release unblocks waiting worker");
    live.pc = 0x82001008U;
    check(runtime.yield_guest_thread(live) && live.pc == 0x82002008U,
          "scheduler resumes semaphore waiter");
    check(runtime.wait_guest_semaphore(*semaphore, live) ==
              kernel::WaitResult::Acquired,
          "resumed worker acquires released semaphore token");

    const auto auto_event = runtime.create_guest_event(false, false);
    check(auto_event.has_value(), "creates auto-reset guest event");
    live.pc = 0x8200200CU;
    check(runtime.wait_guest_event(*auto_event, live) ==
              kernel::WaitResult::Blocked &&
          runtime.thread_scheduler().current_id() == parent,
          "auto-reset event blocks current worker");
    check(runtime.set_guest_event(*auto_event) &&
          runtime.thread_scheduler().find(*worker_id)->status ==
              kernel::ThreadStatus::Ready,
          "auto-reset event grants and wakes one worker");
    live.pc = 0x8200100CU;
    check(runtime.yield_guest_thread(live) && live.pc == 0x8200200CU &&
          runtime.wait_guest_event(*auto_event, live) ==
              kernel::WaitResult::Acquired,
          "resumed worker consumes auto-reset event grant");
    check(runtime.close_guest_event(*auto_event) &&
          runtime.close_guest_semaphore(*semaphore),
          "closes idle guest synchronization objects");

    // Snapshot a blocked worker after an auto-reset event has granted it a
    // wakeup, then ensure restore preserves both scheduler and grant state.
    kernel::KernelRuntime snapshot_source;
    cpu::XenonThreadState source_live{};
    source_live.reset(0x82003000U);
    const auto source_parent =
        snapshot_source.adopt_current_guest_thread(source_live, 16U);
    cpu::XenonThreadState source_worker{};
    source_worker.reset(0x82004000U);
    const auto source_worker_id =
        snapshot_source.create_guest_thread(source_worker, 16U);
    const auto snapshot_event =
        snapshot_source.create_guest_event(false, false);
    const auto snapshot_semaphore =
        snapshot_source.create_guest_semaphore(0U, 2U);
    check(source_parent && source_worker_id && snapshot_event && snapshot_semaphore &&
          snapshot_source.yield_guest_thread(source_live) &&
          source_live.pc == 0x82004000U &&
          snapshot_source.wait_guest_event(*snapshot_event, source_live) ==
              kernel::WaitResult::Blocked &&
          snapshot_source.set_guest_event(*snapshot_event),
          "prepares snapshot with a ready thread holding an event grant");
    const auto sync_snapshot = snapshot_source.capture_snapshot();
    kernel::KernelRuntime restored_runtime;
    check(restored_runtime.restore_snapshot(sync_snapshot),
          "restores scheduler and synchronization state atomically");
    cpu::XenonThreadState restored_live{};
    restored_live.reset(0x82003000U);
    check(restored_runtime.yield_guest_thread(restored_live) &&
          restored_live.pc == 0x82004000U &&
          restored_runtime.wait_guest_event(*snapshot_event, restored_live) ==
              kernel::WaitResult::Acquired,
          "restored ready thread consumes its pending event grant");

    auto invalid_runtime_snapshot = sync_snapshot;
    invalid_runtime_snapshot.synchronization.events.front().granted_waiters[0] =
        *source_parent; // parent is Running, not Ready
    kernel::KernelRuntime reject_runtime_snapshot;
    check(!reject_runtime_snapshot.restore_snapshot(invalid_runtime_snapshot),
          "rejects grants that reference a non-ready scheduler thread");
    check(reject_runtime_snapshot.thread_scheduler().thread_count() == 0U,
          "failed snapshot restore leaves the live runtime unchanged");

    auto duplicate_wait_reference = sync_snapshot;
    duplicate_wait_reference.synchronization.semaphores.front().waiters.push_back(
        duplicate_wait_reference.synchronization.events.front().granted_waiters.front());
    kernel::KernelRuntime reject_duplicate_reference;
    check(!reject_duplicate_reference.restore_snapshot(duplicate_wait_reference),
          "rejects one guest thread waiting on multiple synchronization objects");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
