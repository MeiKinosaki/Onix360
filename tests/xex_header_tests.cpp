#include "onix360/xex/xex_header.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {
int failures = 0;
void check(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\\n'; ++failures; }
}
void put_be32(std::array<std::uint8_t, 128>& bytes, std::size_t at, std::uint32_t value) {
    bytes[at] = static_cast<std::uint8_t>(value >> 24U);
    bytes[at + 1U] = static_cast<std::uint8_t>(value >> 16U);
    bytes[at + 2U] = static_cast<std::uint8_t>(value >> 8U);
    bytes[at + 3U] = static_cast<std::uint8_t>(value);
}
void put_be16(std::array<std::uint8_t, 128>& bytes, std::size_t at, std::uint16_t value) {
    bytes[at] = static_cast<std::uint8_t>(value >> 8U);
    bytes[at + 1U] = static_cast<std::uint8_t>(value);
}
}

int main() {
    using namespace onix360::xex;
    std::array<std::uint8_t, 128> file{};
    file[0] = 'X'; file[1] = 'E'; file[2] = 'X'; file[3] = '2';
    put_be32(file, 8, 48);
    put_be32(file, 16, 40);
    put_be32(file, 20, 1);
    put_be32(file, 24, 0x00010100U);
    put_be32(file, 28, 0x00012000U);
    Header header{};
    check(parse_header(file, header) == ParseResult::Ok,
          "parse XEX2 fixed header and optional entry point");
    check(header.entry_point == 0x00012000U && header.has_entry_point,
          "extract entry point optional header");
    check(header.pe_data_offset == 48U, "extract PE data offset");

    auto bad_magic = file;
    bad_magic[0] = 'N';
    check(parse_header(bad_magic, header) == ParseResult::BadMagic,
          "reject non-XEX2 magic");
    auto truncated = file;
    put_be32(truncated, 20, 99);
    check(parse_header(truncated, header) == ParseResult::TruncatedHeader,
          "reject truncated optional-header directory");
    std::array<std::uint8_t, 8> short_file{};
    check(parse_header(short_file, header) == ParseResult::TooSmall,
          "reject undersized XEX file");

    // Synthetic FileFormatInfo: unencrypted, uncompressed image.
    Header format_header{};
    format_header.has_file_format_info = true;
    format_header.file_format_info_offset = 64;
    format_header.security_info_offset = 32;
    put_be32(file, 64, 8);
    put_be16(file, 68, 0);
    put_be16(file, 70, 0);
    put_be32(file, 36, 16);
    FileFormatInfo format{};
    check(parse_file_format_info(file, format_header, format) == FormatParseResult::Ok,
          "parse valid uncompressed FileFormatInfo");
    check(format.image_size == 16 && format.compression == XexCompression::None,
          "extract image size and compression type");

    auto invalid_info = file;
    put_be32(invalid_info, 64, 7);
    check(parse_file_format_info(invalid_info, format_header, format) ==
              FormatParseResult::InvalidSizes,
          "reject FileFormatInfo smaller than fixed fields");
    auto unsupported = file;
    put_be16(unsupported, 68, 7);
    check(parse_file_format_info(unsupported, format_header, format) ==
              FormatParseResult::UnsupportedType,
          "reject unknown XEX encryption type");
    auto zero_image = file;
    put_be32(zero_image, 36, 0);
    check(parse_file_format_info(zero_image, format_header, format) ==
              FormatParseResult::InvalidSizes,
          "reject zero-sized XEX image");
    auto truncated_security = file;
    format_header.security_info_offset = 124;
    check(parse_file_format_info(truncated_security, format_header, format) ==
              FormatParseResult::Truncated,
          "reject truncated SecurityInfo image-size field");

    // Basic block sizes must sum exactly to the declared image size.
    auto basic = file;
    put_be32(basic, 64, 16);
    put_be16(basic, 70, static_cast<std::uint16_t>(XexCompression::Basic));
    put_be32(basic, 72, 4);
    put_be32(basic, 76, 12);
    format_header.security_info_offset = 32;
    put_be32(basic, 36, 16);
    check(parse_file_format_info(basic, format_header, format) == FormatParseResult::Ok,
          "parse valid Basic compression block table");
    check(format.basic_blocks.size() == 1 && format.basic_blocks[0].data_size == 4 &&
              format.basic_blocks[0].zero_size == 12,
          "extract Basic compression block sizes");
    put_be32(basic, 76, 11);
    check(parse_file_format_info(basic, format_header, format) ==
              FormatParseResult::InvalidSizes,
          "reject Basic block table whose output size does not match image");

    if (failures == 0) std::cout << "Onix360 XEX header tests passed\\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
