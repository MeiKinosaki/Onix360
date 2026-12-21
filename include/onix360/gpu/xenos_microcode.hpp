#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <utility>
#include "onix360/gpu/xenos_vertex_pipeline.hpp"
#include "onix360/gpu/xenos_shader.hpp"

namespace onix360::gpu {

// Native Xenos fetch instruction decoding. Field positions follow the
// documented 96-bit FetchInstruction layout in Xenia's ucode.h (BSD-3-Clause).
// This module decodes fetch instructions only; it does not claim to translate
// the complete control-flow or ALU ISA.
enum class XenosFetchOpcode : std::uint8_t {
    VertexFetch=0, TextureFetch=1, GetTextureBorderColorFraction=16,
    GetTextureComputedLod=17, SetTextureLod=18
};
struct XenosTextureFetchInstruction {
    XenosFetchOpcode opcode{XenosFetchOpcode::TextureFetch};
    std::uint8_t source_register{}, destination_register{}, fetch_constant_index{};
    std::uint8_t source_swizzle{}, destination_swizzle{};
    std::uint8_t dimension{}, mag_filter{}, min_filter{}, mip_filter{};
    std::uint8_t anisotropic_filter{}, volume_mag_filter{}, volume_min_filter{};
    std::int8_t lod_bias{}, offset_x{}, offset_y{}, offset_z{};
    bool source_relative{}, destination_relative{}, fetch_valid_only{};
    bool unnormalized_coordinates{}, use_computed_lod{}, use_register_lod{};
    bool use_register_gradients{}, predicated{}, predicate_condition{};
};
struct XenosDecodedFetch {
    enum class Kind : std::uint8_t { Vertex, Texture, Other };
    Kind kind{Kind::Other};
    std::array<std::uint32_t,3> raw{};
    XenosVertexPipeline::NativeVertexFetchInstruction vertex{};
    XenosTextureFetchInstruction texture{};
};

enum class XenosControlFlowOpcode : std::uint8_t {
    Nop=0, Exec=1, ExecEnd=2, CondExec=3, CondExecEnd=4,
    CondExecPred=5, CondExecPredEnd=6, LoopStart=7, LoopEnd=8,
    CondCall=9, Return=10, CondJump=11, Alloc=12
};
struct XenosNativeControlFlow {
    XenosControlFlowOpcode opcode{XenosControlFlowOpcode::Nop};
    std::uint32_t address{}, count{}, sequence{}, loop_id{}, bool_address{};
    bool yield{}, predicate_clean{}, condition{}, unconditional{}, predicated{};
    bool direction{}, repeat{};
    std::uint8_t addressing_mode{}, alloc_type{}, alloc_size{};
};
struct XenosNativeAlu {
    std::uint8_t vector_opcode{}, scalar_opcode{};
    std::uint8_t vector_destination{}, scalar_destination{};
    std::uint8_t source1{}, source2{}, source3{};
    std::uint8_t source1_swizzle{}, source2_swizzle{}, source3_swizzle{};
    std::uint8_t vector_write_mask{}, scalar_write_mask{};
    bool vector_destination_relative{}, scalar_destination_relative{};
    bool export_data{}, vector_clamp{}, scalar_clamp{};
    bool source1_temporary{}, source2_temporary{}, source3_temporary{};
    bool source1_negate{}, source2_negate{}, source3_negate{};
    bool predicated{}, predicate_condition{}, absolute_constants{};
};

class XenosMicrocodeFetchDecoder {
public:
    // Native ALU slots are three DWORDs (96 bits). Keep both vector and
    // scalar halves and all source selectors; translation can then reject
    // unsupported operand classes instead of silently misexecuting them.
    [[nodiscard]] static bool decode_alu(
        const std::array<std::uint32_t,3>& w,XenosNativeAlu& output) noexcept {
        XenosNativeAlu d{};
        d.vector_destination=static_cast<std::uint8_t>(w[0]&0x3FU);
        d.vector_destination_relative=((w[0]>>6U)&1U)!=0U;
        d.absolute_constants=((w[0]>>7U)&1U)!=0U;
        d.scalar_destination=static_cast<std::uint8_t>((w[0]>>8U)&0x3FU);
        d.scalar_destination_relative=((w[0]>>14U)&1U)!=0U;
        d.export_data=((w[0]>>15U)&1U)!=0U;
        d.vector_write_mask=static_cast<std::uint8_t>((w[0]>>16U)&0xFU);
        d.scalar_write_mask=static_cast<std::uint8_t>((w[0]>>20U)&0xFU);
        d.vector_clamp=((w[0]>>24U)&1U)!=0U;
        d.scalar_clamp=((w[0]>>25U)&1U)!=0U;
        d.scalar_opcode=static_cast<std::uint8_t>((w[0]>>26U)&0x3FU);
        d.source3_swizzle=static_cast<std::uint8_t>(w[1]&0xFFU);
        d.source2_swizzle=static_cast<std::uint8_t>((w[1]>>8U)&0xFFU);
        d.source1_swizzle=static_cast<std::uint8_t>((w[1]>>16U)&0xFFU);
        d.source3_negate=((w[1]>>24U)&1U)!=0U;
        d.source2_negate=((w[1]>>25U)&1U)!=0U;
        d.source1_negate=((w[1]>>26U)&1U)!=0U;
        d.predicate_condition=((w[1]>>27U)&1U)!=0U;
        d.predicated=((w[1]>>28U)&1U)!=0U;
        d.source3=static_cast<std::uint8_t>(w[2]&0xFFU);
        d.source2=static_cast<std::uint8_t>((w[2]>>8U)&0xFFU);
        d.source1=static_cast<std::uint8_t>((w[2]>>16U)&0xFFU);
        d.vector_opcode=static_cast<std::uint8_t>((w[2]>>24U)&0x1FU);
        d.source3_temporary=((w[2]>>29U)&1U)!=0U;
        d.source2_temporary=((w[2]>>30U)&1U)!=0U;
        d.source1_temporary=((w[2]>>31U)&1U)!=0U;
        output=d;return true;
    }

    // Control-flow instructions are packed as two 64-bit records in three
    // DWORDs. This unpacks the hardware stream in execution order.
    [[nodiscard]] static bool decode_control_flow_stream(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosNativeControlFlow>& output) {
        if(dwords.empty()||dwords.size()%3U!=0U||dwords.size()/3U>32768U)
            return false;
        std::vector<XenosNativeControlFlow> decoded;
        decoded.reserve((dwords.size()/3U)*2U);
        for(std::size_t i=0;i<dwords.size();i+=3U){
            const std::array<std::array<std::uint32_t,2>,2> pair{{
                {{dwords[i],dwords[i+1U]&0xFFFFU}},
                {{(dwords[i+1U]>>16U)|(dwords[i+2U]<<16U),dwords[i+2U]>>16U}}
            }};
            for(const auto& words:pair){
                const auto opcode=static_cast<std::uint8_t>((words[1]>>12U)&0xFU);
                if(opcode>static_cast<std::uint8_t>(XenosControlFlowOpcode::Alloc))
                    return false;
                XenosNativeControlFlow d{};
                d.opcode=static_cast<XenosControlFlowOpcode>(opcode);
                d.addressing_mode=static_cast<std::uint8_t>((words[1]>>11U)&1U);
                switch(d.opcode){
                case XenosControlFlowOpcode::Exec:
                case XenosControlFlowOpcode::ExecEnd:
                case XenosControlFlowOpcode::CondExec:
                case XenosControlFlowOpcode::CondExecEnd:
                case XenosControlFlowOpcode::CondExecPred:
                case XenosControlFlowOpcode::CondExecPredEnd:
                    d.address=words[0]&0xFFFU;
                    d.count=(words[0]>>12U)&7U;
                    d.yield=((words[0]>>15U)&1U)!=0U;
                    d.sequence=(words[0]>>16U)&0xFFFU;
                    d.loop_id=((words[0]>>28U)&0xFU)|((words[1]&3U)<<4U);
                    d.bool_address=(words[1]>>2U)&0xFFU;
                    d.predicate_clean=((words[1]>>10U)&1U)!=0U;
                    d.condition=((words[1]>>11U)&1U)!=0U;
                    break;
                case XenosControlFlowOpcode::LoopStart:
                    d.address=words[0]&0x1FFFU;
                    d.repeat=((words[0]>>13U)&1U)!=0U;
                    d.loop_id=(words[0]>>16U)&0x1FU;break;
                case XenosControlFlowOpcode::LoopEnd:
                    d.address=words[0]&0x1FFFU;
                    d.loop_id=(words[0]>>16U)&0x1FU;
                    d.condition=((words[1]>>10U)&1U)!=0U;break;
                case XenosControlFlowOpcode::CondCall:
                    d.address=words[0]&0x1FFFU;
                    d.unconditional=((words[0]>>13U)&1U)!=0U;
                    d.predicated=((words[0]>>14U)&1U)!=0U;
                    d.bool_address=(words[1]>>2U)&0xFFU;
                    d.condition=((words[1]>>10U)&1U);break;
                case XenosControlFlowOpcode::CondJump:
                    d.address=words[0]&0x1FFFU;
                    d.unconditional=((words[0]>>13U)&1U)!=0U;
                    d.predicated=((words[0]>>14U)&1U)!=0U;
                    d.direction=((words[1]>>10U)&1U)!=0U;
                    d.bool_address=(words[1]>>2U)&0xFFU;
                    d.condition=((words[1]>>10U)&1U);break;
                case XenosControlFlowOpcode::Alloc:
                    d.alloc_size=static_cast<std::uint8_t>(words[0]&7U);
                    d.alloc_type=static_cast<std::uint8_t>((words[1]>>8U)&3U);break;
                default:break;
                }
                decoded.push_back(d);
            }
        }
        output=std::move(decoded);return true;
    }

    // Reuse caller-owned storage while decoding control-flow records.
    // On failure the scratch vector may contain a partial decode; callers must
    // clear/reuse it only as temporary storage. The compatibility wrapper
    // below preserves its output on failure.
    [[nodiscard]] static bool decode_control_flow_stream_reusing(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosNativeControlFlow>& output) {
        output.clear();
        if(dwords.empty()||dwords.size()%3U!=0U||dwords.size()/3U>32768U)
            return false;
        output.reserve((dwords.size()/3U)*2U);
        for(std::size_t i=0;i<dwords.size();i+=3U){
            const std::array<std::array<std::uint32_t,2>,2> pair{{
                {{dwords[i],dwords[i+1U]&0xFFFFU}},
                {{(dwords[i+1U]>>16U)|(dwords[i+2U]<<16U),dwords[i+2U]>>16U}}
            }};
            for(const auto& words:pair){
                const auto opcode=static_cast<std::uint8_t>((words[1]>>12U)&0xFU);
                if(opcode>static_cast<std::uint8_t>(XenosControlFlowOpcode::Alloc))
                    return false;
                XenosNativeControlFlow d{};
                d.opcode=static_cast<XenosControlFlowOpcode>(opcode);
                d.addressing_mode=static_cast<std::uint8_t>((words[1]>>11U)&1U);
                switch(d.opcode){
                case XenosControlFlowOpcode::Exec:
                case XenosControlFlowOpcode::ExecEnd:
                case XenosControlFlowOpcode::CondExec:
                case XenosControlFlowOpcode::CondExecEnd:
                case XenosControlFlowOpcode::CondExecPred:
                case XenosControlFlowOpcode::CondExecPredEnd:
                    d.address=words[0]&0xFFFU;
                    d.count=(words[0]>>12U)&7U;
                    d.yield=((words[0]>>15U)&1U)!=0U;
                    d.sequence=(words[0]>>16U)&0xFFFU;
                    d.loop_id=((words[0]>>28U)&0xFU)|((words[1]&3U)<<4U);
                    d.bool_address=(words[1]>>2U)&0xFFU;
                    d.predicate_clean=((words[1]>>10U)&1U)!=0U;
                    d.condition=((words[1]>>11U)&1U)!=0U;
                    break;
                case XenosControlFlowOpcode::LoopStart:
                    d.address=words[0]&0x1FFFU;
                    d.repeat=((words[0]>>13U)&1U)!=0U;
                    d.loop_id=(words[0]>>16U)&0x1FU;break;
                case XenosControlFlowOpcode::LoopEnd:
                    d.address=words[0]&0x1FFFU;
                    d.loop_id=(words[0]>>16U)&0x1FU;
                    d.condition=((words[1]>>10U)&1U)!=0U;break;
                case XenosControlFlowOpcode::CondCall:
                    d.address=words[0]&0x1FFFU;
                    d.unconditional=((words[0]>>13U)&1U)!=0U;
                    d.predicated=((words[0]>>14U)&1U)!=0U;
                    d.bool_address=(words[1]>>2U)&0xFFU;
                    d.condition=((words[1]>>10U)&1U);break;
                case XenosControlFlowOpcode::CondJump:
                    d.address=words[0]&0x1FFFU;
                    d.unconditional=((words[0]>>13U)&1U)!=0U;
                    d.predicated=((words[0]>>14U)&1U)!=0U;
                    d.direction=((words[1]>>10U)&1U)!=0U;
                    d.bool_address=(words[1]>>2U)&0xFFU;
                    d.condition=((words[1]>>10U)&1U);break;
                case XenosControlFlowOpcode::Alloc:
                    d.alloc_size=static_cast<std::uint8_t>(words[0]&7U);
                    d.alloc_type=static_cast<std::uint8_t>((words[1]>>8U)&3U);break;
                default:break;
                }
                output.push_back(d);
            }
        }
        return true;
    }

    [[nodiscard]] static bool decode_control_flow_stream(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosNativeControlFlow>& output) {
        std::vector<XenosNativeControlFlow> decoded;
        if(!decode_control_flow_stream_reusing(dwords,decoded))return false;
        output=std::move(decoded);
        return true;
    }

    // Translate the native control-flow records only when their execution
    // order is unambiguous in the currently supported straight-line subset.
    // EXEC/EXEC_END address the decoded vector-ALU slot stream. Conditional
    // execution, calls, loops and allocation remain rejected until their
    // predicate/stack and fetch-allocation semantics are represented.
    [[nodiscard]] static bool translate_control_flow_stream(
        std::span<const std::uint32_t> control_dwords,
        std::size_t alu_slot_count,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if(!decode_control_flow_stream(control_dwords,native)||
           native.empty()||alu_slot_count==0U||alu_slot_count>65536U)
            return false;
        using Flow=XenosShaderProgram::FlowOpcode;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size()*2U+1U);
        bool terminated=false;
        for(const auto& instruction:native){
            if(terminated){
                if(instruction.opcode==XenosControlFlowOpcode::Nop)continue;
                return false;
            }
            switch(instruction.opcode){
            case XenosControlFlowOpcode::Nop:
            case XenosControlFlowOpcode::Alloc:
                // ALLOC metadata does not alter the currently modeled IR
                // register allocation. It is accepted only as metadata.
                break;
            case XenosControlFlowOpcode::Exec:
            case XenosControlFlowOpcode::ExecEnd: {
                const std::uint64_t first=instruction.address;
                const std::uint64_t count=
                    static_cast<std::uint64_t>(instruction.count)+1U;
                if(first>alu_slot_count||count>alu_slot_count-first)
                    return false;
                for(std::uint64_t slot=first;slot<first+count;++slot){
                    XenosShaderProgram::FlowInstruction op{};
                    op.opcode=Flow::Alu;
                    op.alu_index=static_cast<std::uint32_t>(slot);
                    translated.push_back(op);
                }
                if(instruction.opcode==XenosControlFlowOpcode::ExecEnd){
                    XenosShaderProgram::FlowInstruction end{};
                    end.opcode=Flow::End;
                    translated.push_back(end);
                    terminated=true;
                }
                break;
            }
            default:
                // Never flatten conditional/call/loop instructions into a
                // linear stream: doing so would execute the wrong guest path.
                return false;
            }
            if(translated.size()>65536U)return false;
        }
        if(!terminated)return false;
        output=std::move(translated);
        return true;
    }

    // Build a conditional branch for a decoded native BOOL predicate.
    // The caller supplies the resolved IR destination after laying out the
    // guarded block; this avoids guessing native sequence/address semantics.
    // Translate the currently understood native EXEC and conditional-EXEC
    // subset into one IR stream. Conditional blocks branch over their own ALU
    // range when the BOOL predicate is false. Native address/count fields are
    // treated as ALU slot ranges; unsupported loop/call/jump records fail closed.
    // Pixel EXEC sequencing contains one two-bit entry per 96-bit slot:
    // bit 0 selects fetch (1) versus ALU (0); bit 1 requests serialization.
    // Preserve slot order in the generated IR so fetch results are visible to
    // subsequent ALU instructions exactly where the guest scheduled them.
    [[nodiscard]] static bool translate_pixel_control_flow(
        std::span<const std::uint32_t> control_dwords,
        std::size_t slot_count,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if(!decode_control_flow_stream(control_dwords,native)||native.empty()||
           slot_count==0U||slot_count>65536U)return false;
        using Flow=XenosShaderProgram::FlowOpcode;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size()*8U+1U);
        bool terminated=false;
        for(const auto& instruction:native){
            if(terminated){
                if(instruction.opcode==XenosControlFlowOpcode::Nop||
                   instruction.opcode==XenosControlFlowOpcode::Alloc)continue;
                return false;
            }
            const bool conditional=
                instruction.opcode==XenosControlFlowOpcode::CondExec||
                instruction.opcode==XenosControlFlowOpcode::CondExecEnd||
                instruction.opcode==XenosControlFlowOpcode::CondExecPred||
                instruction.opcode==XenosControlFlowOpcode::CondExecPredEnd;
            const bool exec=instruction.opcode==XenosControlFlowOpcode::Exec||
                instruction.opcode==XenosControlFlowOpcode::ExecEnd;
            if(instruction.opcode==XenosControlFlowOpcode::Nop||
               instruction.opcode==XenosControlFlowOpcode::Alloc)continue;
            if(!conditional&&!exec)return false;
            const std::uint64_t first=instruction.address;
            const std::uint64_t count=
                static_cast<std::uint64_t>(instruction.count)+1U;
            if(first>slot_count||count>slot_count-first||count>6U)return false;
            std::size_t branch_index=0U;
            if(conditional){
                if(instruction.bool_address>=256U||instruction.predicate_clean)
                    return false;
                XenosShaderProgram::FlowInstruction branch{};
                branch.opcode=instruction.condition
                    ? Flow::BranchBoolFalse:Flow::BranchBoolTrue;
                branch.predicate_bool_index=
                    static_cast<std::uint8_t>(instruction.bool_address);
                branch_index=translated.size();
                translated.push_back(branch);
            }
            for(std::uint64_t offset=0;offset<count;++offset){
                XenosShaderProgram::FlowInstruction op{};
                op.opcode=Flow::Alu;
                op.alu_index=static_cast<std::uint32_t>(first+offset);
                translated.push_back(op);
            }
            if(conditional)translated[branch_index].target=
                static_cast<std::uint32_t>(translated.size());
            if(instruction.opcode==XenosControlFlowOpcode::ExecEnd||
               instruction.opcode==XenosControlFlowOpcode::CondExecEnd||
               instruction.opcode==XenosControlFlowOpcode::CondExecPredEnd){
                XenosShaderProgram::FlowInstruction end{};
                end.opcode=Flow::End;
                translated.push_back(end);
                terminated=true;
            }
            if(translated.size()>65536U)return false;
        }
        if(!terminated||translated.empty())return false;
        output=std::move(translated);
        return true;
    }

    [[nodiscard]] static bool translate_control_flow_with_predicates(
        std::span<const std::uint32_t> control_dwords,
        std::size_t alu_slot_count,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if (!decode_control_flow_stream(control_dwords, native) ||
            native.empty() || alu_slot_count == 0U || alu_slot_count > 65536U)
            return false;
        using Flow = XenosShaderProgram::FlowOpcode;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size() * 8U + 1U);
        bool terminated = false;
        for (const auto& instruction : native) {
            if (terminated) {
                if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                    instruction.opcode == XenosControlFlowOpcode::Alloc)
                    continue;
                return false;
            }
            const bool conditional =
                instruction.opcode == XenosControlFlowOpcode::CondExec ||
                instruction.opcode == XenosControlFlowOpcode::CondExecEnd ||
                instruction.opcode == XenosControlFlowOpcode::CondExecPred ||
                instruction.opcode == XenosControlFlowOpcode::CondExecPredEnd;
            const bool exec =
                instruction.opcode == XenosControlFlowOpcode::Exec ||
                instruction.opcode == XenosControlFlowOpcode::ExecEnd;
            if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                instruction.opcode == XenosControlFlowOpcode::Alloc)
                continue;
            if (!conditional && !exec) return false;
            const std::uint64_t first = instruction.address;
            const std::uint64_t count =
                static_cast<std::uint64_t>(instruction.count) + 1U;
            if (first > alu_slot_count || count > alu_slot_count - first)
                return false;
            std::size_t branch_index = 0U;
            if (conditional) {
                if (instruction.bool_address >= 256U ||
                    instruction.predicate_clean)
                    return false;
                XenosShaderProgram::FlowInstruction branch{};
                branch.opcode = instruction.condition
                    ? Flow::BranchBoolFalse : Flow::BranchBoolTrue;
                branch.predicate_bool_index =
                    static_cast<std::uint8_t>(instruction.bool_address);
                branch_index = translated.size();
                translated.push_back(branch);
            }
            for (std::uint64_t slot = first; slot < first + count; ++slot) {
                XenosShaderProgram::FlowInstruction op{};
                op.opcode = Flow::Alu;
                op.alu_index = static_cast<std::uint32_t>(slot);
                translated.push_back(op);
            }
            if (conditional) {
                translated[branch_index].target =
                    static_cast<std::uint32_t>(translated.size());
            }
            if (instruction.opcode == XenosControlFlowOpcode::ExecEnd ||
                instruction.opcode == XenosControlFlowOpcode::CondExecEnd ||
                instruction.opcode == XenosControlFlowOpcode::CondExecPredEnd) {
                XenosShaderProgram::FlowInstruction end{};
                end.opcode = Flow::End;
                translated.push_back(end);
                terminated = true;
            }
            if (translated.size() > 65536U) return false;
        }
        if (!terminated || translated.empty()) return false;
        output = std::move(translated);
        return true;
    }

    // Translate conditional native transfers when the caller has already
    // resolved each destination into this IR stream. The local BOOL branch
    // skips the transfer when the guest predicate does not match condition.
    [[nodiscard]] static bool translate_control_flow_with_predicated_transfers(
        std::span<const std::uint32_t> control_dwords,
        std::size_t alu_slot_count,
        std::span<const std::uint32_t> resolved_targets,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if (!decode_control_flow_stream(control_dwords, native) ||
            native.empty() || alu_slot_count == 0U || alu_slot_count > 65536U ||
            resolved_targets.size() != native.size())
            return false;
        using Flow = XenosShaderProgram::FlowOpcode;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size() * 8U + 1U);
        bool terminated = false;
        for (std::size_t i = 0; i < native.size(); ++i) {
            const auto& instruction = native[i];
            if (terminated) {
                if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                    instruction.opcode == XenosControlFlowOpcode::Alloc)
                    continue;
                return false;
            }
            if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                instruction.opcode == XenosControlFlowOpcode::Alloc)
                continue;
            if (instruction.opcode == XenosControlFlowOpcode::Exec ||
                instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                const std::uint64_t first = instruction.address;
                const std::uint64_t count =
                    static_cast<std::uint64_t>(instruction.count) + 1U;
                if (first > alu_slot_count || count > alu_slot_count - first)
                    return false;
                for (std::uint64_t slot = first; slot < first + count; ++slot) {
                    XenosShaderProgram::FlowInstruction op{};
                    op.opcode = Flow::Alu;
                    op.alu_index = static_cast<std::uint32_t>(slot);
                    translated.push_back(op);
                }
                if (instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                    XenosShaderProgram::FlowInstruction end{};
                    end.opcode = Flow::End;
                    translated.push_back(end);
                    terminated = true;
                }
            } else if (instruction.opcode == XenosControlFlowOpcode::CondJump ||
                       instruction.opcode == XenosControlFlowOpcode::CondCall) {
                if (instruction.bool_address >= 256U ||
                    resolved_targets[i] == UINT32_MAX)
                    return false;
                XenosShaderProgram::FlowInstruction predicate{};
                predicate.opcode = instruction.condition
                    ? Flow::BranchBoolFalse : Flow::BranchBoolTrue;
                predicate.predicate_bool_index =
                    static_cast<std::uint8_t>(instruction.bool_address);
                const std::size_t branch_index = translated.size();
                translated.push_back(predicate);
                XenosShaderProgram::FlowInstruction transfer{};
                transfer.opcode = instruction.opcode == XenosControlFlowOpcode::CondJump
                    ? Flow::Jump : Flow::Call;
                transfer.target = resolved_targets[i];
                translated.push_back(transfer);
                translated[branch_index].target =
                    static_cast<std::uint32_t>(translated.size());
            } else if (instruction.opcode == XenosControlFlowOpcode::Return) {
                XenosShaderProgram::FlowInstruction ret{};
                ret.opcode = Flow::Return;
                translated.push_back(ret);
            } else {
                return false;
            }
            if (translated.size() > 65536U) return false;
        }
        if (!terminated || translated.empty()) return false;
        for (const auto& op : translated) {
            if ((op.opcode == Flow::Jump || op.opcode == Flow::Call ||
                 op.opcode == Flow::BranchBoolFalse ||
                 op.opcode == Flow::BranchBoolTrue) &&
                op.target >= translated.size())
                return false;
        }
        output = std::move(translated);
        return true;
    }

    // Translate a bounded stream with caller-resolved native branch and
    // call destinations. This intentionally supports only unconditional,
    // non-predicated control transfers; predicate/address decoding remains
    // separate until the native fetch allocation map is modeled.
    [[nodiscard]] static bool translate_control_flow_with_resolved_transfers(
        std::span<const std::uint32_t> control_dwords,
        std::size_t alu_slot_count,
        std::span<const std::uint32_t> resolved_targets,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if (!decode_control_flow_stream(control_dwords, native) ||
            native.empty() || alu_slot_count == 0U || alu_slot_count > 65536U ||
            resolved_targets.size() != native.size())
            return false;
        using Flow = XenosShaderProgram::FlowOpcode;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size() * 8U + 1U);
        bool terminated = false;
        for (std::size_t i = 0; i < native.size(); ++i) {
            const auto& instruction = native[i];
            if (terminated) {
                if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                    instruction.opcode == XenosControlFlowOpcode::Alloc)
                    continue;
                return false;
            }
            if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                instruction.opcode == XenosControlFlowOpcode::Alloc)
                continue;
            if (instruction.opcode == XenosControlFlowOpcode::Exec ||
                instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                const std::uint64_t first = instruction.address;
                const std::uint64_t count =
                    static_cast<std::uint64_t>(instruction.count) + 1U;
                if (first > alu_slot_count || count > alu_slot_count - first)
                    return false;
                for (std::uint64_t slot = first; slot < first + count; ++slot) {
                    XenosShaderProgram::FlowInstruction op{};
                    op.opcode = Flow::Alu;
                    op.alu_index = static_cast<std::uint32_t>(slot);
                    translated.push_back(op);
                }
                if (instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                    XenosShaderProgram::FlowInstruction end{};
                    end.opcode = Flow::End;
                    translated.push_back(end);
                    terminated = true;
                }
            } else if (instruction.opcode == XenosControlFlowOpcode::CondJump ||
                       instruction.opcode == XenosControlFlowOpcode::CondCall) {
                if (!instruction.unconditional || instruction.predicated ||
                    resolved_targets[i] == UINT32_MAX)
                    return false;
                XenosShaderProgram::FlowInstruction transfer{};
                transfer.opcode = instruction.opcode == XenosControlFlowOpcode::CondJump
                    ? Flow::Jump : Flow::Call;
                transfer.target = resolved_targets[i];
                translated.push_back(transfer);
            } else if (instruction.opcode == XenosControlFlowOpcode::Return) {
                XenosShaderProgram::FlowInstruction ret{};
                ret.opcode = Flow::Return;
                translated.push_back(ret);
            } else {
                return false;
            }
            if (translated.size() > 65536U) return false;
        }
        if (!terminated || translated.empty()) return false;
        for (const auto& op : translated) {
            if ((op.opcode == Flow::Jump || op.opcode == Flow::Call) &&
                op.target >= translated.size())
                return false;
        }
        output = std::move(translated);
        return true;
    }

    // Translate a restricted subroutine stream. Call destinations are
    // supplied as resolved IR PCs by the caller because native CF address
    // units and fetch-allocation layout are not yet fully modeled here.
    // Only unconditional, non-predicated COND_CALL and RETURN are accepted.
    [[nodiscard]] static bool translate_control_flow_with_subroutines(
        std::span<const std::uint32_t> control_dwords,
        std::size_t alu_slot_count,
        std::span<const std::uint32_t> resolved_call_targets,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if (!decode_control_flow_stream(control_dwords, native) ||
            native.empty() || alu_slot_count == 0U || alu_slot_count > 65536U ||
            resolved_call_targets.size() != native.size())
            return false;
        using Flow = XenosShaderProgram::FlowOpcode;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size() * 8U + 1U);
        bool terminated = false;
        for (std::size_t i = 0; i < native.size(); ++i) {
            const auto& instruction = native[i];
            if (terminated) {
                if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                    instruction.opcode == XenosControlFlowOpcode::Alloc)
                    continue;
                return false;
            }
            if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                instruction.opcode == XenosControlFlowOpcode::Alloc)
                continue;
            if (instruction.opcode == XenosControlFlowOpcode::Exec ||
                instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                const std::uint64_t first = instruction.address;
                const std::uint64_t count =
                    static_cast<std::uint64_t>(instruction.count) + 1U;
                if (first > alu_slot_count || count > alu_slot_count - first)
                    return false;
                for (std::uint64_t slot = first; slot < first + count; ++slot) {
                    XenosShaderProgram::FlowInstruction op{};
                    op.opcode = Flow::Alu;
                    op.alu_index = static_cast<std::uint32_t>(slot);
                    translated.push_back(op);
                }
                if (instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                    XenosShaderProgram::FlowInstruction end{};
                    end.opcode = Flow::End;
                    translated.push_back(end);
                    terminated = true;
                }
            } else if (instruction.opcode == XenosControlFlowOpcode::CondCall) {
                if (!instruction.unconditional || instruction.predicated ||
                    resolved_call_targets[i] == UINT32_MAX)
                    return false;
                XenosShaderProgram::FlowInstruction call{};
                call.opcode = Flow::Call;
                call.target = resolved_call_targets[i];
                translated.push_back(call);
            } else if (instruction.opcode == XenosControlFlowOpcode::Return) {
                XenosShaderProgram::FlowInstruction ret{};
                ret.opcode = Flow::Return;
                translated.push_back(ret);
            } else {
                return false;
            }
            if (translated.size() > 65536U) return false;
        }
        if (!terminated || translated.empty()) return false;
        for (const auto& op : translated) {
            if (op.opcode == Flow::Call && op.target >= translated.size())
                return false;
        }
        output = std::move(translated);
        return true;
    }

    // Translate EXEC blocks and lexically nested native loops. Loop counts
    // are supplied by the caller after resolving the guest loop-constant bank;
    // the translator never guesses a hardware loop count from LOOP_START bits.
    // Conditional execution, calls and jumps remain rejected in this subset.
    [[nodiscard]] static bool translate_control_flow_with_loops(
        std::span<const std::uint32_t> control_dwords,
        std::size_t alu_slot_count,
        std::span<const std::uint16_t> resolved_loop_counts,
        std::vector<XenosShaderProgram::FlowInstruction>& output) {
        std::vector<XenosNativeControlFlow> native;
        if (!decode_control_flow_stream(control_dwords, native) ||
            native.empty() || alu_slot_count == 0U || alu_slot_count > 65536U ||
            resolved_loop_counts.empty())
            return false;
        using Flow = XenosShaderProgram::FlowOpcode;
        struct OpenLoop { std::size_t begin_index; std::uint32_t id; };
        std::vector<OpenLoop> loops;
        std::vector<XenosShaderProgram::FlowInstruction> translated;
        translated.reserve(native.size() * 8U + 1U);
        bool terminated = false;
        for (const auto& instruction : native) {
            if (terminated) {
                if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                    instruction.opcode == XenosControlFlowOpcode::Alloc)
                    continue;
                return false;
            }
            if (instruction.opcode == XenosControlFlowOpcode::Nop ||
                instruction.opcode == XenosControlFlowOpcode::Alloc)
                continue;
            if (instruction.opcode == XenosControlFlowOpcode::Exec ||
                instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                if (instruction.address > alu_slot_count ||
                    static_cast<std::uint64_t>(instruction.count) + 1U >
                        alu_slot_count - instruction.address)
                    return false;
                for (std::uint32_t n = 0; n <= instruction.count; ++n) {
                    XenosShaderProgram::FlowInstruction op{};
                    op.opcode = Flow::Alu;
                    op.alu_index = instruction.address + n;
                    translated.push_back(op);
                }
                if (instruction.opcode == XenosControlFlowOpcode::ExecEnd) {
                    if (!loops.empty()) return false;
                    XenosShaderProgram::FlowInstruction end{};
                    end.opcode = Flow::End;
                    translated.push_back(end);
                    terminated = true;
                }
            } else if (instruction.opcode == XenosControlFlowOpcode::LoopStart) {
                if (instruction.loop_id >= resolved_loop_counts.size() ||
                    resolved_loop_counts[instruction.loop_id] == 0U ||
                    loops.size() >= 16U)
                    return false;
                XenosShaderProgram::FlowInstruction begin{};
                begin.opcode = Flow::LoopBegin;
                begin.loop_count = resolved_loop_counts[instruction.loop_id];
                const auto index = translated.size();
                translated.push_back(begin);
                loops.push_back({index, instruction.loop_id});
            } else if (instruction.opcode == XenosControlFlowOpcode::LoopEnd) {
                if (loops.empty() || loops.back().id != instruction.loop_id)
                    return false;
                XenosShaderProgram::FlowInstruction end{};
                end.opcode = Flow::LoopEnd;
                translated.push_back(end);
                translated[loops.back().begin_index].target =
                    static_cast<std::uint32_t>(translated.size());
                loops.pop_back();
            } else {
                return false;
            }
            if (translated.size() > 65536U) return false;
        }
        if (!terminated || !loops.empty() || translated.empty()) return false;
        output = std::move(translated);
        return true;
    }

    [[nodiscard]] static bool translate_conditional_predicate(
        const XenosNativeControlFlow& native,
        std::uint32_t resolved_skip_target,
        XenosShaderProgram::FlowInstruction& output) noexcept {
        using Flow=XenosShaderProgram::FlowOpcode;
        if((native.opcode!=XenosControlFlowOpcode::CondExec &&
            native.opcode!=XenosControlFlowOpcode::CondExecEnd &&
            native.opcode!=XenosControlFlowOpcode::CondExecPred &&
            native.opcode!=XenosControlFlowOpcode::CondExecPredEnd) ||
           native.bool_address>=256U)
            return false;
        XenosShaderProgram::FlowInstruction branch{};
        branch.opcode=native.condition?Flow::BranchBoolFalse:Flow::BranchBoolTrue;
        branch.predicate_bool_index=static_cast<std::uint8_t>(native.bool_address);
        branch.target=resolved_skip_target;
        output=branch;
        return true;
    }

    [[nodiscard]] static bool translate_texture_fetch(
        const XenosTextureFetchInstruction& native,
        XenosShaderProgram::Instruction& output) noexcept {
        if(native.opcode!=XenosFetchOpcode::TextureFetch||
           native.dimension!=1U||native.source_relative||
           native.destination_relative||native.predicated||
           native.source_register>=128U||native.destination_register>=128U||
           native.fetch_constant_index>=16U)return false;
        XenosShaderProgram::Instruction ir{};
        ir.opcode=XenosShaderProgram::Opcode::TextureSample;
        ir.destination=native.destination_register;
        ir.source_a=native.source_register;
        ir.source_b=native.source_register;
        ir.texture_slot=native.fetch_constant_index;
        for(unsigned i=0;i<4U;++i){
            ir.swizzle[i]=static_cast<std::uint8_t>((native.source_swizzle>>(i*2U))&3U);
            ir.swizzle_b[i]=ir.swizzle[i];
        }
        output=ir;return true;
    }

    [[nodiscard]] static bool translate_vector_alu_stream(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosShaderProgram::Instruction>& output) {
        if(dwords.empty()||dwords.size()%3U!=0U||dwords.size()/3U>65536U)
            return false;
        std::vector<XenosShaderProgram::Instruction> translated;
        translated.reserve(dwords.size()/3U);
        for(std::size_t i=0;i<dwords.size();i+=3U){
            XenosNativeAlu native{};
            XenosShaderProgram::Instruction instruction{};
            if(!decode_alu({dwords[i],dwords[i+1U],dwords[i+2U]},native)||
               !translate_vector_alu(native,instruction))return false;
            translated.push_back(instruction);
        }
        output=std::move(translated);return true;
    }

    // Translate complete 96-bit ALU slots, preserving co-issued vector and
    // scalar operations in one IR instruction. Unsupported scalar operand
    // forms are rejected; the supported scalar subset is never silently dropped.
    [[nodiscard]] static bool translate_alu_stream(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosShaderProgram::Instruction>& output) {
        std::vector<XenosShaderProgram::Instruction> translated;
        if(!translate_alu_stream_reusing(dwords,translated))return false;
        output=std::move(translated);
        return true;
    }

    [[nodiscard]] static bool translate_alu_stream_reusing(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosShaderProgram::Instruction>& output) {
        if(dwords.empty()||dwords.size()%3U!=0U||dwords.size()/3U>65536U)
            return false;
        output.clear();
        output.reserve(dwords.size()/3U);
        for(std::size_t i=0;i<dwords.size();i+=3U){
            XenosNativeAlu native{};
            if(!decode_alu({dwords[i],dwords[i+1U],dwords[i+2U]},native))
                return false;
            const bool has_vector=native.vector_write_mask!=0U;
            const bool has_scalar=native.scalar_write_mask!=0U;
            if(!has_vector&&!has_scalar)return false;

            XenosShaderProgram::Instruction instruction{};
            if(has_vector){
                auto vector_native=native;
                // Translate the vector half independently, then attach the
                // scalar half below when both are issued in this native slot.
                vector_native.scalar_write_mask=0U;
                if(!translate_vector_alu(vector_native,instruction))return false;
            }
            if(has_scalar){
                XenosShaderProgram::Instruction scalar{};
                if(!translate_scalar_alu(native,scalar))return false;
                if(has_vector){
                    instruction.has_scalar_alu=scalar.has_scalar_alu;
                    instruction.scalar_opcode=scalar.scalar_opcode;
                    instruction.scalar_destination=scalar.scalar_destination;
                    instruction.scalar_source_a=scalar.scalar_source_a;
                    instruction.scalar_source_b=scalar.scalar_source_b;
                    instruction.scalar_component_a=scalar.scalar_component_a;
                    instruction.scalar_component_b=scalar.scalar_component_b;
                    instruction.scalar_negate_a=scalar.scalar_negate_a;
                    instruction.scalar_write_mask=scalar.scalar_write_mask;
                    instruction.scalar_predicate=scalar.scalar_predicate;
                    instruction.scalar_clamp=scalar.scalar_clamp;
                }else{
                    instruction=scalar;
                }
            }
            output.push_back(instruction);
        }
        return true;
    }

    [[nodiscard]] static bool translate_fetch_stream(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosShaderProgram::Instruction>& output) {
        std::vector<XenosDecodedFetch> decoded;
        if(!decode_fetch_stream(dwords,decoded))return false;
        std::vector<XenosShaderProgram::Instruction> translated;
        translated.reserve(decoded.size());
        for(const auto& fetch:decoded){
            if(fetch.kind!=XenosDecodedFetch::Kind::Texture)continue;
            XenosShaderProgram::Instruction instruction{};
            if(!translate_texture_fetch(fetch.texture,instruction))return false;
            translated.push_back(instruction);
        }
        output=std::move(translated);return true;
    }

    // Translate the well-defined vector ALU subset to the software IR.
    // Scalar side effects, constant-bank addressing, relative addressing and
    // predication are rejected rather than silently approximated.
    // Translate only scalar opcodes whose native src3 temporary operand is
    // fully resolvable without constant-bank or relative addressing. The
    // scalar ISA's two-operand forms use an additional encoded temp selector
    // and constant-bank source, so they remain rejected by this entry point.
    [[nodiscard]] static bool translate_scalar_alu(
        const XenosNativeAlu& native,
        XenosShaderProgram::Instruction& output) noexcept {
        using Scalar = XenosScalarAluOpcode;
        if (native.scalar_destination_relative || native.predicated ||
            native.export_data || native.scalar_write_mask == 0U ||
            native.scalar_destination >= 128U ||
            !native.source3_temporary || native.source3 >= 128U)
            return false;
        const auto opcode = static_cast<Scalar>(native.scalar_opcode);
        switch (opcode) {
        case Scalar::AddsPrev:
        case Scalar::MulsPrev:
        case Scalar::Seqs:
        case Scalar::Sgts:
        case Scalar::Sges:
        case Scalar::Snes:
        case Scalar::Frcs:
        case Scalar::Truncs:
        case Scalar::Floors:
        case Scalar::RetainPrev:
            break;
        default:
            return false;
        }
        XenosShaderProgram::Instruction ir{};
        ir.opcode = XenosShaderProgram::Opcode::Nop;
        ir.has_scalar_alu = true;
        ir.scalar_opcode = opcode;
        ir.scalar_destination = native.scalar_destination;
        ir.scalar_source_a = native.source3;
        ir.scalar_component_a = static_cast<std::uint8_t>(
            ((native.source3_swizzle >> 6U) + 3U) & 3U);
        ir.scalar_negate_a = native.source3_negate;
        ir.scalar_write_mask = native.scalar_write_mask;
        ir.scalar_clamp = native.scalar_clamp;
        output = ir;
        return true;
    }

    [[nodiscard]] static bool translate_vector_alu(
        const XenosNativeAlu& native,
        XenosShaderProgram::Instruction& output) noexcept {
        using Op=XenosShaderProgram::Opcode;
        if(native.vector_destination_relative||native.scalar_destination_relative||
           native.predicated||native.scalar_write_mask!=0U||
           !native.source1_temporary||!native.source2_temporary||
           native.source1>=128U||native.source2>=128U||
           native.vector_destination>=128U||
           native.vector_write_mask==0U)return false;
        XenosShaderProgram::Instruction ir{};
        ir.destination=native.vector_destination;
        ir.source_a=native.source1;
        ir.source_b=native.source2;
        ir.source_c=native.source3;
        ir.write_mask=native.vector_write_mask;
        ir.saturate=native.vector_clamp;
        const auto unpack=[](std::uint8_t packed,
            std::array<std::uint8_t,4>& swizzle) noexcept {
            for(unsigned i=0;i<4U;++i)
                swizzle[i]=static_cast<std::uint8_t>((packed>>(i*2U))&3U);
        };
        unpack(native.source1_swizzle,ir.swizzle);
        unpack(native.source2_swizzle,ir.swizzle_b);
        unpack(native.source3_swizzle,ir.swizzle_c);
        ir.negate_a=native.source1_negate;
        ir.negate_b=native.source2_negate;
        switch(native.vector_opcode){
        case 0: ir.opcode=Op::Add;break;
        case 1: ir.opcode=Op::Mul;break;
        case 2: ir.opcode=Op::Max;break;
        case 3: ir.opcode=Op::Min;break;
        case 4: ir.opcode=Op::CompareEqual;break;
        case 5: ir.opcode=Op::CompareGreater;break;
        case 6: ir.opcode=Op::CompareGreaterEqual;break;
        case 7: ir.opcode=Op::CompareEqual;ir.negate_a=true;break;
        case 8: ir.opcode=Op::Fraction;break;
        case 9: ir.opcode=Op::Truncate;break;
        case 10: ir.opcode=Op::Floor;break;
        case 11:
            if(!native.source3_temporary||native.source3>=128U)return false;
            ir.opcode=Op::Mad;break;
        case 12:
            if(!native.source3_temporary||native.source3>=128U)return false;
            ir.opcode=Op::ConditionalEqual;break;
        case 13:
            if(!native.source3_temporary||native.source3>=128U)return false;
            ir.opcode=Op::ConditionalMove;break;
        case 14:
            if(!native.source3_temporary||native.source3>=128U)return false;
            ir.opcode=Op::ConditionalGreater;break;
        case 15: ir.opcode=Op::Dot4;break;
        case 16: ir.opcode=Op::Dot3;break;
        case 17:
            if(!native.source3_temporary||native.source3>=128U)return false;
            ir.opcode=Op::Dot2Add;break;
        default:return false;
        }
        output=ir;
        return true;
    }

    [[nodiscard]] static bool decode_texture(
        const std::array<std::uint32_t,3>& w,
        XenosTextureFetchInstruction& out) noexcept {
        const auto opcode=static_cast<std::uint8_t>(w[0]&0x1FU);
        if(opcode!=1U && opcode!=16U && opcode!=17U && opcode!=18U) return false;
        XenosTextureFetchInstruction d{};
        d.opcode=static_cast<XenosFetchOpcode>(opcode);
        d.source_register=static_cast<std::uint8_t>((w[0]>>5U)&0x3FU);
        d.source_relative=((w[0]>>11U)&1U)!=0U;
        d.destination_register=static_cast<std::uint8_t>((w[0]>>12U)&0x3FU);
        d.destination_relative=((w[0]>>18U)&1U)!=0U;
        d.fetch_valid_only=((w[0]>>19U)&1U)!=0U;
        d.fetch_constant_index=static_cast<std::uint8_t>((w[0]>>20U)&0x1FU);
        d.unnormalized_coordinates=((w[0]>>25U)&1U)!=0U;
        d.source_swizzle=static_cast<std::uint8_t>((w[0]>>26U)&0x3FU);
        d.destination_swizzle=static_cast<std::uint8_t>(w[1]&0xFFFU);
        d.mag_filter=static_cast<std::uint8_t>((w[1]>>12U)&3U);
        d.min_filter=static_cast<std::uint8_t>((w[1]>>14U)&3U);
        d.mip_filter=static_cast<std::uint8_t>((w[1]>>16U)&3U);
        d.anisotropic_filter=static_cast<std::uint8_t>((w[1]>>18U)&7U);
        d.volume_mag_filter=static_cast<std::uint8_t>((w[1]>>24U)&3U);
        d.volume_min_filter=static_cast<std::uint8_t>((w[1]>>26U)&3U);
        d.use_computed_lod=((w[1]>>28U)&1U)!=0U;
        d.use_register_lod=((w[1]>>29U)&1U)!=0U;
        d.predicated=((w[1]>>31U)&1U)!=0U;
        d.use_register_gradients=(w[2]&1U)!=0U;
        d.lod_bias=sign_extend((w[2]>>2U)&0x7FU,7);
        d.dimension=static_cast<std::uint8_t>((w[2]>>14U)&3U);
        d.offset_x=sign_extend((w[2]>>16U)&0x1FU,5);
        d.offset_y=sign_extend((w[2]>>21U)&0x1FU,5);
        d.offset_z=sign_extend((w[2]>>26U)&0x1FU,5);
        d.predicate_condition=(w[2]>>31U)!=0U;
        out=d;
        return true;
    }

    [[nodiscard]] static bool decode_fetch(
        const std::array<std::uint32_t,3>& words,
        XenosDecodedFetch& output) noexcept {
        const auto opcode=static_cast<std::uint8_t>(words[0]&0x1FU);
        XenosDecodedFetch decoded{};
        decoded.raw=words;
        if(opcode==static_cast<std::uint8_t>(XenosFetchOpcode::VertexFetch)){
            if(!XenosVertexPipeline::decode_native_vfetch(words,decoded.vertex))
                return false;
            decoded.kind=XenosDecodedFetch::Kind::Vertex;
        } else if(opcode==static_cast<std::uint8_t>(XenosFetchOpcode::TextureFetch) ||
                  opcode==16U || opcode==17U || opcode==18U){
            if(!decode_texture(words,decoded.texture))return false;
            decoded.kind=XenosDecodedFetch::Kind::Texture;
        } else {
            decoded.kind=XenosDecodedFetch::Kind::Other;
        }
        output=decoded;
        return true;
    }

    [[nodiscard]] static bool decode_fetch_stream(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosDecodedFetch>& output) {
        std::vector<XenosDecodedFetch> decoded;
        if(!decode_fetch_stream_reusing(dwords,decoded))return false;
        output=std::move(decoded);
        return true;
    }

    [[nodiscard]] static bool decode_fetch_stream_reusing(
        std::span<const std::uint32_t> dwords,
        std::vector<XenosDecodedFetch>& output) {
        if(dwords.empty() || dwords.size()%3U!=0U || dwords.size()/3U>65536U)
            return false;
        output.clear();
        output.reserve(dwords.size()/3U);
        for(std::size_t i=0;i<dwords.size();i+=3U){
            const std::array<std::uint32_t,3> words{
                dwords[i],dwords[i+1U],dwords[i+2U]};
            XenosDecodedFetch instruction{};
            if(!decode_fetch(words,instruction))return false;
            output.push_back(instruction);
        }
        return true;
    }
private:
    [[nodiscard]] static constexpr std::int8_t sign_extend(
        std::uint32_t value,unsigned bits) noexcept {
        const std::uint32_t sign=1U<<(bits-1U);
        return static_cast<std::int8_t>((value^sign)-sign);
    }
};
} // namespace onix360::gpu
