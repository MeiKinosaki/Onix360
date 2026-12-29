#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace onix360::original_xbox::xbe {

inline constexpr std::size_t kMinimumHeaderSize = 0x178U;
inline constexpr std::size_t kSectionHeaderSize = 56U;
inline constexpr std::uint32_t kMinimumCertificateSize = 0xD0U;
inline constexpr std::uint32_t kEntryPointKeyBeta = 0xE682F45BU;
inline constexpr std::uint32_t kEntryPointKeyDebug = 0x94859D4BU;
inline constexpr std::uint32_t kEntryPointKeyRetail = 0xA8FC57ABU;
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
    CertificateOutOfRange, InvalidCertificateSize, SectionTableOutOfRange,
    InvalidSectionRange, OverlappingSections
};

struct Section {
    std::uint32_t flags{};
    std::uint32_t virtual_address{};
    std::uint32_t virtual_size{};
    std::uint32_t raw_address{};
    std::uint32_t raw_size{};
    std::uint32_t name_address{};
    std::uint32_t reference_count{};
    std::uint32_t head_shared_page_reference_count{};
    std::uint32_t tail_shared_page_reference_count{};
    std::array<std::uint8_t, 20> digest{};
};

struct Certificate {
    std::uint32_t size{};
    std::uint32_t timestamp{};
    std::uint32_t title_id{};
    std::array<std::uint16_t, 40> title_name{};
    std::uint32_t allowed_media{};
    std::uint32_t game_region{};
    std::uint32_t game_ratings{};
    std::uint32_t disc_number{};
    std::uint32_t version{};
};

enum class EntryPointEncoding : std::uint8_t { Debug, Retail, Beta };

struct Header {
    std::uint32_t base_address{};
    std::uint32_t header_size{};
    std::uint32_t image_size{};
    std::uint32_t image_header_size{};
    std::uint32_t certificate_address{};
    std::uint32_t section_count{};
    std::uint32_t section_table_address{};
    std::uint32_t encoded_entry_point{};
    std::uint32_t entry_point{}; // Decoded guest virtual address.
    EntryPointEncoding entry_point_encoding{EntryPointEncoding::Debug};
    Certificate certificate{};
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

// Parses the fixed header, certificate's common v1 fields, and section directory.
// Extended certificate bytes are range-checked but preserved only in the source.
// This does not verify the XBE signature, resolve section names/imports, relocate,
// or map guest memory.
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
    // The XBE entry point is XOR-encoded. Try the documented Debug and
    // Retail keys, plus the known Beta key, and accept only an address inside
    // the declared image. Keep the encoded word for diagnostics.
    parsed.encoded_entry_point = read_le32(bytes, 0x128);
    const std::uint64_t image_end =
        static_cast<std::uint64_t>(parsed.base_address) + parsed.image_size;
    constexpr std::array<std::pair<std::uint32_t, EntryPointEncoding>, 3> entry_keys{{
        {kEntryPointKeyDebug, EntryPointEncoding::Debug},
        {kEntryPointKeyRetail, EntryPointEncoding::Retail},
        {kEntryPointKeyBeta, EntryPointEncoding::Beta},
    }};
    bool decoded_entry_point = false;
    for (const auto& [key, encoding] : entry_keys) {
        const auto candidate = parsed.encoded_entry_point ^ key;
        if (candidate >= parsed.base_address && candidate < image_end) {
            parsed.entry_point = candidate;
            parsed.entry_point_encoding = encoding;
            decoded_entry_point = true;
            break;
        }
    }
    if (!decoded_entry_point) return ParseResult::InvalidEntryPoint;

    // XBE layout: image headers, certificate at BaseAddress + HeaderSize,
    // then the section-header array immediately after the certificate.
    if (parsed.certificate_address < parsed.base_address)
        return ParseResult::CertificateOutOfRange;
    const std::uint64_t certificate_offset =
        static_cast<std::uint64_t>(parsed.certificate_address) - parsed.base_address;
    if (certificate_offset != parsed.header_size ||
        !range_fits(certificate_offset, 4U, bytes.size()) ||
        !range_fits(certificate_offset, 4U, parsed.image_size))
        return ParseResult::CertificateOutOfRange;
    const auto certificate_size = read_le32(bytes, static_cast<std::size_t>(certificate_offset));
    if (certificate_size < kMinimumCertificateSize)
        return ParseResult::InvalidCertificateSize;
    if (!range_fits(certificate_offset, certificate_size, bytes.size()) ||
        !range_fits(certificate_offset, certificate_size, parsed.image_size))
        return ParseResult::CertificateOutOfRange;

    parsed.certificate.size = certificate_size;
    parsed.certificate.timestamp = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 4U);
    parsed.certificate.title_id = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 8U);
    for (std::size_t i = 0; i < parsed.certificate.title_name.size(); ++i) {
        const auto at = static_cast<std::size_t>(certificate_offset) + 0x0CU + i * 2U;
        parsed.certificate.title_name[i] =
            static_cast<std::uint16_t>(bytes[at]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[at + 1U]) << 8U);
    }
    parsed.certificate.allowed_media = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 0x9CU);
    parsed.certificate.game_region = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 0xA0U);
    parsed.certificate.game_ratings = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 0xA4U);
    parsed.certificate.disc_number = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 0xA8U);
    parsed.certificate.version = read_le32(bytes, static_cast<std::size_t>(certificate_offset) + 0xACU);

    const std::uint64_t expected_sections =
        static_cast<std::uint64_t>(parsed.base_address) + certificate_offset + certificate_size;
    if (expected_sections > std::numeric_limits<std::uint32_t>::max() ||
        parsed.section_table_address != expected_sections)
        return ParseResult::SectionTableOutOfRange;
    const std::uint64_t table_offset =
        static_cast<std::uint64_t>(parsed.section_table_address) - parsed.base_address;
    const std::uint64_t table_bytes =
        static_cast<std::uint64_t>(parsed.section_count) * kSectionHeaderSize;
    if (!range_fits(table_offset, table_bytes, bytes.size()) ||
        !range_fits(table_offset, table_bytes, parsed.image_size))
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
        s.name_address = read_le32(bytes, at + 20);
        s.reference_count = read_le32(bytes, at + 24);
        s.head_shared_page_reference_count = read_le32(bytes, at + 28);
        s.tail_shared_page_reference_count = read_le32(bytes, at + 32);
        for (std::size_t digest_byte = 0; digest_byte < s.digest.size(); ++digest_byte)
            s.digest[digest_byte] = bytes[at + 36 + digest_byte];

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
