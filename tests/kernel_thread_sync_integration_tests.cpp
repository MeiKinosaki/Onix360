#include "onix360/kernel/kernel_runtime.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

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

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
