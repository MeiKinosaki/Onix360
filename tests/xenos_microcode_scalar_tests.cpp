#include "onix360/gpu/xenos_microcode.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <span>

int main() {
    using namespace onix360::gpu;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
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

    // Exercise the same complete-slot translator used by the live command
    // processor entry point, not only the isolated scalar helper.
    const std::array<std::uint32_t,3> scalar_slot{
        (6U<<8U)|(0x05U<<20U)|
            (static_cast<std::uint32_t>(XenosScalarAluOpcode::Sgts)<<26U),
        0xC0U|(1U<<24U),
        9U|(1U<<29U)
    };
    std::vector<XenosShaderProgram::Instruction> slot_program;
    check(XenosMicrocodeFetchDecoder::translate_alu_stream(
              scalar_slot,slot_program)&&slot_program.size()==1U&&
              slot_program[0].has_scalar_alu,
          "complete ALU stream translates scalar-only slot");
    XenosShaderProgram::State slot_state{};
    slot_state.registers[9][2]=-4.0F;
    check(slot_program.size()==1U&&XenosShaderProgram::execute(
              slot_program,slot_state,0U,1U)&&
              slot_state.registers[6][0]==1.0F&&
              slot_state.registers[6][2]==1.0F,
          "scalar-only native slot reaches shader executor");

    const std::array<std::uint32_t,3> coissued_slot{
        (5U)|(6U<<8U)|(0x0FU<<16U)|(0x05U<<20U)|
            (static_cast<std::uint32_t>(XenosScalarAluOpcode::Sgts)<<26U),
        0x00E4E4C0U|(1U<<24U),
        (1U<<16U)|(2U<<8U)|9U|(0U<<24U)|(1U<<29U)|(1U<<30U)|(1U<<31U)
    };
    const auto* retained_slot_storage=slot_program.data();
    check(XenosMicrocodeFetchDecoder::translate_alu_stream_reusing(
              coissued_slot,slot_program)&&slot_program.size()==1U&&
              slot_program.data()==retained_slot_storage,
          "reusable ALU translator retains caller-owned vector storage");
    slot_program.clear();
    check(XenosMicrocodeFetchDecoder::translate_alu_stream(
              coissued_slot,slot_program)&&slot_program.size()==1U&&
              slot_program[0].has_scalar_alu&&
              slot_program[0].opcode==XenosShaderProgram::Opcode::Add,
          "complete ALU stream preserves co-issued vector and scalar halves");
    slot_state=XenosShaderProgram::State{};
    slot_state.registers[1]={1.0F,2.0F,3.0F,4.0F};
    slot_state.registers[2]={5.0F,6.0F,7.0F,8.0F};
    slot_state.registers[9][2]=-4.0F;
    check(XenosShaderProgram::execute(slot_program,slot_state,0U,1U)&&
              slot_state.registers[5][0]==6.0F&&
              slot_state.registers[5][3]==12.0F&&
              slot_state.registers[6][0]==1.0F&&
              slot_state.registers[6][2]==1.0F,
          "shader executor applies both co-issued ALU operations");

    const std::array<std::uint32_t,3> native_fetch_slot{
        (1U << 19U), (57U << 16U), 3U
    };
    std::vector<XenosDecodedFetch> reusable_fetch;
    check(XenosMicrocodeFetchDecoder::decode_fetch_stream_reusing(
              native_fetch_slot,reusable_fetch)&&reusable_fetch.size()==1U,
          "decodes native fetch into reusable caller-owned storage");
    const auto* retained_fetch_storage=reusable_fetch.data();
    check(XenosMicrocodeFetchDecoder::decode_fetch_stream_reusing(
              native_fetch_slot,reusable_fetch)&&reusable_fetch.size()==1U&&
              reusable_fetch.data()==retained_fetch_storage,
          "repeated fetch decoding retains caller-owned vector storage");

    const std::array<std::uint32_t,3> native_control_nops{0U,0U,0U};
    std::vector<XenosNativeControlFlow> reusable_control;
    check(XenosMicrocodeFetchDecoder::decode_control_flow_stream_reusing(
              native_control_nops,reusable_control)&&reusable_control.size()==2U,
          "decodes native control flow into reusable caller-owned storage");
    const auto* retained_control_storage=reusable_control.data();
    check(XenosMicrocodeFetchDecoder::decode_control_flow_stream_reusing(
              native_control_nops,reusable_control)&&reusable_control.size()==2U&&
              reusable_control.data()==retained_control_storage,
          "repeated control-flow decoding retains caller-owned vector storage");
    const std::array<std::uint32_t,3> invalid_native_control{
        0U,0U,0xF0000000U
    };
    const auto prior_control_size=reusable_control.size();
    check(!XenosMicrocodeFetchDecoder::decode_control_flow_stream_reusing(
              invalid_native_control,reusable_control)&&
              reusable_control.size()<=prior_control_size,
          "reusable control-flow decoder reports malformed opcodes");

    std::vector<std::uint32_t> maximum_control_nops(32768U*3U,0U);
    std::vector<XenosNativeControlFlow> bounded_control_records;
    std::vector<XenosShaderProgram::FlowInstruction> bounded_flow;
    check(!XenosMicrocodeFetchDecoder::translate_control_flow_with_predicates_reusing(
              maximum_control_nops,32768U,bounded_control_records,bounded_flow)&&
              bounded_flow.capacity()<=65536U,
          "control-flow translation caps initial IR reservation at its instruction limit");

    const std::array<std::uint32_t,3> native_pixel_exec_end{
        0U,static_cast<std::uint32_t>(XenosControlFlowOpcode::ExecEnd)<<12U,0U
    };
    const std::array<XenosNativeControlFlow,2> sparse_pixel_ranges{{
        {XenosControlFlowOpcode::Exec,2U,1U},
        {XenosControlFlowOpcode::ExecEnd,7U,0U}
    }};
    std::size_t sparse_required_slots=0U;
    check(required_pixel_instruction_slots(sparse_pixel_ranges,16U,
              sparse_required_slots)&&sparse_required_slots==8U,
          "pixel instruction table ends at the highest executed guest slot");
    const std::array<XenosNativeControlFlow,1> unused_pixel_records{{
        {XenosControlFlowOpcode::Nop,15U,0U}
    }};
    check(!required_pixel_instruction_slots(unused_pixel_records,16U,
              sparse_required_slots)&&sparse_required_slots==0U,
          "pixel instruction sizing rejects control flow with no executed slots");
    const std::array<XenosNativeControlFlow,1> invalid_pixel_range{{
        {XenosControlFlowOpcode::ExecEnd,15U,1U}
    }};
    check(!required_pixel_instruction_slots(invalid_pixel_range,16U,
              sparse_required_slots)&&sparse_required_slots==0U,
          "pixel instruction sizing rejects an executed range beyond the image");
    const std::array<XenosNativeControlFlow,1> oversized_pixel_range{{
        {XenosControlFlowOpcode::ExecEnd,0U,6U}
    }};
    check(!required_pixel_instruction_slots(oversized_pixel_range,16U,
              sparse_required_slots),
          "pixel instruction sizing enforces the six-slot EXEC limit");

    std::vector<XenosNativeControlFlow> reusable_pixel_control;
    std::vector<XenosShaderProgram::FlowInstruction> reusable_pixel_flow;
    check(XenosMicrocodeFetchDecoder::translate_pixel_control_flow_reusing(
              native_pixel_exec_end,2U,reusable_pixel_control,reusable_pixel_flow)&&
              reusable_pixel_control.size()==2U&&reusable_pixel_flow.size()==2U,
          "translates pixel control flow using caller-owned scratch buffers");
    const auto* retained_pixel_control=reusable_pixel_control.data();
    const auto* retained_pixel_flow=reusable_pixel_flow.data();
    check(XenosMicrocodeFetchDecoder::translate_pixel_control_flow_reusing(
              native_pixel_exec_end,2U,reusable_pixel_control,reusable_pixel_flow)&&
              reusable_pixel_control.data()==retained_pixel_control&&
              reusable_pixel_flow.data()==retained_pixel_flow,
          "repeated pixel control-flow translation retains both vector buffers");

    std::vector<XenosNativeControlFlow> reusable_vertex_control;
    std::vector<XenosShaderProgram::FlowInstruction> reusable_vertex_flow;
    check(XenosMicrocodeFetchDecoder::translate_control_flow_with_predicates_reusing(
              native_pixel_exec_end,2U,reusable_vertex_control,reusable_vertex_flow)&&
              reusable_vertex_control.size()==2U&&reusable_vertex_flow.size()==2U,
          "translates vertex predicate control flow using caller-owned buffers");
    const auto* retained_vertex_control=reusable_vertex_control.data();
    const auto* retained_vertex_flow=reusable_vertex_flow.data();
    check(XenosMicrocodeFetchDecoder::translate_control_flow_with_predicates_reusing(
              native_pixel_exec_end,2U,reusable_vertex_control,reusable_vertex_flow)&&
              reusable_vertex_control.data()==retained_vertex_control&&
              reusable_vertex_flow.data()==retained_vertex_flow,
          "repeated vertex control-flow translation retains both vector buffers");

    // The vertex control-flow translator must enforce its generated-IR
    // limit against the temporary output, not the caller's previous output.
    // Each packed pair below schedules two eight-slot EXEC ranges; the final
    // record terminates the stream after exceeding the 65536-instruction cap.
    std::vector<std::uint32_t> oversized_vertex_control(4096U * 3U);
    for (std::size_t record = 0U; record < 4096U; ++record) {
        const auto base = record * 3U;
        const auto second_opcode = record == 4095U
            ? static_cast<std::uint32_t>(XenosControlFlowOpcode::ExecEnd)
            : static_cast<std::uint32_t>(XenosControlFlowOpcode::Exec);
        oversized_vertex_control[base] = 7U << 12U;
        oversized_vertex_control[base + 1U] =
            (1U << 12U) | (7U << 28U);
        oversized_vertex_control[base + 2U] = second_opcode << 28U;
    }
    std::vector<XenosShaderProgram::FlowInstruction> bounded_vertex_flow(1U);
    bounded_vertex_flow[0].opcode = XenosShaderProgram::FlowOpcode::End;
    bounded_vertex_flow[0].alu_index = 123U;
    check(!XenosMicrocodeFetchDecoder::translate_control_flow_stream(
              oversized_vertex_control, 8U, bounded_vertex_flow) &&
          bounded_vertex_flow.size() == 1U &&
          bounded_vertex_flow[0].alu_index == 123U,
          "vertex control-flow translation rejects generated IR beyond 65536 and preserves caller output");

    // The cap is inclusive: 65535 ALU operations plus the terminal END
    // instruction must remain representable without truncation.
    std::vector<std::uint32_t> maximum_vertex_control(4096U * 3U);
    for (std::size_t record = 0U; record < 4096U; ++record) {
        const auto base = record * 3U;
        const auto second_opcode = record == 4095U
            ? static_cast<std::uint32_t>(XenosControlFlowOpcode::ExecEnd)
            : static_cast<std::uint32_t>(XenosControlFlowOpcode::Exec);
        maximum_vertex_control[base] = 7U << 12U;
        maximum_vertex_control[base + 1U] =
            (1U << 12U) | ((record == 4095U ? 6U : 7U) << 28U);
        maximum_vertex_control[base + 2U] = second_opcode << 28U;
    }
    std::vector<XenosShaderProgram::FlowInstruction> maximum_vertex_flow;
    check(XenosMicrocodeFetchDecoder::translate_control_flow_stream(
              maximum_vertex_control, 8U, maximum_vertex_flow) &&
          maximum_vertex_flow.size() == 65536U &&
          maximum_vertex_flow.back().opcode == XenosShaderProgram::FlowOpcode::End,
          "vertex control-flow translation accepts exactly 65536 IR instructions");

    auto unsupported_slot=coissued_slot;
    unsupported_slot[0]=(unsupported_slot[0]&~(0x3FU<<26U))|
        (static_cast<std::uint32_t>(XenosScalarAluOpcode::Adds)<<26U);
    check(!XenosMicrocodeFetchDecoder::translate_alu_stream(
              unsupported_slot,slot_program),
          "complete ALU stream rejects unresolved two-operand scalar opcode");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
