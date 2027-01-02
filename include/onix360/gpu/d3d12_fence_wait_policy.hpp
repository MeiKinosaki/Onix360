#pragma once

#include <cstdint>
#include <limits>

namespace onix360::gpu {

enum class D3D12FenceWaitState {
    Complete,
    Pending,
    DeviceRemoved,
    EventRegistrationFailed,
    WaitFailed
};

// D3D12 reports device removal through UINT64_MAX from GetCompletedValue.
// Keep the policy independent of COM so all outcomes are testable.
[[nodiscard]] constexpr D3D12FenceWaitState classify_fence_completion(
    std::uint64_t completed_value, std::uint64_t target_value) noexcept {
    if (completed_value == std::numeric_limits<std::uint64_t>::max())
        return D3D12FenceWaitState::DeviceRemoved;
    return completed_value >= target_value
        ? D3D12FenceWaitState::Complete
        : D3D12FenceWaitState::Pending;
}

// Classifies the complete Win32 event-wait path after the initial fence check.
// Failed event registration or a failed wait must never be treated as completion.
[[nodiscard]] constexpr D3D12FenceWaitState classify_fence_wait_result(
    bool event_registration_succeeded, bool wait_signaled,
    std::uint64_t completed_value, std::uint64_t target_value) noexcept {
    if (!event_registration_succeeded)
        return D3D12FenceWaitState::EventRegistrationFailed;
    if (!wait_signaled)
        return D3D12FenceWaitState::WaitFailed;
    return classify_fence_completion(completed_value, target_value);
}

} // namespace onix360::gpu
