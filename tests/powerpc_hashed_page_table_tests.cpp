#include "onix360/memory/powerpc_hashed_page_table.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
using namespace onix360::memory;
int main() {
    PhysicalMemory ram(1U << 20U);
    PowerPcHashedPageTable table;
    int failures = 0;
    auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };
    check(table.configure(0x10000, 1024, ram) == MemoryResult::Ok,
          "configures aligned power-of-two HTAB");
    constexpr std::uint32_t vsid = 0x123456U;
    constexpr std::uint64_t ea = 0x12345ABCULL;
    check(table.insert(vsid, ea, 0x8000, 2, ram) == MemoryResult::Ok,
          "inserts primary PTE");
    auto hit = table.lookup(vsid, ea, ram);
    check(hit.result == MemoryResult::Ok && hit.physical_address == 0x8ABC &&
          hit.pp == 2 && !hit.secondary,
          "walks primary PTE and preserves page offset and PP");
    check(table.lookup(vsid + 1U, ea, ram).result == MemoryResult::Unmapped,
          "rejects PTE with mismatched VSID");
    const auto walk_cost = table.lookup_counters();
    check(walk_cost.lookups == 2U && walk_cost.groups_scanned == 3U &&
          walk_cost.pte_slots_examined == 17U &&
          walk_cost.pte_words_read == 34U,
          "counts primary hit and full primary/secondary miss work");
    table.reset_lookup_counters();
    check(table.lookup_counters().lookups == 0U &&
          table.lookup_counters().pte_words_read == 0U,
          "resets HTAB lookup counters");
    check(table.mark_access(hit, Access::Read, ram) == MemoryResult::Ok,
          "marks a read reference in PTE1");
    std::array<std::uint8_t,4> pte1_bytes{};
    check(ram.read(hit.pte_address + 4U, pte1_bytes) == MemoryResult::Ok &&
          (pte1_bytes[2] & 0x08U) != 0U &&
          (pte1_bytes[2] & 0x04U) == 0U,
          "read sets R but leaves C clear");
    check(table.mark_access(hit, Access::Write, ram) == MemoryResult::Ok,
          "marks a write change in PTE1");
    check(ram.read(hit.pte_address + 4U, pte1_bytes) == MemoryResult::Ok &&
          (pte1_bytes[2] & 0x0CU) == 0x0CU,
          "write preserves R and sets C");
    PowerPcHashedPageTable sdr1_table;
    check(sdr1_table.configure_from_sdr1(0x00010000U, ram) == MemoryResult::Ok &&
          sdr1_table.group_count() == 1024,
          "decodes SDR1 origin and minimum HTAB size");
    check(sdr1_table.configure_from_sdr1(0x00010005U, ram) ==
              MemoryResult::AlignmentFault,
          "rejects non-contiguous SDR1 HTAB mask");
    check(sdr1_table.configure_from_sdr1(0x00018000U, ram) ==
              MemoryResult::AlignmentFault,
          "rejects nonzero reserved SDR1 bits");
    check(table.insert(vsid, ea + 1U, 0x9001, 2, ram) == MemoryResult::AlignmentFault,
          "rejects unaligned physical page");

    const auto hash = PowerPcHashedPageTable::page_hash(vsid, ea);
    const auto primary_group = 0x10000U +
        (hash & 1023U) * PowerPcHashedPageTable::entries_per_group *
        PowerPcHashedPageTable::pte_size;
    for (std::size_t i = 0; i < 8; ++i) {
        const std::uint32_t valid = 0x80000000U | static_cast<std::uint32_t>(i + 1U);
        const std::array<std::uint8_t,4> bytes{
            std::uint8_t(valid >> 24U), std::uint8_t(valid >> 16U),
            std::uint8_t(valid >> 8U), std::uint8_t(valid)};
        check(ram.write(primary_group + i * 8U, bytes) == MemoryResult::Ok,
              "fills primary PTEG for secondary lookup test");
    }
    constexpr std::uint64_t secondary_ea = 0x23456DEFULL;
    const auto secondary_hash = PowerPcHashedPageTable::page_hash(vsid, secondary_ea);
    const auto secondary_primary_group = 0x10000U +
        (secondary_hash & 1023U) * PowerPcHashedPageTable::entries_per_group *
        PowerPcHashedPageTable::pte_size;
    for (std::size_t i = 0; i < 8; ++i) {
        const std::uint32_t valid = 0x80000000U | static_cast<std::uint32_t>(i + 1U);
        const std::array<std::uint8_t,4> bytes{
            std::uint8_t(valid >> 24U), std::uint8_t(valid >> 16U),
            std::uint8_t(valid >> 8U), std::uint8_t(valid)};
        check(ram.write(secondary_primary_group + i * 8U, bytes) == MemoryResult::Ok,
              "fills primary group for secondary insertion");
    }
    check(table.insert(vsid, secondary_ea, 0xA000, 1, ram) == MemoryResult::Ok,
          "inserts PTE in secondary group when primary is full");
    auto secondary = table.lookup(vsid, secondary_ea, ram);
    check(secondary.result == MemoryResult::Ok &&
          secondary.physical_address == 0xADEF &&
          secondary.secondary && secondary.pp == 1,
          "walks secondary PTEG and reports secondary match");
    check(table.configure(0x1001, 1024, ram) == MemoryResult::AlignmentFault,
          "rejects unaligned HTAB base");
    check(table.configure(0x10000, 1025, ram) == MemoryResult::AlignmentFault,
          "rejects non-power-of-two PTEG count");
    check(table.configure(0x100000, 1024, ram) == MemoryResult::OutOfRange,
          "rejects HTAB outside physical RAM");
    check(table.configure(0x10000, 1024, ram) == MemoryResult::Ok,
          "restores HTAB configuration for access-slot validation");
    auto forged_slot = hit;
    forged_slot.pte_address = 0x10000U + 1U;
    check(table.mark_access(forged_slot, Access::Write, ram) ==
              MemoryResult::Unmapped,
          "rejects unaligned forged PTE slot");
    forged_slot = hit;
    forged_slot.pte_address = 0x20000U;
    check(table.mark_access(forged_slot, Access::Write, ram) ==
              MemoryResult::Unmapped,
          "rejects PTE slot at the end of the configured HTAB");
    forged_slot = hit;
    forged_slot.pte_address = 0x0FFF8U;
    check(table.mark_access(forged_slot, Access::Write, ram) ==
              MemoryResult::Unmapped,
          "rejects PTE slot before the configured HTAB");
    // The original PTEG was deliberately overwritten above to force a
    // secondary-hash insertion. Use a fresh, untouched PTEG for the positive
    // R/C-bit update case instead of reusing the stale lookup result.
    constexpr std::uint64_t fresh_ea = 0x34567000ULL;
    std::uint32_t fresh_vsid = 0x654321U;
    const auto primary_group_index = hash & 1023U;
    const auto secondary_group_index = secondary_hash & 1023U;
    while ((PowerPcHashedPageTable::page_hash(fresh_vsid, fresh_ea) & 1023U) ==
               primary_group_index ||
           (PowerPcHashedPageTable::page_hash(fresh_vsid, fresh_ea) & 1023U) ==
               secondary_group_index) {
        fresh_vsid = (fresh_vsid + 1U) & PowerPcHashedPageTable::vsid_mask;
    }
    check(table.insert(fresh_vsid, fresh_ea, 0xB000U, 2U, ram) == MemoryResult::Ok,
          "inserts fresh PTE in untouched group for positive access-slot test");
    const auto fresh_hit = table.lookup(fresh_vsid, fresh_ea, ram);
    check(fresh_hit.result == MemoryResult::Ok &&
          table.mark_access(fresh_hit, Access::Read, ram) == MemoryResult::Ok,
          "accepts aligned PTE slot inside configured HTAB");
    // Simulate a privileged guest page-table update through the tracked
    // backing-store API; a fresh walk must observe the new PTE1 RPN.
    const std::array<std::uint8_t,4> rewritten_pte1{
        0x00U, 0x00U, 0xC0U, 0x02U};
    check(ram.write_backing(fresh_hit.pte_address + 4U, rewritten_pte1) ==
              MemoryResult::Ok,
          "rewrite guest PTE1 through tracked backing-store API");
    const auto rewritten_hit = table.lookup(fresh_vsid, fresh_ea, ram);
    check(rewritten_hit.result == MemoryResult::Ok &&
          rewritten_hit.physical_address == 0xC000U &&
          rewritten_hit.pp == 2U,
          "fresh HTAB walk observes direct guest PTE1 RPN and preserves PP");

    PhysicalMemory fault_ram(1U << 20U);
    PowerPcHashedPageTable fault_table;
    check(fault_table.configure(0x10000U, 1024U, fault_ram) == MemoryResult::Ok,
          "configures HTAB for failed-read telemetry");
    check(fault_ram.set_page_permissions(0x10000U, 65536U, 0U) == MemoryResult::Ok,
          "protects HTAB page to force first PTE read failure");
    check(fault_table.lookup(vsid, ea, fault_ram).result == MemoryResult::OutOfRange,
          "reports failed PTE read");
    const auto failed_walk_cost = fault_table.lookup_counters();
    check(failed_walk_cost.lookups == 1U &&
          failed_walk_cost.groups_scanned == 1U &&
          failed_walk_cost.pte_slots_examined == 1U &&
          failed_walk_cost.pte_words_read == 1U,
          "counts only the first PTE word when its read fails");

    // mark_access must not partially set R/C when the PTE can be read but
    // the guest HTAB backing page rejects the subsequent PTE1 write.
    PhysicalMemory rc_fault_ram(1U << 20U);
    PowerPcHashedPageTable rc_fault_table;
    check(rc_fault_table.configure(0x10000U, 1024U, rc_fault_ram) ==
              MemoryResult::Ok &&
          rc_fault_table.insert(vsid, ea, 0xD000U, 2U, rc_fault_ram) ==
              MemoryResult::Ok,
          "creates writable PTE before forcing R/C update failure");
    const auto rc_fault_hit = rc_fault_table.lookup(vsid, ea, rc_fault_ram);
    std::array<std::uint8_t, 4> rc_before{}, rc_after{};
    check(rc_fault_hit.result == MemoryResult::Ok &&
          rc_fault_ram.read(rc_fault_hit.pte_address + 4U, rc_before) ==
              MemoryResult::Ok,
          "captures PTE1 before R/C update failure");
    check(rc_fault_ram.set_page_permissions(0x10000U, 0x10000U, 1U) ==
              MemoryResult::Ok,
          "makes HTAB backing storage readable but not writable");
    check(rc_fault_table.mark_access(rc_fault_hit, Access::Write, rc_fault_ram) ==
              MemoryResult::PermissionDenied,
          "reports PTE1 write denial while updating R/C bits");
    check(rc_fault_ram.read(rc_fault_hit.pte_address + 4U, rc_after) ==
              MemoryResult::Ok && rc_after == rc_before &&
          (rc_after[2] & 0x0CU) == 0U,
          "failed R/C update leaves PTE1 and both R/C bits unchanged");


    // Exercise exact-end HTAB placement, SDR1 size growth, and overlap
    // arithmetic at the physical-memory boundary.
    {
        PhysicalMemory boundary_ram(1U << 20U);
        PowerPcHashedPageTable boundary_table;
        constexpr std::uint32_t boundary_vsid = 0x234567U;
        constexpr std::uint64_t boundary_ea = 0x1234U;
        constexpr std::uint32_t boundary_frame = 0x30000U;
        check(boundary_table.configure(0xF0000U, 1024U, boundary_ram) ==
                  MemoryResult::Ok,
              "accepts minimum HTAB ending exactly at physical RAM boundary");
        check(boundary_table.insert(boundary_vsid, boundary_ea, boundary_frame,
                                    2U, boundary_ram) == MemoryResult::Ok,
              "inserts mapping into HTAB at final aligned physical region");
        const auto boundary_hit =
            boundary_table.lookup(boundary_vsid, boundary_ea, boundary_ram);
        check(boundary_hit.result == MemoryResult::Ok &&
              boundary_hit.pte_address >= 0xF0000U &&
              boundary_hit.pte_address < 0x100000U,
              "walks PTE stored entirely inside final physical RAM region");
        check(boundary_table.overlaps_storage(0xEFFFFU, 2U) &&
              boundary_table.overlaps_storage(0xF0000U, 8U) &&
              !boundary_table.overlaps_storage(0x100000U, 4U) &&
              !boundary_table.overlaps_storage(0xF0000U, 0U),
              "detects HTAB overlap while allowing adjacent and empty ranges");
        check(boundary_table.overlaps_storage(
                  std::numeric_limits<std::uint64_t>::max() - 3U, 8U),
              "treats overflowing physical ranges as overlapping conservatively");
        const auto boundary_generation =
            boundary_table.configuration_generation();
        check(boundary_table.configure_from_sdr1(0x0000001FU, boundary_ram) ==
                  MemoryResult::OutOfRange &&
              boundary_table.configuration_generation() ==
                  boundary_generation,
              "rejects SDR1 HTAB larger than RAM without replacing active configuration");
        const auto retained_hit =
            boundary_table.lookup(boundary_vsid, boundary_ea, boundary_ram);
        check(retained_hit.result == MemoryResult::Ok &&
              retained_hit.pte_address == boundary_hit.pte_address,
              "preserves final-region HTAB mapping after oversized SDR1 rejection");
        check(boundary_table.configure_from_sdr1(0xE0000001U, boundary_ram) ==
                  MemoryResult::Ok &&
              boundary_table.group_count() == 2048U,
              "accepts larger 2048-group SDR1 HTAB ending exactly at RAM boundary");
        check(boundary_table.configure(0xE1000U, 1024U, boundary_ram) ==
                  MemoryResult::AlignmentFault,
              "rejects HTAB base misaligned to the full table byte size");
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
