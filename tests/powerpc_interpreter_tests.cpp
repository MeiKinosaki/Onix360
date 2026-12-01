#include "onix360/cpu/powerpc_interpreter.hpp"

#include <array>
#include <bit>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
int failures = 0;
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}
constexpr std::uint32_t branch_form(unsigned op, unsigned bo, unsigned bi, unsigned displacement, bool link = false) {
    return (op << 26U) | ((bo & 31U) << 21U) | ((bi & 31U) << 16U) |
           (displacement & 0xFFFCU) | (link ? 1U : 0U);
}
constexpr std::uint32_t d_form(unsigned op, unsigned rt, unsigned ra, unsigned imm) {
    return (op << 26U) | (rt << 21U) | (ra << 16U) | (imm & 0xFFFFU);
}
constexpr std::uint32_t compare_form(unsigned bf, bool is64, unsigned ra, unsigned rb, unsigned xo) {
    return (31U << 26U) | ((bf & 7U) << 23U) | (static_cast<unsigned>(is64) << 21U) |
           (ra << 16U) | (rb << 11U) | (xo << 1U);
}
constexpr std::uint32_t rlwinm_form(unsigned rs, unsigned ra, unsigned sh, unsigned mb, unsigned me, bool rc = false) {
    return (21U << 26U) | (rs << 21U) | (ra << 16U) | (sh << 11U) |
           (mb << 6U) | (me << 1U) | (rc ? 1U : 0U);
}
constexpr std::uint32_t x_form(unsigned rt, unsigned ra, unsigned rb, unsigned xo, bool rc = false) {
    return (31U << 26U) | (rt << 21U) | (ra << 16U) |
           (rb << 11U) | (xo << 1U) | (rc ? 1U : 0U);
}
}

int main() {
    const auto vx_form = [](unsigned vd, unsigned va, unsigned vb, unsigned xo,
                            bool record = false) {
        return (4U << 26U) | (vd << 21U) | (va << 16U) |
               (vb << 11U) | ((xo & 0x7FFU) | (record ? 1U : 0U));
    };
    using namespace onix360::cpu;
    constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
    XenonThreadState s;

    // System call enters the 0xC00 vector and RFI resumes after SC.
    s.reset(0x1000U);
    s.msr = 0x8000U;
    check(execute(s, 0x44000002U) == StepResult::Executed &&
          s.exception_pending && s.exception_vector == 0xC00U &&
          s.pc == 0xC00U && s.srr0 == 0x1004U && s.srr1 == 0x8000U &&
          s.msr == 0,
          "SC saves guest context and enters system-call exception vector");
    const std::uint32_t sc_rfi = (19U << 26U) | (50U << 1U);
    check(execute(s, sc_rfi) == StepResult::Executed &&
          !s.exception_pending && s.pc == 0x1004U && s.msr == 0x8000U,
          "RFI returns from system-call exception to the next instruction");

    // Only the canonical LEV=0 SC encoding is currently implemented.
    // Reserved-bit variants must fail closed without partially entering an exception.
    s.reset(0x1800U);
    s.msr = 0x8000U;
    s.srr0 = 0x1111U;
    s.srr1 = 0x2222U;
    check(execute(s, 0x44000022U) == StepResult::UnsupportedInstruction &&
          s.pc == 0x1800U && s.msr == 0x8000U &&
          s.srr0 == 0x1111U && s.srr1 == 0x2222U &&
          !s.exception_pending,
          "noncanonical SC reserved-bit encoding is rejected without changing CPU state");
    s.reset(0x1900U);
    s.msr = 0x4000U;
    check(execute(s, 0x44000006U) == StepResult::UnsupportedInstruction &&
          s.pc == 0x1900U && s.msr == 0x4000U &&
          !s.exception_pending,
          "SC with an unsupported level/reserved encoding is rejected without side effects");

    s.reset(0x1000U);
    s.set_condition_field(1, 0xAU);
    const std::uint32_t mcrf = (19U << 26U) | (3U << 23U) | (1U << 18U);
    check(execute(s, mcrf) == StepResult::Executed &&
          s.condition_field(3) == 0xAU,
          "MCRF copies the selected condition-register field");
    s.cr = 0;
    s.cr |= std::uint32_t{1} << (31U - 2U);
    s.cr |= std::uint32_t{1} << (31U - 7U);
    const std::uint32_t crand = (19U << 26U) | (9U << 21U) |
        (2U << 16U) | (7U << 11U) | (257U << 1U);
    check(execute(s, crand) == StepResult::Executed &&
          ((s.cr >> (31U - 9U)) & 1U) == 1U,
          "CRAND combines two selected CR bits");
    const std::uint32_t crxor = (19U << 26U) | (10U << 21U) |
        (2U << 16U) | (8U << 11U) | (193U << 1U);
    check(execute(s, crxor) == StepResult::Executed &&
          ((s.cr >> (31U - 10U)) & 1U) == 1U,
          "CRXOR writes the exclusive-or of selected CR bits");
    s.gpr[1] = 0xA5A5A5A5U;
    s.gpr[2] = 0x12345678U;
    const std::uint32_t rlwimi = (20U << 26U) | (2U << 21U) | (1U << 16U) |
        (8U << 11U) | (8U << 6U) | (15U << 1U);
    check(execute(s, rlwimi) == StepResult::Executed &&
          static_cast<std::uint32_t>(s.gpr[1]) == 0xA556A5A5U,
          "RLWIMI inserts selected rotated bits while preserving other bits");
    s.gpr[1] = 0x12345678U;
    s.gpr[3] = 3U;
    const std::uint32_t rlwnm = (23U << 26U) | (1U << 21U) | (4U << 16U) |
        (3U << 11U) | (0U << 6U) | (31U << 1U);
    check(execute(s, rlwnm) == StepResult::Executed &&
          static_cast<std::uint32_t>(s.gpr[4]) == 0x91A2B3C0U,
          "RLWNM rotates by RB and applies the full-word mask");
    s.set_condition_field(2, 0x8U);
    s.gpr[1] = 0x1111U;
    s.gpr[2] = 0x2222U;
    const std::uint32_t isel_cr2_lt = (31U << 26U) | (4U << 21U) |
        (1U << 16U) | (2U << 11U) | (8U << 6U) | (15U << 1U);
    check(execute(s, isel_cr2_lt) == StepResult::Executed && s.gpr[4] == 0x1111U,
          "ISEL chooses RA when the selected CR bit is set");
    s.set_condition_field(2, 0x4U);
    check(execute(s, isel_cr2_lt) == StepResult::Executed && s.gpr[4] == 0x2222U,
          "ISEL chooses RB when the selected CR bit is clear");
    s.set_condition_field(2, 0x8U); // BI=8 must be true to test RA=0 selection.
    const std::uint32_t isel_zero = (31U << 26U) | (5U << 21U) |
        (2U << 11U) | (8U << 6U) | (15U << 1U);
    check(execute(s, isel_zero) == StepResult::Executed && s.gpr[5] == 0U,
          "ISEL treats RA zero as a literal zero source");
    s.gpr[1] = 0x0000000010000000ULL;
    check(execute(s, x_form(1, 6, 0, 26)) == StepResult::Executed &&
          s.gpr[6] == 3U,
          "CNTLZW counts leading zeroes in the low word");
    s.gpr[1] = 0xFFFFFFFF00000000ULL;
    check(execute(s, x_form(1, 7, 0, 26)) == StepResult::Executed &&
          s.gpr[7] == 32U,
          "CNTLZW returns 32 for a zero low word");
    s.gpr[1] = 0x80FF010203040506ULL;
    check(execute(s, x_form(1, 2, 0, 122)) == StepResult::Executed &&
          s.gpr[2] == 0x0108010102010202ULL,
          "POPCNTB counts bits independently in each byte");
    check(execute(s, x_form(1, 3, 0, 378)) == StepResult::Executed &&
          s.gpr[3] == 7U,
          "POPCNTW counts the seven set bits in the low word");
    check(execute(s, x_form(1, 4, 0, 506)) == StepResult::Executed &&
          s.gpr[4] == 18U,
          "POPCNTD counts all eighteen set bits in the doubleword");
    s.gpr[1] = 0x0000000080000001ULL;
    check(execute(s, x_form(1, 5, 0, 986)) == StepResult::Executed &&
          s.gpr[5] == 0xFFFFFFFF80000001ULL,
          "EXTSW sign-extends the low word to 64 bits");
    s.xer = (std::uint64_t{1} << 31U) |
            (std::uint64_t{1} << 30U) |
            (std::uint64_t{1} << 29U) | 0x1234U;
    check(execute(s, (31U << 26U) | (3U << 23U) | (512U << 1U)) == StepResult::Executed,
          "MCRXR transfers XER status bits into CR");
    check(s.condition_field(3) == 0xEU && s.xer == 0x1234U,
          "MCRXR preserves unrelated XER bits and clears SO/OV/CA");
    s.reset(0x1000);
    // Initial double-precision FPU arithmetic coverage.
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.5);
    s.fpr[2] = std::bit_cast<std::uint64_t>(2.25);
    const std::uint32_t fadd = (63U << 26U) | (3U << 21U) | (1U << 16U) | (2U << 11U) | (21U << 1U);
    check(execute(s, fadd) == StepResult::Executed, "FADD double executes");
    check(std::bit_cast<double>(s.fpr[3]) == 3.75, "FADD writes IEEE-754 result");
