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


// Executes the full fence wait, including the fast path for an already
// completed fence. The completion reader is called again only after the event
// has signaled, so tests can prove no unnecessary Win32 calls occur.
// A device-removed sentinel is terminal and must never reach event registration.
template <typename ReadCompleted, typename RegisterEvent, typename WaitEvent>
[[nodiscard]] D3D12FenceWaitState execute_fence_wait(
    std::uint64_t target_value, ReadCompleted read_completed,
    RegisterEvent register_event, WaitEvent wait_event) {
    const auto initial_state =
        classify_fence_completion(read_completed(), target_value);
    if (initial_state != D3D12FenceWaitState::Pending)
        return initial_state;
    if (!register_event())
        return D3D12FenceWaitState::EventRegistrationFailed;
    if (!wait_event())
        return D3D12FenceWaitState::WaitFailed;
    return classify_fence_completion(read_completed(), target_value);
}

// Executes the event synchronization sequence through injected operations.
// This keeps Win32/COM calls at the renderer boundary while allowing tests to
// prove that failed registration never waits and failed waits never read a
// completion value as if the event had signaled.
template <typename RegisterEvent, typename WaitEvent, typename ReadCompleted>
[[nodiscard]] D3D12FenceWaitState execute_fence_event_wait(
    std::uint64_t target_value, RegisterEvent register_event,
    WaitEvent wait_event, ReadCompleted read_completed) {
    if (!register_event())
        return D3D12FenceWaitState::EventRegistrationFailed;
    if (!wait_event())
        return D3D12FenceWaitState::WaitFailed;
    return classify_fence_completion(read_completed(), target_value);
}

} // namespace onix360::gpu
