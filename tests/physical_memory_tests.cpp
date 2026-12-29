#include "onix360/memory/physical_memory.hpp"

#include <algorithm>

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {
int failures = 0;
void check(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
}

int main() {
    using namespace onix360::memory;
    PhysicalMemory ram(PhysicalMemory::page_size * 2U);
    // Batch permission publication validates all ranges before changing any page.
    {
        PhysicalMemory permission_ram(PhysicalMemory::page_size * 2U);
        const auto read_only = static_cast<std::uint8_t>(Access::Read);
        const std::array<PhysicalMemory::PagePermissionRange, 2> invalid_batch{{
            {0U, PhysicalMemory::page_size, read_only},
            {PhysicalMemory::page_size * 2U, 1U, read_only}
        }};
        check(permission_ram.set_page_permissions_batch(invalid_batch) ==
                  MemoryResult::OutOfRange,
              "permission batch rejects an invalid later range");
        check(permission_ram.page_permissions(0U).value_or(0U) ==
                  (static_cast<std::uint8_t>(Access::Read) |
                   static_cast<std::uint8_t>(Access::Write) |
                   static_cast<std::uint8_t>(Access::Execute)),
              "failed permission batch leaves earlier pages unchanged");
        const std::array<PhysicalMemory::PagePermissionRange, 2> valid_batch{{
            {0U, PhysicalMemory::page_size, read_only},
            {PhysicalMemory::page_size, PhysicalMemory::page_size,
             static_cast<std::uint8_t>(Access::Read) |
             static_cast<std::uint8_t>(Access::Execute)}
        }};
        check(permission_ram.set_page_permissions_batch(valid_batch) ==
                  MemoryResult::Ok,
              "valid permission batch publishes all page ranges");
        check(permission_ram.page_permissions(0U).value_or(0U) == read_only &&
              permission_ram.page_permissions(PhysicalMemory::page_size).value_or(0U) ==
                  (static_cast<std::uint8_t>(Access::Read) |
                   static_cast<std::uint8_t>(Access::Execute)),
              "valid permission batch applies each page's requested flags");
    }
    // Image bytes and page permissions are committed together only after
    // every physical range has passed preflight validation.
    {
        PhysicalMemory image_ram(PhysicalMemory::page_size * 2U);
        const std::array<std::uint8_t, 4> original{{0x10U, 0x20U, 0x30U, 0x40U}};
        const std::array<std::uint8_t, 4> image{{0xAAU, 0xBBU, 0xCCU, 0xDDU}};
        check(image_ram.write_backing(0x100U, original) == MemoryResult::Ok,
              "initialize backing bytes before image publication");
        const auto original_permissions = image_ram.page_permissions(0U);
        const std::array<PhysicalMemory::PagePermissionRange, 2> invalid_ranges{{
            {0U, PhysicalMemory::page_size,
             static_cast<std::uint8_t>(Access::Read)},
            {PhysicalMemory::page_size * 2U, 1U,
             static_cast<std::uint8_t>(Access::Read)}
        }};
        check(image_ram.publish_backing_with_permissions(
                  0x100U, image, invalid_ranges) == MemoryResult::OutOfRange,
              "atomic image publication rejects invalid later permission range");
        std::array<std::uint8_t, 4> observed{};
        check(image_ram.read(0x100U, observed) == MemoryResult::Ok &&
              observed == original &&
              image_ram.page_permissions(0U) == original_permissions,
              "failed image publication preserves both bytes and permissions");

        const std::array<PhysicalMemory::PagePermissionRange, 2> valid_ranges{{
            {0U, PhysicalMemory::page_size,
             static_cast<std::uint8_t>(Access::Read) |
             static_cast<std::uint8_t>(Access::Execute)},
            {PhysicalMemory::page_size, PhysicalMemory::page_size,
             static_cast<std::uint8_t>(Access::Read)}
        }};
        const auto before_generation = image_ram.write_generation();
        check(image_ram.publish_backing_with_permissions(
                  0x100U, image, valid_ranges) == MemoryResult::Ok,
              "atomic image publication accepts valid byte and permission ranges");
        observed.fill(0U);
        check(image_ram.read(0x100U, observed) == MemoryResult::Ok &&
              observed == image &&
              image_ram.page_permissions(0U).value_or(0U) ==
                  (static_cast<std::uint8_t>(Access::Read) |
                   static_cast<std::uint8_t>(Access::Execute)) &&
              image_ram.page_permissions(PhysicalMemory::page_size).value_or(0U) ==
                  static_cast<std::uint8_t>(Access::Read) &&
              image_ram.write_generation() == before_generation + 1U,
              "successful image publication updates bytes, permissions and generation");
    }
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
    std::uint32_t bus_word = 0U;
    check(ram.read_u32_be(0x100U, bus_word) == MemoryResult::Ok &&
          bus_word == 0x38600001U,
          "direct DWORD bus read preserves big-endian guest byte order");
    const auto before_bus_write = ram.write_generation();
    check(ram.write_u32_be(0x104U, 0x11223344U) == MemoryResult::Ok &&
          ram.write_generation() == before_bus_write + 1U,
          "direct DWORD bus write advances tracked generation once");
    check(ram.read_u32_be(0x104U, bus_word) == MemoryResult::Ok &&
          bus_word == 0x11223344U,
          "direct DWORD bus read observes the latest CPU/GPU-visible RAM value");
    check(ram.read_u32_be(ram.size() - 2U, bus_word) ==
              MemoryResult::OutOfRange,
          "direct DWORD bus read rejects physical boundary crossing");
    const auto before_denied_bus_write = ram.write_generation();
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
    check(ram.write_u32_be(0x104U, 0xAABBCCDDU) ==
              MemoryResult::PermissionDenied &&
          ram.write_generation() == before_denied_bus_write,
          "direct DWORD bus write honors guest page permissions without changing generation");
    check(ram.read_u32_be(0x104U, bus_word) == MemoryResult::Ok &&
          bus_word == 0x11223344U,
          "direct DWORD bus read remains available on read-only pages");
    check(ram.write_generation() == generation_before_denied_write,
          "rejected write does not advance generation");
    const std::array<std::uint8_t, 2> image_patch{0xA5U, 0x5AU};
    const auto before_backing_commit = ram.write_generation();
    check(ram.write_backing(0x200U, image_patch) == MemoryResult::Ok,
          "privileged backing commit writes into guest read-only page");
    check(ram.write_generation() == before_backing_commit + 1U,
          "privileged backing commit advances tracked generation");
    check(static_cast<const PhysicalMemory&>(ram).raw_bytes()[0x200U] == 0xA5U &&
          static_cast<const PhysicalMemory&>(ram).raw_bytes()[0x201U] == 0x5AU,
          "privileged backing commit copies exact bytes");
    const auto before_invalid_backing = ram.write_generation();
    check(ram.write_backing(ram.size() - 1U, image_patch) == MemoryResult::OutOfRange,
          "privileged backing commit rejects physical out-of-range writes");
    check(ram.write_generation() == before_invalid_backing,
          "rejected privileged backing commit leaves generation unchanged");
    check(ram.fetch_u32(0x100, fetched) == MemoryResult::Ok,
          "allow instruction fetch from executable page");
    check(ram.fetch_u32(PhysicalMemory::page_size, fetched) == MemoryResult::Ok,
          "second page remains executable by default");
    check(ram.read(ram.size() - 2U, output) == MemoryResult::OutOfRange,
          "reject read crossing physical RAM boundary");
    check(ram.write(ram.size(), instruction) == MemoryResult::OutOfRange,
          "reject write at end of physical RAM");

    PhysicalMemory read_dma_ram(PhysicalMemory::page_size * 2U);
    const std::array<std::uint8_t, 8> read_dma_source{
        0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0xBCU, 0xDEU, 0xF0U};
    check(read_dma_ram.write(0x200U, read_dma_source) == MemoryResult::Ok,
          "prepare contiguous source bytes for big-endian DMA read");
    std::array<std::uint32_t, 2> read_dma_words{};
    check(read_dma_ram.read_u32_be(0x200U, read_dma_words) == MemoryResult::Ok &&
          read_dma_words == std::array<std::uint32_t, 2>{
              0x12345678U, 0x9ABCDEF0U},
          "range DMA read decodes consecutive DWORDs in guest big-endian order");
    const std::array<std::uint32_t, 2> read_dma_sentinel{
        0xA1A2A3A4U, 0xB1B2B3B4U};
    read_dma_words = read_dma_sentinel;
    check(read_dma_ram.read_u32_be(read_dma_ram.size() - 4U, read_dma_words) ==
              MemoryResult::OutOfRange &&
          read_dma_words == read_dma_sentinel,
          "out-of-range range DMA read leaves the destination buffer unchanged");
    check(read_dma_ram.set_page_permissions(PhysicalMemory::page_size,
              PhysicalMemory::page_size,
              static_cast<std::uint8_t>(Access::Read) |
              static_cast<std::uint8_t>(Access::Execute)) == MemoryResult::Ok,
          "make second page non-writable but readable for DMA read test");
    check(read_dma_ram.read_u32_be(PhysicalMemory::page_size - 4U,
              std::span<std::uint32_t>(read_dma_words)) == MemoryResult::Ok,
          "range DMA read can cross page boundary when both pages allow reads");
    check(read_dma_ram.set_page_permissions(PhysicalMemory::page_size,
              PhysicalMemory::page_size,
              static_cast<std::uint8_t>(Access::Execute)) == MemoryResult::Ok,
          "remove read permission from second page for DMA read rejection");
    read_dma_words = read_dma_sentinel;
    check(read_dma_ram.read_u32_be(PhysicalMemory::page_size - 4U,
              std::span<std::uint32_t>(read_dma_words)) ==
              MemoryResult::PermissionDenied &&
          read_dma_words == read_dma_sentinel,
          "cross-page DMA read validates all permissions before publishing output");

    PhysicalMemory dma_ram(PhysicalMemory::page_size * 2U);
    const std::array<std::uint32_t, 2> dma_words{0x11223344U, 0x55667788U};
    const auto dma_generation = dma_ram.write_generation();
    check(dma_ram.write_u32_be(0x100U, dma_words) == MemoryResult::Ok &&
          dma_ram.write_generation() == dma_generation + 1U,
          "atomic big-endian DWORD range write commits once");
    const auto dma_bytes = static_cast<const PhysicalMemory&>(dma_ram).raw_bytes();
    check(dma_bytes[0x100U] == 0x11U && dma_bytes[0x103U] == 0x44U &&
          dma_bytes[0x104U] == 0x55U && dma_bytes[0x107U] == 0x88U,
          "atomic DWORD range write preserves guest big-endian byte order");
    const std::array<std::uint8_t, 4> dma_sentinel{0xA1U, 0xB2U, 0xC3U, 0xD4U};
    check(dma_ram.write_backing(dma_ram.size() - 4U, dma_sentinel) ==
              MemoryResult::Ok,
          "prepare sentinel at end of RAM for rejected DMA range");
    const auto generation_before_dma_oob = dma_ram.write_generation();
    const auto last_word_before_dma_oob =
        static_cast<const PhysicalMemory&>(dma_ram).raw_bytes().subspan(
            dma_ram.size() - 4U, 4U);
    const std::array<std::uint8_t, 4> sentinel_copy{
        last_word_before_dma_oob[0], last_word_before_dma_oob[1],
        last_word_before_dma_oob[2], last_word_before_dma_oob[3]};
    check(dma_ram.write_u32_be(dma_ram.size() - 4U, dma_words) ==
              MemoryResult::OutOfRange &&
          dma_ram.write_generation() == generation_before_dma_oob,
          "out-of-range DMA range is rejected without advancing generation");
    const auto after_dma_oob =
        static_cast<const PhysicalMemory&>(dma_ram).raw_bytes().subspan(
            dma_ram.size() - 4U, 4U);
    check(std::equal(sentinel_copy.begin(), sentinel_copy.end(),
                     after_dma_oob.begin()),
          "out-of-range DMA range leaves final valid DWORD untouched");
    check(dma_ram.set_page_permissions(PhysicalMemory::page_size,
              PhysicalMemory::page_size,
              static_cast<std::uint8_t>(Access::Read)) == MemoryResult::Ok,
          "make second page read-only for cross-page DMA test");
    const auto generation_before_dma_permission =
        dma_ram.write_generation();
    check(dma_ram.write_u32_be(PhysicalMemory::page_size - 4U, dma_words) ==
              MemoryResult::PermissionDenied &&
          dma_ram.write_generation() == generation_before_dma_permission,
          "cross-page DMA validates all permissions before writing");
    const auto cross_page_first_word =
        static_cast<const PhysicalMemory&>(dma_ram).raw_bytes().subspan(
            PhysicalMemory::page_size - 4U, 4U);
    check(std::all_of(cross_page_first_word.begin(), cross_page_first_word.end(),
                      [](std::uint8_t value) { return value == 0U; }),
          "denied cross-page DMA does not partially modify first page");
    // A later failure on the third page must not publish any prefix of a
    // multi-page DMA range or invalidate CPU reservations in touched granules.
    PhysicalMemory three_page_dma_ram(PhysicalMemory::page_size * 3U);
    const auto three_page_start = PhysicalMemory::page_size - 4U;
    const std::vector<std::uint32_t> three_page_words(
        PhysicalMemory::page_size / 4U + 2U, 0xC0DEC0DEU);
    const auto first_page_token =
        three_page_dma_ram.reservation_generation(three_page_start);
    const auto middle_page_token =
        three_page_dma_ram.reservation_generation(PhysicalMemory::page_size + 32U);
    const auto final_page_token =
        three_page_dma_ram.reservation_generation(PhysicalMemory::page_size * 2U);
    const auto three_page_generation = three_page_dma_ram.write_generation();
    check(three_page_dma_ram.set_page_permissions(
              PhysicalMemory::page_size * 2U, PhysicalMemory::page_size,
              static_cast<std::uint8_t>(Access::Read)) == MemoryResult::Ok,
          "make final page read-only for three-page DMA atomicity test");
    check(three_page_dma_ram.write_u32_be(three_page_start, three_page_words) ==
              MemoryResult::PermissionDenied &&
          three_page_dma_ram.write_generation() == three_page_generation,
          "third-page DMA permission failure rejects the entire range");
    const auto three_page_bytes =
        static_cast<const PhysicalMemory&>(three_page_dma_ram).raw_bytes();
    check(std::all_of(three_page_bytes.begin() + three_page_start,
                      three_page_bytes.end(),
                      [](std::uint8_t value) { return value == 0U; }),
          "third-page DMA failure leaves every earlier and final byte unchanged");
    check(three_page_dma_ram.reservation_generation(three_page_start) ==
              first_page_token &&
          three_page_dma_ram.reservation_generation(PhysicalMemory::page_size + 32U) ==
              middle_page_token &&
          three_page_dma_ram.reservation_generation(PhysicalMemory::page_size * 2U) ==
              final_page_token,
          "rejected three-page DMA leaves all CPU reservation tokens unchanged");

    // Full physical-memory snapshot round trip: bytes and page permissions.
    const auto before_snapshot = ram.capture_snapshot();
    PhysicalMemory::Snapshot reusable_snapshot;
    ram.capture_snapshot(reusable_snapshot);
    const auto* snapshot_storage = reusable_snapshot.bytes.data();
    const std::array<std::uint8_t,1> snapshot_patch{0xBBU};
    check(ram.write_backing(0x101U, snapshot_patch) == MemoryResult::Ok,
          "tracked backing write prepares snapshot reuse test");
    ram.capture_snapshot(reusable_snapshot);
    check(reusable_snapshot.bytes.data() == snapshot_storage,
          "repeated snapshot capture reuses caller-owned byte storage");
    check(reusable_snapshot.bytes[0x101] == 0xBBU,
          "reused snapshot buffer receives the latest guest memory contents");
    const auto generation_before_backing_patch = ram.write_generation();
    const std::array<std::uint8_t,1> tracked_patch{0xAAU};
    check(ram.write_backing(0x100U, tracked_patch) == MemoryResult::Ok &&
          ram.write_generation() == generation_before_backing_patch + 1U,
          "privileged backing patch is included in tracked write generation");
    check(ram.set_page_permissions(PhysicalMemory::page_size,
          PhysicalMemory::page_size,
          static_cast<std::uint8_t>(Access::Read)) == MemoryResult::Ok,
          "change second-page permissions before restore");
    const auto generation_before_restore = ram.write_generation();
    check(ram.restore_snapshot(before_snapshot),
          "restore physical-memory snapshot with matching layout");
    check(ram.write_generation() == generation_before_restore + 1U,
          "successful snapshot restore advances tracked write generation");
    check(static_cast<const PhysicalMemory&>(ram).raw_bytes()[0x100] == instruction[0],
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

    {
        PhysicalMemory active(PhysicalMemory::page_size);
        PhysicalMemory staged(PhysicalMemory::page_size);
        const std::array<std::uint8_t, 4> active_bytes{1U, 2U, 3U, 4U};
        const std::array<std::uint8_t, 4> staged_bytes{9U, 8U, 7U, 6U};
        (void)active.write_backing(0U, active_bytes);
        (void)staged.write_backing(0U, staged_bytes);
        (void)staged.set_page_permissions(0U, PhysicalMemory::page_size,
            static_cast<std::uint8_t>(Access::Read) |
            static_cast<std::uint8_t>(Access::Execute));
        const auto* stable_object_address = &active;
        const auto generation_before_publication = active.write_generation();
        const auto reservation_before_publication = active.reservation_generation(0U);
        active.swap_snapshot_state(staged);
        const auto now_active = active.raw_bytes();
        check(&active == stable_object_address &&
              std::equal(now_active.begin(), now_active.begin() + 4,
                         staged_bytes.begin()),
              "snapshot publication swaps physical bytes without changing RAM object address");
        check(active.write_generation() == generation_before_publication + 1U,
              "snapshot publication advances the live RAM generation monotonically");
        check(reservation_before_publication.has_value() &&
              active.reservation_generation(0U)->page_epoch ==
                  reservation_before_publication->page_epoch + 1U,
              "snapshot publication invalidates pre-publication reservation tokens");
        check(active.page_permissions(0U).has_value() &&
              *active.page_permissions(0U) ==
                  (static_cast<std::uint8_t>(Access::Read) |
                   static_cast<std::uint8_t>(Access::Execute)),
              "snapshot publication swaps page permissions with physical bytes");
    }


    {
        PhysicalMemory active(PhysicalMemory::page_size);
        PhysicalMemory staged(PhysicalMemory::page_size * 2U);
        const auto active_stale = active.reservation_generation(0U);
        const auto staged_stale = staged.reservation_generation(0U);
        const std::array<std::uint8_t, 1> staged_patch{0xC7U};
        check(staged.write_backing(PhysicalMemory::page_size + 8U,
                                   staged_patch) == MemoryResult::Ok,
              "prepare staged RAM with a larger physical layout");
        active.swap_snapshot_state(staged);
        check(active.size() == PhysicalMemory::page_size * 2U &&
              active.reservation_generation(PhysicalMemory::page_size + 8U).has_value(),
              "snapshot publication swaps reservation metadata with a differently sized RAM image");
        check(active_stale.has_value() && staged_stale.has_value() &&
              active.reservation_generation(0U)->page_epoch != active_stale->page_epoch &&
              active.reservation_generation(0U)->page_epoch != staged_stale->page_epoch,
              "snapshot publication invalidates tokens from both live and staged RAM objects");
    }

    {
        PhysicalMemory reservation_ram(128U);
        const std::array<std::uint8_t, 1> patch{0x5AU};
        const auto initial_g0 = reservation_ram.reservation_generation(0U);
        const auto initial_g1 = reservation_ram.reservation_generation(32U);
        check(initial_g0->granule_generation == 0U && initial_g1->granule_generation == 0U,
              "physical reservation granules start with generation zero");
        check(reservation_ram.write(4U, patch) == MemoryResult::Ok &&
              reservation_ram.reservation_generation(0U)->granule_generation == 1U &&
              reservation_ram.reservation_generation(31U)->granule_generation == 1U &&
              reservation_ram.reservation_generation(32U)->granule_generation == 0U,
              "byte write advances only the touched physical 32-byte granule");
        check(reservation_ram.write_u32_be(36U, 0x11223344U) == MemoryResult::Ok &&
              reservation_ram.reservation_generation(32U)->granule_generation == 1U &&
              reservation_ram.reservation_generation(0U)->granule_generation == 1U,
              "big-endian DMA DWORD write advances its physical granule");
        const auto before_failed = reservation_ram.reservation_generation(32U);
        check(reservation_ram.write_u32_be(126U, 0xAABBCCDDU) ==
                  MemoryResult::OutOfRange &&
              reservation_ram.reservation_generation(32U) == before_failed,
              "failed out-of-range DMA leaves reservation generation unchanged");
        const std::array<std::uint32_t, 2> crossing_words{
            0x01020304U, 0x05060708U};
        check(reservation_ram.write_u32_be(28U, crossing_words) ==
                  MemoryResult::Ok &&
              reservation_ram.reservation_generation(0U)->granule_generation == 2U &&
              reservation_ram.reservation_generation(32U)->granule_generation == 2U,
              "cross-granule DMA advances every touched physical granule");
        const auto reservation_snapshot = reservation_ram.capture_snapshot();
        const auto before_restore_g0 = reservation_ram.reservation_generation(0U);
        const auto before_restore_g2 = reservation_ram.reservation_generation(64U);
        check(reservation_ram.restore_snapshot(reservation_snapshot) &&
              reservation_ram.reservation_generation(0U)->page_epoch == before_restore_g0->page_epoch + 1U &&
              reservation_ram.reservation_generation(64U)->page_epoch == before_restore_g2->page_epoch + 1U,
              "snapshot restore invalidates reservation tokens across physical RAM");
    }

    {
        // Privileged image commits are also used by host-side DMA/image
        // publication paths. They must invalidate CPU reservations just like
        // ordinary guest stores, including when the write crosses a granule.
        PhysicalMemory dma_commit_ram(PhysicalMemory::page_size * 2U);
        const auto before_dma_commit = dma_commit_ram.reservation_generation(32U);
        const std::array<std::uint8_t, 4> dma_commit_bytes{
            0xDEU, 0xADU, 0xBEU, 0xEFU};
        check(before_dma_commit.has_value() &&
              dma_commit_ram.write_backing(31U, dma_commit_bytes) ==
                  MemoryResult::Ok,
              "privileged DMA-style backing commit succeeds across reservation granules");
        const auto after_first_granule =
            dma_commit_ram.reservation_generation(0U);
        const auto after_second_granule =
            dma_commit_ram.reservation_generation(32U);
        check(after_first_granule.has_value() &&
              after_second_granule.has_value() &&
              after_first_granule->granule_generation == 1U &&
              after_second_granule->granule_generation == 1U,
              "privileged DMA-style commit invalidates every touched reservation granule");
        const auto before_rejected_commit =
            dma_commit_ram.reservation_generation(32U);
        check(dma_commit_ram.write_backing(dma_commit_ram.size() - 1U,
                  dma_commit_bytes) == MemoryResult::OutOfRange &&
              dma_commit_ram.reservation_generation(32U) ==
                  before_rejected_commit,
              "rejected privileged DMA-style commit preserves reservation tokens");
    }

    {
        // A range crossing into a protected page must fail before changing
        // any byte, write counter, or reservation token in the first page.
        PhysicalMemory atomic_range_ram(PhysicalMemory::page_size * 2U);
        const std::array<std::uint8_t, 4> original{
            0x11U, 0x22U, 0x33U, 0x44U};
        const std::array<std::uint8_t, 4> replacement{
            0xAAU, 0xBBU, 0xCCU, 0xDDU};
        check(atomic_range_ram.write(PhysicalMemory::page_size - 2U,
                  original) == MemoryResult::Ok,
              "initialize bytes spanning two physical pages");
        check(atomic_range_ram.set_page_permissions(
                  PhysicalMemory::page_size, PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(Access::Read) |
                  static_cast<std::uint8_t>(Access::Execute)) ==
                  MemoryResult::Ok,
              "make second physical page read-only");
        const auto before_write_generation = atomic_range_ram.write_generation();
        const auto before_first_token =
            atomic_range_ram.reservation_generation(PhysicalMemory::page_size - 2U);
        const auto before_second_token =
            atomic_range_ram.reservation_generation(PhysicalMemory::page_size);
        check(atomic_range_ram.write(PhysicalMemory::page_size - 2U,
                  replacement) == MemoryResult::PermissionDenied,
              "cross-page byte write rejects protected second page");
        std::array<std::uint8_t, 4> after_rejected_write{};
        const auto after_first_token =
            atomic_range_ram.reservation_generation(PhysicalMemory::page_size - 2U);
        const auto after_second_token =
            atomic_range_ram.reservation_generation(PhysicalMemory::page_size);
        check(atomic_range_ram.read(PhysicalMemory::page_size - 2U,
                  after_rejected_write) == MemoryResult::Ok &&
              after_rejected_write == original &&
              atomic_range_ram.write_generation() == before_write_generation &&
              after_first_token == before_first_token &&
              after_second_token == before_second_token,
              "rejected cross-page byte write leaves data and reservation metadata unchanged");

        check(atomic_range_ram.write_u32_be(
                  PhysicalMemory::page_size - 2U, 0xA1B2C3D4U) ==
                  MemoryResult::PermissionDenied,
              "cross-page big-endian DWORD write rejects protected second page");
        after_rejected_write.fill(0U);
        check(atomic_range_ram.read(PhysicalMemory::page_size - 2U,
                  after_rejected_write) == MemoryResult::Ok &&
              after_rejected_write == original &&
              atomic_range_ram.write_generation() == before_write_generation &&
              atomic_range_ram.reservation_generation(
                  PhysicalMemory::page_size - 2U) == before_first_token &&
              atomic_range_ram.reservation_generation(
                  PhysicalMemory::page_size) == before_second_token,
              "rejected cross-page DWORD write commits no partial bytes or tokens");
    }

    {
        PhysicalMemory wrap_ram(PhysicalMemory::page_size);
        const std::array<std::uint8_t, 1> byte{0xA5U};
        const auto stale_token = wrap_ram.reservation_generation(0U);
        const auto untouched_granule = wrap_ram.reservation_generation(32U);
        for (std::uint32_t i = 0U; i <=
             std::numeric_limits<std::uint16_t>::max(); ++i)
            check(wrap_ram.write(0U, byte) == MemoryResult::Ok,
                  "repeated writes succeed while exercising reservation counter wrap");
        const auto wrapped_token = wrap_ram.reservation_generation(0U);
        const auto reset_neighbor = wrap_ram.reservation_generation(32U);
        check(wrapped_token->page_epoch == stale_token->page_epoch + 1U &&
              wrapped_token->granule_generation == 0U &&
              reset_neighbor->page_epoch == untouched_granule->page_epoch + 1U &&
              reset_neighbor->granule_generation == 0U,
              "16-bit granule counter wrap advances page epoch and resets page tokens");
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
