#include "onix360/gpu/xenos_microcode.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <span>

int main() {
    using namespace onix360::gpu;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\\n'; ++failures; }
    };

    XenosNativeAlu native{};
    native.scalar_opcode = static_cast<std::uint8_t>(XenosScalarAluOpcode::Sgts);
    native.scalar_destination = 6U;
    native.scalar_write_mask = 0x05U;
    native.source3 = 9U;
    native.source3_temporary = true;
    native.source3_swizzle = 0xC0U; // component 2 selected for scalar src3.w
    native.source3_negate = true;
    XenosShaderProgram::Instruction ir{};
    check(XenosMicrocodeFetchDecoder::translate_scalar_alu(native, ir),
          "translates supported one-operand scalar opcode");
    check(ir.has_scalar_alu && ir.opcode == XenosShaderProgram::Opcode::Nop &&
          ir.scalar_destination == 6U && ir.scalar_source_a == 9U &&
          ir.scalar_component_a == 2U && ir.scalar_negate_a &&
          ir.scalar_write_mask == 0x05U,
          "preserves scalar destination, src3 swizzle, negate and mask");

    XenosShaderProgram::State state{};
    state.registers[9][2] = -4.0F;
    const std::array<XenosShaderProgram::Instruction,1> program{ir};
    check(XenosShaderProgram::execute(program,state,0U,1U),
          "executes translated native scalar instruction in shader IR");
    check(state.registers[6][0] == 1.0F && state.registers[6][2] == 1.0F &&
          state.registers[6][1] == 0.0F,
          "native scalar negate and sparse write mask reach destination");

    auto invalid = native;
    invalid.scalar_opcode = static_cast<std::uint8_t>(XenosScalarAluOpcode::Adds);
    check(!XenosMicrocodeFetchDecoder::translate_scalar_alu(invalid, ir),
          "rejects two-operand scalar opcode without resolved constant operand");
    invalid = native;
    invalid.source3_temporary = false;
    check(!XenosMicrocodeFetchDecoder::translate_scalar_alu(invalid, ir),
          "rejects unresolved non-temporary src3");
    invalid = native;
    invalid.scalar_destination_relative = true;
    check(!XenosMicrocodeFetchDecoder::translate_scalar_alu(invalid, ir),
          "rejects relative scalar destination");
    invalid = native;
    invalid.predicated = true;
    check(!XenosMicrocodeFetchDecoder::translate_scalar_alu(invalid, ir),
          "rejects unresolved native predicate");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
