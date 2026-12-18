#include "onix360/gpu/renderer_d3d11.hpp"
#include <array>
#include <cstdlib>
#include <iostream>

int main() {
#ifdef _WIN32
    using onix360::gpu::Direct3D11RendererBackend;
    HWND window = CreateWindowExW(
        0, L"STATIC", L"Onix360 D3D11 presentation test",
        WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) {
        std::cerr << "Win32 test window creation failed\n";
        return EXIT_FAILURE;
    }

    Direct3D11RendererBackend renderer;
    if (!renderer.initialize_for_window(window, 16, 16)) {
        DestroyWindow(window);
        std::cerr << "D3D11 device/swapchain initialization failed\n";
        return EXIT_FAILURE;
    }
    std::array<std::uint32_t, 256> pixels{};
    pixels.fill(0xFF336699U);
    if (!renderer.has_window_swapchain() ||
        !renderer.present_window({16, 16, pixels}, false) ||
        renderer.present_count() != 1) {
        DestroyWindow(window);
        std::cerr << "D3D11 swapchain frame presentation failed\n";
        return EXIT_FAILURE;
    }

    // Exercise a changed guest frame size and DXGI ResizeBuffers path.
    std::array<std::uint32_t, 512> resized_pixels{};
    resized_pixels.fill(0xFF996633U);
    if (!renderer.present_window({32, 16, resized_pixels}, true) ||
        renderer.present_count() != 2) {
        DestroyWindow(window);
        std::cerr << "D3D11 swapchain resize/presentation failed\n";
        return EXIT_FAILURE;
    }
    DestroyWindow(window);
#endif
    return EXIT_SUCCESS;
}
