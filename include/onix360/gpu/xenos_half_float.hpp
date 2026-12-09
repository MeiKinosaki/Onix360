#pragma once

#include <bit>
#include <cstdint>

namespace onix360::gpu::detail {

// Convert an IEEE-754 binary16 bit pattern to binary32 without requiring
// hardware half-float support. Handles signed zero, subnormals, infinities,
// and NaNs while preserving the payload bits.
[[nodiscard]] inline float half_to_float(std::uint16_t value) noexcept {
    const std::uint32_t sign = static_cast<std::uint32_t>(value & 0x8000U) << 16U;
    const std::uint32_t exponent = (value >> 10U) & 0x1FU;
    std::uint32_t mantissa = value & 0x03FFU;
    std::uint32_t bits{};

    if (exponent == 0U) {
        if (mantissa == 0U) {
            bits = sign;
        } else {
            int unbiased_exponent = -14;
            while ((mantissa & 0x0400U) == 0U) {
                mantissa <<= 1U;
                --unbiased_exponent;
            }
            mantissa &= 0x03FFU;
            bits = sign |
                (static_cast<std::uint32_t>(unbiased_exponent + 127) << 23U) |
                (mantissa << 13U);
        }
    } else if (exponent == 0x1FU) {
        bits = sign | 0x7F800000U | (mantissa << 13U);
    } else {
        bits = sign | ((exponent + 112U) << 23U) | (mantissa << 13U);
    }
    return std::bit_cast<float>(bits);
}

} // namespace onix360::gpu::detail
