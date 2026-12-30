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
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    constexpr wchar_t class_name[] = L"Onix360D3D11SwapChainTest";
    WNDCLASSW wc{};
    wc.lpfnWndProc = test_window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = class_name;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        std::cerr << "Win32 test window registration failed\n";
        return EXIT_FAILURE;
    }
    HWND window = CreateWindowExW(0, class_name, L"Onix360 D3D11 test",
        WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
    if (!window) {
        std::cerr << "Win32 test window creation failed\n";
        return EXIT_FAILURE;
    }

    onix360::gpu::Direct3D11RendererBackend renderer;
    if (!renderer.initialize_for_window(window, 16, 16) ||
        !renderer.has_swap_chain()) {
        std::cerr << "D3D11 device/swap-chain initialization failed\n";
        DestroyWindow(window);
        UnregisterClassW(class_name, instance);
        return EXIT_FAILURE;
    }
    std::array<std::uint32_t, 256> pixels{};
    pixels.fill(0xFF336699U);
    if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 1) {
        std::cerr << "D3D11 swap-chain frame upload/present failed\n";
        DestroyWindow(window);
        UnregisterClassW(class_name, instance);
        return EXIT_FAILURE;
    }
    if (!renderer.resize(32, 16) || !renderer.present({32, 16,
            std::array<std::uint32_t, 512>{}})) {
        std::cerr << "D3D11 swap-chain resize/present failed\n";
        DestroyWindow(window);
        UnregisterClassW(class_name, instance);
        return EXIT_FAILURE;
    }
    DestroyWindow(window);
    UnregisterClassW(class_name, instance);
#endif
    return EXIT_SUCCESS;
}
