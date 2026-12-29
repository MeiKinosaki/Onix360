#include "onix360/xex/xex_image_loader.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <new>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <type_traits>
#include <vector>
#include <utility>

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

static void put_be32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    b[o] = static_cast<std::uint8_t>(v >> 24);
    b[o + 1] = static_cast<std::uint8_t>(v >> 16);
    b[o + 2] = static_cast<std::uint8_t>(v >> 8);
    b[o + 3] = static_cast<std::uint8_t>(v);
}

int main() {
    // XEX publication relies on a non-throwing final AddressSpace move.
    static_assert(std::is_nothrow_move_assignable_v<onix360::memory::AddressSpace>);

    // AddressSpace staging exposes allocation failures to transactional
    // XEX callers instead of collapsing them into a generic mapping error.
    {
        using namespace onix360::memory;
        PhysicalMemory ram(0x10000);
        AddressSpace live;
        if (live.map_page(0x1000, 0x5000, 7) != MemoryResult::Ok)
            return EXIT_FAILURE;
        const std::array<AddressSpace::PageMapping, 1> additions{{
            {0x2000, 0x6000, 7}
        }};
        bool map_exhausted = false;
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        try { (void)live.map_pages_checked(additions); }
        catch (const std::bad_alloc&) { map_exhausted = true; }
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        if (!map_exhausted ||
            live.translate(0x1000, Access::Read, ram).result != MemoryResult::Ok ||
            live.translate(0x2000, Access::Read, ram).result != MemoryResult::Unmapped) {
            std::cerr << "AddressSpace map staging hid allocation failure or partially mapped\\n";
            return EXIT_FAILURE;
        }

        AddressSpace::Snapshot snapshot{};
        snapshot.pages.push_back({0x3000, 0x7000, 7});
        bool restore_exhausted = false;
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        try { (void)live.restore_snapshot_checked(snapshot); }
        catch (const std::bad_alloc&) { restore_exhausted = true; }
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        if (!restore_exhausted ||
            live.translate(0x1000, Access::Read, ram).result != MemoryResult::Ok ||
            live.translate(0x3000, Access::Read, ram).result != MemoryResult::Unmapped) {
            std::cerr << "AddressSpace snapshot staging hid allocation failure or changed live map\\n";
            return EXIT_FAILURE;
        }
    }

    // Import decoding must leave the caller's previous output intact if
    // allocation fails while normalizing a library name or staging records.
    {
        using namespace onix360;
        memory::PhysicalMemory ram(0x10000);
        memory::AddressSpace mmu;
        if (mmu.map_page(0x1000, 0x5000,
                static_cast<std::uint8_t>(memory::Access::Read)) != memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const std::array<std::uint8_t, 4> record{{0x00, 0x00, 0x00, 0x2A}};
        if (ram.write(0x5000, record) != memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        xex::ImportTable table{};
        xex::ImportLibraryRecord library{};
        library.name = "xboxkrnl";
        library.import_thunks.push_back(0x1000);
        table.libraries.push_back(std::move(library));
        std::vector<kernel::XexImport> prior{{"sentinel", 7, 0x2220,
            kernel::ImportKind::Variable, 0x3330}};
        bool exhausted = false;
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        try {
            (void)xex::decode_import_records_virtual(table, mmu, ram, prior);
        } catch (const std::bad_alloc&) {
            exhausted = true;
        }
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        if (!exhausted || prior.size() != 1 || prior[0].library != "sentinel" ||
            prior[0].ordinal != 7 || prior[0].value_address != 0x3330) {
            std::cerr << "Import decode allocation failure changed caller output\\n";
            return EXIT_FAILURE;
        }
        if (xex::ImportTableError::ResourceExhausted == xex::ImportTableError::Ok ||
            kernel::ImportResolveError::ResourceExhausted == kernel::ImportResolveError::None)
            return EXIT_FAILURE;
    }

    // Resolver allocation exhaustion must be a typed result and must not
    // publish any import patch into guest RAM.
    {
        using namespace onix360;
        memory::PhysicalMemory ram(0x4000);
        const auto rw = static_cast<std::uint8_t>(memory::Access::Read) |
                        static_cast<std::uint8_t>(memory::Access::Write);
        const std::array<std::uint8_t, 4> guard{{0xA5, 0x5A, 0xC3, 0x3C}};
        if (ram.write(0x1000, guard) != memory::MemoryResult::Ok ||
            ram.set_page_permissions(0x1000, memory::PhysicalMemory::page_size, rw) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        kernel::XexImportResolver resolver;
        if (!resolver.register_export({"xboxkrnl.exe", 42, 0x2000,
                kernel::ImportKind::Variable}))
            return EXIT_FAILURE;
        const std::array<kernel::XexImport, 1> imports{{
            {"xboxkrnl.exe", 42, 0, kernel::ImportKind::Variable, 0x1000}
        }};
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        const auto result = resolver.resolve(imports, ram);
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        std::array<std::uint8_t, 4> after{};
        if (result != kernel::ImportResolveError::ResourceExhausted ||
            ram.read(0x1000, after) != memory::MemoryResult::Ok || after != guard) {
            std::cerr << "Import resolver exhaustion was swallowed or patched guest RAM\\n";
            return EXIT_FAILURE;
        }
    }

    // Virtual import translation staging must also report allocation
    // exhaustion before touching either the guest thunk or its descriptor.
    {
        using namespace onix360;
        memory::PhysicalMemory ram(0x4000);
        memory::AddressSpace mmu;
        const auto rw = static_cast<std::uint8_t>(memory::Access::Read) |
                        static_cast<std::uint8_t>(memory::Access::Write);
        const std::array<std::uint8_t, 16> thunk_guard{{
            0xA5,0x5A,0xC3,0x3C,0x11,0x22,0x33,0x44,
            0x55,0x66,0x77,0x88,0x99,0xAA,0xBB,0xCC
        }};
        const std::array<std::uint8_t, 4> descriptor_guard{{0xDE,0xAD,0xBE,0xEF}};
        if (mmu.map_page(0x82000000U, 0x1000U, rw) != memory::MemoryResult::Ok ||
            ram.set_page_permissions(0x1000U, memory::PhysicalMemory::page_size, rw) !=
                memory::MemoryResult::Ok ||
            ram.write(0x1100U, thunk_guard) != memory::MemoryResult::Ok ||
            ram.write(0x1120U, descriptor_guard) != memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        kernel::XexImportResolver resolver;
        if (!resolver.register_export({"xboxkrnl.exe", 43, 0x2000U,
                kernel::ImportKind::Function}))
            return EXIT_FAILURE;
        const std::array<kernel::XexImport, 1> imports{{
            {"xboxkrnl.exe", 43, 0x82000100U,
                kernel::ImportKind::Function, 0x82000120U}
        }};
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        const auto result = resolver.resolve_virtual(imports, mmu, ram);
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        std::array<std::uint8_t, 16> thunk_after{};
        std::array<std::uint8_t, 4> descriptor_after{};
        if (result != kernel::ImportResolveError::ResourceExhausted ||
            ram.read(0x1100U, thunk_after) != memory::MemoryResult::Ok ||
            ram.read(0x1120U, descriptor_after) != memory::MemoryResult::Ok ||
            thunk_after != thunk_guard || descriptor_after != descriptor_guard) {
            std::cerr << "Virtual import staging exhaustion changed guest RAM\\n";
            return EXIT_FAILURE;
        }
    }

    // Allocation while preparing the permission publication must remain a
    // resource-exhaustion exception, not be misreported as an invalid range.
    // No guest bytes, permissions, or generations may change before preflight.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x4000);
        memory::PhysicalMemory guest(0x4000);
        const std::array<std::uint8_t, 4> code{{0x38, 0x60, 0x00, 0x2A}};
        const std::array<std::uint8_t, 4> guard{{0xA5, 0x5A, 0xC3, 0x3C}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rw = read | static_cast<std::uint8_t>(memory::Access::Write);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        if (staged.write(0x1000, code) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x1000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            guest.write(0x1000, guard) != memory::MemoryResult::Ok ||
            guest.set_page_permissions(0x1000, memory::PhysicalMemory::page_size, rw) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto write_before = guest.write_generation();
        const auto mapping_before = guest.mapping_generation();
        bool exhausted = false;
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        try {
            (void)xex::XexImageLoader::commit_staged_image(
                staged, guest, 0x1000, 0x1000);
        } catch (const std::bad_alloc&) {
            exhausted = true;
        }
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
        std::array<std::uint8_t, 4> after{};
        if (!exhausted || guest.read(0x1000, after) != memory::MemoryResult::Ok ||
            after != guard || guest.page_permissions(0x1000) != rw ||
            guest.write_generation() != write_before ||
            guest.mapping_generation() != mapping_before) {
            std::cerr << "XEX publication allocation failure was swallowed or mutated guest RAM\\n";
            return EXIT_FAILURE;
        }
    }

    // Permission ranges are applied in caller order. If two descriptors
    // cover the same physical page, the later descriptor is authoritative.
    {
        using namespace onix360;
        memory::PhysicalMemory guest(0x3000);
        const std::array<std::uint8_t, 4> code{{0x38, 0x60, 0x00, 0x2A}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        const std::array<memory::PhysicalMemory::PagePermissionRange, 2> ranges{{
            {0x2000, memory::PhysicalMemory::page_size, read},
            {0x2800, 0x100, rx}
        }};
        const auto result = guest.publish_backing_with_permissions(
            0x2FFC, code, ranges);
        std::array<std::uint8_t, 4> actual{};
        if (result != memory::MemoryResult::Ok ||
            guest.read(0x2FFC, actual) != memory::MemoryResult::Ok ||
            actual != code || guest.page_permissions(0x2000) != rx) {
            std::cerr << "Overlapping XEX page-permission ranges lost ordered semantics\\n";
            return EXIT_FAILURE;
        }
    }

    // The final byte of physical memory is a valid one-byte publication;
    // arithmetic must not wrap when checking the end boundary.
    {
        using namespace onix360;
        memory::PhysicalMemory guest(0x3000);
        const std::array<std::uint8_t, 1> final_byte{{0x7B}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const memory::PhysicalMemory::PagePermissionRange last_page{
            0x2000, memory::PhysicalMemory::page_size, read};
        if (guest.publish_backing_with_permissions(
                0x2FFF, final_byte,
                std::span<const memory::PhysicalMemory::PagePermissionRange>(&last_page, 1)) !=
                memory::MemoryResult::Ok) {
            std::cerr << "XEX publication rejected the final valid physical byte\\n";
            return EXIT_FAILURE;
        }
        std::array<std::uint8_t, 1> actual{};
        if (guest.read(0x2FFF, actual) != memory::MemoryResult::Ok ||
            actual != final_byte || guest.page_permissions(0x2000) != read)
            return EXIT_FAILURE;
    }

    // Invalid later permission ranges must reject the whole physical
    // publication before changing bytes, permissions, or mutation generations.
    {
        using namespace onix360;
        memory::PhysicalMemory guest(0x4000);
        const std::array<std::uint8_t, 4> guard{{0xA5, 0x5A, 0xC3, 0x3C}};
        const std::array<std::uint8_t, 4> replacement{{0x38, 0x60, 0x00, 0x2A}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rw = read | static_cast<std::uint8_t>(memory::Access::Write);
        if (guest.write(0x1000, guard) != memory::MemoryResult::Ok ||
            guest.set_page_permissions(0x1000, memory::PhysicalMemory::page_size, rw) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const std::array<memory::PhysicalMemory::PagePermissionRange, 2> ranges{{
            {0x1000, memory::PhysicalMemory::page_size, read},
            {0x5000, memory::PhysicalMemory::page_size, read}
        }};
        const auto write_before = guest.write_generation();
        const auto mapping_before = guest.mapping_generation();
        const auto result = guest.publish_backing_with_permissions(
            0x1000, replacement, ranges);
        std::array<std::uint8_t, 4> after{};
        if (result != memory::MemoryResult::OutOfRange ||
            guest.read(0x1000, after) != memory::MemoryResult::Ok ||
            after != guard ||
            guest.page_permissions(0x1000) != rw ||
            guest.write_generation() != write_before ||
            guest.mapping_generation() != mapping_before) {
            std::cerr << "Invalid XEX permission range partially changed guest RAM\\n";
            return EXIT_FAILURE;
        }
    }

    // Non-import XEX publication prepares the virtual page map before
    // committing physical bytes. A VA conflict must preserve both objects.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x8000);
        memory::PhysicalMemory guest(0x8000);
        memory::AddressSpace address_space;
        const std::array<std::uint8_t, 4> staged_code{{0x38, 0x60, 0x00, 0x2A}};
        const std::array<std::uint8_t, 4> guest_guard{{0xA1, 0xB2, 0xC3, 0xD4}};
        const auto rx = static_cast<std::uint8_t>(memory::Access::Read) |
                        static_cast<std::uint8_t>(memory::Access::Execute);
        const memory::AddressSpace::PageMapping requested{
            0x82000000, 0x2000, rx};
        if (staged.write(0x2000, staged_code) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            guest.write(0x2000, guest_guard) != memory::MemoryResult::Ok ||
            address_space.map_page(0x82000000, 0x4000,
                static_cast<std::uint8_t>(memory::Access::Read)) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto conflict = xex::XexImageLoader::commit_staged_image_with_mappings(
            staged, guest, 0x2000, 0x1000,
            std::span<const memory::AddressSpace::PageMapping>(&requested, 1),
            address_space);
        std::array<std::uint8_t, 4> after_conflict{};
        const auto original_translation = address_space.translate(
            0x82000000, memory::Access::Read, guest);
        if (conflict != memory::MemoryResult::PermissionDenied ||
            guest.read(0x2000, after_conflict) != memory::MemoryResult::Ok ||
            after_conflict != guest_guard ||
            original_translation.result != memory::MemoryResult::Ok ||
            original_translation.physical_address != 0x4000) {
            std::cerr << "Conflicting XEX virtual map changed guest state\\n";
            return EXIT_FAILURE;
        }
    }

    // Successful publication preserves unrelated mappings and exposes the
    // newly committed executable page at its requested guest virtual address.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x8000);
        memory::PhysicalMemory guest(0x8000);
        memory::AddressSpace address_space;
        const std::array<std::uint8_t, 4> staged_code{{0x38, 0x60, 0x00, 0x2A}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        const memory::AddressSpace::PageMapping requested{
            0x82000000, 0x2000, rx};
        if (staged.write(0x2000, staged_code) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            address_space.map_page(0x81000000, 0x1000, read) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto published = xex::XexImageLoader::commit_staged_image_with_mappings(
            staged, guest, 0x2000, 0x1000,
            std::span<const memory::AddressSpace::PageMapping>(&requested, 1),
            address_space);
        std::array<std::uint8_t, 4> guest_code{};
        std::uint32_t instruction = 0;
        const auto new_translation = address_space.translate(
            0x82000000, memory::Access::Execute, guest);
        const auto prior_translation = address_space.translate(
            0x81000000, memory::Access::Read, guest);
        if (published != memory::MemoryResult::Ok ||
            guest.read(0x2000, guest_code) != memory::MemoryResult::Ok ||
            guest_code != staged_code ||
            new_translation.result != memory::MemoryResult::Ok ||
            new_translation.physical_address != 0x2000 ||
            prior_translation.result != memory::MemoryResult::Ok ||
            prior_translation.physical_address != 0x1000 ||
            guest.fetch_u32(new_translation.physical_address, instruction) !=
                memory::MemoryResult::Ok ||
            instruction != 0x3860002A) {
            std::cerr << "Transactional XEX virtual mapping publication failed\\n";
            return EXIT_FAILURE;
        }
    }
    // The combined XEX commit must also roll back its private virtual map
    // when physical publication fails its destination-range preflight.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x8000);
        memory::PhysicalMemory undersized_guest(0x4000);
        memory::AddressSpace address_space;
        const std::array<std::uint8_t, 4> staged_code{{0x38, 0x60, 0x00, 0x2A}};
        const std::array<std::uint8_t, 4> guest_guard{{0x91, 0x82, 0x73, 0x64}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        const memory::AddressSpace::PageMapping requested{
            0x83000000, 0x2000, rx};
        if (staged.write(0x2000, staged_code) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            undersized_guest.write(0x2000, guest_guard) != memory::MemoryResult::Ok ||
            address_space.map_page(0x81000000, 0x1000, read) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto prior_permissions = undersized_guest.page_permissions(0x2000);
        const auto failed_commit = xex::XexImageLoader::commit_staged_image_with_mappings(
            staged, undersized_guest, 0x2000, 0x3000,
            std::span<const memory::AddressSpace::PageMapping>(&requested, 1),
            address_space);
        std::array<std::uint8_t, 4> guest_after{};
        const auto requested_translation = address_space.translate(
            0x83000000, memory::Access::Read, undersized_guest);
        const auto prior_translation = address_space.translate(
            0x81000000, memory::Access::Read, undersized_guest);
        if (failed_commit != memory::MemoryResult::OutOfRange ||
            undersized_guest.read(0x2000, guest_after) != memory::MemoryResult::Ok ||
            guest_after != guest_guard ||
            undersized_guest.page_permissions(0x2000) != prior_permissions ||
            requested_translation.result != memory::MemoryResult::Unmapped ||
            prior_translation.result != memory::MemoryResult::Ok ||
            prior_translation.physical_address != 0x1000) {
            std::cerr << "Failed combined XEX commit published physical or virtual state\\n";
            return EXIT_FAILURE;
        }
    }

    // BAT windows have translation priority over 4 KiB page mappings.
    // An XEX page that would be hidden by an existing BAT must be rejected
    // without disturbing the BAT or the previous software page map.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x80000);
        memory::PhysicalMemory guest(0x80000);
        memory::AddressSpace address_space;
        const std::array<std::uint8_t, 4> staged_code{{0x38, 0x60, 0x00, 0x2A}};
        const std::array<std::uint8_t, 4> guest_guard{{0xE1, 0xD2, 0xC3, 0xB4}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        if (staged.write(0x1000, staged_code) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x1000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            guest.write(0x1000, guest_guard) != memory::MemoryResult::Ok ||
            address_space.map_page(0x81000000, 0x3000, read) !=
                memory::MemoryResult::Ok ||
            address_space.map_bat(0, 0x90000000, 0x20000, 0x20000, read) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const memory::AddressSpace::PageMapping hidden_by_bat{
            0x90001000, 0x1000, rx};
        const auto failed = xex::XexImageLoader::commit_staged_image_with_mappings(
            staged, guest, 0x1000, 0x1000,
            std::span<const memory::AddressSpace::PageMapping>(&hidden_by_bat, 1),
            address_space);
        std::array<std::uint8_t, 4> guest_after{};
        const auto bat_translation = address_space.translate(
            0x90001000, memory::Access::Read, guest);
        const auto bat_execute_denied = address_space.translate(
            0x90001000, memory::Access::Execute, guest);
        const auto prior_translation = address_space.translate(
            0x81000000, memory::Access::Read, guest);
        if (failed != memory::MemoryResult::PermissionDenied ||
            guest.read(0x1000, guest_after) != memory::MemoryResult::Ok ||
            guest_after != guest_guard ||
            bat_translation.result != memory::MemoryResult::Ok ||
            bat_translation.physical_address != 0x21000 ||
            bat_execute_denied.result != memory::MemoryResult::PermissionDenied ||
            prior_translation.result != memory::MemoryResult::Ok ||
            prior_translation.physical_address != 0x3000) {
            std::cerr << "XEX mapping shadowed by BAT changed guest state\\n";
            return EXIT_FAILURE;
        }
    }

    // Reject XEX virtual mappings whose physical page is outside guest RAM.
    // This preflight must happen before either image bytes or virtual mappings
    // are published, even when the image destination itself is valid.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x8000);
        memory::PhysicalMemory guest(0x8000);
        memory::AddressSpace address_space;
        const std::array<std::uint8_t, 4> staged_code{{0x38, 0x60, 0x00, 0x2A}};
        const std::array<std::uint8_t, 4> guest_guard{{0xD1, 0xC2, 0xB3, 0xA4}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        const memory::AddressSpace::PageMapping invalid_physical{
            0x85000000, 0x8000, rx};
        if (staged.write(0x2000, staged_code) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            guest.write(0x2000, guest_guard) != memory::MemoryResult::Ok ||
            address_space.map_page(0x81000000, 0x1000, read) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto write_before = guest.write_generation();
        const auto mapping_before = guest.mapping_generation();
        const auto failed = xex::XexImageLoader::commit_staged_image_with_mappings(
            staged, guest, 0x2000, 0x1000,
            std::span<const memory::AddressSpace::PageMapping>(&invalid_physical, 1),
            address_space);
        std::array<std::uint8_t, 4> guest_after{};
        const auto invalid_translation = address_space.translate(
            0x85000000, memory::Access::Read, guest);
        const auto existing_translation = address_space.translate(
            0x81000000, memory::Access::Read, guest);
        if (failed != memory::MemoryResult::OutOfRange ||
            guest.read(0x2000, guest_after) != memory::MemoryResult::Ok ||
            guest_after != guest_guard ||
            guest.write_generation() != write_before ||
            guest.mapping_generation() != mapping_before ||
            invalid_translation.result != memory::MemoryResult::Unmapped ||
            existing_translation.result != memory::MemoryResult::Ok ||
            existing_translation.physical_address != 0x1000) {
            std::cerr << "Out-of-range XEX physical mapping changed guest state\\n";
            return EXIT_FAILURE;
        }
    }

    // A cross-page image publication installs each staged physical page
    // permission and advances live-memory mutation generations only once.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x8000);
        memory::PhysicalMemory guest(0x8000);
        std::vector<std::uint8_t> image_bytes(0x1200);
        for (std::size_t i = 0; i < image_bytes.size(); ++i)
            image_bytes[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xFFU);
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto rx = read | static_cast<std::uint8_t>(memory::Access::Execute);
        const auto rw = read | static_cast<std::uint8_t>(memory::Access::Write);
        if (staged.write(0x2F00, image_bytes) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x3000, memory::PhysicalMemory::page_size, read) !=
                memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x4000, memory::PhysicalMemory::page_size, rw) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto write_generation_before = guest.write_generation();
        const auto mapping_generation_before = guest.mapping_generation();
        const auto published = xex::XexImageLoader::commit_staged_image(
            staged, guest, 0x2F00, static_cast<std::uint32_t>(image_bytes.size()));
        const auto guest_bytes = guest.raw_bytes().subspan(0x2F00, image_bytes.size());
        if (published != memory::MemoryResult::Ok ||
            !std::equal(guest_bytes.begin(), guest_bytes.end(), image_bytes.begin()) ||
            guest.page_permissions(0x2000) != rx ||
            guest.page_permissions(0x3000) != read ||
            guest.page_permissions(0x4000) != rw ||
            guest.write_generation() != write_generation_before + 1U ||
            guest.mapping_generation() != mapping_generation_before + 1U) {
            std::cerr << "Cross-page XEX publication did not atomically install bytes and permissions\\n";
            return EXIT_FAILURE;
        }
    }

    // Virtual and physical page permissions are independent gates: neither
    // layer may grant Execute when the other layer denies it.
    {
        using namespace onix360;
        memory::PhysicalMemory staged(0x8000);
        memory::PhysicalMemory guest(0x8000);
        memory::AddressSpace address_space;
        const std::array<std::uint8_t, 4> code_a{{0x38, 0x60, 0x00, 0x2A}};
        const std::array<std::uint8_t, 4> code_b{{0x38, 0x80, 0x00, 0x01}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        const auto write = static_cast<std::uint8_t>(memory::Access::Write);
        const auto execute = static_cast<std::uint8_t>(memory::Access::Execute);
        const auto rx = read | execute;
        const std::array<memory::AddressSpace::PageMapping, 2> mappings{{
            {0x84000000, 0x2000, read},
            {0x84001000, 0x3000, rx}
        }};
        if (staged.write(0x2000, code_a) != memory::MemoryResult::Ok ||
            staged.write(0x3000, code_b) != memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000, memory::PhysicalMemory::page_size, rx) !=
                memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x3000, memory::PhysicalMemory::page_size, read) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto committed = xex::XexImageLoader::commit_staged_image_with_mappings(
            staged, guest, 0x2000, 0x2000, mappings, address_space);
        std::uint32_t instruction = 0;
        const auto virtual_execute_denied = address_space.translate(
            0x84000000, memory::Access::Execute, guest);
        const auto physical_execute_denied = address_space.translate(
            0x84001000, memory::Access::Execute, guest);
        const auto virtual_read_allowed = address_space.translate(
            0x84000000, memory::Access::Read, guest);
        if (committed != memory::MemoryResult::Ok ||
            virtual_execute_denied.result != memory::MemoryResult::PermissionDenied ||
            physical_execute_denied.result != memory::MemoryResult::PermissionDenied ||
            virtual_read_allowed.result != memory::MemoryResult::Ok ||
            virtual_read_allowed.physical_address != 0x2000 ||
            guest.fetch_u32(0x2000, instruction) != memory::MemoryResult::Ok ||
            instruction != 0x3860002A ||
            guest.fetch_u32(0x3000, instruction) != memory::MemoryResult::PermissionDenied ||
            guest.check_access(0x2000, 4, memory::Access::Write) !=
                memory::MemoryResult::PermissionDenied)
        {
            std::cerr << "XEX virtual/physical permission layers were not enforced independently\\n";
            return EXIT_FAILURE;
        }
    }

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
    // Callers can lower the full-load budget for constrained hosts; the
    // policy is enforced before parsing or publishing any image data.
    {
        onix360::xex::FullXexImage limited_image{};
        onix360::xex::LoadDiagnostics limited_diagnostics{};
        const onix360::xex::LoadLimits constrained_budget{0x10000};
        const auto limited_result =
            onix360::xex::XexImageLoader::read_complete_bytes(
                bytes, limited_image, &limited_diagnostics, constrained_budget);
        const auto disk_limited_result =
            onix360::xex::XexImageLoader::read_complete_diagnostic(
                path, limited_image, limited_diagnostics, constrained_budget);
        if (disk_limited_result != onix360::xex::LoadError::InvalidFileSize ||
            limited_diagnostics.error != onix360::xex::LoadError::InvalidFileSize) {
            std::cerr << "Disk XEX reader ignored its configured memory budget\\n";
            return EXIT_FAILURE;
        }
        if (limited_result != onix360::xex::LoadError::InvalidFileSize ||
            limited_diagnostics.error != onix360::xex::LoadError::InvalidFileSize ||
            !limited_image.bytes.empty()) {
            std::cerr << "XEX per-load memory budget was not enforced\\n";
            return EXIT_FAILURE;
        }
    }
    const auto result = onix360::xex::XexImageLoader::inspect(path);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (!result || result.plan.entry_point != 0x82000000 ||
        result.plan.file_size != bytes.size()) {
        std::cerr << "XEX launch plan inspection failed\n";
        return EXIT_FAILURE;
    }
    // Metadata inspection reads only the bounded header window. A large
    // container must remain inspectable even when a full in-memory load would
    // exceed the loader's explicit allocation ceiling.
    {
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }
        std::error_code resize_error;
        const auto oversized_size =
            onix360::xex::XexImageLoader::kMaximumImageSize + 1U;
        std::filesystem::resize_file(path, oversized_size, resize_error);
        if (resize_error) {
            std::filesystem::remove(path, ec);
            std::cerr << "Could not create oversized sparse XEX inspection fixture\\n";
            return EXIT_FAILURE;
        }
        const auto large_result = onix360::xex::XexImageLoader::inspect(path);
        std::filesystem::remove(path, ec);
        if (!large_result || large_result.plan.file_size != oversized_size) {
            std::cerr << "Metadata inspection incorrectly applied the full-load size cap\\n";
            return EXIT_FAILURE;
        }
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

    // Allocation exhaustion during the transform stage must be converted
    // into a diagnostic error without publishing guest RAM or MMU changes.
    {
        using namespace onix360;
        memory::PhysicalMemory guest_ram(0x8000);
        memory::AddressSpace guest_address_space;
        const std::array<std::uint8_t, 4> guard{{0x91, 0x82, 0x73, 0x64}};
        const auto read = static_cast<std::uint8_t>(memory::Access::Read);
        if (guest_ram.write(0x1000, guard) != memory::MemoryResult::Ok ||
            guest_ram.set_page_permissions(0x1000, memory::PhysicalMemory::page_size, read) !=
                memory::MemoryResult::Ok ||
            guest_address_space.map_page(0x81000000, 0x2000, read) !=
                memory::MemoryResult::Ok)
            return EXIT_FAILURE;

        xex::FullXexImage image{};
        image.bytes = {0x7F};
        image.header.pe_data_offset = 0;
        image.header.entry_point = 0x82000000;
        image.security.image_size = 1;
        image.format.image_size = 1;
        image.format.encryption = xex::XexEncryption::None;
        image.format.compression = xex::XexCompression::Basic;

        const auto write_before = guest_ram.write_generation();
        const auto mapping_before = guest_ram.mapping_generation();
        const auto permissions_before = guest_ram.page_permissions(0x1000);
        xex::LoadDiagnostics allocation_diagnostics{};
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        const auto allocation_result = xex::XexImageLoader::load_validated(
            image, guest_ram, 0x3000, 0x82000000,
            crypto::XexKeySet::Retail, nullptr, &guest_address_space,
            &allocation_diagnostics);
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);

        std::array<std::uint8_t, 4> after{};
        const auto existing_mapping = guest_address_space.translate(
            0x81000000, memory::Access::Read, guest_ram);
        const auto unpublished_mapping = guest_address_space.translate(
            0x82000000, memory::Access::Read, guest_ram);
        if (allocation_result ||
            allocation_diagnostics.stage != xex::LoadStage::Transform ||
            allocation_diagnostics.error != xex::LoadError::ResourceExhausted ||
            guest_ram.read(0x1000, after) != memory::MemoryResult::Ok ||
            after != guard ||
            guest_ram.page_permissions(0x1000) != permissions_before ||
            guest_ram.write_generation() != write_before ||
            guest_ram.mapping_generation() != mapping_before ||
            existing_mapping.result != memory::MemoryResult::Ok ||
            existing_mapping.physical_address != 0x2000 ||
            unpublished_mapping.result != memory::MemoryResult::Unmapped) {
            std::cerr << "XEX transform allocation failure changed guest RAM or MMU state\\n";
            return EXIT_FAILURE;
        }
    }

    // Staged image publication must reject an undersized destination before
    // changing either its bytes or page permissions.
    {
        onix360::memory::PhysicalMemory staged(0x8000);
        onix360::memory::PhysicalMemory undersized_guest(0x4000);
        const std::array<std::uint8_t, 4> staged_bytes{{0xDE, 0xAD, 0xBE, 0xEF}};
        const std::array<std::uint8_t, 4> guest_guard{{0x12, 0x34, 0x56, 0x78}};
        if (staged.write(0x2000, staged_bytes) != onix360::memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000,
                onix360::memory::PhysicalMemory::page_size,
                static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                static_cast<std::uint8_t>(onix360::memory::Access::Execute)) !=
                    onix360::memory::MemoryResult::Ok ||
            undersized_guest.write(0x2000, guest_guard) !=
                onix360::memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto prior_permissions = undersized_guest.page_permissions(0x2000);
        const auto commit_result =
            onix360::xex::XexImageLoader::commit_staged_image(
                staged, undersized_guest, 0x2000, 0x3000);
        std::array<std::uint8_t, 4> guest_after{};
        if (commit_result != onix360::memory::MemoryResult::OutOfRange ||
            undersized_guest.read(0x2000, guest_after) !=
                onix360::memory::MemoryResult::Ok ||
            guest_after != guest_guard ||
            undersized_guest.page_permissions(0x2000) != prior_permissions) {
            std::cerr << "Out-of-range staged XEX commit modified guest state\\n";
            return EXIT_FAILURE;
        }
    }

    // A successful staged commit publishes both bytes and the staged page
    // permissions after its complete destination preflight.
    {
        onix360::memory::PhysicalMemory staged(0x8000);
        onix360::memory::PhysicalMemory guest(0x8000);
        const std::array<std::uint8_t, 4> staged_bytes{{0xCA, 0xFE, 0xBA, 0xBE}};
        if (staged.write(0x2000, staged_bytes) != onix360::memory::MemoryResult::Ok ||
            staged.set_page_permissions(0x2000,
                onix360::memory::PhysicalMemory::page_size,
                static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                static_cast<std::uint8_t>(onix360::memory::Access::Execute)) !=
                    onix360::memory::MemoryResult::Ok)
            return EXIT_FAILURE;
        const auto commit_result =
            onix360::xex::XexImageLoader::commit_staged_image(
                staged, guest, 0x2000, 0x1000);
        std::array<std::uint8_t, 4> guest_after{};
        if (commit_result != onix360::memory::MemoryResult::Ok ||
            guest.read(0x2000, guest_after) != onix360::memory::MemoryResult::Ok ||
            guest_after != staged_bytes ||
            guest.page_permissions(0x2000) != staged.page_permissions(0x2000)) {
            std::cerr << "Staged XEX commit failed to publish bytes and permissions\\n";
            return EXIT_FAILURE;
        }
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
    if (diagnostic_error != onix360::xex::LoadError::InvalidHeader ||
        diagnostics.error != onix360::xex::LoadError::InvalidHeader ||
        diagnostics.header_result != onix360::xex::ParseResult::MissingEntryPoint ||
        diagnostics.file_size != 24 ||
        untouched.bytes != std::vector<std::uint8_t>{0xA5, 0x5A}) {
        std::cerr << "XEX detailed diagnostic or failure atomicity failed\n";
        return EXIT_FAILURE;
    }

    // Fail the first allocation during file extraction. The API must report
    // ResourceExhausted and leave the caller's previously published image intact.
    diagnostics = {};
    allocation_failure_countdown.store(0, std::memory_order_relaxed);
    const auto allocation_error =
        onix360::xex::XexImageLoader::read_complete_diagnostic(
            diagnostic_path, untouched, diagnostics);
    allocation_failure_countdown.store(-1, std::memory_order_relaxed);
    std::filesystem::remove(diagnostic_path, ec);
    if (allocation_error != onix360::xex::LoadError::ResourceExhausted ||
        diagnostics.error != onix360::xex::LoadError::ResourceExhausted ||
        untouched.bytes != std::vector<std::uint8_t>{0xA5, 0x5A}) {
        std::cerr << "XEX extraction allocation failure changed caller output\\n";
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
    // A valid metadata envelope with one security page forces the first
    // parser-owned allocation in read_complete_bytes(). Exhaustion there
    // must not replace the caller's previously published FullXexImage.
    {
        std::vector<std::uint8_t> input(0x240, 0);
        input[0] = 'X'; input[1] = 'E'; input[2] = 'X'; input[3] = '2';
        put_be32(input, 8, 0x230);
        put_be32(input, 16, 0x40);
        put_be32(input, 20, 2);
        put_be32(input, 24, 0x00010100);
        put_be32(input, 28, 0x82000000);
        put_be32(input, 32, 0x000003FF);
        put_be32(input, 36, 0x220);

        // SecurityInfo: fixed header plus one valid 4 KiB page descriptor.
        put_be32(input, 0x40, 0x19C);
        put_be32(input, 0x44, 0x1000);
        put_be32(input, 0x40 + 0x180, 1);
        put_be32(input, 0x40 + 0x184, 0x11);

        // Uncompressed, unencrypted FileFormatInfo.
        put_be32(input, 0x220, 8);
        input[0x224] = 0; input[0x225] = 0;
        input[0x226] = 0; input[0x227] = 0;

        onix360::xex::FullXexImage prior_output{};
        prior_output.bytes = {0xA5, 0x5A};
        prior_output.header.entry_point = 0x81234567;
        onix360::xex::LoadDiagnostics bytes_diagnostics{};
        allocation_failure_countdown.store(0, std::memory_order_relaxed);
        const auto bytes_error =
            onix360::xex::XexImageLoader::read_complete_bytes(
                std::move(input), prior_output, &bytes_diagnostics);
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);

        if (bytes_error != onix360::xex::LoadError::ResourceExhausted ||
            bytes_diagnostics.error != onix360::xex::LoadError::ResourceExhausted ||
            prior_output.bytes != std::vector<std::uint8_t>{0xA5, 0x5A} ||
            prior_output.header.entry_point != 0x81234567) {
            std::cerr << "XEX byte-parser allocation failure changed caller output\\n";
            return EXIT_FAILURE;
        }
    }

    // Fail later in read_complete_bytes(): SecurityInfo's page vector is
    // allowed to allocate, then Basic FileFormatInfo's block table fails.
    // The caller's previously published image must still remain untouched.
    {
        std::vector<std::uint8_t> input(0x240, 0);
        input[0] = 'X'; input[1] = 'E'; input[2] = 'X'; input[3] = '2';
        put_be32(input, 8, 0x230);
        put_be32(input, 16, 0x40);
        put_be32(input, 20, 2);
        put_be32(input, 24, 0x00010100);
        put_be32(input, 28, 0x82000000);
        put_be32(input, 32, 0x000003FF);
        put_be32(input, 36, 0x220);

        put_be32(input, 0x40, 0x19C);
        put_be32(input, 0x44, 0x1000);
        put_be32(input, 0x40 + 0x180, 1);
        put_be32(input, 0x40 + 0x184, 0x11);

        put_be32(input, 0x220, 16);
        input[0x224] = 0; input[0x225] = 0;
        input[0x226] = 0; input[0x227] = 1;
        put_be32(input, 0x228, 1);
        put_be32(input, 0x22C, 0);

        onix360::xex::FullXexImage prior_output{};
        prior_output.bytes = {0xC3, 0x3C};
        prior_output.header.entry_point = 0x813579BD;
        onix360::xex::LoadDiagnostics bytes_diagnostics{};
        allocation_failure_countdown.store(1, std::memory_order_relaxed);
        const auto bytes_error =
            onix360::xex::XexImageLoader::read_complete_bytes(
                std::move(input), prior_output, &bytes_diagnostics);
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);

        if (bytes_error != onix360::xex::LoadError::ResourceExhausted ||
            bytes_diagnostics.error != onix360::xex::LoadError::ResourceExhausted ||
            prior_output.bytes != std::vector<std::uint8_t>{0xC3, 0x3C} ||
            prior_output.header.entry_point != 0x813579BD) {
            std::cerr << "Late XEX byte-parser allocation failure changed caller output\\n";
            return EXIT_FAILURE;
        }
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


    // Metadata-only inspection reads the XEX header directory without
    // allocating or reading the executable payload. Invalid/truncated
    // directories and caller file-size budgets are rejected before a plan
    // can be published.
    {
        const auto path = std::filesystem::temp_directory_path() /
            "onix360_xex_launch_plan_test.bin";
        std::vector<std::uint8_t> bytes(0x100, 0);
        bytes[0] = 'X'; bytes[1] = 'E'; bytes[2] = 'X'; bytes[3] = '2';
        put_be32(bytes, 8, 0x80);
        put_be32(bytes, 16, 0x40);
        put_be32(bytes, 20, 1);
        put_be32(bytes, 24, 0x00010100);
        put_be32(bytes, 28, 0x82001234);
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file) return EXIT_FAILURE;
            file.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
            if (!file) return EXIT_FAILURE;
        }

        const auto plan = onix360::xex::XexImageLoader::inspect_launch_plan(path);
        const auto limited = onix360::xex::XexImageLoader::inspect_launch_plan(
            path, onix360::xex::LoadLimits{0x80});
        auto malformed = bytes;
        put_be32(malformed, 20, 0xFFFFFFFFu);
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file) return EXIT_FAILURE;
            file.write(reinterpret_cast<const char*>(malformed.data()),
                       static_cast<std::streamsize>(malformed.size()));
            if (!file) return EXIT_FAILURE;
        }
        const auto invalid = onix360::xex::XexImageLoader::inspect_launch_plan(path);
        std::error_code remove_error;
        std::filesystem::remove(path, remove_error);
        if (!plan || plan.plan.entry_point != 0x82001234u ||
            plan.plan.file_size != bytes.size() ||
            plan.plan.source != path ||
            limited.error != onix360::xex::LoadError::InvalidFileSize ||
            invalid.error != onix360::xex::LoadError::InvalidHeader) {
            std::cerr << "Metadata-only XEX launch-plan inspection failed\\n";
            return EXIT_FAILURE;
        }
    }

    // A sparse file exercises offsets beyond 10 GiB without allocating
    // storage proportional to the file size.
    {
        const auto path = std::filesystem::temp_directory_path() /
            "onix360_sparse_xex_range_test.bin";
        constexpr std::uint64_t offset = 10ull * 1024ull * 1024ull * 1024ull + 37ull;
        const std::array<std::uint8_t, 4> expected{{0x58, 0x45, 0x58, 0x32}};
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file) return EXIT_FAILURE;
            file.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
            file.write(reinterpret_cast<const char*>(expected.data()),
                       static_cast<std::streamsize>(expected.size()));
            if (!file) return EXIT_FAILURE;
        }
        std::array<std::uint8_t, 4> actual{};
        const bool read_ok = onix360::xex::XexImageLoader::read_range(
            path, offset, actual);
        const bool rejected_past_end = !onix360::xex::XexImageLoader::read_range(
            path, offset + 2, actual);
        const auto file_size = offset + expected.size();
        const bool accepted_empty_at_eof =
            onix360::xex::XexImageLoader::read_range(
                path, file_size, std::span<std::uint8_t>{});
        const bool rejected_offset_overflow =
            !onix360::xex::XexImageLoader::read_range(
                path, (std::numeric_limits<std::uint64_t>::max)(), actual);
        std::error_code remove_error;
        std::filesystem::remove(path, remove_error);
        if (!read_ok || actual != expected || !rejected_past_end ||
            !accepted_empty_at_eof || !rejected_offset_overflow) {
            std::cerr << "64-bit sparse XEX range read failed\\n";
            return EXIT_FAILURE;
        }
    }

    return EXIT_SUCCESS;
}
