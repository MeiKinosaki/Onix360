#include "onix360/gpu/renderer_d3d12.hpp"
#include <array>
#include <cstdlib>
#include <iostream>

int main() {
#ifdef _WIN32
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = instance;
    window_class.lpszClassName = L"Onix360D3D12RendererTestWindow";
    RegisterClassW(&window_class);
    HWND window = CreateWindowExW(0, window_class.lpszClassName,
        L"Onix360 D3D12 renderer test", WS_OVERLAPPEDWINDOW,
        0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
    if (!window) {
        std::cerr << "D3D12 test HWND creation failed\\n";
        return EXIT_FAILURE;
    }
    ShowWindow(window, SW_SHOW);

    onix360::gpu::Direct3D12RendererBackend renderer;
    if (!renderer.initialize(16, 16)) {
        std::cerr << "D3D12 device/queue/texture initialization failed\n";
        return EXIT_FAILURE;
    }
    std::array<std::uint32_t, 256> pixels{};
    pixels.fill(0xFF336699U);
    if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 1) {
        std::cerr << "D3D12 frame upload/copy/fence failed\n";
        return EXIT_FAILURE;
    }
    if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 2) {
        std::cerr << "D3D12 repeated frame synchronization failed\n";
        return EXIT_FAILURE;
    }
    if (renderer.initialize(0, 16) || renderer.present_count() != 2) {
        std::cerr << "D3D12 rejected dimensions changed active renderer state\\n";
        return EXIT_FAILURE;
    }
    if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 3) {
        std::cerr << "D3D12 renderer unusable after rejected reinitialization\\n";
        return EXIT_FAILURE;
    }
    {
        onix360::gpu::Direct3D12RendererBackend window_renderer;
        if (!window_renderer.initialize_for_window(window, 16, 16) ||
            !window_renderer.has_swap_chain() ||
            !window_renderer.present({16, 16, pixels}) ||
            window_renderer.present_count() != 1) {
            std::cerr << "D3D12 HWND swap-chain presentation failed\\n";
            return EXIT_FAILURE;
        }
        if (window_renderer.resize(0, 24) ||
            !window_renderer.present({16, 16, pixels}) ||
            window_renderer.present_count() != 2) {
            std::cerr << "D3D12 rejected window resize disturbed presentation\\n";
            return EXIT_FAILURE;
        }
        if (!window_renderer.resize(32, 24)) {
            std::cerr << "D3D12 swap-chain resize failed\\n";
            return EXIT_FAILURE;
        }
        std::array<std::uint32_t, 32 * 24> resized_pixels{};
        resized_pixels.fill(0xFF336699U);
        if (!window_renderer.present({32, 24, resized_pixels}) ||
            window_renderer.present_count() != 2) {
            std::cerr << "D3D12 resized swap-chain presentation failed\\n";
            return EXIT_FAILURE;
        }
    }
    DestroyWindow(window);
#endif
    return EXIT_SUCCESS;
}
