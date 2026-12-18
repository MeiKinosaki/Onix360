#include "onix360/gpu/renderer_d3d11.hpp"
#include "onix360/ui/win32_d3d11_frame_presenter.hpp"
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

    // Exercise presenter HWND replacement: the old child window and its
    // DXGI swapchain must not be reused after attaching to another parent.
    HWND first_parent = CreateWindowExW(
        0, L"STATIC", L"Onix360 first presenter parent",
        WS_OVERLAPPEDWINDOW, 0, 0, 96, 96,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND second_parent = CreateWindowExW(
        0, L"STATIC", L"Onix360 second presenter parent",
        WS_OVERLAPPEDWINDOW, 0, 0, 96, 96,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!first_parent || !second_parent) {
        if (first_parent) DestroyWindow(first_parent);
        if (second_parent) DestroyWindow(second_parent);
        std::cerr << "Win32 presenter parent creation failed\\n";
        return EXIT_FAILURE;
    }
    {
        onix360::ui::Win32D3D11FramePresenter presenter;
        if (!presenter.attach(first_parent)) {
            DestroyWindow(first_parent);
            DestroyWindow(second_parent);
            std::cerr << "D3D11 presenter initial attach failed\\n";
            return EXIT_FAILURE;
        }
        std::array<std::uint32_t, 256> presenter_pixels{};
        presenter_pixels.fill(0xFF224466U);
        if (!presenter.present(first_parent,
                {16, 16, presenter_pixels}, false, false) ||
            !presenter.active()) {
            DestroyWindow(first_parent);
            DestroyWindow(second_parent);
            std::cerr << "D3D11 presenter initial frame failed\\n";
            return EXIT_FAILURE;
        }
        if (!presenter.attach(second_parent) || presenter.active() ||
            !presenter.present(second_parent,
                {16, 16, presenter_pixels}, false, false) ||
            !presenter.active()) {
            DestroyWindow(first_parent);
            DestroyWindow(second_parent);
            std::cerr << "D3D11 presenter did not recreate swapchain for replacement parent\\n";
            return EXIT_FAILURE;
        }
        presenter.detach();
        if (presenter.active()) {
            DestroyWindow(first_parent);
            DestroyWindow(second_parent);
            std::cerr << "D3D11 presenter remained active after detach\\n";
            return EXIT_FAILURE;
        }
    }
    DestroyWindow(first_parent);
    DestroyWindow(second_parent);
#endif
    return EXIT_SUCCESS;
}
