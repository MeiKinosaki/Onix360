#include <cmath>
#include "onix360/state/state_file.hpp"
#include "onix360/state/shader_state_codec.hpp"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <fstream>
namespace { int failures=0; void check(bool ok,const char*m){if(!ok){std::cerr<<"FAIL: "<<m<<'\n';++failures;}} }
int main(){
 using namespace onix360;
 {
  gpu::XenosShaderProgram::State shader_state{};
  std::array<bool,16> texture_bound{};
  shader_state.registers[127]={-0.0F,1.25F,-3.5F,42.0F};
  shader_state.constants[255]={0.5F,0.25F,0.125F,0.0625F};
  shader_state.bool_constants[255]=true;
  texture_bound[3]=true;
  shader_state.samplers[3].min_filter=gpu::XenosTexture::Filter::Linear;
  shader_state.samplers[3].u=gpu::XenosTexture::Address::Mirror;
  shader_state.samplers[3].min_lod=1.5F;
  shader_state.samplers[3].max_lod=7.5F;
  shader_state.samplers[3].lod_bias=-0.25F;
  shader_state.instruction_pointer=123U;shader_state.instruction_budget=900U;
  shader_state.previous_scalar=-2.75F;
  shader_state.exported_color={0.1F,0.2F,0.3F,0.4F};
  shader_state.exported_depth=0.625F;
  shader_state.has_color_export=true;shader_state.fragment_killed=true;
  std::vector<std::uint8_t> state_wire;
  state::ShaderStateCodec::encode_state(state_wire,shader_state,texture_bound);
  gpu::XenosShaderProgram::State decoded_state{};
  std::array<bool,16> decoded_bindings{};
  std::size_t state_offset=0U;
  check(state::ShaderStateCodec::decode_state(state_wire,state_offset,decoded_state,decoded_bindings)&&
        state_offset==state_wire.size()&&
        std::bit_cast<std::uint32_t>(decoded_state.registers[127][0])==
          std::bit_cast<std::uint32_t>(shader_state.registers[127][0])&&
        decoded_state.constants[255]==shader_state.constants[255]&&
        decoded_state.bool_constants[255]&&decoded_bindings==texture_bound&&
        decoded_state.samplers[3].u==gpu::XenosTexture::Address::Mirror&&
        decoded_state.samplers[3].lod_bias==shader_state.samplers[3].lod_bias&&
        decoded_state.instruction_pointer==123U&&decoded_state.instruction_budget==900U&&
        decoded_state.previous_scalar==shader_state.previous_scalar&&
        decoded_state.exported_color==shader_state.exported_color&&
        decoded_state.exported_depth==shader_state.exported_depth&&
        decoded_state.has_color_export&&decoded_state.fragment_killed,
        "round-trips complete shader registers, constants, bindings, samplers and execution state");
  auto bad_state_wire=state_wire;
  bad_state_wire[ ((128U+256U)*16U+256U+16U) ]=0xFFU;
  state_offset=0U;
  check(!state::ShaderStateCodec::decode_state(bad_state_wire,state_offset,decoded_state,decoded_bindings)&&
        state_offset==0U,"rejects invalid sampler filter without committing decoded state");
  bad_state_wire=state_wire;
  // The first sampler LOD starts after registers/constants, bools, binding bits and four enum bytes.
  constexpr std::size_t first_sampler_lod=(128U+256U)*16U+256U+16U+4U;
  bad_state_wire[first_sampler_lod+0U]=0U;
  bad_state_wire[first_sampler_lod+1U]=0U;
  bad_state_wire[first_sampler_lod+2U]=0U;
  bad_state_wire[first_sampler_lod+3U]=0x40U; // min_lod = 2.0
  bad_state_wire[first_sampler_lod+4U]=0U;
  bad_state_wire[first_sampler_lod+5U]=0U;
  bad_state_wire[first_sampler_lod+6U]=0x80U;
  bad_state_wire[first_sampler_lod+7U]=0x3FU; // max_lod = 1.0
  state_offset=0U;
  check(!state::ShaderStateCodec::decode_state(bad_state_wire,state_offset,decoded_state,decoded_bindings)&&
        state_offset==0U,"rejects inverted sampler LOD range without advancing reader");
  gpu::XenosShaderProgram::Instruction instruction{};
  instruction.opcode=gpu::XenosShaderProgram::Opcode::Mad;
  instruction.destination=12U;instruction.source_a=3U;instruction.source_b=4U;
  instruction.source_c=5U;instruction.constant_index=0x1234U;
  instruction.texture_slot=7U;instruction.swizzle={3U,2U,1U,0U};
  instruction.swizzle_b={1U,1U,2U,2U};instruction.swizzle_c={0U,3U,0U,3U};
  instruction.negate_a=true;instruction.saturate=true;instruction.write_mask=0x0BU;
  instruction.export_color=true;instruction.has_scalar_alu=true;
  instruction.scalar_opcode=gpu::XenosScalarAluOpcode::AddsPrev;
  instruction.scalar_destination=9U;instruction.scalar_source_a=8U;
  instruction.scalar_source_b=7U;instruction.scalar_component_a=2U;
  instruction.scalar_component_b=1U;instruction.scalar_negate_a=true;
  instruction.scalar_write_mask=0x05U;instruction.scalar_predicate=false;
  std::vector<std::uint8_t> wire;
  state::ShaderStateCodec::encode_instruction(wire,instruction);
  gpu::XenosShaderProgram::Instruction decoded{};
  std::size_t offset=0U;
  check(state::ShaderStateCodec::decode_instruction(wire,offset,decoded)&&
        offset==wire.size()&&decoded.opcode==instruction.opcode&&
        decoded.constant_index==instruction.constant_index&&
        decoded.swizzle==instruction.swizzle&&decoded.swizzle_b==instruction.swizzle_b&&
        decoded.swizzle_c==instruction.swizzle_c&&
        decoded.scalar_opcode==instruction.scalar_opcode&&
        decoded.scalar_write_mask==instruction.scalar_write_mask&&
        decoded.scalar_predicate==instruction.scalar_predicate,
        "round-trips every explicit vector/scalar shader instruction field");
  auto malformed=wire;malformed[0]=0xFFU;offset=0U;
  check(!state::ShaderStateCodec::decode_instruction(malformed,offset,decoded)&&offset==0U,
        "rejects unknown shader instruction opcode without advancing reader");
  malformed=wire;malformed[20]=2U;offset=0U;
  check(!state::ShaderStateCodec::decode_instruction(malformed,offset,decoded)&&offset==0U,
        "rejects non-canonical shader instruction boolean fields");
  malformed=wire;malformed[1]=128U;offset=0U;
  check(!state::ShaderStateCodec::decode_instruction(malformed,offset,decoded)&&offset==0U,
        "rejects vector register indices outside the 128-register file");
  malformed=wire;malformed[7]=16U;offset=0U;
  check(!state::ShaderStateCodec::decode_instruction(malformed,offset,decoded)&&offset==0U,
        "rejects texture slots outside the 16-slot binding table");
  malformed=wire;malformed[28]=128U;offset=0U;
  check(!state::ShaderStateCodec::decode_instruction(malformed,offset,decoded)&&offset==0U,
        "rejects scalar register indices outside the 128-register file");
  gpu::XenosShaderProgram::FlowInstruction flow{};
  flow.opcode=gpu::XenosShaderProgram::FlowOpcode::LoopBegin;
  flow.target=0x10203040U;flow.alu_index=0x50607080U;
  flow.predicate_register=11U;flow.predicate_component=3U;
  flow.loop_count=0x1234U;flow.predicate_bool_index=200U;
  wire.clear();state::ShaderStateCodec::encode_flow_instruction(wire,flow);
  gpu::XenosShaderProgram::FlowInstruction decoded_flow{};offset=0U;
  check(state::ShaderStateCodec::decode_flow_instruction(wire,offset,decoded_flow)&&
        offset==wire.size()&&decoded_flow.opcode==flow.opcode&&
        decoded_flow.target==flow.target&&decoded_flow.alu_index==flow.alu_index&&
        decoded_flow.predicate_bool_index==flow.predicate_bool_index,
        "round-trips explicit shader control-flow instruction fields");
  wire[0]=0xFFU;offset=0U;
  check(!state::ShaderStateCodec::decode_flow_instruction(wire,offset,decoded_flow)&&offset==0U,
        "rejects unknown shader control-flow opcode");
  wire.clear();state::ShaderStateCodec::encode_flow_instruction(wire,flow);
  wire[9]=128U;offset=0U;
  check(!state::ShaderStateCodec::decode_flow_instruction(wire,offset,decoded_flow)&&offset==0U,
        "rejects control-flow predicate registers outside the 128-register file");
 }
 state::Snapshot source; source.cpu.pc=0x123456789ABCDEF0ULL;source.cpu.gpr[3]=0xDEADBEEF12345678ULL;
 source.cpu.lr=0x1000;source.cpu.ctr=77;source.cpu.xer=0x20000000;source.cpu.cr=0xA1234567;
 source.cpu.msr=0x8000000000000000ULL;source.cpu.fpscr=0xCAFEBABE;source.cpu.vscr=0x00010001U;
 source.cpu.fpr[5]=0x3FF0000000000000ULL;source.cpu.vr[127].lane={1U,2U,3U,4U};
 source.cpu.segment_registers[2]=0x81234567U;source.cpu.srr0=0x1234;source.cpu.srr1=0x5678;source.cpu.dar=0x9ABC;
 source.cpu.exception_pending=true;source.cpu.external_interrupt_pending=true;source.cpu.decrementer_interrupt_pending=true;
 source.cpu.reservation_valid=true;source.cpu.reservation_address=0x82001000ULL;
 source.cpu.decrementer=0x10203040U;source.cpu.timebase_ticks=0x1122334455667788ULL;source.cpu.exception_vector=0x500U;
 source.ram={0,1,2,3,0xFE,0xFF};
 const char* path="onix360_state_test.bin";std::string error;
 state::Snapshot shader_disk_guard=source;
 shader_disk_guard.gpu_fragment_program.emplace_back();
 shader_disk_guard.gpu_fragment_program[0].opcode=gpu::XenosShaderProgram::Opcode::Mov;
 shader_disk_guard.gpu_fragment_program[0].destination=6U;
 shader_disk_guard.gpu_fragment_program_enabled=true;
 shader_disk_guard.gpu_fragment_state.registers[2][1]=-0.0F;
 shader_disk_guard.gpu_fragment_state.constants[3][2]=1.0F;
 shader_disk_guard.gpu_fragment_state.exported_color[3]=-0.0F;
 shader_disk_guard.gpu_fragment_state.samplers[4].min_lod=-0.0F;
 shader_disk_guard.gpu_fragment_state.samplers[7].lod_bias=0.5F;
 shader_disk_guard.gpu_fragment_state.bool_constants[12]=true;
 shader_disk_guard.gpu_fragment_state.instruction_pointer=3U;
 shader_disk_guard.gpu_fragment_state.has_color_export=true;
 shader_disk_guard.gpu_fragment_texture_bound[4]=true;
 shader_disk_guard.gpu_vertex_flow_program.emplace_back();
 shader_disk_guard.gpu_vertex_flow_program[0].opcode=gpu::XenosShaderProgram::FlowOpcode::End;
 shader_disk_guard.gpu_vertex_alu_program.emplace_back();
 shader_disk_guard.gpu_vertex_alu_program[0].opcode=gpu::XenosShaderProgram::Opcode::Mov;
 shader_disk_guard.gpu_vertex_alu_program[0].destination=9U;
 shader_disk_guard.gpu_vertex_control_flow_enabled=true;
 shader_disk_guard.gpu_vertex_state.constants[1][0]=-0.0F;
 shader_disk_guard.gpu_vertex_state.samplers[2].mag_filter=
     gpu::XenosTexture::Filter::Linear;
 shader_disk_guard.gpu_vertex_state.fragment_killed=true;
 shader_disk_guard.gpu_vertex_texture_bound[2]=true;
 shader_disk_guard.gpu_vertex_register_mapping={1U,7U,3U,4U,5U,6U};
 error.clear();
 check(state::StateFile::save(path,shader_disk_guard,&error),
       "saves shader execution state, texture bindings and vertex mapping in v11");
 state::Snapshot shader_disk_restored;
 check(state::StateFile::load(path,shader_disk_restored,&error),
       "loads v11 shader execution state and control-flow stage");
 check(shader_disk_restored.gpu_fragment_program_enabled&&
       shader_disk_restored.gpu_fragment_program.size()==1U&&
       shader_disk_restored.gpu_fragment_program[0].destination==6U&&
       std::signbit(shader_disk_restored.gpu_fragment_state.registers[2][1])&&
       shader_disk_restored.gpu_fragment_state.constants[3][2]==1.0F&&
       shader_disk_restored.gpu_fragment_state.samplers[7].lod_bias==0.5F&&
       shader_disk_restored.gpu_fragment_state.bool_constants[12]&&
       shader_disk_restored.gpu_fragment_state.instruction_pointer==3U&&
       shader_disk_restored.gpu_fragment_state.has_color_export&&
       shader_disk_restored.gpu_fragment_texture_bound[4]&&
       shader_disk_restored.gpu_vertex_control_flow_enabled&&
       shader_disk_restored.gpu_vertex_flow_program.size()==1U&&
       shader_disk_restored.gpu_vertex_alu_program.size()==1U&&
       shader_disk_restored.gpu_vertex_alu_program[0].destination==9U&&
       shader_disk_restored.gpu_vertex_state.samplers[2].mag_filter==
           gpu::XenosTexture::Filter::Linear&&
       shader_disk_restored.gpu_vertex_texture_bound[2]&&
       shader_disk_restored.gpu_vertex_register_mapping==
           std::array<std::uint8_t,6>{1U,7U,3U,4U,5U,6U},
       "round-trips all serialized shader state fields");
 // Invalid topology and out-of-range vertex mappings must fail before a file
 // is emitted, rather than creating a save that the live GPU cannot restore.
 shader_disk_guard.gpu_vertex_register_mapping[5]=128U;
 error.clear();
 check(!state::StateFile::save(path,shader_disk_guard,&error),
       "rejects out-of-range vertex shader register mapping");
 shader_disk_guard=source;
 shader_disk_guard.gpu_fragment_program_enabled=true;
 error.clear();
 check(!state::StateFile::save(path,shader_disk_guard,&error),
       "rejects enabled shader stage with an empty program");
 shader_disk_guard=source;
 shader_disk_guard.gpu_vertex_control_flow_enabled=true;
 error.clear();
 check(!state::StateFile::save(path,shader_disk_guard,&error),
       "rejects control-flow stage without flow and ALU programs");
 error.clear();
 check(state::StateFile::save(path,source,&error),"saves CPU and RAM snapshot");
 state::Snapshot restored;check(state::StateFile::load(path,restored,&error),"loads valid snapshot");
 check(restored.cpu.pc==source.cpu.pc&&restored.cpu.gpr[3]==source.cpu.gpr[3],"restores PC and GPR");
 check(restored.cpu.lr==source.cpu.lr&&restored.cpu.ctr==source.cpu.ctr&&restored.cpu.xer==source.cpu.xer,"restores Xenon special registers");
 check(restored.cpu.cr==source.cpu.cr&&restored.cpu.msr==source.cpu.msr&&restored.cpu.fpscr==source.cpu.fpscr,"restores control registers");
  check(restored.cpu.vscr==source.cpu.vscr,"v6 restores VSCR control state");
 check(restored.cpu.fpr[5]==source.cpu.fpr[5]&&restored.cpu.vr[127].lane==source.cpu.vr[127].lane,"restores FPU and VMX register files");
 check(restored.cpu.segment_registers[2]==source.cpu.segment_registers[2]&&restored.cpu.srr0==source.cpu.srr0&&restored.cpu.srr1==source.cpu.srr1&&restored.cpu.dar==source.cpu.dar,"restores segment and exception registers");
 check(restored.cpu.exception_pending&&restored.cpu.external_interrupt_pending&&restored.cpu.decrementer_interrupt_pending,"restores pending exception and interrupt state");
 check(restored.cpu.reservation_valid&&restored.cpu.reservation_address==source.cpu.reservation_address,"restores reservation state");
 check(restored.cpu.decrementer==source.cpu.decrementer&&restored.cpu.timebase_ticks==source.cpu.timebase_ticks&&restored.cpu.exception_vector==source.cpu.exception_vector,"restores timebase and decrementer state");
 check(restored.ram==source.ram,"restores RAM bytes");

 // Version 5 persists the complete guest scheduler and synchronization graph.
 kernel::KernelRuntime runtime;
 cpu::XenonThreadState blocked_context;blocked_context.reset(0x8200);
 blocked_context.gpr[6]=0x12345678U;blocked_context.vscr=0x00010001U;
 const auto thread_id=runtime.create_guest_thread(blocked_context,7);
 const auto event_id=runtime.create_guest_event(true,false);
 cpu::XenonThreadState live_context;
 check(thread_id.has_value()&&event_id.has_value()&&runtime.schedule_guest_thread(live_context),
       "creates and schedules guest thread for v5 persistence");
 check(runtime.wait_guest_event(*event_id,live_context)==kernel::WaitResult::Blocked,
       "blocks guest thread on event before v5 save");
 source.kernel=runtime.capture_snapshot();
 check(state::StateFile::save(path,source,&error),"saves v5 kernel runtime snapshot");
 state::Snapshot kernel_restored;
 check(state::StateFile::load(path,kernel_restored,&error)&&kernel_restored.kernel.has_value(),
       "loads v5 kernel runtime snapshot");
 kernel::KernelRuntime restored_runtime;
 check(kernel_restored.kernel&&restored_runtime.restore_snapshot(*kernel_restored.kernel),
       "restores deserialized kernel runtime graph");
 if(thread_id&&event_id){
  const auto* blocked=restored_runtime.thread_scheduler().find(*thread_id);
  check(blocked&&blocked->status==kernel::ThreadStatus::Blocked&&
        blocked->context.gpr[6]==0x12345678U&&
         blocked->context.vscr==0x00010001U,
        "v5 preserves blocked guest thread status and CPU context");
  check(restored_runtime.set_guest_event(*event_id),
        "restored event signals after disk round trip");
  const auto* released=restored_runtime.thread_scheduler().find(*thread_id);
  check(released&&released->status==kernel::ThreadStatus::Ready,
        "restored event releases the restored blocked thread");

  // Version 7 must persist the wake grant itself, not only the ready status.
  source.kernel=restored_runtime.capture_snapshot();
  check(state::StateFile::save(path,source,&error),
        "saves event wake grant in v7 snapshot");
  state::Snapshot granted_event_state;
  check(state::StateFile::load(path,granted_event_state,&error)&&
        granted_event_state.kernel.has_value(),
        "loads event wake grant from v7 snapshot");
  kernel::KernelRuntime granted_event_runtime;
  check(granted_event_state.kernel&&
        granted_event_runtime.restore_snapshot(*granted_event_state.kernel),
        "restores event wake grant graph");
  cpu::XenonThreadState resumed_context;
  check(granted_event_runtime.schedule_guest_thread(resumed_context)&&
        granted_event_runtime.wait_guest_event(*event_id,resumed_context)==
            kernel::WaitResult::Acquired,
        "restored event grant is consumed without blocking again");

  kernel::KernelRuntime semaphore_runtime;
  const auto semaphore_id=semaphore_runtime.create_guest_semaphore(0,1);
  const auto second_thread_id=semaphore_runtime.create_guest_thread(blocked_context,8);
  check(semaphore_id&&second_thread_id,
        "creates semaphore and guest thread for wake-grant persistence");
  cpu::XenonThreadState second_live;
  check(semaphore_runtime.schedule_guest_thread(second_live)&&
        semaphore_runtime.wait_guest_semaphore(*semaphore_id,second_live)==
            kernel::WaitResult::Blocked,
        "blocks guest thread on semaphore");
  check(semaphore_runtime.release_guest_semaphore(*semaphore_id),
        "semaphore release grants blocked guest thread");
  source.kernel=semaphore_runtime.capture_snapshot();
  check(state::StateFile::save(path,source,&error),
        "saves semaphore wake grant in v7 snapshot");
  state::Snapshot granted_semaphore_state;
  check(state::StateFile::load(path,granted_semaphore_state,&error)&&
        granted_semaphore_state.kernel.has_value(),
        "loads semaphore wake grant from v7 snapshot");
  kernel::KernelRuntime granted_semaphore_runtime;
  check(granted_semaphore_state.kernel&&
        granted_semaphore_runtime.restore_snapshot(*granted_semaphore_state.kernel),
        "restores semaphore wake grant graph");
  cpu::XenonThreadState semaphore_resumed;
  check(granted_semaphore_runtime.schedule_guest_thread(semaphore_resumed)&&
        granted_semaphore_runtime.wait_guest_semaphore(*semaphore_id,semaphore_resumed)==
            kernel::WaitResult::Acquired,
        "restored semaphore grant is consumed without blocking again");
 }
 auto invalid_kernel=source;
 if(invalid_kernel.kernel)invalid_kernel.kernel->threads.next_id=0;
 check(!state::StateFile::save(path,invalid_kernel,&error),
       "rejects invalid kernel snapshot before writing state file");
 check(restored.page_permissions.size()==1&&restored.page_permissions[0]==0x07U,
       "v3 defaults omitted page permissions to read/write/execute");
 state::Snapshot permissions_source=source;
 permissions_source.page_permissions={0x05U};
 check(state::StateFile::save(path,permissions_source,&error),"saves page permissions in v3 snapshot");
 state::Snapshot permissions_restored;
 check(state::StateFile::load(path,permissions_restored,&error),"loads v3 page permissions");
 check(permissions_restored.page_permissions==permissions_source.page_permissions,
       "round-trips page permissions");
 permissions_source.page_permissions={0xFFU};
 check(!state::StateFile::save(path,permissions_source,&error),
       "rejects invalid page permission bits");
 permissions_source.page_permissions={0x01U,0x02U};
 check(!state::StateFile::save(path,permissions_source,&error),
       "rejects page permission count inconsistent with RAM size");



 // Bounded program-stream codec round-trips both linear and flow streams.
 {
  std::vector<gpu::XenosShaderProgram::Instruction> linear(2U);
  linear[0].opcode=gpu::XenosShaderProgram::Opcode::Mov;
  linear[0].destination=4U;
  linear[1].opcode=gpu::XenosShaderProgram::Opcode::Add;
  linear[1].source_a=2U;linear[1].source_b=3U;
  std::vector<gpu::XenosShaderProgram::FlowInstruction> flow(2U);
  flow[0].opcode=gpu::XenosShaderProgram::FlowOpcode::LoopBegin;
  flow[0].target=1U;flow[0].alu_index=0U;flow[0].loop_count=5U;
  flow[1].opcode=gpu::XenosShaderProgram::FlowOpcode::End;
  std::vector<std::uint8_t> wire;
  state::ShaderStateCodec::encode_instruction_program(wire,linear);
  state::ShaderStateCodec::encode_flow_program(wire,flow);
  std::size_t cursor=0U;
  std::vector<gpu::XenosShaderProgram::Instruction> linear_copy;
  std::vector<gpu::XenosShaderProgram::FlowInstruction> flow_copy;
  check(state::ShaderStateCodec::decode_instruction_program(wire,cursor,linear_copy)&&
        linear_copy.size()==linear.size()&&
        linear_copy[1].opcode==linear[1].opcode&&
        linear_copy[1].source_b==3U,
        "round-trips bounded linear shader instruction stream");
  check(state::ShaderStateCodec::decode_flow_program(wire,cursor,flow_copy)&&
        cursor==wire.size()&&flow_copy.size()==flow.size()&&
        flow_copy[0].opcode==flow[0].opcode&&flow_copy[0].loop_count==5U,
        "round-trips bounded shader control-flow stream");
  auto truncated=wire;truncated.pop_back();cursor=0U;
  std::vector<gpu::XenosShaderProgram::FlowInstruction> unchanged(1U);
  unchanged[0].target=99U;
  const auto rejected=state::ShaderStateCodec::decode_instruction_program(
      std::span<const std::uint8_t>(truncated),cursor,linear_copy);
  check(rejected&&
        !state::ShaderStateCodec::decode_flow_program(truncated,cursor,unchanged)&&
        cursor==4U+2U*37U&&unchanged.size()==1U&&unchanged[0].target==99U,
        "rejects truncated flow stream without publishing partial vector");
  std::vector<std::uint8_t> excessive;
  excessive.push_back(0x01U);excessive.push_back(0x00U);
  excessive.push_back(0x10U);excessive.push_back(0x00U);
  cursor=0U;
  check(!state::ShaderStateCodec::decode_instruction_program(excessive,cursor,linear_copy)&&
        cursor==0U,"rejects shader stream count above configured safety limit");
 }
 // In-memory GPU snapshots preserve installed shader IR and guest constants.
 gpu::XenosCommandProcessor shader_snapshot_source;
 std::array<gpu::XenosShaderProgram::Instruction,1> snapshot_vertex_program{};
 snapshot_vertex_program[0].opcode=gpu::XenosShaderProgram::Opcode::Mov;
 snapshot_vertex_program[0].destination=7U;
 snapshot_vertex_program[0].source_a=3U;
 gpu::XenosShaderProgram::State snapshot_vertex_state{};
 snapshot_vertex_state.constants[4]={1.0F,2.0F,3.0F,4.0F};
 check(shader_snapshot_source.set_vertex_program(snapshot_vertex_program,snapshot_vertex_state),
       "install vertex shader for in-memory snapshot");
 auto shader_snapshot=shader_snapshot_source.capture_snapshot();
 shader_snapshot_source.clear_vertex_program();
 check(shader_snapshot_source.restore_snapshot(shader_snapshot),
       "restore in-memory snapshot containing vertex shader");
 auto shader_snapshot_roundtrip=shader_snapshot_source.capture_snapshot();
 check(shader_snapshot_roundtrip.vertex_program_enabled&&
       shader_snapshot_roundtrip.vertex_program.size()==1U&&
       shader_snapshot_roundtrip.vertex_program[0].opcode==gpu::XenosShaderProgram::Opcode::Mov&&
       shader_snapshot_roundtrip.vertex_state.constants[4][2]==3.0F,
       "in-memory snapshot restores vertex shader IR and constants");

 auto invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_program[0].swizzle[0]=4U;
 check(!shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "rejects shader snapshot with out-of-range source swizzle");
 invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_program[0].opcode=
     static_cast<gpu::XenosShaderProgram::Opcode>(0xFFU);
 check(!shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "rejects shader snapshot with unknown instruction opcode");
 invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_program[0].has_scalar_alu=true;
 invalid_shader_snapshot.vertex_program[0].scalar_opcode=
     static_cast<gpu::XenosScalarAluOpcode>(0xFFU);
 check(!shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "rejects shader snapshot with unsupported co-issued scalar opcode");
 invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_program[0].has_scalar_alu=false;
 invalid_shader_snapshot.vertex_program[0].scalar_opcode=
     static_cast<gpu::XenosScalarAluOpcode>(0xFFU);
 check(shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "ignores unused scalar opcode field when scalar ALU is absent");
 check(shader_snapshot_source.restore_snapshot(shader_snapshot),
       "restores valid shader after malformed scalar opcode rejection");
 invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_state.constants[2][1]=
     std::numeric_limits<float>::quiet_NaN();
 check(!shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "rejects shader snapshot containing non-finite constant state");
 invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_state.samplers[0].min_filter=
     static_cast<gpu::XenosTexture::Filter>(0xFFU);
 check(!shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "rejects shader snapshot containing unknown sampler filter");
 invalid_shader_snapshot=shader_snapshot;
 invalid_shader_snapshot.vertex_state.samplers[0].min_lod=8.0F;
 invalid_shader_snapshot.vertex_state.samplers[0].max_lod=2.0F;
 check(!shader_snapshot_source.restore_snapshot(invalid_shader_snapshot),
       "rejects shader snapshot with inverted sampler LOD range");
 check(shader_snapshot_source.restore_snapshot(shader_snapshot),
       "restores valid shader after malformed shader-state rejection");

 // The machine-level transaction must carry the same shader snapshot through
 // XenonCore staging and GPU state publication, not only the device API.
 machine::XenonCore shader_core;
 memory::PhysicalMemory shader_core_ram(0x4000U);
 std::array<gpu::XenosShaderProgram::Instruction,1> machine_vertex_program{};
 machine_vertex_program[0].opcode=gpu::XenosShaderProgram::Opcode::Mov;
 machine_vertex_program[0].destination=11U;
 machine_vertex_program[0].source_a=5U;
 gpu::XenosShaderProgram::State machine_vertex_state{};
 machine_vertex_state.constants[6]={5.0F,6.0F,7.0F,8.0F};
 check(shader_core.gpu.set_vertex_program(machine_vertex_program,machine_vertex_state),
       "install vertex shader before XenonCore snapshot");
 machine::XenonCore::Snapshot machine_shader_snapshot;
 check(shader_core.capture_snapshot(machine_shader_snapshot,shader_core_ram),
       "capture XenonCore snapshot with active vertex shader");
 shader_core.gpu.clear_vertex_program();
 check(shader_core.restore_snapshot(machine_shader_snapshot,shader_core_ram),
       "restore XenonCore snapshot with active vertex shader");
 gpu::XenosCommandProcessor::Snapshot machine_shader_roundtrip;
 check(shader_core.gpu.capture_snapshot(machine_shader_roundtrip)&&
       machine_shader_roundtrip.vertex_program_enabled&&
       machine_shader_roundtrip.vertex_program.size()==1U&&
       machine_shader_roundtrip.vertex_program[0].destination==11U&&
       machine_shader_roundtrip.vertex_state.constants[6][2]==7.0F,
       "XenonCore snapshot restores vertex shader IR and guest constants");

 // Disk persistence must fail closed while shader IR/state is not serialized.
 machine::XenonCore shader_machine;
 memory::PhysicalMemory shader_machine_ram(0x4000U);
 std::array<gpu::XenosShaderProgram::Instruction,1> active_vertex_shader{};
 std::array<gpu::XenosShaderProgram::Instruction,1> active_fragment_shader{};
 gpu::XenosShaderProgram::State active_shader_state{};
 gpu::XenosShaderProgram::State active_fragment_state{};
 active_shader_state.constants[2]={9.0F,8.0F,7.0F,6.0F};
 active_fragment_state.constants[1]={1.0F,3.0F,5.0F,7.0F};
 check(shader_machine.gpu.set_vertex_program(active_vertex_shader,active_shader_state),
       "install active vertex shader before v11 disk save");
 check(shader_machine.gpu.set_fragment_program(active_fragment_shader,active_fragment_state),
       "install active fragment shader before v11 disk save");
 check(state::StateFile::save_machine(path,shader_machine,shader_machine_ram,&error),
       "saves active shader IR and state in v11 disk snapshot");
 shader_machine.gpu.clear_vertex_program();
 check(state::StateFile::load_machine(path,shader_machine,shader_machine_ram,&error),
       "loads active shader IR and state from v11 disk snapshot");
 gpu::XenosCommandProcessor::Snapshot restored_disk_shader;
 check(shader_machine.gpu.capture_snapshot(restored_disk_shader)&&
       restored_disk_shader.vertex_program_enabled&&
       restored_disk_shader.vertex_program.size()==1U&&
       restored_disk_shader.vertex_state.constants[2][2]==7.0F&&
       restored_disk_shader.fragment_program_enabled&&
       restored_disk_shader.fragment_program.size()==1U&&
       restored_disk_shader.fragment_state.constants[1][2]==5.0F,
       "v11 disk round-trip restores vertex and fragment shader programs and constants");

 // v11 also persists both control-flow shader stages, their ALU streams,
 // execution state, sampler state, and vertex register mapping.
 machine::XenonCore control_flow_machine;
 memory::PhysicalMemory control_flow_ram(0x4000U);
 using ShaderFlow = gpu::XenosShaderProgram::FlowInstruction;
 using ShaderInstruction = gpu::XenosShaderProgram::Instruction;
 std::array<ShaderFlow,2> vertex_flow{};
 vertex_flow[0].opcode=gpu::XenosShaderProgram::FlowOpcode::Alu;
 vertex_flow[0].alu_index=0U;
 vertex_flow[1].opcode=gpu::XenosShaderProgram::FlowOpcode::End;
 std::array<ShaderInstruction,1> vertex_alu{};
 vertex_alu[0].opcode=gpu::XenosShaderProgram::Opcode::Mov;
 vertex_alu[0].destination=12U;
 std::array<ShaderFlow,2> fragment_flow{};
 fragment_flow[0].opcode=gpu::XenosShaderProgram::FlowOpcode::Alu;
 fragment_flow[0].alu_index=0U;
 fragment_flow[1].opcode=gpu::XenosShaderProgram::FlowOpcode::End;
 std::array<ShaderInstruction,1> fragment_alu{};
 fragment_alu[0].opcode=gpu::XenosShaderProgram::Opcode::Add;
 fragment_alu[0].destination=13U;
 gpu::XenosShaderProgram::State control_vertex_state{};
 control_vertex_state.constants[9]={2.0F,4.0F,6.0F,8.0F};
 gpu::XenosShaderProgram::State control_fragment_state{};
 control_fragment_state.constants[10]={3.0F,5.0F,7.0F,9.0F};
 control_vertex_state.samplers[2].min_filter=gpu::XenosTexture::Filter::Linear;
 check(control_flow_machine.gpu.set_vertex_control_flow_program(
       vertex_flow,vertex_alu,control_vertex_state,10U,11U,12U,13U,14U,15U),
       "install vertex control-flow shader before v11 disk save");
 check(control_flow_machine.gpu.set_fragment_control_flow_program(
       fragment_flow,fragment_alu,control_fragment_state),
       "install fragment control-flow shader before v11 disk save");
 check(state::StateFile::save_machine(path,control_flow_machine,control_flow_ram,&error),
       "saves both control-flow shader stages in v11");
 control_flow_machine.gpu.clear_vertex_control_flow_program();
 control_flow_machine.gpu.clear_fragment_program();
 check(state::StateFile::load_machine(path,control_flow_machine,control_flow_ram,&error),
       "loads both control-flow shader stages from v11");
 gpu::XenosCommandProcessor::Snapshot restored_control_flow;
 check(control_flow_machine.gpu.capture_snapshot(restored_control_flow)&&
       restored_control_flow.vertex_control_flow_enabled&&
       restored_control_flow.vertex_flow_program.size()==2U&&
       restored_control_flow.vertex_flow_program[0].opcode==
           gpu::XenosShaderProgram::FlowOpcode::Alu&&
       restored_control_flow.vertex_alu_program.size()==1U&&
       restored_control_flow.vertex_alu_program[0].destination==12U&&
       restored_control_flow.vertex_state.constants[9][2]==6.0F&&
       restored_control_flow.vertex_state.samplers[2].min_filter==
           gpu::XenosTexture::Filter::Linear&&
       restored_control_flow.vertex_register_mapping==
           std::array<std::uint8_t,6>{10U,11U,12U,13U,14U,15U}&&
       restored_control_flow.fragment_control_flow_enabled&&
       restored_control_flow.fragment_flow_program.size()==2U&&
       restored_control_flow.fragment_alu_program.size()==1U&&
       restored_control_flow.fragment_alu_program[0].opcode==
           gpu::XenosShaderProgram::Opcode::Add&&
       restored_control_flow.fragment_state.constants[10][2]==7.0F,
       "v11 round-trips vertex/fragment control flow, ALU, samplers and register mapping");

 // Version 11 disk round-trip persists CPU/RAM, Xenos state and shader IR.
 // Host texture pointers and audio/device backend state remain excluded.
 machine::XenonCore disk_machine;
 memory::PhysicalMemory disk_machine_ram(0x4000U);
 disk_machine.state.reset(0x123400U);
 disk_machine.state.gpr[5]=0xCAFEBABEU;
 check(disk_machine_ram.write_u32_be(0x100U,0x11223344U)==memory::MemoryResult::Ok,
       "prepare machine RAM before disk save");
 check(disk_machine.gpu.write_register(gpu::XenosCommandProcessor::cp_rb_wptr_index,0x55U),
       "set GPU register before disk save");
 check(disk_machine.gpu.configure_framebuffer(2U,2U),
       "configure GPU framebuffer before disk save");
 auto gpu_before_disk_save=disk_machine.gpu.capture_snapshot();
 gpu_before_disk_save.last_draw.primitive_type=4U;
 gpu_before_disk_save.last_draw.indexed=true;
 gpu_before_disk_save.last_draw.indices_available=true;
 gpu_before_disk_save.last_draw.index_count=3U;
 gpu_before_disk_save.last_draw.indices={2U,1U,0U};
 gpu_before_disk_save.vertex_layout.streams[0]={0x200U,12U,3U,0U};
 gpu_before_disk_save.vertex_layout.elements[0]={0U,0U,gpu::VertexElementFormat::Float32x3};
 gpu_before_disk_save.vertex_layout.element_count=1U;
 gpu_before_disk_save.vertex_layout.position_element=0U;
 gpu_before_disk_save.vertex_layout_valid=true;
 gpu_before_disk_save.draw_count=17U;
 gpu_before_disk_save.event_write_completion_count=9U;
 gpu_before_disk_save.alu_constant_written[7]=true;
 gpu_before_disk_save.bool_constant_written[3]=true;
 gpu_before_disk_save.interrupt_enabled=true;
 gpu_before_disk_save.interrupt_pending=true;
 check(disk_machine.gpu.restore_snapshot(gpu_before_disk_save),
       "prepare draw and vertex metadata before disk save");
 check(state::StateFile::save_machine(path,disk_machine,disk_machine_ram,&error),
       "saves unified CPU and RAM machine checkpoint to disk");
 disk_machine.state.reset(0x999900U);
 disk_machine.state.gpr[5]=0xBADU;
 check(disk_machine_ram.write_u32_be(0x100U,0xAABBCCDDU)==memory::MemoryResult::Ok,
       "mutate machine RAM after disk save");
 check(disk_machine.gpu.write_register(gpu::XenosCommandProcessor::cp_rb_wptr_index,0x99U),
       "mutate GPU register after disk save");
 check(disk_machine.gpu.configure_framebuffer(1U,1U),
       "mutate GPU framebuffer after disk save");
 auto gpu_after_mutation=disk_machine.gpu.capture_snapshot();
 gpu_after_mutation.last_draw.indices={99U,98U,97U};
 gpu_after_mutation.vertex_layout.streams[0].guest_address=0x900U;
 gpu_after_mutation.draw_count=99U;
 gpu_after_mutation.alu_constant_written[7]=false;
 gpu_after_mutation.bool_constant_written[3]=false;
 gpu_after_mutation.interrupt_pending=false;
 check(disk_machine.gpu.restore_snapshot(gpu_after_mutation),
       "mutate GPU draw and vertex metadata after disk save");
 check(state::StateFile::load_machine(path,disk_machine,disk_machine_ram,&error),
       "loads disk machine checkpoint through XenonCore restore");
 std::array<std::uint32_t,1> disk_ram_word{};
 const auto restored_gpu_snapshot=disk_machine.gpu.capture_snapshot();
 check(disk_machine.state.pc==0x123400U&&
       disk_machine.state.gpr[5]==0xCAFEBABEU&&
       disk_machine_ram.read_u32_be(0x100U,disk_ram_word)==memory::MemoryResult::Ok&&
       disk_ram_word[0]==0x11223344U,
       "disk load restores saved CPU context and physical RAM");
 check(restored_gpu_snapshot.registers[gpu::XenosCommandProcessor::cp_rb_wptr_index]==0x55U&&
       restored_gpu_snapshot.framebuffer.width==2U&&
       restored_gpu_snapshot.framebuffer.height==2U&&
       restored_gpu_snapshot.framebuffer.pixels.size()==4U,
       "disk load restores persisted Xenos register image and framebuffer dimensions");
 check(restored_gpu_snapshot.last_draw.indices==std::vector<std::uint32_t>({2U,1U,0U})&&
       restored_gpu_snapshot.last_draw.primitive_type==4U&&
       restored_gpu_snapshot.vertex_layout_valid&&
       restored_gpu_snapshot.vertex_layout.streams[0].guest_address==0x200U&&
       restored_gpu_snapshot.vertex_layout.elements[0].format==gpu::VertexElementFormat::Float32x3,
       "disk load restores Xenos draw submission and vertex layout");
 check(restored_gpu_snapshot.draw_count==17U&&
       restored_gpu_snapshot.event_write_completion_count==9U&&
       restored_gpu_snapshot.alu_constant_written[7]&&
       restored_gpu_snapshot.bool_constant_written[3]&&
       restored_gpu_snapshot.interrupt_enabled&&
       restored_gpu_snapshot.interrupt_pending,
       "disk load restores Xenos execution counters, constants and interrupt latches");

 // The v9 disk format persists the GPU register/framebuffer subset, but not
 // a suspended command-stream continuation. Saving must reject this case.
 machine::XenonCore pending_gpu_core;
 memory::PhysicalMemory pending_gpu_ram(0x10000U);
 const std::array<std::uint32_t, 3> pending_gpu_root{
  (3U<<30U)|(1U<<16U)|(gpu::XenosCommandProcessor::native_pm4_indirect_buffer_opcode<<8U),
  0x7100U,10U};
 const std::array<std::uint32_t, 10> pending_gpu_child{
  (3U<<30U)|(4U<<16U)|(gpu::XenosCommandProcessor::native_pm4_wait_reg_mem_opcode<<8U),
  0x13U,0x4500U,0xA1B2C3D4U,0xFFFFFFFFU,0U,
  (3U<<30U)|(2U<<16U)|(gpu::XenosCommandProcessor::native_pm4_event_write_shd_opcode<<8U),
  0U,0x4400U,0x2222U};
 for(std::size_t i=0;i<pending_gpu_root.size();++i)
  check(pending_gpu_ram.write_u32_be(0x7000U+i*4U,pending_gpu_root[i])==memory::MemoryResult::Ok,
        "writes pending GPU root command buffer to RAM");
 for(std::size_t i=0;i<pending_gpu_child.size();++i)
  check(pending_gpu_ram.write_u32_be(0x7100U+i*4U,pending_gpu_child[i])==memory::MemoryResult::Ok,
        "writes pending GPU child command buffer to RAM");
 const std::array<std::uint32_t,3> pending_gpu_submission{
  (3U<<30U)|(1U<<16U)|(gpu::XenosCommandProcessor::native_pm4_indirect_buffer_opcode<<8U),
  0x7000U,3U};
 const auto read_pending_gpu_word=[&](std::uint64_t address,std::uint32_t& value) noexcept {
  std::array<std::uint32_t,1> word{};
  if(pending_gpu_ram.read_u32_be(address,word)!=memory::MemoryResult::Ok)return false;
  value=word[0];return true;
 };
 check(pending_gpu_core.gpu.execute_stream_result(pending_gpu_submission,read_pending_gpu_word)==
       gpu::XenosCommandProcessor::StreamResult::Pending,
       "creates pending GPU continuation for disk-save safety check");
 error.clear();
 check(!state::StateFile::save_machine(path,pending_gpu_core,pending_gpu_ram,&error)&&
       error=="GPU command continuation is pending; disk save format does not yet serialize command continuations",
       "refuses disk save that would discard suspended GPU command continuation");

 // Build a minimal legacy v1 file to preserve backward compatibility.
 std::vector<std::uint8_t> legacy_payload;
 auto put32=[](std::vector<std::uint8_t>& b,std::uint32_t v){for(unsigned i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));};
 auto put64=[](std::vector<std::uint8_t>& b,std::uint64_t v){for(unsigned i=0;i<8;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));};
 for(unsigned i=0;i<32;++i)put64(legacy_payload,i==3?0xAABBCCDDU:0U);
 put64(legacy_payload,0x12340000U);put64(legacy_payload,0x1000U);put64(legacy_payload,7U);put64(legacy_payload,9U);
 put32(legacy_payload,0x12345678U);put64(legacy_payload,0x8000U);put32(legacy_payload,0xCAFEBABEU);
 std::uint64_t hash=1469598103934665603ULL;
 for(auto byte:legacy_payload){hash^=byte;hash*=1099511628211ULL;}
 const char* legacy_path="onix360_state_v1_legacy.bin";
 {std::ofstream out(legacy_path,std::ios::binary|std::ios::trunc);out.write("Onix360ST\0",8);
  auto write32=[&](std::uint32_t v){for(unsigned i=0;i<4;++i)out.put(static_cast<char>(v>>(8*i)));};
  auto write64=[&](std::uint64_t v){for(unsigned i=0;i<8;++i)out.put(static_cast<char>(v>>(8*i)));};
  write32(1);write64(0);write64(legacy_payload.size());write64(hash);
  out.write(reinterpret_cast<const char*>(legacy_payload.data()),static_cast<std::streamsize>(legacy_payload.size()));}
 state::Snapshot legacy;check(state::StateFile::load(legacy_path,legacy,&error),"loads legacy version 1 save state");
 check(legacy.cpu.gpr[3]==0xAABBCCDDU&&legacy.cpu.pc==0x12340000U&&legacy.cpu.fpscr==0xCAFEBABEU,
       "restores legacy v1 CPU fields while defaulting new context");
 std::remove(legacy_path);
 {FILE*f=std::fopen(path,"r+b");if(f){std::fseek(f,-1,SEEK_END);int v=std::fgetc(f);std::fseek(f,-1,SEEK_END);std::fputc(v^0xFF,f);std::fclose(f);}}
 state::Snapshot protected_destination;
 protected_destination.cpu.pc=0xABCDEF0123456789ULL;
 protected_destination.ram={0xAAU,0xBBU,0xCCU};
 check(!state::StateFile::load(path,protected_destination,&error),
       "rejects corrupted snapshot checksum");
 check(protected_destination.cpu.pc==0xABCDEF0123456789ULL &&
       protected_destination.ram==std::vector<std::uint8_t>{0xAAU,0xBBU,0xCCU},
       "failed load leaves the caller's existing snapshot unchanged");
 std::remove(path);return failures?EXIT_FAILURE:EXIT_SUCCESS;
}