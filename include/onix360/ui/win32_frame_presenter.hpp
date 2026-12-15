#pragma once

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace onix360::ui {

// CPU-backed Win32 presentation surface. Xenos produces the guest RGBA frame;
// this class snapshots it into a top-down DIB that the window can scale with GDI.
class Win32FramePresenter {
public:
    Win32FramePresenter() = default;
    Win32FramePresenter(const Win32FramePresenter&) = delete;
    Win32FramePresenter& operator=(const Win32FramePresenter&) = delete;

    ~Win32FramePresenter() { release(); }

    [[nodiscard]] bool present(std::uint32_t width, std::uint32_t height,
                               std::span<const std::uint32_t> rgba8) {
        if (width == 0 || height == 0 || width > 1920 || height > 1080 ||
            rgba8.size() != static_cast<std::size_t>(width) * height)
            return false;
        if ((width != width_ || height != height_ || !bits_) &&
            !create_surface(width, height))
            return false;
        std::memcpy(bits_, rgba8.data(), rgba8.size_bytes());
        ++present_count_;
        return true;
    }

    [[nodiscard]] bool draw(HDC target, int x, int y,
                            int width, int height) const noexcept {
        if (!target || !memory_dc_ || !bitmap_ || !bits_ ||
            width_ == 0 || height_ == 0 || width <= 0 || height <= 0)
            return false;
        return StretchBlt(target, x, y, width, height, memory_dc_, 0, 0,
                          static_cast<int>(width_), static_cast<int>(height_),
                          SRCCOPY) != FALSE;
    }

    [[nodiscard]] bool ready() const noexcept {
        return memory_dc_ && bitmap_ && bits_ && width_ != 0 && height_ != 0;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

private:
    [[nodiscard]] bool create_surface(std::uint32_t width,
                                      std::uint32_t height) noexcept {
        release_surface();
        memory_dc_ = CreateCompatibleDC(nullptr);
        if (!memory_dc_) return false;

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* dib_bits = nullptr;
        bitmap_ = CreateDIBSection(memory_dc_, &info, DIB_RGB_COLORS,
                                   &dib_bits, nullptr, 0);
        if (!bitmap_ || !dib_bits) {
            release_surface();
            return false;
        }
        previous_bitmap_ = SelectObject(memory_dc_, bitmap_);
        if (!previous_bitmap_ || previous_bitmap_ == HGDI_ERROR) {
            previous_bitmap_ = nullptr;
            release_surface();
            return false;
        }
        bits_ = dib_bits;
        width_ = width;
        height_ = height;
        return true;
    }

    void release_surface() noexcept {
        if (memory_dc_ && previous_bitmap_)
            SelectObject(memory_dc_, previous_bitmap_);
        previous_bitmap_ = nullptr;
        if (bitmap_) DeleteObject(bitmap_);
        bitmap_ = nullptr;
        if (memory_dc_) DeleteDC(memory_dc_);
        memory_dc_ = nullptr;
        bits_ = nullptr;
        width_ = height_ = 0;
    }

    void release() noexcept {
        release_surface();
        present_count_ = 0;
    }

    HDC memory_dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_bitmap_{};
    void* bits_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t present_count_{};
};

} // namespace onix360::ui
#endif
