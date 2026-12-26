#include "onix360/machine/xenon_core.hpp"
#include "onix360/kernel/kernel_runtime.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
std::atomic<int> allocation_failure_countdown{-1};

class AllocationFailureScope {
public:
    explicit AllocationFailureScope(int countdown) noexcept {
        allocation_failure_countdown.store(countdown, std::memory_order_relaxed);
    }
    ~AllocationFailureScope() {
        allocation_failure_countdown.store(-1, std::memory_order_relaxed);
    }
    AllocationFailureScope(const AllocationFailureScope&) = delete;
    AllocationFailureScope& operator=(const AllocationFailureScope&) = delete;
};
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

namespace {
void synthetic_import_service(onix360::cpu::XenonThreadState& state) noexcept {
    state.gpr[3] = 0xC0DEU;
}
}

int main() {
    using namespace onix360;
    memory::PhysicalMemory ram(0x4000);
    machine::XenonCore core;
    kernel::KernelRuntime runtime;
    core.attach_kernel_runtime(runtime);

    // The same address space is used by import resolution and CPU execution.
    if (core.map_guest_page(0x82000000U, 0x1000U, 7U) !=
        memory::MemoryResult::Ok) {
        std::cerr << "Could not map executable guest import page\n";
        return EXIT_FAILURE;
    }

    {
        const std::array<std::uint8_t, 8> records{
            0x00, 0x00, 0x01, 0x23, 0x01, 0x00, 0x01, 0x23
        };
        if (ram.write(0x500U, records) != memory::MemoryResult::Ok) return EXIT_FAILURE;
        xex::ImportTable table;
        xex::ImportLibraryRecord library;
        library.name = "XBOXKRNL";
        library.import_thunks = {0x500U, 0x504U};
        table.libraries.push_back(library);
        std::vector<kernel::XexImport> decoded;
        if (xex::decode_import_records(table, ram, decoded) != xex::ImportTableError::Ok ||
            decoded.size() != 1U || decoded[0].library != "xboxkrnl.exe" ||
            decoded[0].ordinal != 0x0123U ||
            decoded[0].kind != kernel::ImportKind::Function ||
            decoded[0].thunk_address != 0x504U) {
            std::cerr << "Uppercase xboxkrnl import alias did not normalize correctly\\n";
            return EXIT_FAILURE;
        }
    }

    {
        const std::array<std::uint8_t, 8> records{
            0x00, 0x00, 0x01, 0x91, 0x01, 0x00, 0x01, 0x91
        };
        if (ram.write(0x1500U, records) != memory::MemoryResult::Ok) return EXIT_FAILURE;
        xex::ImportTable table;
        xex::ImportLibraryRecord library;
        library.name = "XAM";
        library.import_thunks = {0x82000500U, 0x82000504U};
        table.libraries.push_back(library);
        std::vector<kernel::XexImport> decoded;
        if (xex::decode_import_records_virtual(table, core.address_space, ram, decoded) !=
                xex::ImportTableError::Ok ||
            decoded.size() != 1U || decoded[0].library != "xam.xex" ||
            decoded[0].ordinal != 0x0191U ||
            decoded[0].kind != kernel::ImportKind::Function ||
            decoded[0].thunk_address != 0x82000504U) {
            std::cerr << "Virtual uppercase XAM import alias did not normalize correctly\\n";
            return EXIT_FAILURE;
        }
    }

    constexpr std::uint16_t ordinal = 0x0123U;
    constexpr std::uint16_t service_id = 0x0042U;
    constexpr std::uint32_t registered_stub_physical = 0x1800U;
    if (!runtime.register_function_export("xboxkrnl.exe", ordinal, service_id,
            registered_stub_physical, &synthetic_import_service, ram)) {
        std::cerr << "Could not register synthetic Xbox kernel export\n";
        return EXIT_FAILURE;
    }

    const std::array imports{
        kernel::XexImport{"xboxkrnl.exe", ordinal, 0x82000100U,
            kernel::ImportKind::Function, 0x82000120U}
    };
    if (runtime.resolve_imports_virtual(imports, core.address_space, ram) !=
        kernel::ImportResolveError::None) {
        std::cerr << "Virtual import resolution failed\n";
        return EXIT_FAILURE;
    }

    std::array<std::uint8_t, 16> thunk{};
    // Inspect the translated physical backing directly: 0x82... is also a
    // Xenon physical-alias range in the generic guest accessor.
    if (ram.read(0x1100U, thunk) != memory::MemoryResult::Ok ||
        thunk != std::array<std::uint8_t,16>{
            0x44,0x00,0x00,0x42, 0x4E,0x80,0x00,0x20,
            0x60,0x00,0x00,0x00, 0x60,0x00,0x00,0x00}) {
        std::cerr << "Resolved guest import thunk bytes are incorrect\n";
        return EXIT_FAILURE;
    }

    // A malformed 64-bit PC must not alias a valid 32-bit import thunk
    // through narrowing conversion, nor execute the registered service.
    cpu::XenonThreadState rejected_pc_state{};
    rejected_pc_state.gpr[3] = 0x1234U;
    if (runtime.dispatch_import_thunk(0x1'82000120ULL, rejected_pc_state) ||
        rejected_pc_state.gpr[3] != 0x1234U) {
        std::cerr << "Out-of-range import thunk PC aliased a valid kernel export\\n";
        return EXIT_FAILURE;
    }

    constexpr std::uint64_t caller_return_address = 0x82000200U;
    core.state.reset(0x82000100U);
    core.state.lr = caller_return_address;
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != 0xC0DEU || core.state.pc != 0x82000104U) {
        std::cerr << "XenonCore did not dispatch the imported sc 2 service\\n";
        return EXIT_FAILURE;
    }

    // Execute the blr emitted immediately after sc 2 and verify that the
    // guest returns to the caller's link-register address.
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != caller_return_address) {
        std::cerr << "Imported function thunk did not return through LR\\n";
        return EXIT_FAILURE;
    }

    // Exercise imported kernel heap services through the same guest SC2
    // thunk path used by XEX images, including the guest-visible return.
    kernel::KernelHeap guest_heap(ram, 0x3000U, 0x0800U);
    if (!runtime.register_kernel_heap_exports(
            guest_heap, 0x0050U, 0x0051U, 0x1900U, 0x1920U, ram)) {
        std::cerr << "Could not register guest kernel heap exports\\n";
        return EXIT_FAILURE;
    }
    const std::array heap_imports{
        kernel::XexImport{"xboxkrnl.exe", 0x0009U, 0x82000140U,
            kernel::ImportKind::Function, 0x82000180U},
        kernel::XexImport{"xboxkrnl.exe", 0x000FU, 0x82000160U,
            kernel::ImportKind::Function, 0x82000184U}
    };
    if (runtime.resolve_imports_virtual(heap_imports, core.address_space, ram) !=
        kernel::ImportResolveError::None) {
        std::cerr << "Kernel heap XEX imports did not resolve\\n";
        return EXIT_FAILURE;
    }

    constexpr std::uint64_t heap_return_address = 0x82000220U;
    core.state.reset(0x82000140U);
    core.state.lr = heap_return_address;
    core.state.gpr[3] = 0U;       // NonPagedPool
    core.state.gpr[4] = 0x80U;    // 128 bytes
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != guest_heap.base() ||
        guest_heap.allocation_count() != 1U ||
        core.state.pc != 0x82000144U) {
        std::cerr << "Imported ExAllocatePool did not allocate guest RAM\\n";
        return EXIT_FAILURE;
    }
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != heap_return_address) {
        std::cerr << "ExAllocatePool thunk did not return to its guest caller\\n";
        return EXIT_FAILURE;
    }

    const auto allocated_guest_address = core.state.gpr[3];
    core.state.pc = 0x82000160U;
    core.state.lr = heap_return_address + 4U;
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != allocated_guest_address ||
        guest_heap.allocation_count() != 0U ||
        guest_heap.free_bytes() != guest_heap.size()) {
        std::cerr << "Imported ExFreePool did not release guest RAM\\n";
        return EXIT_FAILURE;
    }
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != heap_return_address + 4U) {
        std::cerr << "ExFreePool thunk did not return to its guest caller\\n";
        return EXIT_FAILURE;
    }

    // Exercise ExAllocatePoolWithTag through a separately resolved XEX
    // import thunk and verify that ExFreePool clears the tag accounting.
    constexpr std::uint32_t pool_tag = 0x54455354U; // 'TEST'
    if (!runtime.register_kernel_heap_tagged_export(
            guest_heap, 0x0052U, 0x1940U, ram)) {
        std::cerr << "Could not register ExAllocatePoolWithTag\\n";
        return EXIT_FAILURE;
    }
    const std::array tagged_heap_import{
        kernel::XexImport{"xboxkrnl.exe", 0x000AU, 0x820001A0U,
            kernel::ImportKind::Function, 0x82000188U}
    };
    if (runtime.resolve_imports_virtual(tagged_heap_import, core.address_space, ram) !=
        kernel::ImportResolveError::None) {
        std::cerr << "ExAllocatePoolWithTag XEX import did not resolve\\n";
        return EXIT_FAILURE;
    }

    core.state.reset(0x820001A0U);
    core.state.lr = heap_return_address + 8U;
    core.state.gpr[3] = 0U;       // NonPagedPool
    core.state.gpr[4] = 96U;
    core.state.gpr[5] = pool_tag;
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] == 0U ||
        runtime.pool_tag_statistics(pool_tag).live_allocations != 1U ||
        runtime.pool_tag_statistics(pool_tag).live_bytes != 96U) {
        std::cerr << "Imported ExAllocatePoolWithTag did not track the guest allocation\\n";
        return EXIT_FAILURE;
    }
    const auto tagged_guest_address = static_cast<std::uint32_t>(core.state.gpr[3]);
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != heap_return_address + 8U) {
        std::cerr << "ExAllocatePoolWithTag thunk did not return to its guest caller\\n";
        return EXIT_FAILURE;
    }
    core.state.pc = 0x82000160U;
    core.state.lr = heap_return_address + 12U;
    core.state.gpr[3] = tagged_guest_address;
    if (core.step(ram) != machine::RunResult::Executed ||
        runtime.pool_tag_statistics(pool_tag).live_allocations != 0U ||
        runtime.pool_tag_statistics(pool_tag).live_bytes != 0U) {
        std::cerr << "ExFreePool did not clear imported tagged allocation accounting\\n";
        return EXIT_FAILURE;
    }

    // Failed executable mappings must identify the exact XEX import so the
    // Forza probe can report the blocker instead of only a numeric error.
    const std::array unmapped_import{
        kernel::XexImport{"xboxkrnl.exe", ordinal, 0x83000100U,
            kernel::ImportKind::Function, 0x82000140U}
    };
    std::string failed_library;
    std::uint32_t failed_ordinal = 0;
    if (runtime.resolve_imports_virtual(unmapped_import, core.address_space, ram,
            &failed_library, &failed_ordinal) !=
            kernel::ImportResolveError::TranslationFailed ||
        failed_library != "xboxkrnl.exe" || failed_ordinal != ordinal) {
        std::cerr << "Unmapped import diagnostic did not identify library and ordinal\\n";
        return EXIT_FAILURE;
    }

    // XAM XamInputGetState publishes the 16-byte big-endian XINPUT_STATE
    // layout. Validate byte order, signed-axis encoding and parameter guards
    // without requiring a physical host controller in CI.
    {
        machine::GuestControllerInput input{};
        input.buttons = 0x1234U;
        input.left_trigger = 0x56U;
        input.right_trigger = 0x78U;
        input.left_x = -1.0F;
        input.left_y = 1.0F;
        input.right_x = 0.5F;
        input.right_y = -0.5F;
        const auto encoded = machine::XenonCore::encode_xam_input_state(input, 0x01020304U);
        const std::array<std::uint8_t,16> expected{
            0x01,0x02,0x03,0x04, 0x12,0x34, 0x56,0x78,
            0x80,0x00, 0x7F,0xFF, 0x3F,0xFF, 0xC0,0x01
        };
        if (encoded != expected) {
            std::cerr << "XAM XINPUT_STATE big-endian encoding failed\\n";
            return EXIT_FAILURE;
        }

        memory::PhysicalMemory xam_ram(0x4000U);
        kernel::KernelRuntime xam_runtime;
        machine::XenonCore xam_core;
        xam_core.attach_kernel_runtime(xam_runtime);
        if (!xam_core.register_guest_xam_input_get_state(0x2000U, xam_ram)) {
            std::cerr << "XamInputGetState guest export registration failed\\n";
            return EXIT_FAILURE;
        }
        if (xam_core.write_xam_input_state(xam_ram, 0x1000U, input, 0x01020304U) !=
                memory::MemoryResult::Ok) {
            std::cerr << "XamInputGetState guest memory write failed\\n";
            return EXIT_FAILURE;
        }
        std::array<std::uint8_t,16> guest_snapshot{};
        if (xam_ram.read(0x1000U, guest_snapshot, memory::Access::Read) !=
                memory::MemoryResult::Ok || guest_snapshot != expected) {
            std::cerr << "XamInputGetState guest memory layout mismatch\\n";
            return EXIT_FAILURE;
        }
        if (xam_core.write_xam_input_state(xam_ram, 0x4000U, input, 1U) !=
                memory::MemoryResult::OutOfRange) {
            std::cerr << "XamInputGetState out-of-range destination was not rejected\\n";
            return EXIT_FAILURE;
        }
        cpu::XenonThreadState invalid_call{};
        invalid_call.gpr[3] = 4U; // user index outside XInput's 0..3 range
        invalid_call.gpr[4] = 0x1000U;
        machine::XenonCore::xam_input_get_state_service(
            invalid_call, &xam_core.guest_input_context);
        if (invalid_call.gpr[3] != 87U) {
            std::cerr << "XamInputGetState invalid user index was not rejected\\n";
            return EXIT_FAILURE;
        }

        // Execute the actual guest trampoline (li r0, sc, blr), not only
        // the host callback, and verify the ABI result reaches guest r3.
        xam_core.state.reset(0x2000U);
        xam_core.state.lr = 0x3000U;
        xam_core.state.gpr[3] = 4U;
        xam_core.state.gpr[4] = 0x1000U;
        if (xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.state.gpr[3] != 87U ||
            xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.state.pc != 0x3000U) {
            std::cerr << "XamInputGetState guest trampoline dispatch failed\\n";
            return EXIT_FAILURE;
        }

        // Deterministic host snapshot injection exercises the successful
        // XAM path on CI without requiring an attached XInput device.
        input.connected = true;
        xam_core.set_guest_controller_snapshot(input, 0x01020304U, 0U);
        xam_core.state.reset(0x2000U);
        xam_core.state.lr = 0x3004U;
        xam_core.state.gpr[3] = 0U;
        xam_core.state.gpr[4] = 0x1100U;
        if (xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.state.gpr[3] != 0U) {
            std::cerr << "XamInputGetState valid guest call failed\\n";
            return EXIT_FAILURE;
        }
        guest_snapshot.fill(0U);
        if (xam_ram.read(0x1100U, guest_snapshot, memory::Access::Read) !=
                memory::MemoryResult::Ok || guest_snapshot != expected) {
            std::cerr << "XamInputGetState valid guest call wrote invalid state\\n";
            return EXIT_FAILURE;
        }
        if (xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.state.pc != 0x3004U) {
            std::cerr << "XamInputGetState successful guest call did not return\\n";
            return EXIT_FAILURE;
        }

        // A disconnected deterministic snapshot must return the documented
        // device-not-connected status and must not fall through to host polling.
        input.connected = false;
        xam_core.set_guest_controller_snapshot(input, 0x01020305U, 0U);
        xam_core.state.reset(0x2000U);
        xam_core.state.lr = 0x3008U;
        xam_core.state.gpr[3] = 0U;
        xam_core.state.gpr[4] = 0x1200U;
        if (xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.state.gpr[3] != 1167U ||
            xam_core.step(xam_ram) != machine::RunResult::Executed ||
            xam_core.state.pc != 0x3008U) {
            std::cerr << "XamInputGetState disconnected guest call failed\\n";
            return EXIT_FAILURE;
        }
    }

    // A duplicate virtual thunk must abort before either guest-memory patches
    // or the staged host-dispatch table are published.
    constexpr std::uint16_t second_ordinal = 0x0124U;
    if (!runtime.register_function_export("xboxkrnl.exe", second_ordinal,
            0x0043U, 0x1840U, &synthetic_import_service, ram)) {
        std::cerr << "Could not register second synthetic Xbox kernel export\\n";
        return EXIT_FAILURE;
    }
    const std::array<std::uint8_t, 16> thunk_guard{
        0xA5,0x5A,0xC3,0x3C,0x11,0x22,0x33,0x44,
        0x55,0x66,0x77,0x88,0x99,0xAA,0xBB,0xCC
    };
    const std::array<std::uint8_t, 4> slot_guard{0xDE,0xAD,0xBE,0xEF};
    if (ram.write(0x1200U, thunk_guard) != memory::MemoryResult::Ok ||
        ram.write(0x1220U, slot_guard) != memory::MemoryResult::Ok ||
        ram.write(0x1224U, slot_guard) != memory::MemoryResult::Ok) {
        std::cerr << "Could not prepare duplicate-thunk rollback guards\\n";
        return EXIT_FAILURE;
    }
    const std::array duplicate_thunk_imports{
        kernel::XexImport{"xboxkrnl.exe", ordinal, 0x82000200U,
            kernel::ImportKind::Function, 0x82000220U},
        kernel::XexImport{"xboxkrnl.exe", second_ordinal, 0x82000200U,
            kernel::ImportKind::Function, 0x82000224U}
    };
    if (runtime.resolve_imports_virtual(
            duplicate_thunk_imports, core.address_space, ram) !=
            kernel::ImportResolveError::DuplicateThunk) {
        std::cerr << "Duplicate virtual import thunk was not rejected\\n";
        return EXIT_FAILURE;
    }
    std::array<std::uint8_t, 16> thunk_after_failure{};
    std::array<std::uint8_t, 4> first_slot_after_failure{};
    std::array<std::uint8_t, 4> second_slot_after_failure{};
    cpu::XenonThreadState unpublished_state{};
    unpublished_state.gpr[3] = 0x1234U;
    cpu::XenonThreadState previously_published_state{};
    previously_published_state.gpr[3] = 0x1234U;
    if (ram.read(0x1200U, thunk_after_failure) != memory::MemoryResult::Ok ||
        ram.read(0x1220U, first_slot_after_failure) != memory::MemoryResult::Ok ||
        ram.read(0x1224U, second_slot_after_failure) != memory::MemoryResult::Ok ||
        thunk_after_failure != thunk_guard ||
        first_slot_after_failure != slot_guard ||
        second_slot_after_failure != slot_guard ||
        runtime.dispatch_import_thunk(0x82000200U, unpublished_state) ||
        unpublished_state.gpr[3] != 0x1234U ||
        !runtime.dispatch_import_thunk(0x82000120U, previously_published_state) ||
        previously_published_state.gpr[3] != 0xC0DEU) {
        std::cerr << "Duplicate-thunk failure partially published guest or dispatch state\\n";
        return EXIT_FAILURE;
    }

    // Fail the first allocation while KernelRuntime copies its dispatch map.
    // The failure must not publish a thunk or patch any guest import bytes.
    constexpr std::uint16_t allocation_failure_ordinal = 0x0125U;
    if (!runtime.register_function_export("xboxkrnl.exe",
            allocation_failure_ordinal, 0x0044U, 0x1880U,
            &synthetic_import_service, ram)) {
        std::cerr << "Could not register allocation-failure export\\n";
        return EXIT_FAILURE;
    }
    const std::array<std::uint8_t, 16> allocation_guard{
        0x10,0x20,0x30,0x40,0x50,0x60,0x70,0x80,
        0x90,0xA0,0xB0,0xC0,0xD0,0xE0,0xF0,0x00
    };
    if (ram.write(0x1300U, allocation_guard) != memory::MemoryResult::Ok) {
        std::cerr << "Could not prepare allocation-failure thunk guard\\n";
        return EXIT_FAILURE;
    }
    const std::array allocation_failure_imports{
        kernel::XexImport{"xboxkrnl.exe", allocation_failure_ordinal,
            0x82000300U, kernel::ImportKind::Function, 0x82000320U}
    };
    kernel::ImportResolveError allocation_failure_result{};
    {
        AllocationFailureScope fail_allocations_after_copy(0);
        allocation_failure_result = runtime.resolve_imports_virtual(
            allocation_failure_imports, core.address_space, ram);
    }
    std::array<std::uint8_t, 16> allocation_guard_after{};
    cpu::XenonThreadState allocation_failure_state{};
    allocation_failure_state.gpr[3] = 0x5678U;
    cpu::XenonThreadState retained_dispatch_state{};
    retained_dispatch_state.gpr[3] = 0x1234U;
    if (allocation_failure_result != kernel::ImportResolveError::ResourceExhausted ||
        ram.read(0x1300U, allocation_guard_after) != memory::MemoryResult::Ok ||
        allocation_guard_after != allocation_guard ||
        runtime.dispatch_import_thunk(0x82000300U, allocation_failure_state) ||
        allocation_failure_state.gpr[3] != 0x5678U ||
        !runtime.dispatch_import_thunk(0x82000120U, retained_dispatch_state) ||
        retained_dispatch_state.gpr[3] != 0xC0DEU) {
        std::cerr << "Dispatch-map allocation failure partially published guest or host state\\n";
        return EXIT_FAILURE;
    }

    // Let the existing dispatch-map copy succeed, then fail allocation
    // of the new staged thunk node. The old map and guest memory must survive.
    constexpr std::uint16_t late_allocation_ordinal = 0x0126U;
    if (!runtime.register_function_export("xboxkrnl.exe",
            late_allocation_ordinal, 0x0048U, 0x1890U,
            &synthetic_import_service, ram)) {
        std::cerr << "Could not register late-allocation export\\n";
        return EXIT_FAILURE;
    }
    const std::array<std::uint8_t, 16> late_allocation_guard{
        0x21,0x32,0x43,0x54,0x65,0x76,0x87,0x98,
        0xA9,0xBA,0xCB,0xDC,0xED,0xFE,0x0F,0x10
    };
    if (ram.write(0x1400U, late_allocation_guard) != memory::MemoryResult::Ok) {
        std::cerr << "Could not prepare late-allocation thunk guard\\n";
        return EXIT_FAILURE;
    }
    const std::array late_allocation_imports{
        kernel::XexImport{"xboxkrnl.exe", late_allocation_ordinal,
            0x82000400U, kernel::ImportKind::Function, 0x82000420U}
    };
    // One existing thunk is copied successfully; the next allocation is
    // the newly staged map node (std::map implementation on this test target).
    kernel::ImportResolveError late_allocation_result{};
    {
        AllocationFailureScope fail_late_staging_allocation(1);
        late_allocation_result = runtime.resolve_imports_virtual(
            late_allocation_imports, core.address_space, ram);
    }
    std::array<std::uint8_t, 16> late_allocation_after{};
    cpu::XenonThreadState late_unpublished_state{};
    late_unpublished_state.gpr[3] = 0x789AU;
    cpu::XenonThreadState late_retained_state{};
    late_retained_state.gpr[3] = 0x1234U;
    if (late_allocation_result != kernel::ImportResolveError::ResourceExhausted ||
        ram.read(0x1400U, late_allocation_after) != memory::MemoryResult::Ok ||
        late_allocation_after != late_allocation_guard ||
        runtime.dispatch_import_thunk(0x82000400U, late_unpublished_state) ||
        late_unpublished_state.gpr[3] != 0x789AU ||
        !runtime.dispatch_import_thunk(0x82000120U, late_retained_state) ||
        late_retained_state.gpr[3] != 0xC0DEU) {
        std::cerr << "Late dispatch-node allocation failure partially published state\\n";
        return EXIT_FAILURE;
    }

    std::cout << "Onix360 virtual XEX import thunk dispatch and return test passed\\n";
    return EXIT_SUCCESS;
}
