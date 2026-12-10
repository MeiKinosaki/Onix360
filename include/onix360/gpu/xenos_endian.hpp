#pragma once

#include <cstdint>

namespace onix360::gpu {

// Apply the four Xenos GPU memory endian modes to one aligned DWORD.
// Returns false for reserved/invalid mode values.
[[nodiscard]] inline constexpr bool apply_xenos_endian(
    std::uint32_t value, std::uint32_t mode,
    std::uint32_t& output) noexcept {
    switch (mode) {
        case 0U:
            output = value;
            return true;
        case 1U: // Swap bytes within each 16-bit halfword.
            output = ((value & 0x00FF00FFU) << 8U) |
                     ((value & 0xFF00FF00U) >> 8U);
            return true;
        case 2U: // Reverse all four bytes.
            output = ((value & 0x000000FFU) << 24U) |
                     ((value & 0x0000FF00U) << 8U) |
                     ((value & 0x00FF0000U) >> 8U) |
                     ((value & 0xFF000000U) >> 24U);
            return true;
        case 3U: // Swap the two 16-bit halfwords.
            output = (value << 16U) | (value >> 16U);
            return true;
        default:
            return false;
    }
}

} // namespace onix360::gpu
