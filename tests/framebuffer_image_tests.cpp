#include "onix360/gpu/framebuffer_image.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>

int main() {
    using onix360::gpu::write_framebuffer_ppm;
    constexpr std::array<std::uint32_t, 2> pixels{
        0xFF336699U, 0xFF00A1FEU};
    std::ostringstream output(std::ios::binary);
    if (!write_framebuffer_ppm(output, 2U, 1U, pixels))
        return EXIT_FAILURE;

    const std::string bytes = output.str();
    const std::string header = "P6\n2 1\n255\n";
    if (bytes.size() != header.size() + 6U ||
        bytes.compare(0, header.size(), header) != 0)
        return EXIT_FAILURE;
    const std::array<unsigned char, 6> expected{0x33U, 0x66U, 0x99U,
                                                0x00U, 0xA1U, 0xFEU};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (static_cast<unsigned char>(bytes[header.size() + i]) != expected[i])
            return EXIT_FAILURE;
    }

    std::ostringstream invalid;
    if (write_framebuffer_ppm(invalid, 2U, 2U, pixels))
        return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
