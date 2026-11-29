#include "onix360/cpu/xenon_state.hpp"

#include <cstdlib>
#include <iostream>

namespace {
int failures = 0;
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}
}

int main() {
    onix360::cpu::XenonThreadState state;
    state.gpr[3] = 0x1234;
    state.lr = 0x88;
    state.set_condition_field(2, 0xB);
    state.reset(0x1000);

    check(state.pc == 0x1000, "reset preserves supplied entry point in PC");
    check(state.gpr[3] == 0, "reset clears GPR bank");
    check(state.lr == 0 && state.ctr == 0 && state.xer == 0, "reset clears SPR state");
    check(state.cr == 0 && state.msr == 0 && state.fpscr == 0, "reset clears control state");

    state.set_condition_field(0, 0xA);
    state.set_condition_field(7, 0x5);
    check(state.condition_field(0) == 0xA, "CR field 0 uses most-significant nibble");
    check(state.condition_field(7) == 0x5, "CR field 7 uses least-significant nibble");
    state.set_condition_field(3, 0x1F);
    check(state.condition_field(3) == 0xF, "CR field is masked to four bits");
    check(state.condition_field(8) == 0, "out-of-range CR read is safe");

    // DEC requests an interrupt only on the signed nonnegative-to-negative
    // transition, and the request remains pending until EE permits delivery.
    state.reset(0x2000);
    state.write_decrementer(1);
    state.advance_decrementer(1);
    check(state.decrementer == 0 && !state.decrementer_interrupt_pending,
          "DEC reaching zero does not yet request an interrupt");
    state.advance_decrementer(1);
    check(state.decrementer == 0xFFFFFFFFU &&
          state.decrementer_interrupt_pending,
          "DEC crossing below zero requests decrementer interrupt");
    state.advance_decrementer(4);
    check(state.decrementer_interrupt_pending,
          "DEC remains pending while counter continues negative");
    check(!state.take_decrementer_interrupt() &&
          state.decrementer_interrupt_pending,
          "DEC interrupt remains pending while MSR external-enable is clear");
    state.msr |= 0x8000U;
    check(state.take_decrementer_interrupt() && state.pc == 0x900U &&
          state.srr0 == 0x2000U && !state.decrementer_interrupt_pending,
          "enabled DEC interrupt enters vector and saves guest context");
    state.reset(0x3000);
    state.write_decrementer(0x80000000U);
    state.advance_decrementer(1);
    check(!state.decrementer_interrupt_pending,
          "DEC does not retrigger when decrementing while already negative");
    state.write_decrementer(0x7FFFFFFFU);
    state.advance_decrementer(0x80000000U);
    check(state.decrementer_interrupt_pending,
          "DEC detects signed transition across full 32-bit decrement range");

    if (failures == 0) std::cout << "Onix360 Xenon state tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
