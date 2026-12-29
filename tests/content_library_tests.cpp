#include "onix360/storage/content_library.hpp"
#include "onix360/storage/content_loader.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
    int failures = 0;
    const auto root = std::filesystem::temp_directory_path() / "onix360_content_library_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const auto god = root / "Content" / "0000000000000000" / "12345678" / "00007000";
    const auto xbla = root / "Content" / "0000000000000000" / "12345678" / "000D0000";
    const auto dlc = root / "Content" / "0000000000000000" / "12345678" / "00000002";
    const auto tu = root / "Content" / "0000000000000000" / "12345678" / "000B0000";
    std::filesystem::create_directories(god, ec);
    std::filesystem::create_directories(xbla, ec);
    std::filesystem::create_directories(dlc, ec);
    std::filesystem::create_directories(tu, ec);
    std::filesystem::create_directories(root / "Packages", ec);

    auto touch = [](const std::filesystem::path& path) {
        std::ofstream file(path, std::ios::binary);
        file << "placeholder";
    };
    touch(god / "Data0000");
    const auto fragment_order = root / "FragmentOrder";
    std::filesystem::create_directories(fragment_order, ec);
    touch(fragment_order / "dAtA0");
    touch(fragment_order / "data1.bin");
    touch(fragment_order / "Data2");
    touch(fragment_order / "dAtA3");
    touch(fragment_order / "Data4");
    touch(fragment_order / "Data5");
    touch(fragment_order / "Data6");
    touch(fragment_order / "Data7");
    touch(fragment_order / "Data8");
    touch(fragment_order / "Data9");
    touch(fragment_order / "Data10");
    touch(fragment_order / "unrelated.bin");
    touch(root / "Packages" / "sample.CON");
    touch(root / "Packages" / "sample.live");
    touch(root / "Packages" / "sample.pirs");
    touch(root / "Packages" / "ignore.bin");

    // A valid synthetic STFS package without an extension, as commonly found
    // in the XBLA 000D0000 content directory.
    const auto extensionless = xbla / "58410A7B00000000";
    std::vector<unsigned char> package(0xC000, 0);
    package[0] = 'L'; package[1] = 'I'; package[2] = 'V'; package[3] = 'E';
    auto be32 = [&](std::size_t o, std::uint32_t v) {
        package[o] = static_cast<unsigned char>(v >> 24);
        package[o+1] = static_cast<unsigned char>(v >> 16);
        package[o+2] = static_cast<unsigned char>(v >> 8);
        package[o+3] = static_cast<unsigned char>(v);
    };
    be32(0x340, 0x971A);
    be32(0x344, 0x000D0000);
    be32(0x348, 2);
    be32(0x360, 0x58410A7B);
    package[0x379] = 0x24;
    package[0x37B] = 0x01;
    package[0x37C] = 0x01; // one file-table block
    package[0x37D] = 0x00;
    package[0x37E] = 0x00;
    package[0x380] = 0x00; package[0x381] = 0x00; package[0x382] = 0x00;
    be32(0x395, 10); // allocated blocks
    be32(0x399, 2);  // unallocated blocks
    const char* xexName = "default.xex";
    for (std::size_t i = 0; xexName[i]; ++i) package[0xB000+i] = static_cast<unsigned char>(xexName[i]);
    package[0xB028] = static_cast<unsigned char>(0x40u | 11u);
    package[0xB029] = 1; package[0xB02C] = 1; package[0xB02F] = 1;
    package[0xB032] = 0xFF; package[0xB033] = 0xFF;
    be32(0xB034, 0x100);
    {
        std::ofstream out(extensionless, std::ios::binary);
        out.write(reinterpret_cast<const char*>(package.data()), static_cast<std::streamsize>(package.size()));
    }

    const auto entries = onix360::storage::ContentLibrary::scan(root);
    if (entries.size() != 5) {
        std::cerr << "Expected four content folders and one valid extensionless XBLA package; invalid named STFS placeholders must be ignored; got "
                  << entries.size() << "\n";
        ++failures;
    }
    auto count = [&](const char* format) {
        int result = 0;
        for (const auto& entry : entries) if (entry.format == format) ++result;
        return result;
    };
    if (count("GOD") != 1 || count("XBLA") != 1 || count("DLC") != 1 ||
        count("Title Update") != 1 || count("STFS Package") != 0) {
        std::cerr << "Content type identification failed\n";
        ++failures;
    }
    bool found_extensionless_xbla = false;
    for (const auto& entry : entries) {
        if (entry.path == extensionless) {
            found_extensionless_xbla = entry.kind == onix360::storage::ContentKind::XboxLiveArcade &&
                entry.format == "XBLA STFS Package" && entry.stfs_header_valid &&
                entry.stfs_file_table_valid && entry.contains_default_xex &&
                entry.title_id == 0x58410A7Bu;
        }
    }
    if (!found_extensionless_xbla) {
        std::cerr << "Extensionless XBLA STFS package was not recognized and inspected\n";
        ++failures;
    }
    const auto chunks = onix360::storage::ContentLoader::find_god_data_chunks(fragment_order);
    if (chunks.size() != 11 || chunks[0].filename() != "dAtA0" ||
        chunks[1].filename() != "data1.bin" || chunks[2].filename() != "Data2" ||
        chunks[3].filename() != "dAtA3" || chunks[10].filename() != "Data10") {
        std::cerr << "GOD chunks were not resolved in numeric order\n";
        ++failures;
    }

    const auto sparse_fragments = root / "SparseFragments";
    std::filesystem::create_directories(sparse_fragments, ec);
    touch(sparse_fragments / "Data0000");
    touch(sparse_fragments / "Data0002");
    if (!onix360::storage::ContentLoader::find_god_data_chunks(sparse_fragments).empty()) {
        std::cerr << "GOD fragment sequence with a missing index was accepted\\n";
        ++failures;
    }

    touch(fragment_order / "Data02");
    if (!onix360::storage::ContentLoader::find_god_data_chunks(fragment_order).empty()) {
        std::cerr << "Ambiguous duplicate GOD fragment index was accepted\\n";
        ++failures;
    }

    if (!onix360::storage::ContentLibrary::scan(root / "missing").empty()) {
        std::cerr << "Missing folder should produce an empty content library\n";
        ++failures;
    }

    // Content scanning must include secondary library roots (e.g. removable USB drives)
    // and must not duplicate entries when the same root is supplied twice.
    const auto usb_root = root / "USB";
    const auto usb_god = usb_root / "Content" / "0000000000000000" / "87654321" / "00007000";
    std::filesystem::create_directories(usb_god, ec);
    touch(usb_god / "Data0000");
    const auto multi_root_entries = onix360::storage::ContentLibrary::scan_roots(
        {root, usb_root, usb_root});
    int multi_root_god_count = 0;
    bool found_usb_god = false;
    for (const auto& entry : multi_root_entries) {
        if (entry.format == "GOD") ++multi_root_god_count;
        if (entry.path == usb_god && entry.format == "GOD") found_usb_god = true;
    }
    if (multi_root_god_count != 2 || !found_usb_god) {
        std::cerr << "GOD content on secondary/removable root was not found exactly once\n";
        ++failures;
    }

    std::filesystem::remove_all(root, ec);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
