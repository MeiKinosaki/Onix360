#include "onix360/gpu/renderer_d3d11.hpp"
#include <array>
#include <cstdlib>
#include <iostream>

#ifdef _WIN32
namespace {
LRESULT CALLBACK test_window_proc(HWND window, UINT message,
                                  WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(window, message, wparam, lparam);
}
}
#endif

int main() {
#ifdef _WIN32
    onix360::gpu::Direct3D11RendererBackend renderer;
    if (!renderer.initialize(16, 16)) {
        std::cerr << "D3D11 device/texture initialization failed\n";
        return EXIT_FAILURE;
    }
    std::array<std::uint32_t, 256> pixels{};
    pixels.fill(0xFF336699U);
    if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 1) {
        std::cerr << "D3D11 off-screen frame upload failed\n";
        return EXIT_FAILURE;
    }

    // Exercise the real DXGI windowed path against a hidden Win32 host window.
    // This validates swap-chain creation and Present without requiring a desktop
    // interaction or changing the application's visible window lifecycle.
    constexpr wchar_t kTestWindowClass[] = L"Onix360D3D11RendererTestWindow";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = test_window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = kTestWindowClass;
    if (!RegisterClassExW(&window_class) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        std::cerr << "Win32 test window class registration failed\n";
        return EXIT_FAILURE;
    }
    HWND window = CreateWindowExW(0, kTestWindowClass, L"Onix360 D3D11 test",
        WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr,
        window_class.hInstance, nullptr);
    if (!window) {
        std::cerr << "Win32 test window creation failed\n";
        UnregisterClassW(kTestWindowClass, window_class.hInstance);
        return EXIT_FAILURE;
    }

    bool initialized = false;
    bool has_presentation = false;
    bool presented = false;
    bool resized = false;
    {
        // Keep the HWND alive until the renderer releases its DXGI swap chain.
        onix360::gpu::Direct3D11RendererBackend window_renderer;
        initialized = window_renderer.initialize_for_window(window, 16, 16);
        has_presentation = initialized && window_renderer.has_window_presentation();
        presented = has_presentation &&
            window_renderer.present({16, 16, pixels}) &&
            window_renderer.present_count() == 1;

        std::array<std::uint32_t, 512> resized_pixels{};
        resized_pixels.fill(0xFF996633U);
        resized = window_renderer.resize_for_window(window, 32, 16) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({32, 16, resized_pixels}) &&
            window_renderer.present_count() == 1;
    }
    DestroyWindow(window);
    UnregisterClassW(kTestWindowClass, window_class.hInstance);

    if (!initialized || !has_presentation || !presented || !resized) {
        std::cerr << "D3D11 windowed presentation or resize failed\n";
        return EXIT_FAILURE;
    }
#endif
    return EXIT_SUCCESS;
}
