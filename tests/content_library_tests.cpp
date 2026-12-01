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

    const auto entries = onix360::storage::ContentLibrary::scan(root);
    if (entries.size() != 7) {
        std::cerr << "Expected four content folders and three STFS package candidates; got "
                  << entries.size() << "\n";
        ++failures;
    }
    auto count = [&](const char* format) {
        int result = 0;
        for (const auto& entry : entries) if (entry.format == format) ++result;
        return result;
    };
    if (count("GOD") != 1 || count("XBLA") != 1 || count("DLC") != 1 ||
        count("Title Update") != 1 || count("STFS Package") != 3) {
        std::cerr << "Content type identification failed\n";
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

    std::filesystem::remove_all(root, ec);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
