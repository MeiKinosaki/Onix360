#include "onix360/gpu/xenos_shader.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <span>

int main() {
    using namespace onix360::gpu;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\\n'; ++failures; }
    };
    const auto close = [](float a, float b) {
        return std::fabs(a-b) <= 1.0e-6F;
    };

    XenosShaderProgram::State state{};
    state.registers[1] = {2.0F, 3.0F, 4.0F, 5.0F};
    state.registers[2] = {7.0F, 8.0F, 9.0F, 10.0F};
    XenosShaderProgram::Instruction scalar{};
    scalar.opcode = XenosShaderProgram::Opcode::Nop;
    scalar.has_scalar_alu = true;
    scalar.scalar_opcode = XenosScalarAluOpcode::Adds;
    scalar.scalar_destination = 4U;
    scalar.scalar_source_a = 1U;
    scalar.scalar_source_b = 2U;
    scalar.scalar_component_a = 3U;
    scalar.scalar_component_b = 3U;
    scalar.scalar_write_mask = 0x0FU;
    const std::array<XenosShaderProgram::Instruction,1> program{scalar};
    check(XenosShaderProgram::execute(program,state,0U,1U),
          "shader executor accepts scalar-only IR instruction");
    check(close(state.previous_scalar,15.0F) &&
          close(state.registers[4][0],15.0F) &&
          close(state.registers[4][3],15.0F),
          "scalar ALU writes replicated result and persistent ps");

    scalar.scalar_opcode = XenosScalarAluOpcode::AddsPrev;
    scalar.scalar_source_a = 1U;
    scalar.scalar_component_a = 0U;
    scalar.scalar_write_mask = 0x05U;
    state.instruction_budget = 4096U;
    const std::array<XenosShaderProgram::Instruction,1> chained{scalar};
    check(XenosShaderProgram::execute(chained,state,0U,1U),
          "shader executor chains scalar previous-result operation");
    check(close(state.previous_scalar,17.0F) &&
          close(state.registers[4][0],17.0F) &&
          close(state.registers[4][2],17.0F) &&
          close(state.registers[4][1],15.0F),
          "ADDs_PREV reads ps and honors sparse scalar mask");

    scalar.scalar_opcode = XenosScalarAluOpcode::Muls;
    scalar.scalar_source_a = 1U;
    scalar.scalar_source_b = 2U;
    scalar.scalar_component_a = 0U;
    scalar.scalar_component_b = 0U;
    scalar.scalar_write_mask = 0x0FU;
    scalar.scalar_predicate = false;
    const std::array<XenosShaderProgram::Instruction,1> predicated{scalar};
    const float before = state.previous_scalar;
    check(XenosShaderProgram::execute(predicated,state,0U,1U),
          "shader executor accepts predicated-off scalar operation");
    check(close(state.previous_scalar,before),
          "failed scalar predicate preserves previous scalar");

    scalar.scalar_predicate = true;
    scalar.scalar_opcode = XenosScalarAluOpcode::RetainPrev;
    scalar.scalar_write_mask = 0x0FU;
    const std::array<XenosShaderProgram::Instruction,1> retain{scalar};
    check(XenosShaderProgram::execute(retain,state,0U,1U),
          "shader executor executes RETAIN_PREV");
    check(close(state.previous_scalar,before) &&
          close(state.registers[4][2],before),
          "RETAIN_PREV writes ps without modifying ps");

    scalar.scalar_component_a = 4U;
    const std::array<XenosShaderProgram::Instruction,1> invalid{scalar};
    check(!XenosShaderProgram::execute(invalid,state,0U,1U),
          "shader executor rejects invalid scalar component");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
