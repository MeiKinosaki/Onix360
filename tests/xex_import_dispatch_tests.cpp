#include "onix360/machine/xenon_core.hpp"
#include "onix360/kernel/kernel_runtime.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>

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

    std::cout << "Onix360 virtual XEX import thunk dispatch and return test passed\\n";
    return EXIT_SUCCESS;
}
