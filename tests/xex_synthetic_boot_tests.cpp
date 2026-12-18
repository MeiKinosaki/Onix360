#include "onix360/machine/xenon_core.hpp"
#include "onix360/machine/game_session.hpp"
#include "onix360/kernel/kernel_heap.hpp"
#include "onix360/xex/xex_image_loader.hpp"
#include "onix360/crypto/sha1.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
void synthetic_kernel_service(onix360::cpu::XenonThreadState& state) noexcept {
    state.gpr[3] = 0xBEEFU;
}
void put16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v); b[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
void put32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[o + i] = static_cast<std::uint8_t>(v >> (8 * i));
}
void put_be16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v >> 8);
    b[o + 1U] = static_cast<std::uint8_t>(v);
}
void put_be32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    b[o] = static_cast<std::uint8_t>(v >> 24); b[o + 1] = static_cast<std::uint8_t>(v >> 16);
    b[o + 2] = static_cast<std::uint8_t>(v >> 8); b[o + 3] = static_cast<std::uint8_t>(v);
}
std::vector<std::uint8_t> make_synthetic_xbox_pe(bool call_kernel_import = false) {
    constexpr std::size_t pe = 0x80, coff = pe + 4, optional = coff + 20;
    constexpr std::size_t section = optional + 224, raw = 0x200;
    std::vector<std::uint8_t> image(0x400, 0);
    put16(image, 0, 0x5A4D); put32(image, 0x3C, static_cast<std::uint32_t>(pe));
    put32(image, pe, 0x00004550); put16(image, coff, 0x01F2);
    put16(image, coff + 2, 1); put16(image, coff + 16, 224);
    put16(image, optional, 0x010B); put32(image, optional + 16, 0x1000);
    put32(image, optional + 28, 0x82000000); put32(image, optional + 32, 0x1000);
    put32(image, optional + 36, 0x200); put32(image, optional + 56, 0x2000); put32(image, optional + 72, 0x10000);
    put32(image, optional + 76, 0x1000);
    put32(image, optional + 60, 0x200); put16(image, optional + 68, 14);
    put32(image, optional + 92, 16);
    image[section] = '.'; image[section + 1] = 't'; image[section + 2] = 'e';
    image[section + 3] = 'x'; image[section + 4] = 't';
    put32(image, section + 8, 0x200); put32(image, section + 12, 0x1000);
    put32(image, section + 16, 0x200); put32(image, section + 20, static_cast<std::uint32_t>(raw));
    put32(image, section + 36, 0xE0000020); // writable executable synthetic test page
    // XEX import records used by the loader-to-kernel integration test.
    // They are included before page hashing so the synthetic image remains
    // integrity-valid when loaded through the production path.
    put_be32(image, raw + 0x40, call_kernel_import ? 0x00000066U : 0x00000123U); // type 0: registered ordinal for integrated call
    put_be32(image, raw + 0x44, call_kernel_import ? 0x01000066U : 0x01000123U); // type 1: callable thunk
    // Synthetic PPC payload: LIS r6,0x8200; initialize r3/r4; STW/LWZ through
    // the mapped guest image page; then invoke the development test service.
    put_be32(image, raw, 0x3CC08200U);       // lis r6, 0x8200
    put_be32(image, raw + 4U, 0x3860002AU);  // li r3, 42
    put_be32(image, raw + 8U, 0x38800007U);  // li r4, 7
    put_be32(image, raw + 12U, 0x90661100U); // stw r3, 0x1100(r6)
    put_be32(image, raw + 16U, 0x80A61100U); // lwz r5, 0x1100(r6)
    put_be32(image, raw + 20U, 0x38000042U); // li r0, 0x42
    put_be32(image, raw + 24U, call_kernel_import ? 0x4800002DU : 0x44000002U); // bl import thunk, or development sc
    return image;
}
std::vector<std::uint8_t> make_synthetic_xex2(const std::vector<std::uint8_t>& pe) {
    constexpr std::size_t format_info = 0x80, security_info = 0x100, pe_offset = 0x300;
    std::vector<std::uint8_t> xex(pe_offset + pe.size(), 0);
    xex[0] = 'X'; xex[1] = 'E'; xex[2] = 'X'; xex[3] = '2';
    put_be32(xex, 8, pe_offset); put_be32(xex, 16, security_info); put_be32(xex, 20, 3);
    put_be32(xex, 24, 0x00010100); put_be32(xex, 28, 0x82001000);
    put_be32(xex, 32, 0x000003FF); put_be32(xex, 36, format_info);
    put_be32(xex, 40, 0x00020200); put_be32(xex, 44, 0x00020000); // XEX DefaultStackSize
    put_be32(xex, format_info, 8);
    put_be32(xex, security_info, 0x184 + 24);
    put_be32(xex, security_info + 4, static_cast<std::uint32_t>(pe.size()));
    put_be32(xex, security_info + 0x10C, 0x10000000); // 4 KiB page mode
    put_be32(xex, security_info + 0x180, 1);
    put_be32(xex, security_info + 0x184, 0x11); // one code page
    std::copy(pe.begin(), pe.end(), xex.begin() + pe_offset);
    std::vector<std::uint8_t> padded_page(0x1000, 0);
    std::copy(pe.begin(), pe.end(), padded_page.begin());
    const auto page_digest = onix360::crypto::sha1(padded_page);
    std::copy(page_digest.begin(), page_digest.end(), xex.begin() + security_info + 0x188);
    std::vector<std::uint8_t> authenticated = padded_page;
    authenticated.insert(authenticated.end(), xex.begin() + security_info + 0x184,
                         xex.begin() + security_info + 0x19C);
    const auto root_digest = onix360::crypto::sha1(authenticated);
    std::copy(root_digest.begin(), root_digest.end(), xex.begin() + security_info + 0x114);
    return xex;
}
std::vector<std::uint8_t> make_synthetic_xex2_with_kernel_import(
    const std::vector<std::uint8_t>& pe) {
    auto xex = make_synthetic_xex2(pe);
    // Add XEX_HEADER_IMPORT_LIBRARIES at the fourth optional-header slot.
    put_be32(xex, 20, 4);
    put_be32(xex, 48, 0x000103FFU);
    put_be32(xex, 52, 0x2A0U);

    // One xboxkrnl library, one padded name, and the paired type-0/type-1
    // guest import records already embedded at 0x82001040/0x82001044.
    constexpr std::size_t table = 0x2A0U;
    constexpr std::size_t library = table + 0x18U;
    put_be32(xex, table, 0x48U);       // complete table size
    put_be32(xex, table + 4U, 0x0CU); // string-table size
    put_be32(xex, table + 8U, 1U);    // one library name
    constexpr char name[] = "xboxkrnl";
    std::copy(name, name + sizeof(name), xex.begin() + table + 12U);
    put_be32(xex, library, 0x30U);    // library record plus two VAs
    put_be16(xex, library + 0x24U, 0U);
    put_be16(xex, library + 0x26U, 2U);
    put_be32(xex, library + 0x28U, 0x82001040U);
    put_be32(xex, library + 0x2CU, 0x82001044U);

    // The optional-header directory changes the authenticated XEX metadata.
    // Rebuild the root digest after adding the import-library directory so
    // GameSession exercises import resolution instead of failing page hashes.
    constexpr std::size_t security_info = 0x100U;
    std::vector<std::uint8_t> padded_page(0x1000U, 0U);
    std::copy(pe.begin(), pe.end(), padded_page.begin());
    std::vector<std::uint8_t> authenticated = padded_page;
    authenticated.insert(authenticated.end(), xex.begin() + security_info + 0x184U,
                         xex.begin() + security_info + 0x19CU);
    const auto root_digest = onix360::crypto::sha1(authenticated);
    std::copy(root_digest.begin(), root_digest.end(),
              xex.begin() + security_info + 0x114U);
    return xex;
}

}

int main() {
    using namespace onix360;
    const auto pe = make_synthetic_xbox_pe();
    const auto xex_bytes = make_synthetic_xex2(pe);
    const auto path = std::filesystem::temp_directory_path() / "onix360_synthetic_boot.xex";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(xex_bytes.data()),
                  static_cast<std::streamsize>(xex_bytes.size()));
        if (!out) return EXIT_FAILURE;
    }
    const auto inspected = xex::XexImageLoader::inspect(path);
    xex::FullXexImage complete_image{};
    const auto complete_read = xex::XexImageLoader::read_complete(path, complete_image);
    std::error_code ec; std::filesystem::remove(path, ec);
    if (complete_read != xex::LoadError::None ||
        complete_image.bytes.size() != xex_bytes.size() ||
        complete_image.security.image_size != pe.size() ||
        complete_image.format.compression != xex::XexCompression::None) {
        std::cerr << "Complete synthetic XEX2 read/SecurityInfo parse failed\n";
        return EXIT_FAILURE;
    }
    if (!inspected || inspected.plan.entry_point != 0x82001000 ||
        !complete_image.header.has_default_stack_size ||
        complete_image.header.default_stack_size != 0x00020000U) {
        std::cerr << "Synthetic XEX2 header inspection failed\n"; return EXIT_FAILURE;
    }
    xex::Header header{};
    if (xex::parse_header(xex_bytes, header, xex_bytes.size()) != xex::ParseResult::Ok) {
        std::cerr << "Synthetic XEX2 parse failed\n"; return EXIT_FAILURE;
    }
    xex::FileFormatInfo format{};
    if (xex::parse_file_format_info(xex_bytes, header, format) != xex::FormatParseResult::Ok ||
        format.image_size != pe.size() || format.compression != xex::XexCompression::None ||
        format.encryption != xex::XexEncryption::None) {
        std::cerr << "Synthetic XEX2 file-format metadata failed\n"; return EXIT_FAILURE;
    }
    memory::PhysicalMemory ram(0x10000);
    constexpr std::uint64_t physical_base = 0x2000;
    constexpr std::uint32_t guest_base = 0x82000000;
    const auto validated = xex::XexImageLoader::load_validated(
        complete_image, ram, physical_base, guest_base);
    if (!validated) {
        std::cerr << "Synthetic XEX2 integrity validation or PE mapping failed\n";
        return EXIT_FAILURE;
    }
    if (validated->stack_reserve_size() != 0x10000U ||
        validated->stack_commit_size() != 0x1000U ||
        !validated->has_default_stack_size() ||
        validated->default_stack_size() != 0x00020000U) {
        std::cerr << "Validated XEX did not preserve PE32 stack sizing metadata\n";
        return EXIT_FAILURE;
    }
    machine::XenonCore core;
    if (core.map_validated_xex(*validated) != memory::MemoryResult::Ok ||
        core.start_xex(*validated, ram) != machine::LaunchResult::Started) {
        std::cerr << "XenonCore rejected the loader-validated synthetic XEX2\n";
        return EXIT_FAILURE;
    }
    const auto first_batch = core.run(ram, 3);
    if (first_batch.instructions_executed != 3 ||
        !first_batch.instruction_limit_reached ||
        first_batch.stop_reason != machine::RunResult::Executed ||
        core.state.gpr[3] != 42 || core.state.gpr[4] != 7 ||
        core.state.pc != validated->guest_entry_point() + 12) {
        std::cerr << "Bounded Xenon batch did not execute first two XEX instructions\n";
        return EXIT_FAILURE;
    }
    const auto resumed_batch = core.run(ram, 2);
    if (resumed_batch.instructions_executed != 2 ||
        !resumed_batch.instruction_limit_reached ||
        resumed_batch.stop_reason != machine::RunResult::Executed ||
        core.state.gpr[5] != 42 ||
        core.state.pc != validated->guest_entry_point() + 20) {
        std::cerr << "Resumed Xenon batch did not complete synthetic XEX payload: executed=" << resumed_batch.instructions_executed << " limit=" << resumed_batch.instruction_limit_reached << " reason=" << static_cast<int>(resumed_batch.stop_reason) << " r5=" << core.state.gpr[5] << " pc=0x" << std::hex << core.state.pc << " expected=0x" << (validated->guest_entry_point() + 20) << std::dec << "\n";
        return EXIT_FAILURE;
    }
    // Launch the same validated image through its guest virtual entry.
    // The PE code page is physically at 0x3000 and mapped at 0x82001000.
    kernel::KernelRuntime synthetic_kernel;
    if (!synthetic_kernel.register_service(0x42, &synthetic_kernel_service))
        return EXIT_FAILURE;
    machine::XenonCore mmu_core;
    mmu_core.attach_kernel_runtime(synthetic_kernel);
    if (mmu_core.map_validated_xex(*validated) != memory::MemoryResult::Ok ||
        mmu_core.map_guest_page(0x00000000, 0x6000, 7) != memory::MemoryResult::Ok ||
        mmu_core.start_xex(*validated, ram) != machine::LaunchResult::Started ||
        mmu_core.state.pc != validated->guest_entry_point()) {
        std::cerr << "Automatic PE-section MMU mapping or XEX entry validation failed\n";
        return EXIT_FAILURE;
    }
    const auto mmu_batch = mmu_core.run(ram, 5);
    if (mmu_batch.instructions_executed != 5 || core.state.gpr[3] != 42 ||
        mmu_core.state.gpr[3] != 42 || mmu_core.state.gpr[4] != 7 ||
        mmu_core.state.gpr[5] != 42 || mmu_core.state.pc != 0x82001014) {
        std::cerr << "MMU-backed XEX code/data execution failed\n";
        return EXIT_FAILURE;
    }
    const auto kernel_batch = mmu_core.run(ram, 2);
    if (kernel_batch.instructions_executed != 2 ||
        mmu_core.state.gpr[3] != 0xBEEFU ||
        mmu_core.state.pc != 0x8200101C) {
        std::cerr << "XEX guest system-call dispatch failed\n";
        return EXIT_FAILURE;
    }
    // Verify guest data translation independently across the same address space.
    const std::array<std::uint8_t, 4> guest_data{0x12, 0x34, 0x56, 0x78};
    std::array<std::uint8_t, 4> guest_readback{};
    if (mmu_core.write_guest(ram, 0x24, guest_data) != memory::MemoryResult::Ok ||
        mmu_core.read_guest(ram, 0x24, guest_readback) != memory::MemoryResult::Ok ||
        guest_readback != guest_data) {
        std::cerr << "Guest virtual data read/write translation failed\n";
        return EXIT_FAILURE;
    }

    // The command-buffer bridge must fetch guest-visible PM4 words through MMU.
    if (!mmu_core.gpu.configure_framebuffer(16, 16)) return EXIT_FAILURE;
    const std::uint32_t pm4_words[4] = {
        0xC000F100U, 0xFF336699U, 0xC000F200U, 0x00000000U
    };
    std::array<std::uint8_t, 16> pm4_bytes{};
    for (unsigned w = 0; w < 4; ++w)
        for (unsigned b = 0; b < 4; ++b)
            pm4_bytes[w * 4U + b] = static_cast<std::uint8_t>(pm4_words[w] >> (24U - b * 8U));
    if (ram.write(0x7000, pm4_bytes) != memory::MemoryResult::Ok ||
        mmu_core.map_guest_page(0x82004000, 0x7000, 3) != memory::MemoryResult::Ok ||
        !mmu_core.execute_gpu_command_buffer(ram, 0x82004000, 4) ||
        mmu_core.gpu.framebuffer().present_count() != 1 ||
        mmu_core.gpu.framebuffer().pixels().front() != 0xFF336699U) {
        std::cerr << "MMU-backed guest PM4 clear/present bridge failed\n";
        return EXIT_FAILURE;
    }
    // End-to-end production loader integration: XEX type-0/type-1
    // records are decoded through the guest MMU, resolved against a real
    // KernelRuntime service, patched transactionally, then dispatched by
    // XenonCore at the guest thunk PC.
    memory::PhysicalMemory import_ram(0x10000);
    kernel::KernelRuntime import_kernel;
    machine::XenonCore import_core;
    import_core.attach_kernel_runtime(import_kernel);
    constexpr std::uint16_t import_ordinal = 0x0123U;
    constexpr std::uint16_t import_service_id = 0x0043U;
    if (!import_kernel.register_function_export("xboxkrnl.exe", import_ordinal,
            import_service_id, 0x1000U, &synthetic_kernel_service, import_ram)) {
        std::cerr << "Could not register synthetic production kernel export\n";
        return EXIT_FAILURE;
    }
    auto import_image = complete_image;
    import_image.header.has_import_libraries = true;
    xex::ImportLibraryRecord import_library{};
    import_library.name = "xboxkrnl";
    import_library.import_count = 2;
    import_library.import_thunks = {0x82001040U, 0x82001044U};
    import_image.imports.libraries.push_back(std::move(import_library));
    // Mirror GameSession: load_validated commits the import-bearing image
    // mappings directly into the core's own address space. The session then
    // enables the MMU and starts the guest entry without a second map pass.
    const auto import_validated = xex::XexImageLoader::load_validated(
        import_image, import_ram, 0x2000U, 0x82000000U,
        crypto::XexKeySet::Retail, &import_kernel, &import_core.address_space);
    if (!import_validated) {
        std::cerr << "Production XEX loader failed to resolve synthetic imports\n";
        return EXIT_FAILURE;
    }
    import_core.mmu_enabled = true;
    if (import_core.start_xex(*import_validated, import_ram) != machine::LaunchResult::Started) {
        std::cerr << "Validated import-bearing XEX could not be installed through session MMU path\n";
        return EXIT_FAILURE;
    }
    std::array<std::uint8_t, 4> patched_descriptor{};
    std::array<std::uint8_t, 8> patched_thunk{};
    if (import_ram.read(0x3040U, patched_descriptor) != memory::MemoryResult::Ok ||
        import_ram.read(0x3044U, patched_thunk) != memory::MemoryResult::Ok ||
        patched_descriptor != std::array<std::uint8_t,4>{0xDE,0xAD,0xC0,0xDE} ||
        patched_thunk != std::array<std::uint8_t,8>{
            0x44,0x00,0x00,0x42, 0x4E,0x80,0x00,0x20}) {
        std::cerr << "Production loader did not patch the XEX import descriptor/thunk\n";
        return EXIT_FAILURE;
    }
    import_core.state.reset(0x82001044U);
    import_core.state.lr = 0x82000200U;
    if (import_core.step(import_ram) != machine::RunResult::Executed ||
        import_core.state.gpr[3] != 0xBEEFU ||
        import_core.state.pc != 0x82001048U ||
        import_core.step(import_ram) != machine::RunResult::Executed ||
        import_core.state.pc != 0x82000200U) {
        std::cerr << "Loader-resolved XEX import did not dispatch and return\n";
        return EXIT_FAILURE;
    }

    // Resolve the four retail virtual-memory exports through the same
    // validated XEX import path used by GameSession. Service IDs are emulator
    // internals; the registered export ordinals are supplied by KernelRuntime.
    memory::PhysicalMemory vm_ram(0x20000U);
    kernel::KernelHeap vm_heap(vm_ram, 0x10000U, 0x10000U);
    kernel::KernelRuntime vm_kernel;
    memory::AddressSpace vm_address_space;
    if (!vm_heap.valid() ||
        vm_address_space.map_page(0x1000U, 0x1000U, 7U) != memory::MemoryResult::Ok ||
        vm_address_space.map_page(0x6000U, 0x6000U, 7U) != memory::MemoryResult::Ok ||
        !vm_kernel.register_kernel_thread_exports(
            vm_heap, 0x60U, 0x61U, 0x0800U, 0x6000U, vm_ram, vm_address_space) ||
        !vm_kernel.register_nt_allocate_virtual_memory_export(
            0x100U, 0x1000U, vm_heap, vm_ram, vm_address_space) ||
        !vm_kernel.register_nt_free_virtual_memory_export(
            0x101U, 0x1010U, vm_ram, vm_address_space) ||
        !vm_kernel.register_nt_protect_virtual_memory_export(
            0x102U, 0x1020U, vm_ram, vm_address_space) ||
        !vm_kernel.register_nt_query_virtual_memory_export(
            0x103U, 0x1030U, vm_ram, vm_address_space)) {
        std::cerr << "Could not register retail virtual-memory kernel exports\n";
        return EXIT_FAILURE;
    }
    auto vm_image = complete_image;
    vm_image.header.has_import_libraries = true;
    constexpr std::array<std::uint16_t, 4> vm_ordinals{
        0x00CCU, 0x00DCU, 0x00E1U, 0x00EEU
    };
    xex::ImportLibraryRecord vm_library{};
    vm_library.name = "xboxkrnl";
    vm_library.import_count = 8U;
    for (std::size_t i = 0; i < vm_ordinals.size(); ++i) {
        const auto record_offset = 0x300U + 0x200U + 0x40U + i * 20U;
        const auto ordinal = static_cast<std::uint32_t>(vm_ordinals[i]);
        put_be32(vm_image.bytes, record_offset, ordinal);
        put_be32(vm_image.bytes, record_offset + 4U, 0x01000000U | ordinal);
        vm_library.import_thunks.push_back(
            0x82001040U + static_cast<std::uint32_t>(i * 20U));
        vm_library.import_thunks.push_back(
            0x82001044U + static_cast<std::uint32_t>(i * 20U));
    }
    vm_image.imports.libraries.push_back(std::move(vm_library));
    // Import records are part of the authenticated PE page; refresh both
    // the page digest and the XEX security root after constructing this image.
    std::vector<std::uint8_t> vm_padded_page(0x1000U, 0U);
    std::copy(vm_image.bytes.begin() + 0x300U,
              vm_image.bytes.begin() + 0x300U + vm_image.security.image_size,
              vm_padded_page.begin());
    const auto vm_page_digest = crypto::sha1(vm_padded_page);
    std::copy(vm_page_digest.begin(), vm_page_digest.end(),
              vm_image.bytes.begin() + 0x100U + 0x188U);
    std::vector<std::uint8_t> vm_authenticated = vm_padded_page;
    vm_authenticated.insert(vm_authenticated.end(),
        vm_image.bytes.begin() + 0x100U + 0x184U,
        vm_image.bytes.begin() + 0x100U + 0x19CU);
    const auto vm_root_digest = crypto::sha1(vm_authenticated);
    std::copy(vm_root_digest.begin(), vm_root_digest.end(),
              vm_image.bytes.begin() + 0x100U + 0x114U);
    // FullXexImage keeps parsed SecurityInfo separately from its source bytes.
    // Reparse after mutating the authenticated XEX bytes so load_validated()
    // verifies the refreshed page descriptor and section-digest chain rather
    // than the stale metadata copied from complete_image.
    if (xex::parse_security_info(vm_image.bytes,
            vm_image.header.security_info_offset, vm_image.security) !=
        xex::SecurityParseError::Ok) {
        std::cerr << "Could not refresh synthetic XEX SecurityInfo after rehashing\\n";
        return EXIT_FAILURE;
    }
    xex::LoadDiagnostics vm_diagnostics{};
    const auto vm_validated = xex::XexImageLoader::load_validated(
        vm_image, vm_ram, 0x2000U, 0x82000000U,
        crypto::XexKeySet::Retail, &vm_kernel, &vm_address_space,
        &vm_diagnostics);
    if (!vm_validated) {
        std::cerr << "Validated XEX did not resolve virtual-memory imports"
                  << " (stage=" << static_cast<unsigned>(vm_diagnostics.stage)
                  << ", error=" << static_cast<unsigned>(vm_diagnostics.error)
                  << ", import_result=" << static_cast<unsigned>(vm_diagnostics.import_result)
                  << ", resolve_error=" << static_cast<unsigned>(vm_diagnostics.import_error)
                  << ", library=" << vm_diagnostics.failed_import_library
                  << ", ordinal=0x" << std::hex << vm_diagnostics.failed_import_ordinal
                  << ", address=0x" << vm_diagnostics.failed_translation_address
                  << std::dec << ", memory_result="
                  << static_cast<unsigned>(vm_diagnostics.failed_translation_result) << ")\n";
        return EXIT_FAILURE;
    }
    for (std::size_t i = 0; i < vm_ordinals.size(); ++i) {
        std::array<std::uint8_t, 4> descriptor{};
        std::array<std::uint8_t, 8> thunk{};
        const auto descriptor_physical = 0x3040U + i * 20U;
        if (vm_ram.read(descriptor_physical, descriptor) != memory::MemoryResult::Ok ||
            vm_ram.read(descriptor_physical + 4U, thunk) != memory::MemoryResult::Ok ||
            descriptor != std::array<std::uint8_t, 4>{0xDE, 0xAD, 0xC0, 0xDE} ||
            thunk != std::array<std::uint8_t, 8>{
                0x44, 0x00, 0x00, 0x42, 0x4E, 0x80, 0x00, 0x20}) {
            std::cerr << "Virtual-memory XEX import was not patched for ordinal 0x"
                      << std::hex << vm_ordinals[i] << std::dec << "\n";
            return EXIT_FAILURE;
        }
    }

    // Unknown kernel imports must fail closed and leave caller-visible
    // MMU state untouched; failed staged loads must not leak PE mappings.
    memory::PhysicalMemory rejected_ram(0x10000);
    kernel::KernelRuntime rejected_kernel;
    memory::AddressSpace rejected_address_space;
    auto rejected_image = complete_image;
    rejected_image.header.has_import_libraries = true;
    xex::ImportLibraryRecord rejected_library{};
    rejected_library.name = "xboxkrnl";
    rejected_library.import_count = 2;
    rejected_library.import_thunks = {0x82001040U, 0x82001044U};
    rejected_image.imports.libraries.push_back(std::move(rejected_library));
    // Unknown ordinal 0x124: no matching function export is registered.
    put_be32(rejected_image.bytes, 0x300U + 0x200U + 0x40U, 0x00000124U);
    put_be32(rejected_image.bytes, 0x300U + 0x200U + 0x44U, 0x01000124U);
    if (xex::XexImageLoader::load_validated(
            rejected_image, rejected_ram, 0x2000U, 0x82000000U,
            crypto::XexKeySet::Retail, &rejected_kernel,
            &rejected_address_space).has_value() ||
        rejected_address_space.has_page_mapping(0x82001000U)) {
        std::cerr << "Unknown XEX kernel import was accepted or leaked MMU mappings\n";
        return EXIT_FAILURE;
    }

    // Exercise the actual GameSession launch path, including its 512 MiB
    // guest RAM ownership, validated loader mapping, initial guest-thread
    // adoption, scheduler gate, and first bounded CPU batch. This is a
    // synthetic executable test, not a claim of commercial-game compatibility.
    machine::GameSession session;
    const auto session_start = session.start_xex_bytes(
        xex_bytes, "synthetic-session-test.xex");
    if (!session_start || session.status() != machine::GameSession::Status::Running ||
        !session.core().guest_scheduler_enabled ||
        session.core().state.pc != 0x82001000U ||
        session.core().state.gpr[1] == 0U ||
        (session.core().state.gpr[1] & 15U) != 0U ||
        !session.core().address_space.has_page_mapping(
            (session.core().state.gpr[1] - 16U) & ~0xFFFULL)) {
        std::cerr << "GameSession failed to launch the validated synthetic XEX"
                  << " status=" << static_cast<int>(session_start.status)
                  << " load_error=" << static_cast<int>(session_start.load_error)
                  << " launch_result=" << static_cast<int>(session_start.launch_result)
                  << " diagnostic=" << static_cast<int>(session_start.diagnostics.error)
                  << " failure_stage=" << static_cast<int>(session_start.failure_stage)
                  << " pc=0x" << std::hex << session.core().state.pc << std::dec
                  << " r1=0x" << std::hex << session.core().state.gpr[1] << std::dec
                  << "\\n";
        return EXIT_FAILURE;
    }
    const auto session_batch = session.run_batch(5);
    if (session_batch.instructions_executed != 5 ||
        !session_batch.instruction_limit_reached ||
        session_batch.stop_reason != machine::RunResult::Executed ||
        session_batch.instruction_pc != 0x82001010U ||
        session_batch.instruction_word != 0x80A61100U ||
        session_batch.guest_pc != 0x82001014U ||
        session.core().state.gpr[3] != 42U ||
        session.core().state.gpr[4] != 7U ||
        session.core().state.gpr[5] != 42U ||
        session.core().state.pc != 0x82001014U ||
        session.status() != machine::GameSession::Status::Running) {
        std::cerr << "GameSession did not execute arithmetic and guest memory instructions\\n";
        return EXIT_FAILURE;
    }
    // An unhandled development syscall is delivered as a guest program
    // exception. GameSession must remain Running so a mapped guest handler
    // can execute on a subsequent batch; delivery alone is not title exit.
    const auto exception_batch = session.run_batch(2);
    if (exception_batch.stop_reason != machine::RunResult::ExceptionTaken ||
        exception_batch.instruction_pc != 0x82001018U ||
        exception_batch.instruction_word != 0x44000002U ||
        exception_batch.guest_pc != 0xC00U ||
        exception_batch.exception_vector != 0xC00U ||
        session.status() != machine::GameSession::Status::Running ||
        !session.core().state.exception_pending ||
        session.core().state.pc != 0xC00U) {
        std::cerr << "GameSession treated a delivered guest exception as title termination\\n";
        return EXIT_FAILURE;
    }
    session.stop();

    // Full GameSession integration: parse the XEX import directory, resolve
    // the xboxkrnl ordinal, patch its guest thunk, execute sc 2, and return
    // through blr to the original title code. This remains a synthetic ABI
    // integration test, not a commercial-title compatibility claim.
    auto import_pe = make_synthetic_xbox_pe(true);
    const auto import_xex_bytes = make_synthetic_xex2_with_kernel_import(import_pe);
    machine::GameSession import_session;
    const auto import_session_start = import_session.start_xex_bytes(
        import_xex_bytes, "synthetic-kernel-import-session.xex");
    if (!import_session_start ||
        !import_session.core().guest_scheduler_enabled ||
        import_session.core().state.pc != 0x82001000U) {
        xex::Header import_header{};
        const auto import_header_result = xex::parse_header(
            import_xex_bytes, import_header, import_xex_bytes.size());
        std::cerr << "GameSession rejected the synthetic kernel-import XEX"
                  << " status=" << static_cast<int>(import_session_start.status)
                  << " load_error=" << static_cast<int>(import_session_start.load_error)
                  << " import_error=" << static_cast<int>(import_session_start.diagnostics.import_error)
                  << " import_table_result=" << static_cast<int>(import_session_start.diagnostics.import_result)
                  << " header_result=" << static_cast<int>(import_session_start.diagnostics.header_result)
                  << " format_info_offset=0x" << std::hex << import_session_start.diagnostics.format_info_offset
                  << " import_libraries_offset=0x" << import_header.import_libraries_offset
                  << " table_header=";
        for (std::size_t i = 0; i < 24U; ++i)
            std::cerr << std::hex << static_cast<unsigned>(import_xex_bytes[import_header.import_libraries_offset + i]) << ',';
        std::cerr << std::dec
                  << " parsed_header_result=" << static_cast<unsigned>(import_header_result)
                  << " import_stage=" << static_cast<int>(import_session_start.diagnostics.stage)
                  << " failure_stage=" << static_cast<int>(import_session_start.failure_stage)
                  << "\\n";
        return EXIT_FAILURE;
    }
    for (unsigned instruction = 0; instruction < 7U; ++instruction) {
        const auto batch = import_session.run_batch(1U);
        if (batch.instructions_executed != 1U ||
            batch.stop_reason != machine::RunResult::Executed) {
            std::cerr << "Guest did not reach its imported kernel thunk at instruction "
                      << instruction << "\\n";
            return EXIT_FAILURE;
        }
    }
    if (import_session.core().state.pc != 0x82001044U) {
        std::cerr << "Guest branch did not enter the resolved kernel thunk\\n";
        return EXIT_FAILURE;
    }
    const auto import_call = import_session.run_batch(1U);
    if (import_call.instructions_executed != 1U ||
        import_call.stop_reason != machine::RunResult::Executed ||
        import_session.core().state.pc != 0x82001048U ||
        import_session.core().state.exception_pending) {
        std::cerr << "GameSession failed to dispatch the imported sc 2 thunk\\n";
        return EXIT_FAILURE;
    }
    const auto import_return = import_session.run_batch(1U);
    if (import_return.instructions_executed != 1U ||
        import_return.stop_reason != machine::RunResult::Executed ||
        import_session.core().state.pc != 0x8200101CU ||
        import_session.status() != machine::GameSession::Status::Running) {
        std::cerr << "Imported kernel call did not return to guest title code\\n";
        return EXIT_FAILURE;
    }
    import_session.stop();

    // Exercise retail NtAllocateVirtualMemory through the full guest XEX path.
    auto vm_call_pe = make_synthetic_xbox_pe(true);
    constexpr std::size_t vm_call_raw = 0x200U;
    constexpr std::array<std::uint32_t, 13> vm_call_code{
        0x3860FFFFU, // li   r3, -1 (current-process pseudo-handle)
        0x3C808200U, // lis  r4, 0x8200
        0x38841100U, // addi r4, r4, 0x1100 (BaseAddress*)
        0x38A00000U, // li   r5, ZeroBits
        0x3CC08200U, // lis  r6, 0x8200
        0x38C61104U, // addi r6, r6, 0x1104 (RegionSize*)
        0x38E03000U, // li   r7, MEM_RESERVE | MEM_COMMIT
        0x39000004U, // li   r8, PAGE_READWRITE
        0x48000025U, // bl   0x82001044 (resolved import thunk)
        0x3D208200U, // lis  r9, 0x8200
        0x81091100U, // lwz  r8, 0x1100(r9)
        0x81491104U, // lwz  r10, 0x1104(r9)
        0x81680000U  // lwz  r11, 0(r8): verify zero-filled committed page
    };
    for (std::size_t i = 0; i < vm_call_code.size(); ++i)
        put_be32(vm_call_pe, vm_call_raw + i * 4U, vm_call_code[i]);
    put_be32(vm_call_pe, vm_call_raw + 0x40U, 0x000000CCU);
    put_be32(vm_call_pe, vm_call_raw + 0x44U, 0x010000CCU);
    put_be32(vm_call_pe, vm_call_raw + 0x100U, 0U);
    put_be32(vm_call_pe, vm_call_raw + 0x104U, 0x1000U);
    const auto vm_call_xex = make_synthetic_xex2_with_kernel_import(vm_call_pe);
    machine::GameSession vm_call_session;
    const auto vm_call_start = vm_call_session.start_xex_bytes(
        vm_call_xex, "synthetic-nt-allocate-virtual-memory.xex");
    if (!vm_call_start || vm_call_session.core().state.pc != 0x82001000U) {
        std::cerr << "GameSession could not launch NtAllocateVirtualMemory integration XEX\n";
        return EXIT_FAILURE;
    }
    for (unsigned i = 0; i < 9U; ++i) {
        const auto batch = vm_call_session.run_batch(1U);
        if (batch.instructions_executed != 1U ||
            batch.stop_reason != machine::RunResult::Executed) {
            std::cerr << "Guest failed before NtAllocateVirtualMemory thunk\n";
            return EXIT_FAILURE;
        }
    }
    if (vm_call_session.core().state.pc != 0x82001044U ||
        static_cast<std::uint32_t>(vm_call_session.core().state.gpr[3]) != 0xFFFFFFFFU ||
        static_cast<std::uint32_t>(vm_call_session.core().state.gpr[4]) != 0x82001100U ||
        static_cast<std::uint32_t>(vm_call_session.core().state.gpr[5]) != 0U ||
        static_cast<std::uint32_t>(vm_call_session.core().state.gpr[6]) != 0x82001104U ||
        static_cast<std::uint32_t>(vm_call_session.core().state.gpr[7]) != 0x3000U ||
        static_cast<std::uint32_t>(vm_call_session.core().state.gpr[8]) != 4U) {
        std::cerr << "Guest NtAllocateVirtualMemory ABI setup is incorrect"
                  << " pc=0x" << std::hex << vm_call_session.core().state.pc
                  << " r3=0x" << vm_call_session.core().state.gpr[3]
                  << " r4=0x" << vm_call_session.core().state.gpr[4]
                  << " r5=0x" << vm_call_session.core().state.gpr[5]
                  << " r6=0x" << vm_call_session.core().state.gpr[6]
                  << " r7=0x" << vm_call_session.core().state.gpr[7]
                  << " r8=0x" << vm_call_session.core().state.gpr[8]
                  << std::dec << "\\n";
        return EXIT_FAILURE;
    }
    const auto vm_call = vm_call_session.run_batch(1U);
    if (vm_call.instructions_executed != 1U ||
        vm_call.stop_reason != machine::RunResult::Executed ||
        vm_call_session.core().state.gpr[3] != 0U ||
        vm_call_session.core().state.pc != 0x82001048U) {
        std::cerr << "NtAllocateVirtualMemory import did not return STATUS_SUCCESS"
                  << " status=0x" << std::hex
                  << static_cast<std::uint32_t>(vm_call_session.core().state.gpr[3])
                  << " pc=0x" << vm_call_session.core().state.pc
                  << " r4=0x" << vm_call_session.core().state.gpr[4]
                  << " r5=0x" << vm_call_session.core().state.gpr[5]
                  << " r6=0x" << vm_call_session.core().state.gpr[6]
                  << " r7=0x" << vm_call_session.core().state.gpr[7]
                  << " r8=0x" << vm_call_session.core().state.gpr[8]
                  << std::dec << "\\n";
        return EXIT_FAILURE;
    }
    const auto vm_return = vm_call_session.run_batch(1U);
    if (vm_return.instructions_executed != 1U ||
        vm_return.stop_reason != machine::RunResult::Executed ||
        vm_call_session.core().state.pc != 0x82001024U) {
        std::cerr << "NtAllocateVirtualMemory thunk did not return to guest code\n";
        return EXIT_FAILURE;
    }
    for (unsigned i = 0; i < 4U; ++i) {
        const auto batch = vm_call_session.run_batch(1U);
        if (batch.instructions_executed != 1U ||
            batch.stop_reason != machine::RunResult::Executed) {
            std::cerr << "Guest failed while reading NtAllocateVirtualMemory outputs\n";
            return EXIT_FAILURE;
        }
    }
    const auto allocated_base = static_cast<std::uint32_t>(
        vm_call_session.core().state.gpr[8]);
    if (allocated_base < 0x70000000U || allocated_base >= 0x7F000000U ||
        !vm_call_session.core().address_space.has_page_mapping(allocated_base) ||
        vm_call_session.core().state.gpr[10] != 0x1000U ||
        vm_call_session.core().state.gpr[11] != 0U ||
        vm_call_session.status() != machine::GameSession::Status::Running) {
        std::cerr << "NtAllocateVirtualMemory outputs, mapping, or zero-fill are invalid"
                  << " base=0x" << std::hex << allocated_base
                  << " size=0x" << vm_call_session.core().state.gpr[10]
                  << " first_word=0x" << vm_call_session.core().state.gpr[11]
                  << std::dec << "\n";
        return EXIT_FAILURE;
    }
    vm_call_session.stop();

    // Vertical integration: the guest Xenon instructions themselves write
    // a PM4 stream to guest RAM, program the Xenos CP ring through MMIO, and
    // ring the write-pointer doorbell. GameSession must consume that stream
    // through the same CPU/MMIO/ring path used while a title is running.
    auto ring_pe = make_synthetic_xbox_pe();
    constexpr std::size_t ring_raw = 0x200U;
    constexpr std::array<std::uint32_t, 19> ring_guest_code{
        0x3CC07FC8U, // lis r6, 0x7fc8 (Xenos MMIO base)
        0x3CE00001U, // lis r7, 1 (ring physical base = 0x10000)
        0x39000002U, // li r8, 2 (8-DWORD ring)
        0x39200000U, // li r9, 0 (read pointer)
        0x3D40C000U, // lis r10, 0xc000
        0x614AF100U, // ori r10, r10, 0xf100 (PM4 clear header)
        0x3D60FF33U, // lis r11, 0xff33
        0x616B6699U, // ori r11, r11, 0x6699 (clear color)
        0x3D800001U, // lis r12, 1 (ring address = 0x10000)
        0x916C0000U, // stw r10, 0(r12)
        0x916C0004U, // stw r11, 4(r12)
        0x3D40C000U, // lis r10, 0xc000
        0x614AF200U, // ori r10, r10, 0xf200 (PM4 present header)
        0x39200000U, // li r9, 0
        0x916C0008U, // stw r10, 8(r12)
        0x912C000CU, // stw r9, 12(r12)
        0x90E60700U, // stw r7, 0x700(r6): CP_RB_BASE
        0x91060704U, // stw r8, 0x704(r6): CP_RB_CNTL
        0x91260710U, // stw r9, 0x710(r6): CP_RB_RPTR
        // The write-pointer doorbell is issued below after setting r7=4.
        // This instruction is replaced by the final doorbell sequence.
    };
    for (std::size_t i = 0; i < ring_guest_code.size(); ++i)
        put_be32(ring_pe, ring_raw + i * 4U, ring_guest_code[i]);
    // Replace the last placeholder with the write-pointer setup and append a
    // stable self-branch so the test can inspect the rendered framebuffer.
    put_be32(ring_pe, ring_raw + 18U * 4U, 0x38E00004U); // li r7, 4
    constexpr std::array<std::uint32_t, 2> ring_doorbell_tail{
        0x90E60714U, // stw r7, 0x714(r6): CP_RB_WPTR, processes PM4 ring
        0x48000000U  // b . (keep the guest alive for inspection)
    };
    for (std::size_t i = 0; i < ring_doorbell_tail.size(); ++i)
        put_be32(ring_pe, ring_raw + (19U + i) * 4U, ring_doorbell_tail[i]);
    const auto ring_xex = make_synthetic_xex2(ring_pe);
    machine::GameSession ring_session;
    const auto ring_start = ring_session.start_xex_bytes(
        ring_xex, "synthetic-xenon-to-xenos-ring.xex");
    if (!ring_start || ring_session.status() != machine::GameSession::Status::Running) {
        std::cerr << "Guest-to-Xenos ring integration XEX failed to launch\\n";
        return EXIT_FAILURE;
    }
    const auto ring_batch = ring_session.run_batch(64U);
    const auto& ring_fb = ring_session.core().gpu.framebuffer();
    if (ring_batch.instructions_executed < 20U ||
        ring_batch.gpu_command_fault ||
        ring_session.status() != machine::GameSession::Status::Running ||
        ring_session.core().gpu.ring_buffer_base() != 0x10000U ||
        ring_session.core().gpu.ring_buffer_read_pointer() != 4U ||
        ring_session.core().gpu.ring_buffer_write_pointer() != 4U ||
        ring_fb.present_count() != 1U ||
        ring_fb.pixels().empty() ||
        ring_fb.pixels().front() != 0xFF336699U) {
        std::cerr << "Guest Xenon code did not program/submit the Xenos PM4 ring"
                  << " executed=" << ring_batch.instructions_executed
                  << " gpu_fault=" << ring_batch.gpu_command_fault
                  << " status=" << static_cast<int>(ring_session.status())
                  << " ring_base=0x" << std::hex
                  << ring_session.core().gpu.ring_buffer_base()
                  << " rptr=" << ring_session.core().gpu.ring_buffer_read_pointer()
                  << " wptr=" << ring_session.core().gpu.ring_buffer_write_pointer()
                  << " pixel=0x" << (ring_fb.pixels().empty() ? 0U : ring_fb.pixels().front())
                  << std::dec << " presents=" << ring_fb.present_count() << "\\n";
        return EXIT_FAILURE;
    }
    ring_session.stop();

    std::cout << "Onix360 synthetic XEX2-to-bounded-Xenon-batches test passed\n";
    return EXIT_SUCCESS;
}
