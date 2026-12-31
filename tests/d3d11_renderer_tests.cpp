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

    // Match XBasedWindow's presentation topology: a dedicated STATIC child
    // HWND hosted by the main window, with DXGI presenting directly to it.
    constexpr wchar_t kTestWindowClass[] = L"Onix360D3D11RendererTestWindow";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = test_window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = kTestWindowClass;
    if (!RegisterClassExW(&window_class) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        std::cerr << "Win32 test parent class registration failed\n";
        return EXIT_FAILURE;
    }
    HWND parent = CreateWindowExW(0, kTestWindowClass, L"Onix360 D3D11 test",
        WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr,
        window_class.hInstance, nullptr);
    if (!parent) {
        std::cerr << "Win32 test parent window creation failed\n";
        UnregisterClassW(kTestWindowClass, window_class.hInstance);
        return EXIT_FAILURE;
    }
    HWND child = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        0, 0, 16, 16, parent, nullptr, window_class.hInstance, nullptr);
    if (!child || !IsChild(parent, child)) {
        std::cerr << "Win32 test child viewport creation failed\n";
        if (child) DestroyWindow(child);
        DestroyWindow(parent);
        UnregisterClassW(kTestWindowClass, window_class.hInstance);
        return EXIT_FAILURE;
    }

    bool initialized = false;
    bool has_presentation = false;
    bool presented = false;
    bool resized = false;
    bool same_size_resize = false;
    bool rejects_foreign_window = false;
    HWND other_child = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        0, 0, 16, 16, parent, nullptr, window_class.hInstance, nullptr);
    if (!other_child) {
        DestroyWindow(child);
        DestroyWindow(parent);
        UnregisterClassW(kTestWindowClass, window_class.hInstance);
        std::cerr << "Win32 secondary child window creation failed\\n";
        return EXIT_FAILURE;
    }
    {
        // Keep both HWNDs alive until the renderer releases its DXGI swap chain.
        onix360::gpu::Direct3D11RendererBackend window_renderer;
        initialized = window_renderer.initialize_for_window(child, 16, 16);
        has_presentation = initialized && window_renderer.has_window_presentation();
        presented = has_presentation &&
            window_renderer.present({16, 16, pixels}) &&
            window_renderer.present_count() == 1;

        // Resize the child client area as XBasedWindow does during repaint,
        // then recreate the swap chain at a different guest-frame resolution.
        SetWindowPos(child, nullptr, 0, 0, 32, 16,
            SWP_NOZORDER | SWP_NOACTIVATE);
        std::array<std::uint32_t, 512> resized_pixels{};
        resized_pixels.fill(0xFF996633U);
        resized = window_renderer.resize_for_window(child, 32, 16) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({32, 16, resized_pixels}) &&
            window_renderer.present_count() == 1;
        same_size_resize = resized &&
            window_renderer.resize_for_window(child, 32, 16) &&
            window_renderer.present_count() == 1;
        rejects_foreign_window =
            !window_renderer.resize_for_window(other_child, 16, 16) &&
            window_renderer.has_window_presentation() &&
            window_renderer.present({32, 16, resized_pixels});
    }
    DestroyWindow(other_child);
    DestroyWindow(parent);
    UnregisterClassW(kTestWindowClass, window_class.hInstance);

    if (!initialized || !has_presentation || !presented || !resized ||
        !same_size_resize || !rejects_foreign_window) {
        std::cerr << "D3D11 child-window presentation or resize failed\n";
        return EXIT_FAILURE;
    }
#endif
    return EXIT_SUCCESS;
}
