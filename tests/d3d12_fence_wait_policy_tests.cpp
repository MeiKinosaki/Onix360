#include "onix360/gpu/d3d12_fence_wait_policy.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

using onix360::gpu::D3D12FenceWaitState;
using onix360::gpu::classify_fence_completion;
using onix360::gpu::classify_fence_wait_result;

int main() {
    constexpr std::uint64_t target = 42;
    if (classify_fence_completion(41, target) != D3D12FenceWaitState::Pending) {
        std::cerr << "D3D12 fence policy did not preserve a pending fence\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_completion(42, target) != D3D12FenceWaitState::Complete ||
        classify_fence_completion(99, target) != D3D12FenceWaitState::Complete) {
        std::cerr << "D3D12 fence policy rejected a completed fence\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_completion(std::numeric_limits<std::uint64_t>::max(),
                                  target) != D3D12FenceWaitState::DeviceRemoved) {
        std::cerr << "D3D12 fence policy treated device removal as completion\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_completion(0, 0) != D3D12FenceWaitState::Complete) {
        std::cerr << "D3D12 fence policy rejected an idle zero-valued fence\n";
        return EXIT_FAILURE;
    }

    if (classify_fence_wait_result(false, false, target, target) !=
        D3D12FenceWaitState::EventRegistrationFailed) {
        std::cerr << "D3D12 fence policy treated event registration failure as completion\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_wait_result(true, false, target, target) !=
        D3D12FenceWaitState::WaitFailed) {
        std::cerr << "D3D12 fence policy treated a failed event wait as completion\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_wait_result(true, true, 41, target) !=
        D3D12FenceWaitState::Pending) {
        std::cerr << "D3D12 fence policy accepted a signaled event with a pending fence\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_wait_result(true, true, target, target) !=
        D3D12FenceWaitState::Complete) {
        std::cerr << "D3D12 fence policy rejected a completed event wait\n";
        return EXIT_FAILURE;
    }
    if (classify_fence_wait_result(true, true,
            std::numeric_limits<std::uint64_t>::max(), target) !=
        D3D12FenceWaitState::DeviceRemoved) {
        std::cerr << "D3D12 fence policy treated device removal after wait as completion\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
