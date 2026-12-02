#include "onix360/kernel/kernel_synchronization.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360::kernel;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

    KernelSynchronization sync;
    const auto manual = sync.create_event(true, false);
    const auto automatic = sync.create_event(false, false);
    const auto semaphore = sync.create_semaphore(1, 3);
    check(manual && automatic && semaphore, "creates event and semaphore objects");
    check(sync.wait_event(*manual, 10) == WaitResult::Blocked &&
          sync.wait_event(*manual, 11) == WaitResult::Blocked,
          "queues multiple waiters on unsignaled manual event");
    const auto manual_woken = sync.set_event(*manual);
    check(manual_woken.size() == 2 && manual_woken[0] == 10 &&
          manual_woken[1] == 11, "manual event releases every waiter FIFO");
    check(sync.wait_event(*manual, 12) == WaitResult::Acquired &&
          sync.reset_event(*manual) &&
          sync.wait_event(*manual, 12) == WaitResult::Blocked,
          "manual event remains signaled until reset");

    sync.cancel_thread(12);
    check(sync.set_event(*manual).empty(),
          "terminated guest thread is removed from event wait queue");

    check(sync.wait_event(*automatic, 20) == WaitResult::Blocked &&
          sync.wait_event(*automatic, 21) == WaitResult::Blocked,
          "queues waiters on auto-reset event");
    const auto auto_woken = sync.set_event(*automatic);
    check(auto_woken.size() == 1 && auto_woken[0] == 20 &&
          sync.set_event(*automatic).size() == 1,
          "auto-reset event releases one waiter per signal");
    check(sync.wait_event(*automatic, 20) == WaitResult::Acquired &&
          sync.wait_event(*automatic, 21) == WaitResult::Acquired,
          "auto-reset event grants are consumed by the resumed waiters");

    check(sync.wait_semaphore(*semaphore, 30) == WaitResult::Acquired &&
          sync.semaphore_count(*semaphore) == 0,
          "wait consumes an available semaphore count");
    check(sync.wait_semaphore(*semaphore, 31) == WaitResult::Blocked &&
          sync.wait_semaphore(*semaphore, 32) == WaitResult::Blocked,
          "queues semaphore waiters when count is zero");
    const auto released = sync.release_semaphore(*semaphore, 2);
    check(released && released->size() == 2 && (*released)[0] == 31 &&
          (*released)[1] == 32 && sync.semaphore_count(*semaphore) == 0,
          "semaphore release wakes FIFO waiters without inflating count");
    check(sync.wait_semaphore(*semaphore, 31) == WaitResult::Acquired &&
          sync.wait_semaphore(*semaphore, 32) == WaitResult::Acquired,
          "semaphore grants are consumed after guest threads resume");
    const auto grant_guard = sync.create_semaphore(0, 1);
    check(grant_guard && sync.wait_semaphore(*grant_guard, 60) ==
              WaitResult::Blocked,
          "queues a thread for grant cancellation test");
    check(sync.release_semaphore(*grant_guard).has_value() &&
          !sync.release_semaphore(*grant_guard).has_value(),
          "counts outstanding grants against semaphore maximum");
    sync.cancel_thread(60);
    check(sync.release_semaphore(*grant_guard).has_value() &&
          sync.semaphore_count(*grant_guard) == 1U,
          "cancelling a granted thread returns capacity to semaphore");
    check(!sync.release_semaphore(*semaphore, 4),
          "rejects semaphore release beyond maximum count");
    check(sync.wait_event(999, 1) == WaitResult::InvalidObject,
          "rejects unknown synchronization object");
    const auto busy_event = sync.create_event(false, false);
    const auto busy_sem = sync.create_semaphore(0, 1);
    check(busy_event && busy_sem &&
          sync.wait_event(*busy_event, 50) == WaitResult::Blocked &&
          sync.wait_semaphore(*busy_sem, 51) == WaitResult::Blocked &&
          !sync.close_event(*busy_event) && !sync.close_semaphore(*busy_sem),
          "refuses to close objects while guest threads are waiting");
    sync.cancel_thread(50);
    sync.cancel_thread(51);
    check(sync.close_event(*busy_event) && sync.close_semaphore(*busy_sem),
          "closes synchronization objects after waiter cancellation");
    check(sync.event_waiter_count(*manual) == 0U &&
          sync.event_signaled(*manual) == true,
          "reports manual event signal and waiter state");
    check(sync.semaphore_waiter_count(*semaphore) == 0U,
          "reports semaphore waiter count after wakeup");
    check(sync.close_event(*manual) && !sync.has_event(*manual) &&
          !sync.close_event(*manual),
          "closes event objects exactly once");
    check(sync.close_semaphore(*semaphore) &&
          !sync.semaphore_count(*semaphore) &&
          !sync.close_semaphore(*semaphore),
          "closes semaphore objects exactly once");

    KernelSynchronization snapshot_source;
    const auto snap_event = snapshot_source.create_event(true, false);
    const auto snap_sem = snapshot_source.create_semaphore(0, 4);
    check(snap_event && snap_sem, "creates objects for synchronization snapshot");
    check(snapshot_source.wait_event(*snap_event, 41) == WaitResult::Blocked &&
          snapshot_source.wait_semaphore(*snap_sem, 42) == WaitResult::Blocked,
          "records blocked guest waiters before snapshot");
    const auto saved = snapshot_source.capture_snapshot();
    KernelSynchronization snapshot_restored;
    check(snapshot_restored.restore_snapshot(saved),
          "restores event and semaphore snapshot");
    check(snapshot_restored.event_waiter_count(*snap_event) == 1U &&
          snapshot_restored.semaphore_waiter_count(*snap_sem) == 1U &&
          snapshot_restored.event_signaled(*snap_event) == false &&
          snapshot_restored.semaphore_count(*snap_sem) == 0U,
          "restores signal, count and waiter queues");
    const auto granted_sem = snapshot_source.create_semaphore(0, 2);
    check(granted_sem && snapshot_source.wait_semaphore(*granted_sem, 43) ==
              WaitResult::Blocked,
          "creates a semaphore waiter for grant snapshot");
    const auto grant_ids = snapshot_source.release_semaphore(*granted_sem);
    const auto grant_snapshot = snapshot_source.capture_snapshot();
    KernelSynchronization grant_restored;
    check(grant_ids && grant_restored.restore_snapshot(grant_snapshot) &&
          grant_restored.wait_semaphore(*granted_sem, 43) == WaitResult::Acquired,
          "restores a semaphore grant pending guest consumption");
    auto invalid_manual_grant = saved;
    invalid_manual_grant.events.front().granted_waiters.push_back(44U);
    KernelSynchronization reject_manual_grant;
    check(!reject_manual_grant.restore_snapshot(invalid_manual_grant),
          "rejects per-thread grants on manual-reset events");

    auto invalid_sem_grant = grant_snapshot;
    auto& invalid_sem = invalid_sem_grant.semaphores.back();
    invalid_sem.count = invalid_sem.maximum_count;
    KernelSynchronization reject_overflow_grant;
    check(!reject_overflow_grant.restore_snapshot(invalid_sem_grant),
          "rejects semaphore snapshots whose count plus grants exceeds maximum");

    auto duplicate_grant = grant_snapshot;
    duplicate_grant.semaphores.back().granted_waiters.push_back(43U);
    KernelSynchronization reject_duplicate_grant;
    check(!reject_duplicate_grant.restore_snapshot(duplicate_grant),
          "rejects duplicate semaphore grants in snapshot");

    auto signaled_event_with_waiters = saved;
    signaled_event_with_waiters.events.front().signaled = true;
    KernelSynchronization reject_signaled_event_waiters;
    check(!reject_signaled_event_waiters.restore_snapshot(signaled_event_with_waiters),
          "rejects signaled events that still contain queued waiters");

    auto available_semaphore_with_waiters = saved;
    available_semaphore_with_waiters.semaphores.front().count = 1U;
    KernelSynchronization reject_available_semaphore_waiters;
    check(!reject_available_semaphore_waiters.restore_snapshot(
              available_semaphore_with_waiters),
          "rejects semaphores with available count and queued waiters");

    KernelSynchronization atomic_reject_target;
    const auto retained_event = atomic_reject_target.create_event(false, true);
    const auto retained_sem = atomic_reject_target.create_semaphore(1U, 2U);
    const auto retained_before = atomic_reject_target.capture_snapshot();
    check(retained_event && retained_sem &&
          !atomic_reject_target.restore_snapshot(signaled_event_with_waiters) &&
          atomic_reject_target.capture_snapshot().events.size() ==
              retained_before.events.size() &&
          atomic_reject_target.capture_snapshot().semaphores.size() ==
              retained_before.semaphores.size() &&
          atomic_reject_target.event_signaled(*retained_event) == true &&
          atomic_reject_target.semaphore_count(*retained_sem) == 1U,
          "invalid invariant snapshots leave existing synchronization state unchanged");

    const auto restored_wake = snapshot_restored.set_event(*snap_event);
    const auto restored_release = snapshot_restored.release_semaphore(*snap_sem);
    check(restored_wake.size() == 1 && restored_wake[0] == 41 &&
          restored_release && restored_release->size() == 1 &&
          (*restored_release)[0] == 42,
          "restored synchronization objects resume waiter release");
    auto invalid_snapshot = saved;
    invalid_snapshot.events[0].waiters.push_back(41);
    const auto before_invalid = snapshot_restored.capture_snapshot();
    check(!snapshot_restored.restore_snapshot(invalid_snapshot),
          "rejects duplicate waiter IDs in snapshot");
    check(snapshot_restored.capture_snapshot().events.size() ==
              before_invalid.events.size() &&
          snapshot_restored.capture_snapshot().semaphores.size() ==
              before_invalid.semaphores.size(),
          "invalid synchronization snapshot leaves live objects unchanged");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
