#include "onix360/gpu/d3d12_fence_wait_policy.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

using onix360::gpu::D3D12FenceWaitState;
using onix360::gpu::classify_fence_completion;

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
    return EXIT_SUCCESS;
}
