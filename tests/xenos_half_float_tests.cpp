#include "onix360/gpu/xenos_half_float.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

int main() {
    using onix360::gpu::detail::half_to_float;

    if (half_to_float(0x0000U) != 0.0F) return 1;
    if (!std::signbit(half_to_float(0x8000U))) return 2;
    if (half_to_float(0x3C00U) != 1.0F) return 3;
    if (half_to_float(0xC000U) != -2.0F) return 4;
    if (half_to_float(0x0001U) != std::ldexp(1.0F, -24)) return 5;
    if (half_to_float(0x03FFU) != 1023.0F * std::ldexp(1.0F, -24)) return 6;
    if (!std::isinf(half_to_float(0x7C00U))) return 7;
    if (!std::isinf(half_to_float(0xFC00U)) || !std::signbit(half_to_float(0xFC00U))) return 8;
    if (!std::isnan(half_to_float(0x7E00U))) return 9;

    std::cout << "Xenos half-float conversion tests passed\n";
    return 0;
}
