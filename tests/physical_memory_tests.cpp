#include "onix360/memory/physical_memory.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {
int failures = 0;
void check(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
}

int main() {
    using namespace onix360::memory;
    PhysicalMemory ram(PhysicalMemory::page_size * 2U);
    const std::array<std::uint8_t, 4> instruction{0x38, 0x60, 0x00, 0x01};
    check(ram.write_generation() == 0U,
          "new physical memory starts with zero tracked write generation");
    check(ram.write(0x100, instruction) == MemoryResult::Ok,
          "write bytes into physical RAM");
    check(ram.write_generation() == 1U,
          "successful tracked write advances generation once");
    std::uint32_t fetched = 0;
    check(ram.fetch_u32(0x100, fetched) == MemoryResult::Ok,
          "fetch instruction from executable page");
    check(fetched == 0x38600001U, "instruction fetch uses PowerPC big-endian order");
    check(ram.fetch_u32(0x101, fetched) == MemoryResult::AlignmentFault,
          "reject instruction fetch not aligned to four bytes");

    check(ram.set_page_permissions(0, PhysicalMemory::page_size,
          static_cast<std::uint8_t>(Access::Read) |
          static_cast<std::uint8_t>(Access::Execute)) == MemoryResult::Ok,
          "set read/execute page permissions");
    std::array<std::uint8_t, 4> output{};
    check(ram.read(0x100, output) == MemoryResult::Ok,
          "read permitted page");
    const auto generation_before_denied_write = ram.write_generation();
    check(ram.write(0x100, instruction) == MemoryResult::PermissionDenied,
          "reject write to read-only page");
    check(ram.write_generation() == generation_before_denied_write,
          "rejected write does not advance generation");
    check(ram.fetch_u32(0x100, fetched) == MemoryResult::Ok,
          "allow instruction fetch from executable page");
    check(ram.fetch_u32(PhysicalMemory::page_size, fetched) == MemoryResult::Ok,
          "second page remains executable by default");
    check(ram.read(ram.size() - 2U, output) == MemoryResult::OutOfRange,
          "reject read crossing physical RAM boundary");
    check(ram.write(ram.size(), instruction) == MemoryResult::OutOfRange,
          "reject write at end of physical RAM");
    // Full physical-memory snapshot round trip: bytes and page permissions.
    const auto before_snapshot = ram.capture_snapshot();
    PhysicalMemory::Snapshot reusable_snapshot;
    ram.capture_snapshot(reusable_snapshot);
    const auto* snapshot_storage = reusable_snapshot.bytes.data();
    ram.raw_bytes()[0x101] = 0xBBU;
    ram.capture_snapshot(reusable_snapshot);
    check(reusable_snapshot.bytes.data() == snapshot_storage,
          "repeated snapshot capture reuses caller-owned byte storage");
    check(reusable_snapshot.bytes[0x101] == 0xBBU,
          "reused snapshot buffer receives the latest guest memory contents");
    const auto generation_before_raw_mutation = ram.write_generation();
    ram.raw_bytes()[0x100] = 0xAAU;
    check(ram.write_generation() == generation_before_raw_mutation,
          "mutable raw byte access explicitly bypasses tracked write generation");
    check(ram.set_page_permissions(PhysicalMemory::page_size,
          PhysicalMemory::page_size,
          static_cast<std::uint8_t>(Access::Read)) == MemoryResult::Ok,
          "change second-page permissions before restore");
    const auto generation_before_restore = ram.write_generation();
    check(ram.restore_snapshot(before_snapshot),
          "restore physical-memory snapshot with matching layout");
    check(ram.write_generation() == generation_before_restore + 1U,
          "successful snapshot restore advances tracked write generation");
    check(ram.raw_bytes()[0x100] == instruction[0],
          "restore original physical RAM bytes");
    const auto restored_permissions = ram.page_permissions(PhysicalMemory::page_size);
    check(restored_permissions.has_value() &&
          *restored_permissions == (static_cast<std::uint8_t>(Access::Read) |
                                    static_cast<std::uint8_t>(Access::Write) |
                                    static_cast<std::uint8_t>(Access::Execute)),
          "restore original page permissions");
    PhysicalMemory different_layout(PhysicalMemory::page_size);
    check(!different_layout.restore_snapshot(before_snapshot),
          "reject snapshot from a different physical-memory layout");
    if (failures == 0) std::cout << "Onix360 physical memory tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
