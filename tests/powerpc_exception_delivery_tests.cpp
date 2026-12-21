#include "onix360/cpu/powerpc_interpreter.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360::cpu;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };
    const auto d_form = [](unsigned op, unsigned rt, unsigned ra, unsigned imm) {
        return (op << 26U) | (rt << 21U) | (ra << 16U) | (imm & 0xFFFFU);
    };

    std::array<std::uint8_t, 8> ram{};
    XenonThreadState state{};
    state.reset(0x1000);
    check(execute_with_exception_delivery(state, d_form(32, 3, 0, 12), ram) ==
          StepResult::MemoryFault, "out-of-range LWZ reports memory fault");
    check(state.exception_pending && state.pc == 0x300U &&
          state.srr0 == 0x1000U && state.dar == 12U,
          "data-storage exception saves PC and fault address");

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
    check(fetch_and_execute_with_exception_delivery(state,callbacks)==StepResult::MemoryFault &&
          state.exception_pending && state.pc==0x400U && state.srr0==0x80001000U,
          "instruction storage exception records faulting PC");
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


    // Bounded CPU batches keep the hot path allocation-free and yield to the
    // scheduler at the requested instruction budget or the first interrupt.
    const std::array<std::uint8_t,12> batch_nops{
        0x60,0x00,0x00,0x00, 0x60,0x00,0x00,0x00,
        0x60,0x00,0x00,0x00};
    check(irq_physical.write(0x2000,batch_nops)==
              onix360::memory::MemoryResult::Ok,
          "writes NOP batch to executable guest memory");
    XenonThreadState batch_state{};
    batch_state.reset(0x80000000U);
    onix360::cpu::AddressSpaceMemoryBus batch_bus{
        &irq_space,&irq_physical,&batch_state};
    const auto batch_callbacks=batch_bus.callbacks();
    const auto zero_batch=execute_instruction_budget(batch_state,batch_callbacks,0U);
    check(zero_batch.instructions_executed==0U &&
              zero_batch.budget_exhausted && batch_state.pc==0x80000000U,
          "zero-sized instruction batch performs no guest execution");
    const auto completed_batch=execute_instruction_budget(
        batch_state,batch_callbacks,3U);
    check(completed_batch.instructions_executed==3U &&
              completed_batch.budget_exhausted &&
              completed_batch.stop_reason==StepResult::Executed &&
              batch_state.pc==0x8000000CU,
          "instruction batch executes exactly its budget and advances guest PC");
    batch_state.msr=0x8000U;
    batch_state.request_external_interrupt();
    const auto interrupted_batch=execute_instruction_budget(
        batch_state,batch_callbacks,10U);
    check(interrupted_batch.instructions_executed==0U &&
              !interrupted_batch.budget_exhausted &&
              interrupted_batch.stop_reason==StepResult::InterruptDelivered &&
              batch_state.pc==0x500U,
          "instruction batch yields immediately when an interrupt is pending");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
