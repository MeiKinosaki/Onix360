#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace onix360::original_xbox::xbe {

inline constexpr std::size_t kMinimumHeaderSize = 0x178U;
inline constexpr std::size_t kSectionHeaderSize = 56U;
inline constexpr std::uint32_t kMaximumSectionCount = 4096U;

enum class IdentifyResult : std::uint8_t { Xbe, TooSmall, BadMagic };
struct Identification { std::uint32_t magic{}; std::size_t file_size{}; };

[[nodiscard]] constexpr IdentifyResult identify(
    std::span<const std::uint8_t> bytes, Identification& output) noexcept {
    if (bytes.size() < kMinimumHeaderSize) return IdentifyResult::TooSmall;
    if (bytes[0] != 'X' || bytes[1] != 'B' || bytes[2] != 'E' || bytes[3] != 'H')
        return IdentifyResult::BadMagic;
    output.magic = 0x48454258U;
    output.file_size = bytes.size();
    return IdentifyResult::Xbe;
}

enum class ParseResult : std::uint8_t {
    Ok, BadIdentification, InvalidHeaderSize, InvalidImageSize,
    InvalidBaseAddress, InvalidEntryPoint, InvalidSectionCount,
    SectionTableOutOfRange, InvalidSectionRange, OverlappingSections
};

struct Section {
    std::uint32_t flags{};
    std::uint32_t virtual_address{};
    std::uint32_t virtual_size{};
    std::uint32_t raw_address{};
    std::uint32_t raw_size{};
};

struct Header {
    std::uint32_t base_address{};
    std::uint32_t header_size{};
    std::uint32_t image_size{};
    std::uint32_t image_header_size{};
    std::uint32_t certificate_address{};
    std::uint32_t section_count{};
    std::uint32_t section_table_address{};
    std::uint32_t entry_point{};
    std::vector<Section> sections;
};

[[nodiscard]] constexpr std::uint32_t read_le32(
    std::span<const std::uint8_t> b, std::size_t o) noexcept {
    return static_cast<std::uint32_t>(b[o]) |
        (static_cast<std::uint32_t>(b[o + 1]) << 8U) |
        (static_cast<std::uint32_t>(b[o + 2]) << 16U) |
        (static_cast<std::uint32_t>(b[o + 3]) << 24U);
}

[[nodiscard]] constexpr bool range_fits(
    std::uint64_t offset, std::uint64_t size, std::uint64_t limit) noexcept {
    return offset <= limit && size <= limit - offset;
}

// Parses the fixed header and section directory. It validates file-backed
// section ranges and virtual ranges, but does not yet parse the certificate,
// resolve section names, relocate/import the image, or map guest memory.
[[nodiscard]] inline ParseResult parse_header(
    std::span<const std::uint8_t> bytes, Header& output) {
    Identification identification{};
    if (identify(bytes, identification) != IdentifyResult::Xbe)
        return ParseResult::BadIdentification;

    Header parsed{};
    parsed.base_address = read_le32(bytes, 0x104);
    parsed.header_size = read_le32(bytes, 0x108);
    parsed.image_size = read_le32(bytes, 0x10C);
    parsed.image_header_size = read_le32(bytes, 0x110);
    parsed.certificate_address = read_le32(bytes, 0x118);
    parsed.section_count = read_le32(bytes, 0x11C);
    parsed.section_table_address = read_le32(bytes, 0x120);
    parsed.entry_point = read_le32(bytes, 0x128);

    if (parsed.header_size < kMinimumHeaderSize ||
        parsed.header_size > bytes.size() ||
        parsed.image_header_size < kMinimumHeaderSize ||
        parsed.image_header_size > parsed.header_size)
        return ParseResult::InvalidHeaderSize;
    if (parsed.image_size == 0 || parsed.image_size < parsed.header_size)
        return ParseResult::InvalidImageSize;
    if (parsed.base_address == 0 ||
        parsed.base_address > std::numeric_limits<std::uint32_t>::max() - parsed.image_size)
        return ParseResult::InvalidBaseAddress;
    if (parsed.section_count == 0 || parsed.section_count > kMaximumSectionCount)
        return ParseResult::InvalidSectionCount;
    if (parsed.entry_point < parsed.base_address ||
        static_cast<std::uint64_t>(parsed.entry_point) >=
            static_cast<std::uint64_t>(parsed.base_address) + parsed.image_size)
        return ParseResult::InvalidEntryPoint;

    if (parsed.section_table_address < parsed.base_address)
        return ParseResult::SectionTableOutOfRange;
    const std::uint64_t table_offset =
        static_cast<std::uint64_t>(parsed.section_table_address) - parsed.base_address;
    const std::uint64_t table_bytes =
        static_cast<std::uint64_t>(parsed.section_count) * kSectionHeaderSize;
    if (!range_fits(table_offset, table_bytes, parsed.header_size) ||
        !range_fits(table_offset, table_bytes, bytes.size()))
        return ParseResult::SectionTableOutOfRange;

    parsed.sections.reserve(parsed.section_count);
    for (std::uint32_t i = 0; i < parsed.section_count; ++i) {
        const auto at = static_cast<std::size_t>(table_offset +
            static_cast<std::uint64_t>(i) * kSectionHeaderSize);
        Section s{};
        s.flags = read_le32(bytes, at);
        s.virtual_address = read_le32(bytes, at + 4);
        s.virtual_size = read_le32(bytes, at + 8);
        s.raw_address = read_le32(bytes, at + 12);
        s.raw_size = read_le32(bytes, at + 16);

        const std::uint64_t image_end =
            static_cast<std::uint64_t>(parsed.base_address) + parsed.image_size;
        if (s.virtual_address < parsed.base_address ||
            !range_fits(s.virtual_address, s.virtual_size, image_end) ||
            s.raw_size > s.virtual_size ||
            !range_fits(s.raw_address, s.raw_size, bytes.size()))
            return ParseResult::InvalidSectionRange;

        for (const auto& prior : parsed.sections) {
            const std::uint64_t a0 = s.virtual_address;
            const std::uint64_t a1 = a0 + s.virtual_size;
            const std::uint64_t b0 = prior.virtual_address;
            const std::uint64_t b1 = b0 + prior.virtual_size;
            if (s.virtual_size != 0 && prior.virtual_size != 0 &&
                a0 < b1 && b0 < a1)
                return ParseResult::OverlappingSections;
        }
        parsed.sections.push_back(s);
    }
    output = std::move(parsed);
    return ParseResult::Ok;
}

} // namespace onix360::original_xbox::xbe
