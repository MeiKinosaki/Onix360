#include "onix360/input/controller_mapping.hpp"
#include <cstdlib>
int main() {
    using namespace onix360::input;
    ControllerMapping mapping;
    ControllerState pad{};
    if (mapping.active(GameAction::Confirm, pad)) return EXIT_FAILURE;
    pad.buttons = A;
    if (!mapping.active(GameAction::Confirm, pad)) return EXIT_FAILURE;
    if (mapping.active(GameAction::Cancel, pad)) return EXIT_FAILURE;
    pad.buttons = 0;
    pad.left_trigger = 29;
    if (!mapping.set(GameAction::Action1, {0, true, 30})) return EXIT_FAILURE;
    if (mapping.active(GameAction::Action1, pad)) return EXIT_FAILURE;
    pad.left_trigger = 30;
    if (!mapping.active(GameAction::Action1, pad)) return EXIT_FAILURE;
    if (mapping.set(GameAction::Action2, {static_cast<std::uint16_t>(A | B), false, 30})) return EXIT_FAILURE;
    if (mapping.set(static_cast<GameAction>(255), {A, false, 30})) return EXIT_FAILURE;
    if (mapping.set(GameAction::Action3, {static_cast<std::uint16_t>(1U << 10U), false, 30})) return EXIT_FAILURE;
    if (mapping.set(GameAction::Action3, {0, true, 0})) return EXIT_FAILURE;
    if (!mapping.set(GameAction::Action3, {0, true, 45})) return EXIT_FAILURE;
    pad.left_trigger = 44;
    if (mapping.active(GameAction::Action3, pad)) return EXIT_FAILURE;
    pad.left_trigger = 45;
    if (!mapping.active(GameAction::Action3, pad)) return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
