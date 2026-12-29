#include "onix360/xex/xex_pe_mapper.hpp"

#include <cstdlib>
#include <cstdint>
#include <array>
#include <iostream>
#include <vector>
#include <atomic>
#include <new>
#include <cstddef>

namespace {
// -1 disables injection; 0 fails the next allocation; positive values
// allow that many allocations before failing exactly once.
std::atomic<int> allocation_failure_countdown{-1};
}

void* operator new(std::size_t size) {
    int remaining = allocation_failure_countdown.load(std::memory_order_relaxed);
    while (remaining >= 0) {
        const int next = remaining == 0 ? -1 : remaining - 1;
        if (allocation_failure_countdown.compare_exchange_weak(
                remaining, next, std::memory_order_relaxed)) {
            if (remaining == 0) throw std::bad_alloc{};
            break;
        }
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

static void put16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v); b[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
static void put32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[o + i] = static_cast<std::uint8_t>(v >> (8 * i));
}
static void put_be32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    b[o] = static_cast<std::uint8_t>(v >> 24);
    b[o + 1] = static_cast<std::uint8_t>(v >> 16);
    b[o + 2] = static_cast<std::uint8_t>(v >> 8);
    b[o + 3] = static_cast<std::uint8_t>(v);
}

int main() {
    std::vector<std::uint8_t> pe(0x400, 0);
    put16(pe, 0, 0x5A4D);
    put32(pe, 0x3C, 0x80);
    put32(pe, 0x80, 0x00004550);
    put16(pe, 0x84, 0x01F2); // PowerPC big-endian
    put16(pe, 0x86, 1);
    put16(pe, 0x94, 0xE0);
    const std::size_t opt = 0x98;
    put16(pe, opt, 0x010B);
    put32(pe, opt + 16, 0x1000);
    put32(pe, opt + 28, 0x82000000);
    put32(pe, opt + 32, 0x1000); // SectionAlignment
    put32(pe, opt + 36, 0x200);  // FileAlignment
    put32(pe, opt + 56, 0x2000);
    put32(pe, opt + 60, 0x200);
    put16(pe, opt + 68, 14);
    put32(pe, opt + 92, 16);
    const std::size_t sh = opt + 0xE0;
    pe[sh] = '.'; pe[sh + 1] = 't'; pe[sh + 2] = 'e'; pe[sh + 3] = 'x'; pe[sh + 4] = 't';
    put32(pe, sh + 8, 0x100);
    put32(pe, sh + 12, 0x1000);
    put32(pe, sh + 16, 0x200);
    put32(pe, sh + 20, 0x200);
    put32(pe, sh + 36, 0x60000020); // code, read, execute
    pe[0x200] = 0x38; pe[0x201] = 0x60; pe[0x202] = 0; pe[0x203] = 42;

    // A Windows x86 PE32 executable is not an Xbox 360 XEX image.
    // Reject it by COFF machine before touching guest memory; PE32 magic alone
    // is not sufficient to identify the Xbox 360 PowerPC big-endian format.
    {
        auto windows_x86_pe = pe;
        put16(windows_x86_pe, 0x84, 0x014C); // IMAGE_FILE_MACHINE_I386
        onix360::memory::PhysicalMemory wrong_machine_ram(0x10000);
        const std::array<std::uint8_t, 4> wrong_machine_sentinel{{
            0xC1, 0xD2, 0xE3, 0xF4}};
        if (wrong_machine_ram.write(0x2000, wrong_machine_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto wrong_machine_result = onix360::xex::XexPeMapper::map(
            windows_x86_pe, wrong_machine_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> wrong_machine_after{};
        if (wrong_machine_result ||
            wrong_machine_result.error != onix360::xex::PeMapError::WrongMachine ||
            wrong_machine_ram.read(0x2000, wrong_machine_after) !=
                onix360::memory::MemoryResult::Ok ||
            wrong_machine_after != wrong_machine_sentinel) {
            std::cerr << "Windows x86 PE32 was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    onix360::memory::PhysicalMemory ram(0x10000);
    const auto result = onix360::xex::XexPeMapper::map(pe, ram, 0x2000, 0x82000000);
    if (!result || result.mapped_entry != 0x3000 || result.image_size != 0x2000) {
        std::cerr << "PE map failed: " << static_cast<int>(result.error) << "\n";
        return EXIT_FAILURE;
    }
    // The mapper must return a complete, page-aligned software map matching
    // the committed header and executable pages; zero-permission gaps stay absent.
    if (result.page_mappings.size() != 2 ||
        result.page_mappings[0].virtual_address != 0x82000000 ||
        result.page_mappings[0].physical_address != 0x2000 ||
        result.page_mappings[0].permissions !=
            static_cast<std::uint8_t>(onix360::memory::Access::Read) ||
        result.page_mappings[1].virtual_address != 0x82001000 ||
        result.page_mappings[1].physical_address != 0x3000 ||
        result.page_mappings[1].permissions !=
            (static_cast<std::uint8_t>(onix360::memory::Access::Read) |
             static_cast<std::uint8_t>(onix360::memory::Access::Execute))) {
        std::cerr << "PE mapper returned an incomplete or inconsistent page map\\n";
        return EXIT_FAILURE;
    }
    std::uint32_t instruction = 0;
    if (ram.fetch_u32(0x3000, instruction) != onix360::memory::MemoryResult::Ok ||
        instruction != 0x3860002A) {
        std::cerr << "Mapped executable section contents/permissions invalid\n";
        return EXIT_FAILURE;
    }
    if (ram.write(0x3000, std::span<const std::uint8_t>(pe.data(), 1)) !=
        onix360::memory::MemoryResult::PermissionDenied) {
        std::cerr << "Mapped code section should not be writable\n";
        return EXIT_FAILURE;
    }
    // Inject failures at the first image buffer, the result page-map
    // reservation, and the permission transaction reservation. Every case
    // must return ResourceExhausted without changing guest bytes or rights.
    {
        for (const int fail_after : std::array<int, 3>{{0, 4, 5}}) {
            onix360::memory::PhysicalMemory allocation_ram(0x10000);
            const std::array<std::uint8_t, 4> allocation_sentinel{{
                0xD1, 0xD2, 0xD3, 0xD4}};
            if (allocation_ram.write(0x2000, allocation_sentinel) !=
                onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
            const auto permissions_before = allocation_ram.page_permissions(0x2000);
            allocation_failure_countdown.store(fail_after, std::memory_order_relaxed);
            const auto allocation_result = onix360::xex::XexPeMapper::map(
                pe, allocation_ram, 0x2000, 0x82000000);
            allocation_failure_countdown.store(-1, std::memory_order_relaxed);
            std::array<std::uint8_t, 4> allocation_after{};
            if (allocation_result ||
                allocation_result.error != onix360::xex::PeMapError::ResourceExhausted ||
                allocation_ram.read(0x2000, allocation_after) !=
                    onix360::memory::MemoryResult::Ok ||
                allocation_after != allocation_sentinel ||
                allocation_ram.page_permissions(0x2000) != permissions_before) {
                std::cerr << "PE allocation failure point " << fail_after
                          << " escaped or modified guest memory\\n";
                return EXIT_FAILURE;
            }
        }
    }

    // A denied destination page must be detected before the mapper writes
    // even the first writable page of the image.
    onix360::memory::PhysicalMemory protected_ram(0x10000);
    const std::array<std::uint8_t, 4> sentinel{{0xA1, 0xB2, 0xC3, 0xD4}};
    if (protected_ram.write(0x2000, sentinel) != onix360::memory::MemoryResult::Ok ||
        protected_ram.set_page_permissions(0x3000, onix360::memory::PhysicalMemory::page_size,
            static_cast<std::uint8_t>(onix360::memory::Access::Read)) !=
                onix360::memory::MemoryResult::Ok) {
        std::cerr << "Could not prepare protected PE destination fixture\n";
        return EXIT_FAILURE;
    }
    const auto rejected = onix360::xex::XexPeMapper::map(
        pe, protected_ram, 0x2000, 0x82000000);
    std::array<std::uint8_t, 4> unchanged{};
    if (rejected ||
        protected_ram.read(0x2000, unchanged) != onix360::memory::MemoryResult::Ok ||
        unchanged != sentinel) {
        std::cerr << "PE mapper partially modified memory after permission preflight failure\n";
        return EXIT_FAILURE;
    }

    // An entry point in a non-executable section must be rejected before
    // any guest memory is changed, even when it is inside SizeOfImage.
    {
        auto non_executable_entry = pe;
        put32(non_executable_entry, opt + 16, 0x2000);
        put16(non_executable_entry, 0x86, 2);
        put32(non_executable_entry, opt + 56, 0x3000);
        const auto data_section = sh + 40;
        non_executable_entry[data_section] = '.';
        non_executable_entry[data_section + 1] = 'd';
        non_executable_entry[data_section + 2] = 'a';
        non_executable_entry[data_section + 3] = 't';
        non_executable_entry[data_section + 4] = 'a';
        put32(non_executable_entry, data_section + 8, 0x100);
        put32(non_executable_entry, data_section + 12, 0x2000);
        put32(non_executable_entry, data_section + 16, 0x200);
        put32(non_executable_entry, data_section + 20, 0x400);
        non_executable_entry.resize(0x600);
        put32(non_executable_entry, data_section + 36, 0xC0000040);
        onix360::memory::PhysicalMemory entry_ram(0x10000);
        const std::array<std::uint8_t, 4> entry_sentinel{{0xE1, 0xE2, 0xE3, 0xE4}};
        if (entry_ram.write(0x2000, entry_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto rejected_entry = onix360::xex::XexPeMapper::map(
            non_executable_entry, entry_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> entry_after{};
        if (rejected_entry ||
            rejected_entry.error != onix360::xex::PeMapError::InvalidEntryPoint ||
            entry_ram.read(0x2000, entry_after) != onix360::memory::MemoryResult::Ok ||
            entry_after != entry_sentinel) {
            std::cerr << "Non-executable PE entry point was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // PowerPC entry points must be instruction-aligned. Reject before
    // changing guest memory, even when the unaligned RVA is in .text.
    {
        auto unaligned_entry = pe;
        put32(unaligned_entry, opt + 16, 0x1001);
        onix360::memory::PhysicalMemory unaligned_ram(0x10000);
        const std::array<std::uint8_t, 4> unaligned_sentinel{{0x91, 0x92, 0x93, 0x94}};
        if (unaligned_ram.write(0x2000, unaligned_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto rejected_unaligned = onix360::xex::XexPeMapper::map(
            unaligned_entry, unaligned_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> unaligned_after{};
        if (rejected_unaligned ||
            rejected_unaligned.error != onix360::xex::PeMapError::InvalidEntryPoint ||
            unaligned_ram.read(0x2000, unaligned_after) !=
                onix360::memory::MemoryResult::Ok ||
            unaligned_after != unaligned_sentinel) {
            std::cerr << "Unaligned PowerPC PE entry point was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Page-level permissions cannot represent RX and RW sections that
    // share one 4 KiB page without accidentally granting RWX. Reject the PE
    // before committing any bytes to guest memory.
    {
        auto shared_page_sections = pe;
        put16(shared_page_sections, 0x86, 2);
        const auto data_sh = sh + 40;
        shared_page_sections[data_sh] = '.';
        shared_page_sections[data_sh + 1] = 'd';
        shared_page_sections[data_sh + 2] = 'a';
        shared_page_sections[data_sh + 3] = 't';
        shared_page_sections[data_sh + 4] = 'a';
        put32(shared_page_sections, data_sh + 8, 0x80);
        put32(shared_page_sections, data_sh + 12, 0x1100);
        put32(shared_page_sections, data_sh + 16, 0x80);
        put32(shared_page_sections, data_sh + 20, 0x300);
        put32(shared_page_sections, data_sh + 36, 0xC0000040); // read/write
        onix360::memory::PhysicalMemory shared_page_ram(0x10000);
        const std::array<std::uint8_t, 4> shared_page_sentinel{{0x71, 0x72, 0x73, 0x74}};
        if (shared_page_ram.write(0x2000, shared_page_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto shared_page_result = onix360::xex::XexPeMapper::map(
            shared_page_sections, shared_page_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> shared_page_after{};
        if (shared_page_result ||
            shared_page_result.error != onix360::xex::PeMapError::InvalidSectionTable ||
            shared_page_ram.read(0x2000, shared_page_after) !=
                onix360::memory::MemoryResult::Ok ||
            shared_page_after != shared_page_sentinel) {
            std::cerr << "PE sections sharing a page created an RWX mapping\\n";
            return EXIT_FAILURE;
        }
    }

    // HIGHLOW relocation is applied to the staged image before it is committed.
    auto reloc_pe = pe;
    put32(reloc_pe, opt + 96 + 5 * 8, 0x1100); // Base relocation directory RVA
    put32(reloc_pe, opt + 96 + 5 * 8 + 4, 12);
    put_be32(reloc_pe, 0x220, 0x82000123); // PowerPC BE pointer at RVA 0x1020
    put32(reloc_pe, 0x300, 0x1000);    // relocation block page RVA
    put32(reloc_pe, 0x304, 12);        // aligned block: HIGHLOW plus ABSOLUTE padding
    put16(reloc_pe, 0x308, 0x3020);    // HIGHLOW at RVA 0x1020
    put16(reloc_pe, 0x30A, 0x0000);    // ABSOLUTE alignment padding
    // Fail relocated_targets growth after the image and section metadata
    // have been staged. The relocation patch must remain private and guest
    // RAM/permissions must still match their pre-map state.
    {
        onix360::memory::PhysicalMemory relocation_failure_ram(0x10000);
        const std::array<std::uint8_t, 4> relocation_sentinel{{
            0x91, 0x82, 0x73, 0x64}};
        if (relocation_failure_ram.write(0x2000, relocation_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto permissions_before = relocation_failure_ram.page_permissions(0x2000);
        allocation_failure_countdown.store(4, std::memory_order_relaxed);
        const auto relocation_failure = onix360::xex::XexPeMapper::map(
            reloc_pe, relocation_failure_ram, 0x2000, 0x83000000);
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        std::array<std::uint8_t, 4> bytes_after{};
        if (relocation_failure ||
            relocation_failure.error != onix360::xex::PeMapError::ResourceExhausted ||
            relocation_failure_ram.read(0x2000, bytes_after) !=
                onix360::memory::MemoryResult::Ok ||
            bytes_after != relocation_sentinel ||
            relocation_failure_ram.page_permissions(0x2000) != permissions_before) {
            std::cerr << "Relocation staging allocation failure modified guest memory\\n";
            return EXIT_FAILURE;
        }
    }

    onix360::memory::PhysicalMemory relocated_ram(0x10000);
    const auto relocated = onix360::xex::XexPeMapper::map(
        reloc_pe, relocated_ram, 0x2000, 0x83000000);
    std::uint32_t relocated_pointer = 0;
    const auto relocated_bytes = relocated_ram.raw_bytes();
    relocated_pointer = (static_cast<std::uint32_t>(relocated_bytes[0x3020]) << 24U) |
        (static_cast<std::uint32_t>(relocated_bytes[0x3021]) << 16U) |
        (static_cast<std::uint32_t>(relocated_bytes[0x3022]) << 8U) |
        static_cast<std::uint32_t>(relocated_bytes[0x3023]);
    if (!relocated || relocated_pointer != 0x83000123) {
        std::cerr << "PE HIGHLOW relocation was not applied correctly\n";
        return EXIT_FAILURE;
    }

    // The same HIGHLOW relocation must work when the transformed XEX
    // payload is already laid out by RVA instead of raw section offsets.
    {
        auto flat_reloc = reloc_pe;
        flat_reloc.resize(0x2000, 0);
        put_be32(flat_reloc, 0x1020, 0x82000123);
        put32(flat_reloc, 0x1100, 0x1000); // relocation block page RVA
        put32(flat_reloc, 0x1104, 12);
        put16(flat_reloc, 0x1108, 0x3020);
        onix360::memory::PhysicalMemory flat_relocated_ram(0x10000);
        const auto flat_relocated = onix360::xex::XexPeMapper::map(
            flat_reloc, flat_relocated_ram, 0x2000, 0x83000000, 0,
            onix360::xex::PeImageLayout::MemoryImage);
        const auto flat_relocated_bytes = flat_relocated_ram.raw_bytes();
        const auto flat_relocated_pointer =
            (static_cast<std::uint32_t>(flat_relocated_bytes[0x3020]) << 24U) |
            (static_cast<std::uint32_t>(flat_relocated_bytes[0x3021]) << 16U) |
            (static_cast<std::uint32_t>(flat_relocated_bytes[0x3022]) << 8U) |
            static_cast<std::uint32_t>(flat_relocated_bytes[0x3023]);
        if (!flat_relocated || flat_relocated_pointer != 0x83000123) {
            std::cerr << "MemoryImage HIGHLOW relocation failed\\n";
            return EXIT_FAILURE;
        }
    }

    // PE base-relocation blocks are DWORD-sized. Reject a structurally
    // truncated/non-aligned block before committing any staged image bytes.
    {
        auto unaligned_block_pe = reloc_pe;
        put32(unaligned_block_pe, opt + 96 + 5 * 8 + 4, 10);
        put32(unaligned_block_pe, 0x304, 10);
        onix360::memory::PhysicalMemory unaligned_block_ram(0x10000);
        const std::array<std::uint8_t, 4> unaligned_block_sentinel{{0xC1, 0xC2, 0xC3, 0xC4}};
        if (unaligned_block_ram.write(0x2000, unaligned_block_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto unaligned_block_result = onix360::xex::XexPeMapper::map(
            unaligned_block_pe, unaligned_block_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> unaligned_block_after{};
        if (unaligned_block_result ||
            unaligned_block_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            unaligned_block_ram.read(0x2000, unaligned_block_after) !=
                onix360::memory::MemoryResult::Ok ||
            unaligned_block_after != unaligned_block_sentinel) {
            std::cerr << "Non-DWORD-sized PE relocation block was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // The relocation directory's declared byte length is DWORD-aligned
    // independently of the sizes of the blocks it contains.
    {
        auto unaligned_directory_pe = reloc_pe;
        put32(unaligned_directory_pe, opt + 96 + 5 * 8 + 4, 10);
        put32(unaligned_directory_pe, 0x304, 12); // valid DWORD-sized block
        onix360::memory::PhysicalMemory unaligned_directory_ram(0x10000);
        const std::array<std::uint8_t, 4> unaligned_directory_sentinel{{0xC5, 0xC6, 0xC7, 0xC8}};
        if (unaligned_directory_ram.write(0x2000, unaligned_directory_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto unaligned_directory_result = onix360::xex::XexPeMapper::map(
            unaligned_directory_pe, unaligned_directory_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> unaligned_directory_after{};
        if (unaligned_directory_result ||
            unaligned_directory_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            unaligned_directory_ram.read(0x2000, unaligned_directory_after) !=
                onix360::memory::MemoryResult::Ok ||
            unaligned_directory_after != unaligned_directory_sentinel) {
            std::cerr << "Non-DWORD-sized PE relocation directory was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // The relocation directory must reside wholly inside one declared
    // PE section, not merely somewhere inside SizeOfImage (which includes gaps).
    {
        auto directory_gap_pe = reloc_pe;
        put32(directory_gap_pe, opt + 96 + 5 * 8, 0x1F00);
        put32(directory_gap_pe, opt + 96 + 5 * 8 + 4, 12);
        onix360::memory::PhysicalMemory directory_gap_ram(0x10000);
        const std::array<std::uint8_t, 4> directory_gap_sentinel{{0xD1, 0xD2, 0xD3, 0xD4}};
        if (directory_gap_ram.write(0x2000, directory_gap_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto directory_gap_result = onix360::xex::XexPeMapper::map(
            directory_gap_pe, directory_gap_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> directory_gap_after{};
        if (directory_gap_result ||
            directory_gap_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            directory_gap_ram.read(0x2000, directory_gap_after) !=
                onix360::memory::MemoryResult::Ok ||
            directory_gap_after != directory_gap_sentinel) {
            std::cerr << "Relocation directory in an image gap was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // The declared relocation directory must end on a DWORD boundary
    // and contain every complete block; it cannot truncate a block header/body
    // or leave a short trailing fragment after an otherwise valid block.
    {
        const std::array<std::uint32_t, 2> malformed_directory_sizes{{8, 16}};
        for (const auto directory_size : malformed_directory_sizes) {
            auto malformed_directory_pe = reloc_pe;
            put32(malformed_directory_pe, opt + 96 + 5 * 8 + 4, directory_size);
            onix360::memory::PhysicalMemory malformed_directory_ram(0x10000);
            const std::array<std::uint8_t, 4> malformed_directory_sentinel{{
                0xA5, 0x5A, 0xC3, 0x3C}};
            if (malformed_directory_ram.write(0x2000, malformed_directory_sentinel) !=
                onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
            const auto malformed_directory_result = onix360::xex::XexPeMapper::map(
                malformed_directory_pe, malformed_directory_ram, 0x2000, 0x83000000);
            std::array<std::uint8_t, 4> malformed_directory_after{};
            if (malformed_directory_result ||
                malformed_directory_result.error != onix360::xex::PeMapError::InvalidRelocations ||
                malformed_directory_ram.read(0x2000, malformed_directory_after) !=
                    onix360::memory::MemoryResult::Ok ||
                malformed_directory_after != malformed_directory_sentinel) {
                std::cerr << "Truncated/trailing PE relocation directory was not rejected atomically\\n";
                return EXIT_FAILURE;
            }
        }
    }

    // A directory size that is not DWORD-aligned is malformed even if its
    // initial block would otherwise fit; reject before committing guest RAM.
    {
        auto non_aligned_directory_pe = reloc_pe;
        put32(non_aligned_directory_pe, opt + 96 + 5 * 8 + 4, 13);
        onix360::memory::PhysicalMemory non_aligned_directory_ram(0x10000);
        const std::array<std::uint8_t, 4> non_aligned_directory_sentinel{{
            0xB6, 0x6B, 0xD4, 0x4D}};
        if (non_aligned_directory_ram.write(0x2000, non_aligned_directory_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto non_aligned_directory_result = onix360::xex::XexPeMapper::map(
            non_aligned_directory_pe, non_aligned_directory_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> non_aligned_directory_after{};
        if (non_aligned_directory_result ||
            non_aligned_directory_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            non_aligned_directory_ram.read(0x2000, non_aligned_directory_after) !=
                onix360::memory::MemoryResult::Ok ||
            non_aligned_directory_after != non_aligned_directory_sentinel) {
            std::cerr << "Non-DWORD-sized PE relocation directory was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // In conventional RawSections mode, relocation metadata must be
    // backed by initialized raw section bytes, not only the section's
    // virtual zero-fill tail.
    {
        auto virtual_tail_directory_pe = reloc_pe;
        put32(virtual_tail_directory_pe, opt + 96 + 5 * 8, 0x1200);
        put32(virtual_tail_directory_pe, sh + 8, 0x400);
        // Keep the raw size file-aligned while placing the directory wholly
        // in the virtual zero-fill tail (RVA 0x1200 starts at raw end).
        onix360::memory::PhysicalMemory virtual_tail_directory_ram(0x10000);
        const std::array<std::uint8_t, 4> virtual_tail_directory_sentinel{{
            0xC7, 0x7C, 0xE8, 0x8E}};
        if (virtual_tail_directory_ram.write(0x2000, virtual_tail_directory_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto virtual_tail_directory_result = onix360::xex::XexPeMapper::map(
            virtual_tail_directory_pe, virtual_tail_directory_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> virtual_tail_directory_after{};
        if (virtual_tail_directory_result ||
            virtual_tail_directory_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            virtual_tail_directory_ram.read(0x2000, virtual_tail_directory_after) !=
                onix360::memory::MemoryResult::Ok ||
            virtual_tail_directory_after != virtual_tail_directory_sentinel) {
            std::cerr << "PE relocation directory in raw-section zero-fill tail was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Relocation blocks describe 4 KiB-aligned image pages. An
    // unaligned page RVA is malformed even when its computed target is in range.
    {
        auto unaligned_page_pe = reloc_pe;
        put32(unaligned_page_pe, 0x300, 0x1001);
        onix360::memory::PhysicalMemory unaligned_page_ram(0x10000);
        const std::array<std::uint8_t, 4> unaligned_page_sentinel{{0x31, 0x41, 0x59, 0x26}};
        if (unaligned_page_ram.write(0x2000, unaligned_page_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto unaligned_page_result = onix360::xex::XexPeMapper::map(
            unaligned_page_pe, unaligned_page_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> unaligned_page_after{};
        if (unaligned_page_result ||
            unaligned_page_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            unaligned_page_ram.read(0x2000, unaligned_page_after) !=
                onix360::memory::MemoryResult::Ok ||
            unaligned_page_after != unaligned_page_sentinel) {
            std::cerr << "Unaligned PE relocation page was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Repeating a HIGHLOW entry would apply the image-base delta twice
    // to the same guest pointer. Reject duplicate target RVAs atomically.
    {
        auto duplicate_target_pe = reloc_pe;
        put32(duplicate_target_pe, opt + 96 + 5 * 8 + 4, 12);
        put32(duplicate_target_pe, 0x304, 12);
        put16(duplicate_target_pe, 0x30A, 0x3020);
        onix360::memory::PhysicalMemory duplicate_target_ram(0x10000);
        const std::array<std::uint8_t, 4> duplicate_target_sentinel{{0xDE, 0xAD, 0xBE, 0xEF}};
        if (duplicate_target_ram.write(0x2000, duplicate_target_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto duplicate_target_result = onix360::xex::XexPeMapper::map(
            duplicate_target_pe, duplicate_target_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> duplicate_target_after{};
        if (duplicate_target_result ||
            duplicate_target_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            duplicate_target_ram.read(0x2000, duplicate_target_after) !=
                onix360::memory::MemoryResult::Ok ||
            duplicate_target_after != duplicate_target_sentinel) {
            std::cerr << "Duplicate PE relocation target was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Unknown relocation types are rejected and must not commit the staged PE.
    auto unsupported_reloc_pe = reloc_pe;
    put16(unsupported_reloc_pe, 0x308, 0x5020);
    onix360::memory::PhysicalMemory unsupported_ram(0x10000);
    const std::array<std::uint8_t, 4> unsupported_sentinel{{9, 8, 7, 6}};
    if (unsupported_ram.write(0x2000, unsupported_sentinel) !=
        onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
    const auto unsupported_result = onix360::xex::XexPeMapper::map(
        unsupported_reloc_pe, unsupported_ram, 0x2000, 0x83000000);
    std::array<std::uint8_t, 4> unsupported_after{};
    if (unsupported_result ||
        unsupported_result.error != onix360::xex::PeMapError::UnsupportedRelocation ||
        unsupported_ram.read(0x2000, unsupported_after) !=
            onix360::memory::MemoryResult::Ok ||
        unsupported_after != unsupported_sentinel) {
        std::cerr << "Unsupported relocation was not rejected atomically\n";
        return EXIT_FAILURE;
    }

    // A relocation into PE headers is inside SizeOfImage but is not
    // a valid section target. Reject it without committing staged image bytes.
    {
        auto header_target_pe = reloc_pe;
        put32(header_target_pe, 0x300, 0x0000); // relocation page RVA
        put16(header_target_pe, 0x308, 0x3200); // HIGHLOW at header RVA 0x200
        onix360::memory::PhysicalMemory header_target_ram(0x10000);
        const std::array<std::uint8_t, 4> header_target_sentinel{{0xA1, 0xB2, 0xC3, 0xD4}};
        if (header_target_ram.write(0x2000, header_target_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto header_target_result = onix360::xex::XexPeMapper::map(
            header_target_pe, header_target_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> header_target_after{};
        if (header_target_result ||
            header_target_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            header_target_ram.read(0x2000, header_target_after) !=
                onix360::memory::MemoryResult::Ok ||
            header_target_after != header_target_sentinel) {
            std::cerr << "PE relocation into headers was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Rebasing a PE without a relocation directory is unsafe: reject before
    // committing any bytes to guest memory.
    onix360::memory::PhysicalMemory missing_reloc_ram(0x10000);
    const std::array<std::uint8_t, 4> missing_reloc_sentinel{{0xCA, 0xFE, 0xBA, 0xBE}};
    if (missing_reloc_ram.write(0x2000, missing_reloc_sentinel) !=
        onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
    const auto missing_reloc = onix360::xex::XexPeMapper::map(
        pe, missing_reloc_ram, 0x2000, 0x83000000);
    std::array<std::uint8_t, 4> missing_reloc_after{};
    if (missing_reloc ||
        missing_reloc.error != onix360::xex::PeMapError::MissingRelocations ||
        missing_reloc_ram.read(0x2000, missing_reloc_after) !=
            onix360::memory::MemoryResult::Ok ||
        missing_reloc_after != missing_reloc_sentinel) {
        std::cerr << "PE rebasing without relocation directory was not rejected atomically\n";
        return EXIT_FAILURE;
    }

    // Overlapping virtual section ranges are ambiguous: reject before
    // writing any guest bytes or widening page permissions.
    {
        auto overlapping_pe = pe;
        put16(overlapping_pe, 0x86, 2);
        put32(overlapping_pe, opt + 56, 0x3000);
        const auto overlap_sh = sh + 40;
        overlapping_pe[overlap_sh] = '.';
        overlapping_pe[overlap_sh + 1] = 'd';
        overlapping_pe[overlap_sh + 2] = 'a';
        overlapping_pe[overlap_sh + 3] = 't';
        overlapping_pe[overlap_sh + 4] = 'a';
        put32(overlapping_pe, overlap_sh + 8, 0x100);
        put32(overlapping_pe, overlap_sh + 12, 0x1080); // overlaps .text [0x1000, 0x1100)
        put32(overlapping_pe, overlap_sh + 16, 0x100);
        put32(overlapping_pe, overlap_sh + 20, 0x300);
        put32(overlapping_pe, overlap_sh + 36, 0xC0000040);
        onix360::memory::PhysicalMemory overlap_ram(0x10000);
        const std::array<std::uint8_t, 4> overlap_sentinel{{0x31, 0x41, 0x59, 0x26}};
        if (overlap_ram.write(0x2000, overlap_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto overlap_result = onix360::xex::XexPeMapper::map(
            overlapping_pe, overlap_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> overlap_after{};
        if (overlap_result ||
            overlap_result.error != onix360::xex::PeMapError::InvalidSectionTable ||
            overlap_ram.read(0x2000, overlap_after) !=
                onix360::memory::MemoryResult::Ok ||
            overlap_after != overlap_sentinel) {
            std::cerr << "Overlapping PE sections were not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Section-level protection: .text is RX, .data is RW and not executable.
    auto section_pe = pe;
    put16(section_pe, 0x86, 2);
    put32(section_pe, opt + 56, 0x3000);
    const auto data_sh = sh + 40;
    section_pe[data_sh] = '.'; section_pe[data_sh + 1] = 'd';
    section_pe[data_sh + 2] = 'a'; section_pe[data_sh + 3] = 't';
    section_pe[data_sh + 4] = 'a';
    put32(section_pe, data_sh + 8, 0x100);
    put32(section_pe, data_sh + 12, 0x2000);
    put32(section_pe, data_sh + 16, 0x200);
    put32(section_pe, data_sh + 20, 0x400);
    put32(section_pe, data_sh + 36, 0xC0000040); // initialized, read/write data
    section_pe.resize(0x600);
    section_pe[0x400] = 0xDE; section_pe[0x401] = 0xAD;
    section_pe[0x402] = 0xBE; section_pe[0x403] = 0xEF;
    onix360::memory::PhysicalMemory section_ram(0x10000);
    const auto section_result = onix360::xex::XexPeMapper::map(
        section_pe, section_ram, 0x2000, 0x82000000);
    const std::array<std::uint8_t, 1> data_write{{0x44}};
    std::array<std::uint8_t, 1> data_read{};
    std::uint32_t data_instruction = 0;
    const auto data_write_result = section_ram.write(0x4000, data_write);
    const auto data_read_result = section_ram.read(0x4000, data_read);
    const auto data_execute_result = section_ram.fetch_u32(0x4000, data_instruction);
    const auto text_write_result = section_ram.write(0x3000, data_write);
    if (!section_result ||
        data_write_result != onix360::memory::MemoryResult::Ok ||
        data_read_result != onix360::memory::MemoryResult::Ok ||
        data_read[0] != 0x44 ||
        data_execute_result != onix360::memory::MemoryResult::PermissionDenied ||
        text_write_result != onix360::memory::MemoryResult::PermissionDenied) {
        std::cerr << "PE section-specific page permissions were not enforced"
                  << " (map=" << static_cast<unsigned>(section_result.error)
                  << ", data_write=" << static_cast<unsigned>(data_write_result)
                  << ", data_read=" << static_cast<unsigned>(data_read_result)
                  << ", data_execute=" << static_cast<unsigned>(data_execute_result)
                  << ", text_write=" << static_cast<unsigned>(text_write_result)
                  << ")\\n";
        return EXIT_FAILURE;
    }

    // Raw section bytes may extend beyond VirtualSize because PE file
    // alignment can make SizeOfRawData larger. Every mapped raw byte must
    // receive the section's permissions, not only the VirtualSize prefix.
    {
        auto raw_tail_pe = pe;
        raw_tail_pe.resize(0x1400, 0);
        put32(raw_tail_pe, opt + 56, 0x3000);
        put32(raw_tail_pe, sh + 8, 0x100);   // VirtualSize
        put32(raw_tail_pe, sh + 16, 0x1200); // SizeOfRawData crosses RVA 0x2000
        put32(raw_tail_pe, sh + 20, 0x200);
        std::fill(raw_tail_pe.begin() + 0x200, raw_tail_pe.begin() + 0x1400, 0x5A);
        onix360::memory::PhysicalMemory raw_tail_ram(0x10000);
        const auto raw_tail_result = onix360::xex::XexPeMapper::map(
            raw_tail_pe, raw_tail_ram, 0x2000, 0x82000000);
        const std::array<std::uint8_t, 1> raw_tail_write{{0xA5}};
        std::array<std::uint8_t, 1> raw_tail_read{};
        std::uint32_t raw_tail_instruction = 0;
        if (!raw_tail_result ||
            raw_tail_ram.read(0x4100, raw_tail_read) !=
                onix360::memory::MemoryResult::Ok ||
            raw_tail_read[0] != 0x5A ||
            raw_tail_ram.fetch_u32(0x4100, raw_tail_instruction) !=
                onix360::memory::MemoryResult::Ok ||
            raw_tail_ram.write(0x4100, raw_tail_write) !=
                onix360::memory::MemoryResult::PermissionDenied) {
            std::cerr << "PE raw section tail did not retain section page permissions\\n";
            return EXIT_FAILURE;
        }
    }

    // Connect mapper-emitted guest virtual pages to the software MMU and
    // verify that virtual translation preserves section-level R/W/X policy.
    onix360::memory::AddressSpace section_mmu;
    const auto map_result = section_mmu.map_pages(section_result.page_mappings);
    const auto text_fetch = section_mmu.translate(
        0x82001000, onix360::memory::Access::Execute, section_ram);
    const auto text_write = section_mmu.translate(
        0x82001000, onix360::memory::Access::Write, section_ram);
    const auto data_write_translation = section_mmu.translate(
        0x82002000, onix360::memory::Access::Write, section_ram);
    const auto data_execute = section_mmu.translate(
        0x82002000, onix360::memory::Access::Execute, section_ram);
    if (map_result != onix360::memory::MemoryResult::Ok ||
        text_fetch.result != onix360::memory::MemoryResult::Ok ||
        text_fetch.physical_address != 0x3000 ||
        text_write.result != onix360::memory::MemoryResult::PermissionDenied ||
        data_write_translation.result != onix360::memory::MemoryResult::Ok ||
        data_write_translation.physical_address != 0x4000 ||
        data_execute.result != onix360::memory::MemoryResult::PermissionDenied) {
        std::cerr << "PE section permissions were not preserved by virtual MMU mappings\n";
        return EXIT_FAILURE;
    }
    // Transformed retail XEX payloads may already be laid out by RVA. Auto
    // must recognize that layout from the complete section byte range and
    // must not consult stale PointerToRawData values.
    {
        auto flat = pe;
        flat.resize(0x2000, 0);
        flat[0x1000] = 0x38; flat[0x1001] = 0x60;
        flat[0x1002] = 0; flat[0x1003] = 99;
        put32(flat, sh + 20, 0xFFFFFF00); // stale raw pointer in flat XEX layout
        onix360::memory::PhysicalMemory flat_ram(0x10000);
        const auto flat_result = onix360::xex::XexPeMapper::map(
            flat, flat_ram, 0x2000, 0x82000000, 0,
            onix360::xex::PeImageLayout::Auto);
        std::array<std::uint8_t, 4> flat_word{};
        if (!flat_result ||
            flat_ram.read(0x3000, flat_word) != onix360::memory::MemoryResult::Ok ||
            flat_word != std::array<std::uint8_t, 4>{{0x38, 0x60, 0, 99}}) {
            std::cerr << "Auto layout did not map a flat XEX payload by RVA\\n";
            return EXIT_FAILURE;
        }
    }

    // When both layouts are plausible, Auto must prefer conventional PE
    // semantics; it must not guess that an ordinary PE is a flat XEX image.
    {
        auto ambiguous = pe;
        ambiguous.resize(0x2000, 0);
        ambiguous[0x1000] = 0xAA;
        onix360::memory::PhysicalMemory ambiguous_ram(0x10000);
        const auto ambiguous_result = onix360::xex::XexPeMapper::map(
            ambiguous, ambiguous_ram, 0x2000, 0x82000000, 0,
            onix360::xex::PeImageLayout::Auto);
        std::uint32_t ambiguous_instruction = 0;
        if (!ambiguous_result ||
            ambiguous_ram.fetch_u32(0x3000, ambiguous_instruction) !=
                onix360::memory::MemoryResult::Ok ||
            ambiguous_instruction != 0x3860002A) {
            std::cerr << "Auto did not prefer raw sections when layout was ambiguous\\n";
            return EXIT_FAILURE;
        }
    }

    // A short conventional PE file cannot contain the section at its RVA;
    // Auto must retain PointerToRawData copying for this input.
    {
        onix360::memory::PhysicalMemory raw_ram(0x10000);
        const auto raw_result = onix360::xex::XexPeMapper::map(
            pe, raw_ram, 0x2000, 0x82000000, 0,
            onix360::xex::PeImageLayout::Auto);
        std::uint32_t raw_instruction = 0;
        if (!raw_result ||
            raw_ram.fetch_u32(0x3000, raw_instruction) != onix360::memory::MemoryResult::Ok ||
            raw_instruction != 0x3860002A) {
            std::cerr << "Auto layout did not retain raw PE section mapping\\n";
            return EXIT_FAILURE;
        }
    }

    // Explicit MemoryImage mode must reject a truncated section payload rather
    // than silently zero-filling bytes that the section header says are present.
    {
        auto truncated = pe;
        truncated.resize(0x1100, 0);
        onix360::memory::PhysicalMemory truncated_ram(0x10000);
        const auto truncated_result = onix360::xex::XexPeMapper::map(
            truncated, truncated_ram, 0x2000, 0x82000000, 0,
            onix360::xex::PeImageLayout::MemoryImage);
        if (truncated_result ||
            truncated_result.error != onix360::xex::PeMapError::InvalidSectionTable) {
            std::cerr << "Truncated MemoryImage section payload was not rejected\\n";
            return EXIT_FAILURE;
        }
    }

    // A zero-filled relocation directory is harmless at the preferred base:
    // no relocation records need to be consumed when the delta is zero.
    {
        auto flat = pe;
        flat.resize(0x2000, 0);
        put32(flat, opt + 96 + 5 * 8, 0x1100);
        put32(flat, opt + 96 + 5 * 8 + 4, 0x40);
        onix360::memory::PhysicalMemory zero_reloc_ram(0x10000);
        const auto zero_reloc = onix360::xex::XexPeMapper::map(
            flat, zero_reloc_ram, 0x2000, 0x82000000, 0,
            onix360::xex::PeImageLayout::MemoryImage);
        if (!zero_reloc) {
            std::cerr << "Unused zero-filled relocation directory was rejected\\n";
            return EXIT_FAILURE;
        }
    }

    // A HIGHLOW relocation is a four-byte guest pointer. It must not straddle
    // two adjacent PE sections: validating only the starting RVA would allow
    // the mapper to patch bytes owned by a different section.
    {
        auto crossing_target_pe = reloc_pe;
        crossing_target_pe.resize(0x600, 0);
        put16(crossing_target_pe, 0x86, 2);
        // Use valid low-alignment PE section placement so the test reaches
        // relocation ownership validation instead of failing section parsing.
        put32(crossing_target_pe, opt + 32, 0x200);
        put32(crossing_target_pe, opt + 56, 0x3000);
        put16(crossing_target_pe, 0x308, 0x31FE); // HIGHLOW at RVA 0x11FE
        put16(crossing_target_pe, 0x30A, 0x0000);
        const auto adjacent_sh = sh + 40;
        crossing_target_pe[adjacent_sh] = '.';
        crossing_target_pe[adjacent_sh + 1] = 'd';
        crossing_target_pe[adjacent_sh + 2] = 'a';
        crossing_target_pe[adjacent_sh + 3] = 't';
        crossing_target_pe[adjacent_sh + 4] = 'a';
        put32(crossing_target_pe, adjacent_sh + 8, 0x100);
        put32(crossing_target_pe, adjacent_sh + 12, 0x1200);
        put32(crossing_target_pe, adjacent_sh + 16, 0x200);
        put32(crossing_target_pe, adjacent_sh + 20, 0x400);
        put32(crossing_target_pe, adjacent_sh + 36, 0x60000020); // read/execute
        put_be32(crossing_target_pe, 0x3FE, 0x82000123);
        onix360::memory::PhysicalMemory crossing_target_ram(0x10000);
        const std::array<std::uint8_t, 4> crossing_target_sentinel{{0xB1, 0xB2, 0xB3, 0xB4}};
        if (crossing_target_ram.write(0x2000, crossing_target_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto crossing_target_result = onix360::xex::XexPeMapper::map(
            crossing_target_pe, crossing_target_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> crossing_target_after{};
        if (crossing_target_result ||
            crossing_target_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            crossing_target_ram.read(0x2000, crossing_target_after) !=
                onix360::memory::MemoryResult::Ok ||
            crossing_target_after != crossing_target_sentinel) {
            std::cerr << "Cross-section PE relocation target was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // MemoryImage must not accept relocation metadata that exists only
    // beyond the transformed input bytes, even when the section's virtual
    // span would cover the directory after zero-fill.
    {
        auto truncated_memory_directory_pe = reloc_pe;
        put32(truncated_memory_directory_pe, opt + 96 + 5 * 8, 0x1200);
        put32(truncated_memory_directory_pe, sh + 8, 0x300);
        put32(truncated_memory_directory_pe, sh + 16, 0x200);
        truncated_memory_directory_pe.resize(0x1200);
        onix360::memory::PhysicalMemory truncated_memory_directory_ram(0x10000);
        const std::array<std::uint8_t, 4> truncated_memory_directory_sentinel{{
            0xD9, 0x9D, 0xE1, 0x1E}};
        if (truncated_memory_directory_ram.write(0x2000, truncated_memory_directory_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto truncated_memory_directory_result = onix360::xex::XexPeMapper::map(
            truncated_memory_directory_pe, truncated_memory_directory_ram, 0x2000,
            0x83000000, 0, onix360::xex::PeImageLayout::MemoryImage);
        std::array<std::uint8_t, 4> truncated_memory_directory_after{};
        if (truncated_memory_directory_result ||
            truncated_memory_directory_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            truncated_memory_directory_ram.read(0x2000, truncated_memory_directory_after) !=
                onix360::memory::MemoryResult::Ok ||
            truncated_memory_directory_after != truncated_memory_directory_sentinel) {
            std::cerr << "Missing MemoryImage relocation source bytes were not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // A HIGHLOW target must refer to initialized source bytes, not
    // merely to the virtual zero-fill tail of a section.
    {
        auto zero_fill_target_pe = reloc_pe;
        put32(zero_fill_target_pe, opt + 96 + 5 * 8, 0x1080);
        put32(zero_fill_target_pe, sh + 8, 0x300);
        put32(zero_fill_target_pe, sh + 16, 0x200);
        put32(zero_fill_target_pe, 0x280, 0x1000);
        put32(zero_fill_target_pe, 0x284, 12);
        put16(zero_fill_target_pe, 0x288, 0x3250); // HIGHLOW at RVA 0x1250
        put16(zero_fill_target_pe, 0x28A, 0x0000); // ABSOLUTE padding
        onix360::memory::PhysicalMemory zero_fill_target_ram(0x10000);
        const std::array<std::uint8_t, 4> zero_fill_target_sentinel{{
            0xA7, 0xB8, 0xC9, 0xDA}};
        if (zero_fill_target_ram.write(0x2000, zero_fill_target_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto zero_fill_target_result = onix360::xex::XexPeMapper::map(
            zero_fill_target_pe, zero_fill_target_ram, 0x2000, 0x83000000);
        std::array<std::uint8_t, 4> zero_fill_target_after{};
        if (zero_fill_target_result ||
            zero_fill_target_result.error != onix360::xex::PeMapError::InvalidRelocations ||
            zero_fill_target_ram.read(0x2000, zero_fill_target_after) !=
                onix360::memory::MemoryResult::Ok ||
            zero_fill_target_after != zero_fill_target_sentinel) {
            std::cerr << "PE relocation into virtual zero-fill was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Loader page mappings require 4 KiB-aligned virtual and physical
    // bases. Reject either misalignment before modifying destination RAM.
    {
        const std::array<std::uint8_t, 4> base_alignment_sentinel{{
            0x5A, 0xA5, 0x3C, 0xC3}};
        for (const auto [physical_base, guest_base] :
             std::array<std::pair<std::uint64_t, std::uint32_t>, 2>{{
                 {0x2001, 0x82000000},
                 {0x2000, 0x82000001}}}) {
            onix360::memory::PhysicalMemory base_alignment_ram(0x10000);
            if (base_alignment_ram.write(0x2000, base_alignment_sentinel) !=
                onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
            const auto base_alignment_result = onix360::xex::XexPeMapper::map(
                pe, base_alignment_ram, physical_base, guest_base);
            std::array<std::uint8_t, 4> base_alignment_after{};
            if (base_alignment_result ||
                base_alignment_result.error != onix360::xex::PeMapError::InvalidImageRange ||
                base_alignment_ram.read(0x2000, base_alignment_after) !=
                    onix360::memory::MemoryResult::Ok ||
                base_alignment_after != base_alignment_sentinel) {
                std::cerr << "Misaligned PE mapping base was not rejected atomically\\n";
                return EXIT_FAILURE;
            }
        }
    }

    // Raw section payloads must not overlap SizeOfHeaders. Otherwise a
    // section copy can overwrite the already parsed PE header area in the
    // staged guest image and make malformed file layouts ambiguous.
    {
        auto header_overlap_pe = pe;
        put32(header_overlap_pe, sh + 20, 0x100);
        onix360::memory::PhysicalMemory header_overlap_ram(0x10000);
        const std::array<std::uint8_t, 4> header_overlap_sentinel{{
            0xE2, 0x2E, 0xF3, 0x3F}};
        if (header_overlap_ram.write(0x2000, header_overlap_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto header_overlap_result = onix360::xex::XexPeMapper::map(
            header_overlap_pe, header_overlap_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> header_overlap_after{};
        if (header_overlap_result ||
            header_overlap_result.error != onix360::xex::PeMapError::InvalidSectionTable ||
            header_overlap_ram.read(0x2000, header_overlap_after) !=
                onix360::memory::MemoryResult::Ok ||
            header_overlap_after != header_overlap_sentinel) {
            std::cerr << "PE section raw data overlapping headers was not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // Distinct virtual sections must not alias overlapping raw file bytes.
    {
        auto overlapping_raw_pe = pe;
        put16(overlapping_raw_pe, 0x86, 2);
        put32(overlapping_raw_pe, opt + 56, 0x3000);
        const auto second_raw_sh = sh + 40;
        overlapping_raw_pe[second_raw_sh] = '.';
        overlapping_raw_pe[second_raw_sh + 1] = 'd';
        overlapping_raw_pe[second_raw_sh + 2] = 'a';
        overlapping_raw_pe[second_raw_sh + 3] = 't';
        overlapping_raw_pe[second_raw_sh + 4] = 'a';
        put32(overlapping_raw_pe, second_raw_sh + 8, 0x100);
        put32(overlapping_raw_pe, second_raw_sh + 12, 0x2000);
        put32(overlapping_raw_pe, second_raw_sh + 16, 0x100);
        put32(overlapping_raw_pe, second_raw_sh + 20, 0x280); // overlaps .text raw [0x200, 0x400)
        put32(overlapping_raw_pe, second_raw_sh + 36, 0xC0000040);
        onix360::memory::PhysicalMemory overlapping_raw_ram(0x10000);
        const std::array<std::uint8_t, 4> overlapping_raw_sentinel{{
            0x7B, 0x6A, 0x59, 0x48}};
        if (overlapping_raw_ram.write(0x2000, overlapping_raw_sentinel) !=
            onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
        const auto overlapping_raw_result = onix360::xex::XexPeMapper::map(
            overlapping_raw_pe, overlapping_raw_ram, 0x2000, 0x82000000);
        std::array<std::uint8_t, 4> overlapping_raw_after{};
        if (overlapping_raw_result ||
            overlapping_raw_result.error != onix360::xex::PeMapError::InvalidSectionTable ||
            overlapping_raw_ram.read(0x2000, overlapping_raw_after) !=
                onix360::memory::MemoryResult::Ok ||
            overlapping_raw_after != overlapping_raw_sentinel) {
            std::cerr << "Overlapping PE raw section ranges were not rejected atomically\\n";
            return EXIT_FAILURE;
        }
    }

    // PE alignment metadata must be structurally valid before mapping.
    {
        const std::array<std::pair<std::size_t, std::uint32_t>, 3> invalid_alignments{{
            {opt + 32, 0x1800}, // SectionAlignment is not a power of two.
            {opt + 36, 0x300},  // FileAlignment is not a power of two.
            {opt + 56, 0x2100}  // SizeOfImage is not SectionAlignment-aligned.
        }};
        for (const auto& [field, value] : invalid_alignments) {
            auto malformed_alignment_pe = pe;
            put32(malformed_alignment_pe, field, value);
            onix360::memory::PhysicalMemory malformed_alignment_ram(0x10000);
            const std::array<std::uint8_t, 4> alignment_sentinel{{
                0xD1, 0xC2, 0xB3, 0xA4}};
            if (malformed_alignment_ram.write(0x2000, alignment_sentinel) !=
                onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
            const auto malformed_alignment_result = onix360::xex::XexPeMapper::map(
                malformed_alignment_pe, malformed_alignment_ram, 0x2000, 0x82000000);
            std::array<std::uint8_t, 4> alignment_after{};
            if (malformed_alignment_result ||
                malformed_alignment_result.error !=
                    onix360::xex::PeMapError::InvalidOptionalHeader ||
                malformed_alignment_ram.read(0x2000, alignment_after) !=
                    onix360::memory::MemoryResult::Ok ||
                alignment_after != alignment_sentinel) {
                std::cerr << "Invalid PE alignment metadata was not rejected atomically\\n";
                return EXIT_FAILURE;
            }
        }
    }

    // Section RVAs and conventional raw-file ranges must obey their
    // respective PE alignment declarations.
    {
        const std::array<std::pair<std::size_t, std::uint32_t>, 3> bad_section_alignments{{
            {sh + 12, 0x1100}, // VirtualAddress violates SectionAlignment.
            {sh + 20, 0x201},  // PointerToRawData violates FileAlignment.
            {sh + 16, 0x201}   // SizeOfRawData violates FileAlignment.
        }};
        for (const auto& [field, value] : bad_section_alignments) {
            auto malformed_section_pe = pe;
            put32(malformed_section_pe, field, value);
            onix360::memory::PhysicalMemory malformed_section_ram(0x10000);
            const std::array<std::uint8_t, 4> section_sentinel{{
                0x6D, 0x7E, 0x8F, 0x90}};
            if (malformed_section_ram.write(0x2000, section_sentinel) !=
                onix360::memory::MemoryResult::Ok) return EXIT_FAILURE;
            const auto malformed_section_result = onix360::xex::XexPeMapper::map(
                malformed_section_pe, malformed_section_ram, 0x2000, 0x82000000);
            std::array<std::uint8_t, 4> section_after{};
            if (malformed_section_result ||
                malformed_section_result.error !=
                    onix360::xex::PeMapError::InvalidSectionTable ||
                malformed_section_ram.read(0x2000, section_after) !=
                    onix360::memory::MemoryResult::Ok ||
                section_after != section_sentinel) {
                std::cerr << "Misaligned PE section range was not rejected atomically\\n";
                return EXIT_FAILURE;
            }
        }
    }

    return EXIT_SUCCESS;
}
