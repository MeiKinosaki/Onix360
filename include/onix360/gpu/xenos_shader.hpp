#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include "onix360/gpu/xenos_scalar_alu.hpp"
#include <span>
#include "onix360/gpu/xenos_texture.hpp"

namespace onix360::gpu {

// Register-based vector shader IR used as the software execution target.
// This is deliberately not advertised as a native Xenos microcode decoder.
class XenosShaderProgram {
public:
    using Vec4=std::array<float,4>;
    enum class Opcode : std::uint8_t {
        Nop, Mov, Add, Mul, Mad, Min, Max, Dot3, Dot4, Reciprocal,
        ReciprocalSqrt, Saturate, Select, LoadConstant, TextureSample,
        Sub, CompareEqual, CompareGreater, Fraction, Floor, Truncate,
        ConditionalMove, Dot2Add, Exp2, Log2, ConditionalEqual,
        ConditionalGreater, CompareGreaterEqual, ExportColor, KillEqual, KillGreater, KillGreaterEqual, ExportDepth
    };
    struct Instruction {
        Opcode opcode{Opcode::Nop};
        std::uint8_t destination{}, source_a{}, source_b{}, source_c{};
        std::uint16_t constant_index{};
        std::uint8_t texture_slot{};
        std::array<std::uint8_t,4> swizzle{0,1,2,3};
        std::array<std::uint8_t,4> swizzle_b{0,1,2,3};
        std::array<std::uint8_t,4> swizzle_c{0,1,2,3};
        bool negate_a{false}, negate_b{false}, saturate{false};
        std::uint8_t write_mask{0x0F};
        bool export_color{false}, export_depth{false};
        // Optional co-issued scalar ALU operation. Operand register/component
        // resolution is explicit in the IR; native decoding must populate it
        // only for operand forms it has fully resolved.
        bool has_scalar_alu{false};
        XenosScalarAluOpcode scalar_opcode{XenosScalarAluOpcode::Adds};
        std::uint8_t scalar_destination{}, scalar_source_a{}, scalar_source_b{};
        std::uint8_t scalar_component_a{3U}, scalar_component_b{3U};
        bool scalar_negate_a{false};
        std::uint8_t scalar_write_mask{0x0F};
        bool scalar_predicate{true}, scalar_clamp{false};
    };
    enum class FlowOpcode : std::uint8_t {
        Alu, BranchZero, BranchNonZero, BranchBoolFalse, BranchBoolTrue,
        Jump, Call, Return, LoopBegin, LoopEnd, End
    };
    struct FlowInstruction {
        FlowOpcode opcode{FlowOpcode::End};
        std::uint32_t target{};
        std::uint32_t alu_index{};
        std::uint8_t predicate_register{};
        std::uint8_t predicate_component{};
        std::uint16_t loop_count{};
        std::uint8_t predicate_bool_index{};
    };
    struct FlowState {
        std::uint32_t pc{};
        std::uint32_t budget{65536};
        std::array<std::uint32_t,32> call_stack{};
        std::array<std::uint32_t,16> loop_start{};
        std::array<std::uint32_t,16> loop_end{};
        std::array<std::uint32_t,16> loop_remaining{};
        std::uint8_t call_depth{};
        std::uint8_t loop_depth{};
        bool ended{false};
    };
    struct State {
        std::array<Vec4,128> registers{};
        std::array<Vec4,256> constants{};
        std::array<bool,256> bool_constants{};
        std::array<const XenosTexture*,16> textures{};
        std::array<XenosTexture::Sampler,16> samplers{};
        std::uint32_t instruction_pointer{0};
        std::uint32_t instruction_budget{4096};
        // Xenos previous-scalar (ps) register starts at the LIT sentinel.
        float previous_scalar{-std::numeric_limits<float>::max()};
        Vec4 exported_color{};
        float exported_depth{1.0F};
        bool has_color_export{false};
        bool has_depth_export{false};
        bool fragment_killed{false};
    };
    // Load a guest BOOL-constant window into the shader state. The caller
    // resolves the native constant-bank base/addressing before calling this;
    // range checks prevent a partial update on invalid input.
    [[nodiscard]] static bool load_bool_constants(
        State& state,std::uint32_t first,
        std::span<const std::uint32_t> values) noexcept {
        if(values.empty()||first>=state.bool_constants.size()||
           values.size()>state.bool_constants.size()-first)
            return false;
        std::array<bool,256> updated=state.bool_constants;
        for(std::size_t i=0;i<values.size();++i){
            if(values[i]>1U)return false;
            updated[first+i]=values[i]!=0U;
        }
        state.bool_constants=updated;
        return true;
    }

    // Read canonical 32-bit BOOL constants from a guest-memory snapshot.
    // guest_base_address is the guest address represented by guest_memory[0].
    // The snapshot is read-only and all range/alignment checks happen before
    // the shader state is modified.
    [[nodiscard]] static bool load_bool_constants_from_guest_memory(
        State& state,std::span<const std::uint8_t> guest_memory,
        std::uint32_t guest_base_address,std::uint32_t guest_address,
        std::uint32_t first_constant,std::uint32_t count) noexcept {
        if(count==0U||first_constant>=state.bool_constants.size()||
           count>state.bool_constants.size()-first_constant||
           (guest_address&3U)!=0U||(guest_base_address&3U)!=0U||
           guest_address<guest_base_address)
            return false;
        const std::uint64_t offset=
            static_cast<std::uint64_t>(guest_address)-guest_base_address;
        const std::uint64_t byte_count=static_cast<std::uint64_t>(count)*4U;
        if(offset>guest_memory.size()||
           byte_count>guest_memory.size()-offset)
            return false;
        std::array<bool,256> updated=state.bool_constants;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=static_cast<std::size_t>(offset+
                static_cast<std::uint64_t>(i)*4U);
            const std::uint32_t value=
                static_cast<std::uint32_t>(guest_memory[at])|
                (static_cast<std::uint32_t>(guest_memory[at+1U])<<8U)|
                (static_cast<std::uint32_t>(guest_memory[at+2U])<<16U)|
                (static_cast<std::uint32_t>(guest_memory[at+3U])<<24U);
            if(value>1U)return false;
            updated[first_constant+i]=value!=0U;
        }
        state.bool_constants=updated;
        return true;
    }

    // Executes translated control-flow blocks while sharing the same
    // vector register file, constants, texture bindings and instruction budget.
    // The translator must preserve native EXEC/loop/call ordering when building
    // this stream; this is the runtime, not a raw 96-bit microcode decoder.
    [[nodiscard]] static bool execute_control_flow(
        std::span<const FlowInstruction> flow,
        std::span<const Instruction> alu, State& state,
        FlowState& flow_state, std::uint32_t maximum_steps=65536U) noexcept {
        // Invalid translated control flow must not partially mutate shader
        // registers or the call/loop stacks. Budget exhaustion is different:
        // it is a resumable yield, so progress is committed in that case.
        struct FlowTransaction {
            State& state_target;
            FlowState& flow_target;
            State state_snapshot;
            FlowState flow_snapshot;
            bool committed{false};
            FlowTransaction(State& state_value, FlowState& flow_value) noexcept
                : state_target(state_value), flow_target(flow_value),
                  state_snapshot(state_value), flow_snapshot(flow_value) {}
            ~FlowTransaction() noexcept {
                if (!committed) {
                    state_target = state_snapshot;
                    flow_target = flow_snapshot;
                }
            }
        } transaction(state, flow_state);
        if(flow.empty()||maximum_steps==0U||maximum_steps>1048576U||
           flow_state.pc>=flow.size()||flow_state.ended)return false;
        const auto budget=(std::min)(maximum_steps,flow_state.budget);
        if(budget==0U)return false;
        for(std::uint32_t step=0;step<budget;++step){
            if(flow_state.pc>=flow.size())return false;
            const auto current=flow_state.pc;
            const auto& op=flow[current];
            switch(op.opcode){
            case FlowOpcode::Alu:
                if(op.alu_index>=alu.size() ||
                   !execute_impl(alu,state,op.alu_index,1U,false))return false;
                ++flow_state.pc;
                break;
            case FlowOpcode::BranchZero:
            case FlowOpcode::BranchNonZero: {
                if(op.predicate_register>=state.registers.size()||
                   op.predicate_component>=4U||op.target>=flow.size())return false;
                const float value=state.registers[op.predicate_register]
                    [op.predicate_component];
                if(!std::isfinite(value))return false;
                const bool zero=value==0.0F;
                const bool take=op.opcode==FlowOpcode::BranchZero?zero:!zero;
                flow_state.pc=take?op.target:current+1U;
                break;
            }
            case FlowOpcode::BranchBoolFalse:
            case FlowOpcode::BranchBoolTrue: {
                if(op.predicate_bool_index>=state.bool_constants.size()||
                   op.target>=flow.size())return false;
                const bool value=state.bool_constants[op.predicate_bool_index];
                const bool take=op.opcode==FlowOpcode::BranchBoolTrue?value:!value;
                flow_state.pc=take?op.target:current+1U;
                break;
            }
            case FlowOpcode::Jump:
                if(op.target>=flow.size())return false;
                flow_state.pc=op.target;
                break;
            case FlowOpcode::Call:
                if(op.target>=flow.size()||
                   flow_state.call_depth>=flow_state.call_stack.size())return false;
                flow_state.call_stack[flow_state.call_depth++]=current+1U;
                flow_state.pc=op.target;
                break;
            case FlowOpcode::Return:
                if(flow_state.call_depth==0U)return false;
                flow_state.pc=flow_state.call_stack[--flow_state.call_depth];
                break;
            case FlowOpcode::LoopBegin:
                if(op.loop_count==0U||op.target<=current||
                   op.target>flow.size()||
                   flow_state.loop_depth>=flow_state.loop_start.size())return false;
                // target is the first instruction after the loop. Preserve it
                // per nesting level so LOOP_END exits the correct lexical block.
                flow_state.loop_start[flow_state.loop_depth]=current+1U;
                flow_state.loop_end[flow_state.loop_depth]=op.target;
                flow_state.loop_remaining[flow_state.loop_depth]=op.loop_count;
                ++flow_state.loop_depth;
                ++flow_state.pc;
                break;
            case FlowOpcode::LoopEnd:
                if(flow_state.loop_depth==0U)return false;
                if(flow_state.loop_remaining[flow_state.loop_depth-1U]==0U ||
                   flow_state.loop_end[flow_state.loop_depth-1U]>flow.size())return false;
                if(--flow_state.loop_remaining[flow_state.loop_depth-1U]!=0U)
                    flow_state.pc=flow_state.loop_start[flow_state.loop_depth-1U];
                else {
                    flow_state.pc=flow_state.loop_end[flow_state.loop_depth-1U];
                    --flow_state.loop_depth;
                }
                break;
            case FlowOpcode::End:
                flow_state.ended=true;
                flow_state.budget-=step+1U;
                transaction.committed=true;
                return true;
            default:return false;
            }
            if(flow_state.pc>=flow.size())return false;
        }
        flow_state.budget-=budget;
        transaction.committed=true; // resumable budget yield, not malformed code.
        return false;
    }

    struct FragmentInput {
        Vec4 color{1.0F,1.0F,1.0F,1.0F};
        Vec4 texcoord{};
        float reciprocal_w{1.0F};
        float depth{1.0F};
    };
    struct FragmentOutput {
        Vec4 color{};
        float depth{1.0F};
        bool discard{false};
    };
    // Executes a translated native pixel-shader control-flow stream. Native
    // PM4 loading supplies the flow and ALU tables; unsupported fetch-sequence
    // forms are rejected by the loader rather than being treated as ALU.
    [[nodiscard]] static bool execute_fragment_control_flow(
        std::span<const FlowInstruction> flow,
        std::span<const Instruction> alu,const FragmentInput& input,
        State& state,FragmentOutput& output,
        std::uint8_t color_register=0U,
        std::uint8_t texcoord_register=1U,
        std::uint8_t output_register=0U) noexcept {
        if(flow.empty()||alu.empty()||
           color_register>=state.registers.size()||
           texcoord_register>=state.registers.size()||
           output_register>=state.registers.size()||
           !std::isfinite(input.depth)||!std::isfinite(input.reciprocal_w)||
           input.reciprocal_w<=0.0F)
            return false;
        state.registers[color_register]=input.color;
        state.registers[texcoord_register]=input.texcoord;
        state.has_color_export=false;
        state.has_depth_export=false;
        state.fragment_killed=false;
        state.exported_color={};
        state.exported_depth=input.depth;
        state.instruction_budget=65536U;
        FlowState flow_state{};
        flow_state.budget=65536U;
        if(!execute_control_flow(flow,alu,state,flow_state,65536U)||
           !flow_state.ended)
            return false;
        FragmentOutput result{};
        result.color=state.has_color_export?state.exported_color:
            state.registers[output_register];
        result.discard=state.fragment_killed;
        result.depth=state.has_depth_export?state.exported_depth:input.depth;
        for(float channel:result.color)if(!std::isfinite(channel))return false;
        output=result;
        return true;
    }

    // Fragment-stage adapter: initializes conventional input registers,
    // executes the translated ALU/control-flow stream and returns a color
    // suitable for the framebuffer. Register mapping is explicit and can be
    // replaced by shader-export mapping when native export instructions land.
    [[nodiscard]] static bool execute_fragment(
        std::span<const Instruction> code,const FragmentInput& input,
        State& state,FragmentOutput& output,
        std::uint8_t color_register=0U,
        std::uint8_t texcoord_register=1U,
        std::uint8_t output_register=0U) noexcept {
        if(color_register>=state.registers.size()||
           texcoord_register>=state.registers.size()||
           output_register>=state.registers.size()||
           !std::isfinite(input.depth)||!std::isfinite(input.reciprocal_w)||
           input.reciprocal_w<=0.0F)return false;
        state.registers[color_register]=input.color;
        state.registers[texcoord_register]=input.texcoord;
        state.has_color_export=false;
        state.fragment_killed=false;
        state.exported_color={};
        if(!execute(code,state,0U,static_cast<std::uint32_t>(code.size())))
            return false;
        FragmentOutput result{};
        result.color=state.has_color_export?state.exported_color:
            state.registers[output_register];
        result.discard=state.fragment_killed;
        result.depth=state.has_depth_export?state.exported_depth:input.depth;
        for(float channel:result.color)if(!std::isfinite(channel))return false;
        output=result;
        return true;
    }

    [[nodiscard]] static bool execute(std::span<const Instruction> code,
        State& state,std::uint32_t entry,std::uint32_t count) noexcept {
        return execute_impl(code,state,entry,count,true);
    }

    // Use only when the caller owns a disposable State and discards it on
    // failure. This avoids a second full State snapshot in per-vertex execution.
    [[nodiscard]] static bool execute_discard_on_failure(
        std::span<const Instruction> code,State& state,
        std::uint32_t entry,std::uint32_t count) noexcept {
        return execute_impl(code,state,entry,count,false);
    }

    [[nodiscard]] static bool execute_impl(std::span<const Instruction> code,
        State& state,std::uint32_t entry,std::uint32_t count,
        bool transactional) noexcept {
        // A malformed translated program must not leave half-applied register,
        // export, kill, or scalar-PS state behind. Execute against a snapshot
        // and publish it only after the entire requested block succeeds.
        struct StateTransaction {
            State& target;
            std::optional<State> snapshot;
            bool committed{false};
            StateTransaction(State& value,bool enabled) noexcept
                : target(value) {
                if(enabled)snapshot.emplace(value);
            }
            ~StateTransaction() noexcept {
                if (!committed && snapshot) target = *snapshot;
            }
        } transaction(state,transactional);
        if(code.empty()||entry>=code.size()||count==0U||
           count>state.instruction_budget||count>65536U)return false;
        std::uint32_t pc=entry;
        for(std::uint32_t executed=0;executed<count;++executed){
            if(pc>=code.size())return false;
            const auto& ins=code[pc++];
            if(ins.destination>=state.registers.size()||
               ins.source_a>=state.registers.size()||
               ins.source_b>=state.registers.size()||
               ins.source_c>=state.registers.size()||
               (ins.write_mask&0xF0U)!=0U)return false;
            if(ins.has_scalar_alu &&
               (ins.scalar_destination>=state.registers.size()||
                ins.scalar_source_a>=state.registers.size()||
                ins.scalar_source_b>=state.registers.size()||
                ins.scalar_component_a>=4U||ins.scalar_component_b>=4U||
                (ins.scalar_write_mask&0xF0U)!=0U||
                !XenosScalarAlu::is_supported_opcode(ins.scalar_opcode)))
                return false;
            Vec4 a{},b{},c{},result{};
            for(std::size_t i=0;i<4U;++i){
                if(ins.swizzle[i]>=4U)return false;
                a[i]=state.registers[ins.source_a][ins.swizzle[i]];
                if(ins.swizzle_b[i]>=4U||ins.swizzle_c[i]>=4U)return false;
                b[i]=state.registers[ins.source_b][ins.swizzle_b[i]];
                c[i]=state.registers[ins.source_c][ins.swizzle_c[i]];
                if(ins.negate_a)a[i]=-a[i];
                if(ins.negate_b)b[i]=-b[i];
            }
            bool write_vector_result=true;
            switch(ins.opcode){
            case Opcode::Nop:
                write_vector_result=false;
                break;
            case Opcode::LoadConstant:
                if(ins.constant_index>=state.constants.size())return false;
                result=state.constants[ins.constant_index];
                break;
            case Opcode::TextureSample: {
                if(ins.texture_slot>=state.textures.size() ||
                   state.textures[ins.texture_slot]==nullptr)return false;
                if(!state.textures[ins.texture_slot]->sample(
                    a[0],a[1],b[0],state.samplers[ins.texture_slot],result))return false;
                break;
            }
            case Opcode::Mov:result=a;break;
            case Opcode::Add:for(int i=0;i<4;++i)result[i]=a[i]+b[i];break;
            case Opcode::Mul:for(int i=0;i<4;++i)result[i]=a[i]*b[i];break;
            case Opcode::Mad:for(int i=0;i<4;++i)result[i]=a[i]*b[i]+c[i];break;
            case Opcode::Min:for(int i=0;i<4;++i)result[i]=(std::min)(a[i],b[i]);break;
            case Opcode::Max:for(int i=0;i<4;++i)result[i]=(std::max)(a[i],b[i]);break;
            case Opcode::Dot3:{float d=0;for(int i=0;i<3;++i)d+=a[i]*b[i];result.fill(d);break;}
            case Opcode::Dot4:{float d=0;for(int i=0;i<4;++i)d+=a[i]*b[i];result.fill(d);break;}
            case Opcode::Reciprocal:for(int i=0;i<4;++i)result[i]=std::fabs(a[i])>1.0e-20F?1.0F/a[i]:0.0F;break;
            case Opcode::ReciprocalSqrt:for(int i=0;i<4;++i)result[i]=a[i]>0.0F?1.0F/std::sqrt(a[i]):0.0F;break;
            case Opcode::Saturate:for(int i=0;i<4;++i)result[i]=std::clamp(a[i],0.0F,1.0F);break;
            case Opcode::Select:for(int i=0;i<4;++i)result[i]=a[i]>=0.0F?b[i]:c[i];break;
            case Opcode::Sub:for(int i=0;i<4;++i)result[i]=a[i]-b[i];break;
            case Opcode::CompareEqual:for(int i=0;i<4;++i)result[i]=a[i]==b[i]?1.0F:0.0F;break;
            case Opcode::CompareGreater:for(int i=0;i<4;++i)result[i]=a[i]>b[i]?1.0F:0.0F;break;
            case Opcode::CompareGreaterEqual:for(int i=0;i<4;++i)result[i]=a[i]>=b[i]?1.0F:0.0F;break;
            case Opcode::Fraction:for(int i=0;i<4;++i)result[i]=a[i]-std::floor(a[i]);break;
            case Opcode::Floor:for(int i=0;i<4;++i)result[i]=std::floor(a[i]);break;
            case Opcode::Truncate:for(int i=0;i<4;++i)result[i]=std::trunc(a[i]);break;
            case Opcode::ConditionalMove:
                for(int i=0;i<4;++i)result[i]=a[i]>=0.0F?b[i]:c[i];break;
            case Opcode::ConditionalEqual:
                for(int i=0;i<4;++i)result[i]=a[i]==0.0F?b[i]:c[i];break;
            case Opcode::ConditionalGreater:
                for(int i=0;i<4;++i)result[i]=a[i]>0.0F?b[i]:c[i];break;
            case Opcode::Dot2Add:{
                const float d=a[0]*b[0]+a[1]*b[1]+c[0];result.fill(d);break;}
            case Opcode::Exp2:for(int i=0;i<4;++i)result[i]=std::exp2(a[i]);break;
            case Opcode::Log2:for(int i=0;i<4;++i)
                result[i]=a[i]>0.0F?std::log2(a[i]):-126.0F;break;
            case Opcode::ExportColor: {
                auto exported=state.exported_color;
                for(unsigned component=0;component<4U;++component)
                    if((ins.write_mask&(1U<<component))!=0U)
                        exported[component]=a[component];
                state.exported_color=exported;
                state.has_color_export=true;
                write_vector_result=false;
                break;
            }
            case Opcode::ExportDepth:
                if((ins.write_mask&1U)!=0U){
                    state.exported_depth=a[0];
                    state.has_depth_export=true;
                }
                write_vector_result=false;
                break;
            case Opcode::KillEqual:
                state.fragment_killed=false;
                for(int i=0;i<4;++i)state.fragment_killed|=
                    (a[i]==b[i]);
                result=a;break;
            case Opcode::KillGreater:
                state.fragment_killed=false;
                for(int i=0;i<4;++i)state.fragment_killed|=
                    (a[i]>b[i]);
                result=a;break;
            case Opcode::KillGreaterEqual:
                state.fragment_killed=false;
                for(int i=0;i<4;++i)state.fragment_killed|=
                    (a[i]>=b[i]);
                result=a;break;
            default:return false;
            }
            for(float value:result)if(!std::isfinite(value))return false;
            if(ins.saturate)for(float& value:result)value=std::clamp(value,0.0F,1.0F);
            if(ins.export_color){
                auto exported=state.exported_color;
                for(unsigned component=0;component<4U;++component)
                    if((ins.write_mask&(1U<<component))!=0U)
                        exported[component]=result[component];
                state.exported_color=exported;
                state.has_color_export=true;
            }
            if(ins.export_depth&&(ins.write_mask&1U)!=0U){
                state.exported_depth=result[0];
                state.has_depth_export=true;
            }
            if(ins.has_scalar_alu){
                auto scalar_destination=state.registers[ins.scalar_destination];
                if(!XenosScalarAlu::execute(
                    ins.scalar_opcode,
                    ins.scalar_negate_a
                        ? -state.registers[ins.scalar_source_a][ins.scalar_component_a]
                        : state.registers[ins.scalar_source_a][ins.scalar_component_a],
                    state.registers[ins.scalar_source_b][ins.scalar_component_b],
                    ins.scalar_predicate,ins.scalar_clamp,ins.scalar_write_mask,
                    scalar_destination,state.previous_scalar))
                    return false;
                state.registers[ins.scalar_destination]=scalar_destination;
            }
            if(write_vector_result){
                for(std::size_t i=0;i<4U;++i)
                    if((ins.write_mask&(1U<<i))!=0U)
                        state.registers[ins.destination][i]=result[i];
            }
        }
        state.instruction_pointer=pc;
        state.instruction_budget-=count;
        transaction.committed=true;
        return true;
    }
};
} // namespace onix360::gpu
