#pragma once
#include "onix360/gpu/renderer_backend.hpp"
#include "onix360/gpu/xenos_framebuffer.hpp"
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace onix360::gpu {

// Frame pixels are packed as 0xAARRGGBB words (BGRA byte order on little-endian hosts).
// Native upload backends must preserve that channel order when creating textures.
struct RendererFrameView {
    std::uint32_t width{};
    std::uint32_t height{};
    std::span<const std::uint32_t> pixels_argb32{};
};

class IRendererBackend {
public:
    virtual ~IRendererBackend() = default;
    [[nodiscard]] virtual RendererBackend backend() const noexcept = 0;
    [[nodiscard]] virtual bool initialize(std::uint32_t width,
                                          std::uint32_t height) = 0;
    [[nodiscard]] virtual bool present(RendererFrameView frame) = 0;
};

// Host-memory presentation target for the software path. Rasterization is
// performed by XenosFramebuffer; this adapter owns a bounded presented copy.
class SoftwareRendererBackend final : public IRendererBackend {
public:
    explicit SoftwareRendererBackend(std::size_t memory_budget_bytes = 16U * 1024U * 1024U) noexcept
        : memory_budget_bytes_(memory_budget_bytes) {}

    [[nodiscard]] bool set_memory_budget_bytes(std::size_t budget) noexcept {
        if (front_buffer_.size() > budget / sizeof(std::uint32_t)) return false;
        memory_budget_bytes_ = budget;
        return true;
    }

    [[nodiscard]] std::size_t memory_budget_bytes() const noexcept {
        return memory_budget_bytes_;
    }

    [[nodiscard]] std::size_t allocated_bytes() const noexcept {
        return front_buffer_.size() * sizeof(std::uint32_t);
    }

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Software;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        if (!valid_dimensions(width, height)) return false;
        const auto pixels = static_cast<std::size_t>(width) * height;
        if (pixels > memory_budget_bytes_ / sizeof(std::uint32_t)) return false;
        try {
            std::vector<std::uint32_t> replacement(pixels, 0xFF000000U);
            front_buffer_.swap(replacement);
        } catch (...) {
            return false;
        }
        width_ = width;
        height_ = height;
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (frame.width != width_ || frame.height != height_ ||
            frame.pixels_argb32.size() != static_cast<std::size_t>(width_) * height_ ||
            front_buffer_.empty()) return false;
        std::copy(frame.pixels_argb32.begin(), frame.pixels_argb32.end(), front_buffer_.begin());
        ++present_count_;
        return true;
    }

    [[nodiscard]] bool present(const XenosFramebuffer& framebuffer) {
        const auto& source = framebuffer.pixels();
        return present({framebuffer.width(), framebuffer.height(),
                        std::span<const std::uint32_t>(source.data(), source.size())});
    }

    [[nodiscard]] std::span<const std::uint32_t> front_buffer() const noexcept {
        return front_buffer_;
    }
    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

private:
    [[nodiscard]] static bool valid_dimensions(std::uint32_t width,
                                              std::uint32_t height) noexcept {
        return width != 0 && height != 0 && width <= 1920 && height <= 1080;
    }
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::size_t memory_budget_bytes_{16U * 1024U * 1024U};
    std::vector<std::uint32_t> front_buffer_{};
    std::uint64_t present_count_{};
};
} // namespace onix360::gpu
