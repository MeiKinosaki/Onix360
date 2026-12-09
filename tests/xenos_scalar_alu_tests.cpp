#include "onix360/gpu/xenos_scalar_alu.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <utility>

using onix360::gpu::XenosScalarAlu;
using onix360::gpu::XenosScalarAluOpcode;

int main() {
    int failures = 0;
    const auto check = [&](bool condition, const char* message) {
        if (!condition) {
            std::cerr << "FAIL: " << message << '\\n';
            ++failures;
        }
    };
    const auto close = [](float a, float b) {
        return std::fabs(a - b) <= 1.0e-6F;
    };

    XenosScalarAlu::Register dst{10.0F, 20.0F, 30.0F, 40.0F};
    float previous = 3.0F;
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::Adds, 2.0F, 4.0F,
          true, false, 0x0FU, dst, previous), "executes ADDs");
    check(dst == XenosScalarAlu::Register{6.0F, 6.0F, 6.0F, 6.0F} &&
          close(previous, 6.0F), "ADDs replicates result and updates ps");

    dst = {10.0F, 20.0F, 30.0F, 40.0F};
    previous = 5.0F;
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::AddsPrev, 2.0F, 0.0F,
          true, false, 0x05U, dst, previous), "executes ADDs_PREV");
    check(dst == XenosScalarAlu::Register{7.0F, 20.0F, 7.0F, 40.0F} &&
          close(previous, 7.0F), "ADDs_PREV honors sparse mask and ps");

    dst = {1.0F, 2.0F, 3.0F, 4.0F};
    previous = 0.25F;
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::Muls, 3.0F, 2.0F,
          true, false, 0x08U, dst, previous), "executes MULs");
    check(dst == XenosScalarAlu::Register{1.0F, 2.0F, 3.0F, 6.0F} &&
          close(previous, 6.0F), "MULs writes only selected lane");
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::MulsPrev, 2.0F, 0.0F,
          true, false, 0x03U, dst, previous), "executes MULs_PREV");
    check(close(dst[0], 12.0F) && close(dst[1], 12.0F) &&
          close(previous, 12.0F), "MULs_PREV consumes and updates ps");

    const std::array<std::pair<XenosScalarAluOpcode, float>, 8> unary_cases{{
        {XenosScalarAluOpcode::Seqs, 1.0F},
        {XenosScalarAluOpcode::Sgts, 1.0F},
        {XenosScalarAluOpcode::Sges, 1.0F},
        {XenosScalarAluOpcode::Snes, 1.0F},
        {XenosScalarAluOpcode::Frcs, 0.75F},
        {XenosScalarAluOpcode::Truncs, -2.0F},
        {XenosScalarAluOpcode::Floors, -3.0F},
        {XenosScalarAluOpcode::RetainPrev, 9.0F}
    }};
    for (const auto& [opcode, expected] : unary_cases) {
        dst = {};
        previous = 9.0F;
        const float operand = opcode == XenosScalarAluOpcode::Frcs ||
            opcode == XenosScalarAluOpcode::Truncs ||
            opcode == XenosScalarAluOpcode::Floors ? -2.25F :
            (opcode == XenosScalarAluOpcode::Seqs ? 0.0F : 2.0F);
        check(XenosScalarAlu::execute(opcode, operand, 0.0F, true, false,
              0x0FU, dst, previous), "executes supported unary scalar opcode");
        check(close(dst[0], expected) && close(dst[3], expected),
              "unary scalar result is replicated");
        if (opcode == XenosScalarAluOpcode::RetainPrev)
            check(close(previous, 9.0F), "RETAIN_PREV preserves ps");
        else
            check(close(previous, expected), "unary scalar opcode updates ps");
    }

    dst = {11.0F, 22.0F, 33.0F, 44.0F};
    previous = 7.0F;
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::Subs, 9.0F, 4.0F,
          true, false, 0x0FU, dst, previous) && close(previous, 5.0F),
          "SUBs computes and stores difference");
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::SubsPrev, 9.0F, 0.0F,
          true, false, 0x0FU, dst, previous) && close(previous, 4.0F),
          "SUBs_PREV subtracts previous scalar");

    dst = {1.0F, 2.0F, 3.0F, 4.0F};
    previous = 6.0F;
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::Adds, 0.8F, 0.8F,
          true, true, 0x0FU, dst, previous) && close(previous, 1.0F) &&
          close(dst[2], 1.0F), "clamp saturates scalar result");

    dst = {1.0F, 2.0F, 3.0F, 4.0F};
    previous = 17.0F;
    check(XenosScalarAlu::execute(XenosScalarAluOpcode::Adds, 100.0F, 1.0F,
          false, false, 0x0FU, dst, previous), "valid predicated-off opcode is a no-op");
    check(dst == XenosScalarAlu::Register{1.0F, 2.0F, 3.0F, 4.0F} &&
          close(previous, 17.0F), "failed predicate preserves destination and ps");

    check(!XenosScalarAlu::execute(static_cast<XenosScalarAluOpcode>(63U),
          1.0F, 2.0F, false, false, 0x0FU, dst, previous),
          "rejects unsupported opcode even when predicated off");
    check(!XenosScalarAlu::execute(XenosScalarAluOpcode::Adds, 1.0F, 2.0F,
          true, false, 0x10U, dst, previous), "rejects invalid write-mask bits");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
