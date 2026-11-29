#include "onix360/input/controller_state.hpp"
#include "onix360/input/xinput_backend.hpp"
#include <cmath>
#include <cstdlib>
#include <array>
int main() {
    using onix360::input::ControllerState;
    ControllerState pad{};
    pad.buttons = static_cast<std::uint16_t>(onix360::input::A | onix360::input::DpadUp);
    pad.left_x = 1200;
    pad.left_trigger = 200;
    if (!pad.pressed(onix360::input::A) || !pad.pressed(onix360::input::DpadUp)) return EXIT_FAILURE;
    if (pad.pressed(onix360::input::B) || pad.pressed(0)) return EXIT_FAILURE;
    if (pad.left_x != 1200 || pad.left_trigger != 200) return EXIT_FAILURE;
    if (ControllerState::normalize_axis(0) != 0.0F ||
        ControllerState::normalize_axis(7000) != 0.0F ||
        std::fabs(ControllerState::normalize_axis(-32768) + 1.0F) > 0.0001F ||
        std::fabs(ControllerState::normalize_axis(32767) - 1.0F) > 0.0001F)
        return EXIT_FAILURE;
    if (std::fabs(pad.left_x_normalized()) > 0.0001F) return EXIT_FAILURE;
    pad.left_x = 32767;
    if (std::fabs(pad.left_x_normalized() - 1.0F) > 0.0001F) return EXIT_FAILURE;
    if (onix360::input::deadzone_for_preset(0) != 0 ||
        onix360::input::deadzone_for_preset(1) != 4000 ||
        onix360::input::deadzone_for_preset(2) != 7849 ||
        onix360::input::deadzone_for_preset(3) != 12000 ||
        onix360::input::deadzone_for_preset(4) != 16000 ||
        onix360::input::deadzone_for_preset(-1) != 7849 ||
        onix360::input::deadzone_for_preset(5) != 7849) return EXIT_FAILURE;
    pad.left_x = 6000;
    if (pad.left_x_normalized_for_preset(1) <= 0.0F ||
        pad.left_x_normalized_for_preset(3) != 0.0F) return EXIT_FAILURE;
    pad.left_y = -6000;
    if (pad.left_y_normalized_for_preset(1) >= 0.0F) return EXIT_FAILURE;
    pad.right_x = 32767;
    pad.right_y = -32768;
    if (std::fabs(pad.right_x_normalized_for_preset(2) - 1.0F) > 0.0001F ||
        std::fabs(pad.right_y_normalized_for_preset(2) + 1.0F) > 0.0001F)
        return EXIT_FAILURE;
    // Directional navigation uses the same deadzone and threshold helper as the UI.
    pad.left_x = 25000;
    if (ControllerState::navigation_direction(pad.left_x, 0) != 1 ||
        ControllerState::navigation_direction(pad.left_x, 1) != 1 ||
        ControllerState::navigation_direction(pad.left_x, 2) != 1 ||
        ControllerState::navigation_direction(pad.left_x, 3) != 1 ||
        ControllerState::navigation_direction(pad.left_x, 4) != 0)
        return EXIT_FAILURE;
    pad.left_x = -32768;
    if (ControllerState::navigation_direction(pad.left_x, 4) != -1)
        return EXIT_FAILURE;
    pad.left_x = 22000;
    if (ControllerState::navigation_direction(pad.left_x, 2, 0.55F) != 1 ||
        ControllerState::navigation_direction(pad.left_x, 2, 0.60F) != 0)
        return EXIT_FAILURE;
    pad.left_x = 7849;
    if (ControllerState::navigation_direction(pad.left_x, 2) != 0)
        return EXIT_FAILURE;

    onix360::input::XInputBackend backend;
#ifndef _WIN32
    if (backend.poll(pad)) return EXIT_FAILURE;
    onix360::input::ControllerMapping mapping;
    onix360::input::XInputBackend::ActionStates actions{};
    actions.fill(true);
    if (backend.poll_mapped(mapping, actions, &pad)) return EXIT_FAILURE;
    for (bool active : actions) if (active) return EXIT_FAILURE;
    if (pad.buttons != 0 || pad.left_trigger != 0) return EXIT_FAILURE;
#endif
    return EXIT_SUCCESS;
}