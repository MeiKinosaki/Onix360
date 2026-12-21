#include "onix360/kernel/kernel_thread_scheduler.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

    kernel::KernelThreadScheduler oversized_runtime_capacity(
        kernel::KernelThreadScheduler::maximum_capacity + 1U);
    check(oversized_runtime_capacity.capacity() ==
              kernel::KernelThreadScheduler::maximum_capacity,
          "clamps runtime scheduler capacity to the bounded host-thread limit");
    kernel::KernelThreadScheduler zero_runtime_capacity(0U);
    cpu::XenonThreadState empty_context{};
    check(zero_runtime_capacity.capacity() == 0U &&
          !zero_runtime_capacity.create(empty_context).has_value(),
          "zero-capacity scheduler cannot allocate a guest thread");

    // A successfully launched XEX entry must be adoptable as the initial
    // running guest thread before any child-thread import is dispatched.
    kernel::KernelThreadScheduler boot_scheduler(2);
    cpu::XenonThreadState boot_context{}, boot_live{};
    boot_context.reset(0x82001000U);
    boot_context.gpr[1] = 0x90001000U;
    const auto boot_id = boot_scheduler.adopt_current(boot_context);
    check(boot_id && boot_scheduler.current_id() == boot_id &&
          boot_scheduler.find(*boot_id)->status == kernel::ThreadStatus::Running &&
          boot_scheduler.find(*boot_id)->context.pc == 0x82001000U &&
          boot_scheduler.find(*boot_id)->context.gpr[1] == 0x90001000U,
          "adopts XEX entry context as the initial running guest thread");
    check(!boot_scheduler.adopt_current(boot_context),
          "rejects adopting a second initial guest thread");
    cpu::XenonThreadState child{};
    child.reset(0x82002000U);
    const auto child_id = boot_scheduler.create(child, 20);
    check(child_id && boot_scheduler.yield(boot_live = boot_context) &&
          boot_live.pc == 0x82002000U &&
          boot_scheduler.current_id() == child_id,
          "initial XEX thread can yield to a newly created guest thread");

    kernel::KernelThreadScheduler scheduler(3);
    cpu::XenonThreadState a{}, b{}, c{}, live{};
    a.reset(0x1000); b.reset(0x2000); c.reset(0x3000);
    a.gpr[3] = 11; b.gpr[3] = 22; c.gpr[3] = 33;
    const auto id_a = scheduler.create(a, 8);
    const auto id_b = scheduler.create(b, 24);
    const auto id_c = scheduler.create(c, 24);
    check(id_a && id_b && id_c, "creates guest threads within capacity");
    check(!scheduler.create(a), "rejects thread creation beyond capacity");
    check(scheduler.schedule(live) && live.pc == 0x2000 &&
          scheduler.current_id() == id_b, "dispatches first highest-priority thread in FIFO order");

    live.pc = 0x2010; live.gpr[3] = 222;
    check(scheduler.yield(live) && live.pc == 0x3000,
          "yield saves context and selects the next equal-priority thread");
    check(scheduler.find(*id_b)->context.pc == 0x2010 &&
          scheduler.find(*id_b)->context.gpr[3] == 222,
          "preserves full guest register context across yield");

    live.pc = 0x3020;
    check(scheduler.block_current(live) && live.pc == 0x2010 &&
          scheduler.find(*id_c)->status == kernel::ThreadStatus::Blocked,
          "blocking current thread schedules another ready thread");
    check(!scheduler.unblock(*id_a), "cannot unblock a non-blocked thread");
    check(scheduler.unblock(*id_c), "unblocks a blocked guest thread");

    check(scheduler.terminate_current(live) &&
          scheduler.find(*id_b)->status == kernel::ThreadStatus::Terminated &&
          live.pc == 0x3020,
          "terminates current thread and schedules unblocked higher-priority thread");
    check(scheduler.current_id() == id_c, "unblocked thread resumes by priority");
    check(scheduler.terminate_current(live) && live.pc == 0x1000,
          "terminates unblocked thread and dispatches remaining ready thread");
    check(scheduler.find(*id_a)->status == kernel::ThreadStatus::Running,
          "remaining guest thread returns to running state");

    // Snapshot round-trip preserves dispatch order, current context and IDs.
    const auto saved = scheduler.capture_snapshot();
    kernel::KernelThreadScheduler restored(1);
    check(restored.restore_snapshot(saved), "restores validated scheduler snapshot");
    check(restored.current_id() == scheduler.current_id() &&
          restored.thread_count() == scheduler.thread_count() &&
          restored.ready_count() == scheduler.ready_count(),
          "restores scheduler current and ready queues");
    check(restored.find(*id_a) &&
          restored.find(*id_a)->context.pc == scheduler.find(*id_a)->context.pc,
          "restores complete guest thread context");
    cpu::XenonThreadState restored_live = scheduler.find(*id_a)->context;
    check(restored.yield(restored_live) && restored_live.pc == 0x1000 &&
          restored.current_id() == id_a,
          "restored scheduler re-dispatches its only runnable thread");

    auto invalid = saved;
    invalid.ready_order.push_back(0xFFFFFFFEU);
    const auto before_invalid_restore = restored.capture_snapshot();
    check(!restored.restore_snapshot(invalid),
          "rejects scheduler snapshot with unknown ready thread");
    check(restored.current_id() == before_invalid_restore.current &&
          restored.thread_count() == before_invalid_restore.threads.size(),
          "invalid scheduler snapshot leaves live scheduler unchanged");

    auto oversized_capacity = saved;
    oversized_capacity.capacity = kernel::KernelThreadScheduler::maximum_capacity + 1U;
    check(!restored.restore_snapshot(oversized_capacity),
          "rejects save-state thread capacity above the kernel safety limit");
    check(restored.current_id() == before_invalid_restore.current &&
          restored.thread_count() == before_invalid_restore.threads.size(),
          "oversized scheduler snapshot leaves live scheduler unchanged");

    // A synchronization wake must cancel its old timeout; otherwise that
    // stale deadline can spuriously wake the same thread after it blocks again.
    kernel::KernelThreadScheduler timeout_race_scheduler(1U);
    cpu::XenonThreadState timeout_context{}, timeout_live{};
    timeout_context.reset(0x6000U);
    const auto timeout_thread =
        timeout_race_scheduler.adopt_current(timeout_context);
    check(timeout_thread &&
          timeout_race_scheduler.block_current_until(timeout_live, 10U),
          "blocks current thread with a timed wait");
    check(timeout_race_scheduler.unblock(*timeout_thread) &&
          timeout_race_scheduler.schedule(timeout_live) &&
          timeout_race_scheduler.current_id() == timeout_thread,
          "synchronization wake cancels pending timed wait");
    check(timeout_race_scheduler.block_current(timeout_live),
          "re-blocks thread without a timeout");
    const auto stale_timeout_wake =
        timeout_race_scheduler.advance_guest_instructions(3200U);
    check(stale_timeout_wake.empty() &&
          timeout_race_scheduler.find(*timeout_thread)->status ==
              kernel::ThreadStatus::Blocked &&
          !timeout_race_scheduler.current_id(),
          "cancelled timeout cannot spuriously wake a subsequently blocked thread");

    // Object/event wakeups use the caller-supplied NT status and must
    // cancel the timeout only after the thread is safely queued as Ready.
    kernel::KernelThreadScheduler object_wake_scheduler(1U);
    cpu::XenonThreadState object_wake_context{}, object_wake_live{};
    object_wake_context.reset(0x6100U);
    const auto object_wake_thread =
        object_wake_scheduler.adopt_current(object_wake_context);
    check(object_wake_thread &&
          object_wake_scheduler.block_current_until(object_wake_live, 20U),
          "blocks a thread for an object wait with a timeout");
    check(object_wake_scheduler.wake_timed_or_blocked(
              *object_wake_thread, 0x00000000U) &&
          object_wake_scheduler.find(*object_wake_thread)->status ==
              kernel::ThreadStatus::Ready &&
          object_wake_scheduler.find(*object_wake_thread)->context.gpr[3] == 0U &&
          !object_wake_scheduler.next_timer_deadline(),
          "successful object wake publishes status and removes its stale timer");
    check(object_wake_scheduler.schedule(object_wake_live) &&
          object_wake_scheduler.current_id() == object_wake_thread &&
          object_wake_live.gpr[3] == 0U,
          "scheduled object-woken thread observes the success status");

    // Failed ExCreateThread publication must be able to remove a child
    // before it is dispatched, without disturbing the running parent.
    kernel::KernelThreadScheduler rollback_scheduler(2);
    cpu::XenonThreadState parent{}, unpublished{}, rollback_live{};
    parent.reset(0x4000U);
    unpublished.reset(0x5000U);
    const auto parent_id = rollback_scheduler.adopt_current(parent);
    const auto unpublished_id = rollback_scheduler.create(unpublished, 16U);
    check(parent_id && unpublished_id &&
          rollback_scheduler.thread_count() == 2U &&
          rollback_scheduler.ready_count() == 1U,
          "creates a ready child pending guest handle publication");
    check(rollback_scheduler.discard_ready_thread(*unpublished_id) &&
          rollback_scheduler.thread_count() == 1U &&
          rollback_scheduler.ready_count() == 0U &&
          rollback_scheduler.find(*unpublished_id) == nullptr &&
          rollback_scheduler.current_id() == parent_id &&
          rollback_scheduler.find(*parent_id)->status == kernel::ThreadStatus::Running,
          "rolls back unpublished child without changing running parent");
    check(!rollback_scheduler.discard_ready_thread(*unpublished_id),
          "rejects duplicate rollback of an already discarded thread");
    const auto replacement_id = rollback_scheduler.create(unpublished, 16U);
    check(replacement_id && *replacement_id > *unpublished_id,
          "keeps thread IDs monotonic after rollback");

    // A save-state clock remainder is an invariant in [0, 319]. Reject
    // corrupted values rather than silently normalizing guest time on restore.
    auto invalid_clock = saved;
    invalid_clock.cycle_remainder = 320U;
    const auto before_invalid_clock_restore = restored.capture_snapshot();
    check(!restored.restore_snapshot(invalid_clock),
          "rejects scheduler snapshot with out-of-range cycle remainder");
    check(restored.capture_snapshot().cycle_remainder ==
              before_invalid_clock_restore.cycle_remainder &&
          restored.current_id() == before_invalid_clock_restore.current,
          "invalid scheduler clock snapshot leaves live state unchanged");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
