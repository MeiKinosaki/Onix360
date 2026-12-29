#pragma once

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <span>

namespace onix360::gpu {

// Writes the current software framebuffer as a binary PPM (P6) image.
// Pixels use the emulator's 0xAARRGGBB host-side representation.
[[nodiscard]] inline bool write_framebuffer_ppm(
    std::ostream& output, std::uint32_t width, std::uint32_t height,
    std::span<const std::uint32_t> pixels) {
    if (width == 0U || height == 0U ||
        static_cast<std::uint64_t>(width) * height != pixels.size())
        return false;

    output << "P6\n" << width << ' ' << height << "\n255\n";
    for (const auto pixel : pixels) {
        const char rgb[3]{
            static_cast<char>((pixel >> 16U) & 0xFFU),
            static_cast<char>((pixel >> 8U) & 0xFFU),
            static_cast<char>(pixel & 0xFFU)};
        output.write(rgb, sizeof(rgb));
        if (!output) return false;
    }
    return static_cast<bool>(output);
}

} // namespace onix360::gpu
