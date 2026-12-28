#include "onix360/cpu/powerpc_interpreter.hpp"

#include <algorithm>
#include <array>
#include <vector>
#include <cstdlib>
#include <iostream>
#include <limits>

int main() {
    using namespace onix360::cpu;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };
    const auto d_form = [](unsigned op, unsigned rt, unsigned ra, unsigned imm) {
        return (op << 26U) | (rt << 21U) | (ra << 16U) | (imm & 0xFFFFU);
    };

    // A hashed-page-table miss during instruction fetch must retain the
    // effective address and Execute access type through instruction-storage
    // exception delivery (rather than collapsing into a generic bool failure).
    {
        onix360::memory::PhysicalMemory fault_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable fault_htab;
        constexpr std::uint32_t fault_vsid = 0x654321U;
        constexpr std::uint64_t fault_ea = 0x20000100ULL;
        check(fault_htab.configure(0x10000U, 1024U, fault_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB for instruction-fetch miss delivery");
        XenonThreadState fault_state{};
        fault_state.reset(fault_ea);
        fault_state.segment_registers[2] = fault_vsid;
        onix360::cpu::AddressSpaceMemoryBus fault_bus{
            nullptr, &fault_ram, &fault_state, &fault_htab};
        const auto fault_callbacks = fault_bus.callbacks();
        onix360::cpu::GuestMemoryAccessResult fetch_miss{};
        check(fetch_and_execute_with_exception_delivery(
                  fault_state, fault_callbacks, &fetch_miss) ==
                  StepResult::MemoryFault &&
              fault_state.exception_pending &&
              fault_state.exception_vector == 0x400U &&
              fault_state.srr0 == fault_ea &&
              fetch_miss.effective_address == fault_ea &&
              fetch_miss.length == 4U &&
              fetch_miss.access == onix360::memory::Access::Execute &&
              fetch_miss.result == onix360::memory::MemoryResult::Unmapped,
              "HTAB instruction-fetch miss preserves address, Execute access, and Unmapped cause");
    }

    // Data-side hash misses must enter the data-storage vector and retain the
    // failed read context, distinct from the instruction-storage path above.
    {
        onix360::memory::PhysicalMemory fault_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable fault_htab;
        constexpr std::uint32_t fault_vsid = 0x345678U;
        constexpr std::uint64_t fault_ea = 0x20000240ULL;
        check(fault_htab.configure(0x10000U, 1024U, fault_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB for data-read miss delivery");
        XenonThreadState fault_state{};
        fault_state.reset(0x7060U);
        fault_state.segment_registers[2] = fault_vsid;
        fault_state.gpr[6] = static_cast<std::uint32_t>(fault_ea);
        onix360::cpu::AddressSpaceMemoryBus fault_bus{
            nullptr, &fault_ram, &fault_state, &fault_htab};
        const auto fault_callbacks = fault_bus.callbacks();
        onix360::cpu::GuestMemoryAccessResult data_miss{};
        check(execute_with_exception_delivery(
                  fault_state, d_form(32U, 3U, 6U, 0U), {}, nullptr,
                  &fault_callbacks, &data_miss) == StepResult::MemoryFault &&
              fault_state.exception_pending &&
              fault_state.exception_vector == 0x300U &&
              fault_state.srr0 == 0x7060U &&
              fault_state.dar == fault_ea &&
              fault_state.dsisr == 0U &&
              data_miss.effective_address == fault_ea &&
              data_miss.length == 4U &&
              data_miss.access == onix360::memory::Access::Read &&
              data_miss.result == onix360::memory::MemoryResult::Unmapped,
              "HTAB data-read miss preserves DAR, read context, and data-storage vector");
    }

    std::array<std::uint8_t, 8> ram{};
    XenonThreadState state{};
    state.reset(0x1000);
    check(execute_with_exception_delivery(state, d_form(32, 3, 0, 12), ram) ==
          StepResult::MemoryFault, "out-of-range LWZ reports memory fault");
    check(state.exception_pending && state.pc == 0x300U &&
          state.srr0 == 0x1000U && state.dar == 12U,
          "data-storage exception saves PC and fault address");

    check(state.dsisr == 0U,
          "load data-storage fault clears the store-indication bit in DSISR");

    // STWX is an X-form indexed store (primary opcode 31, XO 151).
    // Its out-of-range data fault must set the DSISR store indication too.
    state.reset(0x1100U);
    state.gpr[3] = 0xA1B2C3D4U;
    state.gpr[4] = 0U;
    state.gpr[5] = 0x100U;
    const std::uint32_t stwx =
        (31U << 26U) | (3U << 21U) | (4U << 16U) |
        (5U << 11U) | (151U << 1U);
    check(execute_with_exception_delivery(state, stwx, ram) ==
              StepResult::MemoryFault && state.exception_pending &&
              state.pc == 0x300U && state.srr0 == 0x1100U &&
              state.dar == 0x100U && state.dsisr == 0x02000000U,
          "indexed STWX data-storage fault sets DSISR store indication");

    // Exercise the other indexed integer store encodings through the same
    // architectural exception path. Update-form stores must not publish RA
    // when the memory transaction faults.
    {
        constexpr std::array<unsigned, 7> indexed_store_xos{
            149U, 181U, 183U, 215U, 247U, 407U, 439U};
        for (const unsigned xo : indexed_store_xos) {
            state.reset(0x1120U + xo);
            state.gpr[3] = 0xA1B2C3D4U;
            state.gpr[4] = 0U;
            state.gpr[5] = 0x100U;
            const std::uint32_t instruction =
                (31U << 26U) | (3U << 21U) | (4U << 16U) |
                (5U << 11U) | (xo << 1U);
            check(execute_with_exception_delivery(state, instruction, ram) ==
                      StepResult::MemoryFault && state.exception_pending &&
                      state.pc == 0x300U && state.dar == 0x100U &&
                      state.dsisr == 0x02000000U && state.gpr[4] == 0U,
                  "indexed integer store fault reports DSISR store bit and preserves update base");
        }
    }

    state.reset(0x2000);
    check(execute_with_exception_delivery(state, d_form(40, 4, 0, 1), ram) ==
          StepResult::AlignmentFault, "unaligned LHZ reports alignment fault");
    check(state.exception_pending && state.pc == 0x600U &&
          state.srr0 == 0x2000U && state.dar == 1U,
          "alignment exception enters vector and records DAR");

    state.reset(0x3000);
    check(execute_with_exception_delivery(state, d_form(32, 3, 0, 0), ram) ==
          StepResult::Executed && !state.exception_pending && state.pc == 0x3004U,
          "successful memory access does not raise an exception");

    // Failed integer transfers must preserve architectural destinations and
    // must not partially modify guest memory.
    {
        const auto memory_before = ram;
        state.reset(0x3100U);
        state.gpr[3] = 0xA1B2C3D4U;
        check(execute_with_exception_delivery(state, d_form(36, 3, 0, 8), ram) ==
                  StepResult::MemoryFault && state.exception_pending &&
              state.pc == 0x300U && state.srr0 == 0x3100U &&
              state.dar == 8U && state.gpr[3] == 0xA1B2C3D4U &&
              state.dsisr == 0x02000000U && ram == memory_before,
              "out-of-range STW delivers data-storage exception without partial write");
    }

    state.reset(0x3120U);
    state.gpr[4] = 0xDEADBEEFU;
    check(execute_with_exception_delivery(state, d_form(40, 4, 0, 1), ram) ==
              StepResult::AlignmentFault && state.exception_pending &&
          state.pc == 0x600U && state.srr0 == 0x3120U &&
          state.dar == 1U && state.gpr[4] == 0xDEADBEEFU,
          "unaligned LHZ preserves destination GPR and records DAR");

    {
        const auto memory_before = ram;
        state.reset(0x3140U);
        state.gpr[5] = 4U;
        state.gpr[6] = 0x55667788U;
        check(execute_with_exception_delivery(state, d_form(37, 6, 5, 4), ram) ==
                  StepResult::MemoryFault && state.exception_pending &&
              state.pc == 0x300U && state.srr0 == 0x3140U &&
              state.dar == 8U && state.gpr[5] == 4U &&
              state.dsisr == 0x02000000U && ram == memory_before,
              "faulting STWU preserves RA and memory without a partial write");
    }

    // LMW must stage the complete register window before publishing GPRs.
    {
        state.reset(0x3160U);
        for (unsigned reg = 28U; reg < 32U; ++reg)
            state.gpr[reg] = 0xA0000000U + reg;
        const auto gpr_before = state.gpr;
        check(execute_with_exception_delivery(state, d_form(46, 28, 0, 0), ram) ==
                  StepResult::MemoryFault && state.exception_pending &&
              state.pc == 0x300U && state.srr0 == 0x3160U &&
              state.dar == 0U && state.gpr == gpr_before,
              "faulting LMW delivers data-storage exception without publishing partial GPRs");
    }

    // STMW uses one complete memory callback; an out-of-range transfer must
    // leave the accessible prefix untouched.
    {
        const auto memory_before = ram;
        state.reset(0x3180U);
        for (unsigned reg = 28U; reg < 32U; ++reg)
            state.gpr[reg] = 0x10203040U + reg;
        check(execute_with_exception_delivery(state, d_form(47, 28, 0, 0), ram) ==
                  StepResult::MemoryFault && state.exception_pending &&
              state.pc == 0x300U && state.srr0 == 0x3180U &&
              state.dar == 0U && ram == memory_before,
              "faulting STMW delivers data-storage exception without partial memory write");
    }

    onix360::memory::PhysicalMemory physical(0x10000);
    onix360::memory::AddressSpace address_space;
    check(address_space.map_page(0x80000000,0x2000,3U)==onix360::memory::MemoryResult::Ok,"maps writable virtual page");
    check(address_space.map_page(0x80001000,0x3000,1U)==onix360::memory::MemoryResult::Ok,"maps read-only virtual page");
    onix360::cpu::AddressSpaceMemoryBus bus{&address_space,&physical,&state};
    const auto callbacks=bus.callbacks();
    state.reset(0x4000); state.gpr[3]=0x12345678;
    check(execute_with_exception_delivery(state,d_form(36,3,0,0x8000),{},nullptr,&callbacks)==StepResult::MemoryFault,"unmapped virtual store faults");
    state.reset(0x5000); state.gpr[4]=0x80001000;
    check(execute_with_exception_delivery(state,d_form(36,3,4,0),{},nullptr,&callbacks)==StepResult::MemoryFault && state.pc==0x300U,"read-only virtual page rejects store");
    state.reset(0x6000); state.gpr[4]=0x80001000;
    check(execute_with_exception_delivery(state,d_form(32,5,4,0),{},nullptr,&callbacks)==StepResult::Executed,"read-only virtual page allows load");

    // A missing callback must not inherit the previous operation fault.
    {
        bus.set_guest_access_result(0x80001000U, 4U,
            onix360::memory::Access::Write,
            onix360::memory::MemoryResult::PermissionDenied, 0x3000U);
        auto missing_read_callback = callbacks;
        missing_read_callback.read = nullptr;
        state.reset(0x6100U);
        state.gpr[4] = 0x80001000U;
        GuestMemoryAccessResult missing_callback_diagnostic{};
        check(execute_with_exception_delivery(
                  state, d_form(32U, 5U, 4U, 0U), {}, nullptr,
                  &missing_read_callback, &missing_callback_diagnostic) ==
                  StepResult::MemoryFault &&
              missing_callback_diagnostic.length == 0U &&
              missing_callback_diagnostic.result ==
                  onix360::memory::MemoryResult::Unmapped &&
              missing_callback_diagnostic.access ==
                  onix360::memory::Access::Read,
              "missing read callback cannot reuse stale permission diagnostic");

        // Instruction-fetch failures must also start with a clean diagnostic.
        bus.set_guest_access_result(0x6200U, 4U,
            onix360::memory::Access::Write,
            onix360::memory::MemoryResult::PermissionDenied, 0x3000U);
        auto missing_fetch_callback = callbacks;
        missing_fetch_callback.fetch = nullptr;
        state.reset(0x6200U);
        GuestMemoryAccessResult missing_fetch_diagnostic{};
        check(fetch_and_execute_with_exception_delivery(
                  state, missing_fetch_callback, &missing_fetch_diagnostic) ==
                  StepResult::MemoryFault &&
              missing_fetch_diagnostic.length == 0U &&
              missing_fetch_diagnostic.result ==
                  onix360::memory::MemoryResult::Unmapped &&
              missing_fetch_diagnostic.access ==
                  onix360::memory::Access::Read &&
              state.exception_pending && state.pc == 0x400U,
              "missing fetch callback cannot reuse stale permission diagnostic");
    }

    // A single guest access may span adjacent virtual pages. Translation must
    // validate every page's permissions before exposing one contiguous span.
    {
        const std::array<std::uint8_t, 4> boundary_seed{0x11U, 0x22U, 0x33U, 0x44U};
        const std::array<std::uint8_t, 4> boundary_replacement{0xAAU, 0xBBU, 0xCCU, 0xDDU};
        std::array<std::uint8_t, 4> boundary_observed{};
        check(physical.write(0x2FFEU, boundary_seed) == onix360::memory::MemoryResult::Ok,
              "seeds physical bytes across virtual page boundary");
        const auto denied_cross_page_store = address_space.translate_range(
            0x80000FFEU, boundary_replacement.size(),
            onix360::memory::Access::Write, physical);
        check(denied_cross_page_store.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "cross-page store translation rejects read-only second page");
        check(physical.read(0x2FFEU, boundary_observed) ==
                  onix360::memory::MemoryResult::Ok &&
              boundary_observed == boundary_seed,
              "rejected cross-page store leaves first-page physical bytes unchanged");

        const auto allowed_cross_page_load = address_space.translate_range(
            0x80000FFEU, boundary_observed.size(),
            onix360::memory::Access::Read, physical);
        check(allowed_cross_page_load.result == onix360::memory::MemoryResult::Ok &&
              allowed_cross_page_load.physical_address == 0x2FFEU,
              "cross-page read validates both adjacent readable mappings");
    }
    // Software-page mappings may point at unrelated physical frames.
    // The memory bus must split the access while validating every page first.
    {
        onix360::memory::AddressSpace scattered_space;
        check(scattered_space.map_page(0x90000000U, 0x6000U, 3U) ==
                  onix360::memory::MemoryResult::Ok &&
              scattered_space.map_page(0x90001000U, 0x8000U, 3U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps adjacent virtual pages to noncontiguous physical frames");
        onix360::cpu::AddressSpaceMemoryBus scattered_bus{
            &scattered_space, &physical, &state};
        const auto scattered_callbacks = scattered_bus.callbacks();
        const std::array<std::uint8_t, 4> scattered_value{
            0xDEU, 0xADU, 0xBEU, 0xEFU};
        std::array<std::uint8_t, 4> scattered_readback{};
        check(scattered_callbacks.write(scattered_callbacks.context,
                  0x90000FFEU, scattered_value),
              "memory bus writes across noncontiguous physical frames");
        check(physical.read(0x6FFEU,
                  std::span<std::uint8_t>(scattered_readback).first(2U)) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.read(0x8000U,
                  std::span<std::uint8_t>(scattered_readback).subspan(2U)) ==
                  onix360::memory::MemoryResult::Ok &&
              scattered_readback == scattered_value,
              "cross-page write lands in both mapped physical frames");
        std::array<std::uint8_t, 4> bus_readback{};
        check(scattered_callbacks.read(scattered_callbacks.context,
                  0x90000FFEU, bus_readback) && bus_readback == scattered_value,
              "memory bus reads back noncontiguous cross-page data");
    }

    // A later-page permission failure must be detected before the bus writes
    // any bytes to an earlier, writable physical frame.
    {
        onix360::memory::AddressSpace guarded_space;
        check(guarded_space.map_page(0xA0000000U, 0xA000U, 3U) ==
                  onix360::memory::MemoryResult::Ok &&
              guarded_space.map_page(0xA0001000U, 0xC000U, 1U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps writable then read-only noncontiguous pages");
        onix360::cpu::AddressSpaceMemoryBus guarded_bus{
            &guarded_space, &physical, &state};
        const auto guarded_callbacks = guarded_bus.callbacks();
        const std::array<std::uint8_t, 2> guarded_seed{0x12U, 0x34U};
        const std::array<std::uint8_t, 4> guarded_replacement{
            0xA1U, 0xB2U, 0xC3U, 0xD4U};
        std::array<std::uint8_t, 2> guarded_observed{};
        check(physical.write(0xAFFEU, guarded_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds writable frame immediately before denied page");
        check(!guarded_callbacks.write(guarded_callbacks.context,
                  0xA0000FFEU, guarded_replacement),
              "cross-page bus write rejects read-only second mapping");
        check(physical.read(0xAFFEU, guarded_observed) ==
                  onix360::memory::MemoryResult::Ok &&
              guarded_observed == guarded_seed,
              "permission failure on second page leaves first frame unchanged");

        // STSWI is a byte-string store, so it can cross a page boundary
        // without violating the alignment rules of scalar integer stores.
        const std::array<std::uint8_t, 4> instruction_seed{
            0x21U, 0x32U, 0x43U, 0x54U};
        std::array<std::uint8_t, 4> instruction_observed{};
        check(physical.write(0xAFFCU, instruction_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds physical bytes before STSWI page crossing");
        state.reset(0x3180U);
        state.gpr[4] = 0xA1B2C3D4U;
        state.gpr[5] = 0x55667788U;
        state.gpr[6] = 0xA0000FFCU;
        const std::uint32_t stswi_instruction =
            (31U << 26U) | (4U << 21U) | (6U << 16U) |
            (8U << 11U) | (725U << 1U);
        check(execute_with_exception_delivery(state, stswi_instruction,
                  {}, nullptr, &guarded_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x3180U && state.dar == 0xA0001000U &&
              state.gpr[4] == 0xA1B2C3D4U &&
              state.gpr[5] == 0x55667788U &&
              state.gpr[6] == 0xA0000FFCU,
              "cross-page STSWI delivers data-storage exception and preserves source registers");
        check(physical.read(0xAFFCU, instruction_observed) ==
                  onix360::memory::MemoryResult::Ok &&
              instruction_observed == instruction_seed,
              "cross-page STSWI permission fault leaves first physical page unchanged");
    }


    // LSWI must gather bytes from noncontiguous physical frames and must
    // leave all destination GPRs untouched if a later page denies the read.
    {
        onix360::memory::AddressSpace readable_space;
        check(readable_space.map_page(0xB0000000U, 0xE000U, 1U) ==
                  onix360::memory::MemoryResult::Ok &&
              readable_space.map_page(0xB0001000U, 0xF000U, 1U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps two readable noncontiguous pages for LSWI");
        onix360::cpu::AddressSpaceMemoryBus readable_bus{
            &readable_space, &physical, &state};
        const auto readable_callbacks = readable_bus.callbacks();
        const std::array<std::uint8_t, 4> first_word{
            0x11U, 0x22U, 0x33U, 0x44U};
        const std::array<std::uint8_t, 4> second_word{
            0x55U, 0x66U, 0x77U, 0x88U};
        check(physical.write(0xEFFCU, first_word) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0xF000U, second_word) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds LSWI data in separate physical frames");

        state.reset(0x31A0U);
        state.gpr[6] = 0xB0000FFCU;
        state.gpr[8] = 0xAAAAAAAAU;
        state.gpr[9] = 0xBBBBBBBBU;
        const std::uint32_t lswi_instruction =
            (31U << 26U) | (8U << 21U) | (6U << 16U) |
            (8U << 11U) | (597U << 1U);
        check(execute_with_exception_delivery(state, lswi_instruction,
                  {}, nullptr, &readable_callbacks) == StepResult::Executed &&
              !state.exception_pending && state.pc == 0x31A4U &&
              state.gpr[8] == 0x11223344U &&
              state.gpr[9] == 0x55667788U,
              "LSWI gathers eight bytes across noncontiguous physical pages");

        onix360::memory::AddressSpace denied_space;
        check(denied_space.map_page(0xB0000000U, 0xA000U, 1U) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_space.map_page(0xB0001000U, 0xC000U, 4U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps readable then non-readable page for LSWI fault test");
        onix360::cpu::AddressSpaceMemoryBus denied_bus{
            &denied_space, &physical, &state};
        const auto denied_callbacks = denied_bus.callbacks();
        state.reset(0x31C0U);
        state.gpr[6] = 0xB0000FFCU;
        state.gpr[8] = 0xDEADBEEFU;
        state.gpr[9] = 0xCAFEBABEU;
        check(execute_with_exception_delivery(state, lswi_instruction,
                  {}, nullptr, &denied_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x31C0U && state.dar == 0xB0001000U &&
              state.gpr[8] == 0xDEADBEEFU &&
              state.gpr[9] == 0xCAFEBABEU,
              "LSWI later-page read fault preserves destination GPRs");
    }


    // NB=0 means a full 32-byte LSWI. Starting at r30 exercises the
    // architectural register sequence wrap from r31 back to r0.
    {
        onix360::memory::AddressSpace wrap_space;
        check(wrap_space.map_page(0xD0000000U, 0x1000U, 1U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps readable page for maximum-length LSWI");
        onix360::cpu::AddressSpaceMemoryBus wrap_bus{
            &wrap_space, &physical, &state};
        const auto wrap_callbacks = wrap_bus.callbacks();
        std::array<std::uint8_t, 32> wrap_bytes{};
        for (std::size_t i = 0; i < wrap_bytes.size(); ++i) {
            wrap_bytes[i] = static_cast<std::uint8_t>(i);
        }
        check(physical.write(0x1200U, wrap_bytes) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds 32-byte LSWI sequence");
        state.reset(0x31E0U);
        state.gpr[7] = 0xD0000200U;
        const std::uint32_t wrapped_lswi =
            (31U << 26U) | (30U << 21U) | (7U << 16U) |
            (597U << 1U); // NB=0 requests all 32 bytes.
        check(execute_with_exception_delivery(state, wrapped_lswi,
                  {}, nullptr, &wrap_callbacks) == StepResult::Executed &&
              !state.exception_pending && state.pc == 0x31E4U &&
              state.gpr[30] == 0x00010203U &&
              state.gpr[31] == 0x04050607U &&
              state.gpr[0] == 0x08090A0BU &&
              state.gpr[1] == 0x0C0D0E0FU &&
              state.gpr[2] == 0x10111213U &&
              state.gpr[3] == 0x14151617U &&
              state.gpr[4] == 0x18191A1BU &&
              state.gpr[5] == 0x1C1D1E1FU,
              "LSWI NB=0 loads 32 bytes and wraps destination registers r31 to r0");
    }


    // STSWI NB=0 stores all 32 bytes, wrapping the source sequence from
    // r31 to r0. A later-page fault must not publish any prefix of the store.
    {
        onix360::memory::AddressSpace store_space;
        check(store_space.map_page(0xD1000000U, 0x2000U, 3U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps writable page for maximum-length STSWI");
        onix360::cpu::AddressSpaceMemoryBus store_bus{
            &store_space, &physical, &state};
        const auto store_callbacks = store_bus.callbacks();
        state.reset(0x3200U);
        state.gpr[7] = 0xD1000400U;
        for (unsigned i = 0; i < 8U; ++i) {
            const unsigned reg = (30U + i) & 31U;
            state.gpr[reg] = 0x10203040U + i * 0x01010101U;
        }
        const std::uint32_t wrapped_stswi =
            (31U << 26U) | (30U << 21U) | (7U << 16U) |
            (725U << 1U); // NB=0 requests all 32 bytes.
        check(execute_with_exception_delivery(state, wrapped_stswi,
                  {}, nullptr, &store_callbacks) == StepResult::Executed &&
              !state.exception_pending && state.pc == 0x3204U,
              "STSWI NB=0 completes 32-byte store from wrapped GPR sequence");
        std::array<std::uint8_t, 32> stored_bytes{};
        check(physical.read(0x2400U, stored_bytes) ==
                  onix360::memory::MemoryResult::Ok &&
              stored_bytes == std::array<std::uint8_t, 32>{
                  0x10U, 0x20U, 0x30U, 0x40U,
                  0x11U, 0x21U, 0x31U, 0x41U,
                  0x12U, 0x22U, 0x32U, 0x42U,
                  0x13U, 0x23U, 0x33U, 0x43U,
                  0x14U, 0x24U, 0x34U, 0x44U,
                  0x15U, 0x25U, 0x35U, 0x45U,
                  0x16U, 0x26U, 0x36U, 0x46U,
                  0x17U, 0x27U, 0x37U, 0x47U},
              "STSWI packs r30, r31, then r0-r5 into big-endian memory");

        onix360::memory::AddressSpace denied_store_space;
        check(denied_store_space.map_page(0xE0000000U, 0x3000U, 3U) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_store_space.map_page(0xE0001000U, 0x5000U, 1U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps writable then read-only pages for maximum STSWI fault");
        onix360::cpu::AddressSpaceMemoryBus denied_store_bus{
            &denied_store_space, &physical, &state};
        const auto denied_store_callbacks = denied_store_bus.callbacks();
        std::array<std::uint8_t, 16> prefix_before{};
        std::array<std::uint8_t, 16> prefix_after{};
        prefix_before.fill(0x5AU);
        check(physical.write(0x3FF0U, prefix_before) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds first physical page before denied STSWI continuation");
        state.reset(0x3220U);
        state.gpr[7] = 0xE0000FF0U;
        for (unsigned i = 0; i < 8U; ++i) {
            const unsigned reg = (30U + i) & 31U;
            state.gpr[reg] = 0xA0B0C000U + i;
        }
        check(execute_with_exception_delivery(state, wrapped_stswi,
                  {}, nullptr, &denied_store_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x3220U && state.dar == 0xE0001000U,
              "maximum-length STSWI delivers data-storage fault on read-only second page");
        check(physical.read(0x3FF0U, prefix_after) ==
                  onix360::memory::MemoryResult::Ok &&
              prefix_after == prefix_before,
              "failed 32-byte STSWI leaves writable first-page prefix unchanged");
    }


    // Indexed integer memory instructions calculate EA = RA + RB. Exercise
    // word/halfword loads and stores through the virtual memory bus, including
    // fault and alignment paths.
    {
        onix360::memory::AddressSpace indexed_space;
        check(indexed_space.map_page(0xF0000000U, 0x6000U, 3U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps indexed-access test page");
        onix360::cpu::AddressSpaceMemoryBus indexed_bus{
            &indexed_space, &physical, &state};
        const auto indexed_callbacks = indexed_bus.callbacks();
        const auto x_form = [](unsigned rt, unsigned ra, unsigned rb,
                               unsigned xo) {
            return (31U << 26U) | (rt << 21U) | (ra << 16U) |
                   (rb << 11U) | (xo << 1U);
        };
        const std::array<std::uint8_t, 4> word_seed{
            0x12U, 0x34U, 0x56U, 0x78U};
        const std::array<std::uint8_t, 2> half_seed{0xABU, 0xCDU};
        check(physical.write(0x6120U, word_seed) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0x6124U, half_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds indexed word and halfword operands");

        state.reset(0x3300U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x20U;
        state.gpr[6] = 0xFFFFFFFFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 23U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0x12345678U && state.pc == 0x3304U,
              "LWZX loads big-endian word from RA plus RB");

        state.reset(0x3310U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x24U;
        state.gpr[6] = 0xFFFFFFFFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 279U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0xABCDU && state.pc == 0x3314U,
              "LHZX loads big-endian halfword from RA plus RB");

        state.reset(0x3320U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x28U;
        state.gpr[6] = 0x89ABCDEFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 151U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.pc == 0x3324U,
              "STWX stores word at RA plus RB");
        std::array<std::uint8_t, 4> indexed_word{};
        check(physical.read(0x6128U, indexed_word) ==
                  onix360::memory::MemoryResult::Ok &&
              indexed_word == std::array<std::uint8_t, 4>{
                  0x89U, 0xABU, 0xCDU, 0xEFU},
              "STWX writes big-endian word to indexed effective address");

        state.reset(0x3330U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x2CU;
        state.gpr[6] = 0x1357U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 407U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.pc == 0x3334U,
              "STHX stores halfword at RA plus RB");
        std::array<std::uint8_t, 2> indexed_half{};
        check(physical.read(0x612CU, indexed_half) ==
                  onix360::memory::MemoryResult::Ok &&
              indexed_half == std::array<std::uint8_t, 2>{0x13U, 0x57U},
              "STHX writes big-endian halfword to indexed effective address");

        state.reset(0x3340U);
        state.gpr[4] = 0xF1000000U;
        state.gpr[5] = 0x20U;
        state.gpr[6] = 0xDEADBEEFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 23U),
                  {}, nullptr, &indexed_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x3340U && state.dar == 0xF1000020U &&
              state.gpr[6] == 0xDEADBEEFU,
              "faulting LWZX preserves destination and records indexed EA");

        state.reset(0x3350U);
        state.gpr[4] = 0xF1000000U;
        state.gpr[5] = 0x28U;
        state.gpr[6] = 0xAABBCCDDU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 151U),
                  {}, nullptr, &indexed_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x3350U && state.dar == 0xF1000028U &&
              state.gpr[6] == 0xAABBCCDDU,
              "faulting STWX records indexed EA without changing source GPR");

        state.reset(0x3360U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x21U;
        state.gpr[6] = 0xCAFEBABEU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 279U),
                  {}, nullptr, &indexed_callbacks) == StepResult::AlignmentFault &&
              state.exception_pending && state.pc == 0x600U &&
              state.srr0 == 0x3360U && state.dar == 0xF0000121U &&
              state.gpr[6] == 0xCAFEBABEU,
              "unaligned LHZX raises alignment exception and preserves destination");

        const std::array<std::uint8_t, 2> signed_half_seed{0x80U, 0x01U};
        const std::array<std::uint8_t, 1> byte_seed{0xE7U};
        check(physical.write(0x6130U, signed_half_seed) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0x6132U, byte_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds signed halfword and indexed byte operands");

        state.reset(0x3370U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x30U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 343U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0xFFFFFFFFFFFF8001ULL && state.pc == 0x3374U,
              "LHAX sign-extends indexed halfword into 64-bit GPR");

        state.reset(0x3380U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x32U;
        state.gpr[6] = 0xFFFFFFFFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 87U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0xE7U && state.pc == 0x3384U,
              "LBZX zero-extends indexed byte into destination GPR");

        state.reset(0x3390U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x33U;
        state.gpr[6] = 0x12345678U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 247U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[4] == 0xF0000133U && state.pc == 0x3394U,
              "STBUX stores indexed byte and updates base register");
        std::array<std::uint8_t, 1> indexed_byte{};
        check(physical.read(0x6133U, indexed_byte) ==
                  onix360::memory::MemoryResult::Ok &&
              indexed_byte[0] == 0x78U,
              "STBUX writes least-significant source byte");

        const std::array<std::uint8_t, 4> update_word_seed{
            0xCAU, 0xFEU, 0xBAU, 0xBEU};
        const std::array<std::uint8_t, 2> update_half_seed{
            0xBEU, 0xEFU};
        const std::array<std::uint8_t, 1> update_byte_seed{0xD3U};
        check(physical.write(0x6140U, update_word_seed) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0x6144U, update_byte_seed) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0x6146U, update_half_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds indexed update-form load operands");

        state.reset(0x33A0U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x40U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 55U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0xCAFEBABEU &&
              state.gpr[4] == 0xF0000140U && state.pc == 0x33A4U,
              "LWZUX loads word and updates RA to indexed effective address");

        state.reset(0x33B0U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x44U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 119U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0xD3U &&
              state.gpr[4] == 0xF0000144U && state.pc == 0x33B4U,
              "LBZUX zero-extends byte and updates RA");

        state.reset(0x33C0U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x46U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 311U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0xBEEFU &&
              state.gpr[4] == 0xF0000146U && state.pc == 0x33C4U,
              "LHZUX loads halfword and updates RA");

        state.reset(0x33D0U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x4CU;
        state.gpr[6] = 0x76543210U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 183U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[4] == 0xF000014CU && state.pc == 0x33D4U,
              "STWUX stores word and updates RA");
        std::array<std::uint8_t, 4> update_word{};
        check(physical.read(0x614CU, update_word) ==
                  onix360::memory::MemoryResult::Ok &&
              update_word == std::array<std::uint8_t, 4>{
                  0x76U, 0x54U, 0x32U, 0x10U},
              "STWUX writes big-endian word at indexed address");

        state.reset(0x33E0U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x52U;
        state.gpr[6] = 0xBEEFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 439U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[4] == 0xF0000152U && state.pc == 0x33E4U,
              "STHUX stores halfword and updates RA");
        std::array<std::uint8_t, 2> update_half{};
        check(physical.read(0x6152U, update_half) ==
                  onix360::memory::MemoryResult::Ok &&
              update_half == std::array<std::uint8_t, 2>{0xBEU, 0xEFU},
              "STHUX writes big-endian halfword at indexed address");

        state.reset(0x33F0U);
        state.gpr[4] = 0xF1000000U;
        state.gpr[5] = 0x40U;
        state.gpr[6] = 0xA5A5A5A5U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 183U),
                  {}, nullptr, &indexed_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.srr0 == 0x33F0U &&
              state.dar == 0xF1000040U && state.gpr[4] == 0xF1000000U &&
              state.gpr[6] == 0xA5A5A5A5U,
              "faulting STWUX preserves RA and source register");

        state.reset(0x3400U);
        state.gpr[4] = 0xF1000000U;
        state.gpr[5] = 0x40U;
        state.gpr[6] = 0xDEADBEEFU;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 55U),
                  {}, nullptr, &indexed_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.srr0 == 0x3400U &&
              state.dar == 0xF1000040U && state.gpr[4] == 0xF1000000U &&
              state.gpr[6] == 0xDEADBEEFU,
              "faulting LWZUX preserves base and destination registers");

        state.reset(0x3400U);
        state.gpr[4] = 0xF1000000U;
        state.gpr[5] = 0x48U;
        state.gpr[6] = 0x11223344U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 55U),
                  {}, nullptr, &indexed_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.srr0 == 0x3400U &&
              state.dar == 0xF1000048U && state.gpr[4] == 0xF1000000U &&
              state.gpr[6] == 0x11223344U,
              "faulting LWZUX preserves base and destination registers");

        state.reset(0x3410U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x49U;
        state.gpr[6] = 0x55667788U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 311U),
                  {}, nullptr, &indexed_callbacks) == StepResult::AlignmentFault &&
              state.exception_pending && state.srr0 == 0x3410U &&
              state.dar == 0xF0000149U && state.gpr[4] == 0xF0000100U &&
              state.gpr[6] == 0x55667788U,
              "misaligned LHZUX preserves base and destination registers");

        state.reset(0x3420U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x20U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(4, 4, 5, 55U),
                  {}, nullptr, &indexed_callbacks) ==
                  StepResult::UnsupportedInstruction &&
              !state.exception_pending && state.pc == 0x3420U &&
              state.gpr[4] == 0xF0000100U,
              "LWZUX rejects RA equal to RT without modifying architectural state");

        state.reset(0x3430U);
        state.gpr[5] = 0x20U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(6, 0, 5, 55U),
                  {}, nullptr, &indexed_callbacks) ==
                  StepResult::UnsupportedInstruction &&
              !state.exception_pending && state.pc == 0x3430U,
              "LWZUX rejects zero update base register");


    // Indexed byte-reversed word transfers must reverse byte order while
    // retaining the guest's big-endian register representation.
    {
        const std::array<std::uint8_t, 4> reversed_load_seed{
            0x11U, 0x22U, 0x33U, 0x44U};
        check(physical.write(0x6160U, reversed_load_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds indexed byte-reversed word load");

        state.reset(0x3400U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x60U;
        state.gpr[6] = 0U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 534U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.gpr[6] == 0x44332211U && state.pc == 0x3404U,
              "LWBRX reverses indexed word bytes into big-endian GPR value");

        state.reset(0x3410U);
        state.gpr[4] = 0xF0000100U;
        state.gpr[5] = 0x64U;
        state.gpr[6] = 0xA1B2C3D4U;
        check(execute_with_exception_delivery(state, x_form(6, 4, 5, 662U),
                  {}, nullptr, &indexed_callbacks) == StepResult::Executed &&
              state.pc == 0x3414U,
              "STWBRX completes indexed byte-reversed word store");
        std::array<std::uint8_t, 4> reversed_store{};
        check(physical.read(0x6164U, reversed_store) ==
                  onix360::memory::MemoryResult::Ok &&
              reversed_store == std::array<std::uint8_t, 4>{
                  0xD4U, 0xC3U, 0xB2U, 0xA1U},
              "STWBRX stores indexed word with reversed byte order");
    }

    }

    // Instruction fetch is separately permission-checked (execute bit = 4).
    check(address_space.map_page(0x80002000,0x4000,5U)==onix360::memory::MemoryResult::Ok,
          "maps readable executable code page");
    const std::array<std::uint8_t,4> nop{0x60,0x00,0x00,0x00};
    check(physical.write(0x4000,nop)==onix360::memory::MemoryResult::Ok,
          "writes synthetic instruction bytes to physical RAM");
    std::uint32_t fetched=0;
    check(fetch_virtual_instruction(0x80002000,callbacks,fetched)==StepResult::Executed &&
          fetched==0x60000000U,"fetches big-endian instruction through executable mapping");
    check(fetch_virtual_instruction(0x80001000,callbacks,fetched)==StepResult::MemoryFault,
          "rejects instruction fetch from non-executable page");
    state.reset(0x80001000);
    GuestMemoryAccessResult instruction_fetch_fault{};
    check(fetch_and_execute_with_exception_delivery(
              state, callbacks, &instruction_fetch_fault) == StepResult::MemoryFault &&
          state.exception_pending && state.pc==0x400U && state.srr0==0x80001000U,
          "instruction storage exception records faulting PC");
    check(instruction_fetch_fault.effective_address == 0x80001000U &&
              instruction_fetch_fault.length == 4U &&
              instruction_fetch_fault.access == onix360::memory::Access::Execute &&
              instruction_fetch_fault.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
          "instruction-storage diagnostic preserves execute access and page permission cause");

    // Segment N=1 must turn an otherwise executable-page fetch into the
    // architectural instruction-storage exception. Clearing N must recover.
    state.reset(0x80002000U);
    state.segment_registers[8] = segment_no_execute_mask;
    check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
              StepResult::MemoryFault &&
          state.exception_pending && state.pc == 0x400U &&
          state.srr0 == 0x80002000U,
          "segment N bit delivers instruction-storage exception at faulting PC");
    state.reset(0x80002000U);
    check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
              StepResult::Executed && !state.exception_pending &&
          state.pc == 0x80002004U,
          "clearing segment N restores guest instruction fetch and execution");

    // Full handler round-trip: instruction-storage exception, privileged
    // MTSR clears N, RFI restores SRR0/SRR1, then the original code resumes.
    {
        const auto mtsr_sr8_r20 =
            (31U << 26U) | (20U << 21U) | (8U << 16U) | (210U << 1U);
        const auto encode_be = [](std::uint32_t value) {
            return std::array<std::uint8_t, 4>{
                static_cast<std::uint8_t>(value >> 24U),
                static_cast<std::uint8_t>(value >> 16U),
                static_cast<std::uint8_t>(value >> 8U),
                static_cast<std::uint8_t>(value)};
        };
        const auto mtsr_bytes = encode_be(mtsr_sr8_r20);
        const auto rfi_bytes = encode_be(0x4C000064U);
        std::array<std::uint8_t, 8> handler{};
        std::copy(mtsr_bytes.begin(), mtsr_bytes.end(), handler.begin());
        std::copy(rfi_bytes.begin(), rfi_bytes.end(), handler.begin() + 4);
        const std::array<std::uint8_t, 4> resume_nop{0x60U, 0x00U, 0x00U, 0x00U};
        check(address_space.map_page(0x00000000U, 0x5000U, 5U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps executable exception-handler page");
        check(physical.write(0x5400U, handler) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0x4000U, resume_nop) ==
                  onix360::memory::MemoryResult::Ok,
              "writes MTSR/RFI handler and resume instruction");
        state.reset(0x80002000U);
        state.msr = 0x8000U;
        state.segment_registers[8] = segment_no_execute_mask;
        state.gpr[20] = 0U;
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x400U &&
              state.srr0 == 0x80002000U && state.srr1 == 0x8000U,
              "N-bit fault enters handler and saves interrupted PC/MSR");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed && state.segment_registers[8] == 0U &&
              state.pc == 0x404U && state.exception_pending,
              "exception handler clears segment N with privileged MTSR");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed && state.pc == 0x80002000U &&
              state.msr == 0x8000U && !state.exception_pending &&
              state.segment_registers[8] == 0U,
              "RFI restores PC/MSR and retains handler-updated segment state");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed && state.pc == 0x80002004U &&
              !state.exception_pending,
              "guest resumes instruction fetch after N-bit exception handler");

        // Indexed handler repairs SR8, temporarily changes SR9, restores
        // SR9 explicitly, then returns. This checks handler state hygiene
        // without re-enabling N on the segment containing the resume PC.
        const auto encode_mtsrin = [](unsigned rt, unsigned rb) {
            return (31U << 26U) | (rt << 21U) | (rb << 11U) |
                   (242U << 1U);
        };
        const auto mtsrin_sr8 = encode_be(encode_mtsrin(20U, 21U));
        const auto mtsrin_sr9_temporary = encode_be(encode_mtsrin(23U, 22U));
        const auto mtsrin_sr9_restore = encode_be(encode_mtsrin(24U, 22U));
        std::array<std::uint8_t, 16> indexed_handler{};
        std::copy(mtsrin_sr8.begin(), mtsrin_sr8.end(), indexed_handler.begin());
        std::copy(mtsrin_sr9_temporary.begin(), mtsrin_sr9_temporary.end(),
                  indexed_handler.begin() + 4);
        std::copy(mtsrin_sr9_restore.begin(), mtsrin_sr9_restore.end(),
                  indexed_handler.begin() + 8);
        std::copy(rfi_bytes.begin(), rfi_bytes.end(), indexed_handler.begin() + 12);
        check(physical.write(0x5400U, indexed_handler) ==
                  onix360::memory::MemoryResult::Ok,
              "writes indexed MTSRIN repair/save-restore/RFI handler");
        state.reset(0x80002000U);
        state.msr = 0x8000U;
        state.segment_registers[8] = segment_no_execute_mask;
        state.segment_registers[9] = 0x009ABCDEU;
        state.gpr[20] = 0U;
        state.gpr[21] = 0x80000000U;
        state.gpr[22] = 0x90000000U;
        state.gpr[23] = 0x00999999U;
        state.gpr[24] = 0x009ABCDEU;
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x400U &&
              state.srr0 == 0x80002000U,
              "indexed save-restore scenario enters instruction-storage handler");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed &&
              state.segment_registers[8] == 0U && state.pc == 0x404U,
              "handler MTSRIN clears N in SR8 selected by RB");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed &&
              state.segment_registers[9] == 0x00999999U && state.pc == 0x408U,
              "handler MTSRIN applies temporary SR9 state");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed &&
              state.segment_registers[9] == 0x009ABCDEU && state.pc == 0x40CU,
              "handler MTSRIN restores saved SR9 value before RFI");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed &&
              state.pc == 0x80002000U && state.msr == 0x8000U &&
              !state.exception_pending && state.segment_registers[8] == 0U &&
              state.segment_registers[9] == 0x009ABCDEU,
              "RFI returns with repaired SR8 and original SR9 context");
        check(fetch_and_execute_with_exception_delivery(state, callbacks) ==
                  StepResult::Executed &&
              state.pc == 0x80002004U && !state.exception_pending,
              "guest resumes fetch after indexed save-restore/RFI recovery");
    }
    // Hashed-translation misses must reach the architectural data-storage
    // exception path with the original effective address in DAR.
    {
        onix360::memory::PhysicalMemory htab_ram(1U << 20U);
        onix360::memory::AddressSpace fallback_space;
        onix360::memory::PowerPcHashedPageTable guest_htab;
        check(guest_htab.configure(0x10000U, 1024U, htab_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "configures guest HTAB for exception-delivery integration");
        XenonThreadState htab_state{};
        htab_state.reset(0x8100U);
        htab_state.segment_registers[0] = 0x12345U;
        htab_state.gpr[4] = 0x1234U;
        onix360::cpu::AddressSpaceMemoryBus htab_bus{
            &fallback_space, &htab_ram, &htab_state, &guest_htab};
        const auto htab_callbacks = htab_bus.callbacks();
        check(execute_with_exception_delivery(
                  htab_state, d_form(32, 5, 4, 0), {}, nullptr,
                  &htab_callbacks) == StepResult::MemoryFault,
              "unmapped hashed-translation load reports memory fault");
        check(htab_state.exception_pending && htab_state.pc == 0x300U &&
                  htab_state.srr0 == 0x8100U && htab_state.dar == 0x1234U,
              "hashed-translation miss delivers data-storage exception with EA in DAR");
    }

    // End-to-end segment Ks/Kp permissions must reach architectural
    // data-storage exceptions through real guest load/store instructions.
    {
        onix360::memory::PhysicalMemory segment_ram(0x100000U);
        onix360::memory::PowerPcHashedPageTable segment_table;
        constexpr std::uint32_t segment_vsid = 0x345678U;
        constexpr std::uint64_t writable_ea = 0xD0000100ULL;
        constexpr std::uint64_t denied_ea = 0xD0001100ULL;
        check(segment_table.configure(0x10000U, 1024U, segment_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              segment_table.insert(segment_vsid, writable_ea, 0x30000U, 1U,
                                   segment_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              segment_table.insert(segment_vsid, denied_ea, 0x31000U, 0U,
                                   segment_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "installs HTAB pages for integrated segment-key exception tests");
        const std::array<std::uint8_t,4> initial_word{
            0x11U,0x22U,0x33U,0x44U};
        check(segment_ram.write(0x30100U, initial_word) ==
                  onix360::memory::MemoryResult::Ok &&
              segment_ram.write(0x31100U, initial_word) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds physical words for segment-key exception tests");

        XenonThreadState segment_state{};
        segment_state.reset(0x3380U);
        segment_state.segment_registers[13] =
            segment_vsid | onix360::cpu::segment_key_supervisor_mask;
        segment_state.gpr[6] = static_cast<std::uint32_t>(writable_ea);
        segment_state.gpr[3] = 0xA1B2C3D4U;
        onix360::cpu::AddressSpaceMemoryBus segment_bus{
            nullptr, &segment_ram, &segment_state, &segment_table};
        const auto segment_callbacks = segment_bus.callbacks();
        const auto original_word = initial_word;
        check(execute_with_exception_delivery(segment_state,
                  d_form(36U, 3U, 6U, 0U), {}, nullptr,
                  &segment_callbacks) == StepResult::MemoryFault &&
              segment_state.exception_pending && segment_state.pc == 0x300U &&
              segment_state.srr0 == 0x3380U &&
              segment_state.dar == writable_ea &&
              segment_state.gpr[3] == 0xA1B2C3D4U,
              "supervisor Ks with PP=01 raises a store data-storage exception");
        std::array<std::uint8_t,4> after_supervisor_store{};
        check(segment_ram.read(0x30100U, after_supervisor_store) ==
                  onix360::memory::MemoryResult::Ok &&
              after_supervisor_store == original_word,
              "Ks-denied guest store leaves physical memory unchanged");

        // In problem state Kp is selected instead of Ks. With Kp clear,
        // PP=01 permits the same store that supervisor Ks rejected.
        segment_state.reset(0x33A0U);
        segment_state.msr = (1ULL << 14U);
        segment_state.segment_registers[13] = segment_vsid;
        segment_state.gpr[6] = static_cast<std::uint32_t>(writable_ea);
        segment_state.gpr[3] = 0x55667788U;
        check(execute_with_exception_delivery(segment_state,
                  d_form(36U, 3U, 6U, 0U), {}, nullptr,
                  &segment_callbacks) == StepResult::Executed &&
              !segment_state.exception_pending &&
              segment_state.pc == 0x33A4U,
              "problem-state Kp=0 permits PP=01 guest store");
        std::array<std::uint8_t,4> after_user_store{};
        check(segment_ram.read(0x30100U, after_user_store) ==
                  onix360::memory::MemoryResult::Ok &&
              after_user_store == std::array<std::uint8_t,4>{
                  0x55U,0x66U,0x77U,0x88U},
              "Kp-authorized guest store updates the mapped physical word");

        // Kp set with PP=00 denies reads in problem state and must preserve
        // the destination GPR while recording the effective address in DAR.
        segment_state.reset(0x33C0U);
        segment_state.msr = (1ULL << 14U);
        segment_state.segment_registers[13] =
            segment_vsid | onix360::cpu::segment_key_problem_mask;
        segment_state.gpr[6] = static_cast<std::uint32_t>(denied_ea);
        segment_state.gpr[4] = 0xDEADBEEFU;
        check(execute_with_exception_delivery(segment_state,
                  d_form(32U, 4U, 6U, 0U), {}, nullptr,
                  &segment_callbacks) == StepResult::MemoryFault &&
              segment_state.exception_pending && segment_state.pc == 0x300U &&
              segment_state.srr0 == 0x33C0U &&
              segment_state.dar == denied_ea &&
              segment_state.gpr[4] == 0xDEADBEEFU,
              "problem-state Kp with PP=00 raises a load data-storage exception");
    }

    // LMW/STMW are scalar word transfers, but their register window can
    // cross a virtual page. Verify that the bus gathers/scatters noncontiguous
    // physical frames and that a later-page fault is delivered precisely.
    {
        onix360::memory::AddressSpace multi_space;
        check(multi_space.map_page(0xC0000000U, 0xA000U, 3U) ==
                  onix360::memory::MemoryResult::Ok &&
              multi_space.map_page(0xC0001000U, 0xC000U, 3U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps noncontiguous readable/writable pages for LMW/STMW");
        onix360::cpu::AddressSpaceMemoryBus multi_bus{
            &multi_space, &physical, &state};
        const auto multi_callbacks = multi_bus.callbacks();
        const std::array<std::uint8_t, 8> multi_seed{
            0x10U, 0x20U, 0x30U, 0x40U, 0x50U, 0x60U, 0x70U, 0x80U};
        check(physical.write(0xAFFCU,
                  std::span<const std::uint8_t>(multi_seed).first(4U)) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.write(0xC000U,
                  std::span<const std::uint8_t>(multi_seed).subspan(4U)) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds LMW window across two physical frames");

        state.reset(0x31E0U);
        state.gpr[6] = 0xC0001000U;
        const auto lmw_cross_page =
            d_form(46U, 30U, 6U, 0xFFFCU);
        check(execute_with_exception_delivery(state, lmw_cross_page,
                  {}, nullptr, &multi_callbacks) == StepResult::Executed &&
              state.gpr[30] == 0x10203040U &&
              state.gpr[31] == 0x50607080U &&
              state.pc == 0x31E4U,
              "LMW loads GPR30-GPR31 across noncontiguous virtual pages");

        state.gpr[30] = 0xA1B2C3D4U;
        state.gpr[31] = 0xE5F60718U;
        check(execute_with_exception_delivery(state,
                  d_form(47U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &multi_callbacks) == StepResult::Executed,
              "STMW stores GPR30-GPR31 across noncontiguous virtual pages");
        std::array<std::uint8_t, 4> multi_first{}, multi_second{};
        check(physical.read(0xAFFCU, multi_first) ==
                  onix360::memory::MemoryResult::Ok &&
              physical.read(0xC000U, multi_second) ==
                  onix360::memory::MemoryResult::Ok &&
              multi_first == std::array<std::uint8_t,4>{
                  0xA1U,0xB2U,0xC3U,0xD4U} &&
              multi_second == std::array<std::uint8_t,4>{
                  0xE5U,0xF6U,0x07U,0x18U},
              "STMW scatters both big-endian words to their mapped frames");

        onix360::memory::AddressSpace denied_multi_space;
        check(denied_multi_space.map_page(0xD0000000U, 0xA000U, 3U) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_multi_space.map_page(0xD0001000U, 0xC000U, 4U) ==
                  onix360::memory::MemoryResult::Ok,
              "maps LMW first page readable and second page inaccessible");
        onix360::cpu::AddressSpaceMemoryBus denied_multi_bus{
            &denied_multi_space, &physical, &state};
        const auto denied_multi_callbacks = denied_multi_bus.callbacks();
        state.reset(0x3200U);
        state.gpr[6] = 0xD0001000U;
        state.gpr[30] = 0xAAAAAAAAU;
        state.gpr[31] = 0xBBBBBBBBU;
        check(execute_with_exception_delivery(state,
                  d_form(46U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &denied_multi_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x3200U && state.dar == 0xD0001000U &&
              state.gpr[30] == 0xAAAAAAAAU &&
              state.gpr[31] == 0xBBBBBBBBU,
              "cross-page LMW fault preserves the complete destination window");

        const std::array<std::uint8_t, 4> protected_prefix{
            0x31U, 0x42U, 0x53U, 0x64U};
        std::array<std::uint8_t, 4> protected_observed{};
        check(physical.write(0xAFFCU, protected_prefix) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds first STMW page before denied second page");
        state.reset(0x3220U);
        state.gpr[6] = 0xD0001000U;
        state.gpr[30] = 0x01020304U;
        state.gpr[31] = 0x05060708U;
        check(execute_with_exception_delivery(state,
                  d_form(47U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &denied_multi_callbacks) == StepResult::MemoryFault &&
              state.exception_pending && state.pc == 0x300U &&
              state.srr0 == 0x3220U && state.dar == 0xD0001000U &&
              state.gpr[30] == 0x01020304U &&
              state.gpr[31] == 0x05060708U,
              "cross-page STMW permission fault preserves source registers");
        check(physical.read(0xAFFCU, protected_observed) ==
                  onix360::memory::MemoryResult::Ok &&
              protected_observed == protected_prefix,
              "cross-page STMW permission fault leaves first physical frame unchanged");
    }

    // Exercise LMW/STMW through the Xenon hashed-page-table walker itself.
    // The two adjacent effective pages deliberately map to unrelated frames.
    {
        onix360::memory::PhysicalMemory hashed_ram(0x200000U);
        onix360::memory::AddressSpace unused_space;
        onix360::memory::PowerPcHashedPageTable hashed_table;
        check(hashed_table.configure(0x10000U, 1024U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB for LMW/STMW cross-page integration");
        constexpr std::uint32_t hashed_vsid = 0x654321U;
        constexpr std::uint64_t hashed_ea = 0xC0000000ULL;
        check(hashed_table.insert(hashed_vsid, hashed_ea, 0x30000U, 2U,
                                  hashed_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              hashed_table.insert(hashed_vsid, hashed_ea + 0x1000U,
                                  0x50000U, 2U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps adjacent HTAB pages to noncontiguous writable physical frames");
        XenonThreadState hashed_state{};
        hashed_state.reset(0x3300U);
        hashed_state.segment_registers[12] = hashed_vsid;
        onix360::cpu::AddressSpaceMemoryBus hashed_bus{
            nullptr, &hashed_ram, &hashed_state, &hashed_table};
        const auto hashed_callbacks = hashed_bus.callbacks();
        const std::array<std::uint8_t, 8> hashed_seed{
            0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U, 0x77U, 0x88U};
        check(hashed_ram.write(0x30FFCU,
                  std::span<const std::uint8_t>(hashed_seed).first(4U)) ==
                  onix360::memory::MemoryResult::Ok &&
              hashed_ram.write(0x50000U,
                  std::span<const std::uint8_t>(hashed_seed).subspan(4U)) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds hashed LMW data across noncontiguous physical frames");
        hashed_state.gpr[6] = 0xC0001000U;
        check(execute_with_exception_delivery(hashed_state,
                  d_form(46U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &hashed_callbacks) == StepResult::Executed &&
              hashed_state.gpr[30] == 0x11223344U &&
              hashed_state.gpr[31] == 0x55667788U &&
              hashed_state.pc == 0x3304U,
              "LMW reads GPR30-GPR31 across noncontiguous HTAB mappings");
        const auto lmw_first_pte = hashed_table.lookup(
            hashed_vsid, hashed_ea, hashed_ram);
        const auto lmw_second_pte = hashed_table.lookup(
            hashed_vsid, hashed_ea + 0x1000U, hashed_ram);
        std::array<std::uint8_t, 4> lmw_first_pte1{}, lmw_second_pte1{};
        check(lmw_first_pte.result == onix360::memory::MemoryResult::Ok &&
              lmw_second_pte.result == onix360::memory::MemoryResult::Ok &&
              hashed_ram.read(lmw_first_pte.pte_address + 4U, lmw_first_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              hashed_ram.read(lmw_second_pte.pte_address + 4U, lmw_second_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              (lmw_first_pte1[2] & 0x0CU) == 0x08U &&
              (lmw_second_pte1[2] & 0x0CU) == 0x08U,
              "successful cross-page LMW sets referenced but not changed bits on both PTEs");

        hashed_state.gpr[30] = 0xA1B2C3D4U;
        hashed_state.gpr[31] = 0xE5F60718U;
        check(execute_with_exception_delivery(hashed_state,
                  d_form(47U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &hashed_callbacks) == StepResult::Executed,
              "STMW writes GPR30-GPR31 across noncontiguous HTAB mappings");
        std::array<std::uint8_t, 4> hashed_first{}, hashed_second{};
        check(hashed_ram.read(0x30FFCU, hashed_first) ==
                  onix360::memory::MemoryResult::Ok &&
              hashed_ram.read(0x50000U, hashed_second) ==
                  onix360::memory::MemoryResult::Ok &&
              hashed_first == std::array<std::uint8_t, 4>{
                  0xA1U, 0xB2U, 0xC3U, 0xD4U} &&
              hashed_second == std::array<std::uint8_t, 4>{
                  0xE5U, 0xF6U, 0x07U, 0x18U},
              "STMW scatters big-endian words through HTAB page translations");
        const auto stmw_first_pte = hashed_table.lookup(
            hashed_vsid, hashed_ea, hashed_ram);
        const auto stmw_second_pte = hashed_table.lookup(
            hashed_vsid, hashed_ea + 0x1000U, hashed_ram);
        std::array<std::uint8_t, 4> stmw_first_pte1{}, stmw_second_pte1{};
        check(stmw_first_pte.result == onix360::memory::MemoryResult::Ok &&
              stmw_second_pte.result == onix360::memory::MemoryResult::Ok &&
              hashed_ram.read(stmw_first_pte.pte_address + 4U, stmw_first_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              hashed_ram.read(stmw_second_pte.pte_address + 4U, stmw_second_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              (stmw_first_pte1[2] & 0x0CU) == 0x0CU &&
              (stmw_second_pte1[2] & 0x0CU) == 0x0CU,
              "successful cross-page STMW sets referenced and changed bits on both PTEs");

        // Configure selects HTAB storage but does not clear PTEs left by
        // the preceding successful STMW test, so isolate this missing-PTE case.
        std::vector<std::uint8_t> cleared_htab_storage(0x10000U, 0U);
        check(hashed_ram.write_backing(0x10000U, cleared_htab_storage) ==
                  onix360::memory::MemoryResult::Ok,
              "clears reused HTAB storage before missing-second-PTE regression");
        // A missing second PTE must fault before LMW publishes even the
        // first word already readable from the first physical frame.
        onix360::memory::PowerPcHashedPageTable missing_second_table;
        check(missing_second_table.configure(0x10000U, 1024U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              missing_second_table.insert(hashed_vsid, hashed_ea,
                  0x30000U, 2U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps only the first HTAB page for LMW missing-PTE regression");
        const std::array<std::uint8_t, 4> readable_lmw_prefix{
            0xDEU, 0xADU, 0xBEU, 0xEFU};
        check(hashed_ram.write(0x30FFCU, readable_lmw_prefix) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds readable first HTAB page before missing second PTE");
        XenonThreadState missing_second_state{};
        missing_second_state.reset(0x3320U);
        missing_second_state.segment_registers[12] = hashed_vsid;
        missing_second_state.gpr[6] = 0xC0001000U;
        missing_second_state.gpr[30] = 0xAAAAAAAAU;
        missing_second_state.gpr[31] = 0xBBBBBBBBU;
        onix360::cpu::AddressSpaceMemoryBus missing_second_bus{
            nullptr, &hashed_ram, &missing_second_state, &missing_second_table};
        const auto missing_second_callbacks = missing_second_bus.callbacks();
        check(execute_with_exception_delivery(missing_second_state,
                  d_form(46U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &missing_second_callbacks) == StepResult::MemoryFault &&
              missing_second_state.exception_pending &&
              missing_second_state.pc == 0x300U &&
              missing_second_state.srr0 == 0x3320U &&
              missing_second_state.dar == 0xC0001000U &&
              missing_second_state.gpr[30] == 0xAAAAAAAAU &&
              missing_second_state.gpr[31] == 0xBBBBBBBBU,
              "HTAB missing second-page LMW fault preserves entire GPR destination window");

        onix360::memory::PowerPcHashedPageTable denied_table;
        check(denied_table.configure(0x10000U, 1024U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_table.insert(hashed_vsid, hashed_ea, 0x30000U, 2U,
                                  hashed_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_table.insert(hashed_vsid, hashed_ea + 0x1000U,
                                  0x50000U, 3U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps HTAB first page writable and second page store-protected");
        XenonThreadState denied_state{};
        denied_state.reset(0x3340U);
        denied_state.segment_registers[12] = hashed_vsid;
        denied_state.gpr[6] = 0xC0001000U;
        denied_state.gpr[30] = 0x01020304U;
        denied_state.gpr[31] = 0x05060708U;
        onix360::cpu::AddressSpaceMemoryBus denied_bus{
            nullptr, &hashed_ram, &denied_state, &denied_table};
        const auto denied_callbacks = denied_bus.callbacks();
        const std::array<std::uint8_t, 4> before_denied{
            0xCAU, 0xFEU, 0xBAU, 0xBEU};
        std::array<std::uint8_t, 4> after_denied{};
        check(hashed_ram.write(0x30FFCU, before_denied) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds first HTAB frame before second-page store denial");
        check(execute_with_exception_delivery(denied_state,
                  d_form(47U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &denied_callbacks) == StepResult::MemoryFault &&
              denied_state.exception_pending && denied_state.pc == 0x300U &&
              denied_state.srr0 == 0x3340U &&
              denied_state.dar == 0xC0001000U &&
              denied_state.gpr[30] == 0x01020304U &&
              denied_state.gpr[31] == 0x05060708U,
              "HTAB second-page STMW permission fault preserves exception and GPR state");
        check(hashed_ram.read(0x30FFCU, after_denied) ==
                  onix360::memory::MemoryResult::Ok &&
              after_denied == before_denied,
              "HTAB second-page STMW denial leaves first physical frame unchanged");

        // A failed cross-page operation must not set R/C on the first PTE
        // merely because it was inspected during the all-pages preflight.
        const auto first_write_pte = denied_table.lookup(
            hashed_vsid, hashed_ea, hashed_ram);
        std::uint32_t first_write_pte1{};
        check(first_write_pte.result == onix360::memory::MemoryResult::Ok &&
              hashed_ram.read_u32_be(first_write_pte.pte_address + 4U,
                  first_write_pte1) == onix360::memory::MemoryResult::Ok &&
              (first_write_pte1 & 0x0C00U) == 0U,
              "HTAB failed STMW preflight leaves first PTE R/C bits clear");

        onix360::memory::PowerPcHashedPageTable denied_read_table;
        check(denied_read_table.configure(0x10000U, 1024U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_read_table.insert(hashed_vsid, hashed_ea, 0x30000U, 2U,
                                       hashed_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_read_table.insert(hashed_vsid, hashed_ea + 0x1000U,
                                       0x50000U, 0U, hashed_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps HTAB second page with supervisor-key read protection");
        XenonThreadState denied_read_state{};
        denied_read_state.reset(0x3360U);
        denied_read_state.segment_registers[12] =
            hashed_vsid | onix360::cpu::segment_key_supervisor_mask;
        denied_read_state.gpr[6] = 0xC0001000U;
        denied_read_state.gpr[30] = 0xAAAAAAAAU;
        denied_read_state.gpr[31] = 0xBBBBBBBBU;
        onix360::cpu::AddressSpaceMemoryBus denied_read_bus{
            nullptr, &hashed_ram, &denied_read_state, &denied_read_table};
        const auto denied_read_callbacks = denied_read_bus.callbacks();
        check(execute_with_exception_delivery(denied_read_state,
                  d_form(46U, 30U, 6U, 0xFFFCU), {}, nullptr,
                  &denied_read_callbacks) == StepResult::MemoryFault &&
              denied_read_state.exception_pending &&
              denied_read_state.pc == 0x300U &&
              denied_read_state.srr0 == 0x3360U &&
              denied_read_state.dar == 0xC0001000U &&
              denied_read_state.gpr[30] == 0xAAAAAAAAU &&
              denied_read_state.gpr[31] == 0xBBBBBBBBU,
              "HTAB second-page LMW read denial preserves destination GPRs");
        const auto first_read_pte = denied_read_table.lookup(
            hashed_vsid, hashed_ea, hashed_ram);
        std::uint32_t first_read_pte1{};
        check(first_read_pte.result == onix360::memory::MemoryResult::Ok &&
              hashed_ram.read_u32_be(first_read_pte.pte_address + 4U,
                  first_read_pte1) == onix360::memory::MemoryResult::Ok &&
              (first_read_pte1 & 0x08U) == 0U,
              "HTAB failed LMW preflight leaves first PTE reference bit clear");
    }

    // RFI restores the saved instruction address and machine state,
    // then clears the pending exception marker.
    state.reset(0x700U);
    state.srr0 = 0x12345678U;
    state.srr1 = 0x0000000000009030ULL;
    state.msr = 0;
    state.exception_pending = true;
    state.exception_vector = 0x300U;
    check(execute_with_exception_delivery(state, 0x4C000064U) == StepResult::Executed,
          "RFI instruction executes from exception handler");
    check(state.pc == 0x12345678U && state.msr == 0x9030U,
          "RFI restores SRR0 into PC and SRR1 into MSR");
    check(!state.exception_pending && state.exception_vector == 0,
          "RFI clears pending exception state");

    // RFI is privileged. In problem state it must deliver a program
    // exception without consuming or restoring the saved exception context.
    state.reset(0x900U);
    state.msr = std::uint64_t{1} << 14U;
    state.srr0 = 0x12345678U;
    state.srr1 = 0x0000000000009030ULL;
    state.exception_pending = true;
    state.exception_vector = 0x300U;
    check(execute_with_exception_delivery(state, 0x4C000064U) ==
              StepResult::ProgramException,
          "problem-state RFI raises a program exception");
    check(state.pc == 0x700U && state.srr0 == 0x900U &&
          state.srr1 == (std::uint64_t{1} << 14U) &&
          state.exception_vector == 0x700U && state.exception_pending,
          "unprivileged RFI preserves old context and enters program vector");

    // Synchronous exceptions can occur while an exception handler is active.
    // SRR0/SRR1 are a single architectural save pair, not a nested stack.
    state.reset(0x500U);
    state.msr = 0U;
    state.srr0 = 0x12345678U;
    state.srr1 = 0x9030U;
    state.exception_pending = true;
    state.exception_vector = 0x400U;
    check(execute_with_exception_delivery(state, 0x44000002U) ==
              StepResult::Executed &&
          state.exception_pending && state.pc == 0xC00U &&
          state.exception_vector == 0xC00U && state.srr0 == 0x504U &&
          state.srr1 == 0U,
          "nested system call replaces shared SRR0/SRR1 with handler context");
    check(execute_with_exception_delivery(state, 0x4C000064U) ==
              StepResult::Executed &&
          !state.exception_pending && state.pc == 0x504U && state.msr == 0U,
          "RFI returns from nested synchronous exception to handler continuation");

    // A handler can software-stack the architectural save pair in GPRs,
    // survive a nested SC, restore the original pair, and RFI to the guest.
    const auto spr_instruction = [](unsigned xo, unsigned reg, unsigned spr) {
        return (31U << 26U) | (reg << 21U) |
               ((spr & 0x1FU) << 16U) |
               (((spr >> 5U) & 0x1FU) << 11U) | (xo << 1U);
    };
    state.reset(0x600U);
    state.msr = 0U;
    state.srr0 = 0x81234560U;
    state.srr1 = 0x00009030U;
    state.dar = 0xDEADBEEFU;
    state.exception_pending = true;
    state.exception_vector = 0x400U;
    check(execute_with_exception_delivery(state, spr_instruction(339U, 20U, 26U)) ==
              StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(339U, 21U, 27U)) ==
              StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(339U, 22U, 19U)) ==
              StepResult::Executed &&
          state.gpr[20] == 0x81234560U && state.gpr[21] == 0x9030U &&
          state.gpr[22] == 0xDEADBEEFU,
          "handler saves SRR0 SRR1 and DAR into software context registers");
    check(execute_with_exception_delivery(state, 0x44000002U) ==
              StepResult::Executed &&
          state.pc == 0xC00U && state.srr0 == 0x610U &&
          state.srr1 == 0U && state.dar == 0U,
          "nested SC overwrites hardware exception save registers");
    check(execute_with_exception_delivery(state, spr_instruction(467U, 20U, 26U)) ==
              StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(467U, 21U, 27U)) ==
              StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(467U, 22U, 19U)) ==
              StepResult::Executed &&
          state.srr0 == 0x81234560U && state.srr1 == 0x9030U &&
          state.dar == 0xDEADBEEFU,
          "handler restores saved SRR0 SRR1 and DAR after nested exception");
    check(execute_with_exception_delivery(state, 0x4C000064U) ==
              StepResult::Executed &&
          !state.exception_pending && state.pc == 0x81234560U &&
          state.msr == 0x9030U && state.dar == 0xDEADBEEFU,
          "RFI resumes original guest context after software exception stacking");

    // Repeat the save/restore using guest memory and real D-form stores/loads,
    // rather than keeping the exception frame only in host-side GPR state.
    std::array<std::uint8_t, 12> software_exception_stack{};
    state.reset(0x700U);
    state.msr = 0U;
    state.srr0 = 0x81234560U;
    state.srr1 = 0x00009030U;
    state.dar = 0xDEADBEEFU;
    state.exception_pending = true;
    state.exception_vector = 0x400U;
    check(execute_with_exception_delivery(state, spr_instruction(339U, 20U, 26U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, d_form(36U, 20U, 0U, 0U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(339U, 21U, 27U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, d_form(36U, 21U, 0U, 4U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(339U, 22U, 19U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, d_form(36U, 22U, 0U, 8U),
              software_exception_stack) == StepResult::Executed,
          "handler writes SRR0 SRR1 and DAR to guest exception-frame memory");
    check(software_exception_stack[0] == 0x81U &&
          software_exception_stack[1] == 0x23U &&
          software_exception_stack[2] == 0x45U &&
          software_exception_stack[3] == 0x60U &&
          software_exception_stack[4] == 0x00U &&
          software_exception_stack[5] == 0x00U &&
          software_exception_stack[6] == 0x90U &&
          software_exception_stack[7] == 0x30U &&
          software_exception_stack[8] == 0xDEU &&
          software_exception_stack[9] == 0xADU &&
          software_exception_stack[10] == 0xBEU &&
          software_exception_stack[11] == 0xEFU,
          "guest exception frame stores all three saved SPR values in big-endian order");
    check(execute_with_exception_delivery(state, 0x44000002U,
              software_exception_stack) == StepResult::Executed &&
          state.pc == 0xC00U && state.srr0 == 0x71CU &&
          state.srr1 == 0U && state.dar == 0U,
          "nested SC replaces hardware save registers after memory frame is saved");
    check(execute_with_exception_delivery(state, d_form(32U, 20U, 0U, 0U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(467U, 20U, 26U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, d_form(32U, 21U, 0U, 4U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(467U, 21U, 27U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, d_form(32U, 22U, 0U, 8U),
              software_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, spr_instruction(467U, 22U, 19U),
              software_exception_stack) == StepResult::Executed &&
          state.srr0 == 0x81234560U && state.srr1 == 0x9030U &&
          state.dar == 0xDEADBEEFU,
          "handler reloads software exception frame and restores SRR0 SRR1 DAR");
    check(execute_with_exception_delivery(state, 0x4C000064U,
              software_exception_stack) == StepResult::Executed &&
          !state.exception_pending && state.pc == 0x81234560U &&
          state.msr == 0x9030U && state.dar == 0xDEADBEEFU,
          "RFI resumes guest context restored from guest exception-frame memory");

    // A software handler validates every page of its complete exception frame
    // before issuing any STW. This supports non-contiguous physical mappings.
    {
        using onix360::memory::Access;
        using onix360::memory::MemoryResult;
        onix360::memory::AddressSpace stack_space;
        check(stack_space.map_page(0xF1000000U, 0x6000U, 3U) == MemoryResult::Ok &&
              stack_space.map_page(0xF1001000U, 0x9000U, 1U) == MemoryResult::Ok,
              "maps exception stack across non-contiguous writable/read-only pages");
        onix360::cpu::AddressSpaceMemoryBus stack_bus{
            &stack_space, &physical, &state};
        const auto stack_callbacks = stack_bus.callbacks();
        const auto validate_frame = [&](std::uint64_t address, std::size_t length) {
            constexpr std::uint64_t page_size = 4096U;
            while (length != 0U) {
                const auto offset = address & (page_size - 1U);
                const auto chunk = std::min<std::size_t>(
                    length, static_cast<std::size_t>(page_size - offset));
                if (stack_space.translate(address, Access::Write, physical).result !=
                    MemoryResult::Ok) return false;
                address += chunk;
                length -= chunk;
            }
            return true;
        };
        const std::array<std::uint8_t, 4> first_page_seed{
            0xA5U, 0xA5U, 0xA5U, 0xA5U};
        check(physical.write(0x6FFCU, first_page_seed) == MemoryResult::Ok,
              "seeds first physical exception-stack page");
        state.reset(0x780U);
        state.gpr[20] = 0x81234560U;
        state.gpr[21] = 0x00009030U;
        state.gpr[22] = 0xDEADBEEFU;
        state.gpr[23] = 0xF1000FF8U;
        check(!validate_frame(state.gpr[23], 12U),
              "preflight rejects frame when its second virtual page is read-only");
        std::array<std::uint8_t, 4> stack_prefix_observed{};
        check(physical.read(0x6FFCU, stack_prefix_observed) == MemoryResult::Ok &&
              stack_prefix_observed == first_page_seed,
              "failed full-frame preflight preserves first-page bytes");

        check(stack_space.map_page(0xF1001000U, 0x9000U, 3U) == MemoryResult::Ok,
              "remaps second exception-stack page writable");
        check(validate_frame(state.gpr[23], 12U),
              "preflight accepts complete frame across non-contiguous writable pages");
        check(execute_with_exception_delivery(state, d_form(36U, 20U, 23U, 0U),
                  {}, nullptr, &stack_callbacks) == StepResult::Executed &&
              execute_with_exception_delivery(state, d_form(36U, 21U, 23U, 4U),
                  {}, nullptr, &stack_callbacks) == StepResult::Executed &&
              execute_with_exception_delivery(state, d_form(36U, 22U, 23U, 8U),
                  {}, nullptr, &stack_callbacks) == StepResult::Executed,
              "validated exception frame stores across non-contiguous physical pages");
        std::array<std::uint8_t, 8> frame_first{};
        std::array<std::uint8_t, 4> frame_second{};
        check(physical.read(0x6FF8U, frame_first) == MemoryResult::Ok &&
              physical.read(0x9000U, frame_second) == MemoryResult::Ok &&
              frame_first == std::array<std::uint8_t, 8>{
                  0x81U, 0x23U, 0x45U, 0x60U, 0x00U, 0x00U, 0x90U, 0x30U} &&
              frame_second == std::array<std::uint8_t, 4>{
                  0xDEU, 0xADU, 0xBEU, 0xEFU},
              "exception frame bytes scatter to both mapped physical pages");
    }

    // A fault while writing the final word of a software exception frame
    // must report the failing effective address and leave prior words visible.
    std::array<std::uint8_t, 8> truncated_exception_stack{};
    truncated_exception_stack.fill(0xA5U);
    state.reset(0x740U);
    state.gpr[20] = 0x81234560U;
    state.gpr[21] = 0x00009030U;
    state.gpr[22] = 0xDEADBEEFU;
    check(execute_with_exception_delivery(state, d_form(36U, 20U, 0U, 0U),
              truncated_exception_stack) == StepResult::Executed &&
          execute_with_exception_delivery(state, d_form(36U, 21U, 0U, 4U),
              truncated_exception_stack) == StepResult::Executed,
          "exception-frame prefix is stored before final out-of-range word");
    check(execute_with_exception_delivery(state, d_form(36U, 22U, 0U, 8U),
              truncated_exception_stack) == StepResult::MemoryFault &&
          state.exception_pending && state.pc == 0x300U &&
          state.srr0 == 0x748U && state.dar == 8U &&
          state.gpr[22] == 0xDEADBEEFU,
          "faulting exception-frame store reports DAR and preserves source GPR");
    check(truncated_exception_stack[0] == 0x81U &&
          truncated_exception_stack[1] == 0x23U &&
          truncated_exception_stack[2] == 0x45U &&
          truncated_exception_stack[3] == 0x60U &&
          truncated_exception_stack[4] == 0x00U &&
          truncated_exception_stack[5] == 0x00U &&
          truncated_exception_stack[6] == 0x90U &&
          truncated_exception_stack[7] == 0x30U,
          "failed final exception-frame store preserves the successfully written prefix");

    // HTAB-backed software exception-frame preflight must not set R/C
    // bits until the handler commits to issuing its guest stores.
    {
        using onix360::memory::Access;
        using onix360::memory::MemoryResult;
        onix360::memory::PhysicalMemory stack_ram(0x80000U);
        onix360::memory::PowerPcHashedPageTable stack_htab;
        check(stack_htab.configure(0x10000U, 1024U, stack_ram) ==
                  MemoryResult::Ok,
              "configures HTAB for software exception-frame preflight");
        constexpr std::uint32_t stack_vsid = 0x456789U;
        constexpr std::uint64_t stack_ea = 0xE0000FF8ULL;
        check(stack_htab.insert(stack_vsid, 0xE0000000ULL, 0x30000U,
                                2U, stack_ram) == MemoryResult::Ok,
              "maps first HTAB exception-stack page");
        XenonThreadState stack_state{};
        stack_state.reset(0x880U);
        stack_state.segment_registers[14] = stack_vsid;
        onix360::cpu::AddressSpaceMemoryBus stack_bus{
            nullptr, &stack_ram, &stack_state, &stack_htab};
        const auto stack_callbacks = stack_bus.callbacks();
        const auto preflight_htab_frame = [&](std::uint64_t address,
                                               std::size_t length) {
            constexpr std::uint64_t page_size = 4096U;
            while (length != 0U) {
                const auto offset = address & (page_size - 1U);
                const auto chunk = std::min<std::size_t>(
                    length, static_cast<std::size_t>(page_size - offset));
                if (stack_bus.translate(address, chunk, Access::Write, false).result !=
                    MemoryResult::Ok) return false;
                address += chunk;
                length -= chunk;
            }
            return true;
        };
        const auto first_pte = stack_htab.lookup(stack_vsid, stack_ea, stack_ram);
        std::array<std::uint8_t, 4> first_pte1{};
        check(first_pte.result == MemoryResult::Ok &&
              stack_ram.read(first_pte.pte_address + 4U, first_pte1) ==
                  MemoryResult::Ok &&
              (first_pte1[2] & 0x0CU) == 0U,
              "first HTAB stack PTE starts with R/C clear");
        check(!preflight_htab_frame(stack_ea, 12U),
              "HTAB preflight rejects exception frame with missing second PTE");
        std::array<std::uint8_t, 4> first_pte1_after_failure{};
        check(stack_ram.read(first_pte.pte_address + 4U,
                             first_pte1_after_failure) == MemoryResult::Ok &&
              first_pte1_after_failure == first_pte1,
              "failed HTAB frame preflight leaves first PTE R/C unchanged");

        check(stack_htab.insert(stack_vsid, 0xE0001000ULL, 0x50000U,
                                0U, stack_ram) == MemoryResult::Ok,
              "maps second HTAB stack page with PP=00");
        stack_state.msr = std::uint64_t{1} << 14U;
        stack_state.segment_registers[14] =
            stack_vsid | onix360::cpu::segment_key_problem_mask;
        check(!preflight_htab_frame(stack_ea, 12U),
              "HTAB frame preflight rejects PP=00 write under problem Kp");
        std::array<std::uint8_t, 4> first_pte1_after_pp_denial{};
        check(stack_ram.read(first_pte.pte_address + 4U,
                             first_pte1_after_pp_denial) == MemoryResult::Ok &&
              first_pte1_after_pp_denial == first_pte1,
              "PP denial on later page does not set R/C on first PTE");

        check(stack_htab.insert(stack_vsid, 0xE0001000ULL, 0x50000U,
                                1U, stack_ram) == MemoryResult::Ok,
              "changes second HTAB stack page to PP=01");
        stack_state.msr = 0U;
        stack_state.segment_registers[14] =
            stack_vsid | onix360::cpu::segment_key_supervisor_mask;
        const bool pp01_supervisor_store_allowed =
            preflight_htab_frame(stack_ea, 12U);
        if (pp01_supervisor_store_allowed) {
            std::cerr << "HTAB PP diagnostic: second-page PP="
                      << static_cast<unsigned>(stack_htab.lookup(
                             stack_vsid, 0xE0001000ULL, stack_ram).pp)
                      << ", Ks="
                      << onix360::cpu::decode_segment_register(
                             stack_state.segment_registers[14]).key_supervisor
                      << ", MSR=" << stack_state.msr << '\n';
        }
        check(!pp01_supervisor_store_allowed,
              "HTAB frame preflight rejects PP=01 store under supervisor Ks");
        std::array<std::uint8_t, 4> first_pte1_after_key_denial{};
        check(stack_ram.read(first_pte.pte_address + 4U,
                             first_pte1_after_key_denial) == MemoryResult::Ok &&
              first_pte1_after_key_denial == first_pte1,
              "supervisor-key denial on later page leaves first PTE R/C clear");

        stack_state.segment_registers[14] = stack_vsid;
        check(stack_htab.insert(stack_vsid, 0xE0001000ULL, 0x50000U,
                                1U, stack_ram) == MemoryResult::Ok,
              "restores second HTAB stack page to PP=01");
        check(preflight_htab_frame(stack_ea, 12U),
              "HTAB preflight accepts complete non-contiguous exception frame");
        const auto second_pte = stack_htab.lookup(
            stack_vsid, 0xE0001000ULL, stack_ram);
        std::array<std::uint8_t, 4> second_pte1{};
        check(second_pte.result == MemoryResult::Ok &&
              stack_ram.read(second_pte.pte_address + 4U, second_pte1) ==
                  MemoryResult::Ok &&
              (first_pte1_after_failure[2] & 0x0CU) == 0U &&
              (second_pte1[2] & 0x0CU) == 0U,
              "successful HTAB preflight itself leaves both R/C pairs clear");
        stack_state.gpr[20] = 0x81234560U;
        stack_state.gpr[21] = 0x00009030U;
        stack_state.gpr[22] = 0xDEADBEEFU;
        stack_state.gpr[23] = static_cast<std::uint32_t>(stack_ea);
        check(execute_with_exception_delivery(stack_state,
                  d_form(36U, 20U, 23U, 0), {}, nullptr, &stack_callbacks) ==
                  StepResult::Executed &&
              execute_with_exception_delivery(stack_state,
                  d_form(36U, 21U, 23U, 4), {}, nullptr, &stack_callbacks) ==
                  StepResult::Executed &&
              execute_with_exception_delivery(stack_state,
                  d_form(36U, 22U, 23U, 8), {}, nullptr, &stack_callbacks) ==
                  StepResult::Executed,
              "guest STW instructions save exception frame through HTAB");
        std::array<std::uint8_t, 8> first_stack_words{};
        std::array<std::uint8_t, 4> second_stack_word{};
        check(stack_ram.read(0x30FF8U, first_stack_words) == MemoryResult::Ok &&
              stack_ram.read(0x50000U, second_stack_word) == MemoryResult::Ok &&
              first_stack_words == std::array<std::uint8_t, 8>{
                  0x81U, 0x23U, 0x45U, 0x60U, 0x00U, 0x00U, 0x90U, 0x30U} &&
              second_stack_word == std::array<std::uint8_t, 4>{
                  0xDEU, 0xADU, 0xBEU, 0xEFU},
              "HTAB exception frame scatters to both physical pages");
        std::array<std::uint8_t, 4> first_pte1_after_store{};
        std::array<std::uint8_t, 4> second_pte1_after_store{};
        check(stack_ram.read(first_pte.pte_address + 4U,
                             first_pte1_after_store) == MemoryResult::Ok &&
              stack_ram.read(second_pte.pte_address + 4U,
                             second_pte1_after_store) == MemoryResult::Ok &&
              (first_pte1_after_store[2] & 0x0CU) == 0x0CU &&
              (second_pte1_after_store[2] & 0x0CU) == 0x0CU,
              "guest stores set R and C on both HTAB exception-stack PTEs");
    }

    // Asynchronous external/DEC requests are sampled at the guest
    // instruction boundary before fetching the next instruction.
    onix360::memory::PhysicalMemory irq_physical(0x10000);
    onix360::memory::AddressSpace irq_space;
    check(irq_space.map_page(0x80000000,0x2000,5U)==
              onix360::memory::MemoryResult::Ok,
          "maps executable page for interrupt-boundary test");
    const std::array<std::uint8_t,4> irq_nop{0x60,0x00,0x00,0x00};
    check(irq_physical.write(0x2000,irq_nop)==
              onix360::memory::MemoryResult::Ok,
          "writes NOP for interrupt-boundary test");
    XenonThreadState irq_state{};
    irq_state.reset(0x80000000U);
    irq_state.msr=0x8000U; // MSR[EE]
    onix360::cpu::AddressSpaceMemoryBus irq_bus{
        &irq_space,&irq_physical,&irq_state};
    const auto irq_callbacks=irq_bus.callbacks();
    irq_state.request_external_interrupt();
    irq_state.request_decrementer_interrupt();
    check(fetch_and_execute_with_exception_delivery(irq_state,irq_callbacks)==
              StepResult::InterruptDelivered,
          "instruction boundary delivers pending external interrupt");
    check(irq_state.pc==0x500U && irq_state.srr0==0x80000000U &&
              !irq_state.external_interrupt_pending &&
              irq_state.decrementer_interrupt_pending,
          "external interrupt wins and DEC remains pending");
    // Model the external handler's RFI: restore the interrupted PC
    // and enable external interrupts before sampling the retained DEC request.
    const auto external_return_pc=irq_state.srr0;
    const auto external_return_msr=irq_state.srr1;
    irq_state.clear_exception();
    irq_state.pc=external_return_pc;
    irq_state.msr=external_return_msr | 0x8000U;
    check(fetch_and_execute_with_exception_delivery(irq_state,irq_callbacks)==
              StepResult::InterruptDelivered,
          "next instruction boundary delivers retained DEC interrupt");
    check(irq_state.pc==0x900U && irq_state.srr0==0x80000000U &&
              !irq_state.decrementer_interrupt_pending,
          "DEC is delivered after external interrupt at next boundary");



    // Integrate the PowerPC hashed page table with Xenon segment keys,
    // PP permissions, execute-inhibit, and PTE reference/change tracking.
    {
        onix360::memory::PhysicalMemory htab_physical(0x200000U);
        onix360::memory::AddressSpace htab_address_space;
        onix360::memory::PowerPcHashedPageTable htab;
        check(htab.configure(0x10000U, 1024U, htab_physical) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB for segment and PP permission integration");
        constexpr std::uint32_t htab_vsid = 0x123456U;
        constexpr std::uint64_t htab_ea = 0xC0000000ULL;
        check(htab.insert(htab_vsid, htab_ea, 0x2000U, 3U,
                          htab_physical) == onix360::memory::MemoryResult::Ok,
              "installs PP=3 mapping for supervisor/problem-key checks");
        const std::array<std::uint8_t, 4> htab_seed{
            0x12U, 0x34U, 0x56U, 0x78U};
        check(htab_physical.write(0x2000U, htab_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds physical data behind hashed mapping");
        XenonThreadState htab_state{};
        htab_state.reset(0x7000U);
        htab_state.segment_registers[12] = htab_vsid;
        onix360::cpu::AddressSpaceMemoryBus htab_bus{
            &htab_address_space, &htab_physical, &htab_state, &htab};
        const auto htab_callbacks = htab_bus.callbacks();
        // The HTAB is itself a complete translation backend; it must not
        // require an otherwise-unused software AddressSpace object.
        onix360::cpu::AddressSpaceMemoryBus htab_only_bus{
            nullptr, &htab_physical, &htab_state, &htab};
        const auto htab_only_callbacks = htab_only_bus.callbacks();
        const auto htab_only_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(htab_only_translation.result == onix360::memory::MemoryResult::Ok &&
                  htab_only_translation.physical_address == 0x2000U,
              "hashed translation works without a separate AddressSpace");
        const auto lookups_after_first_translation = htab.lookup_counters().lookups;
        const auto mapping_generation_after_first_translation =
            htab_physical.mapping_generation();
        const auto cached_translation = htab_only_bus.translate(
            htab_ea + 0x20U, 4U, onix360::memory::Access::Read);
        check(cached_translation.result == onix360::memory::MemoryResult::Ok &&
                  cached_translation.physical_address == 0x2020U &&
                  htab.lookup_counters().lookups == lookups_after_first_translation,
              "repeated HTAB page translation is served from the software TLB");
        check(htab_physical.mapping_generation() ==
                  mapping_generation_after_first_translation,
              "HTAB R/C metadata writes do not invalidate physical mapping generation");

        const auto initial_cached_pte =
            htab.lookup(htab_vsid, htab_ea, htab_physical);
        const auto pte_page_generation_before_metadata =
            htab_physical.mapping_page_generation(
                initial_cached_pte.pte_address);
        const auto pte_mapping_generation_before_metadata =
            htab_physical.mapping_generation();
        check(initial_cached_pte.result == onix360::memory::MemoryResult::Ok &&
                  htab.mark_access(initial_cached_pte,
                      onix360::memory::Access::Write, htab_physical) ==
                      onix360::memory::MemoryResult::Ok,
              "sets HTAB changed metadata through the metadata-only write path");
        const auto pte_page_generation_after_metadata =
            htab_physical.mapping_page_generation(
                initial_cached_pte.pte_address);
        check(pte_page_generation_before_metadata &&
                  pte_page_generation_after_metadata &&
                  *pte_page_generation_after_metadata ==
                      *pte_page_generation_before_metadata &&
                  htab_physical.mapping_generation() ==
                      pte_mapping_generation_before_metadata,
              "HTAB R/C metadata updates preserve per-page translation generations");
        const auto cached_after_metadata_write = htab_only_bus.translate(
            htab_ea + 0x28U, 4U, onix360::memory::Access::Read);
        check(cached_after_metadata_write.result ==
                  onix360::memory::MemoryResult::Ok &&
                  cached_after_metadata_write.physical_address == 0x2028U &&
                  htab.lookup_counters().lookups ==
                      lookups_after_first_translation + 1U,
              "metadata-only PTE update retains the warmed software TLB entry");

        // Permissions are deliberately evaluated after cache lookup on every
        // access. Changing MSR[PR] and segment Ks/Kp must not reuse an
        // authorization decision from the previous privilege context.
        const auto lookups_before_permission_switch =
            htab.lookup_counters().lookups;
        htab_state.msr = (1ULL << 14U);
        htab_state.segment_registers[12] =
            htab_vsid | onix360::cpu::segment_key_problem_mask;
        const auto problem_key_read = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        const auto problem_key_write = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Write);
        check(problem_key_read.result == onix360::memory::MemoryResult::Ok &&
                  problem_key_read.physical_address == 0x2000U &&
                  problem_key_write.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  htab.lookup_counters().lookups ==
                      lookups_before_permission_switch,
              "cached HTAB translation rechecks problem-key permissions after MSR and segment changes");
        const auto diagnostic_callbacks = htab_only_bus.callbacks();
        const std::array<std::uint8_t, 4> denied_store_bytes{
            0xDEU, 0xADU, 0xBEU, 0xEFU};
        check(!diagnostic_callbacks.write(diagnostic_callbacks.context,
                    htab_ea, denied_store_bytes),
              "HTAB problem-key protection rejects callback-based guest store");
        const auto callback_store_fault =
            diagnostic_callbacks.last_access_result(
                diagnostic_callbacks.context);
        check(callback_store_fault.effective_address == htab_ea &&
                  callback_store_fault.length == denied_store_bytes.size() &&
                  callback_store_fault.access ==
                      onix360::memory::Access::Write &&
                  callback_store_fault.result ==
                      onix360::memory::MemoryResult::PermissionDenied,
              "memory callback exposes the exact HTAB write-protection failure");
        XenonThreadState detailed_fault_state{};
        detailed_fault_state.reset(0x7050U);
        detailed_fault_state.msr = (1ULL << 14U);
        detailed_fault_state.segment_registers[12] =
            htab_vsid | onix360::cpu::segment_key_problem_mask;
        detailed_fault_state.gpr[6] = static_cast<std::uint32_t>(htab_ea);
        detailed_fault_state.gpr[4] = 0xDEADBEEFU;
        onix360::cpu::AddressSpaceMemoryBus detailed_fault_bus{
            nullptr, &htab_physical, &detailed_fault_state, &htab};
        const auto detailed_fault_callbacks = detailed_fault_bus.callbacks();
        onix360::cpu::GuestMemoryAccessResult delivered_access_fault{};
        check(execute_with_exception_delivery(
                  detailed_fault_state, d_form(36U, 4U, 6U, 0U), {},
                  nullptr, &detailed_fault_callbacks,
                  &delivered_access_fault) == StepResult::MemoryFault &&
              detailed_fault_state.exception_pending &&
              detailed_fault_state.dar == htab_ea &&
              delivered_access_fault.effective_address == htab_ea &&
              delivered_access_fault.access == onix360::memory::Access::Write &&
              delivered_access_fault.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "exception delivery returns the structured guest store fault without guessing DSISR cause bits");
        const auto detailed_problem_write = htab_only_bus.translate_detailed(
            htab_ea, 4U, onix360::memory::Access::Write);
        check(detailed_problem_write.effective_address == htab_ea &&
                  detailed_problem_write.length == 4U &&
                  detailed_problem_write.access ==
                      onix360::memory::Access::Write &&
                  detailed_problem_write.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  !detailed_problem_write.succeeded(),
              "structured guest access result preserves address, size, access type, and HTAB protection cause");
        const auto lookups_before_no_execute_switch =
            htab.lookup_counters().lookups;
        htab_state.segment_registers[12] =
            htab_vsid | (std::uint32_t{1} << 28U);
        const auto no_execute_cached = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Execute);
        htab_state.segment_registers[12] = htab_vsid;
        const auto execute_after_clear = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Execute);
        if (no_execute_cached.result !=
                onix360::memory::MemoryResult::PermissionDenied ||
            execute_after_clear.result != onix360::memory::MemoryResult::Ok ||
            execute_after_clear.physical_address != 0x2000U ||
            htab.lookup_counters().lookups != lookups_before_no_execute_switch) {
            std::cerr << "cached HTAB execute diagnostic: noexec="
                      << static_cast<unsigned>(no_execute_cached.result)
                      << ", clear=" << static_cast<unsigned>(execute_after_clear.result)
                      << ", physical=" << execute_after_clear.physical_address
                      << ", lookups=" << htab.lookup_counters().lookups
                      << ", before=" << lookups_before_no_execute_switch
                      << ", SR=" << htab_state.segment_registers[12]
                      << ", MSR=" << htab_state.msr << '\n';
        }
        check(no_execute_cached.result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
                  execute_after_clear.result == onix360::memory::MemoryResult::Ok &&
                  execute_after_clear.physical_address == 0x2000U &&
                  htab.lookup_counters().lookups ==
                      lookups_before_no_execute_switch,
              "cached HTAB translation rechecks segment no-execute on every fetch");
        htab_state.segment_registers[12] =
            htab_vsid | onix360::cpu::segment_no_execute_mask;
        std::array<std::uint8_t, 4> blocked_instruction{};
        check(!diagnostic_callbacks.fetch(diagnostic_callbacks.context,
                    htab_ea, blocked_instruction),
              "segment execute-inhibit rejects callback-based guest fetch");
        const auto callback_fetch_fault =
            diagnostic_callbacks.last_access_result(
                diagnostic_callbacks.context);
        check(callback_fetch_fault.effective_address == htab_ea &&
                  callback_fetch_fault.access ==
                      onix360::memory::Access::Execute &&
                  callback_fetch_fault.result ==
                      onix360::memory::MemoryResult::PermissionDenied,
              "memory callback exposes execute-inhibit as a permission failure");
        XenonThreadState fetch_fault_state{};
        fetch_fault_state.reset(htab_ea);
        fetch_fault_state.segment_registers[12] =
            htab_vsid | onix360::cpu::segment_no_execute_mask;
        onix360::cpu::AddressSpaceMemoryBus fetch_fault_bus{
            nullptr, &htab_physical, &fetch_fault_state, &htab};
        const auto fetch_fault_callbacks = fetch_fault_bus.callbacks();
        onix360::cpu::GuestMemoryAccessResult delivered_fetch_fault{};
        check(fetch_and_execute_with_exception_delivery(
                  fetch_fault_state, fetch_fault_callbacks,
                  &delivered_fetch_fault) == StepResult::MemoryFault &&
              fetch_fault_state.exception_pending &&
              fetch_fault_state.exception_vector == 0x400U &&
              fetch_fault_state.srr0 == htab_ea &&
              delivered_fetch_fault.effective_address == htab_ea &&
              delivered_fetch_fault.access ==
                  onix360::memory::Access::Execute &&
              delivered_fetch_fault.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "instruction-storage exception returns execute-inhibit cause and faulting guest PC");
        // The instruction-storage exception above is intentional. Clear
        // its pending state before testing physical-page Execute permissions.
        htab_state.reset(0x3400U);
        htab_state.segment_registers[12] = htab_vsid;

        // Revoke physical Execute after the HTAB translation is cached.
        const std::array<std::uint8_t, 4> physical_fetch_nop{
            0x60U, 0x00U, 0x00U, 0x00U};
        check(htab_physical.write_backing(0x2000U, physical_fetch_nop) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds instruction bytes in the HTAB-mapped physical frame");
        std::array<std::uint8_t, 4> physical_fetch_bytes{};
        check(htab_only_callbacks.fetch(htab_only_callbacks.context, htab_ea,
                                        physical_fetch_bytes) &&
                  physical_fetch_bytes == physical_fetch_nop,
              "fetches instruction through cached HTAB mapping before permission revocation");
        const auto physical_read_write =
            static_cast<std::uint8_t>(onix360::memory::Access::Read) |
            static_cast<std::uint8_t>(onix360::memory::Access::Write);
        check(htab_physical.set_page_permissions(
                  0x2000U, onix360::memory::PhysicalMemory::page_size,
                  physical_read_write) ==
                  onix360::memory::MemoryResult::Ok &&
                  !htab_only_callbacks.fetch(htab_only_callbacks.context,
                                             htab_ea, physical_fetch_bytes),
              "cached HTAB instruction fetch rejects a physical frame without Execute");
        XenonThreadState physical_execute_fault_state{};
        physical_execute_fault_state.reset(htab_ea);
        physical_execute_fault_state.segment_registers[12] = htab_vsid;
        onix360::cpu::AddressSpaceMemoryBus physical_execute_fault_bus{
            nullptr, &htab_physical, &physical_execute_fault_state, &htab};
        const auto physical_execute_fault_callbacks =
            physical_execute_fault_bus.callbacks();
        onix360::cpu::GuestMemoryAccessResult physical_execute_fault{};
        check(fetch_and_execute_with_exception_delivery(
                  physical_execute_fault_state,
                  physical_execute_fault_callbacks,
                  &physical_execute_fault) == StepResult::MemoryFault &&
                  physical_execute_fault_state.exception_pending &&
                  physical_execute_fault_state.exception_vector == 0x400U &&
                  physical_execute_fault_state.srr0 == htab_ea &&
                  physical_execute_fault.effective_address == htab_ea &&
                  physical_execute_fault.access ==
                      onix360::memory::Access::Execute &&
                  physical_execute_fault.result ==
                      onix360::memory::MemoryResult::PermissionDenied,
              "physical Execute revocation delivers instruction-storage exception with faulting PC");
        const auto lookups_after_physical_execute_fault =
            htab.lookup_counters().lookups;
        check(htab_physical.set_page_permissions(
                  0x2000U, onix360::memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Write) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Execute)) ==
                  onix360::memory::MemoryResult::Ok &&
                  htab_only_callbacks.fetch(htab_only_callbacks.context,
                                            htab_ea, physical_fetch_bytes) &&
                  physical_fetch_bytes == physical_fetch_nop &&
                  htab.lookup_counters().lookups ==
                      lookups_after_physical_execute_fault,
              "physical Execute restoration resumes cached instruction fetch without another HTAB walk");

        htab_state.segment_registers[12] =
            htab_vsid | onix360::cpu::segment_no_execute_mask;
        const auto detailed_fetch = htab_only_bus.translate_detailed(
            htab_ea, 4U, onix360::memory::Access::Execute);
        check(detailed_fetch.effective_address == htab_ea &&
                  detailed_fetch.access == onix360::memory::Access::Execute &&
                  detailed_fetch.result ==
                      onix360::memory::MemoryResult::PermissionDenied,
              "structured guest access result distinguishes execute-inhibit faults");
        htab_state.segment_registers[12] = htab_vsid;
        htab_state.msr = 0U;

        const auto read_metadata_pte =
            htab.lookup(htab_vsid, htab_ea, htab_physical);
        const auto read_metadata_page_generation =
            htab_physical.mapping_page_generation(read_metadata_pte.pte_address);
        const auto read_metadata_mapping_generation =
            htab_physical.mapping_generation();
        check(read_metadata_pte.result == onix360::memory::MemoryResult::Ok &&
                  htab.mark_access(read_metadata_pte,
                      onix360::memory::Access::Read, htab_physical) ==
                      onix360::memory::MemoryResult::Ok,
              "sets HTAB referenced metadata through the metadata-only write path");
        const auto read_metadata_page_generation_after =
            htab_physical.mapping_page_generation(read_metadata_pte.pte_address);
        check(read_metadata_page_generation && read_metadata_page_generation_after &&
                  *read_metadata_page_generation_after ==
                      *read_metadata_page_generation &&
                  htab_physical.mapping_generation() ==
                      read_metadata_mapping_generation,
              "HTAB referenced-bit updates preserve physical translation generations");

        const std::array<std::uint8_t, 4> unrelated_ram_write{
            0xAAU, 0xBBU, 0xCCU, 0xDDU};
        const auto lookups_before_unrelated_write =
            htab.lookup_counters().lookups;
        check(htab_physical.write(0x5000U, unrelated_ram_write) ==
                  onix360::memory::MemoryResult::Ok,
              "writes unrelated physical RAM page");
        const auto cached_after_unrelated_write = htab_only_bus.translate(
            htab_ea + 0x24U, 4U, onix360::memory::Access::Read);
        check(cached_after_unrelated_write.result ==
                  onix360::memory::MemoryResult::Ok &&
                  cached_after_unrelated_write.physical_address == 0x2024U &&
                  htab.lookup_counters().lookups ==
                      lookups_before_unrelated_write,
              "unrelated physical page write preserves the warmed HTAB translation");

        const auto page_before_crossing_a =
            htab_physical.mapping_page_generation(0x5FFFU);
        const auto page_before_crossing_b =
            htab_physical.mapping_page_generation(0x6000U);
        const std::array<std::uint8_t, 2> crossing_page_write{0x5AU, 0xA5U};
        check(htab_physical.write(0x5FFFU, crossing_page_write) ==
                  onix360::memory::MemoryResult::Ok,
              "writes a range spanning two physical pages");
        const auto page_after_crossing_a =
            htab_physical.mapping_page_generation(0x5FFFU);
        const auto page_after_crossing_b =
            htab_physical.mapping_page_generation(0x6000U);
        check(page_before_crossing_a && page_before_crossing_b &&
                  page_after_crossing_a && page_after_crossing_b &&
                  *page_after_crossing_a == *page_before_crossing_a + 1U &&
                  *page_after_crossing_b == *page_before_crossing_b + 1U,
              "cross-page physical write advances both touched page generations");

        const auto snapshot_before_restore = htab_physical.capture_snapshot();
        const auto page_before_restore =
            htab_physical.mapping_page_generation(0x5000U);
        check(htab_physical.restore_snapshot(snapshot_before_restore),
              "restores physical RAM snapshot");
        const auto page_after_restore =
            htab_physical.mapping_page_generation(0x5000U);
        check(page_before_restore && page_after_restore &&
                  *page_after_restore == *page_before_restore + 1U,
              "snapshot restore invalidates cached mappings on every physical page");
        const auto lookups_before_page_invalidate = htab.lookup_counters().lookups;
        htab_only_bus.invalidate_hashed_translation_page(htab_ea);
        const auto invalidated_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(invalidated_translation.result == onix360::memory::MemoryResult::Ok &&
                  htab.lookup_counters().lookups == lookups_before_page_invalidate + 1U,
              "page invalidation forces a fresh hashed page-table walk");
        const auto lookups_before_full_flush = htab.lookup_counters().lookups;
        htab_only_bus.flush_hashed_translation_cache();
        const auto flushed_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(flushed_translation.result == onix360::memory::MemoryResult::Ok &&
                  htab.lookup_counters().lookups == lookups_before_full_flush + 1U,
              "full TLB flush forces a fresh hashed page-table walk");

        // STMW begins aligned at the last word of an HTAB page. Its first
        // page must be supervisor-writable while the second page is protected;
        // the full range must be validated before the first word is written.
        const auto htab_second_page = htab_ea + 0x1000U;
        check(htab.insert(htab_vsid, htab_ea, 0x2000U, 2U,
                          htab_physical) == onix360::memory::MemoryResult::Ok,
              "makes first HTAB page supervisor-writable for cross-page STMW");
        check(htab.insert(htab_vsid, htab_second_page, 0x3000U, 3U,
                          htab_physical) == onix360::memory::MemoryResult::Ok,
              "installs read-only second HTAB page for cross-page store fault");
        const std::array<std::uint8_t, 4> htab_boundary_seed{
            0x5AU, 0xC3U, 0x7EU, 0x91U};
        const std::array<std::uint8_t, 4> htab_second_page_seed{
            0x19U, 0x28U, 0x37U, 0x46U};
        std::array<std::uint8_t, 4> htab_boundary_observed{};
        std::array<std::uint8_t, 4> htab_second_page_observed{};
        check(htab_physical.write(0x2FFCU, htab_boundary_seed) ==
                  onix360::memory::MemoryResult::Ok &&
              htab_physical.write(0x3000U, htab_second_page_seed) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds both physical pages at cross-page store boundary");
        htab_state.reset(0xC180U);
        htab_state.dsisr = 0xFFFFFFFFU; // stale syndrome must be replaced on fault
        htab_state.segment_registers[12] = htab_vsid;
        htab_state.gpr[6] = static_cast<std::uint32_t>(htab_ea + 0xFFCU);
        htab_state.gpr[30] = 0x11223344U;
        htab_state.gpr[31] = 0x55667788U;
        onix360::cpu::GuestMemoryAccessResult cross_page_store_access{};
        const auto cross_page_htab_store = execute_with_exception_delivery(
            htab_state, d_form(47U, 30U, 6U, 0U), {}, nullptr,
            &htab_only_callbacks, &cross_page_store_access);
        check(cross_page_htab_store == StepResult::MemoryFault &&
                  htab_state.exception_pending && htab_state.pc == 0x300U &&
                  htab_state.srr0 == 0xC180U &&
                  htab_state.dar == htab_second_page &&
                  htab_state.dsisr == 0x02000000U &&
                  htab_state.gpr[30] == 0x11223344U &&
                  htab_state.gpr[31] == 0x55667788U,
              "cross-page HTAB store delivers data-storage exception and preserves source GPR");
        check(cross_page_store_access.effective_address == htab_second_page &&
                  cross_page_store_access.length == 4U &&
                  cross_page_store_access.access == onix360::memory::Access::Write &&
                  cross_page_store_access.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  htab_state.dar == cross_page_store_access.effective_address,
              "data-storage DAR and structured result identify the exact failing HTAB page");
        const auto cross_page_store_diagnostic = htab_only_bus.last_access();
        check(cross_page_store_diagnostic.effective_address == htab_second_page &&
                  cross_page_store_diagnostic.length == 4U &&
                  cross_page_store_diagnostic.access ==
                      onix360::memory::Access::Write &&
                  cross_page_store_diagnostic.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  cross_page_store_diagnostic.physical_address == 0x3000U,
              "HTAB store preflight returns the exact second-page permission fault without retranslation");
        check(htab_physical.read(0x2FFCU, htab_boundary_observed) ==
                  onix360::memory::MemoryResult::Ok &&
                  htab_boundary_observed == htab_boundary_seed &&
              htab_physical.read(0x3000U, htab_second_page_observed) ==
                  onix360::memory::MemoryResult::Ok &&
                  htab_second_page_observed == htab_second_page_seed,
              "cross-page STMW permission fault leaves both physical page ranges unchanged");

        // LMW must validate the complete register window before publishing
        // any loaded GPR when its second HTAB page denies problem-key reads.
        check(htab.insert(htab_vsid, htab_second_page, 0x3000U, 0U,
                          htab_physical) == onix360::memory::MemoryResult::Ok,
              "changes second HTAB page to deny problem-key reads for LMW");
        htab_state.reset(0xC1C0U);
        htab_state.dsisr = 0xFFFFFFFFU; // load fault must clear stale store syndrome
        htab_state.msr = (1ULL << 14U);
        htab_state.segment_registers[12] =
            htab_vsid | onix360::cpu::segment_key_problem_mask;
        htab_state.gpr[6] = static_cast<std::uint32_t>(htab_ea + 0xFFCU);
        htab_state.gpr[30] = 0xAABBCCDDU;
        htab_state.gpr[31] = 0xEEFF0011U;
        onix360::cpu::GuestMemoryAccessResult cross_page_load_access{};
        const auto cross_page_htab_load = execute_with_exception_delivery(
            htab_state, d_form(46U, 30U, 6U, 0U), {}, nullptr,
            &htab_only_callbacks, &cross_page_load_access);
        check(cross_page_htab_load == StepResult::MemoryFault &&
                  htab_state.exception_pending && htab_state.pc == 0x300U &&
                  htab_state.srr0 == 0xC1C0U &&
                  htab_state.dar == htab_second_page &&
                  htab_state.dsisr == 0U &&
                  htab_state.gpr[30] == 0xAABBCCDDU &&
                  htab_state.gpr[31] == 0xEEFF0011U,
              "cross-page HTAB LMW denial delivers data-storage exception and preserves destination GPRs");
        check(cross_page_load_access.effective_address == htab_second_page &&
                  cross_page_load_access.length == 4U &&
                  cross_page_load_access.access == onix360::memory::Access::Read &&
                  cross_page_load_access.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  htab_state.dar == cross_page_load_access.effective_address,
              "load data-storage DAR and structured result identify the exact failing HTAB page");
        const auto cross_page_load_diagnostic = htab_only_bus.last_access();
        check(cross_page_load_diagnostic.effective_address == htab_second_page &&
                  cross_page_load_diagnostic.length == 4U &&
                  cross_page_load_diagnostic.access ==
                      onix360::memory::Access::Read &&
                  cross_page_load_diagnostic.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  cross_page_load_diagnostic.physical_address == 0x3000U,
              "HTAB load preflight returns the exact second-page permission fault without retranslation");

        // Transactional publication keeps the PhysicalMemory object address
        // stable, but must invalidate translations cached against its old RAM.
        onix360::memory::PhysicalMemory staged_htab_ram(htab_physical.size());
        const auto live_htab_snapshot = htab_physical.capture_snapshot();
        check(staged_htab_ram.restore_snapshot(live_htab_snapshot),
              "prepares a staged physical-memory image for publication");
        const auto page_generation_before_publish =
            htab_physical.mapping_page_generation(0x10000U);
        const auto lookups_before_publish = htab.lookup_counters().lookups;
        htab_physical.swap_snapshot_state(staged_htab_ram);
        const auto page_generation_after_publish =
            htab_physical.mapping_page_generation(0x10000U);
        const auto published_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(page_generation_before_publish && page_generation_after_publish &&
                  *page_generation_after_publish ==
                      *page_generation_before_publish + 1U &&
                  published_translation.result ==
                      onix360::memory::MemoryResult::Ok &&
                  published_translation.physical_address == 0x2000U &&
                  htab.lookup_counters().lookups == lookups_before_publish + 1U,
              "snapshot publication invalidates cached HTAB translations and rewalks");
        const auto lookups_before_sdr1_reconfigure =
            htab.lookup_counters().lookups;
        check(htab_only_bus.configure_htab_from_sdr1(0x00010000U) ==
                  onix360::memory::MemoryResult::Ok,
              "reconfigures the guest HTAB through SDR1");
        const auto sdr1_reconfigured_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(sdr1_reconfigured_translation.result ==
                  onix360::memory::MemoryResult::Ok &&
                  htab.lookup_counters().lookups ==
                      lookups_before_sdr1_reconfigure + 1U,
              "SDR1 reconfiguration flushes stale software TLB entries");

        // A configuration change made directly on the HTAB object must also
        // invalidate this bus's cache, even when it bypasses the SDR1 helper.
        const auto lookups_before_direct_reconfigure =
            htab.lookup_counters().lookups;
        check(htab.configure(0x10000U, 1024U, htab_physical) ==
                  onix360::memory::MemoryResult::Ok,
              "direct HTAB reconfiguration succeeds");
        const auto direct_reconfigured_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(direct_reconfigured_translation.result ==
                  onix360::memory::MemoryResult::Ok &&
                  htab.lookup_counters().lookups ==
                      lookups_before_direct_reconfigure + 1U,
              "HTAB configuration generation rejects stale cached translation");
        onix360::cpu::AddressSpaceMemoryBus htab_without_thread_state{
            nullptr, &htab_physical, nullptr, &htab};
        check(htab_without_thread_state.translate(
                  htab_ea, 4U, onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Unmapped,
              "HTAB-only bus rejects translation without Xenon thread state");
        onix360::cpu::AddressSpaceMemoryBus htab_without_physical_memory{
            nullptr, nullptr, &htab_state, &htab};
        check(htab_without_physical_memory.translate(
                  htab_ea, 4U, onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Unmapped,
              "HTAB-only bus rejects translation without physical memory");
        const auto original_mapping = htab.lookup(
            htab_vsid, htab_ea, htab_physical);
        const auto pte_storage_page = original_mapping.pte_address &
            ~std::uint64_t{0xFFFU};
        constexpr std::uint64_t htab_storage_ea = htab_ea + 0x1000U;
        check(original_mapping.result == onix360::memory::MemoryResult::Ok &&
                  htab.insert(htab_vsid, htab_storage_ea,
                      static_cast<std::uint32_t>(pte_storage_page), 2U,
                      htab_physical) == onix360::memory::MemoryResult::Ok,
              "maps the physical page containing an HTAB entry for guest modification");
        const std::array<std::uint8_t, 4> remapped_pte1{
            0x00U, 0x00U, 0x30U, 0x03U};
        const auto pte1_offset = static_cast<std::uint64_t>(
            original_mapping.pte_address & 0xFFFU) + 4U;
        check(htab_only_callbacks.write(htab_only_callbacks.context,
                  htab_storage_ea + pte1_offset, remapped_pte1),
              "guest store updates an existing HTAB PTE1 through the memory bus");
        const auto after_guest_pte_write = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(after_guest_pte_write.result == onix360::memory::MemoryResult::Ok &&
                  after_guest_pte_write.physical_address == 0x3000U,
              "guest PTE write flushes stale HTAB TLB mapping before next translation");
        const std::array<std::uint8_t, 4> restore_pte1{
            0x00U, 0x00U, 0x20U, 0x03U};
        check(htab_only_callbacks.write(htab_only_callbacks.context,
                  htab_storage_ea + pte1_offset, restore_pte1),
              "guest store can restore the original HTAB PTE1 mapping");
        const auto restored_translation = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(restored_translation.result == onix360::memory::MemoryResult::Ok &&
                  restored_translation.physical_address == 0x2000U,
              "restored PTE is observed after guest HTAB write invalidation");

        // Host/device code may update the same physical PTE without going
        // through AddressSpaceMemoryBus. Physical mapping generation must
        // make the cached translation stale on the next access.
        check(htab_physical.write_u32_be(
                  original_mapping.pte_address + 4U, 0x00003003U) ==
                  onix360::memory::MemoryResult::Ok,
              "host-side physical write remaps the HTAB PTE");
        const auto after_host_pte_write = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(after_host_pte_write.result == onix360::memory::MemoryResult::Ok &&
                  after_host_pte_write.physical_address == 0x3000U,
              "physical mapping generation rejects stale TLB after host PTE write");
        check(htab_physical.write_u32_be(
                  original_mapping.pte_address + 4U, 0x00002003U) ==
                  onix360::memory::MemoryResult::Ok,
              "host-side physical write restores original HTAB PTE");
        const auto after_host_restore = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(after_host_restore.result == onix360::memory::MemoryResult::Ok &&
                  after_host_restore.physical_address == 0x2000U,
              "physical mapping generation observes restored host PTE");

        // Publish a staged image whose PTE1 was changed off-line. The live
        // bus must discard its warmed translation and walk the newly
        // published table, then do so again when the original image returns.
        onix360::memory::PhysicalMemory remapped_staging_ram(htab_physical.size());
        check(remapped_staging_ram.restore_snapshot(htab_physical.capture_snapshot()) &&
                  remapped_staging_ram.write_u32_be(
                      original_mapping.pte_address + 4U, 0x00003003U) ==
                      onix360::memory::MemoryResult::Ok,
              "stages an HTAB PTE remap before transactional publication");
        const auto lookups_before_remapped_publish =
            htab.lookup_counters().lookups;
        htab_physical.swap_snapshot_state(remapped_staging_ram);
        const auto after_remapped_publication = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(after_remapped_publication.result == onix360::memory::MemoryResult::Ok &&
                  after_remapped_publication.physical_address == 0x3000U &&
                  htab.lookup_counters().lookups ==
                      lookups_before_remapped_publish + 1U,
              "transactional publication exposes remapped PTE after fresh HTAB walk");
        htab_physical.swap_snapshot_state(remapped_staging_ram);
        const auto after_original_publication = htab_only_bus.translate(
            htab_ea, 4U, onix360::memory::Access::Read);
        check(after_original_publication.result == onix360::memory::MemoryResult::Ok &&
                  after_original_publication.physical_address == 0x2000U,
              "second transactional publication restores original HTAB mapping");
        std::array<std::uint8_t, 4> htab_only_observed{};
        check(htab_only_callbacks.read(htab_only_callbacks.context, htab_ea,
                                       htab_only_observed) &&
                  htab_only_observed == physical_fetch_nop,
              "HTAB-only bus can read guest memory without AddressSpace");
        std::array<std::uint8_t, 4> htab_observed{};
        check(htab_callbacks.read(htab_callbacks.context, htab_ea,
                                  htab_observed) &&
                  htab_observed == physical_fetch_nop,
              "hashed mapping permits supervisor-key read with PP=3");
        auto htab_entry = htab.lookup(htab_vsid, htab_ea, htab_physical);
        std::array<std::uint8_t, 4> htab_pte1{};
        check(htab_entry.result == onix360::memory::MemoryResult::Ok &&
                  htab_physical.read(htab_entry.pte_address + 4U, htab_pte1) ==
                      onix360::memory::MemoryResult::Ok &&
                  (htab_pte1[2] & 0x08U) != 0U &&
                  (htab_pte1[2] & 0x04U) == 0U,
              "successful hashed read sets PTE referenced bit without changed bit");

        const std::array<std::uint8_t, 4> htab_replacement{
            0xAAU, 0xBBU, 0xCCU, 0xDDU};
        check(!htab_callbacks.write(htab_callbacks.context, htab_ea,
                                   htab_replacement) &&
                  htab_physical.read(0x2000U, htab_observed) ==
                      onix360::memory::MemoryResult::Ok &&
                  htab_observed == physical_fetch_nop,
              "PP=3 denies supervisor-key store without changing physical memory");

        htab_state.msr = std::uint64_t{1} << 14U;
        htab_state.segment_registers[12] =
            htab_vsid | (std::uint32_t{1} << 29U);
        check(htab_callbacks.read(htab_callbacks.context, htab_ea,
                                  htab_observed) &&
                  htab_observed == physical_fetch_nop,
              "hashed mapping permits problem-key read when PP=3");
        check(!htab_callbacks.write(htab_callbacks.context, htab_ea,
                                   htab_replacement),
              "PP=3 denies problem-key store");

        htab_state.segment_registers[12] =
            htab_vsid | (std::uint32_t{1} << 28U);
        std::array<std::uint8_t, 4> fetched_instruction{};
        check(!htab_callbacks.fetch(htab_callbacks.context, htab_ea,
                                    fetched_instruction),
              "segment no-execute bit blocks instruction fetch on hashed mapping");

        // Deliver architectural exceptions through a warmed HTAB cache:
        // a user-mode store denied by PP must report the effective address
        // and preserve its source register.
        htab_state.reset(0xC100U);
        htab_state.msr = (1ULL << 14U);
        htab_state.segment_registers[12] = htab_vsid;
        htab_state.gpr[6] = static_cast<std::uint32_t>(htab_ea);
        htab_state.gpr[3] = 0xA1B2C3D4U;
        const auto denied_cached_store = execute_with_exception_delivery(
            htab_state, d_form(36U, 3U, 6U, 0U), {}, nullptr,
            &htab_only_callbacks);
        check(denied_cached_store == StepResult::MemoryFault &&
                  htab_state.exception_pending && htab_state.pc == 0x300U &&
                  htab_state.srr0 == 0xC100U && htab_state.dar == htab_ea &&
                  htab_state.gpr[3] == 0xA1B2C3D4U,
              "cached HTAB permission denial delivers data-storage exception without changing source GPR");

        std::array<std::uint8_t, 4> denied_store_observed{};
        check(htab_physical.read(0x2000U, denied_store_observed) ==
                  onix360::memory::MemoryResult::Ok &&
                  denied_store_observed == physical_fetch_nop,
              "cached HTAB permission fault leaves the translated physical bytes unchanged");

        // A cached translation with segment N set must raise an instruction
        // storage exception at fetch, and clearing N must permit a fresh fetch.
        htab_state.reset(htab_ea);
        htab_state.segment_registers[12] =
            htab_vsid | (std::uint32_t{1} << 28U);
        const auto denied_cached_fetch =
            fetch_and_execute_with_exception_delivery(
                htab_state, htab_only_callbacks);
        check(denied_cached_fetch == StepResult::MemoryFault &&
                  htab_state.exception_pending && htab_state.pc == 0x400U &&
                  htab_state.srr0 == htab_ea,
              "cached HTAB no-execute denial delivers instruction-storage exception");
    }

    // A guest PTE remap after software preflight must be observed by the
    // subsequent store; the bus must not use the translation cached before
    // the mapping generation changed.
    {
        onix360::memory::PhysicalMemory remap_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable remap_htab;
        onix360::cpu::XenonThreadState remap_state;
        constexpr std::uint32_t remap_vsid = 0x45678U;
        constexpr std::uint64_t remap_first_ea = 0xC0000000ULL;
        constexpr std::uint64_t remap_second_ea = 0xC0001000ULL;
        check(remap_htab.configure(0x10000U, 1024U, remap_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  remap_htab.insert(remap_vsid, remap_first_ea, 0x30000U, 2U,
                                    remap_ram) ==
                      onix360::memory::MemoryResult::Ok &&
                  remap_htab.insert(remap_vsid, remap_second_ea, 0x50000U, 2U,
                                    remap_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures adjacent writable HTAB pages for post-preflight remap");
        remap_state.reset(0x3400U);
        remap_state.segment_registers[12] = remap_vsid;
        onix360::cpu::AddressSpaceMemoryBus remap_bus{
            nullptr, &remap_ram, &remap_state, &remap_htab};
        const auto remap_callbacks = remap_bus.callbacks();
        const auto first_preflight = remap_bus.translate(
            remap_first_ea, 4U, onix360::memory::Access::Write, false);
        const auto second_preflight = remap_bus.translate(
            remap_second_ea, 4U, onix360::memory::Access::Write, false);
        check(first_preflight.result == onix360::memory::MemoryResult::Ok &&
                  second_preflight.result == onix360::memory::MemoryResult::Ok,
              "software preflight accepts both pages before PTE mutation");
        const auto warmed_second = remap_bus.translate(
            remap_second_ea, 4U, onix360::memory::Access::Write);
        check(warmed_second.result == onix360::memory::MemoryResult::Ok &&
                  warmed_second.physical_address == 0x50000U,
              "warms the original second-page translation before remap");
        const auto second_mapping = remap_htab.lookup(
            remap_vsid, remap_second_ea, remap_ram);
        check(second_mapping.result == onix360::memory::MemoryResult::Ok &&
                  remap_ram.write_u32_be(second_mapping.pte_address + 4U,
                                         0x00070002U) ==
                      onix360::memory::MemoryResult::Ok,
              "changes the preflighted second-page PTE to a new writable frame");
        check(remap_ram.write_u32_be(0x50000U, 0x11223344U) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds the old physical frame before the post-preflight remap");
        const std::array<std::uint8_t, 4> remap_payload{
            0xDEU, 0xADU, 0xBEU, 0xEFU};
        check(remap_callbacks.write(remap_callbacks.context, remap_second_ea,
                                    remap_payload),
              "guest store after PTE remap succeeds through refreshed translation");
        std::array<std::uint8_t, 4> old_frame_bytes{};
        std::array<std::uint8_t, 4> new_frame_bytes{};
        check(remap_ram.read(0x50000U, old_frame_bytes) ==
                  onix360::memory::MemoryResult::Ok &&
                  remap_ram.read(0x70000U, new_frame_bytes) ==
                  onix360::memory::MemoryResult::Ok &&
                  old_frame_bytes == std::array<std::uint8_t, 4>{0x11U, 0x22U, 0x33U, 0x44U} &&
                  new_frame_bytes == remap_payload,
              "post-preflight store targets the remapped frame, not stale cached frame");
        const auto refreshed_second = remap_bus.translate(
            remap_second_ea, 4U, onix360::memory::Access::Write);
        check(refreshed_second.result == onix360::memory::MemoryResult::Ok &&
                  refreshed_second.physical_address == 0x70000U,
              "subsequent translation reports the new physical frame");
    }

    // Revoking write permission after a successful software preflight must
    // invalidate the warmed translation and deliver a data-storage fault.
    {
        onix360::memory::PhysicalMemory revoke_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable revoke_htab;
        onix360::cpu::XenonThreadState revoke_state;
        constexpr std::uint32_t revoke_vsid = 0x56789U;
        constexpr std::uint64_t revoke_ea = 0xD0001000ULL;
        check(revoke_htab.configure(0x10000U, 1024U, revoke_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  revoke_htab.insert(revoke_vsid, revoke_ea, 0x70000U, 2U,
                                     revoke_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures writable HTAB mapping for post-preflight permission revocation");
        revoke_state.reset(0x3500U);
        revoke_state.segment_registers[13] = revoke_vsid;
        onix360::cpu::AddressSpaceMemoryBus revoke_bus{
            nullptr, &revoke_ram, &revoke_state, &revoke_htab};
        const auto revoke_callbacks = revoke_bus.callbacks();
        const auto accepted_preflight = revoke_bus.translate(
            revoke_ea, 4U, onix360::memory::Access::Write, false);
        const auto warmed_write = revoke_bus.translate(
            revoke_ea, 4U, onix360::memory::Access::Write);
        check(accepted_preflight.result == onix360::memory::MemoryResult::Ok &&
                  warmed_write.result == onix360::memory::MemoryResult::Ok &&
                  warmed_write.physical_address == 0x70000U,
              "preflight and warm the writable translation before permission revocation");
        check(revoke_ram.write_u32_be(0x70000U, 0xAABBCCDDU) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds physical memory before permission revocation");
        const auto revoke_mapping = revoke_htab.lookup(
            revoke_vsid, revoke_ea, revoke_ram);
        check(revoke_mapping.result == onix360::memory::MemoryResult::Ok &&
                  revoke_ram.write_u32_be(revoke_mapping.pte_address + 4U,
                                          0x00070001U) ==
                      onix360::memory::MemoryResult::Ok,
              "changes PTE1 from writable PP=10 to PP=01 after preflight");
        revoke_state.segment_registers[13] =
            revoke_vsid | (std::uint32_t{1} << 30U);
        revoke_state.gpr[6] = static_cast<std::uint32_t>(revoke_ea);
        revoke_state.gpr[3] = 0x11223344U;
        const auto revoked_store = execute_with_exception_delivery(
            revoke_state, d_form(36U, 3U, 6U, 0U), {}, nullptr,
            &revoke_callbacks);
        std::array<std::uint8_t, 4> revoke_observed{};
        check(revoked_store == StepResult::MemoryFault &&
                  revoke_state.exception_pending && revoke_state.pc == 0x300U &&
                  revoke_state.srr0 == 0x3500U && revoke_state.dar == revoke_ea &&
                  revoke_state.gpr[3] == 0x11223344U &&
                  revoke_ram.read(0x70000U, revoke_observed) ==
                      onix360::memory::MemoryResult::Ok &&
                  revoke_observed ==
                      std::array<std::uint8_t, 4>{0xAAU, 0xBBU, 0xCCU, 0xDDU},
              "revoked cached write permission delivers data-storage fault without modifying memory or source GPR");
        const auto denied_after_revoke = revoke_bus.translate(
            revoke_ea, 4U, onix360::memory::Access::Write);
        check(denied_after_revoke.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "post-revocation translation reports PermissionDenied, not stale write access");
    }

    // A multi-page guest string store must re-preflight current permissions
    // and reject the whole bus transfer before writing its first page.
    {
        onix360::memory::PhysicalMemory multi_revoke_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable multi_revoke_htab;
        onix360::cpu::XenonThreadState multi_revoke_state;
        constexpr std::uint32_t vsid = 0x6789AU;
        constexpr std::uint64_t first_ea = 0xE0000000ULL;
        constexpr std::uint64_t second_ea = 0xE0001000ULL;
        constexpr std::uint64_t transfer_ea = first_ea + 0xFFCU;
        check(multi_revoke_htab.configure(0x10000U, 1024U,
                                          multi_revoke_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  multi_revoke_htab.insert(vsid, first_ea, 0x30000U, 2U,
                                           multi_revoke_ram) ==
                      onix360::memory::MemoryResult::Ok &&
                  multi_revoke_htab.insert(vsid, second_ea, 0x50000U, 2U,
                                           multi_revoke_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures adjacent writable HTAB pages for multi-page store revocation");
        multi_revoke_state.reset(0x3600U);
        multi_revoke_state.segment_registers[14] = vsid;
        onix360::cpu::AddressSpaceMemoryBus multi_revoke_bus{
            nullptr, &multi_revoke_ram, &multi_revoke_state, &multi_revoke_htab};
        const auto callbacks = multi_revoke_bus.callbacks();
        const auto first_check = multi_revoke_bus.translate(
            transfer_ea, 4U, onix360::memory::Access::Write, false);
        const auto second_check = multi_revoke_bus.translate(
            second_ea, 4U, onix360::memory::Access::Write, false);
        check(first_check.result == onix360::memory::MemoryResult::Ok &&
                  second_check.result == onix360::memory::MemoryResult::Ok,
              "software preflight initially accepts both pages of the string store");
        const auto second_pte = multi_revoke_htab.lookup(
            vsid, second_ea, multi_revoke_ram);
        check(second_pte.result == onix360::memory::MemoryResult::Ok &&
                  multi_revoke_ram.write_u32_be(second_pte.pte_address + 4U,
                                                0x00050001U) ==
                      onix360::memory::MemoryResult::Ok,
              "revokes second-page write permission after software preflight");
        multi_revoke_state.segment_registers[14] =
            vsid | (std::uint32_t{1} << 30U);
        multi_revoke_state.gpr[4] = 0xA1B2C3D4U;
        multi_revoke_state.gpr[5] = 0x55667788U;
        multi_revoke_state.gpr[6] = static_cast<std::uint32_t>(transfer_ea);
        std::array<std::uint8_t, 4> first_page_before{};
        check(multi_revoke_ram.read(0x30FFCU, first_page_before) ==
                  onix360::memory::MemoryResult::Ok,
              "captures first-page bytes before revoked multi-page store");
        constexpr std::uint32_t stswi =
            (31U << 26U) | (4U << 21U) | (6U << 16U) |
            (8U << 11U) | (725U << 1U);
        const auto result = execute_with_exception_delivery(
            multi_revoke_state, stswi, {}, nullptr, &callbacks);
        const auto revoke_access = multi_revoke_bus.last_access();
        if (result != StepResult::MemoryFault ||
            multi_revoke_state.dar != transfer_ea + 4U) {
            const auto current_second = multi_revoke_htab.lookup(
                vsid, second_ea, multi_revoke_ram);
            std::cerr << "STSWI revoke diagnostic: step="
                      << static_cast<unsigned>(result)
                      << ", DAR=0x" << std::hex << multi_revoke_state.dar
                      << ", expected=0x" << transfer_ea + 4U << std::dec
                      << ", pending=" << multi_revoke_state.exception_pending
                      << ", secondPP=" << static_cast<unsigned>(current_second.pp)
                      << ", access=" << static_cast<unsigned>(revoke_access.result)
                      << ", accessEA=0x" << std::hex << revoke_access.effective_address
                      << ", accessPA=0x" << revoke_access.physical_address
                      << std::dec << '\n';
        }
        std::array<std::uint8_t, 4> first_page_after{};
        std::array<std::uint8_t, 4> second_page_after{};
        std::uint32_t first_pte1_after = 0U;
        std::uint32_t second_pte1_after = 0U;
        check(result == StepResult::MemoryFault &&
                  multi_revoke_state.exception_pending &&
                  multi_revoke_state.pc == 0x300U &&
                  multi_revoke_state.srr0 == 0x3600U &&
                  multi_revoke_state.dar == transfer_ea + 4U &&
                  multi_revoke_state.gpr[4] == 0xA1B2C3D4U &&
                  multi_revoke_state.gpr[5] == 0x55667788U &&
                  multi_revoke_ram.read(0x30FFCU, first_page_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  multi_revoke_ram.read(0x50000U, second_page_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  multi_revoke_ram.read_u32_be(
                      multi_revoke_htab.lookup(vsid, first_ea,
                                               multi_revoke_ram).pte_address + 4U,
                      first_pte1_after) == onix360::memory::MemoryResult::Ok &&
                  multi_revoke_ram.read_u32_be(second_pte.pte_address + 4U,
                                               second_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  first_page_after == first_page_before &&
                  second_page_after ==
                      std::array<std::uint8_t, 4>{0U, 0U, 0U, 0U} &&
                  (first_pte1_after & 0x0C00U) == 0U &&
                  (second_pte1_after & 0x0C00U) == 0U,
              "revoked second-page permission rejects STSWI without data writes or PTE R/C updates");
    }

    // Successful STSWI across non-contiguous HTAB frames must set R and C
    // on both translations actually consumed by the transfer.
    {
        onix360::memory::PhysicalMemory success_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable success_htab;
        onix360::cpu::XenonThreadState success_state;
        constexpr std::uint32_t vsid = 0x789ABU;
        constexpr std::uint64_t first_ea = 0xF0000000ULL;
        constexpr std::uint64_t second_ea = 0xF0001000ULL;
        constexpr std::uint64_t transfer_ea = first_ea + 0xFFCU;
        check(success_htab.configure(0x10000U, 1024U, success_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  success_htab.insert(vsid, first_ea, 0x30000U, 2U,
                                      success_ram) ==
                      onix360::memory::MemoryResult::Ok &&
                  success_htab.insert(vsid, second_ea, 0x50000U, 2U,
                                      success_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures writable non-contiguous HTAB frames for successful STSWI");
        success_state.reset(0x3700U);
        success_state.segment_registers[15] = vsid;
        onix360::cpu::AddressSpaceMemoryBus success_bus{
            nullptr, &success_ram, &success_state, &success_htab};
        const auto callbacks = success_bus.callbacks();
        const auto first_preflight = success_bus.translate(
            transfer_ea, 4U, onix360::memory::Access::Write, false);
        const auto second_preflight = success_bus.translate(
            second_ea, 4U, onix360::memory::Access::Write, false);
        check(first_preflight.result == onix360::memory::MemoryResult::Ok &&
                  second_preflight.result == onix360::memory::MemoryResult::Ok,
              "successful multi-page STSWI preflight accepts both mapped pages");
        const auto first_pte = success_htab.lookup(vsid, first_ea, success_ram);
        const auto second_pte = success_htab.lookup(vsid, second_ea, success_ram);
        std::uint32_t first_pte1_before = 0U;
        std::uint32_t second_pte1_before = 0U;
        check(first_pte.result == onix360::memory::MemoryResult::Ok &&
                  second_pte.result == onix360::memory::MemoryResult::Ok &&
                  success_ram.read_u32_be(first_pte.pte_address + 4U,
                                          first_pte1_before) ==
                      onix360::memory::MemoryResult::Ok &&
                  success_ram.read_u32_be(second_pte.pte_address + 4U,
                                          second_pte1_before) ==
                      onix360::memory::MemoryResult::Ok &&
                  (first_pte1_before & 0x0C00U) == 0U &&
                  (second_pte1_before & 0x0C00U) == 0U,
              "successful STSWI begins with clear R/C bits on both PTEs");
        success_state.gpr[4] = 0xA1B2C3D4U;
        success_state.gpr[5] = 0x55667788U;
        success_state.gpr[6] = static_cast<std::uint32_t>(transfer_ea);
        constexpr std::uint32_t stswi =
            (31U << 26U) | (4U << 21U) | (6U << 16U) |
            (8U << 11U) | (725U << 1U);
        const auto result = execute_with_exception_delivery(
            success_state, stswi, {}, nullptr, &callbacks);
        if (result != StepResult::Executed || success_state.exception_pending) {
            const auto access = success_bus.last_access();
            std::cerr << "STSWI success diagnostic: step="
                      << static_cast<unsigned>(result)
                      << ", pending=" << success_state.exception_pending
                      << ", DAR=0x" << std::hex << success_state.dar
                      << ", accessEA=0x" << access.effective_address
                      << ", accessPA=0x" << access.physical_address
                      << ", accessResult=" << std::dec
                      << static_cast<unsigned>(access.result) << '\n';
        }
        std::array<std::uint8_t, 4> first_frame{};
        std::array<std::uint8_t, 4> second_frame{};
        std::uint32_t first_pte1_after = 0U;
        std::uint32_t second_pte1_after = 0U;
        check(result == StepResult::Executed &&
                  !success_state.exception_pending &&
                  success_state.pc == 0x3704U &&
                  success_ram.read(0x30FFCU, first_frame) ==
                      onix360::memory::MemoryResult::Ok &&
                  success_ram.read(0x50000U, second_frame) ==
                      onix360::memory::MemoryResult::Ok &&
                  success_ram.read_u32_be(first_pte.pte_address + 4U,
                                          first_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  success_ram.read_u32_be(second_pte.pte_address + 4U,
                                          second_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  first_frame ==
                      std::array<std::uint8_t, 4>{0xA1U, 0xB2U, 0xC3U, 0xD4U} &&
                  second_frame ==
                      std::array<std::uint8_t, 4>{0x55U, 0x66U, 0x77U, 0x88U} &&
                  (first_pte1_after & 0x0C00U) == 0x0C00U &&
                  (second_pte1_after & 0x0C00U) == 0x0C00U,
              "successful STSWI scatters bytes and sets R/C on both non-contiguous HTAB PTEs");
    }

    // A multi-page store must preflight the physical writability of every
    // PTE1 that needs R/C updates before changing any PTE or guest data.
    {
        onix360::memory::PhysicalMemory pte_write_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable pte_write_htab;
        onix360::cpu::XenonThreadState pte_write_state;
        constexpr std::uint32_t vsid = 0x654321U;
        constexpr std::uint64_t segment_base = 0xE0000000ULL;
        std::uint64_t first_ea = 0U;
        std::uint64_t second_ea = 0U;
        bool found_distinct_pte_pages = false;
        for (std::uint64_t page = 0U; page < 4096U; ++page) {
            const auto candidate = segment_base + page * 0x1000U;
            const auto first_group =
                onix360::memory::PowerPcHashedPageTable::page_hash(
                    vsid, candidate) & 1023U;
            const auto second_group =
                onix360::memory::PowerPcHashedPageTable::page_hash(
                    vsid, candidate + 0x1000U) & 1023U;
            if (first_group / 64U != second_group / 64U) {
                first_ea = candidate;
                second_ea = candidate + 0x1000U;
                found_distinct_pte_pages = true;
                break;
            }
        }
        check(pte_write_htab.configure(0x10000U, 1024U, pte_write_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  found_distinct_pte_pages &&
                  pte_write_htab.insert(vsid, first_ea, 0x30000U, 2U,
                                        pte_write_ram) ==
                      onix360::memory::MemoryResult::Ok &&
                  pte_write_htab.insert(vsid, second_ea, 0x50000U, 2U,
                                        pte_write_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures adjacent mappings whose PTEs occupy distinct HTAB backing pages");
        const auto first_pte = pte_write_htab.lookup(vsid, first_ea,
                                                     pte_write_ram);
        const auto second_pte = pte_write_htab.lookup(vsid, second_ea,
                                                      pte_write_ram);
        check(first_pte.result == onix360::memory::MemoryResult::Ok &&
                  second_pte.result == onix360::memory::MemoryResult::Ok &&
                  (first_pte.pte_address & ~0xFFFULL) !=
                      (second_pte.pte_address & ~0xFFFULL),
              "locates PTE1 words on separate physical backing pages");
        std::array<std::uint8_t, 4> first_seed{0x11U, 0x22U, 0x33U, 0x44U};
        std::array<std::uint8_t, 4> second_seed{0x55U, 0x66U, 0x77U, 0x88U};
        check(pte_write_ram.write(0x30FFCU, first_seed) ==
                  onix360::memory::MemoryResult::Ok &&
                  pte_write_ram.write(0x50000U, second_seed) ==
                  onix360::memory::MemoryResult::Ok &&
                  pte_write_ram.set_page_permissions(
                      second_pte.pte_address + 4U, 4U,
                      static_cast<std::uint8_t>(onix360::memory::Access::Read)) ==
                  onix360::memory::MemoryResult::Ok,
              "makes only the second PTE1 backing page read-only");
        pte_write_state.reset(0x3800U);
        pte_write_state.segment_registers[14] = vsid;
        pte_write_state.gpr[4] = 0xA1B2C3D4U;
        pte_write_state.gpr[5] = 0x55667788U;
        pte_write_state.gpr[6] =
            static_cast<std::uint32_t>(first_ea + 0xFFCU);
        onix360::cpu::AddressSpaceMemoryBus pte_write_bus{
            nullptr, &pte_write_ram, &pte_write_state, &pte_write_htab};
        const auto callbacks = pte_write_bus.callbacks();
        const auto first_preflight = pte_write_bus.translate(
            first_ea + 0xFFCU, 4U, onix360::memory::Access::Write, false);
        const auto second_preflight = pte_write_bus.translate(
            second_ea, 4U, onix360::memory::Access::Write, false);
        std::uint32_t first_pte1_before = 0U;
        std::uint32_t second_pte1_before = 0U;
        check(first_preflight.result == onix360::memory::MemoryResult::Ok &&
                  second_preflight.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  pte_write_ram.read_u32_be(first_pte.pte_address + 4U,
                                            first_pte1_before) ==
                      onix360::memory::MemoryResult::Ok &&
                  pte_write_ram.read_u32_be(second_pte.pte_address + 4U,
                                            second_pte1_before) ==
                      onix360::memory::MemoryResult::Ok &&
                  (first_pte1_before & 0x0C00U) == 0U &&
                  (second_pte1_before & 0x0C00U) == 0U,
              "preflight rejects a read-only second PTE1 without setting first-page R/C");
        constexpr std::uint32_t stswi =
            (31U << 26U) | (4U << 21U) | (6U << 16U) |
            (8U << 11U) | (725U << 1U);
        const auto result = execute_with_exception_delivery(
            pte_write_state, stswi, {}, nullptr, &callbacks);
        std::array<std::uint8_t, 4> first_after{};
        std::array<std::uint8_t, 4> second_after{};
        std::uint32_t first_pte1_after = 0U;
        std::uint32_t second_pte1_after = 0U;
        if (result != StepResult::MemoryFault ||
            !pte_write_state.exception_pending ||
            pte_write_state.pc != 0x300U ||
            pte_write_state.srr0 != 0x3800U ||
            pte_write_state.dar != second_ea ||
            first_after != first_seed || second_after != second_seed ||
            (first_pte1_after & 0x0C00U) != 0U ||
            (second_pte1_after & 0x0C00U) != 0U) {
            std::cerr << "STSWI atomic diagnostic: step="
                      << static_cast<unsigned>(result)
                      << ", pending=" << pte_write_state.exception_pending
                      << ", PC=0x" << std::hex << pte_write_state.pc
                      << ", SRR0=0x" << pte_write_state.srr0
                      << ", DAR=0x" << pte_write_state.dar
                      << ", expectedDAR=0x" << second_ea
                      << ", firstPTE1=0x" << first_pte1_after
                      << ", secondPTE1=0x" << second_pte1_after
                      << std::dec << ", firstDataChanged="
                      << (first_after != first_seed)
                      << ", secondDataChanged=" << (second_after != second_seed)
                      << '\n';
        }
        check(result == StepResult::MemoryFault &&
                  pte_write_state.exception_pending &&
                  pte_write_state.pc == 0x300U &&
                  pte_write_state.srr0 == 0x3800U &&
                  pte_write_state.dar == second_ea &&
                  pte_write_ram.read(0x30FFCU, first_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  pte_write_ram.read(0x50000U, second_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  pte_write_ram.read_u32_be(first_pte.pte_address + 4U,
                                            first_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  pte_write_ram.read_u32_be(second_pte.pte_address + 4U,
                                            second_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  first_after == first_seed && second_after == second_seed &&
                  (first_pte1_after & 0x0C00U) == 0U &&
                  (second_pte1_after & 0x0C00U) == 0U,
              "STSWI fails atomically when second PTE1 cannot accept R/C metadata");
    }

    // LSWI reads across pages must preflight the PTE1 write needed to set
    // R on every page before publishing any destination GPR.
    {
        onix360::memory::PhysicalMemory read_pte_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable read_pte_htab;
        onix360::cpu::XenonThreadState read_pte_state;
        constexpr std::uint32_t vsid = 0x456789U;
        constexpr std::uint64_t segment_base = 0xE0000000ULL;
        std::uint64_t first_ea = 0U;
        std::uint64_t second_ea = 0U;
        bool found_distinct_pte_pages = false;
        for (std::uint64_t page = 0U; page < 4096U; ++page) {
            const auto candidate = segment_base + page * 0x1000U;
            const auto first_group =
                onix360::memory::PowerPcHashedPageTable::page_hash(
                    vsid, candidate) & 1023U;
            const auto second_group =
                onix360::memory::PowerPcHashedPageTable::page_hash(
                    vsid, candidate + 0x1000U) & 1023U;
            if (first_group / 64U != second_group / 64U) {
                first_ea = candidate;
                second_ea = candidate + 0x1000U;
                found_distinct_pte_pages = true;
                break;
            }
        }
        check(read_pte_htab.configure(0x10000U, 1024U, read_pte_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  found_distinct_pte_pages &&
                  read_pte_htab.insert(vsid, first_ea, 0x30000U, 2U,
                                       read_pte_ram) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_pte_htab.insert(vsid, second_ea, 0x50000U, 2U,
                                       read_pte_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures adjacent readable pages with PTEs on distinct HTAB backing pages");
        const auto first_pte = read_pte_htab.lookup(vsid, first_ea,
                                                    read_pte_ram);
        const auto second_pte = read_pte_htab.lookup(vsid, second_ea,
                                                     read_pte_ram);
        check(first_pte.result == onix360::memory::MemoryResult::Ok &&
                  second_pte.result == onix360::memory::MemoryResult::Ok &&
                  (first_pte.pte_address & ~0xFFFULL) !=
                      (second_pte.pte_address & ~0xFFFULL),
              "locates both LSWI PTE1 words on separate physical backing pages");
        const std::array<std::uint8_t, 4> first_data{
            0x11U, 0x22U, 0x33U, 0x44U};
        const std::array<std::uint8_t, 4> second_data{
            0x55U, 0x66U, 0x77U, 0x88U};
        check(read_pte_ram.write(0x30FFCU, first_data) ==
                  onix360::memory::MemoryResult::Ok &&
                  read_pte_ram.write(0x50000U, second_data) ==
                  onix360::memory::MemoryResult::Ok &&
                  read_pte_ram.set_page_permissions(
                      second_pte.pte_address + 4U, 4U,
                      static_cast<std::uint8_t>(onix360::memory::Access::Read)) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds cross-page LSWI data and makes second PTE1 read-only");
        read_pte_state.reset(0x3900U);
        read_pte_state.segment_registers[14] = vsid;
        read_pte_state.gpr[6] = static_cast<std::uint32_t>(first_ea + 0xFFCU);
        read_pte_state.gpr[8] = 0xDEADBEEFU;
        read_pte_state.gpr[9] = 0xCAFEBABEU;
        onix360::cpu::AddressSpaceMemoryBus read_pte_bus{
            nullptr, &read_pte_ram, &read_pte_state, &read_pte_htab};
        const auto callbacks = read_pte_bus.callbacks();
        std::array<std::uint8_t, 8> direct_read_output{
            0xA5U, 0xA5U, 0xA5U, 0xA5U,
            0xA5U, 0xA5U, 0xA5U, 0xA5U};
        const auto direct_read_before = direct_read_output;
        check(!read_pte_bus.read_guest(first_ea + 0xFFCU, direct_read_output) &&
                  direct_read_output == direct_read_before &&
                  read_pte_bus.last_access().result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  read_pte_bus.last_access().effective_address == second_ea,
              "HTAB direct read keeps caller output unchanged when a later page denies access");
        const auto first_preflight = read_pte_bus.translate(
            first_ea + 0xFFCU, 4U, onix360::memory::Access::Read, false);
        const auto second_preflight = read_pte_bus.translate(
            second_ea, 4U, onix360::memory::Access::Read, false);
        std::uint32_t first_pte1_before = 0U;
        std::uint32_t second_pte1_before = 0U;
        check(first_preflight.result == onix360::memory::MemoryResult::Ok &&
                  second_preflight.result ==
                      onix360::memory::MemoryResult::PermissionDenied &&
                  read_pte_ram.read_u32_be(first_pte.pte_address + 4U,
                                           first_pte1_before) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_pte_ram.read_u32_be(second_pte.pte_address + 4U,
                                           second_pte1_before) ==
                      onix360::memory::MemoryResult::Ok &&
                  (first_pte1_before & 0x0C00U) == 0U &&
                  (second_pte1_before & 0x0C00U) == 0U,
              "LSWI read preflight rejects protected second PTE1 without setting first-page R");
        constexpr std::uint32_t lswi =
            (31U << 26U) | (8U << 21U) | (6U << 16U) |
            (8U << 11U) | (597U << 1U);
        onix360::cpu::GuestMemoryAccessResult failed_read{};
        const auto result = execute_with_exception_delivery(
            read_pte_state, lswi, {}, nullptr, &callbacks, &failed_read);
        std::array<std::uint8_t, 4> first_after{};
        std::array<std::uint8_t, 4> second_after{};
        std::uint32_t first_pte1_after = 0U;
        std::uint32_t second_pte1_after = 0U;
        check(result == StepResult::MemoryFault &&
                  read_pte_state.exception_pending &&
                  read_pte_state.pc == 0x300U &&
                  read_pte_state.srr0 == 0x3900U &&
                  read_pte_state.dar == second_ea &&
                  failed_read.effective_address == second_ea &&
                  failed_read.length == 4U &&
                  failed_read.access == onix360::memory::Access::Read &&
                  failed_read.result == onix360::memory::MemoryResult::PermissionDenied &&
                  read_pte_state.gpr[8] == 0xDEADBEEFU &&
                  read_pte_state.gpr[9] == 0xCAFEBABEU &&
                  read_pte_ram.read(0x30FFCU, first_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_pte_ram.read(0x50000U, second_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_pte_ram.read_u32_be(first_pte.pte_address + 4U,
                                           first_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_pte_ram.read_u32_be(second_pte.pte_address + 4U,
                                           second_pte1_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  first_after == first_data && second_after == second_data &&
                  (first_pte1_after & 0x0C00U) == 0U &&
                  (second_pte1_after & 0x0C00U) == 0U,
              "LSWI read fault preserves destination GPRs, data, and both PTE R/C fields");
    }

    // Successful cross-page LSWI must set R on both HTAB entries while
    // leaving C clear because the guest operation only reads memory.
    {
        onix360::memory::PhysicalMemory read_success_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable read_success_htab;
        onix360::cpu::XenonThreadState read_success_state;
        constexpr std::uint32_t vsid = 0x765432U;
        constexpr std::uint64_t first_ea = 0xF1000000ULL;
        constexpr std::uint64_t second_ea = 0xF1001000ULL;
        constexpr std::uint64_t transfer_ea = first_ea + 0xFFCU;
        check(read_success_htab.configure(0x10000U, 1024U,
                                          read_success_ram) ==
                  onix360::memory::MemoryResult::Ok &&
                  read_success_htab.insert(vsid, first_ea, 0x30000U, 2U,
                                           read_success_ram) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_success_htab.insert(vsid, second_ea, 0x50000U, 2U,
                                           read_success_ram) ==
                      onix360::memory::MemoryResult::Ok,
              "configures readable non-contiguous HTAB frames for LSWI");
        const auto first_pte = read_success_htab.lookup(
            vsid, first_ea, read_success_ram);
        const auto second_pte = read_success_htab.lookup(
            vsid, second_ea, read_success_ram);
        const std::array<std::uint8_t, 4> first_data{
            0x11U, 0x22U, 0x33U, 0x44U};
        const std::array<std::uint8_t, 4> second_data{
            0x55U, 0x66U, 0x77U, 0x88U};
        check(first_pte.result == onix360::memory::MemoryResult::Ok &&
                  second_pte.result == onix360::memory::MemoryResult::Ok &&
                  read_success_ram.write(0x30FFCU, first_data) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_success_ram.write(0x50000U, second_data) ==
                      onix360::memory::MemoryResult::Ok,
              "seeds LSWI source bytes in separate HTAB physical frames");
        std::uint32_t first_before = 0U;
        std::uint32_t second_before = 0U;
        check(read_success_ram.read_u32_be(first_pte.pte_address + 4U,
                                           first_before) ==
                  onix360::memory::MemoryResult::Ok &&
                  read_success_ram.read_u32_be(second_pte.pte_address + 4U,
                                               second_before) ==
                  onix360::memory::MemoryResult::Ok &&
                  (first_before & 0x0C00U) == 0U &&
                  (second_before & 0x0C00U) == 0U,
              "successful LSWI starts with R/C clear on both PTEs");
        read_success_state.reset(0x3920U);
        read_success_state.segment_registers[15] = vsid;
        read_success_state.gpr[6] = static_cast<std::uint32_t>(transfer_ea);
        read_success_state.gpr[8] = 0xAAAAAAAAU;
        read_success_state.gpr[9] = 0xBBBBBBBBU;
        onix360::cpu::AddressSpaceMemoryBus read_success_bus{
            nullptr, &read_success_ram, &read_success_state,
            &read_success_htab};
        const auto callbacks = read_success_bus.callbacks();
        constexpr std::uint32_t lswi =
            (31U << 26U) | (8U << 21U) | (6U << 16U) |
            (8U << 11U) | (597U << 1U);
        const auto result = execute_with_exception_delivery(
            read_success_state, lswi, {}, nullptr, &callbacks);
        std::uint32_t first_after = 0U;
        std::uint32_t second_after = 0U;
        check(result == StepResult::Executed &&
                  !read_success_state.exception_pending &&
                  read_success_state.pc == 0x3924U &&
                  read_success_state.gpr[8] == 0x11223344U &&
                  read_success_state.gpr[9] == 0x55667788U &&
                  read_success_ram.read_u32_be(first_pte.pte_address + 4U,
                                               first_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  read_success_ram.read_u32_be(second_pte.pte_address + 4U,
                                               second_after) ==
                      onix360::memory::MemoryResult::Ok &&
                  (first_after & 0x0C00U) == 0x0800U &&
                  (second_after & 0x0C00U) == 0x0800U,
              "successful LSWI gathers both frames, sets R on both PTEs, and leaves C clear");
    }

    // HTAB storage overlap checks use half-open ranges. A range ending
    // exactly at the HTAB base is disjoint; touching any table byte overlaps.
    {
        onix360::memory::PhysicalMemory overlap_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable overlap_table;
        check(overlap_table.configure(0x10000U, 1024U, overlap_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB for physical-overlap boundary tests");
        check(!overlap_table.overlaps_storage(0x0FFF0U, 0x10U),
              "HTAB overlap excludes a range ending at table base");
        check(overlap_table.overlaps_storage(0x0FFF0U, 0x11U),
              "HTAB overlap detects a range crossing table base");
        check(overlap_table.overlaps_storage(0x10000U, 1U),
              "HTAB overlap detects first table byte");
        check(overlap_table.overlaps_storage(0x1FFFFU, 2U),
              "HTAB overlap detects a range crossing table end");
        check(!overlap_table.overlaps_storage(0x20000U, 1U),
              "HTAB overlap excludes a range starting at table end");
        check(!overlap_table.overlaps_storage(0x10000U, 0U),
              "HTAB overlap treats empty ranges as disjoint");
        check(overlap_table.overlaps_storage(std::numeric_limits<std::uint64_t>::max(), 1U),
              "HTAB overlap conservatively rejects overflowing physical range");
    }


    // Sequential instruction fetch crosses a virtual-page boundary: the
    // instruction at the final aligned word of page one executes, then the
    // next fetch on page two must honor that page's physical Execute denial.
    {
        onix360::memory::PhysicalMemory fetch_boundary_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable fetch_boundary_htab;
        onix360::cpu::XenonThreadState fetch_boundary_state;
        constexpr std::uint32_t vsid = 0x5A1234U;
        constexpr std::uint64_t first_ea = 0xF2000000ULL;
        constexpr std::uint64_t second_ea = 0xF2001000ULL;
        constexpr std::uint64_t last_instruction_ea = first_ea + 0xFFCU;
        constexpr std::uint32_t first_pa = 0x30000U;
        constexpr std::uint32_t second_pa = 0x50000U;
        const std::array<std::uint8_t, 4> nop{
            0x60U, 0x00U, 0x00U, 0x00U};
        check(fetch_boundary_htab.configure(0x10000U, 1024U,
                                            fetch_boundary_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              fetch_boundary_htab.insert(vsid, first_ea, first_pa, 2U,
                                         fetch_boundary_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              fetch_boundary_htab.insert(vsid, second_ea, second_pa, 2U,
                                         fetch_boundary_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              fetch_boundary_ram.write(first_pa + 0xFFCU, nop) ==
                  onix360::memory::MemoryResult::Ok &&
              fetch_boundary_ram.write(second_pa, nop) ==
                  onix360::memory::MemoryResult::Ok,
              "maps adjacent HTAB instruction pages and seeds boundary NOPs");
        check(fetch_boundary_ram.set_page_permissions(
                  second_pa, onix360::memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Write)) ==
                  onix360::memory::MemoryResult::Ok,
              "removes physical Execute from the second instruction page");
        fetch_boundary_state.reset(last_instruction_ea);
        fetch_boundary_state.segment_registers[15] = vsid;
        onix360::cpu::AddressSpaceMemoryBus fetch_boundary_bus{
            nullptr, &fetch_boundary_ram, &fetch_boundary_state,
            &fetch_boundary_htab};
        const auto fetch_boundary_callbacks = fetch_boundary_bus.callbacks();
        check(fetch_and_execute_with_exception_delivery(
                  fetch_boundary_state, fetch_boundary_callbacks) ==
                  StepResult::Executed &&
              !fetch_boundary_state.exception_pending &&
              fetch_boundary_state.pc == second_ea,
              "instruction at final aligned word executes and advances to next page");
        onix360::cpu::GuestMemoryAccessResult boundary_fetch_fault{};
        check(fetch_and_execute_with_exception_delivery(
                  fetch_boundary_state, fetch_boundary_callbacks,
                  &boundary_fetch_fault) == StepResult::MemoryFault &&
              fetch_boundary_state.exception_pending &&
              fetch_boundary_state.pc == 0x400U &&
              fetch_boundary_state.exception_vector == 0x400U &&
              fetch_boundary_state.srr0 == second_ea &&
              fetch_boundary_state.dar == second_ea &&
              boundary_fetch_fault.effective_address == second_ea &&
              boundary_fetch_fault.access ==
                  onix360::memory::Access::Execute &&
              boundary_fetch_fault.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "next-page instruction fetch reports precise instruction-storage exception");
    }


    // Warm the next page's translation, execute the preceding instruction,
    // then remap the next page before its fetch. The cache must observe the
    // new physical frame and enforce its current Execute permission.
    {
        onix360::memory::PhysicalMemory remap_fetch_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable remap_fetch_htab;
        onix360::cpu::XenonThreadState remap_fetch_state;
        constexpr std::uint32_t vsid = 0x5B2345U;
        constexpr std::uint64_t first_ea = 0xF3000000ULL;
        constexpr std::uint64_t second_ea = 0xF3001000ULL;
        constexpr std::uint64_t final_word_ea = first_ea + 0xFFCU;
        constexpr std::uint32_t first_pa = 0x30000U;
        constexpr std::uint32_t old_second_pa = 0x50000U;
        constexpr std::uint32_t new_second_pa = 0x70000U;
        const std::array<std::uint8_t, 4> nop{
            0x60U, 0x00U, 0x00U, 0x00U};
        check(remap_fetch_htab.configure(0x10000U, 1024U,
                                         remap_fetch_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              remap_fetch_htab.insert(vsid, first_ea, first_pa, 2U,
                                      remap_fetch_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              remap_fetch_htab.insert(vsid, second_ea, old_second_pa, 2U,
                                      remap_fetch_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              remap_fetch_ram.write(first_pa + 0xFFCU, nop) ==
                  onix360::memory::MemoryResult::Ok &&
              remap_fetch_ram.write(old_second_pa, nop) ==
                  onix360::memory::MemoryResult::Ok &&
              remap_fetch_ram.write(new_second_pa, nop) ==
                  onix360::memory::MemoryResult::Ok,
              "configures executable adjacent HTAB pages and seeds both candidate frames");
        remap_fetch_state.reset(final_word_ea);
        remap_fetch_state.segment_registers[15] = vsid;
        onix360::cpu::AddressSpaceMemoryBus remap_fetch_bus{
            nullptr, &remap_fetch_ram, &remap_fetch_state,
            &remap_fetch_htab};
        const auto remap_fetch_callbacks = remap_fetch_bus.callbacks();
        const auto old_translation = remap_fetch_bus.translate(
            second_ea, 4U, onix360::memory::Access::Execute);
        const auto second_pte = remap_fetch_htab.lookup(
            vsid, second_ea, remap_fetch_ram);
        const auto lookups_before_remap = remap_fetch_htab.lookup_counters().lookups;
        check(old_translation.result == onix360::memory::MemoryResult::Ok &&
              old_translation.physical_address == old_second_pa &&
              second_pte.result == onix360::memory::MemoryResult::Ok,
              "warms cached executable translation for the following page");
        check(fetch_and_execute_with_exception_delivery(
                  remap_fetch_state, remap_fetch_callbacks) ==
                  StepResult::Executed &&
              remap_fetch_state.pc == second_ea &&
              !remap_fetch_state.exception_pending,
              "executes final instruction on first page before remapping next page");
        check(remap_fetch_ram.write_u32_be(
                  second_pte.pte_address + 4U, new_second_pa | 2U) ==
                  onix360::memory::MemoryResult::Ok &&
              remap_fetch_ram.set_page_permissions(
                  new_second_pa, onix360::memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Write)) ==
                  onix360::memory::MemoryResult::Ok,
              "remaps second PTE to a physical frame without Execute permission");
        onix360::cpu::GuestMemoryAccessResult remapped_fetch_fault{};
        check(fetch_and_execute_with_exception_delivery(
                  remap_fetch_state, remap_fetch_callbacks,
                  &remapped_fetch_fault) == StepResult::MemoryFault &&
              remap_fetch_state.exception_pending &&
              remap_fetch_state.pc == 0x400U &&
              remap_fetch_state.exception_vector == 0x400U &&
              remap_fetch_state.srr0 == second_ea &&
              remap_fetch_state.dar == second_ea &&
              remapped_fetch_fault.effective_address == second_ea &&
              remapped_fetch_fault.access ==
                  onix360::memory::Access::Execute &&
              remapped_fetch_fault.result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
              remap_fetch_htab.lookup_counters().lookups >
                  lookups_before_remap,
              "next fetch observes remapped frame and delivers precise instruction-storage exception");
    }


    // A guest store targeting the physical HTAB backing region is allowed
    // only through its translated mapping, but must invalidate cached walks
    // because it can alter guest-visible PTE contents.
    {
        onix360::memory::PhysicalMemory htab_store_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable htab_store_table;
        onix360::cpu::XenonThreadState htab_store_state;
        constexpr std::uint32_t htab_store_vsid = 0x56789AU;
        constexpr std::uint64_t htab_store_ea = 0x40000000ULL;
        constexpr std::uint32_t htab_store_page = 0x10000U;
        constexpr std::uint32_t guest_store_value = 0xA1B2C3D4U;
        check(htab_store_table.configure(0x10000U, 1024U, htab_store_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              htab_store_table.insert(htab_store_vsid, htab_store_ea,
                                      htab_store_page, 2U, htab_store_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "configures guest mapping into HTAB physical backing storage");
        auto mapped_store_pte = htab_store_table.lookup(
            htab_store_vsid, htab_store_ea, htab_store_ram);
        std::uint64_t target_pte1 = 0U;
        bool found_invalid_slot = false;
        const auto mapped_metadata_page =
            mapped_store_pte.pte_address &
            ~std::uint64_t{onix360::memory::PhysicalMemory::page_size - 1U};
        check(htab_store_table.insert(
                  htab_store_vsid, htab_store_ea,
                  static_cast<std::uint32_t>(mapped_metadata_page), 2U,
                  htab_store_ram) == onix360::memory::MemoryResult::Ok,
              "maps guest alias onto the physical page containing its PTE");
        mapped_store_pte = htab_store_table.lookup(
            htab_store_vsid, htab_store_ea, htab_store_ram);
        for (std::uint64_t address = mapped_metadata_page;
             address + 8U <= mapped_metadata_page +
                 onix360::memory::PhysicalMemory::page_size;
             address += 8U) {
            std::uint32_t pte0{};
            if (htab_store_ram.read_u32_be(address, pte0) !=
                    onix360::memory::MemoryResult::Ok)
                continue;
            if ((pte0 & 0x80000000U) == 0U &&
                address != mapped_store_pte.pte_address) {
                target_pte1 = address + 4U;
                found_invalid_slot = true;
                break;
            }
        }
        check(mapped_store_pte.result == onix360::memory::MemoryResult::Ok &&
              found_invalid_slot,
              "finds an unused PTE slot in the mapped HTAB storage page");
        htab_store_state.reset(0x3A00U);
        htab_store_state.segment_registers[4] = htab_store_vsid;
        htab_store_state.gpr[3] = guest_store_value;
        htab_store_state.gpr[6] = htab_store_ea;
        onix360::cpu::AddressSpaceMemoryBus htab_store_bus{
            nullptr, &htab_store_ram, &htab_store_state, &htab_store_table};
        const auto htab_store_callbacks = htab_store_bus.callbacks();
        const auto warmed_store_translation = htab_store_bus.translate(
            htab_store_ea, 4U, onix360::memory::Access::Write);
        check(warmed_store_translation.result ==
                  onix360::memory::MemoryResult::Ok &&
              htab_store_table.overlaps_storage(
                  warmed_store_translation.physical_address, 4U) &&
              std::any_of(htab_store_bus.hashed_translation_cache.begin(),
                          htab_store_bus.hashed_translation_cache.end(),
                          [](const auto& entry) { return entry.valid; }),
              "warms a cached guest-write translation into HTAB storage");
        const auto htab_lookups_before_store =
            htab_store_table.lookup_counters().lookups;
        check(execute_with_exception_delivery(
                  htab_store_state, d_form(36U, 3U, 6U,
                      static_cast<std::int16_t>(target_pte1 - mapped_metadata_page)),
                  {}, nullptr, &htab_store_callbacks) == StepResult::Executed &&
              !htab_store_state.exception_pending &&
              htab_store_state.pc == 0x3A04U,
              "guest STW writes through the translated HTAB backing mapping");
        std::uint32_t stored_pte1{};
        std::uint32_t target_pte0{};
        check(htab_store_ram.read_u32_be(target_pte1, stored_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              htab_store_ram.read_u32_be(target_pte1 - 4U, target_pte0) ==
                  onix360::memory::MemoryResult::Ok &&
              stored_pte1 == guest_store_value &&
              (target_pte0 & 0x80000000U) == 0U,
              "guest STW updates unused PTE1 data without making its PTE valid");
        check(std::none_of(htab_store_bus.hashed_translation_cache.begin(),
                           htab_store_bus.hashed_translation_cache.end(),
                           [&](const auto& entry) {
                               return entry.valid &&
                                      entry.vsid == htab_store_vsid &&
                                      entry.effective_page ==
                                          (htab_store_ea & ~std::uint64_t{0xFFFU});
                           }),
              "HTAB metadata-page write invalidates the cached mapping on that page");
        const auto post_store_translation = htab_store_bus.translate(
            htab_store_ea, 4U, onix360::memory::Access::Read);
        check(post_store_translation.result ==
                  onix360::memory::MemoryResult::Ok &&
              htab_store_table.lookup_counters().lookups >
                  htab_lookups_before_store,
              "next guest access re-walks the mapping after same-page HTAB write");
    }


    // Use a second guest alias of the HTAB backing page to mutate a live PTE.
    // This proves that guest-visible RPN, PP and Valid changes are observed
    // after cache invalidation, not merely that arbitrary HTAB writes flush.
    {
        onix360::memory::PhysicalMemory pte_mutation_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable pte_mutation_table;
        onix360::cpu::XenonThreadState pte_mutation_state;
        constexpr std::uint32_t mutation_vsid = 0x567800U;
        constexpr std::uint64_t mapped_ea = 0x41000000ULL;
        constexpr std::uint64_t alias_ea = mapped_ea + 0x1000ULL;
        constexpr std::uint32_t htab_physical = 0x10000U;
        constexpr std::uint32_t replacement_frame = 0x30000U;
        constexpr std::uint32_t replacement_pp2 = replacement_frame | 2U;
        constexpr std::uint32_t replacement_pp1 = replacement_frame | 1U;
        const std::array<std::uint8_t, 4> replacement_data{
            0xDEU, 0xADU, 0xBEU, 0xEFU};
        check(pte_mutation_table.configure(htab_physical, 1024U,
                                           pte_mutation_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              pte_mutation_table.insert(mutation_vsid, mapped_ea,
                                        htab_physical, 2U,
                                        pte_mutation_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              pte_mutation_table.insert(mutation_vsid, alias_ea,
                                        htab_physical, 2U,
                                        pte_mutation_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              pte_mutation_ram.write(replacement_frame, replacement_data) ==
                  onix360::memory::MemoryResult::Ok,
              "configures original and alias guest mappings of HTAB storage");
        const auto original_pte = pte_mutation_table.lookup(
            mutation_vsid, mapped_ea, pte_mutation_ram);
        const auto alias_pte = pte_mutation_table.lookup(
            mutation_vsid, alias_ea, pte_mutation_ram);
        check(original_pte.result == onix360::memory::MemoryResult::Ok &&
              alias_pte.result == onix360::memory::MemoryResult::Ok &&
              original_pte.pte_address == htab_physical &&
              alias_pte.pte_address == htab_physical + 0x40U,
              "places both live PTEs in the first HTAB backing page");
        pte_mutation_state.reset(0x3B00U);
        pte_mutation_state.segment_registers[4] = mutation_vsid;
        pte_mutation_state.gpr[6] = alias_ea;
        onix360::cpu::AddressSpaceMemoryBus pte_mutation_bus{
            nullptr, &pte_mutation_ram, &pte_mutation_state,
            &pte_mutation_table};
        const auto pte_mutation_callbacks = pte_mutation_bus.callbacks();
        const auto old_mapping = pte_mutation_bus.translate(
            mapped_ea, 4U, onix360::memory::Access::Read);
        check(old_mapping.result == onix360::memory::MemoryResult::Ok &&
              old_mapping.physical_address == htab_physical,
              "warms original guest translation before PTE mutation");
        pte_mutation_state.gpr[3] = replacement_pp2;
        check(execute_with_exception_delivery(
                  pte_mutation_state, d_form(36U, 3U, 6U, 4),
                  {}, nullptr, &pte_mutation_callbacks) == StepResult::Executed &&
              !pte_mutation_state.exception_pending,
              "guest STW changes live PTE1 RPN through the alias mapping");
        const auto remapped_pte = pte_mutation_table.lookup(
            mutation_vsid, mapped_ea, pte_mutation_ram);
        check(remapped_pte.result == onix360::memory::MemoryResult::Ok &&
              remapped_pte.physical_address == replacement_frame &&
              remapped_pte.pp == 2U &&
              std::none_of(pte_mutation_bus.hashed_translation_cache.begin(),
                           pte_mutation_bus.hashed_translation_cache.end(),
                           [](const auto& entry) { return entry.valid; }),
              "RPN rewrite is visible and flushes cached translation");
        std::array<std::uint8_t, 4> remapped_data{};
        check(pte_mutation_callbacks.read(pte_mutation_callbacks.context,
                                          mapped_ea, remapped_data) &&
              remapped_data == replacement_data,
              "guest read after RPN rewrite reaches replacement physical frame");
        pte_mutation_state.gpr[3] = replacement_pp1;
        check(execute_with_exception_delivery(
                  pte_mutation_state, d_form(36U, 3U, 6U, 4),
                  {}, nullptr, &pte_mutation_callbacks) == StepResult::Executed,
              "guest STW changes live PTE1 PP permission field");
        pte_mutation_state.segment_registers[4] =
            mutation_vsid | onix360::cpu::segment_key_supervisor_mask;
        const auto restricted_write = pte_mutation_bus.translate(
            mapped_ea, 4U, onix360::memory::Access::Write);
        check(restricted_write.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "next write translation enforces guest-updated PP permissions");
        pte_mutation_state.segment_registers[4] = mutation_vsid;
        pte_mutation_state.gpr[3] = 0U;
        check(execute_with_exception_delivery(
                  pte_mutation_state, d_form(36U, 3U, 6U, 0),
                  {}, nullptr, &pte_mutation_callbacks) == StepResult::Executed,
              "guest STW clears Valid in the live PTE0 through alias mapping");
        const auto invalidated_mapping = pte_mutation_bus.translate(
            mapped_ea, 4U, onix360::memory::Access::Read);
        check(invalidated_mapping.result ==
                  onix360::memory::MemoryResult::Unmapped &&
              std::none_of(pte_mutation_bus.hashed_translation_cache.begin(),
                           pte_mutation_bus.hashed_translation_cache.end(),
                           [](const auto& entry) { return entry.valid; }),
              "clearing PTE0.Valid prevents stale cached mapping reuse");
    }


    // Mutate a live secondary-hash PTE through a guest alias. This exercises
    // the guest STW coherence path for secondary entries, not just host edits.
    {
        onix360::memory::PhysicalMemory secondary_guest_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable secondary_guest_htab;
        onix360::cpu::XenonThreadState secondary_guest_state;
        constexpr std::uint32_t vsid = 0x523456U;
        constexpr std::uint32_t alias_vsid = vsid + 1U;
        constexpr std::uint64_t target_ea = 0x10000000ULL;
        constexpr std::uint64_t alias_ea = 0x20000000ULL;
        constexpr std::uint32_t old_frame = 0x30000U;
        constexpr std::uint32_t new_frame = 0x50000U;
        const std::array<std::uint8_t, 4> old_data{0x11U, 0x22U, 0x33U, 0x44U};
        const std::array<std::uint8_t, 4> new_data{0x91U, 0x82U, 0x73U, 0x64U};
        check(secondary_guest_htab.configure(0x10000U, 1024U,
                    secondary_guest_ram) == onix360::memory::MemoryResult::Ok &&
              secondary_guest_ram.write(old_frame, old_data) ==
                    onix360::memory::MemoryResult::Ok &&
              secondary_guest_ram.write(new_frame, new_data) ==
                    onix360::memory::MemoryResult::Ok,
              "configures guest secondary-PTE mutation fixture");
        bool primary_full = true;
        for (std::uint64_t slot = 1U; slot <=
             onix360::memory::PowerPcHashedPageTable::entries_per_group; ++slot) {
            if (secondary_guest_htab.insert(vsid,
                    target_ea + slot * 0x400000ULL, old_frame, 2U,
                    secondary_guest_ram) != onix360::memory::MemoryResult::Ok) {
                primary_full = false;
                break;
            }
        }
        check(primary_full, "fills primary hash group before guest secondary-PTE test");
        check(secondary_guest_htab.insert(vsid, target_ea, old_frame, 2U,
                    secondary_guest_ram) == onix360::memory::MemoryResult::Ok,
              "inserts target guest mapping into secondary hash group");
        const auto target_pte = secondary_guest_htab.lookup(
            vsid, target_ea, secondary_guest_ram);
        check(target_pte.result == onix360::memory::MemoryResult::Ok &&
              target_pte.secondary,
              "confirms guest-mutable target is a secondary-hash PTE");
        constexpr std::uint32_t independent_frame = 0x70000U;
        std::uint64_t same_page_data_ea = 0U;
        bool found_same_page_primary = false;
        for (std::uint64_t page = 2U; page < 2048U; ++page) {
            const auto candidate = target_ea + page * 0x1000ULL;
            if (secondary_guest_htab.insert(vsid, candidate, independent_frame,
                    2U, secondary_guest_ram) != onix360::memory::MemoryResult::Ok)
                continue;
            const auto candidate_pte = secondary_guest_htab.lookup(
                vsid, candidate, secondary_guest_ram);
            if (candidate_pte.result == onix360::memory::MemoryResult::Ok &&
                !candidate_pte.secondary &&
                (candidate_pte.pte_address & ~std::uint64_t{0xFFFU}) ==
                    (target_pte.pte_address & ~std::uint64_t{0xFFFU})) {
                same_page_data_ea = candidate;
                found_same_page_primary = true;
                break;
            }
        }
        check(found_same_page_primary,
              "finds a primary PTE sharing the secondary target metadata page");
        const auto same_page_pte = secondary_guest_htab.lookup(
            vsid, same_page_data_ea, secondary_guest_ram);
        const auto same_page_pte1_offset = static_cast<std::int16_t>(
            same_page_pte.pte_address + 4U -
            (target_pte.pte_address & ~std::uint64_t{0xFFFU}));
        check(same_page_pte.result == onix360::memory::MemoryResult::Ok &&
              !same_page_pte.secondary &&
              (same_page_pte.pte_address & ~std::uint64_t{0xFFFU}) ==
                  (target_pte.pte_address & ~std::uint64_t{0xFFFU}),
              "records peer primary PTE1 offset in shared HTAB metadata page");
        std::uint64_t independent_data_ea = 0U;
        const std::array<std::uint8_t, 4> independent_data{
            0xA1U, 0xB2U, 0xC3U, 0xD4U};
        bool found_primary_independent = false;
        std::uint64_t independent_pte_address = 0U;
        for (std::uint64_t page = 2U; page < 2048U; ++page) {
            const auto candidate = target_ea + page * 0x1000ULL;
            if (secondary_guest_htab.insert(vsid, candidate, independent_frame,
                    2U, secondary_guest_ram) != onix360::memory::MemoryResult::Ok)
                continue;
            const auto candidate_pte = secondary_guest_htab.lookup(
                vsid, candidate, secondary_guest_ram);
            if (candidate_pte.result == onix360::memory::MemoryResult::Ok &&
                !candidate_pte.secondary &&
                (candidate_pte.pte_address & ~std::uint64_t{0xFFFU}) !=
                    (target_pte.pte_address & ~std::uint64_t{0xFFFU})) {
                independent_data_ea = candidate;
                independent_pte_address = candidate_pte.pte_address;
                found_primary_independent = true;
                break;
            }
        }
        check(found_primary_independent &&
              (independent_pte_address & ~std::uint64_t{0xFFFU}) !=
                  (target_pte.pte_address & ~std::uint64_t{0xFFFU}) &&
              secondary_guest_ram.write(independent_frame, independent_data) ==
                  onix360::memory::MemoryResult::Ok,
              "adds an independent primary-hash mapping beside secondary target");
        const auto pte_page = static_cast<std::uint32_t>(
            target_pte.pte_address & ~std::uint64_t{0xFFFU});
        const auto pte_offset = static_cast<unsigned>(
            target_pte.pte_address + 4U - pte_page);
        check(secondary_guest_htab.insert(alias_vsid, alias_ea, pte_page, 2U,
                    secondary_guest_ram) == onix360::memory::MemoryResult::Ok,
              "maps physical page containing secondary PTE with a distinct alias VSID");
        secondary_guest_state.reset(0x3C00U);
        secondary_guest_state.segment_registers[1] = vsid;
        secondary_guest_state.segment_registers[2] = alias_vsid;
        secondary_guest_state.gpr[6] = static_cast<std::uint32_t>(alias_ea);
        secondary_guest_state.gpr[3] = new_frame | 2U;
        onix360::cpu::AddressSpaceMemoryBus secondary_guest_bus{
            nullptr, &secondary_guest_ram, &secondary_guest_state,
            &secondary_guest_htab};
        const auto secondary_guest_callbacks = secondary_guest_bus.callbacks();
        std::array<std::uint8_t, 4> before{};
        const bool warmed_secondary = secondary_guest_callbacks.read(
            secondary_guest_callbacks.context, target_ea, before);
        if (!warmed_secondary || before != old_data) {
            const auto translated = secondary_guest_bus.translate(
                target_ea, 4U, onix360::memory::Access::Read);
            const auto access = secondary_guest_bus.last_access();
            std::cerr << "secondary HTAB warm diagnostic: read="
                      << warmed_secondary << ", bytes="
                      << static_cast<unsigned>(before[0]) << ','
                      << static_cast<unsigned>(before[1]) << ','
                      << static_cast<unsigned>(before[2]) << ','
                      << static_cast<unsigned>(before[3])
                      << ", translate="
                      << static_cast<unsigned>(translated.result)
                      << ", physical=" << translated.physical_address
                      << ", PTE physical=" << target_pte.physical_address
                      << ", PP=" << static_cast<unsigned>(target_pte.pp)
                      << ", secondary=" << target_pte.secondary
                      << ", last=" << static_cast<unsigned>(access.result)
                      << ", EA=" << access.effective_address
                      << ", PA=" << access.physical_address << '\n';
        }
        check(warmed_secondary && before == old_data,
              "warms guest-accessible secondary translation before mutation");
        std::array<std::uint8_t, 4> same_page_before{};
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    same_page_data_ea, same_page_before) &&
              same_page_before == independent_data,
              "warms same-metadata-page primary translation before secondary PTE edit");
        std::array<std::uint8_t, 4> independent_before{};
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    independent_data_ea, independent_before) &&
              independent_before == independent_data,
              "warms an independent primary-hash translation before secondary PTE edit");
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, pte_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW rewrites secondary PTE1 through its HTAB alias");
        const auto remapped = secondary_guest_htab.lookup(
            vsid, target_ea, secondary_guest_ram);
        std::array<std::uint8_t, 4> after{};
        check(remapped.result == onix360::memory::MemoryResult::Ok &&
              remapped.secondary && remapped.physical_address == new_frame &&
              secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, after) && after == new_data,
              "secondary mapping re-walks and reads replacement frame after guest PTE write");
        const auto lookups_before_same_page_recheck =
            secondary_guest_htab.lookup_counters().lookups;
        same_page_before.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    same_page_data_ea, same_page_before) &&
              same_page_before == independent_data &&
              secondary_guest_htab.lookup_counters().lookups >
                    lookups_before_same_page_recheck,
              "same-page primary PTE re-walks after secondary PTE metadata mutation");
        const auto lookups_before_independent_recheck =
            secondary_guest_htab.lookup_counters().lookups;
        independent_before.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    independent_data_ea, independent_before) &&
              independent_before == independent_data &&
              secondary_guest_htab.lookup_counters().lookups ==
                    lookups_before_independent_recheck,
              "secondary PTE guest write preserves independent primary cache entry");
        // A complete 8-byte guest PTE store spans PTE0 and PTE1. It must
        // invalidate the edited translation and same-metadata-page entries,
        // but leave a cached translation backed by another physical PTE page.
        std::array<std::uint8_t,
            onix360::memory::PowerPcHashedPageTable::pte_size> full_pte_image{};
        const auto pte_bytes = secondary_guest_ram.raw_bytes();
        std::copy_n(pte_bytes.begin() +
                        static_cast<std::size_t>(target_pte.pte_address),
                    full_pte_image.size(), full_pte_image.begin());
        std::array<std::uint8_t, 4> target_before_full_store{};
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, target_before_full_store) &&
              target_before_full_store == new_data,
              "warms secondary PTE translation before full-width PTE store");
        check(secondary_guest_callbacks.write(
                    secondary_guest_callbacks.context,
                    alias_ea + static_cast<std::uint64_t>(pte_offset - 4U),
                    full_pte_image),
              "guest bus accepts full 8-byte PTE0/PTE1 metadata store");
        const auto lookups_before_full_store_recheck =
            secondary_guest_htab.lookup_counters().lookups;
        after.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, after) && after == new_data &&
              secondary_guest_htab.lookup_counters().lookups >
                    lookups_before_full_store_recheck,
              "full-width PTE store forces edited secondary mapping to re-walk");
        const auto lookups_before_full_store_independent =
            secondary_guest_htab.lookup_counters().lookups;
        independent_before.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    independent_data_ea, independent_before) &&
              independent_before == independent_data &&
              secondary_guest_htab.lookup_counters().lookups ==
                    lookups_before_full_store_independent,
              "full-width secondary PTE store preserves unrelated primary cache entry");
        same_page_before.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    same_page_data_ea, same_page_before) &&
              same_page_before == independent_data,
              "rewarms peer translation before guest PTE permission mutation");
        secondary_guest_state.gpr[3] = independent_frame | 1U;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, same_page_pte1_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW revokes write permission in peer primary PTE1");
        secondary_guest_state.segment_registers[1] =
            vsid | onix360::cpu::segment_key_supervisor_mask;
        std::array<std::uint8_t, 4> peer_read_after_revoke{};
        check(secondary_guest_callbacks.read(
                    secondary_guest_callbacks.context, same_page_data_ea,
                    peer_read_after_revoke) &&
              peer_read_after_revoke == independent_data,
              "peer PP=01 preserves supervisor read access after cache invalidation");
        const auto denied_peer_write = secondary_guest_bus.translate(
            same_page_data_ea, 4U, onix360::memory::Access::Write);
        check(denied_peer_write.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "peer PTE permission revocation denies write after re-walk");
        secondary_guest_state.segment_registers[1] = vsid;
        secondary_guest_state.gpr[3] = new_frame | 1U;
        const auto secondary_pte_write_step = execute_with_exception_delivery(
            secondary_guest_state, d_form(36U, 3U, 6U, pte_offset),
            {}, nullptr, &secondary_guest_callbacks);
        const auto secondary_pte_after_write = secondary_guest_htab.lookup(
            vsid, target_ea, secondary_guest_ram);
        std::uint32_t secondary_pte1_after_write{};
        (void)secondary_guest_ram.read_u32_be(
            secondary_pte_after_write.pte_address + 4U,
            secondary_pte1_after_write);
        const bool target_cache_still_valid = std::any_of(
            secondary_guest_bus.hashed_translation_cache.begin(),
            secondary_guest_bus.hashed_translation_cache.end(),
            [&](const auto& entry) {
                return entry.valid && entry.vsid == vsid &&
                       entry.effective_page ==
                           (target_ea & ~std::uint64_t{0xFFFU});
            });
        if (secondary_pte_write_step != StepResult::Executed ||
            secondary_pte_after_write.physical_address != new_frame ||
            target_cache_still_valid) {
            std::cerr << "secondary PTE write diagnostic: step="
                      << static_cast<unsigned>(secondary_pte_write_step)
                      << ", ptePA=0x" << std::hex
                      << secondary_pte_after_write.physical_address
                      << ", pteAddr=0x" << secondary_pte_after_write.pte_address
                      << ", metadataPage=0x" << pte_page
                      << ", pteOffset=0x" << pte_offset
                      << ", pte1=0x" << secondary_pte1_after_write
                      << ", aliasVSID=0x" << alias_vsid
                      << ", SR2=0x" << secondary_guest_state.segment_registers[2]
                      << std::dec << ", cacheTargetValid="
                      << target_cache_still_valid << '\n';
        }
        check(secondary_pte_write_step == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW changes PP field in active secondary PTE1");
        secondary_guest_state.segment_registers[1] =
            vsid | onix360::cpu::segment_key_supervisor_mask;
        std::array<std::uint8_t, 4> secondary_read_after_revoke{};
        check(secondary_guest_callbacks.read(
                    secondary_guest_callbacks.context, target_ea,
                    secondary_read_after_revoke) &&
              secondary_read_after_revoke == new_data,
              "secondary PP=01 preserves supervisor read access after cache invalidation");
        const auto denied_secondary_write = secondary_guest_bus.translate(
            target_ea, 4U, onix360::memory::Access::Write);
        check(denied_secondary_write.result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "secondary PTE permission revocation blocks subsequent guest write");

        // Kp is selected only in problem state. PP=01 permits writes with
        // Kp clear, but becomes read-only when Kp is set. Warm both mappings
        // before changing the key so the permission checks also exercise
        // cached translations rather than relying on fresh HTAB walks.
        secondary_guest_state.segment_registers[1] = vsid;
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok,
              "warms primary and secondary mappings before Kp state switch");
        const auto lookups_before_kp_switch =
            secondary_guest_htab.lookup_counters().lookups;
        secondary_guest_state.msr = (1ULL << 14U);
        secondary_guest_state.segment_registers[1] =
            vsid | onix360::cpu::segment_key_problem_mask;
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "problem-state Kp=1 makes secondary PP=01 mapping read-only");
        check(secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "problem-state Kp=1 makes primary peer PP=01 mapping read-only");
        secondary_guest_state.segment_registers[1] = vsid;
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok,
              "problem-state Kp=0 permits writes to both PP=01 mappings");
        check(secondary_guest_htab.lookup_counters().lookups ==
                  lookups_before_kp_switch,
              "Ks/Kp state switches re-evaluate permissions without HTAB cache misses");
        secondary_guest_state.msr = 0U;
        secondary_guest_state.segment_registers[1] = vsid;
        secondary_guest_state.gpr[3] = new_frame;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, pte_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW sets secondary PTE PP=00");
        secondary_guest_state.segment_registers[1] =
            vsid | onix360::cpu::segment_key_supervisor_mask;
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
              secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "secondary PP=00 with Ks denies both read and write");
        secondary_guest_state.segment_registers[1] = vsid;
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok,
              "secondary PP=00 without Ks allows read and write");
        secondary_guest_state.gpr[3] = new_frame | 3U;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, pte_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW sets secondary PTE PP=11");
        for (const auto key_mask : {
                std::uint32_t{0U},
                onix360::cpu::segment_key_supervisor_mask}) {
            secondary_guest_state.segment_registers[1] = vsid | key_mask;
            check(secondary_guest_bus.translate(target_ea, 4U,
                        onix360::memory::Access::Read).result ==
                      onix360::memory::MemoryResult::Ok &&
                  secondary_guest_bus.translate(target_ea, 4U,
                        onix360::memory::Access::Write).result ==
                      onix360::memory::MemoryResult::PermissionDenied,
                  "secondary PP=11 allows read and denies write for either key");
        }
        secondary_guest_state.segment_registers[1] = vsid;
        // PP=00: Ks denies supervisor access; without Ks, read/write are allowed.
        secondary_guest_state.gpr[3] = independent_frame;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, same_page_pte1_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW sets peer primary PTE PP=00");
        secondary_guest_state.segment_registers[1] =
            vsid | onix360::cpu::segment_key_supervisor_mask;
        check(secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "PP=00 with Ks denies both peer primary read and write");
        secondary_guest_state.segment_registers[1] = vsid;
        check(secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok,
              "PP=00 without Ks allows peer primary read and write");
        // PP=11: read remains allowed, write is denied regardless of key.
        secondary_guest_state.gpr[3] = independent_frame | 3U;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, same_page_pte1_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW sets peer primary PTE PP=11");
        for (const auto key_mask : {
                std::uint32_t{0U},
                onix360::cpu::segment_key_supervisor_mask}) {
            secondary_guest_state.segment_registers[1] = vsid | key_mask;
            check(secondary_guest_bus.translate(same_page_data_ea, 4U,
                        onix360::memory::Access::Read).result ==
                      onix360::memory::MemoryResult::Ok &&
                  secondary_guest_bus.translate(same_page_data_ea, 4U,
                        onix360::memory::Access::Write).result ==
                      onix360::memory::MemoryResult::PermissionDenied,
                  "PP=11 allows peer primary read and denies write for either key");
        }
        // Drive segment-key changes through guest MTSR rather than host
        // edits. Restore PP=01 on both mappings, then switch Ks and Kp while
        // preserving warmed HTAB translations.
        secondary_guest_state.segment_registers[1] = vsid;
        secondary_guest_state.gpr[3] = new_frame | 1U;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, pte_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed,
              "restores secondary PTE to PP=01 for guest MTSR key tests");
        secondary_guest_state.gpr[3] = independent_frame | 1U;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, same_page_pte1_offset), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed,
              "restores primary peer PTE to PP=01 for guest MTSR key tests");
        std::array<std::uint8_t, 4> key_warm{};
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, key_warm) && key_warm == new_data &&
              secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    same_page_data_ea, key_warm) &&
              key_warm == independent_data,
              "warms both PTE translations before guest MTSR updates");

        const auto mtsr_sr1_r20 =
            (31U << 26U) | (20U << 21U) | (1U << 16U) | (210U << 1U);
        secondary_guest_state.gpr[20] =
            vsid | onix360::cpu::segment_key_supervisor_mask;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] ==
                  (vsid | onix360::cpu::segment_key_supervisor_mask),
              "guest MTSR sets Ks in the active segment register");
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "guest MTSR Ks change immediately restricts cached primary and secondary writes");
        secondary_guest_state.gpr[20] = vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == vsid &&
              secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok,
              "guest MTSR clears Ks and restores cached mapping write access");

        secondary_guest_state.gpr[20] =
            vsid | onix360::cpu::segment_key_problem_mask;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed,
              "guest MTSR programs Kp before entering problem state");
        secondary_guest_state.msr = (1ULL << 14U);
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "problem-state Kp set by guest MTSR restricts both cached mappings");
        secondary_guest_state.msr = 0U;
        secondary_guest_state.gpr[20] = vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == vsid,
              "guest MTSR clears Kp before returning to problem state");
        secondary_guest_state.msr = (1ULL << 14U);
        check(secondary_guest_bus.translate(target_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_bus.translate(same_page_data_ea, 4U,
                    onix360::memory::Access::Write).result ==
                  onix360::memory::MemoryResult::Ok,
              "problem-state Kp cleared by guest MTSR restores write access");
        secondary_guest_state.msr = 0U;

        // A guest MTSR VSID switch must select a distinct HTAB mapping
        // for the same effective page; switching back must recover the
        // original mapping rather than reuse the other VSID's cache entry.
        constexpr std::uint32_t alternate_vsid = vsid ^ 0x0013579BU;
        constexpr std::uint32_t alternate_frame = 0x70000U;
        const std::array<std::uint8_t, 4> alternate_data{
            0xC1U, 0xD2U, 0xE3U, 0xF4U};
        check(secondary_guest_ram.write(alternate_frame, alternate_data) ==
                  onix360::memory::MemoryResult::Ok &&
              secondary_guest_htab.insert(alternate_vsid, target_ea,
                  alternate_frame, 2U, secondary_guest_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "installs alternate VSID mapping for same effective page");
        secondary_guest_state.msr = 0U;
        secondary_guest_state.gpr[20] = alternate_vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == alternate_vsid,
              "guest MTSR switches active segment VSID");
        const auto lookups_before_alternate_vsid =
            secondary_guest_htab.lookup_counters().lookups;
        std::array<std::uint8_t, 4> vsid_observed{};
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, vsid_observed) &&
              vsid_observed == alternate_data &&
              secondary_guest_htab.lookup_counters().lookups >
                  lookups_before_alternate_vsid,
              "same effective address resolves through alternate VSID PTE");
        secondary_guest_state.gpr[20] = vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == vsid,
              "guest MTSR switches segment VSID back to original");
        vsid_observed.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, vsid_observed) &&
              vsid_observed == new_data,
              "restored VSID reuses only the original cached PTE mapping");

        // MTSRIN chooses the segment register from the top nibble of RB.
        // Exercise the same VSID switch through that guest instruction path.
        const auto mtsrin_sr1_r20_r6 =
            (31U << 26U) | (20U << 21U) | (6U << 11U) | (242U << 1U);
        secondary_guest_state.gpr[6] = 0x10000000U;
        secondary_guest_state.gpr[20] = alternate_vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsrin_sr1_r20_r6, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == alternate_vsid,
              "guest MTSRIN selects SR1 from RB and installs alternate VSID");
        vsid_observed.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, vsid_observed) &&
              vsid_observed == alternate_data,
              "MTSRIN alternate VSID selects its own cached HTAB mapping");
        secondary_guest_state.gpr[20] = vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsrin_sr1_r20_r6, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == vsid,
              "guest MTSRIN restores original VSID in selected SR");
        vsid_observed.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, vsid_observed) &&
              vsid_observed == new_data,
              "MTSRIN restored VSID resolves original cached mapping");

        // Exception-handler context switch: temporarily install the
        // alternate VSID, prove the same EA resolves through its mapping,
        // restore the interrupted VSID, then RFI and re-check the guest view.
        secondary_guest_state.pc = 0xC00U;
        secondary_guest_state.msr = 0U;
        secondary_guest_state.srr0 = 0x3F00U;
        secondary_guest_state.srr1 = 0x9030U;
        secondary_guest_state.exception_pending = true;
        secondary_guest_state.exception_vector = 0x300U;
        secondary_guest_state.gpr[20] = alternate_vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == alternate_vsid,
              "exception handler installs alternate VSID before inspecting guest mapping");
        vsid_observed.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, vsid_observed) &&
              vsid_observed == alternate_data,
              "handler context resolves effective address through alternate HTAB frame");
        secondary_guest_state.gpr[20] = vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == vsid,
              "exception handler restores interrupted VSID before RFI");
        check(execute_with_exception_delivery(secondary_guest_state,
                    0x4C000064U, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.pc == 0x3F00U &&
              secondary_guest_state.msr == 0x9030U &&
              !secondary_guest_state.exception_pending &&
              secondary_guest_state.segment_registers[1] == vsid,
              "RFI restores guest PC/MSR after handler restores segment context");
        vsid_observed.fill(0U);
        check(secondary_guest_callbacks.read(secondary_guest_callbacks.context,
                    target_ea, vsid_observed) &&
              vsid_observed == new_data,
              "resumed guest sees original VSID mapping rather than handler mapping");

        // A second handler path exercises Ks/PP denial after switching
        // VSID. The denied store must report DAR/SRR0; the nested handler
        // restores the original VSID and RFI retries the guest store.
        const auto alternate_pte = secondary_guest_htab.lookup(
            alternate_vsid, target_ea, secondary_guest_ram);
        check(alternate_pte.result == onix360::memory::MemoryResult::Ok &&
              secondary_guest_ram.write_u32_be(
                  alternate_pte.pte_address + 4U, alternate_frame | 1U) ==
                  onix360::memory::MemoryResult::Ok,
              "sets alternate VSID PTE to PP=01 for supervisor-key denial");
        const std::array<std::uint8_t, 4> alternate_before_denied_store{
            0xC1U, 0xD2U, 0xE3U, 0xF4U};
        secondary_guest_state.reset(0x3F20U);
        secondary_guest_state.segment_registers[1] =
            alternate_vsid | onix360::cpu::segment_key_supervisor_mask;
        secondary_guest_state.gpr[6] = static_cast<std::uint32_t>(target_ea);
        secondary_guest_state.gpr[3] = 0x55667788U;
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, 0), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::MemoryFault &&
              secondary_guest_state.exception_pending &&
              secondary_guest_state.pc == 0x300U &&
              secondary_guest_state.srr0 == 0x3F20U &&
              secondary_guest_state.dar == target_ea,
              "Ks with alternate PP=01 delivers store fault with correct DAR/SRR0");
        std::array<std::uint8_t, 4> denied_alternate_after{};
        check(secondary_guest_ram.read(alternate_frame, denied_alternate_after) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_alternate_after == alternate_before_denied_store,
              "Ks-denied alternate-VSID store leaves physical data unchanged");
        secondary_guest_state.gpr[20] = vsid;
        check(execute_with_exception_delivery(secondary_guest_state,
                    mtsr_sr1_r20, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.segment_registers[1] == vsid &&
              secondary_guest_state.pc == 0x304U,
              "nested handler restores original VSID after permission exception");
        check(execute_with_exception_delivery(secondary_guest_state,
                    0x4C000064U, {}, nullptr, &secondary_guest_callbacks) ==
                  StepResult::Executed &&
              secondary_guest_state.pc == 0x3F20U &&
              secondary_guest_state.msr == 0U &&
              !secondary_guest_state.exception_pending,
              "RFI retries interrupted guest store with original segment context");
        check(execute_with_exception_delivery(secondary_guest_state,
                    d_form(36U, 3U, 6U, 0), {}, nullptr,
                    &secondary_guest_callbacks) == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "retried store succeeds after restoring writable original VSID");
        std::array<std::uint8_t, 4> original_after_retry{};
        check(secondary_guest_ram.read(new_frame, original_after_retry) ==
                  onix360::memory::MemoryResult::Ok &&
              original_after_retry == std::array<std::uint8_t, 4>{
                  0x55U, 0x66U, 0x77U, 0x88U},
              "RFI-retried store updates original VSID frame");
        denied_alternate_after.fill(0U);
        check(secondary_guest_ram.read(alternate_frame, denied_alternate_after) ==
                  onix360::memory::MemoryResult::Ok &&
              denied_alternate_after == alternate_before_denied_store,
              "permission-recovery retry does not alter alternate read-only frame");

        secondary_guest_state.segment_registers[1] = vsid;
        // reset() above cleared the alias segment as well as the GPRs. Restore
        // both pieces of guest context before clearing the PTE0.Valid bit.
        secondary_guest_state.segment_registers[2] = alias_vsid;
        secondary_guest_state.gpr[6] = static_cast<std::uint32_t>(alias_ea);
        secondary_guest_state.gpr[3] = 0U;
        const auto clear_valid_step = execute_with_exception_delivery(
            secondary_guest_state,
            d_form(36U, 3U, 6U, static_cast<std::int16_t>(pte_offset - 4U)),
            {}, nullptr, &secondary_guest_callbacks);
        if (clear_valid_step != StepResult::Executed ||
            secondary_guest_state.exception_pending) {
            const auto alias_translation = secondary_guest_bus.translate(
                alias_ea + static_cast<std::uint64_t>(pte_offset - 4U), 4U,
                onix360::memory::Access::Write);
            const auto access = secondary_guest_bus.last_access();
            std::cerr << "secondary PTE0 STW diagnostic: step="
                      << static_cast<unsigned>(clear_valid_step)
                      << ", pending=" << secondary_guest_state.exception_pending
                      << ", pc=0x" << std::hex << secondary_guest_state.pc
                      << ", dar=0x" << secondary_guest_state.dar
                      << ", aliasEA=0x" << alias_ea
                      << ", aliasPA=0x" << alias_translation.physical_address
                      << ", expectedPA=0x" << target_pte.pte_address
                      << ", SR2=0x" << secondary_guest_state.segment_registers[2]
                      << ", r6=0x" << secondary_guest_state.gpr[6]
                      << std::dec << ", last=" << static_cast<unsigned>(access.result)
                      << ", lastEA=0x" << std::hex << access.effective_address
                      << ", lastPA=0x" << access.physical_address << std::dec << '\n';
        }
        check(clear_valid_step == StepResult::Executed &&
              !secondary_guest_state.exception_pending,
              "guest STW clears Valid bit in active secondary PTE0");
        const auto denied_secondary_read = secondary_guest_bus.translate(
            target_ea, 4U, onix360::memory::Access::Read);
        const auto target_pte_after_valid_clear = secondary_guest_htab.lookup(
            vsid, target_ea, secondary_guest_ram);
        if (denied_secondary_read.result != onix360::memory::MemoryResult::Unmapped) {
            std::cerr << "secondary PTE valid-clear diagnostic: result="
                      << static_cast<unsigned>(denied_secondary_read.result)
                      << ", physical=0x" << std::hex
                      << denied_secondary_read.physical_address
                      << ", lookupPA=0x" << target_pte_after_valid_clear.physical_address
                      << ", pteAddr=0x" << target_pte_after_valid_clear.pte_address
                      << std::dec << '\n';
        }
        check(denied_secondary_read.result ==
                  onix360::memory::MemoryResult::Unmapped,
              "secondary PTE Valid revocation prevents stale mapping reuse");
        const auto peer_pte_before_diagnostic = secondary_guest_htab.lookup(
            vsid, same_page_data_ea, secondary_guest_ram);
        const auto alias_pte0_translation = secondary_guest_bus.translate(
            alias_ea + static_cast<std::uint64_t>(pte_offset - 4U), 4U,
            onix360::memory::Access::Read);
        // Take the baseline after diagnostic lookups so only the peer read
        // can satisfy the cache-invalidation assertion.
        const auto lookups_before_peer_read =
            secondary_guest_htab.lookup_counters().lookups;
        same_page_before.fill(0U);
        const bool peer_read_ok = secondary_guest_callbacks.read(
            secondary_guest_callbacks.context, same_page_data_ea, same_page_before);
        const auto lookups_after_peer_read =
            secondary_guest_htab.lookup_counters().lookups;
        if (!peer_read_ok || same_page_before != independent_data ||
            lookups_after_peer_read <= lookups_before_peer_read) {
            std::cerr << "HTAB peer invalidation diagnostic: aliasPA=0x" << std::hex
                      << alias_pte0_translation.physical_address
                      << ", targetPTE=0x" << target_pte.pte_address
                      << ", peerPTE=0x" << peer_pte_before_diagnostic.pte_address
                      << ", targetPage=0x" << (target_pte.pte_address & ~0xFFFULL)
                      << ", peerPage=0x" << (peer_pte_before_diagnostic.pte_address & ~0xFFFULL)
                      << ", peerBytes=" << static_cast<unsigned>(same_page_before[0])
                      << ',' << static_cast<unsigned>(same_page_before[1])
                      << ',' << static_cast<unsigned>(same_page_before[2])
                      << ',' << static_cast<unsigned>(same_page_before[3])
                      << std::dec << ", lookupsBefore=" << lookups_before_peer_read
                      << ", lookupsAfter=" << lookups_after_peer_read
                      << ", peerRead=" << peer_read_ok << '\\n';
        }
        check(peer_read_ok && same_page_before == independent_data &&
              lookups_after_peer_read > lookups_before_peer_after_valid_clear,
              "PTE0 Valid-bit guest store invalidates cached peer on same metadata page");
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
