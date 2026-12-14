#pragma once

#include "onix360/input/controller_state.hpp"

#include <algorithm>
#include <cstdint>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace onix360::input {

// A deterministic keyboard/mouse-to-XInput adapter. The host window must be
// supplied by the frontend so input is never stolen while another app has focus.
struct KeyboardMouseSnapshot {
    bool focused{};
    bool w{}, a{}, s{}, d{};
    bool up{}, down{}, left{}, right{};
    bool enter{}, escape{}, space{}, e{}, q{}, r{};
    bool mouse_left{}, mouse_right{};
    std::int32_t mouse_dx{}, mouse_dy{};
};

class KeyboardMouseBackend {
public:
    [[nodiscard]] static ControllerState translate(
        const KeyboardMouseSnapshot& keys) noexcept {
        ControllerState state{};
        if (!keys.focused) return state;
        if (keys.up) state.buttons |= DpadUp;
        if (keys.down) state.buttons |= DpadDown;
        if (keys.left) state.buttons |= DpadLeft;
        if (keys.right) state.buttons |= DpadRight;
        if (keys.enter) state.buttons |= Start;
        if (keys.escape) state.buttons |= Back;
        if (keys.space) state.buttons |= A;
        if (keys.e) state.buttons |= B;
        if (keys.q) state.buttons |= X;
        if (keys.r) state.buttons |= Y;
        if (keys.mouse_left) state.buttons |= LeftShoulder;
        if (keys.mouse_right) state.buttons |= RightShoulder;
        const int horizontal = (keys.d ? 32767 : 0) - (keys.a ? 32767 : 0);
        const int vertical = (keys.w ? 32767 : 0) - (keys.s ? 32767 : 0);
        state.left_x = static_cast<std::int16_t>(horizontal);
        state.left_y = static_cast<std::int16_t>(vertical);
        state.right_x = static_cast<std::int16_t>(
            std::clamp(keys.mouse_dx * 512, -32768, 32767));
        state.right_y = static_cast<std::int16_t>(
            std::clamp(-keys.mouse_dy * 512, -32768, 32767));
        state.left_trigger = keys.mouse_right ? 255U : 0U;
        state.right_trigger = keys.mouse_left ? 255U : 0U;
        return state;
    }

    void set_focus_window(void* window) noexcept {
#if defined(_WIN32)
        const auto next = static_cast<HWND>(window);
        if (window_ == next) return;
        window_ = next;
#else
        (void)window;
#endif
        have_mouse_position_ = false;
    }

    [[nodiscard]] bool poll(ControllerState& output, unsigned user_index = 0,
                            std::uint32_t* packet_number = nullptr) noexcept {
#if defined(_WIN32)
        if (user_index != 0U || !window_ || GetForegroundWindow() != window_) {
            output = {};
            if (packet_number) *packet_number = packet_;
            have_mouse_position_ = false;
            return false;
        }
        POINT cursor{};
        if (!GetCursorPos(&cursor)) {
            output = {};
            return false;
        }
        KeyboardMouseSnapshot keys{};
        keys.focused = true;
        keys.w = down_key('W'); keys.a = down_key('A');
        keys.s = down_key('S'); keys.d = down_key('D');
        keys.up = down_key(VK_UP); keys.down = down_key(VK_DOWN);
        keys.left = down_key(VK_LEFT); keys.right = down_key(VK_RIGHT);
        keys.enter = down_key(VK_RETURN); keys.escape = down_key(VK_ESCAPE);
        keys.space = down_key(VK_SPACE); keys.e = down_key('E');
        keys.q = down_key('Q'); keys.r = down_key('R');
        keys.mouse_left = down_key(VK_LBUTTON);
        keys.mouse_right = down_key(VK_RBUTTON);
        if (have_mouse_position_) {
            keys.mouse_dx = cursor.x - last_mouse_.x;
            keys.mouse_dy = cursor.y - last_mouse_.y;
        }
        last_mouse_ = cursor;
        have_mouse_position_ = true;
        const auto next = translate(keys);
        if (next.buttons != output_.buttons || next.left_x != output_.left_x ||\n            next.left_y != output_.left_y || next.right_x != output_.right_x ||\n            next.right_y != output_.right_y || next.left_trigger != output_.left_trigger ||\n            next.right_trigger != output_.right_trigger) ++packet_;
        output_ = next;
        output = next;
        if (packet_number) *packet_number = packet_;
        return true;
#else
        output = {};
        (void)user_index;
        if (packet_number) *packet_number = 0;
        return false;
#endif
    }

private:
#if defined(_WIN32)
    [[nodiscard]] static bool down_key(int key) noexcept {
        return (GetAsyncKeyState(key) & 0x8000) != 0;
    }
    HWND window_{};
    POINT last_mouse_{};
    bool have_mouse_position_{};
    std::uint32_t packet_{};
    ControllerState output_{};
#endif
};

} // namespace onix360::input
