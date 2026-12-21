#include "onix360/kernel/kernel_runtime.hpp"
#include "onix360/machine/xenon_core.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/xex/xex_image_loader.hpp"
#include "onix360/gpu/framebuffer_image.hpp"

#include <algorithm>
#include <fstream>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>

namespace {
constexpr std::uint64_t kPhysicalBase = 0x1000;
constexpr std::size_t kDefaultInstructionBudget = 10000000;
constexpr std::size_t kMaximumInstructionBudget = 1000000000;

std::uint32_t read_le32(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    if (at > bytes.size() || bytes.size() - at < 4) return 0;
    return static_cast<std::uint32_t>(bytes[at]) |
        (static_cast<std::uint32_t>(bytes[at + 1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[at + 2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[at + 3]) << 24U);
}
}

int main(int argc, char** argv) {
    using namespace onix360;
    if (argc < 2 || argc > 4) {
        std::cerr << "Usage: Onix360-XEX-Probe <game-or-homebrew.xex> [instruction-budget] [framebuffer.ppm]\n";
        return 2;
    }

    std::size_t instruction_budget = kDefaultInstructionBudget;
    if (argc == 3) {
        errno = 0;
        char* end = nullptr;
        const auto parsed = std::strtoull(argv[2], &end, 10);
        if (errno != 0 || end == argv[2] || *end != '\0' ||
            parsed == 0 || parsed > kMaximumInstructionBudget) {
            std::cerr << "Invalid instruction budget; use a value from 1 to "
                      << kMaximumInstructionBudget << ".\n";
            return 2;
        }
        instruction_budget = static_cast<std::size_t>(parsed);
    }

    const std::filesystem::path path(argv[1]);
    xex::FullXexImage image{};
    xex::LoadDiagnostics diagnostics{};
    const auto read_result = xex::XexImageLoader::read_complete_diagnostic(
        path, image, diagnostics);
    if (read_result != xex::LoadError::None) {
        std::cerr << "XEX read/metadata parse failed (load code "
                  << static_cast<unsigned>(read_result) << ").\n"
                  << "File size: " << diagnostics.file_size << " bytes\n"
                  << "Header parser: " << static_cast<unsigned>(diagnostics.header_result) << "\n"
                  << "Security parser: " << static_cast<unsigned>(diagnostics.security_result) << "\n"
                  << "FileFormatInfo parser: " << static_cast<unsigned>(diagnostics.format_result) << "\n"
                  << "FileFormatInfo offset: 0x" << std::hex
                  << diagnostics.format_info_offset << std::dec << "\n"
                  << "FileFormatInfo size: " << diagnostics.format_info_size << " bytes\n"
                  << "Image size: " << diagnostics.image_size << " bytes\n"
                  << "Encryption type: " << static_cast<unsigned>(diagnostics.encryption) << "\n"
                  << "Compression type: " << static_cast<unsigned>(diagnostics.compression) << "\n"
                  << "Import parser: " << static_cast<unsigned>(diagnostics.import_result) << "\n";
        return 3;
    }

    std::size_t total_import_records = 0;
    if (image.header.has_import_libraries) {
        std::cout << "XEX import-library diagnostic\n"
                  << "Import libraries parsed: " << image.imports.libraries.size() << "\n";
        for (const auto& library : image.imports.libraries) {
            total_import_records += library.import_count;
            std::cout << "  " << library.name
                      << " | id=0x" << std::hex << library.library_id
                      << " | version=0x" << library.version
                      << " | minimum=0x" << library.minimum_version << std::dec
                      << " | records=" << library.import_count << "\n";
        }
        std::cout << "Total import records: " << total_import_records << "\n";
    }

    std::uint32_t guest_base = image.security.load_address;
    if (guest_base == 0) {
        const auto pe = static_cast<std::size_t>(image.header.pe_data_offset);
        if (pe > image.bytes.size() || image.bytes.size() - pe < 0x40) {
            std::cerr << "Invalid PE image offset.\n";
            return 6;
        }
        const auto pe_offset = read_le32(image.bytes, pe + 0x3C);
        const auto optional = pe + pe_offset + 4U + 20U;
        if (optional > image.bytes.size() || image.bytes.size() - optional < 32) {
            std::cerr << "Truncated PE optional header.\n";
            return 6;
        }
        guest_base = read_le32(image.bytes, optional + 28U);
    }
    if (guest_base == 0) {
        std::cerr << "Could not determine XEX guest image base.\n";
        return 6;
    }

    const std::uint64_t required = kPhysicalBase + image.format.image_size + 0x10000U;
    if (required > std::numeric_limits<std::size_t>::max()) return 7;
    const auto ram_size = static_cast<std::size_t>((required + 0xFFFU) & ~0xFFFULL);
    memory::PhysicalMemory ram(ram_size);

    // Exercise the production import path instead of rejecting every XEX
    // that contains imports. KernelRuntime only has the exports implemented
    // by this emulator; unknown ordinals still fail closed in the resolver.
    kernel::KernelRuntime kernel;
    memory::AddressSpace guest_address_space;
    xex::LoadDiagnostics load_diagnostics{};
    const auto validated = xex::XexImageLoader::load_validated(
        image, ram, kPhysicalBase, guest_base, crypto::XexKeySet::Retail,
        &kernel, &guest_address_space, &load_diagnostics);
    if (!validated) {
        std::cerr << "XEX validation/load failed.\n"
                  << "Load error category: " << static_cast<unsigned>(load_diagnostics.error) << "\n"
                  << "Failure stage: " << static_cast<unsigned>(load_diagnostics.stage) << "\n"
                  << "Import resolver error: " << static_cast<unsigned>(load_diagnostics.import_error) << "\n"
                  << "Missing import: " << (load_diagnostics.failed_import_library.empty() ? "<not identified>" : load_diagnostics.failed_import_library) << " ordinal 0x" << std::hex << load_diagnostics.failed_import_ordinal << std::dec << "\n"
                  << "Decrypt error code: " << static_cast<unsigned>(load_diagnostics.decrypt_error_code) << "\n"
                  << "Transform error code: " << static_cast<unsigned>(load_diagnostics.transform_error_code) << "\n"
                  << "Page-hash error code: " << static_cast<unsigned>(load_diagnostics.page_hash_error_code) << "\n"
                  << "PE map error code: " << static_cast<unsigned>(load_diagnostics.pe_map_error_code) << "\n"
                  << "Import-table error code: " << static_cast<unsigned>(load_diagnostics.import_result) << "\n"
                  << "Imports present: " << (image.header.has_import_libraries ? "yes" : "no")
                  << "; registered exports are a partial compatibility set.\n"
                  << "RSA signature verification is not performed by this probe.\n";
        return 8;
    }

    machine::XenonCore core;
    core.attach_kernel_runtime(kernel);
    const auto map_result = core.map_validated_xex(*validated);
    if (map_result != memory::MemoryResult::Ok) {
        std::cerr << "Could not install validated XEX guest page mappings (code "
                  << static_cast<unsigned>(map_result) << ").\n";
        return 9;
    }
    if (core.start_xex(*validated, ram) != machine::LaunchResult::Started) {
        std::cerr << "Entry point is not executable; launch refused.\n";
        return 9;
    }

    if (!core.gpu.configure_framebuffer(640U, 480U)) {
        std::cerr << "Could not allocate the bounded software framebuffer.\n";
        return 9;
    }

    std::cout << "Onix360 XEX execution probe\n"
              << "File: " << path.filename().string() << "\n"
              << "Entry: 0x" << std::hex << core.state.pc << std::dec << "\n"
              << "RAM: " << ram.size() / (1024U * 1024U) << " MiB\n"
              << "RSA signature: NOT VERIFIED\n"
              << "Kernel/XAM exports: partial implementation; unresolved imports stop loading\n"
              << "GPU: software PM4 scaffold only; native Xenos shaders unavailable\n"
              << "Executing at most " << instruction_budget << " Xenon instructions...\n";

    const auto batch = core.run(ram, instruction_budget);
    std::cout << "Instructions executed: " << batch.instructions_executed << "\n"
              << "Stop reason: " << static_cast<unsigned>(batch.stop_reason) << "\n"
              << "Instruction budget reached: " << (batch.instruction_limit_reached ? "yes" : "no") << "\n"
              << "Final PC: 0x" << std::hex << core.state.pc << std::dec << "\n"
              << "r3: 0x" << std::hex << core.state.gpr[3] << std::dec << "\n"
              << "GPU framebuffer presents: " << core.gpu.framebuffer().present_count() << "\n";

    if (argc == 4) {
        const auto& framebuffer = core.gpu.framebuffer();
        const auto& pixels = framebuffer.front_buffer().empty()
            ? framebuffer.pixels() : framebuffer.front_buffer();
        std::ofstream frame_output(argv[3], std::ios::binary);
        if (!frame_output || !gpu::write_framebuffer_ppm(
                frame_output, framebuffer.width(), framebuffer.height(), pixels)) {
            std::cerr << "Could not write framebuffer image: " << argv[3] << "\n";
            return 11;
        }
        std::cout << "Framebuffer image written: " << argv[3] << " ("
                  << framebuffer.width() << "x" << framebuffer.height() << ")\n";
    }
    return batch.instructions_executed != 0 ? 0 : 10;
}
