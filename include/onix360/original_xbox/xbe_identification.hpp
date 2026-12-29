#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace onix360::original_xbox::xbe {

inline constexpr std::size_t kMinimumHeaderSize = 0x178U;

enum class IdentifyResult : std::uint8_t {
    Xbe,
    TooSmall,
    BadMagic,
};

struct Identification {
    std::uint32_t magic{};
    std::size_t file_size{};
};

// XBE files store the ASCII signature "XBEH" at offset zero.
// This function intentionally identifies the container only; it does not
// parse untrusted header pointers or claim that the image is loadable.
[[nodiscard]] constexpr IdentifyResult identify(
    std::span<const std::uint8_t> bytes,
    Identification& output) noexcept {
    if (bytes.size() < kMinimumHeaderSize) return IdentifyResult::TooSmall;
    if (bytes[0] != 'X' || bytes[1] != 'B' ||
        bytes[2] != 'E' || bytes[3] != 'H') {
        return IdentifyResult::BadMagic;
    }
    output.magic = 0x48454258U;
    output.file_size = bytes.size();
    return IdentifyResult::Xbe;
}

} // namespace onix360::original_xbox::xbe
