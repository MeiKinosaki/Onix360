#include "onix360/machine/xenon_core.hpp"
#include "onix360/kernel/kernel_heap.hpp"
#include "onix360/kernel/kernel_runtime.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360;
    memory::PhysicalMemory ram(0x200000U);
    machine::XenonCore core;
    kernel::KernelRuntime runtime;
    core.attach_kernel_runtime(runtime);

    if (core.map_guest_page(0x82000000U, 0x1000U, 7U) !=
        memory::MemoryResult::Ok) {
        std::cerr << "Could not map guest code/data page\n";
        return EXIT_FAILURE;
    }

    kernel::KernelHeap heap(ram, 0x20000U, 0x100000U);
    constexpr std::uint16_t create_service = 0x0060U;
    constexpr std::uint16_t exit_service = 0x0061U;
    constexpr std::uint32_t create_stub_physical = 0x1800U;
    constexpr std::uint32_t exit_thunk_guest = 0x82000300U;
    if (!runtime.register_kernel_thread_exports(heap, create_service,
            exit_service, create_stub_physical, exit_thunk_guest, ram,
            core.address_space)) {
        std::cerr << "Could not register ExCreateThread guest export\n";
        return EXIT_FAILURE;
    }
    if (!runtime.set_default_guest_stack_size(0x20000U) ||
        runtime.default_guest_stack_size() != 0x20000U ||
        runtime.set_default_guest_stack_size(0x1000U) ||
        runtime.default_guest_stack_size() != 0x20000U) {
        std::cerr << "Default guest stack size validation failed\n";
        return EXIT_FAILURE;
    }

    const std::array imports{
        kernel::XexImport{"xboxkrnl.exe", 0x000DU, 0x82000100U,
            kernel::ImportKind::Function, 0x82000120U}
    };
    if (runtime.resolve_imports_virtual(imports, core.address_space, ram) !=
        kernel::ImportResolveError::None) {
        std::cerr << "Could not resolve ExCreateThread XEX import\n";
        return EXIT_FAILURE;
    }

    constexpr std::uint32_t handle_out = 0x82000040U;
    constexpr std::uint32_t thread_id_out = 0x82000044U;
    constexpr std::uint32_t start_routine = 0x82000400U;
    constexpr std::uint32_t start_context = 0xCAFEBABEU;
    constexpr std::uint64_t caller_return = 0x82000500U;

    core.state.reset(0x82000100U);
    core.state.lr = caller_return;
    core.state.gpr[3] = handle_out;
    core.state.gpr[4] = 0U; // default stack size
    core.state.gpr[5] = thread_id_out;
    core.state.gpr[6] = 0U; // no XAPI startup wrapper
    core.state.gpr[7] = start_routine;
    core.state.gpr[8] = start_context;
    core.state.gpr[9] = 1U; // unsupported CREATE_SUSPENDED flag
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != 0xC000000DU ||
        heap.allocation_count() != 0U) {
        std::cerr << "Invalid ExCreateThread flags were not rejected safely\n";
        return EXIT_FAILURE;
    }

    const auto parent_id = runtime.thread_scheduler().current_id();
    if (!parent_id) {
        std::cerr << "ExCreateThread did not adopt the calling guest thread\\n";
        return EXIT_FAILURE;
    }


    core.state.reset(0x82000100U);
    core.state.lr = caller_return;
    core.state.gpr[3] = handle_out;
    core.state.gpr[4] = 0x8000U; // 32 KiB guest stack
    core.state.gpr[5] = thread_id_out;
    core.state.gpr[6] = 0U; // no XAPI startup wrapper
    core.state.gpr[7] = start_routine;
    core.state.gpr[8] = start_context;
    core.state.gpr[9] = 0U; // creation flags
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != 0U || heap.allocation_count() != 1U) {
        std::cerr << "ExCreateThread did not create a guest thread and stack\n";
        return EXIT_FAILURE;
    }
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != caller_return) {
        std::cerr << "ExCreateThread import thunk did not return to its caller\n";
        return EXIT_FAILURE;
    }

    std::array<std::uint8_t, 4> handle_bytes{};
    std::array<std::uint8_t, 4> id_bytes{};
    if (ram.read(0x1040U, handle_bytes) != memory::MemoryResult::Ok ||
        ram.read(0x1044U, id_bytes) != memory::MemoryResult::Ok) {
        std::cerr << "Could not read guest thread identifiers\n";
        return EXIT_FAILURE;
    }
    const auto decode_be32 = [](const std::array<std::uint8_t,4>& bytes) {
        return (static_cast<std::uint32_t>(bytes[0]) << 24U) |
            (static_cast<std::uint32_t>(bytes[1]) << 16U) |
            (static_cast<std::uint32_t>(bytes[2]) << 8U) |
            static_cast<std::uint32_t>(bytes[3]);
    };
    const auto handle = decode_be32(handle_bytes);
    const auto thread_id = decode_be32(id_bytes);
    if (handle == 0U || handle != thread_id) {
        std::cerr << "Guest thread handle and ID outputs are inconsistent\n";
        return EXIT_FAILURE;
    }

    if (!runtime.yield_guest_thread(core.state) ||
        core.state.pc != start_routine ||
        core.state.gpr[3] != start_context ||
        core.state.gpr[1] != 0x70027FF0U || (core.state.gpr[1] & 15U) != 0U ||
        core.state.lr != exit_thunk_guest) {
        std::cerr << "Scheduler did not restore the expected guest entry context\n";
        return EXIT_FAILURE;
    }
    const auto* running = runtime.thread_scheduler().find(thread_id);
    if (!running || running->status != kernel::ThreadStatus::Running) {
        std::cerr << "Created guest thread is not in the running state\n";
        return EXIT_FAILURE;
    }

    core.state.pc = exit_thunk_guest;
    if (core.step(ram) != machine::RunResult::Executed ||
        runtime.thread_scheduler().current_id() != parent_id ||
        runtime.thread_scheduler().find(thread_id)->status !=
            kernel::ThreadStatus::Terminated ||
        heap.allocation_count() != 0U ||
        heap.free_bytes() != heap.size() ||
        core.state.pc != caller_return) {
        std::cerr << "Guest return thunk did not terminate and clean up the thread\n";
        return EXIT_FAILURE;
    }

    // Verify the optional XAPI startup wrapper receives StartAddress in
    // r3 and StartContext in r4, matching the Xbox 360 ExCreateThread ABI.
    core.state.pc = 0x82000100U;
    core.state.lr = caller_return;
    core.state.gpr[3] = handle_out;
    core.state.gpr[4] = 0U;
    core.state.gpr[5] = thread_id_out;
    core.state.gpr[6] = 0x82000480U; // XapiThreadStartup
    core.state.gpr[7] = start_routine;
    core.state.gpr[8] = start_context;
    core.state.gpr[9] = 0U;
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != 0U ||
        core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != caller_return ||
        !runtime.yield_guest_thread(core.state) ||
        core.state.pc != 0x82000480U ||
        core.state.gpr[3] != start_routine ||
        core.state.gpr[4] != start_context) {
        std::cerr << "ExCreateThread did not initialize the XAPI startup wrapper ABI\\n";
        return EXIT_FAILURE;
    }
    const auto xapi_thread_id = runtime.thread_scheduler().current_id();
    if (!xapi_thread_id || *xapi_thread_id == thread_id) {
        std::cerr << "XAPI startup thread did not receive a distinct scheduler ID\\n";
        return EXIT_FAILURE;
    }
    core.state.pc = exit_thunk_guest; // model the startup wrapper returning
    if (core.step(ram) != machine::RunResult::Executed ||
        runtime.thread_scheduler().current_id() != parent_id ||
        runtime.thread_scheduler().find(*xapi_thread_id)->status !=
            kernel::ThreadStatus::Terminated ||
        heap.allocation_count() != 0U ||
        heap.free_bytes() != heap.size() ||
        core.state.pc != caller_return) {
        std::cerr << "XAPI startup thread did not exit and restore its caller\\n";
        return EXIT_FAILURE;
    }

    // Two simultaneously-live child threads must receive disjoint stack
    // virtual ranges. This catches aliasing caused by deriving every stack VA
    // from the heap base rather than from its own physical allocation.
    const auto create_child = [&](std::uint32_t output, std::uint32_t context) {
        core.state.reset(0x82000100U);
        core.state.lr = caller_return;
        core.state.gpr[3] = output;
        core.state.gpr[4] = 0x8000U;
        core.state.gpr[5] = output + 4U;
        core.state.gpr[6] = 0U;
        core.state.gpr[7] = start_routine;
        core.state.gpr[8] = context;
        core.state.gpr[9] = 0U;
        return core.step(ram) == machine::RunResult::Executed &&
            core.state.gpr[3] == 0U &&
            core.step(ram) == machine::RunResult::Executed &&
            core.state.pc == caller_return;
    };
    const auto read_id = [&](std::uint32_t address) {
        std::array<std::uint8_t, 4> bytes{};
        if (ram.read(address, bytes) != memory::MemoryResult::Ok) return 0U;
        return decode_be32(bytes);
    };
    if (!create_child(0x82000048U, 0x11111111U) ||
        !create_child(0x82000050U, 0x22222222U)) {
        std::cerr << "Could not create two concurrent guest threads\n";
        return EXIT_FAILURE;
    }
    const auto first_child_id = read_id(0x1048U);
    const auto second_child_id = read_id(0x1050U);
    const auto* first_child = runtime.thread_scheduler().find(first_child_id);
    const auto* second_child = runtime.thread_scheduler().find(second_child_id);
    if (first_child_id == 0U || second_child_id == 0U ||
        first_child_id == second_child_id || !first_child || !second_child ||
        first_child->context.gpr[1] == second_child->context.gpr[1] ||
        heap.allocation_count() != 2U) {
        std::cerr << "Concurrent guest threads did not receive distinct stacks\n";
        return EXIT_FAILURE;
    }
    if (!runtime.yield_guest_thread(core.state) ||
        runtime.thread_scheduler().current_id() != first_child_id ||
        core.state.gpr[3] != 0x11111111U) {
        std::cerr << "First concurrent guest thread was not dispatched\n";
        return EXIT_FAILURE;
    }
    core.state.pc = exit_thunk_guest;
    if (core.step(ram) != machine::RunResult::Executed ||
        runtime.thread_scheduler().current_id() != second_child_id ||
        heap.allocation_count() != 1U) {
        std::cerr << "First concurrent thread did not exit cleanly to second\n";
        return EXIT_FAILURE;
    }
    core.state.pc = exit_thunk_guest;
    if (core.step(ram) != machine::RunResult::Executed ||
        runtime.thread_scheduler().current_id() != parent_id ||
        heap.allocation_count() != 0U || !heap.validate()) {
        std::cerr << "Second concurrent thread did not exit and restore parent\n";
        return EXIT_FAILURE;
    }

    // A zero requested stack size uses the XEX-configured default, not
    // the hard-coded fallback. The configured 128 KiB stack starts at the
    // first heap page (0x20000) and leaves the ABI 16-byte top alignment.
    core.state.reset(0x82000100U);
    core.state.lr = caller_return;
    core.state.gpr[3] = 0x82000058U;
    core.state.gpr[4] = 0U;
    core.state.gpr[5] = 0x8200005CU;
    core.state.gpr[6] = 0U;
    core.state.gpr[7] = start_routine;
    core.state.gpr[8] = 0x33333333U;
    core.state.gpr[9] = 0U;
    if (core.step(ram) != machine::RunResult::Executed ||
        core.state.gpr[3] != 0U ||
        core.step(ram) != machine::RunResult::Executed ||
        core.state.pc != caller_return) {
        std::cerr << "Default-sized ExCreateThread call failed\n";
        return EXIT_FAILURE;
    }
    const auto default_thread_id = read_id(0x105CU);
    const auto* default_thread = runtime.thread_scheduler().find(default_thread_id);
    if (!default_thread || default_thread->context.gpr[1] != 0x7003FFF0U ||
        (default_thread->context.gpr[1] & 15U) != 0U ||
        heap.allocation_count() != 1U) {
        std::cerr << "ExCreateThread ignored XEX-configured default stack size\n";
        return EXIT_FAILURE;
    }
    if (!runtime.yield_guest_thread(core.state) ||
        runtime.thread_scheduler().current_id() != default_thread_id) {
        std::cerr << "Default-sized guest thread was not dispatched\n";
        return EXIT_FAILURE;
    }
    core.state.pc = exit_thunk_guest;
    if (core.step(ram) != machine::RunResult::Executed ||
        runtime.thread_scheduler().current_id() != parent_id ||
        heap.allocation_count() != 0U || !heap.validate()) {
        std::cerr << "Default-sized guest thread did not exit cleanly\n";
        return EXIT_FAILURE;
    }

    std::cout << "Onix360 ExCreateThread guest import, scheduling and exit test passed\n";
    return EXIT_SUCCESS;
}
