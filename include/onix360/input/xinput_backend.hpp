#pragma once

#include "onix360/input/controller_state.hpp"
#include "onix360/input/controller_mapping.hpp"
#include <array>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Xinput.h>
#endif

namespace onix360::input {

// Polls the first XInput controller. Returns false when unavailable.
// On non-Windows hosts this backend is deliberately inert so CI remains portable.
class XInputBackend {
public:
    using ActionStates = std::array<bool, ControllerMapping::action_count>;

    // Polls XInput and translates the snapshot through the supplied mapping.
    // On failure every action is cleared to prevent stuck buttons.
    [[nodiscard]] bool poll_mapped(const ControllerMapping& mapping,
                                   ActionStates& actions,
                                   ControllerState* raw_state = nullptr,
                                   unsigned user_index = 0,
                                   std::uint32_t* packet_number = nullptr) const noexcept {
        ControllerState snapshot{};
        if (!poll(snapshot, user_index, packet_number)) {
            actions.fill(false);
            if (raw_state) *raw_state = {};
            return false;
        }
        for (std::size_t i = 0; i < actions.size(); ++i)
            actions[i] = mapping.active(static_cast<GameAction>(i), snapshot);
        if (raw_state) *raw_state = snapshot;
        return true;
    }

    // Drives the physical controller motors from the guest XInput API.
    [[nodiscard]] bool set_vibration(unsigned user_index, std::uint16_t left,
                                     std::uint16_t right) const noexcept {
#ifdef _WIN32
        if (user_index >= XUSER_MAX_COUNT) return false;
        XINPUT_VIBRATION vibration{};
        vibration.wLeftMotorSpeed = left;
        vibration.wRightMotorSpeed = right;
        return XInputSetState(user_index, &vibration) == ERROR_SUCCESS;
#else
        (void)user_index; (void)left; (void)right;
        return false;
#endif
    }

    [[nodiscard]] bool poll(ControllerState& output, unsigned user_index = 0,
                            std::uint32_t* packet_number = nullptr) const noexcept {
#ifdef _WIN32
        if (user_index >= XUSER_MAX_COUNT) {
            output = {};
            if (packet_number) *packet_number = 0;
            return false;
        }
        XINPUT_STATE native_state{};
        if (XInputGetState(user_index, &native_state) != ERROR_SUCCESS) {
            output = {};
            if (packet_number) *packet_number = 0;
            return false;
        }

        const auto& pad = native_state.Gamepad;
        ControllerState next{};
        next.buttons = static_cast<std::uint16_t>(pad.wButtons);
        next.left_x = pad.sThumbLX;
        next.left_y = pad.sThumbLY;
        next.right_x = pad.sThumbRX;
        next.right_y = pad.sThumbRY;
        next.left_trigger = pad.bLeftTrigger;
        next.right_trigger = pad.bRightTrigger;
        output = next;
        if (packet_number) *packet_number = native_state.dwPacketNumber;
        return true;
#else
        output = {};
        (void)user_index;
        if (packet_number) *packet_number = 0;
        return false;
#endif
    }
};

} // namespace onix360::input
