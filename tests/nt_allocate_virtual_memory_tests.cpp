#include "onix360/kernel/kernel_runtime.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {
void put_be32(onix360::memory::PhysicalMemory& ram, std::uint64_t address,
              std::uint32_t value) {
    const std::array<std::uint8_t,4> bytes{
        static_cast<std::uint8_t>(value >> 24U),
        static_cast<std::uint8_t>(value >> 16U),
        static_cast<std::uint8_t>(value >> 8U),
        static_cast<std::uint8_t>(value)};
    (void)ram.write(address, bytes);
}
std::uint32_t get_be32(onix360::memory::PhysicalMemory& ram, std::uint64_t address) {
    std::array<std::uint8_t,4> bytes{};
    if (ram.read(address, bytes) != onix360::memory::MemoryResult::Ok) return 0xFFFFFFFFU;
    return (static_cast<std::uint32_t>(bytes[0]) << 24U) |
           (static_cast<std::uint32_t>(bytes[1]) << 16U) |
           (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
}
}

int main() {
    using namespace onix360;
    int failures = 0;
    const auto check = [&](bool ok, const char* message) {
        if (!ok) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
    };
    memory::PhysicalMemory ram(0x50000);
    memory::AddressSpace address_space;
    kernel::KernelHeap heap(ram, 0x10000, 0x40000);
    kernel::KernelRuntime runtime;
    check(heap.valid(), "creates bounded virtual-memory backing heap");
    check(address_space.map_page(0x20000, 0x3000, 7U) == memory::MemoryResult::Ok,
          "maps guest thread exit thunk");
    check(address_space.map_page(0x21000, 0x8000, 3U) == memory::MemoryResult::Ok,
          "maps guest in/out parameter page");
    check(runtime.register_kernel_thread_exports(heap, 20, 21, 0x4000,
              0x20000, ram, address_space),
          "initializes guest memory context through kernel thread exports");
    check(runtime.register_nt_allocate_virtual_memory_export(
              22, 0x5000, heap, ram, address_space),
          "registers source-verified NtAllocateVirtualMemory export");
    check(runtime.register_nt_free_virtual_memory_export(
              28, 0x7000, ram, address_space),
          "registers source-verified NtFreeVirtualMemory export");
    check(runtime.register_nt_protect_virtual_memory_export(
              29, 0x9000, ram, address_space),
          "registers source-verified NtProtectVirtualMemory export");
    check(runtime.register_ke_get_current_process_type_export(
              23, 0x6000, ram),
          "registers source-verified KeGetCurrentProcessType export");
    check(runtime.register_critical_section_exports(24, 0xA000, ram),
          "registers four source-verified RTL critical section exports");
    cpu::XenonThreadState init_cs{};
    init_cs.gpr[0] = 25; init_cs.gpr[3] = 0x21020U;
    check(runtime.dispatch(init_cs) && get_be32(ram, 0x8020) == 0x01000000U &&
          get_be32(ram, 0x8030) == 0xFFFFFFFFU &&
          get_be32(ram, 0x8034) == 0U && get_be32(ram, 0x8038) == 0U,
          "initializes Xbox RTL critical section fields");
    cpu::XenonThreadState init_spin{};
    init_spin.gpr[0] = 26; init_spin.gpr[3] = 0x21020U; init_spin.gpr[4] = 10000U;
    check(runtime.dispatch(init_spin) && init_spin.gpr[3] == 0U &&
          ((get_be32(ram, 0x8020) >> 16U) & 0xFFU) == 40U,
          "initializes critical section spin count rounded to 256 intervals");
    cpu::XenonThreadState enter_cs{};
    enter_cs.gpr[0] = 24; enter_cs.gpr[3] = 0x21020U;
    check(runtime.dispatch(enter_cs) && get_be32(ram, 0x8030) == 0U &&
          get_be32(ram, 0x8034) == 1U && get_be32(ram, 0x8038) == 1U,
          "acquires an uncontended critical section");
    check(runtime.dispatch(enter_cs) && get_be32(ram, 0x8030) == 1U &&
          get_be32(ram, 0x8034) == 2U,
          "supports recursive critical section acquisition");
    cpu::XenonThreadState leave_cs{};
    leave_cs.gpr[0] = 27; leave_cs.gpr[3] = 0x21020U;
    check(runtime.dispatch(leave_cs) && get_be32(ram, 0x8030) == 0U &&
          get_be32(ram, 0x8034) == 1U && get_be32(ram, 0x8038) == 1U,
          "releases one recursion level without unlocking");
    check(runtime.dispatch(leave_cs) && get_be32(ram, 0x8030) == 0xFFFFFFFFU &&
          get_be32(ram, 0x8034) == 0U && get_be32(ram, 0x8038) == 0U,
          "releases final critical section ownership");

    cpu::XenonThreadState process_type{};
    process_type.gpr[0] = 23;
    check(runtime.dispatch(process_type) && process_type.gpr[3] == 1U,
          "returns X_PROCTYPE_USER for a retail game process");
    const auto prepare_allocate_call = [](cpu::XenonThreadState& state,
            std::uint32_t base_pointer, std::uint32_t size_pointer,
            std::uint32_t allocation, std::uint32_t protection) {
        // Retail NtAllocateVirtualMemory ABI: ProcessHandle, BaseAddress*,
        // ZeroBits, RegionSize*, AllocationType, Protect.
        state.gpr[3] = 0xFFFFFFFFU;
        state.gpr[4] = base_pointer;
        state.gpr[5] = 0U;
        state.gpr[6] = size_pointer;
        state.gpr[7] = allocation;
        state.gpr[8] = protection;
    };
    put_be32(ram, 0x8000, 0U);
    put_be32(ram, 0x8004, 0x3000U);
    cpu::XenonThreadState guest{};
    guest.gpr[0] = 22;
    prepare_allocate_call(guest, 0x21000U, 0x21004U, 0x00023000U, 0x04U);
    check(runtime.dispatch(guest) && guest.gpr[3] == 0U,
          "allocates and commits guest virtual memory successfully");
    const auto base = get_be32(ram, 0x8000);
    check(base == 0x70000000U && get_be32(ram, 0x8004) == 0x3000U,
          "writes aligned base and rounded size back to guest pointers");
    const auto translated = address_space.translate_range(
        base, 0x3000, memory::Access::Write, ram);
    check(translated.result == memory::MemoryResult::Ok,
          "new guest virtual range translates to heap-backed physical pages");
    std::array<std::uint8_t,4> zeroes{1,1,1,1};
    check(translated.result == memory::MemoryResult::Ok &&
          ram.read(translated.physical_address, zeroes) == memory::MemoryResult::Ok &&
          zeroes == std::array<std::uint8_t,4>{0,0,0,0},
          "new committed allocation is zero initialized");
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    put_be32(ram, 0x8008, 0U);
    cpu::XenonThreadState protect_readonly{};
    protect_readonly.gpr[0] = 29; protect_readonly.gpr[3] = 0x21000U;
    protect_readonly.gpr[4] = 0x21004U; protect_readonly.gpr[5] = 0x02U;
    protect_readonly.gpr[6] = 0x21008U; protect_readonly.gpr[7] = 0U;
    check(runtime.dispatch(protect_readonly) && protect_readonly.gpr[3] == 0U &&
          get_be32(ram, 0x8000) == base + 0x1000U &&
          get_be32(ram, 0x8004) == 0x1000U && get_be32(ram, 0x8008) == 0x04U &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::PermissionDenied &&
          address_space.translate_range(base, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::Ok,
          "NtProtectVirtualMemory makes only the requested page read-only and reports old protection");
    // Invalid output aliases and unaligned pointers must be rejected
    // before any page permission is changed.
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState aliased_protect{};
    aliased_protect.gpr[0] = 29; aliased_protect.gpr[3] = 0x21000U;
    aliased_protect.gpr[4] = 0x21000U; aliased_protect.gpr[5] = 0x02U;
    aliased_protect.gpr[6] = 0x21008U;
    check(runtime.dispatch(aliased_protect) && aliased_protect.gpr[3] == 0xC000000DU &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::PermissionDenied,
          "NtProtectVirtualMemory rejects aliased in/out pointers without changing permissions");
    cpu::XenonThreadState unaligned_protect{};
    unaligned_protect.gpr[0] = 29; unaligned_protect.gpr[3] = 0x21001U;
    unaligned_protect.gpr[4] = 0x21004U; unaligned_protect.gpr[5] = 0x02U;
    unaligned_protect.gpr[6] = 0x21008U;
    check(runtime.dispatch(unaligned_protect) && unaligned_protect.gpr[3] == 0xC000000DU &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::PermissionDenied,
          "NtProtectVirtualMemory rejects unaligned output pointers before mutation");
    // NtQueryVirtualMemory reports the page-level protection run after the
    // preceding read-only transition, using the retail 7-ULONG structure.
    check(runtime.register_nt_query_virtual_memory_export(
              30, 0xB000U, ram, address_space),
          "registers source-verified NtQueryVirtualMemory export");
    cpu::XenonThreadState query_readonly{};
    query_readonly.gpr[0] = 30; query_readonly.gpr[3] = base + 0x1000U;
    query_readonly.gpr[4] = 0x21020U;
    check(runtime.dispatch(query_readonly) && query_readonly.gpr[3] == 0U &&
          get_be32(ram, 0x8020U) == base + 0x1000U &&
          get_be32(ram, 0x8024U) == base &&
          get_be32(ram, 0x8028U) == 0x04U &&
          get_be32(ram, 0x802CU) == 0x1000U &&
          get_be32(ram, 0x8030U) == 0x1000U &&
          get_be32(ram, 0x8034U) == 0x02U &&
          get_be32(ram, 0x8038U) == 0x00020000U,
          "reports the queried read-only page and original allocation protection");
    cpu::XenonThreadState query_invalid{};
    query_invalid.gpr[0] = 30; query_invalid.gpr[3] = 0x12345000U;
    query_invalid.gpr[4] = 0x21020U;
    check(runtime.dispatch(query_invalid) && query_invalid.gpr[3] == 0xC000000DU,
          "rejects query addresses outside tracked guest allocations");

    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState protect_execute{};
    protect_execute.gpr[0] = 29; protect_execute.gpr[3] = 0x21000U;
    protect_execute.gpr[4] = 0x21004U; protect_execute.gpr[5] = 0x20U;
    protect_execute.gpr[6] = 0x21008U; protect_execute.gpr[7] = 0U;
    check(runtime.dispatch(protect_execute) && protect_execute.gpr[3] == 0U &&
          get_be32(ram, 0x8008) == 0x02U &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Execute, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::PermissionDenied,
          "NtProtectVirtualMemory installs PAGE_EXECUTE_READ and enforces all access modes");
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState protect_execute_only{};
    protect_execute_only.gpr[0] = 29; protect_execute_only.gpr[3] = 0x21000U;
    protect_execute_only.gpr[4] = 0x21004U; protect_execute_only.gpr[5] = 0x10U;
    protect_execute_only.gpr[6] = 0x21008U; protect_execute_only.gpr[7] = 0U;
    check(runtime.dispatch(protect_execute_only) && protect_execute_only.gpr[3] == 0U &&
          get_be32(ram, 0x8008) == 0x20U &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Execute, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::PermissionDenied &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::PermissionDenied,
          "NtProtectVirtualMemory supports execute-only pages without read or write access");
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState protect_execute_readwrite{};
    protect_execute_readwrite.gpr[0] = 29; protect_execute_readwrite.gpr[3] = 0x21000U;
    protect_execute_readwrite.gpr[4] = 0x21004U; protect_execute_readwrite.gpr[5] = 0x40U;
    protect_execute_readwrite.gpr[6] = 0x21008U; protect_execute_readwrite.gpr[7] = 0U;
    check(runtime.dispatch(protect_execute_readwrite) && protect_execute_readwrite.gpr[3] == 0U &&
          get_be32(ram, 0x8008) == 0x10U &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Execute, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::Ok,
          "NtProtectVirtualMemory supports PAGE_EXECUTE_READWRITE and reports execute-only previous mode");
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState query_executable{};
    query_executable.gpr[0] = 30; query_executable.gpr[3] = base + 0x1000U;
    query_executable.gpr[4] = 0x21020U;
    check(runtime.dispatch(query_executable) && query_executable.gpr[3] == 0U &&
          get_be32(ram, 0x8028U) == 0x04U && get_be32(ram, 0x8034U) == 0x40U,
          "NtQueryVirtualMemory preserves original allocation protection and reports current PAGE_EXECUTE_READWRITE protection");
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState protect_restore{};
    protect_restore.gpr[0] = 29; protect_restore.gpr[3] = 0x21000U;
    protect_restore.gpr[4] = 0x21004U; protect_restore.gpr[5] = 0x04U;
    protect_restore.gpr[6] = 0x21008U; protect_restore.gpr[7] = 0U;
    check(runtime.dispatch(protect_restore) && protect_restore.gpr[3] == 0U &&
          get_be32(ram, 0x8008) == 0x40U &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::Ok,
          "NtProtectVirtualMemory restores read-write access and returns prior PAGE_EXECUTE_READWRITE protection");
    // Seed committed neighbors, then recommit the entire mixed range. The
    // already committed pages must keep their contents while the decommitted
    // middle page is restored and zero-initialized.
    const std::array<std::uint8_t,4> first_sentinel{0x11,0x22,0x33,0x44};
    const std::array<std::uint8_t,4> last_sentinel{0xAA,0xBB,0xCC,0xDD};
    const auto first_mapping = address_space.translate_range(
        base, first_sentinel.size(), memory::Access::Write, ram);
    const auto last_mapping = address_space.translate_range(
        base + 0x2000U, last_sentinel.size(), memory::Access::Write, ram);
    check(first_mapping.result == memory::MemoryResult::Ok &&
          last_mapping.result == memory::MemoryResult::Ok &&
          ram.write(first_mapping.physical_address, first_sentinel) == memory::MemoryResult::Ok &&
          ram.write(last_mapping.physical_address, last_sentinel) == memory::MemoryResult::Ok,
          "seeds committed pages around the decommitted range");
    put_be32(ram, 0x8000, base);
    put_be32(ram, 0x8004, 0x3000U);
    cpu::XenonThreadState recommit{};
    recommit.gpr[0] = 22;
    prepare_allocate_call(recommit, 0x21000U, 0x21004U, 0x1000U, 0x04U);
    check(runtime.dispatch(recommit) && recommit.gpr[3] == 0U &&
          get_be32(ram, 0x8000) == base &&
          get_be32(ram, 0x8004) == 0x3000U &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Write, ram).result ==
              memory::MemoryResult::Ok,
          "MEM_COMMIT restores only missing pages inside a mixed committed reservation");
    std::array<std::uint8_t,4> recommitted_zeroes{1,1,1,1};
    std::array<std::uint8_t,4> preserved_first{};
    std::array<std::uint8_t,4> preserved_last{};
    const auto recommitted_mapping = address_space.translate_range(
        base + 0x1000U, recommitted_zeroes.size(), memory::Access::Read, ram);
    const auto first_after = address_space.translate_range(
        base, preserved_first.size(), memory::Access::Read, ram);
    const auto last_after = address_space.translate_range(
        base + 0x2000U, preserved_last.size(), memory::Access::Read, ram);
    check(recommitted_mapping.result == memory::MemoryResult::Ok &&
          ram.read(recommitted_mapping.physical_address, recommitted_zeroes) ==
              memory::MemoryResult::Ok &&
          recommitted_zeroes == std::array<std::uint8_t,4>{0,0,0,0} &&
          first_after.result == memory::MemoryResult::Ok &&
          ram.read(first_after.physical_address, preserved_first) == memory::MemoryResult::Ok &&
          preserved_first == first_sentinel &&
          last_after.result == memory::MemoryResult::Ok &&
          ram.read(last_after.physical_address, preserved_last) == memory::MemoryResult::Ok &&
          preserved_last == last_sentinel,
          "MEM_COMMIT zeroes recommitted pages without clearing existing committed neighbors");
    put_be32(ram, 0x8000, base);
    put_be32(ram, 0x8004, 0x3000U);
    const auto allocation_count = heap.allocation_count();
    cpu::XenonThreadState invalid{};
    invalid.gpr[0] = 22;
    prepare_allocate_call(invalid, 0x21000U, 0x21004U, 0x00023000U, 1U);
    check(runtime.dispatch(invalid) && invalid.gpr[3] == 0xC0000022U &&
          heap.allocation_count() == allocation_count,
          "rejects unsupported PAGE_NOACCESS protection without leaking pages");
    cpu::XenonThreadState overlap{};
    overlap.gpr[0] = 22;
    prepare_allocate_call(overlap, 0x21000U, 0x21004U, 0x00023000U, 0x04U);
    check(runtime.dispatch(overlap) && overlap.gpr[3] == 0xC0000022U &&
          heap.allocation_count() == allocation_count,
          "rejects overlapping fixed-address allocation");
    // Decommit one page without releasing the backing reservation. The
    // neighboring committed pages remain mapped and the decommitted page
    // becomes inaccessible while its physical allocation stays owned.
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState decommit{};
    decommit.gpr[0] = 28; decommit.gpr[3] = 0x21000U;
    decommit.gpr[4] = 0x21004U; decommit.gpr[5] = 0x4000U;
    decommit.gpr[6] = 0U;
    check(runtime.dispatch(decommit) && decommit.gpr[3] == 0U &&
          get_be32(ram, 0x8000) == base + 0x1000U &&
          get_be32(ram, 0x8004) == 0x1000U &&
          heap.allocation_count() == allocation_count &&
          address_space.translate_range(base, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Ok &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Unmapped &&
          address_space.translate_range(base + 0x2000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Ok,
          "MEM_DECOMMIT unmaps only requested page and retains the reservation");

    cpu::XenonThreadState query_decommitted{};
    query_decommitted.gpr[0] = 30; query_decommitted.gpr[3] = base + 0x1000U;
    query_decommitted.gpr[4] = 0x21020U;
    check(runtime.dispatch(query_decommitted) && query_decommitted.gpr[3] == 0U &&
          get_be32(ram, 0x8020U) == base + 0x1000U &&
          get_be32(ram, 0x8024U) == base &&
          get_be32(ram, 0x8028U) == 0x04U &&
          get_be32(ram, 0x802CU) == 0x1000U &&
          get_be32(ram, 0x8030U) == 0x2000U &&
          get_be32(ram, 0x8034U) == 0U &&
          get_be32(ram, 0x8038U) == 0x00020000U,
          "NtQueryVirtualMemory reports decommitted pages as reserved within their allocation");

    cpu::XenonThreadState query_wide_address{};
    query_wide_address.gpr[0] = 30;
    query_wide_address.gpr[3] = 0x100000000ULL + base;
    query_wide_address.gpr[4] = 0x21020U;
    check(runtime.dispatch(query_wide_address) && query_wide_address.gpr[3] == 0xC000000DU,
          "NtQueryVirtualMemory rejects guest addresses wider than the 32-bit ABI");
    put_be32(ram, 0x8000, base + 0x1000U);
    put_be32(ram, 0x8004, 0x1000U);
    cpu::XenonThreadState double_decommit{};
    double_decommit.gpr[0] = 28; double_decommit.gpr[3] = 0x21000U;
    double_decommit.gpr[4] = 0x21004U; double_decommit.gpr[5] = 0x4000U;
    check(runtime.dispatch(double_decommit) && double_decommit.gpr[3] == 0xC000000DU &&
          heap.allocation_count() == allocation_count &&
          address_space.translate_range(base + 0x1000U, 4, memory::Access::Read, ram).result ==
              memory::MemoryResult::Unmapped,
          "rejects repeated MEM_DECOMMIT without changing reservation ownership");
    // MEM_RELEASE requires the reservation base, not the last
    // decommitted subrange returned through BaseAddress.
    put_be32(ram, 0x8000, base);
    put_be32(ram, 0x8004, 0U);
    cpu::XenonThreadState release{};
    release.gpr[0] = 28; release.gpr[3] = 0x21000U;
    release.gpr[4] = 0x21004U; release.gpr[5] = 0x8000U; release.gpr[6] = 0U;
    check(runtime.dispatch(release) && release.gpr[3] == 0U &&
          get_be32(ram, 0x8000) == base && get_be32(ram, 0x8004) == 0x3000U &&
          heap.allocation_count() + 1U == allocation_count &&
          address_space.translate_range(base, 4, memory::Access::Read, ram).result !=
              memory::MemoryResult::Ok,
          "NtFreeVirtualMemory releases the tracked region, unmaps it and returns size");
    put_be32(ram, 0x8004, 0U);
    cpu::XenonThreadState double_release{};
    double_release.gpr[0] = 28; double_release.gpr[3] = 0x21000U;
    double_release.gpr[4] = 0x21004U; double_release.gpr[5] = 0x8000U;
    check(runtime.dispatch(double_release) && double_release.gpr[3] == 0xC000000DU &&
          heap.allocation_count() + 1U == allocation_count,
          "rejects double release without corrupting the heap");
    put_be32(ram, 0x8000, 0U);
    put_be32(ram, 0x8004, 0x10000U);
    cpu::XenonThreadState large_pages{};
    large_pages.gpr[0] = 22;
    prepare_allocate_call(large_pages, 0x21000U, 0x21004U, 0x20003000U, 0x04U);
    check(runtime.dispatch(large_pages) && large_pages.gpr[3] == 0U &&
          get_be32(ram, 0x8000) == 0x70000000U &&
          get_be32(ram, 0x8004) == 0x10000U,
          "accepts 64 KiB X_MEM_LARGE_PAGES allocation and preserves page alignment");
    check(heap.validate(), "preserves kernel heap partition integrity");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
