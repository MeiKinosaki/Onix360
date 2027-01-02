#include "onix360/gpu/renderer_d3d12.hpp"
#include <array>
#include <cstdlib>
#include <iostream>

int main() {
#ifdef _WIN32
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
    // A mismatched frame must be rejected before GPU submission and must
    // not change the count of successfully uploaded frames.
    if (renderer.present({8, 16, pixels}) || renderer.present_count() != 2) {
        std::cerr << "D3D12 accepted a frame with mismatched dimensions\n";
        return EXIT_FAILURE;
    }
    const std::span<const std::uint32_t> truncated_pixels(
        pixels.data(), pixels.size() - 1);
    if (renderer.present({16, 16, truncated_pixels}) ||
        renderer.present_count() != 2) {
        std::cerr << "D3D12 accepted a frame with a truncated pixel buffer\n";
        return EXIT_FAILURE;
    }
    if (renderer.initialize(0, 16) || renderer.present_count() != 2) {
        std::cerr << "D3D12 rejected dimensions changed active renderer state\n";
        return EXIT_FAILURE;
    }
    if (!renderer.present({16, 16, pixels}) || renderer.present_count() != 3) {
        std::cerr << "D3D12 renderer unusable after rejected reinitialization\n";
        return EXIT_FAILURE;
    }
    // Invalid target sizes must be rejected without disturbing the active
    // 16x16 renderer or its completed-upload counter.
    if (renderer.initialize(16, 0) || renderer.present_count() != 3) {
        std::cerr << "D3D12 accepted a zero-height target or changed active state\n";
        return EXIT_FAILURE;
    }
    if (renderer.initialize(1921, 16) || renderer.present_count() != 3) {
        std::cerr << "D3D12 accepted a target wider than the supported limit\n";
        return EXIT_FAILURE;
    }
    if (renderer.initialize(16, 1081) || renderer.present_count() != 3) {
        std::cerr << "D3D12 accepted a target taller than the supported limit\n";
        return EXIT_FAILURE;
    }

    // Exercise the HWND swap chain with a hidden parent/child window pair.
    // This validates resource creation and the actual DXGI Present call without
    // requiring an interactive desktop window in the test.
    HWND parent = CreateWindowExW(0, L"STATIC", L"Onix360 D3D12 test",
        WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!parent) {
        std::cerr << "D3D12 test parent HWND creation failed\n";
        return EXIT_FAILURE;
    }
    HWND viewport = CreateWindowExW(0, L"STATIC", L"Viewport",
        WS_CHILD, 0, 0, 16, 16, parent, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    HWND other_viewport = CreateWindowExW(0, L"STATIC", L"Other viewport",
        WS_CHILD, 0, 0, 16, 16, parent, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!viewport || !other_viewport) {
        if (viewport) DestroyWindow(viewport);
        if (other_viewport) DestroyWindow(other_viewport);
        DestroyWindow(parent);
        std::cerr << "D3D12 test viewport creation failed\\n";
        return EXIT_FAILURE;
    }
    bool window_test_passed = false;
    {
        onix360::gpu::Direct3D12RendererBackend window_renderer;
        std::array<std::uint32_t, 1024> resized_pixels{};
        resized_pixels.fill(0xFF884422U);
        const bool initialized = window_renderer.initialize_for_window(viewport, 16, 16);
        const bool presentation_attached =
            initialized && window_renderer.has_window_presentation();
        const bool first_present = presentation_attached &&
            window_renderer.present({16, 16, pixels});
        const bool rejects_foreign_window =
            !window_renderer.resize_for_window(other_viewport, 32, 32) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({16, 16, pixels});
        const bool rejects_invalid_size =
            !window_renderer.resize_for_window(viewport, 0, 32) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({16, 16, pixels});
        const bool same_size_resize =
            window_renderer.resize_for_window(viewport, 16, 16) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({16, 16, pixels});
        const bool resized = window_renderer.resize_for_window(viewport, 32, 32) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({32, 32, resized_pixels});
        const bool reset = window_renderer.reset() &&
            !window_renderer.has_window_presentation() &&
            window_renderer.present_count() == 0;
        const bool reinitialized =
            window_renderer.initialize_for_window(viewport, 32, 32) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({32, 32, resized_pixels});
        window_test_passed = initialized && presentation_attached && first_present &&
            rejects_foreign_window && rejects_invalid_size && same_size_resize &&
            resized && reset && reinitialized;
    }
    DestroyWindow(other_viewport);
    DestroyWindow(parent);
    if (!window_test_passed) {
        std::cerr << "D3D12 HWND swap-chain initialization/resize/presentation failed\n";
        return EXIT_FAILURE;
    }
#endif
    return EXIT_SUCCESS;
}
