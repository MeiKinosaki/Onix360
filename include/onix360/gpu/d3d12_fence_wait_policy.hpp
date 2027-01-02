#pragma once

#include <cstdint>
#include <limits>

namespace onix360::gpu {

enum class D3D12FenceWaitState {
    Complete,
    Pending,
    DeviceRemoved
};

// D3D12 reports device removal through UINT64_MAX from GetCompletedValue.
// Keep this policy independent of COM so all three outcomes are testable.
[[nodiscard]] constexpr D3D12FenceWaitState classify_fence_completion(
    std::uint64_t completed_value, std::uint64_t target_value) noexcept {
    if (completed_value == std::numeric_limits<std::uint64_t>::max())
        return D3D12FenceWaitState::DeviceRemoved;
    return completed_value >= target_value
        ? D3D12FenceWaitState::Complete
        : D3D12FenceWaitState::Pending;
}

} // namespace onix360::gpu
