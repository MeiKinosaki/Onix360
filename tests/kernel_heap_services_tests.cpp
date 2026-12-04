#include "onix360/kernel/kernel_heap.hpp"
#include "onix360/kernel/kernel_runtime.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>

int main() {
    using namespace onix360;
    memory::PhysicalMemory ram(0x10000);
    kernel::KernelHeap heap(ram, 0x4000, 0x4000);
    kernel::KernelRuntime runtime;
    int failures = 0;
    const auto check = [&](bool value, const char* message) {
        if (!value) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
    };

    check(runtime.register_kernel_heap_exports(heap, 0x100, 0x101,
          0x200, 0x220, ram), "registers metadata-verified ExAllocatePool and ExFreePool");
    check(!runtime.register_kernel_heap_exports(heap, 0x102, 0x103,
          0x240, 0x260, ram), "rejects duplicate heap service registration");

    cpu::XenonThreadState state{};
    state.gpr[0] = 0x100; // internal dispatcher ID, not the guest export ordinal
    state.gpr[3] = 0;     // NonPagedPool
    state.gpr[4] = 256;   // NumberOfBytes
    check(runtime.dispatch(state), "dispatches ExAllocatePool service");
    const auto allocation = static_cast<std::uint32_t>(state.gpr[3]);
    check(allocation >= heap.base() && allocation < heap.base() + heap.size(),
          "returns guest address from the bounded heap");
    check(heap.allocation_count() == 1, "allocation is tracked by the kernel heap");

    state.gpr[0] = 0x101;
    state.gpr[3] = allocation;
    check(runtime.dispatch(state), "dispatches ExFreePool service");
    check(heap.allocation_count() == 0, "ExFreePool releases the guest allocation");

    check(runtime.register_kernel_heap_tagged_export(heap, 0x102, 0x240, ram),
          "registers metadata-verified ExAllocatePoolWithTag");
    state.gpr[0] = 0x102;
    state.gpr[3] = 0;       // NonPagedPool
    state.gpr[4] = 128;     // NumberOfBytes
    state.gpr[5] = 0x54455354U; // 'TEST'
    check(runtime.dispatch(state), "dispatches ExAllocatePoolWithTag");
    const auto tagged_allocation = static_cast<std::uint32_t>(state.gpr[3]);
    const auto tag_stats = runtime.pool_tag_statistics(0x54455354U);
    check(tagged_allocation >= heap.base() &&
          tag_stats.live_allocations == 1 && tag_stats.live_bytes == 128,
          "tracks tagged allocation size and live count");
    state.gpr[0] = 0x101;
    state.gpr[3] = tagged_allocation;
    check(runtime.dispatch(state), "frees tagged allocation through ExFreePool");
    const auto cleared_tag_stats = runtime.pool_tag_statistics(0x54455354U);
    check(cleared_tag_stats.live_allocations == 0 &&
          cleared_tag_stats.live_bytes == 0,
          "removes tag accounting when allocation is freed");

    state.gpr[0] = 0x102;
    state.gpr[3] = 0;       // NonPagedPool
    state.gpr[4] = 0;       // Zero-byte allocations are invalid
    state.gpr[5] = 0x42414430U; // 'BAD0'
    check(runtime.dispatch(state) && state.gpr[3] == 0,
          "rejects zero-byte ExAllocatePoolWithTag requests");
    const auto zero_tag_stats = runtime.pool_tag_statistics(0x42414430U);
    check(zero_tag_stats.live_allocations == 0 && zero_tag_stats.live_bytes == 0,
          "does not account rejected zero-byte tagged allocations");

    state.gpr[0] = 0x102;
    state.gpr[3] = 2;       // Unsupported pool type
    state.gpr[4] = 64;
    state.gpr[5] = 0x42414431U; // 'BAD1'
    check(runtime.dispatch(state) && state.gpr[3] == 0,
          "rejects unsupported ExAllocatePoolWithTag pool types");
    const auto invalid_tag_stats = runtime.pool_tag_statistics(0x42414431U);
    check(invalid_tag_stats.live_allocations == 0 && invalid_tag_stats.live_bytes == 0,
          "does not account rejected unsupported-pool allocations");

    state.gpr[0] = 0x100;
    state.gpr[3] = 0xFFFFFFFFU; // unsupported pool type
    state.gpr[4] = 64;
    check(runtime.dispatch(state) && state.gpr[3] == 0,
          "unsupported pool type fails with null allocation");

    std::array<std::uint8_t, 12> allocate_stub{};
    std::array<std::uint8_t, 12> free_stub{};
    check(ram.read(0x200, allocate_stub) == memory::MemoryResult::Ok &&
          allocate_stub[0] == 0x38 && allocate_stub[1] == 0 && allocate_stub[2] == 1 &&
          allocate_stub[3] == 0, "emits guest trampoline for allocation export");
    check(ram.read(0x220, free_stub) == memory::MemoryResult::Ok &&
          free_stub[0] == 0x38 && free_stub[1] == 0 && free_stub[2] == 1 &&
          free_stub[3] == 1, "emits guest trampoline for free export");

    // Mirror GameSession's complete bootstrap export registration and
    // resolve all four common xboxkrnl imports through their real ordinals.
    memory::PhysicalMemory session_ram(0x40000U);
    memory::AddressSpace session_space;
    kernel::KernelHeap session_heap(session_ram, 0x10000U, 0x10000U);
    kernel::KernelRuntime session_runtime;
    check(session_space.map_page(0x6FFF0000U, 0x3000U, 7U) ==
              memory::MemoryResult::Ok,
          "maps the private guest thread-exit thunk");
    check(session_runtime.register_kernel_heap_exports(
              session_heap, 0x0062U, 0x0063U, 0x4000U, 0x5000U, session_ram),
          "registers pool exports using GameSession service IDs");
    check(session_runtime.register_kernel_heap_tagged_export(
              session_heap, 0x0064U, 0x6000U, session_ram),
          "registers tagged pool export using GameSession service ID");
    check(session_runtime.register_kernel_thread_exports(
              session_heap, 0x0060U, 0x0061U, 0x2000U, 0x6FFF0000U,
              session_ram, session_space),
          "registers thread exports alongside pool exports");

    const std::array<kernel::XexImport, 4> session_imports{{
        {"xboxkrnl.exe", 0x0009U, 0x7000U, kernel::ImportKind::Function, 0x7100U},
        {"xboxkrnl.exe", 0x000AU, 0x7020U, kernel::ImportKind::Function, 0x7104U},
        {"xboxkrnl.exe", 0x000DU, 0x7040U, kernel::ImportKind::Function, 0x7108U},
        {"xboxkrnl.exe", 0x000FU, 0x7060U, kernel::ImportKind::Function, 0x710CU},
    }};
    check(session_runtime.resolve_imports(session_imports, session_ram) ==
              kernel::ImportResolveError::None,
          "resolves ExAllocatePool, ExAllocatePoolWithTag, ExCreateThread and ExFreePool");
    cpu::XenonThreadState session_state{};
    session_state.gpr[3] = 0U; // NonPagedPool
    session_state.gpr[4] = 96U;
    check(session_runtime.dispatch_import_thunk(0x7000U, session_state) &&
              session_state.gpr[3] >= session_heap.base() &&
              session_heap.allocation_count() == 1U,
          "guest ExAllocatePool import reaches the bounded heap");
    const auto session_allocation = static_cast<std::uint32_t>(session_state.gpr[3]);
    session_state.gpr[3] = 0U;
    session_state.gpr[4] = 64U;
    session_state.gpr[5] = 0x4F4E4958U; // 'ONIX'
    check(session_runtime.dispatch_import_thunk(0x7020U, session_state) &&
              session_state.gpr[3] >= session_heap.base() &&
              session_heap.allocation_count() == 2U,
          "guest ExAllocatePoolWithTag import reaches the bounded heap");
    const auto session_tagged_allocation = static_cast<std::uint32_t>(session_state.gpr[3]);
    session_state.gpr[3] = session_allocation;
    check(session_runtime.dispatch_import_thunk(0x7060U, session_state) &&
              session_heap.allocation_count() == 1U,
          "guest ExFreePool import releases its allocation");
    session_state.gpr[3] = session_tagged_allocation;
    check(session_runtime.dispatch_import_thunk(0x7060U, session_state) &&
              session_heap.allocation_count() == 0U && session_heap.validate(),
          "guest ExFreePool releases tagged allocation and preserves heap invariants");

    // Exercise allocator partition invariants across alignment padding,
    // exhaustion, invalid frees, and coalescing back to one free extent.
    kernel::KernelHeap partition_heap(ram, 0x4000, 0x4000);
    const auto first = partition_heap.allocate(0x101, 0x100);
    const auto second = partition_heap.allocate(0x200, 0x1000);
    check(first.has_value() && second.has_value() &&
          (*first % 0x100U) == 0 && (*second % 0x1000U) == 0,
          "allocations honor requested power-of-two alignment");
    check(partition_heap.validate(),
          "heap partition remains complete after aligned allocations");
    const auto before_failed_allocation = partition_heap.free_bytes();
    check(!partition_heap.allocate(0x5000, 16) &&
          partition_heap.free_bytes() == before_failed_allocation &&
          partition_heap.validate(),
          "failed allocation preserves all free and allocated extents");
    if (first && second) {
        check(!partition_heap.release(*first + 1U) && partition_heap.validate(),
              "interior pointer cannot release an allocation or corrupt the heap");
        check(partition_heap.release(*first) && partition_heap.validate(),
              "valid release preserves heap partition invariants");
        check(partition_heap.release(*second) && partition_heap.validate() &&
              partition_heap.allocation_count() == 0 &&
              partition_heap.free_bytes() == partition_heap.size() &&
              partition_heap.largest_free_block() == partition_heap.size(),
              "adjacent free extents coalesce back into the original heap");
    }

    memory::AddressSpace mapped_space;
    kernel::KernelHeap mapped_heap(ram, 0x8000, 0x8000);
    const auto mapped = mapped_heap.allocate_mapped_pages(
        mapped_space, 0x20000000ULL, 2U * memory::PhysicalMemory::page_size, 1U);
    check(mapped.has_value() && mapped_heap.validate() &&
          mapped_space.has_page_mapping(0x20000000ULL) &&
          mapped_space.has_page_mapping(0x20001000ULL),
          "mapped heap allocation installs all requested guest pages");
    check(!mapped_heap.allocate_mapped_pages(mapped_space, 0x20000000ULL,
          memory::PhysicalMemory::page_size),
          "mapped heap rejects virtual-address collisions without consuming RAM");
    check(mapped_heap.validate() && mapped_heap.allocation_count() == 1,
          "failed mapped allocation preserves heap ownership");
    if (mapped) {
        check(!mapped_heap.release_mapped_pages(mapped_space, 0x20000000ULL,
              *mapped + memory::PhysicalMemory::page_size,
              2U * memory::PhysicalMemory::page_size),
              "mapped release rejects a mismatched physical base");
        check(mapped_heap.validate() && mapped_space.has_page_mapping(0x20000000ULL),
              "rejected mapped release preserves both heap and address space");
        check(mapped_heap.release_mapped_pages(mapped_space, 0x20000000ULL,
              *mapped, 2U * memory::PhysicalMemory::page_size),
              "mapped release removes exact mappings and returns physical pages");
        check(mapped_heap.validate() && mapped_heap.allocation_count() == 0 &&
              !mapped_space.has_page_mapping(0x20000000ULL) &&
              !mapped_space.has_page_mapping(0x20001000ULL),
              "mapped release leaves no stale guest page mappings");
    }

    memory::AddressSpace overflow_space;
    check(!mapped_heap.allocate_mapped_pages(overflow_space,
          std::numeric_limits<std::uint64_t>::max() - 0x1FFFU,
          3U * memory::PhysicalMemory::page_size),
          "mapped allocation rejects virtual range overflow");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
