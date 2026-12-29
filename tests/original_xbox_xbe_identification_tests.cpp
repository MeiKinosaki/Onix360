#include "onix360/original_xbox/xbe_identification.hpp"

#include <array>
#include <cstdlib>
#include <cstdint>
#include <iostream>

int main() {
    using namespace onix360::original_xbox::xbe;
    std::array<std::uint8_t, kMinimumHeaderSize> bytes{};
    Identification result{};
    if (identify(bytes, result) != IdentifyResult::BadMagic) return EXIT_FAILURE;
    bytes[0] = 'X'; bytes[1] = 'B'; bytes[2] = 'E'; bytes[3] = 'H';
    if (identify(bytes, result) != IdentifyResult::Xbe) return EXIT_FAILURE;
    if (result.magic != 0x48454258U || result.file_size != bytes.size()) return EXIT_FAILURE;
    if (identify(std::span<const std::uint8_t>(bytes.data(), 3), result) !=
        IdentifyResult::TooSmall) return EXIT_FAILURE;
    std::cout << "Original Xbox XBE identification tests passed\n";
    return EXIT_SUCCESS;
}
