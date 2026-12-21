#include "onix360/xex/xex_image_loader.hpp"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <utility>

static void put_be32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    b[o] = static_cast<std::uint8_t>(v >> 24);
    b[o + 1] = static_cast<std::uint8_t>(v >> 16);
    b[o + 2] = static_cast<std::uint8_t>(v >> 8);
    b[o + 3] = static_cast<std::uint8_t>(v);
}

int main() {
    std::vector<std::uint8_t> bytes(0x20000, 0);
    bytes[0] = 'X'; bytes[1] = 'E'; bytes[2] = 'X'; bytes[3] = '2';
    put_be32(bytes, 8, 0x10000); // PE data offset beyond bounded header window
    put_be32(bytes, 16, 0x11000);
    put_be32(bytes, 20, 1);
    put_be32(bytes, 24, 0x00010100);
    put_be32(bytes, 28, 0x82000000);
    const auto path = std::filesystem::temp_directory_path() / "onix360_xex_loader_test.xex";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    const auto result = onix360::xex::XexImageLoader::inspect(path);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (!result || result.plan.entry_point != 0x82000000 ||
        result.plan.file_size != bytes.size()) {
        std::cerr << "XEX launch plan inspection failed\n";
        return EXIT_FAILURE;
    }
    // An XEX that declares imports must not be treated as validated unless
    // both the kernel export registry and guest MMU are supplied. The early
    // rejection must leave caller RAM and mappings untouched.
    onix360::memory::PhysicalMemory guarded_ram(0x4000);
    const std::array<std::uint8_t, 4> guard{{0x11, 0x22, 0x33, 0x44}};
    if (guarded_ram.write(0x1000, guard) != onix360::memory::MemoryResult::Ok)
        return EXIT_FAILURE;
    onix360::memory::AddressSpace guarded_as;
    onix360::xex::FullXexImage import_image{};
    import_image.header.has_import_libraries = true;
    onix360::xex::LoadDiagnostics guarded_diagnostics{};
    const auto rejected_import_image = onix360::xex::XexImageLoader::load_validated(
        import_image, guarded_ram, 0x1000, 0x82000000,
        onix360::crypto::XexKeySet::Retail, nullptr, nullptr, &guarded_diagnostics);
    std::array<std::uint8_t, 4> after_guard{};
    if (rejected_import_image ||
        guarded_diagnostics.stage != onix360::xex::LoadStage::Metadata ||
        guarded_ram.read(0x1000, after_guard) != onix360::memory::MemoryResult::Ok ||
        after_guard != guard || guarded_as.translate(0x82000000, onix360::memory::Access::Read, guarded_ram).result != onix360::memory::MemoryResult::Unmapped) {
        std::cerr << "XEX loader accepted unresolved imports or mutated guest state\n";
        return EXIT_FAILURE;
    }

    // Detailed diagnostics preserve the exact parser stage while the legacy
    // LoadError API remains unchanged. No real game image is used.
    const auto diagnostic_path = std::filesystem::temp_directory_path() /
        "onix360_xex_diagnostic_test.xex";
    {
        std::ofstream out(diagnostic_path, std::ios::binary);
        const std::array<std::uint8_t, 24> malformed{{
            'X','E','X','2', 0,0,0,0, 0,0,0,24,
            0,0,0,0, 0,0,0,24, 0,0,0,0
        }};
        out.write(reinterpret_cast<const char*>(malformed.data()),
                  static_cast<std::streamsize>(malformed.size()));
    }
    onix360::xex::FullXexImage untouched{};
    untouched.bytes = {0xA5, 0x5A};
    onix360::xex::LoadDiagnostics diagnostics{};
    const auto diagnostic_error =
        onix360::xex::XexImageLoader::read_complete_diagnostic(
            diagnostic_path, untouched, diagnostics);
    std::filesystem::remove(diagnostic_path, ec);
    if (diagnostic_error != onix360::xex::LoadError::InvalidHeader ||
        diagnostics.error != onix360::xex::LoadError::InvalidHeader ||
        diagnostics.header_result != onix360::xex::ParseResult::MissingEntryPoint ||
        diagnostics.file_size != 24 ||
        untouched.bytes != std::vector<std::uint8_t>{0xA5, 0x5A}) {
        std::cerr << "XEX detailed diagnostic or failure atomicity failed\n";
        return EXIT_FAILURE;
    }

    const auto missing_path = std::filesystem::temp_directory_path() /
        "onix360_xex_missing_diagnostic_test.xex";
    diagnostics = {};
    if (onix360::xex::XexImageLoader::read_complete_diagnostic(
            missing_path, untouched, diagnostics) !=
            onix360::xex::LoadError::CannotOpen ||
        diagnostics.error != onix360::xex::LoadError::CannotOpen) {
        std::cerr << "XEX missing-file diagnostic failed\n";
        return EXIT_FAILURE;
    }
    // Owned container/XEX buffers can be transferred into the parser.
    // This avoids keeping the ISO/GOD staging vector alive beside a second
    // full copy while metadata is parsed.
    std::vector<std::uint8_t> transferred{
        'X', 'E', 'X', '2', 0, 0, 0, 0
    };
    onix360::xex::FullXexImage transferred_output{};
    const auto transferred_error =
        onix360::xex::XexImageLoader::read_complete_bytes(
            std::move(transferred), transferred_output);
    if (transferred_error != onix360::xex::LoadError::InvalidFileSize ||
        !transferred.empty() || !transferred_output.bytes.empty()) {
        std::cerr << "Owned XEX buffer was not transferred with failure atomicity\\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
