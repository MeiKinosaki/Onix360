#pragma once
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include "onix360/gpu/renderer_d3d11.hpp"

namespace onix360::ui {

// Presents guest framebuffer snapshots through a D3D11/DXGI child-window
// swapchain. The caller retains the GDI/DIB path as a runtime fallback.
class Win32D3D11FramePresenter {
public:
    Win32D3D11FramePresenter() = default;
    Win32D3D11FramePresenter(const Win32D3D11FramePresenter&) = delete;
    Win32D3D11FramePresenter& operator=(const Win32D3D11FramePresenter&) = delete;
    ~Win32D3D11FramePresenter() { detach(); }

    // Release the child HWND. The next present() must create a swapchain for
    // the replacement window rather than reusing a DXGI chain bound to a
    // destroyed HWND.
    void detach() noexcept {
        frame_ready_ = false;
        swapchain_window_ = nullptr;
        if (IsWindow(window_)) DestroyWindow(window_);
        window_ = nullptr;
    }

    [[nodiscard]] bool attach(HWND parent) {
        if (!IsWindow(parent)) {
            frame_ready_ = false;
            return false;
        }
        if (IsWindow(window_)) {
            if (GetParent(window_) == parent) return true;
            // A caller may recreate the top-level window while keeping this
            // presenter object alive. Tear down the old child/swapchain first.
            detach();
        } else {
            window_ = nullptr;
            frame_ready_ = false;
            swapchain_window_ = nullptr;
        }
        window_ = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_CLIPSIBLINGS, 230, 125, 1, 1,
            parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window_) frame_ready_ = false;
        return window_ != nullptr;
    }

    [[nodiscard]] bool present(HWND parent, gpu::RendererFrameView frame,
                               bool vsync, bool visible = true) {
        if (!attach(parent)) {
            frame_ready_ = false;
            return false;
        }
        if (swapchain_window_ != window_ || !renderer_.has_window_swapchain()) {
            if (!renderer_.initialize_for_window(window_, frame.width, frame.height)) {
                frame_ready_ = false;
                swapchain_window_ = nullptr;
                ShowWindow(window_, SW_HIDE);
                return false;
            }
            swapchain_window_ = window_;
        }
        if (!renderer_.present_window(frame, vsync)) {
            frame_ready_ = false;
            ShowWindow(window_, SW_HIDE);
            return false;
        }
        position_for_frame(parent, frame.width, frame.height);
        frame_ready_ = true;
        ShowWindow(window_, visible ? SW_SHOWNA : SW_HIDE);
        return true;
    }

    // Do not reveal a stale or failed DXGI surface over the GDI/DIB fallback.
    void set_visible(bool visible) noexcept {
        if (IsWindow(window_))
            ShowWindow(window_, visible && frame_ready_ ? SW_SHOWNA : SW_HIDE);
    }

    [[nodiscard]] bool active() const noexcept {
        return frame_ready_ && renderer_.has_window_swapchain() && IsWindow(window_);
    }

private:
    void position_for_frame(HWND parent, std::uint32_t frame_width,
                            std::uint32_t frame_height) noexcept {
        RECT client{};
        if (!GetClientRect(parent, &client) || frame_width == 0 || frame_height == 0)
            return;
        const int available_width = (std::max)(1, static_cast<int>(client.right) - 250);
        const int available_height = (std::max)(1, static_cast<int>(client.bottom) - 145);
        int width = (std::min)(static_cast<int>(frame_width), available_width);
        int height = static_cast<int>(
            static_cast<std::uint64_t>(frame_height) * width / frame_width);
        if (height > available_height) {
            height = available_height;
            width = static_cast<int>(
                static_cast<std::uint64_t>(frame_width) * height / frame_height);
        }
        if (width <= 0 || height <= 0) return;
        // Visibility is controlled separately after a successful Present().
        SetWindowPos(window_, HWND_TOP, 230, 125, width, height, SWP_NOACTIVATE);
    }

    HWND window_{};
    HWND swapchain_window_{};
    gpu::Direct3D11RendererBackend renderer_{};
    bool frame_ready_{false};
};

} // namespace onix360::ui
#endif
