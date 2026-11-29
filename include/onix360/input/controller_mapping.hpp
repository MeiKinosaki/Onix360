#pragma once
#include "onix360/input/controller_state.hpp"
#include <array>
#include <cstdint>

namespace onix360::input {

enum class GameAction : std::uint8_t {
    Confirm, Cancel, Menu, Pause, MoveUp, MoveDown, MoveLeft, MoveRight,
    Action1, Action2, Action3, Action4, Count
};

struct ActionBinding {
    std::uint16_t button{};
    bool use_left_trigger{};
    std::uint8_t trigger_threshold{30};
    friend constexpr bool operator==(const ActionBinding&, const ActionBinding&) = default;
};

class ControllerMapping {
public:
    static constexpr std::size_t action_count = static_cast<std::size_t>(GameAction::Count);
    static constexpr std::uint16_t valid_button_mask =
        DpadUp | DpadDown | DpadLeft | DpadRight | Start | Back |
        LeftStick | RightStick | LeftShoulder | RightShoulder | A | B | X | Y;
    using Bindings = std::array<ActionBinding, action_count>;

    constexpr ControllerMapping() : bindings_{{
        {A, false, 30}, {B, false, 30}, {Start, false, 30}, {Start, false, 30},
        {DpadUp, false, 30}, {DpadDown, false, 30},
        {DpadLeft, false, 30}, {DpadRight, false, 30},
        {X, false, 30}, {Y, false, 30}, {LeftShoulder, false, 30},
        {RightShoulder, false, 30}
    }} {}

    [[nodiscard]] constexpr const Bindings& bindings() const noexcept { return bindings_; }
    friend constexpr bool operator==(const ControllerMapping&, const ControllerMapping&) = default;

    [[nodiscard]] constexpr bool set(GameAction action, ActionBinding binding) noexcept {
        const auto index = static_cast<std::size_t>(action);
        if (index >= action_count) return false;
        if (binding.button != 0 &&
            ((binding.button & (binding.button - 1U)) != 0 ||
             (binding.button & static_cast<std::uint16_t>(~valid_button_mask)) != 0)) return false;
        if (binding.button == 0 && !binding.use_left_trigger) return false;
        if (binding.use_left_trigger && binding.trigger_threshold == 0) return false;
        bindings_[index] = binding;
        return true;
    }

    [[nodiscard]] constexpr bool active(GameAction action, const ControllerState& state) const noexcept {
        const auto index = static_cast<std::size_t>(action);
        if (index >= action_count) return false;
        const auto& binding = bindings_[index];
        return (binding.button != 0 && state.pressed(binding.button)) ||
               (binding.use_left_trigger && state.left_trigger >= binding.trigger_threshold);
    }

private:
    Bindings bindings_;
};

} // namespace onix360::input
