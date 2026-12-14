#include "onix360/input/keyboard_mouse_backend.hpp"
#include <cstdlib>

int main() {
    using namespace onix360::input;
    KeyboardMouseSnapshot keys{};
    keys.w = true; keys.a = true; keys.enter = true;
    keys.space = true; keys.mouse_left = true;
    keys.mouse_dx = 20; keys.mouse_dy = -10;
    const auto unfocused = KeyboardMouseBackend::translate(keys);
    if (unfocused.buttons != 0U || unfocused.left_x != 0 || unfocused.left_y != 0) return EXIT_FAILURE;
    keys.focused = true;
    const auto active = KeyboardMouseBackend::translate(keys);
    if ((active.buttons & (Start | A | LeftShoulder)) != (Start | A | LeftShoulder)) return EXIT_FAILURE;
    if (active.left_x != -32767 || active.left_y != 32767) return EXIT_FAILURE;
    if (active.right_x != 10240 || active.right_y != 5120) return EXIT_FAILURE;
    keys.focused = false;
    const auto released = KeyboardMouseBackend::translate(keys);
    if (released.buttons != 0U || released.left_x != 0 || released.right_x != 0 || released.left_trigger != 0U) return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
