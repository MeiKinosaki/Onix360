#include "onix360/gpu/renderer_vulkan.hpp"
#if defined(_WIN32)
#include <windows.h>
#endif
#include <array>
#include <cstdlib>
#include <iostream>

int main() {
#if defined(ONIX360_HAS_VULKAN_BACKEND)
#if defined(_WIN32)
    // Exercise Win32 surface creation and verify the chosen queue can present.
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = instance;
    window_class.lpszClassName = L"Onix360VulkanSurfaceTest";
    RegisterClassW(&window_class);
    HWND window = CreateWindowExW(0, window_class.lpszClassName, L"Vulkan WSI test",
        WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
    if (!window) {
        std::cout << "SKIP: could not create a Win32 test window\n";
        return 77;
    }
    bool surface_ready = false;
    bool frame_presented = false;
    {
        onix360::gpu::VulkanRendererBackend surface_renderer;
        surface_ready = surface_renderer.initialize_for_window(window, 2, 2) &&
                        surface_renderer.has_surface();
        if (surface_ready) {
            const std::array<std::uint32_t, 4> surface_pixels{
                0xFF102030U, 0xFF405060U, 0xFF708090U, 0xFFA0B0C0U};
            frame_presented = surface_renderer.present({2, 2, surface_pixels}) &&
                              surface_renderer.present_count() == 1 &&
                              surface_renderer.present({2, 2, surface_pixels}) &&
                              surface_renderer.present_count() == 2;
            if (frame_presented) {
                SetWindowPos(window, nullptr, 0, 0, 96, 80,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                // Exercise in-place WSI refresh independently of framebuffer
                // reinitialization, then ensure presentation continues.
                frame_presented = surface_renderer.refresh_swapchain() &&
                                  surface_renderer.present({2, 2, surface_pixels}) &&
                                  surface_renderer.present_count() == 3;
                const std::array<std::uint32_t, 8> resized_pixels{
                    0xFF102030U, 0xFF405060U, 0xFF708090U, 0xFFA0B0C0U,
                    0xFF203040U, 0xFF506070U, 0xFF8090A0U, 0xFFB0C0D0U};
                frame_presented = frame_presented &&
                                  surface_renderer.resize(4, 2) &&
                                  surface_renderer.present({4, 2, resized_pixels}) &&
                                  surface_renderer.present_count() == 1;
            }
        }
    }
    DestroyWindow(window);
    if (!surface_ready) {
        std::cout << "SKIP: Vulkan Win32 surface/presentation queue unavailable\n";
        return 77;
    }
    if (!frame_presented) {
        std::cerr << "Vulkan Win32 repeated swapchain frame presentation failed\n";
        return EXIT_FAILURE;
    }
#endif
    onix360::gpu::VulkanRendererBackend renderer;
    if (!renderer.initialize(2, 2)) {
        std::cout << "SKIP: Vulkan 1.2 device unavailable in this runner\n";
        return 77;
    }
    const std::array<std::uint32_t, 4> pixels{
        0xFF0000FFU, 0xFF00FF00U, 0xFFFF0000U, 0xFFFFFFFFU};
    for (std::uint64_t frame = 1; frame <= 8; ++frame) {
        auto frame_pixels = pixels;
        frame_pixels[0] ^= static_cast<std::uint32_t>(frame);
        if (!renderer.present({2, 2, frame_pixels}) ||
            renderer.present_count() != frame) {
            std::cerr << "Vulkan repeated offscreen upload failed at frame "
                      << frame << '\n';
            return EXIT_FAILURE;
        }
    }
    if (renderer.present({1, 2, pixels}) ||
        renderer.present({2, 2, std::span<const std::uint32_t>(pixels.data(), 3)}) ||
        renderer.present_count() != 8) {
        std::cerr << "Vulkan rejected-frame validation failed\n";
        return EXIT_FAILURE;
    }
    if (!renderer.initialize(4, 2) || renderer.present_count() != 0) {
        std::cerr << "Vulkan reinitialization/reset failed\n";
        return EXIT_FAILURE;
    }
    const std::array<std::uint32_t, 8> resized_pixels{
        0xFF000000U, 0xFF111111U, 0xFF222222U, 0xFF333333U,
        0xFF444444U, 0xFF555555U, 0xFF666666U, 0xFF777777U};
    if (!renderer.present({4, 2, resized_pixels}) || renderer.present_count() != 1) {
        std::cerr << "Vulkan reinitialized image upload failed\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
#else
    return 77;
#endif
}
