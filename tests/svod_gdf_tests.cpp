#include "onix360/storage/svod_gdf.hpp"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <iterator>
#include <string>
#include <vector>

static void put_le16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v); b[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
static void put_le32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[o + i] = static_cast<std::uint8_t>(v >> (8 * i));
}
static void put_be32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[o + i] = static_cast<std::uint8_t>(v >> (24 - 8 * i));
}

int main() {
    auto bytes = std::vector<std::uint8_t>(0x12000, 0);
    bytes[0] = 'P'; bytes[1] = 'I'; bytes[2] = 'R'; bytes[3] = 'S';
    put_be32(bytes, 0x340, 0x971A);
    bytes[0x379] = 0x24;
    put_be32(bytes, 0x39D, 1); // one self-contained SVOD data file
    bytes[0x3A9] = 1; // SVOD
    bytes[0x392] = 1; // one SVOD data block
    put_be32(bytes, 0x3A9, 1);
    bytes[0x379 + 0x18] = 0; // standard single-file layout
    bytes[0x379 + 0x19] = 1;
    bytes[0x379 + 0x1C] = 0;

    constexpr std::size_t magic = 0xD000;
    const char media[] = "MICROSOFT*XBOX*MEDIA";
    std::copy(media, media + 20, bytes.begin() + magic);
    put_le32(bytes, magic + 0x14, 4); // root directory block
    put_le32(bytes, magic + 0x18, 1);

    // Root block 4 maps to 0xF000 and contains a "game" directory.
    const std::size_t root_entry = 0xF000;
    put_le16(bytes, root_entry, 0); // left node
    put_le16(bytes, root_entry + 2, 0); // right node
    put_le32(bytes, root_entry + 4, 8); // child directory block
    put_le32(bytes, root_entry + 8, 1); // non-empty directory
    bytes[root_entry + 12] = 0x10; // directory attribute
    const std::string directory_name = "game";
    bytes[root_entry + 13] = static_cast<std::uint8_t>(directory_name.size());
    std::copy(directory_name.begin(), directory_name.end(), bytes.begin() + root_entry + 14);

    // Child block 8 maps to 0x11000 and contains default.xex.
    const std::size_t child_entry = 0x11000;
    put_le16(bytes, child_entry, 0);
    put_le16(bytes, child_entry + 2, 0);
    put_le32(bytes, child_entry + 4, 6); // file data block
    put_le32(bytes, child_entry + 8, 5); // file length
    bytes[child_entry + 12] = 0; // normal file
    const std::string name = "default.xex";
    bytes[child_entry + 13] = static_cast<std::uint8_t>(name.size());
    std::copy(name.begin(), name.end(), bytes.begin() + child_entry + 14);

    // SVOD block 6 maps to 0x10000 in a single-file image.
    const std::string payload = "XEX2!";
    std::copy(payload.begin(), payload.end(), bytes.begin() + 0x10000);

    const auto root = std::filesystem::temp_directory_path() / "onix360_svod_single_file_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    // Numeric fragment filenames must be ordered by their numeric index,
    // not lexicographically (which would place "10" before "2").
    {
        auto header = std::vector<std::uint8_t>(0x971A, 0);
        header[0] = 'P'; header[1] = 'I'; header[2] = 'R'; header[3] = 'S';
        put_be32(header, 0x340, 0x971A);
        header[0x379] = 0x24;
        put_be32(header, 0x39D, 11);
        header[0x392] = 1; // non-zero SVOD data block count
        header[0x3A9] = 0;
        put_be32(header, 0x3A9, 1);
        const auto multi_header = root / "multi.svod";
        {
            std::ofstream out(multi_header, std::ios::binary);
            out.write(reinterpret_cast<const char*>(header.data()),
                      static_cast<std::streamsize>(header.size()));
        }
        const auto fragments_dir = root / "multi.svod.data";
        std::filesystem::create_directories(fragments_dir, ec);
        for (unsigned index = 0; index < 11; ++index) {
            std::vector<std::uint8_t> fragment(index == 0 ? 0x12014 : 1, 0);
            if (index == 0) {
                const char media_magic[] = "MICROSOFT*XBOX*MEDIA";
                std::copy(media_magic, media_magic + 20, fragment.begin() + 0x12000);
                const char xsf_magic[] = "XSF";
                std::copy(xsf_magic, xsf_magic + 3, fragment.begin() + 0x2000);
            }
            std::ofstream out(fragments_dir / std::to_string(index), std::ios::binary);
            out.write(reinterpret_cast<const char*>(fragment.data()),
                      static_cast<std::streamsize>(fragment.size()));
        }
        const auto inspection = onix360::storage::SvodContainer::inspect(multi_header);
        if (!inspection || inspection.fragments.size() != 11 ||
            inspection.fragments[0].filename() != "0" ||
            inspection.fragments[1].filename() != "1" ||
            inspection.fragments[2].filename() != "2" ||
            inspection.fragments[10].filename() != "10") {
            std::cerr << "SVOD numeric fragment ordering failed\\n";
            std::filesystem::remove_all(root, ec);
            return EXIT_FAILURE;
        }
    }

    const auto package = root / "sample.svod";
    {
        std::ofstream out(package, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }

    const auto parsed = onix360::storage::SvodGdfReader::read(package);
    if (!parsed || parsed.entries.size() != 2 ||
        parsed.entries[1].relative_path.generic_string() != "game/default.xex" ||
        parsed.entries[1].size != payload.size()) {
        std::cerr << "SVOD GDF directory parsing failed\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }

    const auto& executable_entry = parsed.entries[1];
    auto random_reader = onix360::storage::SvodGdfReader::make_read_at(
        parsed.inspection, executable_entry);
    std::array<std::uint8_t, 5> random_payload{};
    if (!random_reader || !random_reader(0, random_payload) ||
        !std::equal(random_payload.begin(), random_payload.end(),
                    payload.begin(), payload.end())) {
        std::cerr << "SVOD random-access reader returned incorrect bytes\\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }
    std::array<std::uint8_t, 1> out_of_range{};
    if (random_reader(executable_entry.size, out_of_range)) {
        std::cerr << "SVOD random-access reader accepted an out-of-range read\\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }

    onix360::storage::GuestFileSystem guest_files;
    onix360::storage::StfsParseError mount_error{};
    if (!onix360::storage::SvodGdfReader::mount_read_only(
            package, guest_files, mount_error)) {
        std::cerr << "SVOD guest filesystem mount failed: "
                  << static_cast<int>(mount_error) << "\\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }
    const auto guest_handle = guest_files.open("game/default.xex");
    std::array<std::uint8_t, 5> guest_payload{};
    const auto guest_read = guest_handle
        ? guest_files.read(*guest_handle, guest_payload)
        : std::optional<std::uint64_t>{};
    if (!guest_read || *guest_read != payload.size() ||
        !std::equal(guest_payload.begin(), guest_payload.end(),
                    payload.begin(), payload.end())) {
        std::cerr << "Mounted SVOD guest file did not return expected bytes\\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }
    if (!guest_files.close(*guest_handle)) {
        std::cerr << "Mounted SVOD guest file handle did not close\\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }

    onix360::storage::StfsParseError error{};
    const auto destination = root / "extracted";
    if (!onix360::storage::SvodGdfReader::extract(package, destination, error)) {
        std::cerr << "SVOD GDF extraction failed: " << static_cast<int>(error) << "\n";
        std::filesystem::remove_all(root, ec);
        return EXIT_FAILURE;
    }
    std::ifstream extracted(destination / "game" / "default.xex", std::ios::binary);
    const std::string actual((std::istreambuf_iterator<char>(extracted)), {});
    std::filesystem::remove_all(root, ec);
    if (actual != payload) {
        std::cerr << "SVOD extracted payload mismatch\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
