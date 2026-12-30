#include "onix360/gpu/renderer_opengl.hpp"
#include <array>
#include <cstdlib>
#include <iostream>

int main() {
#if defined(ONIX360_HAS_OPENGL_BACKEND)
#ifdef _WIN32
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    constexpr wchar_t class_name[] = L"Onix360OpenGLRendererTestWindow";
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = class_name;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return EXIT_FAILURE;
    HWND window = CreateWindowExW(0, class_name, L"Onix360 OpenGL test",
        WS_OVERLAPPEDWINDOW, 0, 0, 128, 128, nullptr, nullptr, instance, nullptr);
    if (!window) {
        UnregisterClassW(class_name, instance);
        return EXIT_FAILURE;
    }
    bool success = true;
    bool unavailable = false;
    {
        onix360::gpu::OpenGLRendererBackend renderer;
        if (!renderer.initialize_for_window(window, 16, 16)) {
            std::cout << "SKIP: OpenGL 4.6 Core WGL context unavailable\n";
            success = false;
            unavailable = true;
        } else {
            std::array<std::uint32_t, 256> pixels{};
            pixels.fill(0xFF336699U);
            if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 1) {
                std::cerr << "OpenGL textured window presentation failed\n";
                success = false;
            }
            if (success) {
                // Reject invalid dimensions without losing the live GL texture/context.
                if (renderer.resize(0, 16) ||
                    !renderer.present({16, 16, pixels}) ||
                    renderer.present_count() != 2) {
                    std::cerr << "OpenGL rejected resize disturbed active presentation\\n";
                    success = false;
                }
            }
            if (success) {
                std::array<std::uint32_t, 512> resized{};
                resized.fill(0xFF336699U);
                if (!renderer.resize(32, 16) || !renderer.present({32, 16, resized}) ||
                    renderer.present_count() != 2) {
                    std::cerr << "OpenGL resized window presentation failed\n";
                    success = false;
                }
            }
        }
    }
    DestroyWindow(window);
    UnregisterClassW(class_name, instance);
    return unavailable ? 77 : (success ? EXIT_SUCCESS : EXIT_FAILURE);
#else
    onix360::gpu::OpenGLRendererBackend renderer;
    if (!renderer.initialize(2, 2)) {
        std::cout << "SKIP: no current OpenGL 4.6 Core context in this runner\n";
        return 77;
    }
    const std::array<std::uint32_t, 4> pixels{0xFF0000FFU,0xFF00FF00U,0xFFFF0000U,0xFFFFFFFFU};
    if (!renderer.present({2, 2, pixels}) || renderer.present_count() != 1)
        return EXIT_FAILURE;
    return EXIT_SUCCESS;
#endif
#else
    return 77;
#endif
}
