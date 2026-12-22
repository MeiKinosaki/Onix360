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

    XenosShaderProgram::State disposable_state{};
    disposable_state.registers[1] = {2.0F,3.0F,4.0F,5.0F};
    disposable_state.registers[2] = {7.0F,8.0F,9.0F,10.0F};
    auto transactional_state=disposable_state;
    check(XenosShaderProgram::execute_discard_on_failure(
              program,disposable_state,0U,1U) &&
          XenosShaderProgram::execute(program,transactional_state,0U,1U),
          "disposable-state and transactional shader execution both succeed");
    check(disposable_state.registers[4]==transactional_state.registers[4] &&
          close(disposable_state.previous_scalar,
                transactional_state.previous_scalar) &&
          disposable_state.instruction_budget==
                transactional_state.instruction_budget,
          "discard-on-failure execution preserves normal ALU results and budget");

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


    // Control-flow failures after an executed ALU instruction must roll back
    // both shader state and the control-flow stack/program counter.
    XenosShaderProgram::State flow_state_data{};
    flow_state_data.registers[1] = {2.0F,3.0F,4.0F,5.0F};
    flow_state_data.registers[2] = {7.0F,8.0F,9.0F,10.0F};
    flow_state_data.registers[12] = {12.0F,12.0F,12.0F,12.0F};
    XenosShaderProgram::Instruction flow_add{};
    flow_add.opcode = XenosShaderProgram::Opcode::Add;
    flow_add.destination = 12U;
    flow_add.source_a = 1U;
    flow_add.source_b = 2U;
    const std::array<XenosShaderProgram::Instruction,1> flow_alu{flow_add};
    XenosShaderProgram::FlowState flow_pc{};
    const std::array<XenosShaderProgram::FlowInstruction,2> bad_flow{{
        {XenosShaderProgram::FlowOpcode::Alu,0U,0U,0U,0U,0U,0U},
        {static_cast<XenosShaderProgram::FlowOpcode>(0xFFU),0U,0U,0U,0U,0U,0U}
    }};
    check(!XenosShaderProgram::execute_control_flow(
              bad_flow,flow_alu,flow_state_data,flow_pc,2U),
          "control-flow executor rejects an invalid opcode after ALU work");
    check(flow_state_data.registers[12] ==
              XenosShaderProgram::Vec4{12.0F,12.0F,12.0F,12.0F} &&
          flow_state_data.instruction_budget == 4096U &&
          flow_pc.pc == 0U && flow_pc.budget == 65536U,
          "invalid control flow rolls back ALU registers, shader budget and flow PC");

    // A valid ALU flow instruction commits its result and consumes one
    // shader instruction, while the flow terminator consumes one flow step.
    XenosShaderProgram::State successful_flow_state{};
    successful_flow_state.registers[1] = {2.0F,3.0F,4.0F,5.0F};
    successful_flow_state.registers[2] = {7.0F,8.0F,9.0F,10.0F};
    const std::array<XenosShaderProgram::FlowInstruction,2> successful_flow{{
        {XenosShaderProgram::FlowOpcode::Alu,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::End,0U,0U,0U,0U,0U,0U}
    }};
    XenosShaderProgram::FlowState successful_pc{};
    check(XenosShaderProgram::execute_control_flow(
              successful_flow,flow_alu,successful_flow_state,successful_pc,2U) &&
          successful_flow_state.registers[12] ==
              XenosShaderProgram::Vec4{9.0F,11.0F,13.0F,15.0F} &&
          successful_flow_state.instruction_budget == 4095U &&
          successful_pc.ended && successful_pc.pc == 1U &&
          successful_pc.budget == 65534U,
          "control-flow ALU executes successfully without changing ALU results or budget semantics");

    // A step-budget yield is intentionally committed so the caller can resume.
    const std::array<XenosShaderProgram::FlowInstruction,3> yielding_flow{{
        {XenosShaderProgram::FlowOpcode::Jump,1U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::Jump,2U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::End,0U,0U,0U,0U,0U,0U}
    }};
    XenosShaderProgram::FlowState yielding_pc{};
    check(!XenosShaderProgram::execute_control_flow(
              yielding_flow,flow_alu,flow_state_data,yielding_pc,1U) &&
          yielding_pc.pc == 1U && yielding_pc.budget == 65535U,
          "control-flow budget exhaustion preserves resumable progress");

    // Nested translated loops inside a subroutine exercise the shared
    // call/loop stacks and verify that each lexical loop resumes correctly.
    XenosShaderProgram::State nested_state{};
    nested_state.registers[1] = {1.0F,1.0F,1.0F,1.0F};
    XenosShaderProgram::Instruction increment{};
    increment.opcode = XenosShaderProgram::Opcode::Add;
    increment.destination = 5U;
    increment.source_a = 5U;
    increment.source_b = 1U;
    const std::array<XenosShaderProgram::Instruction,1> nested_alu{increment};
    const std::array<XenosShaderProgram::FlowInstruction,10> nested_flow{{
        {XenosShaderProgram::FlowOpcode::Call,3U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::End,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::End,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::LoopBegin,8U,0U,0U,0U,2U,0U},
        {XenosShaderProgram::FlowOpcode::LoopBegin,7U,0U,0U,0U,3U,0U},
        {XenosShaderProgram::FlowOpcode::Alu,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::LoopEnd,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::LoopEnd,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::Return,0U,0U,0U,0U,0U,0U},
        {XenosShaderProgram::FlowOpcode::End,0U,0U,0U,0U,0U,0U}
    }};
    XenosShaderProgram::FlowState nested_pc{};
    check(XenosShaderProgram::execute_control_flow(
              nested_flow,nested_alu,nested_state,nested_pc,32U) &&
          close(nested_state.registers[5][0],6.0F) &&
          nested_pc.ended && nested_pc.call_depth==0U &&
          nested_pc.loop_depth==0U && nested_pc.pc==1U,
          "nested loops in a called shader block execute the expected six ALU iterations");
    check(nested_state.instruction_budget==4090U &&
          nested_pc.budget==65515U,
          "nested loop and subroutine execution consume exact shader and flow budgets");

    scalar.scalar_component_a = 4U;
    const std::array<XenosShaderProgram::Instruction,1> invalid{scalar};
    check(!XenosShaderProgram::execute(invalid,state,0U,1U),
          "shader executor rejects invalid scalar component");
    // Invalid translated programs fail atomically: earlier instructions in
    // the same block must not publish register or scalar-PS changes.
    state.registers[1] = {1.0F, 2.0F, 3.0F, 4.0F};
    state.registers[2] = {5.0F, 6.0F, 7.0F, 8.0F};
    state.registers[9] = {9.0F, 9.0F, 9.0F, 9.0F};
    state.previous_scalar = 42.0F;
    state.instruction_pointer = 17U;
    state.instruction_budget = 100U;
    XenosShaderProgram::Instruction first{};
    first.opcode = XenosShaderProgram::Opcode::Add;
    first.destination = 9U;
    first.source_a = 1U;
    first.source_b = 2U;
    XenosShaderProgram::Instruction malformed{};
    malformed.opcode = static_cast<XenosShaderProgram::Opcode>(0xFFU);
    malformed.destination = 9U;
    malformed.source_a = 1U;
    malformed.source_b = 2U;
    const std::array<XenosShaderProgram::Instruction,2> invalid_block{first,malformed};
    check(!XenosShaderProgram::execute(invalid_block,state,0U,2U),
          "shader executor rejects unsupported opcode in a later instruction");
    check(state.registers[9] == XenosShaderProgram::Vec4{9.0F,9.0F,9.0F,9.0F} &&
          close(state.previous_scalar,42.0F) &&
          state.instruction_pointer == 17U && state.instruction_budget == 100U,
          "failed shader block rolls back registers, scalar PS, PC and budget");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
