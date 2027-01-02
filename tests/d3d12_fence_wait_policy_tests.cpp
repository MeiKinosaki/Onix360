#include "onix360/gpu/d3d12_fence_wait_policy.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

using onix360::gpu::D3D12FenceWaitState;
using onix360::gpu::classify_fence_completion;
using onix360::gpu::classify_fence_wait_result;
using onix360::gpu::execute_fence_event_wait;

int main() {
    constexpr std::uint64_t target = 42;
    if (classify_fence_completion(41, target) != D3D12FenceWaitState::Pending) {
        std::cerr << "D3D12 fence policy did not preserve a pending fence\\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_completion(42, target) != D3D12FenceWaitState::Complete ||
        classify_fence_completion(99, target) != D3D12FenceWaitState::Complete) {
        std::cerr << "D3D12 fence policy rejected a completed fence\\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_completion(std::numeric_limits<std::uint64_t>::max(),
                                  target) != D3D12FenceWaitState::DeviceRemoved) {
        std::cerr << "D3D12 fence policy treated device removal as completion\\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_completion(0, 0) != D3D12FenceWaitState::Complete) {
        std::cerr << "D3D12 fence policy rejected an idle zero-valued fence\\n";
        return EXIT_FAILURE;
    }

    if (classify_fence_wait_result(false, false, target, target) !=
        D3D12FenceWaitState::EventRegistrationFailed) {
        std::cerr << "D3D12 fence policy misclassified event registration failure\\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_wait_result(true, false, target, target) !=
        D3D12FenceWaitState::WaitFailed) {
        std::cerr << "D3D12 fence policy misclassified a failed event wait\\n";
        return EXIT_FAILURE;
    }

    int registration_calls = 0;
    int wait_calls = 0;
    int completion_reads = 0;
    auto registration_fails = execute_fence_event_wait(
        target,
        [&] { ++registration_calls; return false; },
        [&] { ++wait_calls; return true; },
        [&] { ++completion_reads; return target; });
    if (registration_fails != D3D12FenceWaitState::EventRegistrationFailed ||
        registration_calls != 1 || wait_calls != 0 || completion_reads != 0) {
        std::cerr << "D3D12 fence policy performed work after event registration failed\\n";
        return EXIT_FAILURE;
    }

    registration_calls = wait_calls = completion_reads = 0;
    auto wait_fails = execute_fence_event_wait(
        target,
        [&] { ++registration_calls; return true; },
        [&] { ++wait_calls; return false; },
        [&] { ++completion_reads; return target; });
    if (wait_fails != D3D12FenceWaitState::WaitFailed ||
        registration_calls != 1 || wait_calls != 1 || completion_reads != 0) {
        std::cerr << "D3D12 fence policy read completion after a failed wait\\n";
        return EXIT_FAILURE;
    }

    registration_calls = wait_calls = completion_reads = 0;
    auto still_pending = execute_fence_event_wait(
        target,
        [&] { ++registration_calls; return true; },
        [&] { ++wait_calls; return true; },
        [&] { ++completion_reads; return target - 1; });
    if (still_pending != D3D12FenceWaitState::Pending ||
        registration_calls != 1 || wait_calls != 1 || completion_reads != 1) {
        std::cerr << "D3D12 fence policy accepted a signaled event before fence completion\\n";
        return EXIT_FAILURE;
    }

    auto completed = execute_fence_event_wait(
        target, [] { return true; }, [] { return true; },
        [] { return target; });
    if (completed != D3D12FenceWaitState::Complete) {
        std::cerr << "D3D12 fence policy rejected a completed event wait\\n";
        return EXIT_FAILURE;
    }

    auto removed = execute_fence_event_wait(
        target, [] { return true; }, [] { return true; },
        [] { return std::numeric_limits<std::uint64_t>::max(); });
    if (removed != D3D12FenceWaitState::DeviceRemoved) {
        std::cerr << "D3D12 fence policy treated device removal after wait as completion\\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
