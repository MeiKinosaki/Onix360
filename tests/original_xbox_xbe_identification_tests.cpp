#include "onix360/original_xbox/xbe_identification.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {
void put_le32(std::span<std::uint8_t> b, std::size_t o, std::uint32_t v) {
    b[o] = static_cast<std::uint8_t>(v);
    b[o + 1] = static_cast<std::uint8_t>(v >> 8U);
    b[o + 2] = static_cast<std::uint8_t>(v >> 16U);
    b[o + 3] = static_cast<std::uint8_t>(v >> 24U);
}
bool check(bool ok, const char* message) {
    if (!ok) std::cerr << "FAIL: " << message << '\n';
    return ok;
}
}

int main() {
    using namespace onix360::original_xbox::xbe;
    std::array<std::uint8_t, 0x400> bytes{};
    bytes[0] = 'X'; bytes[1] = 'B'; bytes[2] = 'E'; bytes[3] = 'H';
    constexpr std::uint32_t base = 0x00010000U;
    constexpr std::size_t certificate = 0x200U;
    constexpr std::size_t section_table = certificate + 0xD0U;
    constexpr std::size_t section = section_table;
    put_le32(bytes, 0x104, base);
    put_le32(bytes, 0x108, static_cast<std::uint32_t>(certificate));
    put_le32(bytes, 0x10C, 0x1000);
    put_le32(bytes, 0x110, 0x178);
    put_le32(bytes, 0x118, base + static_cast<std::uint32_t>(certificate));
    put_le32(bytes, 0x11C, 1);
    put_le32(bytes, 0x120, base + static_cast<std::uint32_t>(section_table));
    put_le32(bytes, 0x128, (base + 0x400) ^ kEntryPointKeyRetail);
    put_le32(bytes, certificate, 0xD0);
    put_le32(bytes, certificate + 4, 0x12345678);
    put_le32(bytes, certificate + 8, 0x4D530001);
    bytes[certificate + 0x0C] = 'T';
    bytes[certificate + 0x0D] = 0;
    put_le32(bytes, certificate + 0x9C, 0x800000FF);
    put_le32(bytes, certificate + 0xA0, 0x00000007);
    put_le32(bytes, certificate + 0xA4, 0xFFFFFFFF);
    put_le32(bytes, certificate + 0xA8, 1);
    put_le32(bytes, certificate + 0xAC, 1);

    put_le32(bytes, section, 0x00000004);
    put_le32(bytes, section + 4, base + 0x400);
    put_le32(bytes, section + 8, 0x100);
    put_le32(bytes, section + 12, 0x380);
    put_le32(bytes, section + 16, 0x20);
    put_le32(bytes, section + 20, base + 0x500);
    put_le32(bytes, section + 24, 3);
    put_le32(bytes, section + 28, 4);
    put_le32(bytes, section + 32, 5);
    for (std::size_t i = 0; i < 20; ++i)
        bytes[section + 36 + i] = static_cast<std::uint8_t>(0xA0U + i);

    Identification id{};
    if (!check(identify(bytes, id) == IdentifyResult::Xbe, "recognize XBEH signature"))
        return EXIT_FAILURE;
    Header header{};
    if (!check(parse_header(bytes, header) == ParseResult::Ok, "parse header, certificate and section"))
        return EXIT_FAILURE;
    if (!check(header.sections.size() == 1 && header.entry_point == base + 0x400,
               "expose validated section and entry point")) return EXIT_FAILURE;
    if (!check(header.sections[0].name_address == base + 0x500 &&
               header.sections[0].reference_count == 3 &&
               header.sections[0].head_shared_page_reference_count == 4 &&
               header.sections[0].tail_shared_page_reference_count == 5 &&
               header.sections[0].digest[0] == 0xA0 &&
               header.sections[0].digest[19] == 0xB3,
               "decode all section-header metadata and SHA-1 digest bytes")) return EXIT_FAILURE;
    if (!check(header.certificate.title_id == 0x4D530001 &&
               header.certificate.title_name[0] == 'T' &&
               header.certificate.allowed_media == 0x800000FF,
               "decode common certificate metadata")) return EXIT_FAILURE;
    if (!check(header.entry_point_encoding == EntryPointEncoding::Retail,
               "identify retail entry-point encoding")) return EXIT_FAILURE;
    auto debug_entry = bytes;
    put_le32(debug_entry, 0x128, (base + 0x400) ^ kEntryPointKeyDebug);
    if (!check(parse_header(debug_entry, header) == ParseResult::Ok &&
               header.entry_point_encoding == EntryPointEncoding::Debug &&
               header.entry_point == base + 0x400,
               "decode debug entry-point encoding")) return EXIT_FAILURE;
    auto beta_entry = bytes;
    put_le32(beta_entry, 0x128, (base + 0x400) ^ kEntryPointKeyBeta);
    if (!check(parse_header(beta_entry, header) == ParseResult::Ok &&
               header.entry_point_encoding == EntryPointEncoding::Beta &&
               header.entry_point == base + 0x400,
               "decode beta entry-point encoding")) return EXIT_FAILURE;

    auto bad_magic = bytes;
    bad_magic[0] = 'Z';
    if (!check(parse_header(bad_magic, header) == ParseResult::BadIdentification,
               "reject wrong signature")) return EXIT_FAILURE;
    auto bad_entry = bytes;
    put_le32(bad_entry, 0x128, 0xFFFFFFFFU);
    if (!check(parse_header(bad_entry, header) == ParseResult::InvalidEntryPoint,
               "reject entry point outside image")) return EXIT_FAILURE;
    auto bad_count = bytes;
    put_le32(bad_count, 0x11C, 0xffffffffU);
    if (!check(parse_header(bad_count, header) == ParseResult::InvalidSectionCount,
               "bound section count")) return EXIT_FAILURE;
    auto bad_table = bytes;
    put_le32(bad_table, 0x120, base + static_cast<std::uint32_t>(section_table + 8));
    if (!check(parse_header(bad_table, header) == ParseResult::SectionTableOutOfRange,
               "reject section table not following certificate")) return EXIT_FAILURE;
    auto bad_certificate_size = bytes;
    put_le32(bad_certificate_size, certificate, 0x80);
    if (!check(parse_header(bad_certificate_size, header) == ParseResult::InvalidCertificateSize,
               "reject undersized certificate")) return EXIT_FAILURE;
    auto bad_certificate_address = bytes;
    put_le32(bad_certificate_address, 0x118, base + 0x1F0);
    if (!check(parse_header(bad_certificate_address, header) == ParseResult::CertificateOutOfRange,
               "reject certificate address inconsistent with header size")) return EXIT_FAILURE;

    auto bad_raw = bytes;
    put_le32(bad_raw, section + 12, 0x3F0);
    put_le32(bad_raw, section + 16, 0x40);
    if (!check(parse_header(bad_raw, header) == ParseResult::InvalidSectionRange,
               "reject section raw range beyond file")) return EXIT_FAILURE;
    auto overlap = bytes;
    put_le32(overlap, 0x11C, 2);
    const std::size_t second = section + kSectionHeaderSize;
    put_le32(overlap, second + 4, base + 0x480);
    put_le32(overlap, second + 8, 0x100);
    put_le32(overlap, second + 12, 0x3A0);
    put_le32(overlap, second + 16, 0x20);
    if (!check(parse_header(overlap, header) == ParseResult::OverlappingSections,
               "reject overlapping virtual sections")) return EXIT_FAILURE;

    auto bad_virtual = bytes;
    put_le32(bad_virtual, section + 4, base + 0x1000);
    if (!check(parse_header(bad_virtual, header) == ParseResult::InvalidSectionRange,
               "reject virtual section outside image")) return EXIT_FAILURE;
    auto raw_larger_than_virtual = bytes;
    put_le32(raw_larger_than_virtual, section + 16, 0x101);
    if (!check(parse_header(raw_larger_than_virtual, header) == ParseResult::InvalidSectionRange,
               "reject raw section larger than virtual section")) return EXIT_FAILURE;
    auto bad_header_size = bytes;
    put_le32(bad_header_size, 0x108, 0x100);
    if (!check(parse_header(bad_header_size, header) == ParseResult::InvalidHeaderSize,
               "reject header size smaller than fixed XBE header")) return EXIT_FAILURE;

    auto short_file = bytes;
    short_file.resize(kMinimumHeaderSize - 1);
    if (!check(identify(short_file, id) == IdentifyResult::TooSmall,
               "reject truncated XBE header during identification")) return EXIT_FAILURE;

    std::cout << "Original Xbox XBE header and certificate parser tests passed\n";
    return EXIT_SUCCESS;
}
