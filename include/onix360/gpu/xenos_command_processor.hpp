#pragma once
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <span>
#include <array>
#include <vector>
#include <bit>
#include <utility>
#include <limits>
#include <type_traits>
#include <stdexcept>
#include "onix360/gpu/xenos_framebuffer.hpp"
#include "onix360/gpu/xenos_vertex_pipeline.hpp"
#include "onix360/gpu/xenos_microcode.hpp"
#include "onix360/gpu/xenos_shader.hpp"
#include "onix360/gpu/xenos_endian.hpp"

namespace onix360::gpu {

// Bounds-checked decoder for the outer Xbox 360 PM4 packet envelope.
// It deliberately does not claim that an opcode is implemented by the GPU.
enum class Pm4DecodeResult : std::uint8_t {
    Ok, EndOfStream, TruncatedPacket, UnsupportedPacketType
};

enum class Pm4PacketType : std::uint8_t { Type0 = 0, Type1 = 1, Type2 = 2, Type3 = 3 };

struct Pm4PacketView {
    Pm4PacketType type{Pm4PacketType::Type2};
    std::uint8_t opcode{};
    std::uint16_t register_index{};
    bool predicate{};
    std::span<const std::uint32_t> payload{};
    std::size_t dword_count{}; // Header plus payload.
    bool one_register_write{}; // Type-0 ONE_REG_WR: repeat the same MMIO index.
    std::uint16_t register_index2{}; // Xenos Type-1 second register index.
};

// Sort and deduplicate guest vertex indices in place. Returns whether the
// original sequence was already nondecreasing; this lets ordered draws avoid
// a sort while preserving one canonical lookup order for all draws.
[[nodiscard]] inline bool prepare_sorted_unique_vertex_indices(
    std::vector<std::uint32_t>& indices) noexcept {
    bool indices_are_sorted = true;
    std::size_t unique_prefix_size = 0U;
    for (std::size_t read = 0U; read < indices.size(); ++read) {
        const auto index = indices[read];
        if (read != 0U && index < indices[read - 1U])
            indices_are_sorted = false;
        if (unique_prefix_size == 0U ||
            indices[unique_prefix_size - 1U] != index) {
            indices[unique_prefix_size++] = index;
        }
    }
    if (indices_are_sorted) {
        indices.resize(unique_prefix_size);
    } else {
        auto unique_end = indices.begin() +
            static_cast<std::ptrdiff_t>(unique_prefix_size);
        std::sort(indices.begin(), unique_end);
        indices.erase(std::unique(indices.begin(), unique_end), indices.end());
    }
    return indices_are_sorted;
}

// Release oversized idle staging allocations without disturbing buffers that
// still contain data needed by an active operation. The limit is measured in
// vector element bytes; installed shader programs are never passed here.
[[nodiscard]] constexpr std::size_t saturating_byte_count(
    std::size_t element_count, std::size_t element_size) noexcept {
    const auto maximum = (std::numeric_limits<std::size_t>::max)();
    return element_size != 0U && element_count > maximum / element_size
        ? maximum : element_count * element_size;
}

template <typename T>
[[nodiscard]] inline bool trim_idle_scratch(
    std::vector<T>& buffer, std::size_t maximum_retained_bytes) noexcept {
    if (!buffer.empty() ||
        buffer.capacity() <= maximum_retained_bytes / sizeof(T))
        return false;
    std::vector<T>{}.swap(buffer);
    return true;
}

class XenosCommandProcessor {
    // At the end of each native shader load, clear translation-only vectors
    // and enforce one aggregate idle-capacity budget. Installed programs are
    // held in separate members and are never passed to this guard.
    class ShaderScratchGuard {
    public:
        explicit ShaderScratchGuard(XenosCommandProcessor& owner) noexcept
            : owner_(owner) {}
        ~ShaderScratchGuard() noexcept {
            owner_.release_idle_shader_translation_scratch();
        }
        ShaderScratchGuard(const ShaderScratchGuard&) = delete;
        ShaderScratchGuard& operator=(const ShaderScratchGuard&) = delete;
    private:
        XenosCommandProcessor& owner_;
    };
public:
    using PhysicalWriteback = bool (*)(void*, std::uint32_t, std::uint32_t) noexcept;
    using PhysicalWritebackRange = bool (*)(
        void*, std::uint32_t, std::span<const std::uint32_t>) noexcept;
    using PhysicalRead = bool (*)(void*, std::uint32_t, std::uint32_t&) noexcept;
    using PhysicalReadRange = bool (*)(
        void*, std::uint32_t, std::span<std::uint32_t>) noexcept;
    using InterruptRequest = void (*)(void*) noexcept;

    // Estimates dynamic storage owned by this command processor's vectors.
    // These are vector element bytes (size/capacity), including framebuffer
    // vectors. Texture guest footprints are separate and are not host RAM.
    // Allocator overhead, object padding and total process resident memory
    // are not represented by these counters.
    struct MemoryUsage {
        std::size_t used_bytes{};
        std::size_t reserved_bytes{};
        std::size_t buffer_count{};
        // Guest texture footprint is tracked separately from host allocations.
        std::uint64_t guest_texture_bytes{};
        std::size_t configured_texture_count{};
        [[nodiscard]] std::size_t retained_slack_bytes() const noexcept {
            return reserved_bytes >= used_bytes ? reserved_bytes - used_bytes : 0U;
        }
    };

    [[nodiscard]] MemoryUsage memory_usage() const noexcept {
        MemoryUsage usage{};
        const auto saturating_add = [](std::size_t& total,
                                       std::size_t amount) noexcept {
            total = amount > (std::numeric_limits<std::size_t>::max)() - total
                ? (std::numeric_limits<std::size_t>::max)()
                : total + amount;
        };
        const auto add = [&usage, &saturating_add](const auto& buffer) noexcept {
            using Value = typename std::decay_t<decltype(buffer)>::value_type;
            saturating_add(usage.used_bytes,
                           saturating_byte_count(buffer.size(), sizeof(Value)));
            saturating_add(usage.reserved_bytes,
                           saturating_byte_count(buffer.capacity(), sizeof(Value)));
            ++usage.buffer_count;
        };
        add(registers_);
        // The active submission is retained independently from the staging
        // submission. Account for all of its vectors as well: indexed draws
        // can keep substantial primitive-assembly storage alive after submit.
        add(last_draw_.indices);
        add(last_draw_.triangle_indices);
        add(last_draw_.line_indices);
        add(last_draw_.point_indices);
        add(last_draw_.adjacency_indices);
        add(draw_submission_scratch_.indices);
        add(draw_submission_scratch_.triangle_indices);
        add(draw_submission_scratch_.line_indices);
        add(draw_submission_scratch_.point_indices);
        add(draw_submission_scratch_.adjacency_indices);
        add(referenced_indices_scratch_);
        add(prepared_vertices_scratch_);
        add(vertex_fetch_constants_scratch_);
        add(ring_scratch_);
        // A suspended primary command stream owns a full copy until it is
        // resumed or cancelled; include that retained guest-command storage.
        add(pending_stream_);
        add(pending_indirect_root_);
        for (const auto& buffer : pending_indirect_descendants_) add(buffer);
        for (const auto& buffer : indirect_buffer_scratch_) add(buffer);
        add(shader_load_scratch_);
        add(alu_constant_scratch_);
        add(native_alu_translation_scratch_);
        add(native_control_translation_scratch_);
        add(fragment_flow_translation_scratch_);
        add(vertex_flow_translation_scratch_);
        add(vertex_alu_translation_scratch_);
        add(vertex_alu_translated_slots_scratch_);
        add(fragment_instruction_translation_scratch_);
        add(native_fetch_decode_scratch_);
        add(native_fetch_program_);
        add(fragment_program_);
        add(fragment_flow_program_);
        add(fragment_alu_program_);
        add(vertex_program_);
        add(vertex_flow_program_);
        add(vertex_alu_program_);
        const auto framebuffer_usage = framebuffer_.memory_usage();
        saturating_add(usage.used_bytes, framebuffer_usage.used_bytes);
        saturating_add(usage.reserved_bytes, framebuffer_usage.reserved_bytes);
        usage.buffer_count += framebuffer_usage.buffer_count;
        const auto render_scratch_usage = framebuffer_render_scratch_.memory_usage();
        saturating_add(usage.used_bytes, render_scratch_usage.used_bytes);
        saturating_add(usage.reserved_bytes, render_scratch_usage.reserved_bytes);
        usage.buffer_count += render_scratch_usage.buffer_count;
        for (const auto& texture : texture_bindings_) {
            const auto bytes = texture.guest_storage_bytes();
            usage.guest_texture_bytes =
                bytes > UINT64_MAX - usage.guest_texture_bytes
                    ? UINT64_MAX : usage.guest_texture_bytes + bytes;
            if (texture.configured()) ++usage.configured_texture_count;
        }
        return usage;
    }
    void set_physical_writeback(PhysicalWriteback callback, void* context) noexcept {
        physical_writeback_ = callback;
        physical_writeback_context_ = context;
    }

    void set_physical_writeback_range(
        PhysicalWritebackRange callback, void* context) noexcept {
        physical_writeback_range_ = callback;
        physical_writeback_range_context_ = context;
    }
    void set_physical_read(PhysicalRead callback, void* context) noexcept {
        physical_read_ = callback;
        physical_read_context_ = context;
    }
    void set_physical_read_range(
        PhysicalReadRange callback, void* context) noexcept {
        physical_read_range_ = callback;
        physical_read_range_context_ = context;
    }
    // Xenon external-IRQ delivery latch. CP source status/masks live in
    // the Xenos register bank below; this latch records delivery to XenonCore
    // and must not be cleared by CP_INT_ACK. Native event routing is separate.
    void set_interrupt_request(InterruptRequest callback, void* context) noexcept {
        interrupt_request_ = callback;
        interrupt_request_context_ = context;
        if (interrupt_enabled_ && interrupt_pending_ && interrupt_request_ != nullptr)
            interrupt_request_(interrupt_request_context_);
    }
    void set_interrupt_enabled(bool enabled) noexcept {
        interrupt_enabled_ = enabled;
        if (interrupt_enabled_ && interrupt_pending_ && interrupt_request_ != nullptr)
            interrupt_request_(interrupt_request_context_);
    }
    [[nodiscard]] bool interrupt_enabled() const noexcept {
        return interrupt_enabled_;
    }
    [[nodiscard]] bool interrupt_pending() const noexcept {
        return interrupt_pending_;
    }
    [[nodiscard]] bool acknowledge_interrupt() noexcept {
        const bool was_pending = interrupt_pending_;
        interrupt_pending_ = false;
        return was_pending;
    }
    [[nodiscard]] bool request_interrupt() noexcept {
        interrupt_pending_ = true;
        if (interrupt_enabled_ && interrupt_request_ != nullptr)
            interrupt_request_(interrupt_request_context_);
        return true;
    }
    void clear_physical_writeback() noexcept {
        physical_writeback_ = nullptr;
        physical_writeback_context_ = nullptr;
        physical_writeback_range_ = nullptr;
        physical_writeback_range_context_ = nullptr;
        physical_read_ = nullptr;
        physical_read_context_ = nullptr;
        physical_read_range_ = nullptr;
        physical_read_range_context_ = nullptr;
        interrupt_request_ = nullptr;
        interrupt_request_context_ = nullptr;
        interrupt_enabled_ = false;
        interrupt_pending_ = false;
        cancel_pending_stream();
    }
    // Onix360 development extension: 0xF0 carries three XY float pairs and RGBA.
    // It is NOT asserted to be a native Xbox 360 Xenos PM4 opcode.
    static constexpr std::uint8_t native_pm4_nop_opcode = 0x10U;
    static constexpr std::uint8_t native_pm4_set_constant_opcode = 0x2DU;
    static constexpr std::uint8_t native_pm4_set_constant2_opcode = 0x55U;
    static constexpr std::uint8_t native_pm4_load_alu_constant_opcode = 0x2FU;
    static constexpr std::uint8_t native_pm4_im_load_opcode = 0x27U;
    static constexpr std::uint8_t native_pm4_im_load_immediate_opcode = 0x2BU;
    static constexpr std::uint8_t native_pm4_reg_rmw_opcode = 0x21U;
    static constexpr std::uint8_t native_pm4_mem_write_opcode = 0x3DU;
    static constexpr std::uint8_t native_pm4_wait_reg_mem_opcode = 0x3CU;
    static constexpr std::uint8_t native_pm4_wait_for_idle_opcode = 0x26U;
    static constexpr std::uint8_t native_pm4_indirect_buffer_pfd_opcode = 0x37U;
    static constexpr std::uint8_t native_pm4_indirect_buffer_opcode = 0x3FU;
    static constexpr std::uint8_t native_pm4_event_write_shd_opcode = 0x58U;
    static constexpr std::uint8_t native_pm4_draw_indx_opcode = 0x22U;
    static constexpr std::uint8_t native_pm4_draw_indx_2_opcode = 0x36U;
    static constexpr std::uint8_t onix360_draw_triangle_opcode = 0xF0U;
    static constexpr std::uint8_t onix360_clear_opcode = 0xF1U;
    static constexpr std::uint8_t onix360_present_opcode = 0xF2U;
    static constexpr std::uint8_t onix360_texture_blit_opcode = 0xF3U;
    // Keep all command-processor shader entry points within one predictable
    // translation budget, including APIs that accept ALU/control streams
    // separately instead of the combined 96-bit image.
    static constexpr std::size_t maximum_native_shader_slots = 32768U;
    static constexpr std::size_t maximum_native_shader_dwords =
        maximum_native_shader_slots * 3U;
    [[nodiscard]] bool configure_framebuffer(std::uint32_t width, std::uint32_t height) {
        return framebuffer_.resize(width, height);
    }
    // Installs the translated fragment-stage program used by subsequent draws.
    // The program is copied into the GPU device so guest draw lifetime is safe.
    [[nodiscard]] bool set_fragment_program(
        std::span<const XenosShaderProgram::Instruction> program,
        const XenosShaderProgram::State& initial_state) {
        if(program.empty()||program.size()>4096U)return false;
        try {
            fragment_program_.assign(program.begin(),program.end());
        } catch (...) { return false; }
        fragment_flow_program_.clear();
        fragment_alu_program_.clear();
        fragment_control_flow_enabled_=false;
        fragment_state_=initial_state;
        fragment_program_enabled_=true;
        return true;
    }
    // Installs the native pixel-stage control-flow and ALU tables.
    // Each fragment receives fresh flow stacks while sharing the immutable
    // decoded program and its guest constant/texture state.
    [[nodiscard]] bool set_fragment_control_flow_program(
        std::span<const XenosShaderProgram::FlowInstruction> flow,
        std::span<const XenosShaderProgram::Instruction> alu,
        const XenosShaderProgram::State& initial_state) {
        if(flow.empty()||flow.size()>32768U||alu.empty()||alu.size()>65536U)
            return false;
        try {
            fragment_flow_program_.assign(flow.begin(),flow.end());
            fragment_alu_program_.assign(alu.begin(),alu.end());
        } catch (...) { return false; }
        fragment_state_=initial_state;
        fragment_control_flow_enabled_=true;
        fragment_program_.clear();
        fragment_program_enabled_=false;
        return true;
    }

    // Install completed loader-owned buffers by swapping storage. The
    // previous active program becomes reusable scratch, avoiding a second
    // full copy and preserving the active program until translation succeeds.
    [[nodiscard]] bool install_fragment_control_flow_program_reusing(
        std::vector<XenosShaderProgram::FlowInstruction>& flow,
        std::vector<XenosShaderProgram::Instruction>& alu,
        const XenosShaderProgram::State& initial_state) noexcept {
        if(flow.empty()||flow.size()>32768U||alu.empty()||alu.size()>65536U)
            return false;
        fragment_flow_program_.swap(flow);
        fragment_alu_program_.swap(alu);
        fragment_state_=initial_state;
        fragment_control_flow_enabled_=true;
        fragment_program_.clear();
        fragment_program_enabled_=false;
        return true;
    }
    void clear_fragment_program() noexcept {
        fragment_program_.clear();
        fragment_flow_program_.clear();
        fragment_alu_program_.clear();
        fragment_program_enabled_=false;
        fragment_control_flow_enabled_=false;
        fragment_state_=XenosShaderProgram::State{};
    }
    // Decode the complete 96-bit native Xenos pixel shader image.
    // This first native path deliberately accepts ALU-only EXEC sequences;
    // texture-fetch interleaving and pixel-specific export variants remain
    // fail-closed until their hardware sequence semantics are translated.
    [[nodiscard]] bool load_native_pixel_shader(
        std::span<const std::uint32_t> shader_dwords,
        const XenosShaderProgram::State& initial_state) {
        const ShaderScratchGuard scratch_guard(*this);
        if(shader_dwords.empty()||shader_dwords.size()%3U!=0U||
           shader_dwords.size()/3U>maximum_native_shader_slots)return false;
        const auto slot_count=shader_dwords.size()/3U;
        std::size_t control_flow_slots=slot_count;
        for(std::size_t slot=0;slot<slot_count;++slot){
            const auto base=slot*3U;
            const auto first_opcode=(shader_dwords[base+1U]>>12U)&0xFU;
            if(first_opcode==static_cast<std::uint32_t>(XenosControlFlowOpcode::Exec)||
               first_opcode==static_cast<std::uint32_t>(XenosControlFlowOpcode::ExecEnd))
                control_flow_slots=(std::min)(control_flow_slots,
                    static_cast<std::size_t>(shader_dwords[base]&0xFFFU));
            const auto second_opcode=shader_dwords[base+2U]>>28U;
            if(second_opcode==static_cast<std::uint32_t>(XenosControlFlowOpcode::Exec)||
               second_opcode==static_cast<std::uint32_t>(XenosControlFlowOpcode::ExecEnd))
                control_flow_slots=(std::min)(control_flow_slots,
                    static_cast<std::size_t>((shader_dwords[base+1U]>>16U)&0xFFFU));
        }
        if(control_flow_slots==0U||control_flow_slots>=slot_count)return false;
        const auto control_dwords=shader_dwords.first(control_flow_slots*3U);
        try {
            if(!XenosMicrocodeFetchDecoder::translate_pixel_control_flow_reusing(
                control_dwords,slot_count,native_control_translation_scratch_,
                fragment_flow_translation_scratch_))return false;
        } catch (...) {
            native_control_translation_scratch_.clear();
            fragment_flow_translation_scratch_.clear();
            fragment_instruction_translation_scratch_.clear();
            native_alu_translation_scratch_.clear();
            return false;
        }
        auto& native_control=native_control_translation_scratch_;
        auto& flow=fragment_flow_translation_scratch_;
        auto& instructions=fragment_instruction_translation_scratch_;
        // The software IR indexes ALU instructions by guest slot. Allocate
        // only through the highest slot actually executed, not the full
        // declared microcode image (which may contain unused trailing slots).
        std::size_t required_instruction_count=0U;
        if(!required_pixel_instruction_slots(native_control,slot_count,
                                             required_instruction_count))
            return false;
        try {
            instructions.resize(required_instruction_count);
        } catch (...) {
            instructions.clear();
            native_alu_translation_scratch_.clear();
            return false;
        }
        for(const auto& operation:native_control){
            const bool executes=operation.opcode==XenosControlFlowOpcode::Exec||
                operation.opcode==XenosControlFlowOpcode::ExecEnd||
                operation.opcode==XenosControlFlowOpcode::CondExec||
                operation.opcode==XenosControlFlowOpcode::CondExecEnd||
                operation.opcode==XenosControlFlowOpcode::CondExecPred||
                operation.opcode==XenosControlFlowOpcode::CondExecPredEnd;
            if(!executes)continue;
            const auto count=static_cast<std::size_t>(operation.count)+1U;
            if(count>6U||operation.address>slot_count||
               count>slot_count-operation.address)return false;
            for(std::size_t offset=0;offset<count;++offset){
                const auto index=static_cast<std::size_t>(operation.address)+offset;
                const bool is_fetch=((operation.sequence>>(offset*2U))&1U)!=0U;
                const auto words=std::array<std::uint32_t,3>{
                    shader_dwords[index*3U],shader_dwords[index*3U+1U],
                    shader_dwords[index*3U+2U]};
                if(is_fetch){
                    XenosDecodedFetch decoded{};
                    XenosShaderProgram::Instruction translated{};
                    if(!XenosMicrocodeFetchDecoder::decode_fetch(words,decoded)||
                       decoded.kind!=XenosDecodedFetch::Kind::Texture||
                       !XenosMicrocodeFetchDecoder::translate_texture_fetch(
                           decoded.texture,translated)||
                       decoded.texture.fetch_constant_index>=initial_state.textures.size())
                        return false;
                    instructions[index]=translated;
                }else{
                    try {
                        if(!XenosMicrocodeFetchDecoder::translate_alu_stream_reusing(
                            std::span<const std::uint32_t>(words),
                            native_alu_translation_scratch_)||
                           native_alu_translation_scratch_.size()!=1U)return false;
                    } catch (...) {
                        native_alu_translation_scratch_.clear();
                        return false;
                    }
                    instructions[index]=native_alu_translation_scratch_[0];
                }
            }
        }
        auto shader_state=initial_state;
        for(std::size_t slot=0;slot<texture_bindings_.size();++slot){
            if(texture_readers_[slot]!=nullptr){
                shader_state.textures[slot]=&texture_bindings_[slot];
                shader_state.samplers[slot]=fragment_state_.samplers[slot];
            }
        }
        return install_fragment_control_flow_program_reusing(flow,instructions,shader_state);
    }
    // Installs a translated software-IR vertex program. Register mapping
    // is explicit: guest attributes are loaded into the selected input
    // registers and the selected output registers are copied back before
    // the fixed-function transform/clip/raster stages.
    [[nodiscard]] bool set_vertex_program(
        std::span<const XenosShaderProgram::Instruction> program,
        const XenosShaderProgram::State& initial_state,
        std::uint8_t position_input=0U, std::uint8_t color_input=1U,
        std::uint8_t texcoord_input=2U, std::uint8_t position_output=0U,
        std::uint8_t color_output=1U, std::uint8_t texcoord_output=2U) {
        if(program.empty()||program.size()>4096U||
           position_input>=128U||color_input>=128U||texcoord_input>=128U||
           position_output>=128U||color_output>=128U||texcoord_output>=128U)
            return false;
        try { vertex_program_.assign(program.begin(),program.end()); }
        catch (...) { return false; }
        vertex_state_=initial_state;
        sync_vertex_constants(vertex_state_);
        vertex_state_.instruction_budget=4096U;
        vertex_position_input_=position_input;
        vertex_color_input_=color_input;
        vertex_texcoord_input_=texcoord_input;
        vertex_position_output_=position_output;
        vertex_color_output_=color_output;
        vertex_texcoord_output_=texcoord_output;
        // The two vertex execution modes are mutually exclusive. Replacing
        // a control-flow shader with a linear program must not leave the old
        // flow schedule selected by the draw path.
        vertex_flow_program_.clear();
        vertex_alu_program_.clear();
        vertex_control_flow_enabled_=false;
        vertex_program_enabled_=true;
        return true;
    }
    void clear_vertex_program() noexcept {
        vertex_program_.clear();
        vertex_flow_program_.clear();
        vertex_alu_program_.clear();
        vertex_program_enabled_=false;
        vertex_control_flow_enabled_=false;
        vertex_state_=XenosShaderProgram::State{};
    }
    // End-to-end entry point for the supported native Xenos ALU subset:
    // decode 96-bit guest slots, preserve co-issued vector/scalar operations,
    // translate them to software IR and install the live vertex stage.
    // Native control-flow and unresolved scalar operand modes remain rejected.
    [[nodiscard]] bool load_native_vertex_alu_program(
        std::span<const std::uint32_t> native_alu_dwords,
        const XenosShaderProgram::State& initial_state,
        std::uint8_t position_input=0U, std::uint8_t color_input=1U,
        std::uint8_t texcoord_input=2U, std::uint8_t position_output=0U,
        std::uint8_t color_output=1U, std::uint8_t texcoord_output=2U) {
        const ShaderScratchGuard scratch_guard(*this);
        if(native_alu_dwords.empty()||
           native_alu_dwords.size()>maximum_native_shader_dwords||
           native_alu_dwords.size()%3U!=0U)return false;
        try {
            if(!XenosMicrocodeFetchDecoder::translate_alu_stream_reusing(
                native_alu_dwords,native_alu_translation_scratch_)) return false;
        } catch (...) { native_alu_translation_scratch_.clear(); return false; }
        return set_vertex_program(native_alu_translation_scratch_,initial_state,position_input,
            color_input,texcoord_input,position_output,color_output,
            texcoord_output);
    }
    // Load a native guest vertex shader as a single hardware program:
    // decode its 96-bit ALU slots, translate native EXEC/conditional-EXEC
    // control flow, and install both into the live vertex stage. This removes
    // the requirement for callers to pre-build an intermediate flow schedule.
    // The translator still rejects native control-flow forms whose hardware
    // predicate/stack semantics are not represented by the current runtime.
    [[nodiscard]] bool load_native_vertex_shader(
        std::span<const std::uint32_t> native_control_dwords,
        std::span<const std::uint32_t> native_alu_dwords,
        const XenosShaderProgram::State& initial_state,
        std::uint8_t position_input=0U, std::uint8_t color_input=1U,
        std::uint8_t texcoord_input=2U, std::uint8_t position_output=0U,
        std::uint8_t color_output=1U, std::uint8_t texcoord_output=2U) {
        const ShaderScratchGuard scratch_guard(*this);
        if(native_control_dwords.empty()||
           native_control_dwords.size()>maximum_native_shader_dwords||
           native_control_dwords.size()%3U!=0U||
           native_alu_dwords.empty()||
           native_alu_dwords.size()>maximum_native_shader_dwords||
           native_alu_dwords.size()%3U!=0U)return false;
        std::vector<XenosShaderProgram::FlowInstruction> translated_flow;
        try {
            if(!XenosMicrocodeFetchDecoder::translate_alu_stream_reusing(
                native_alu_dwords,native_alu_translation_scratch_)||
               !XenosMicrocodeFetchDecoder::translate_control_flow_with_predicates(
                native_control_dwords,native_alu_translation_scratch_.size(),translated_flow))
                return false;
        } catch (...) { native_alu_translation_scratch_.clear(); return false; }
        return set_vertex_control_flow_program(
            translated_flow,native_alu_translation_scratch_,initial_state,
            position_input,color_input,texcoord_input,
            position_output,color_output,texcoord_output);
    }
    // Decode a complete PM4-loaded vertex microcode image. Xenos stores
    // paired control-flow records in three-DWORD slots at the beginning of
    // instruction memory; EXEC addresses then select ALU slots in that same
    // image. Only ALU slots actually referenced by supported EXEC records are
    // translated, so control-flow words are never mis-decoded as ALU.
    [[nodiscard]] bool load_native_vertex_shader(
        std::span<const std::uint32_t> shader_dwords,
        const XenosShaderProgram::State& initial_state) {
        const ShaderScratchGuard scratch_guard(*this);
        if(shader_dwords.empty()||shader_dwords.size()%3U!=0U||
           shader_dwords.size()/3U>maximum_native_shader_slots)
            return false;
        const auto slot_count=shader_dwords.size()/3U;
        std::size_t control_flow_slots=slot_count;
        for(std::size_t slot=0;slot<slot_count;++slot){
            const auto base=slot*3U;
            const auto first_opcode=(shader_dwords[base+1U]>>12U)&0xFU;
            if(first_opcode==static_cast<std::uint32_t>(
                    XenosControlFlowOpcode::Exec)||
               first_opcode==static_cast<std::uint32_t>(
                    XenosControlFlowOpcode::ExecEnd)){
                const auto address=shader_dwords[base]&0xFFFU;
                control_flow_slots=(std::min)(control_flow_slots,
                    static_cast<std::size_t>(address));
            }
            const auto second_opcode=shader_dwords[base+2U]>>28U;
            if(second_opcode==static_cast<std::uint32_t>(
                    XenosControlFlowOpcode::Exec)||
               second_opcode==static_cast<std::uint32_t>(
                    XenosControlFlowOpcode::ExecEnd)){
                const auto address=(shader_dwords[base+1U]>>16U)&0xFFFU;
                control_flow_slots=(std::min)(control_flow_slots,
                    static_cast<std::size_t>(address));
            }
        }
        if(control_flow_slots==0U||control_flow_slots>=slot_count)
            return false;
        const auto control_dwords=shader_dwords.first(control_flow_slots*3U);
        try {
            if(!XenosMicrocodeFetchDecoder::decode_control_flow_stream_reusing(
                control_dwords,native_control_translation_scratch_))
                return false;
        } catch (...) {
            native_control_translation_scratch_.clear();
            return false;
        }
        const auto& native_control=native_control_translation_scratch_;
        // EXEC sequence bits identify ALU (0) versus fetch (1) for each
        // operation. The current vertex runtime translates ALU slots only;
        // reject mixed/fetch programs instead of treating fetch triples as ALU.
        for(const auto& operation:native_control){
            const bool executes =
                operation.opcode==XenosControlFlowOpcode::Exec||
                operation.opcode==XenosControlFlowOpcode::ExecEnd||
                operation.opcode==XenosControlFlowOpcode::CondExec||
                operation.opcode==XenosControlFlowOpcode::CondExecEnd||
                operation.opcode==XenosControlFlowOpcode::CondExecPred||
                operation.opcode==XenosControlFlowOpcode::CondExecPredEnd;
            if(executes&&(operation.sequence&0x555U)!=0U)
                return false;
        }
        try {
            if(!XenosMicrocodeFetchDecoder::translate_control_flow_with_predicates_reusing(
                control_dwords,slot_count,native_control_translation_scratch_,
                vertex_flow_translation_scratch_))
                return false;
        } catch (...) {
            vertex_flow_translation_scratch_.clear();
            return false;
        }
        const auto& flow=vertex_flow_translation_scratch_;
        // Retain the sparse ALU table and its decoded-slot marks on the
        // command processor. The previous implementation allocated two local
        // vectors per shader load and another temporary vector for every
        // referenced ALU slot.
        auto& alu=vertex_alu_translation_scratch_;
        auto& translated_slots=vertex_alu_translated_slots_scratch_;
        try {
            alu.resize(slot_count);
            translated_slots.assign(slot_count,0U);
        } catch (...) {
            alu.clear();
            translated_slots.clear();
            return false;
        }
        for(const auto& operation:flow){
            if(operation.opcode!=XenosShaderProgram::FlowOpcode::Alu)
                continue;
            const auto index=static_cast<std::size_t>(operation.alu_index);
            if(index>=slot_count)return false;
            if(translated_slots[index]!=0U)continue;
            const auto slot=shader_dwords.subspan(index*3U,3U);
            try {
                if(!XenosMicrocodeFetchDecoder::translate_alu_stream_reusing(
                    slot,native_alu_translation_scratch_)||
                   native_alu_translation_scratch_.size()!=1U)
                    return false;
            } catch (...) {
                native_alu_translation_scratch_.clear();
                return false;
            }
            alu[index]=native_alu_translation_scratch_[0];
            translated_slots[index]=1U;
        }
        return set_vertex_control_flow_program(flow,alu,initial_state);
    }
    // Installs a control-flow IR program for the vertex stage. The ALU
    // stream is shared by EXEC nodes; each vertex starts with a fresh PC,
    // call stack and loop stack while retaining the supplied constant/texture
    // bindings and register initialization.
    [[nodiscard]] bool set_vertex_control_flow_program(
        std::span<const XenosShaderProgram::FlowInstruction> flow,
        std::span<const XenosShaderProgram::Instruction> alu,
        const XenosShaderProgram::State& initial_state,
        std::uint8_t position_input=0U, std::uint8_t color_input=1U,
        std::uint8_t texcoord_input=2U, std::uint8_t position_output=0U,
        std::uint8_t color_output=1U, std::uint8_t texcoord_output=2U) {
        if(flow.empty()||flow.size()>32768U||alu.empty()||alu.size()>65536U||
           position_input>=128U||color_input>=128U||texcoord_input>=128U||
           position_output>=128U||color_output>=128U||texcoord_output>=128U)
            return false;
        // Stage every allocation before touching the live vertex stage. If
        // either copy fails, the previously installed shader and its state
        // remain usable rather than being left half-cleared.
        std::vector<XenosShaderProgram::FlowInstruction> staged_flow;
        std::vector<XenosShaderProgram::Instruction> staged_alu;
        try {
            staged_flow.assign(flow.begin(),flow.end());
            staged_alu.assign(alu.begin(),alu.end());
        } catch (...) {
            return false;
        }
        auto staged_state=initial_state;
        sync_vertex_constants(staged_state);
        staged_state.instruction_budget=65536U;
        vertex_flow_program_.swap(staged_flow);
        vertex_alu_program_.swap(staged_alu);
        vertex_state_=staged_state;
        vertex_position_input_=position_input;
        vertex_color_input_=color_input;
        vertex_texcoord_input_=texcoord_input;
        vertex_position_output_=position_output;
        vertex_color_output_=color_output;
        vertex_texcoord_output_=texcoord_output;
        vertex_program_.clear();
        vertex_program_enabled_=false;
        vertex_control_flow_enabled_=true;
        return true;
    }
    void clear_vertex_control_flow_program() noexcept {
        vertex_flow_program_.clear();
        vertex_alu_program_.clear();
        vertex_program_.clear();
        vertex_control_flow_enabled_=false;
        vertex_program_enabled_=false;
        vertex_state_=XenosShaderProgram::State{};
    }
    // Convenience bridge: retain an already translated control-flow
    // schedule while decoding the native 96-bit vector-ALU stream that its
    // EXEC nodes reference. Unsupported scalar/predicated ALU is rejected.
    [[nodiscard]] bool load_vertex_control_flow_with_native_alu(
        std::span<const XenosShaderProgram::FlowInstruction> flow,
        std::span<const std::uint32_t> native_alu_dwords,
        const XenosShaderProgram::State& initial_state,
        std::uint8_t position_input=0U, std::uint8_t color_input=1U,
        std::uint8_t texcoord_input=2U, std::uint8_t position_output=0U,
        std::uint8_t color_output=1U, std::uint8_t texcoord_output=2U) {
        if(flow.empty()||flow.size()>32768U||
           native_alu_dwords.empty()||
           native_alu_dwords.size()>maximum_native_shader_dwords||
           native_alu_dwords.size()%3U!=0U)return false;
        std::vector<XenosShaderProgram::Instruction> translated_alu;
        try {
            if(!XenosMicrocodeFetchDecoder::translate_vector_alu_stream(
                native_alu_dwords,translated_alu)) return false;
        } catch (...) { return false; }
        return set_vertex_control_flow_program(flow,translated_alu,
            initial_state,position_input,color_input,texcoord_input,
            position_output,color_output,texcoord_output);
    }
    [[nodiscard]] bool execute_packet(const Pm4PacketView& packet) noexcept {
        // Predicated PM4 execution depends on GPU predicate state. Until that
        // state is modeled, fail closed instead of executing commands whose
        // condition has not been evaluated.
        if (packet.predicate) return false;
        if (packet.type == Pm4PacketType::Type2)
            return packet.payload.empty() && packet.dword_count == 1U;
        if (packet.dword_count != packet.payload.size() + 1U) return false;
        if (packet.type == Pm4PacketType::Type0) return execute_type0(packet);
        if (packet.type == Pm4PacketType::Type1) return execute_type1(packet);
        if (packet.type != Pm4PacketType::Type3) return false;
        // Native PM4 NOP is a legal padding/no-operation packet. Its payload
        // is ignored by hardware; no framebuffer or register state is changed.
        if (packet.opcode == native_pm4_nop_opcode) return true;
        // The CP processes commands synchronously for now, so WAIT_FOR_IDLE
        // completes after all preceding packets have returned. Xenia consumes
        // one payload DWORD for this native opcode.
        if (packet.opcode == native_pm4_wait_for_idle_opcode)
            return packet.payload.size() == 1U;
        // Native Xenos PM4_SET_CONSTANT / PM4_SET_CONSTANT2. These packets
        // populate the GPU register/constant banks and are required before
        // shader and draw state can be consumed.
        if (packet.opcode == native_pm4_set_constant_opcode)
            return execute_set_constant(packet, false);
        if (packet.opcode == native_pm4_set_constant2_opcode)
            return execute_set_constant(packet, true);
        if (packet.opcode == native_pm4_load_alu_constant_opcode)
            return execute_load_alu_constant(packet);
        if (packet.opcode == native_pm4_im_load_immediate_opcode)
            return execute_load_shader_immediate(packet);
        if (packet.opcode == native_pm4_mem_write_opcode)
            return execute_mem_write(packet);
        if (packet.opcode == native_pm4_event_write_shd_opcode)
            return execute_event_write_shd(packet);
        if (packet.opcode == native_pm4_reg_rmw_opcode)
            return execute_reg_rmw(packet);
        if (packet.opcode == onix360_clear_opcode && packet.payload.size() == 1U) {
            framebuffer_.clear(packet.payload[0]);
            framebuffer_.clear_depth();
            return true;
        }
        if (packet.opcode == onix360_present_opcode && packet.payload.size() == 1U && packet.payload[0] == 0U) return framebuffer_.present();
        if (packet.opcode == onix360_texture_blit_opcode && packet.payload.size() >= 7U) {
            const auto& p = packet.payload;
            const std::uint64_t pixel_count =
                static_cast<std::uint64_t>(p[0]) * p[1];
            if (pixel_count != p.size() - 6U || pixel_count > 1024U * 1024U)
                return false;
            return framebuffer_.blit_rgba8(p.subspan(6), p[0], p[1],
                p[2], p[3], p[4], p[5]);
        }
        if (packet.opcode != onix360_draw_triangle_opcode || packet.payload.size() != 7U) return false;
        const auto& p = packet.payload;
        return framebuffer_.draw_triangle(
            std::bit_cast<float>(p[0]), std::bit_cast<float>(p[1]),
            std::bit_cast<float>(p[2]), std::bit_cast<float>(p[3]),
            std::bit_cast<float>(p[4]), std::bit_cast<float>(p[5]), p[6]);
    }
    // Decode and retain the fetch phase of a native shader program.
    // The caller supplies the fetch slots extracted from control-flow EXEC
    // sequencing; ALU/control-flow translation remains a separate stage.
    // Resolve native texture-fetch records against the current fragment
    // register state and bind a fully configured software texture to the
    // corresponding shader slot. Descriptor interpretation is explicit and
    // rejects formats/layouts that this backend cannot faithfully represent.
    [[nodiscard]] bool bind_native_texture_fetch(
        std::size_t fetch_index,std::uint8_t shader_slot,
        const XenosTexture::Sampler& sampler,
        XenosTexture::ReadDword reader,void* memory_context) noexcept {
        if(fetch_index>=native_fetch_program_.size()||shader_slot>=16U||
           reader==nullptr)return false;
        const auto& fetch=native_fetch_program_[fetch_index];
        if(fetch.kind!=XenosDecodedFetch::Kind::Texture||
           fetch.texture.opcode!=XenosFetchOpcode::TextureFetch||
           fetch.texture.dimension!=1U)return false;
        const auto& instruction=fetch.texture;
        // Xenos filter encodings 0 and 1 map to point and linear. Fetch-constant
        // indirection and anisotropic ratios above 1:1 are not implemented yet;
        // reject them instead of silently using the caller's fallback sampler.
        if(instruction.unnormalized_coordinates||instruction.mag_filter>1U||
           instruction.min_filter>1U||instruction.anisotropic_filter>1U)
            return false;
        auto native_sampler=sampler;
        native_sampler.mag_filter=instruction.mag_filter==0U
            ? XenosTexture::Filter::Nearest : XenosTexture::Filter::Linear;
        native_sampler.min_filter=instruction.min_filter==0U
            ? XenosTexture::Filter::Nearest : XenosTexture::Filter::Linear;
        // The fetch instruction identifies the guest fetch-constant slot;
        // the six-DWORD descriptor in the PM4 register bank supplies the
        // physical address, dimensions, pitch and format. Bind both together
        // instead of leaving an unconfigured texture object in shader state.
        return bind_texture_fetch_constant(instruction.fetch_constant_index,
            shader_slot,reader,memory_context,native_sampler);
    }
    // Exposes the configured software binding through the same sampler state
    // consumed by the fragment shader. Also useful for validating the complete
    // descriptor-to-texel path without requiring a rasterized game frame.
    [[nodiscard]] bool sample_bound_texture(std::uint8_t shader_slot,
        float u,float v,float lod,std::array<float,4>& output) const noexcept {
        if(shader_slot>=16U||fragment_state_.textures[shader_slot]==nullptr)
            return false;
        return fragment_state_.textures[shader_slot]->sample(
            u,v,lod,fragment_state_.samplers[shader_slot],output);
    }

    [[nodiscard]] bool configure_texture_binding(std::uint8_t shader_slot,
        const XenosTexture::Sampler& sampler,
        XenosTexture::ReadDword reader,void* memory_context) noexcept {
        if(shader_slot>=16U||reader==nullptr)return false;
        fragment_state_.samplers[shader_slot]=sampler;
        fragment_state_.textures[shader_slot]=&texture_bindings_[shader_slot];
        texture_readers_[shader_slot]=reader;
        texture_contexts_[shader_slot]=memory_context;
        return true;
    }
    [[nodiscard]] bool configure_texture_level(std::uint8_t shader_slot,
        XenosTexture::Format format,std::uint32_t base_address,
        std::uint32_t width,std::uint32_t height,std::uint32_t pitch,
        std::uint32_t mip_count) noexcept {
        if(shader_slot>=16U||texture_readers_[shader_slot]==nullptr)return false;
        return texture_bindings_[shader_slot].configure_linear(format,base_address,
            width,height,pitch,mip_count,texture_readers_[shader_slot],
            texture_contexts_[shader_slot]);
    }

    [[nodiscard]] bool load_native_fetch_program(
        std::span<const std::uint32_t> fetch_dwords) {
        const ShaderScratchGuard scratch_guard(*this);
        if(fetch_dwords.empty()||
           fetch_dwords.size()>maximum_native_shader_dwords||
           fetch_dwords.size()%3U!=0U)return false;
        try {
            if(!XenosMicrocodeFetchDecoder::decode_fetch_stream_reusing(
                fetch_dwords,native_fetch_decode_scratch_)) return false;
            native_fetch_program_.assign(native_fetch_decode_scratch_.begin(),
                                         native_fetch_decode_scratch_.end());
        } catch (...) {
            native_fetch_decode_scratch_.clear();
            return false;
        }
        return true;
    }
    [[nodiscard]] std::span<const XenosDecodedFetch>
    native_fetch_program() const noexcept { return native_fetch_program_; }
    [[nodiscard]] std::size_t native_texture_fetch_count() const noexcept {
        std::size_t count=0U;
        for(const auto& instruction:native_fetch_program_)
            if(instruction.kind==XenosDecodedFetch::Kind::Texture)++count;
        return count;
    }
    [[nodiscard]] const XenosFramebuffer& framebuffer() const noexcept { return framebuffer_; }
    [[nodiscard]] bool wait_pending() const noexcept { return wait_pending_; }
    // Disk save states do not yet serialize shader IR or shader constants.
    // Expose this state so persistence can fail closed instead of silently
    // dropping an installed vertex or fragment program.
    [[nodiscard]] bool has_active_shader_program() const noexcept {
        return vertex_program_enabled_ || vertex_control_flow_enabled_ ||
               fragment_program_enabled_ || fragment_control_flow_enabled_;
    }
    // Monotonic diagnostic sequence for successfully committed EVENT_WRITE_SHD
    // completion DWORDs. This is not a hardware fence or an interrupt count.
    [[nodiscard]] std::uint64_t event_write_completion_count() const noexcept {
        return event_write_completion_count_;
    }
    struct PreparedVertex {
        std::uint32_t index{};
        GuestVertex guest{};
        ClipVertex clip{};
    };
    struct DrawSubmission {
        std::uint32_t primitive_type{0};
        std::uint32_t source_select{0};
        std::uint32_t major_mode{0};
        std::uint32_t index_format{0};
        std::uint32_t index_count{0};
        std::uint32_t index_address{0};
        std::uint32_t index_byte_length{0};
        std::uint32_t endian_mode{0};
        bool indexed{false};
        bool indices_available{false};
        std::vector<std::uint32_t> indices;
        // Primitive assembly output consumed by the vertex/shader pipeline.
        // Each triangle is stored as three indices in submission order.
        bool triangles_available{false};
        std::vector<std::uint32_t> triangle_indices;
        bool lines_available{false};
        std::vector<std::uint32_t> line_indices;
        bool points_available{false};
        std::vector<std::uint32_t> point_indices;
        bool adjacency_available{false};
        std::vector<std::uint32_t> adjacency_indices;
    };
    struct Snapshot {
        std::vector<std::uint32_t> registers;
        bool wait_pending{false};
        XenosFramebuffer::Snapshot framebuffer;
        DrawSubmission last_draw;
        XenosVertexPipeline::Layout vertex_layout{};
        bool vertex_layout_valid{false};
        std::uint64_t draw_count{0};
        std::uint64_t event_write_completion_count{0};
        bool blend_state_supported{true};
        std::array<bool, 1024> alu_constant_written{};
        std::array<bool, 8> bool_constant_written{};
        // Preserve the GPU-to-Xenon interrupt bridge across save states.
        // The callback/context are host wiring and are deliberately not saved.
        bool interrupt_enabled{false};
        bool interrupt_pending{false};
        // Shader IR is copied into in-memory snapshots; texture pointers are
        // host bindings and are deliberately excluded.
        std::vector<XenosShaderProgram::Instruction> fragment_program,fragment_alu_program;
        std::vector<XenosShaderProgram::FlowInstruction> fragment_flow_program;
        XenosShaderProgram::State fragment_state{};
        std::array<bool,16> fragment_texture_bound{};
        bool fragment_program_enabled{false},fragment_control_flow_enabled{false};
        std::vector<XenosShaderProgram::Instruction> vertex_program,vertex_alu_program;
        std::vector<XenosShaderProgram::FlowInstruction> vertex_flow_program;
        XenosShaderProgram::State vertex_state{};
        std::array<bool,16> vertex_texture_bound{};
        std::array<std::uint8_t,6> vertex_register_mapping{};
        bool vertex_program_enabled{false},vertex_control_flow_enabled{false};
        // A suspended execute_stream_result submission is a scheduler
        // continuation, not merely a WAIT flag. Preserve its immutable
        // primary stream and the preflighted indirect tree across save states.
        std::vector<std::uint32_t> pending_stream;
        std::size_t pending_stream_cursor{0U};
        std::vector<std::uint32_t> pending_indirect_root;
        std::vector<std::vector<std::uint32_t>> pending_indirect_descendants;
        std::size_t pending_indirect_child_index{0U};
        bool pending_indirect_resume{false};
    };
    [[nodiscard]] Snapshot capture_snapshot() const {
        Snapshot result{};
        if(!capture_snapshot(result)) throw std::runtime_error("GPU snapshot allocation failed");
        return result;
    }
    [[nodiscard]] bool capture_snapshot(Snapshot& destination) const noexcept {
        if (!framebuffer_.capture_snapshot(destination.framebuffer)) return false;
        try {
            destination.registers = registers_;
            destination.last_draw = last_draw_;
            destination.pending_stream = pending_stream_;
            destination.pending_indirect_root = pending_indirect_root_;
            destination.pending_indirect_descendants = pending_indirect_descendants_;
            destination.fragment_program=fragment_program_;
            destination.fragment_flow_program=fragment_flow_program_;
            destination.fragment_alu_program=fragment_alu_program_;
            destination.vertex_program=vertex_program_;
            destination.vertex_flow_program=vertex_flow_program_;
            destination.vertex_alu_program=vertex_alu_program_;
        } catch (...) {
            return false;
        }
        destination.wait_pending = wait_pending_;
        destination.pending_stream_cursor = pending_stream_cursor_;
        destination.pending_indirect_child_index = pending_indirect_child_index_;
        destination.pending_indirect_resume = pending_indirect_resume_;
        destination.vertex_layout = vertex_layout_;
        destination.vertex_layout_valid = vertex_layout_valid_;
        destination.draw_count = draw_count_;
        destination.event_write_completion_count = event_write_completion_count_;
        destination.blend_state_supported = blend_state_supported_;
        destination.alu_constant_written = alu_constant_written_;
        destination.bool_constant_written = bool_constant_written_;
        destination.interrupt_enabled = interrupt_enabled_;
        destination.interrupt_pending = interrupt_pending_;
        destination.fragment_state=fragment_state_;
        destination.vertex_state=vertex_state_;
        for(std::size_t slot=0;slot<16U;++slot){
            destination.fragment_texture_bound[slot]=fragment_state_.textures[slot]!=nullptr;
            destination.vertex_texture_bound[slot]=vertex_state_.textures[slot]!=nullptr;
            destination.fragment_state.textures[slot]=nullptr;
            destination.vertex_state.textures[slot]=nullptr;
        }
        destination.fragment_program_enabled=fragment_program_enabled_;
        destination.fragment_control_flow_enabled=fragment_control_flow_enabled_;
        destination.vertex_program_enabled=vertex_program_enabled_;
        destination.vertex_control_flow_enabled=vertex_control_flow_enabled_;
        destination.vertex_register_mapping={vertex_position_input_,vertex_color_input_,vertex_texcoord_input_,vertex_position_output_,vertex_color_output_,vertex_texcoord_output_};
        return true;
    }
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (snapshot.registers.size() != registers_.size() ||
            snapshot.pending_stream.size() > maximum_command_stream_dwords ||
             snapshot.pending_indirect_root.size() > maximum_retained_indirect_buffer_dwords ||
            snapshot.pending_indirect_descendants.size() > 4096U ||
            (snapshot.pending_stream.empty()
                ? (snapshot.pending_stream_cursor != 0U ||
                   !snapshot.pending_indirect_root.empty() ||
                   !snapshot.pending_indirect_descendants.empty() ||
                   snapshot.pending_indirect_child_index != 0U ||
                   snapshot.pending_indirect_resume)
                : (!snapshot.wait_pending ||
                   snapshot.pending_stream_cursor >= snapshot.pending_stream.size())) ||
            (snapshot.pending_indirect_resume
                ? (snapshot.pending_indirect_root.empty() ||
                   snapshot.pending_indirect_child_index >
                       snapshot.pending_indirect_descendants.size())
                : (!snapshot.pending_indirect_root.empty() ||
                   !snapshot.pending_indirect_descendants.empty() ||
                   snapshot.pending_indirect_child_index != 0U)) ||
            snapshot.last_draw.indices.size() > 65535U ||
            snapshot.last_draw.triangle_indices.size() > 196605U ||
            snapshot.last_draw.line_indices.size() > 131070U ||
            snapshot.last_draw.point_indices.size() > 65535U ||
            snapshot.last_draw.adjacency_indices.size() > 65535U ||
            snapshot.last_draw.index_count > 65535U ||
            snapshot.fragment_program.size()>4096U || snapshot.fragment_flow_program.size()>32768U || snapshot.fragment_alu_program.size()>65536U ||
            snapshot.vertex_program.size()>4096U || snapshot.vertex_flow_program.size()>32768U || snapshot.vertex_alu_program.size()>65536U ||
            (snapshot.fragment_program_enabled&&snapshot.fragment_control_flow_enabled) ||
            (snapshot.vertex_program_enabled&&snapshot.vertex_control_flow_enabled) ||
            snapshot.vertex_register_mapping[0]>=128U || snapshot.vertex_register_mapping[1]>=128U || snapshot.vertex_register_mapping[2]>=128U || snapshot.vertex_register_mapping[3]>=128U || snapshot.vertex_register_mapping[4]>=128U || snapshot.vertex_register_mapping[5]>=128U ||
            (snapshot.last_draw.indices_available &&
             snapshot.last_draw.indices.size() != snapshot.last_draw.index_count) ||
            (snapshot.last_draw.triangles_available &&
             (snapshot.last_draw.triangle_indices.size() % 3U) != 0U))
            return false;
        // Reject malformed shader IR before allocating or publishing any
        // restored GPU state. These bounds match the architectural register,
        // swizzle and texture-slot files exposed by XenosShaderProgram.
        const auto valid_instruction = [](const XenosShaderProgram::Instruction& ins) noexcept {
            if (static_cast<std::uint8_t>(ins.opcode) >
                    static_cast<std::uint8_t>(XenosShaderProgram::Opcode::ExportDepth) ||
                ins.destination >= 128U || ins.source_a >= 128U ||
                ins.source_b >= 128U || ins.source_c >= 128U ||
                ins.texture_slot >= 16U || ins.write_mask > 0x0FU ||
                ins.scalar_destination >= 128U || ins.scalar_source_a >= 128U ||
                ins.scalar_source_b >= 128U || ins.scalar_component_a >= 4U ||
                ins.scalar_component_b >= 4U || ins.scalar_write_mask > 0x0FU ||
                (ins.has_scalar_alu &&
                 !XenosScalarAlu::is_supported_opcode(ins.scalar_opcode)))
                return false;
            for (const auto component : ins.swizzle) if (component >= 4U) return false;
            for (const auto component : ins.swizzle_b) if (component >= 4U) return false;
            for (const auto component : ins.swizzle_c) if (component >= 4U) return false;
            return true;
        };
        const auto valid_shader_state = [](const XenosShaderProgram::State& state) noexcept {
            const auto finite_vec=[](const XenosShaderProgram::Vec4& value) noexcept {
                return std::all_of(value.begin(),value.end(),
                    [](float lane){return std::isfinite(lane);});
            };
            for(const auto& value:state.registers)if(!finite_vec(value))return false;
            for(const auto& value:state.constants)if(!finite_vec(value))return false;
            if(!finite_vec(state.exported_color)||!std::isfinite(state.exported_depth)||
               !std::isfinite(state.previous_scalar)||state.instruction_budget>1048576U)
                return false;
            for(const auto& sampler:state.samplers){
                if(static_cast<std::uint8_t>(sampler.min_filter)>
                       static_cast<std::uint8_t>(XenosTexture::Filter::Linear)||
                   static_cast<std::uint8_t>(sampler.mag_filter)>
                       static_cast<std::uint8_t>(XenosTexture::Filter::Linear)||
                   static_cast<std::uint8_t>(sampler.u)>
                       static_cast<std::uint8_t>(XenosTexture::Address::Mirror)||
                   static_cast<std::uint8_t>(sampler.v)>
                       static_cast<std::uint8_t>(XenosTexture::Address::Mirror)||
                   !std::isfinite(sampler.min_lod)||!std::isfinite(sampler.max_lod)||
                   !std::isfinite(sampler.lod_bias)||sampler.min_lod>sampler.max_lod)
                    return false;
            }
            return true;
        };
        const auto valid_linear_program = [&](const auto& program) noexcept {
            return std::all_of(program.begin(), program.end(), valid_instruction);
        };
        const auto valid_flow_program = [](const auto& flow, std::size_t alu_size) noexcept {
            for (const auto& instruction : flow) {
                if (static_cast<std::uint8_t>(instruction.opcode) >
                        static_cast<std::uint8_t>(XenosShaderProgram::FlowOpcode::End) ||
                    instruction.predicate_register >= 128U ||
                    instruction.predicate_component >= 4U)
                    return false;
                if (instruction.opcode == XenosShaderProgram::FlowOpcode::Alu &&
                    instruction.alu_index >= alu_size)
                    return false;
                if ((instruction.opcode == XenosShaderProgram::FlowOpcode::BranchZero ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::BranchNonZero ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::BranchBoolFalse ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::BranchBoolTrue ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::Jump ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::Call ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::LoopBegin ||
                     instruction.opcode == XenosShaderProgram::FlowOpcode::LoopEnd) &&
                    instruction.target > flow.size())
                    return false;
            }
            return true;
        };
        if (!valid_linear_program(snapshot.fragment_program) ||
            !valid_linear_program(snapshot.fragment_alu_program) ||
            !valid_linear_program(snapshot.vertex_program) ||
            !valid_linear_program(snapshot.vertex_alu_program) ||
            !valid_flow_program(snapshot.fragment_flow_program,
                                snapshot.fragment_alu_program.size()) ||
            !valid_flow_program(snapshot.vertex_flow_program,
                                snapshot.vertex_alu_program.size()) ||
            !valid_shader_state(snapshot.fragment_state) ||
            !valid_shader_state(snapshot.vertex_state) ||
            (snapshot.fragment_program_enabled &&
             (snapshot.fragment_program.empty() ||
              !snapshot.fragment_flow_program.empty() ||
              !snapshot.fragment_alu_program.empty())) ||
            (snapshot.fragment_control_flow_enabled &&
             (snapshot.fragment_flow_program.empty() ||
              snapshot.fragment_alu_program.empty() ||
              !snapshot.fragment_program.empty())) ||
            (snapshot.vertex_program_enabled &&
             (snapshot.vertex_program.empty() ||
              !snapshot.vertex_flow_program.empty() ||
              !snapshot.vertex_alu_program.empty())) ||
            (snapshot.vertex_control_flow_enabled &&
             (snapshot.vertex_flow_program.empty() ||
              snapshot.vertex_alu_program.empty() ||
              !snapshot.vertex_program.empty())))
            return false;
        std::size_t snapshot_indirect_dwords =
            snapshot.pending_indirect_root.size();
        for (const auto& child : snapshot.pending_indirect_descendants) {
            if (child.size() > maximum_retained_indirect_buffer_dwords -
                                   snapshot_indirect_dwords)
                return false;
            snapshot_indirect_dwords += child.size();
        }
        if (snapshot_indirect_dwords > maximum_retained_indirect_buffer_dwords)
            return false;
        if (!XenosFramebuffer::valid_snapshot(snapshot.framebuffer))
            return false;
        // A configured ring must restore with both cursors inside the
        // capacity decoded from CP_RB_CNTL. An unconfigured (zero-base) ring
        // remains valid during device initialization.
        const auto snapshot_ring_base =
            snapshot.registers[cp_rb_base_index] & 0xFFFFFFFCU;
        const auto snapshot_ring_size_log2 =
            snapshot.registers[cp_rb_cntl_index] & 0x3FU;
        const auto snapshot_ring_size = snapshot_ring_size_log2 <= 1U ? 8U :
            (snapshot_ring_size_log2 > 22U ? (1U << 23U) :
             (1U << (snapshot_ring_size_log2 + 1U)));
        if (snapshot_ring_base != 0U &&
            (snapshot.registers[cp_rb_rptr_index] >= snapshot_ring_size ||
             snapshot.registers[cp_rb_wptr_index] >= snapshot_ring_size))
            return false;
        if (snapshot.vertex_layout_valid &&
            !XenosVertexPipeline::valid(snapshot.vertex_layout))
            return false;
        // Stage every allocation-bearing component before publishing any
        // guest-visible GPU state. A framebuffer copy succeeding must not be
        // followed by a vector allocation failure that leaves a mixed device.
        XenosFramebuffer restored_framebuffer;
        if (!restored_framebuffer.restore_snapshot(snapshot.framebuffer))
            return false;
        std::vector<std::uint32_t> restored_registers;
        DrawSubmission restored_draw;
        std::vector<std::uint32_t> restored_pending_stream;
        std::vector<std::uint32_t> restored_indirect_root;
        std::vector<std::vector<std::uint32_t>> restored_indirect_descendants;
        std::vector<XenosShaderProgram::Instruction> restored_fragment_program,restored_fragment_alu,restored_vertex_program,restored_vertex_alu;
        std::vector<XenosShaderProgram::FlowInstruction> restored_fragment_flow,restored_vertex_flow;
        try {
            restored_registers = snapshot.registers;
            restored_draw = snapshot.last_draw;
            restored_pending_stream = snapshot.pending_stream;
            restored_indirect_root = snapshot.pending_indirect_root;
            restored_indirect_descendants = snapshot.pending_indirect_descendants;
            restored_fragment_program=snapshot.fragment_program; restored_fragment_flow=snapshot.fragment_flow_program; restored_fragment_alu=snapshot.fragment_alu_program;
            restored_vertex_program=snapshot.vertex_program; restored_vertex_flow=snapshot.vertex_flow_program; restored_vertex_alu=snapshot.vertex_alu_program;
        } catch (...) {
            return false;
        }

        // All remaining publication operations are swaps or scalar copies.
        // Host callback wiring stays on this live processor and is invoked
        // only after the complete saved GPU state has been installed.
        registers_.swap(restored_registers);
        framebuffer_.swap_snapshot_state(restored_framebuffer);
        using std::swap;
        swap(last_draw_, restored_draw);
        wait_pending_ = snapshot.wait_pending;
        pending_stream_.swap(restored_pending_stream);
        pending_indirect_root_.swap(restored_indirect_root);
        pending_indirect_descendants_.swap(restored_indirect_descendants);
        pending_stream_cursor_ = snapshot.pending_stream_cursor;
        pending_indirect_child_index_ = snapshot.pending_indirect_child_index;
        pending_indirect_resume_ = snapshot.pending_indirect_resume;
        vertex_layout_ = snapshot.vertex_layout;
        vertex_layout_valid_ = snapshot.vertex_layout_valid;
        draw_count_ = snapshot.draw_count;
        event_write_completion_count_ = snapshot.event_write_completion_count;
        blend_state_supported_ = snapshot.blend_state_supported;
        alu_constant_written_ = snapshot.alu_constant_written;
        bool_constant_written_ = snapshot.bool_constant_written;
        interrupt_enabled_ = snapshot.interrupt_enabled;
        interrupt_pending_ = snapshot.interrupt_pending;
        fragment_program_.swap(restored_fragment_program); fragment_flow_program_.swap(restored_fragment_flow); fragment_alu_program_.swap(restored_fragment_alu);
        vertex_program_.swap(restored_vertex_program); vertex_flow_program_.swap(restored_vertex_flow); vertex_alu_program_.swap(restored_vertex_alu);
        fragment_state_=snapshot.fragment_state; vertex_state_=snapshot.vertex_state;
        fragment_program_enabled_=snapshot.fragment_program_enabled; fragment_control_flow_enabled_=snapshot.fragment_control_flow_enabled;
        vertex_program_enabled_=snapshot.vertex_program_enabled; vertex_control_flow_enabled_=snapshot.vertex_control_flow_enabled;
        vertex_position_input_=snapshot.vertex_register_mapping[0]; vertex_color_input_=snapshot.vertex_register_mapping[1]; vertex_texcoord_input_=snapshot.vertex_register_mapping[2];
        vertex_position_output_=snapshot.vertex_register_mapping[3]; vertex_color_output_=snapshot.vertex_register_mapping[4]; vertex_texcoord_output_=snapshot.vertex_register_mapping[5];
        for(std::size_t slot=0;slot<16U;++slot){
            fragment_state_.textures[slot]=snapshot.fragment_texture_bound[slot]?&texture_bindings_[slot]:nullptr;
            vertex_state_.textures[slot]=snapshot.vertex_texture_bound[slot]?&texture_bindings_[slot]:nullptr;
        }
        if (interrupt_enabled_ && interrupt_pending_ && interrupt_request_ != nullptr)
            interrupt_request_(interrupt_request_context_);
        return true;
    }
    // Publish prevalidated guest-visible GPU state without allocation.
    // Host interrupt callback wiring remains attached to the live processor.
    void swap_snapshot_state(XenosCommandProcessor& other) noexcept {
        using std::swap;
        registers_.swap(other.registers_);
        swap(wait_pending_, other.wait_pending_);
        pending_stream_.swap(other.pending_stream_);
        pending_indirect_root_.swap(other.pending_indirect_root_);
        pending_indirect_descendants_.swap(other.pending_indirect_descendants_);
        swap(pending_stream_cursor_, other.pending_stream_cursor_);
        swap(pending_indirect_child_index_, other.pending_indirect_child_index_);
        swap(pending_indirect_resume_, other.pending_indirect_resume_);
        framebuffer_.swap_snapshot_state(other.framebuffer_);
        swap(last_draw_, other.last_draw_);
        swap(vertex_layout_, other.vertex_layout_);
        swap(vertex_layout_valid_, other.vertex_layout_valid_);
        swap(draw_count_, other.draw_count_);
        swap(event_write_completion_count_, other.event_write_completion_count_);
        swap(blend_state_supported_, other.blend_state_supported_);
        swap(alu_constant_written_, other.alu_constant_written_);
        swap(bool_constant_written_, other.bool_constant_written_);
        swap(interrupt_enabled_, other.interrupt_enabled_);
        swap(interrupt_pending_, other.interrupt_pending_);
        fragment_program_.swap(other.fragment_program_); fragment_flow_program_.swap(other.fragment_flow_program_); fragment_alu_program_.swap(other.fragment_alu_program_); swap(fragment_state_,other.fragment_state_);
        swap(fragment_program_enabled_,other.fragment_program_enabled_); swap(fragment_control_flow_enabled_,other.fragment_control_flow_enabled_);
        vertex_program_.swap(other.vertex_program_); vertex_flow_program_.swap(other.vertex_flow_program_); vertex_alu_program_.swap(other.vertex_alu_program_); swap(vertex_state_,other.vertex_state_);
        swap(vertex_program_enabled_,other.vertex_program_enabled_); swap(vertex_control_flow_enabled_,other.vertex_control_flow_enabled_);
        swap(vertex_position_input_,other.vertex_position_input_); swap(vertex_color_input_,other.vertex_color_input_); swap(vertex_texcoord_input_,other.vertex_texcoord_input_);
        swap(vertex_position_output_,other.vertex_position_output_); swap(vertex_color_output_,other.vertex_color_output_); swap(vertex_texcoord_output_,other.vertex_texcoord_output_);
        // Texture bindings and reader callbacks are host-owned, so rebind the
        // restored shader states to each processor's own live texture slots.
        for(std::size_t slot=0;slot<16U;++slot){
            const bool fragment_bound=fragment_state_.textures[slot]!=nullptr;
            const bool vertex_bound=vertex_state_.textures[slot]!=nullptr;
            const bool other_fragment_bound=other.fragment_state_.textures[slot]!=nullptr;
            const bool other_vertex_bound=other.vertex_state_.textures[slot]!=nullptr;
            fragment_state_.textures[slot]=fragment_bound?&texture_bindings_[slot]:nullptr;
            vertex_state_.textures[slot]=vertex_bound?&texture_bindings_[slot]:nullptr;
            other.fragment_state_.textures[slot]=other_fragment_bound?&other.texture_bindings_[slot]:nullptr;
            other.vertex_state_.textures[slot]=other_vertex_bound?&other.texture_bindings_[slot]:nullptr;
        }
        // IRQ delivery is intentionally not performed here. The machine
        // owner publishes the CPU snapshot first, then reconciles the line;
        // invoking a host callback mid-commit could mutate a half-restored CPU.
    }
    [[nodiscard]] const DrawSubmission& last_draw() const noexcept {
        return last_draw_;
    }
    // Expose the hardware register banks without copying them. Each Xenos
    // fetch group occupies six DWORDs and contains three vertex fetch
    // constants of two DWORDs each (96 vertex fetch constants total).
    [[nodiscard]] bool read_register_range(std::uint16_t first,
        std::span<std::uint32_t> output) const noexcept {
        if (output.empty() || first >= registers_.size() ||
            output.size() > registers_.size() - first) return false;
        for (std::size_t i=0;i<output.size();++i)
            output[i]=registers_[static_cast<std::size_t>(first)+i];
        return true;
    }
    struct VertexFetchConstant {
        std::uint32_t type{0};
        std::uint32_t address_dwords{0};
        std::uint32_t endian{0};
        std::uint32_t size_words{0};
        [[nodiscard]] bool is_vertex_buffer() const noexcept { return type == 3U; }
        [[nodiscard]] std::uint64_t byte_address() const noexcept {
            return static_cast<std::uint64_t>(address_dwords) * 4U;
        }
        [[nodiscard]] std::uint64_t byte_size() const noexcept {
            return static_cast<std::uint64_t>(size_words) * 4U;
        }
    };
    struct TextureFetchConstant {
        std::uint32_t type{},format{},endian{},pitch_blocks{},base_address{};
        std::uint32_t width{},height{},depth{},dimension{},mip_address{};
        std::uint32_t mip_min{},mip_max{},swizzle{},sign_bits{},clamp_bits{};
        bool tiled{},stacked{},packed_mips{},normalized{};
        [[nodiscard]] bool valid_2d() const noexcept {
            return type==2U&&dimension==1U&&width!=0U&&height!=0U&&
                width<=8192U&&height<=8192U;
        }
        [[nodiscard]] std::uint64_t byte_address() const noexcept {
            return static_cast<std::uint64_t>(base_address)<<12U;
        }
    };
    [[nodiscard]] bool read_texture_fetch_constant(std::uint32_t index,
        TextureFetchConstant& output) const noexcept {
        if(index>=32U)return false;
        std::array<std::uint32_t,6> w{};
        const auto first=static_cast<std::uint16_t>(0x4800U+index*6U);
        if(!read_register_range(first,w))return false;
        TextureFetchConstant d{};
        d.type=w[0]&3U;
        d.sign_bits=(w[0]>>2U)&0xFFU;
        d.clamp_bits=(w[0]>>10U)&0x1FFU;
        d.pitch_blocks=(w[0]>>22U)&0x1FFU;
        d.tiled=(w[0]>>31U)!=0U;
        d.format=w[1]&0x3FU;
        d.endian=(w[1]>>6U)&3U;
        d.stacked=((w[1]>>10U)&1U)!=0U;
        d.base_address=(w[1]>>12U)&0xFFFFFU;
        d.width=(w[2]&0x1FFFU)+1U;
        d.height=((w[2]>>13U)&0x1FFFU)+1U;
        d.depth=(w[2]>>26U)&0x3FU;
        d.normalized=(w[3]&1U)==0U;
        d.swizzle=(w[3]>>1U)&0xFFFU;
        d.mip_min=(w[4]>>2U)&0xFU;
        d.mip_max=(w[4]>>6U)&0xFU;
        d.mip_address=w[5]>>12U;
        d.dimension=(w[5]>>9U)&3U;
        d.packed_mips=((w[5]>>11U)&1U)!=0U;
        d.mip_address&=0xFFFFFU;
        if(d.type!=2U||d.width>8192U||d.height>8192U||
           d.mip_max>15U||d.mip_min>d.mip_max)return false;
        output=d;return true;
    }
    struct TextureReadContext {
        XenosTexture::ReadDword reader{};
        void* context{};
        std::uint32_t endian{};
    };
    static bool read_texture_word_with_endian(void* opaque,std::uint32_t address,
        std::uint32_t& value) noexcept {
        auto* context=static_cast<TextureReadContext*>(opaque);
        if(context==nullptr||context->reader==nullptr||
           !context->reader(context->context,address,value))return false;
        std::uint32_t converted{};
        if(!apply_xenos_endian(value,context->endian,converted))return false;
        value=converted;
        return true;
    }

    [[nodiscard]] bool bind_texture_fetch_constant(std::uint32_t fetch_index,
        std::uint8_t shader_slot,XenosTexture::ReadDword reader,
        void* memory_context,const XenosTexture::Sampler& sampler) noexcept {
        if(shader_slot>=16U||reader==nullptr)return false;
        TextureFetchConstant descriptor{};
        if(!read_texture_fetch_constant(fetch_index,descriptor)||
           !descriptor.valid_2d()||descriptor.stacked||
           descriptor.packed_mips||!descriptor.normalized||
           descriptor.mip_min!=0U)return false;
        XenosTexture::Format format{};
        switch(descriptor.format){
        case 6U: format=XenosTexture::Format::RGBA8;break;
        case 8U: case 9U: case 2U: format=XenosTexture::Format::R8;break;
        case 10U: format=XenosTexture::Format::RG8;break;
        case 18U: format=XenosTexture::Format::DXT1;break;
        case 19U: format=XenosTexture::Format::DXT3;break;
        case 20U: format=XenosTexture::Format::DXT5;break;
        default:return false;
        }
        const bool block_compressed=format==XenosTexture::Format::DXT1||
            format==XenosTexture::Format::DXT3||
            format==XenosTexture::Format::DXT5;
        // Fetch-constant pitch is measured in 32-texel blocks. BC formats
        // store 4x4 texel blocks, so convert the texel pitch to compressed
        // block rows before multiplying by bytes per block.
        const std::uint64_t pitch_texels=
            static_cast<std::uint64_t>(descriptor.pitch_blocks)*32U;
        const std::uint64_t aligned_pitch_texels=
            (pitch_texels+31U)&~std::uint64_t{31U};
        if(aligned_pitch_texels<descriptor.width)return false;
        const std::uint64_t pitch=block_compressed
            ? (aligned_pitch_texels/4U)*
                (format==XenosTexture::Format::DXT1?8U:16U)
            : aligned_pitch_texels*XenosTexture::bytes_per_pixel(format);
        // Xenos linear texture rows require 256-byte alignment. Preserve
        // the guest-authored stride rather than silently widening it.
        if(pitch==0U||pitch>UINT32_MAX||
           (!descriptor.tiled&&(pitch&0xFFU)!=0U))return false;
        // Build off to the side so a malformed descriptor cannot leave a
        // half-configured binding or overwrite a previously working texture.
        if(descriptor.endian>3U)return false;
        // Xenos texture memory endian conversion is applied per fetched DWORD,
        // before the texel byte lanes are decoded by XenosTexture.
        const auto previous_context=texture_read_contexts_[shader_slot];
        texture_read_contexts_[shader_slot]=TextureReadContext{
            reader,memory_context,descriptor.endian};
        XenosTexture candidate;
        if(descriptor.tiled){
            // Native macro-tiled 2D is supported for a single base level.
            // Tiled mip chains and packed tails have separate address rules
            // and remain fail-closed until their subresource offsets are wired.
            if(descriptor.mip_max!=0U||descriptor.mip_address!=0U){
                texture_read_contexts_[shader_slot]=previous_context;
                return false;
            }
            const bool configured=block_compressed
                ? candidate.configure_xenos_tiled_compressed(format,
                    static_cast<std::uint32_t>(descriptor.byte_address()),
                    descriptor.width,descriptor.height,
                    descriptor.pitch_blocks*8U,
                    &XenosCommandProcessor::read_texture_word_with_endian,
                    &texture_read_contexts_[shader_slot])
                : candidate.configure_xenos_tiled(format,
                    static_cast<std::uint32_t>(descriptor.byte_address()),
                    descriptor.width,descriptor.height,
                    descriptor.pitch_blocks*32U,
                    &XenosCommandProcessor::read_texture_word_with_endian,
                    &texture_read_contexts_[shader_slot]);
            if(!configured){
                texture_read_contexts_[shader_slot]=previous_context;
                return false;
            }
            texture_bindings_[shader_slot]=candidate;
            texture_readers_[shader_slot]=reader;
            texture_contexts_[shader_slot]=memory_context;
            fragment_state_.samplers[shader_slot]=sampler;
            fragment_state_.textures[shader_slot]=&texture_bindings_[shader_slot];
            return true;
        }
        std::array<XenosTexture::Level,16> levels{};
        std::uint32_t level_count=1U;
        levels[0]=XenosTexture::Level{
            static_cast<std::uint32_t>(descriptor.byte_address()),
            descriptor.width,descriptor.height,static_cast<std::uint32_t>(pitch)};
        // The Xenos base image and mip chain are separate guest allocations.
        // This bounded path supports 2D linear, unpacked chains with mip_min=0.
        // Sampling dimensions floor-halve the actual fetch dimensions;
        // storage strides use power-of-two-derived dimensions with 32x32
        // minimum block alignment and 256-byte linear-row alignment.
        // Consecutive mip addresses advance by the padded guest extent.
        // An aliased base/mip address has a distinct Xenos interpretation
        // (mipmapped allocation with a lower LOD clamp) and is not implemented
        // by this separate-allocation path. Reject it instead of silently
        // exposing only the base level.
        if(block_compressed&&descriptor.mip_max!=0U){
            // BC mip subresources need format-specific block extents and
            // allocation alignment. Keep the native binding fail-closed
            // rather than interpreting compressed levels as texel rows.
            texture_read_contexts_[shader_slot]=previous_context;
            return false;
        }
        if(descriptor.mip_max>0U && descriptor.mip_address!=0U &&
           descriptor.mip_address==descriptor.base_address) {
            texture_read_contexts_[shader_slot]=previous_context;
            return false;
        }
        if(descriptor.mip_address!=0U && descriptor.mip_max>0U) {
            const std::uint32_t max_dimension=(std::max)(descriptor.width,descriptor.height);
            std::uint32_t max_levels=1U;
            for(std::uint32_t d=max_dimension;d>1U;d>>=1U)++max_levels;
            if(descriptor.mip_max>=max_levels || descriptor.mip_max>=levels.size()) {
                texture_read_contexts_[shader_slot]=previous_context;
                return false;
            }
            const auto next_power=[](std::uint32_t v) noexcept {
                std::uint32_t p=1U; while(p<v && p<=4096U)p<<=1U; return p;
            };
            const std::uint32_t base_w=next_power(descriptor.width);
            const std::uint32_t base_h=next_power(descriptor.height);
            std::uint64_t mip_cursor=static_cast<std::uint64_t>(descriptor.mip_address)<<12U;
            for(std::uint32_t level=1U;level<=descriptor.mip_max;++level) {
                // Sampling dimensions follow floor-halving of the actual
                // fetch dimensions. Storage stride instead follows the
                // power-of-two-derived base extent, with a minimum 32x32
                // block footprint for every linear mip level.
                const std::uint32_t w=(std::max)(1U,descriptor.width>>level);
                const std::uint32_t h=(std::max)(1U,descriptor.height>>level);
                const std::uint32_t storage_w=(std::max)(32U,base_w>>level);
                const std::uint32_t storage_h=(std::max)(32U,base_h>>level);
                const std::uint64_t row_texels=(static_cast<std::uint64_t>(storage_w)+31U)&~std::uint64_t{31U};
                const std::uint64_t row_bytes=(row_texels*XenosTexture::bytes_per_pixel(format)+255U)&~std::uint64_t{255U};
                const std::uint64_t rows=(static_cast<std::uint64_t>(storage_h)+31U)&~std::uint64_t{31U};
                const std::uint64_t level_bytes=row_bytes*rows;
                if(row_bytes>UINT32_MAX || mip_cursor>UINT32_MAX ||
                   level_bytes==0U || mip_cursor+level_bytes>0x100000000ULL ||
                   (row_bytes&0xFFU)!=0U) {
                    texture_read_contexts_[shader_slot]=previous_context;
                    return false;
                }
                levels[level_count++]=XenosTexture::Level{
                    static_cast<std::uint32_t>(mip_cursor),w,h,
                    static_cast<std::uint32_t>(row_bytes)};
                mip_cursor+=level_bytes;
            }
        } else if(descriptor.mip_max!=0U && descriptor.mip_address==0U) {
            // A zero mip address means the guest has not allocated a mip chain.
            level_count=1U;
        }
        if(!candidate.configure(format,
            std::span<const XenosTexture::Level>(levels.data(),level_count),
            &XenosCommandProcessor::read_texture_word_with_endian,
            &texture_read_contexts_[shader_slot])) {
            texture_read_contexts_[shader_slot]=previous_context;
            return false;
        }
        texture_bindings_[shader_slot]=candidate;
        texture_readers_[shader_slot]=reader;
        texture_contexts_[shader_slot]=memory_context;
        fragment_state_.samplers[shader_slot]=sampler;
        fragment_state_.textures[shader_slot]=&texture_bindings_[shader_slot];
        return true;
    }

    [[nodiscard]] bool read_vertex_fetch_constant(std::uint32_t index,
        VertexFetchConstant& output) const noexcept {
        if (index >= 96U) return false;
        // Xenos vertex fetch constants are exactly two DWORDs, not six.
        // DWORD0: type[1:0], physical address in DWORDs[31:2].
        // DWORD1: endian[1:0], size in DWORDs[25:2].
        std::array<std::uint32_t,2> words{};
        const auto first=static_cast<std::uint16_t>(0x4800U+index*2U);
        if (!read_register_range(first, words)) return false;
        VertexFetchConstant decoded{};
        decoded.type = words[0] & 0x3U;
        decoded.address_dwords = words[0] >> 2U;
        decoded.endian = words[1] & 0x3U;
        decoded.size_words = (words[1] >> 2U) & 0x00FFFFFFU;
        if (decoded.type == 3U && decoded.size_words == 0U) return false;
        output = decoded;
        return true;
    }
    [[nodiscard]] bool read_alu_constant(std::uint32_t index,
        std::array<std::uint32_t,4>& output) const noexcept {
        if (index >= 512U) return false;
        return read_register_range(static_cast<std::uint16_t>(0x4000U+index*4U),
                                   output);
    }
    [[nodiscard]] static constexpr std::uint32_t vertex_element_byte_size(
        VertexElementFormat format) noexcept {
        return onix360::gpu::vertex_element_byte_size(format);
    }

    [[nodiscard]] bool build_vertex_layout_from_fetch(
        std::span<const std::array<std::uint32_t,3>> shader_fetches,
        std::uint32_t vertex_count,
        std::uint32_t position_destination_register,
        std::uint32_t color_destination_register,
        XenosVertexPipeline::Layout& output,
        std::uint32_t texcoord_destination_register = 2U) const noexcept {
        if (shader_fetches.empty() || shader_fetches.size() > 16U ||
            vertex_count == 0U || position_destination_register >= 64U ||
            color_destination_register >= 64U ||
            texcoord_destination_register >= 64U) return false;
        XenosVertexPipeline::Layout layout{};
        std::uint16_t position_element = 0xFFFFU;
        std::uint16_t color_element = 0xFFFFU;
        std::uint16_t texcoord_element = 0xFFFFU;
        std::uint32_t stream_index = 0U;
        for (const auto& words : shader_fetches) {
            XenosVertexPipeline::NativeVertexFetchInstruction instruction{};
            if (!XenosVertexPipeline::decode_native_vfetch(words, instruction))
                return false;
            VertexFetchConstant fetch{};
            if (!read_vertex_fetch_constant(instruction.fetch_constant_index, fetch) ||
                !fetch.is_vertex_buffer() || fetch.byte_address() > UINT32_MAX ||
                fetch.byte_size() == 0U)
                return false;
            const auto stride = static_cast<std::uint32_t>(instruction.stride_dwords) * 4U;
            if (stride == 0U || stride > UINT16_MAX ||
                stream_index >= layout.streams.size())
                return false;
            std::uint32_t element_offset = 0U;
            if (instruction.offset_dwords < 0) return false;
            const auto offset64=static_cast<std::uint64_t>(instruction.offset_dwords)*4U;
            if(offset64>UINT16_MAX)return false;
            element_offset=static_cast<std::uint32_t>(offset64);
            VertexElement element{};
            if (!XenosVertexPipeline::decode_native_vertex_element(
                    instruction.format, instruction.component_signed != 0U,
                    instruction.number_format == 0U,
                    static_cast<std::uint16_t>(stream_index),
                    static_cast<std::uint16_t>(element_offset), element))
                return false;
            const auto element_bytes = vertex_element_byte_size(element.format);
            const auto element_end = static_cast<std::uint64_t>(element_offset) +
                                     element_bytes;
            const auto final_vertex_end =
                static_cast<std::uint64_t>(stride) * (vertex_count - 1U) +
                element_end;
            if (element_bytes == 0U || element_end > stride ||
                final_vertex_end > fetch.byte_size())
                return false;
            // Each VFETCH names its own base and stride. A stream is bound
            // independently; the shader destination register identifies the
            // semantic consumed by the vertex shader.
            layout.streams[stream_index] = VertexStream{
                static_cast<std::uint32_t>(fetch.byte_address()), stride,
                vertex_count, fetch.endian};
            if (instruction.destination_register == position_destination_register)
                position_element = static_cast<std::uint16_t>(layout.element_count);
            if (instruction.destination_register == color_destination_register)
                color_element = static_cast<std::uint16_t>(layout.element_count);
            if (instruction.destination_register == texcoord_destination_register)
                texcoord_element = static_cast<std::uint16_t>(layout.element_count);
            if (layout.element_count >= layout.elements.size()) return false;
            layout.elements[layout.element_count++] = element;
            ++stream_index;
        }
        if (position_element == 0xFFFFU) return false;
        layout.position_element = static_cast<std::uint8_t>(position_element);
        if (color_element != 0xFFFFU)
            layout.color_element = static_cast<std::uint8_t>(color_element);
        if (texcoord_element != 0xFFFFU)
            layout.texcoord_element = static_cast<std::uint8_t>(texcoord_element);
        if (!XenosVertexPipeline::valid(layout)) return false;
        output = layout;
        return true;
    }

    [[nodiscard]] bool bind_vertex_fetch_constant(
        std::uint32_t fetch_index, std::uint32_t stream_index,
        std::uint32_t stride, std::uint32_t vertex_count,
        XenosVertexPipeline::Layout& layout) const noexcept {
        if (stream_index >= layout.streams.size() || stride == 0U ||
            vertex_count == 0U) return false;
        VertexFetchConstant fetch{};
        if (!read_vertex_fetch_constant(fetch_index, fetch) ||
            !fetch.is_vertex_buffer() || fetch.byte_address() > UINT32_MAX ||
            fetch.byte_size() < stride ||
            static_cast<std::uint64_t>(stride) * vertex_count > fetch.byte_size())
            return false;
        layout.streams[stream_index] = VertexStream{
            static_cast<std::uint32_t>(fetch.byte_address()), stride,
            vertex_count, fetch.endian};
        return true;
    }
    [[nodiscard]] bool configure_vertex_layout(
        const XenosVertexPipeline::Layout& layout) noexcept {
        if (!XenosVertexPipeline::valid(layout)) return false;
        vertex_layout_ = layout;
        vertex_layout_valid_ = true;
        return true;
    }
    [[nodiscard]] bool configure_vertex_layout_from_shader_fetches(
        std::span<const std::array<std::uint32_t,3>> shader_fetches,
        std::uint32_t vertex_count,
        std::uint32_t position_destination_register,
        std::uint32_t color_destination_register) noexcept {
        XenosVertexPipeline::Layout decoded{};
        if (!build_vertex_layout_from_fetch(shader_fetches, vertex_count,
                position_destination_register, color_destination_register,
                decoded))
            return false;
        return configure_vertex_layout(decoded);
    }
    [[nodiscard]] bool render_last_draw() noexcept {
        if (!blend_state_supported_ || !vertex_layout_valid_ ||
            physical_read_ == nullptr ||
            !XenosVertexPipeline::valid(vertex_layout_)) return false;
        XenosVertexPipeline::ScreenTransform screen_transform{};
        if(!XenosVertexPipeline::make_screen_transform(
               vertex_layout_,screen_transform))return false;
        const auto decode_vertex=[&](std::uint32_t index,
                                    GuestVertex& guest,
                                    ClipVertex& clip) noexcept {
            if(!XenosVertexPipeline::fetch_validated(vertex_layout_,index,
                    physical_read_,physical_read_context_,guest)) return false;
            if(vertex_program_enabled_||vertex_control_flow_enabled_){
                auto state=vertex_state_;
                state.registers[vertex_position_input_]=guest.position;
                state.registers[vertex_color_input_]=guest.color;
                state.registers[vertex_texcoord_input_]=guest.texcoord;
                state.instruction_pointer=0U;
                bool shader_ok=false;
                if(vertex_control_flow_enabled_){
                    XenosShaderProgram::FlowState flow_state{};
                    flow_state.budget=65536U;
                    shader_ok=XenosShaderProgram::execute_control_flow(
                        vertex_flow_program_,vertex_alu_program_,state,
                        flow_state,65536U)&&flow_state.ended;
                }else{
                    state.instruction_budget=static_cast<std::uint32_t>(
                        (std::min<std::size_t>)(4096U,vertex_program_.size()));
                    shader_ok=XenosShaderProgram::execute_discard_on_failure(
                        vertex_program_,state,0U,
                        static_cast<std::uint32_t>(vertex_program_.size()));
                }
                if(!shader_ok)return false;
                guest.position=state.registers[vertex_position_output_];
                guest.color=state.registers[vertex_color_output_];
                guest.texcoord=state.registers[vertex_texcoord_output_];
                guest.has_position=true;
                guest.has_color=true;
                guest.has_texcoord=true;
            }
            return XenosVertexPipeline::transform_validated(
                vertex_layout_,guest,clip);
        };

        // Resolve every unique vertex before touching the framebuffer. This
        // both avoids refetching shared indices across adjacent primitives and
        // makes guest-memory/shader failures deterministic before rasterization.
        // Reuse per-device scratch storage across draws. This processor is
        // single-owner during command execution; keeping the scratch here avoids
        // allocator churn without introducing global/static shared buffers.
        auto& referenced_indices = referenced_indices_scratch_;
        auto& prepared_vertices = prepared_vertices_scratch_;
        referenced_indices.clear();
        prepared_vertices.clear();
        // Bound the temporary host-side working set for a single draw. The
        // limit covers the logical index list plus decoded unique vertices;
        // it is intentionally conservative for low-memory hosts.
        constexpr std::size_t kDrawScratchBudgetBytes = 4U * 1024U * 1024U;
        try {
            const std::vector<std::uint32_t>* source_indices = nullptr;
            if (last_draw_.triangles_available)
                source_indices = &last_draw_.triangle_indices;
            else if (last_draw_.lines_available)
                source_indices = &last_draw_.line_indices;
            else if (last_draw_.points_available)
                source_indices = &last_draw_.point_indices;
            else
                return false;
            if (source_indices->size() >
                kDrawScratchBudgetBytes / sizeof(std::uint32_t))
                return false;
            referenced_indices.assign(source_indices->begin(), source_indices->end());
            // Canonicalize the reusable lookup list without changing the
            // primitive's source index order.
            (void)prepare_sorted_unique_vertex_indices(referenced_indices);
            const auto index_bytes = referenced_indices.size() * sizeof(std::uint32_t);
            const auto remaining_bytes = kDrawScratchBudgetBytes - index_bytes;
            if (referenced_indices.size() >
                remaining_bytes / sizeof(PreparedVertex))
                return false;
            prepared_vertices.reserve(referenced_indices.size());
            for (const auto index : referenced_indices) {
                // Construct directly in the reserved destination slot. This
                // avoids materializing and moving a full PreparedVertex
                // temporary for every unique guest index.
                prepared_vertices.emplace_back();
                auto& prepared = prepared_vertices.back();
                prepared.index = index;
                if (!decode_vertex(index, prepared.guest, prepared.clip))
                    return false;
            }
        } catch (...) {
            prepared_vertices.clear();
            referenced_indices.clear();
            return false;
        }

        // Return the prepared record itself: rasterization consumes only
        // clip-space attributes, so copying the larger guest vertex on every
        // shared-index reference is unnecessary.
        // A tiny direct-mapped cache captures the strong locality of
        // adjacent primitives without allocating a table indexed by guest
        // vertex IDs (which may be sparse or attacker-controlled).
        std::array<const PreparedVertex*,64> prepared_vertex_lookup_cache{};
        const auto find_prepared_vertex=[&](std::uint32_t index) noexcept
            -> const PreparedVertex* {
            const auto slot=static_cast<std::size_t>(
                (index*0x9E3779B9U)>>26U);
            const auto* cached=prepared_vertex_lookup_cache[slot];
            if(cached!=nullptr&&cached->index==index)return cached;
            const auto found = std::lower_bound(
                prepared_vertices.begin(), prepared_vertices.end(), index,
                [](const PreparedVertex& vertex, std::uint32_t value) {
                    return vertex.index < value;
                });
            if(found==prepared_vertices.end()||found->index!=index)return nullptr;
            prepared_vertex_lookup_cache[slot]=&*found;
            return &*found;
        };

        // Rasterize against a reusable copy so late clipping, fragment-shader,
        // or raster failures cannot expose a partially updated guest frame.
        auto& render_target = framebuffer_render_scratch_;
        if (!render_target.copy_state_from(framebuffer_)) return false;

        if (last_draw_.triangles_available) {
            for (std::size_t i=0;i+2U<last_draw_.triangle_indices.size();i+=3U) {
                std::array<ClipVertex,3> clip{};
                for(std::size_t v=0;v<3U;++v) {
                    const auto* prepared=find_prepared_vertex(
                        last_draw_.triangle_indices[i+v]);
                    if(prepared==nullptr)return false;
                    clip[v]=prepared->clip;
                }
                std::array<ClipVertex,9> clipped{};
                std::size_t clipped_count=0U;
                if(!XenosVertexPipeline::clip_triangle(clip,clipped,clipped_count))
                    return false;
                for(std::size_t v=1U;v+1U<clipped_count;++v){
                    const ClipVertex tri[3]{clipped[0],clipped[v],clipped[v+1U]};
                    std::array<float,3> screen[3]{};
                    for(std::size_t k=0;k<3U;++k)
                        if(!XenosVertexPipeline::to_screen(screen_transform,tri[k],screen[k]))
                            return false;
                    if(!render_target.draw_triangle_interpolated(
                        screen[0],screen[1],screen[2],tri[0].color,tri[1].color,
                        tri[2].color,1.0F/tri[0].w,1.0F/tri[1].w,1.0F/tri[2].w,
                        &tri[0].texcoord,&tri[1].texcoord,&tri[2].texcoord,
                        (fragment_program_enabled_||fragment_control_flow_enabled_)?&XenosCommandProcessor::shade_fragment:nullptr,
                        (fragment_program_enabled_||fragment_control_flow_enabled_)?this:nullptr,
                        (fragment_control_flow_enabled_)?&XenosCommandProcessor::shade_fragment_depth:nullptr))
                        return false;
                }
            }
            framebuffer_.swap_snapshot_state(render_target);
            return true;
        }
        if (last_draw_.lines_available) {
            if ((last_draw_.line_indices.size()&1U)!=0U) return false;
            for(std::size_t i=0;i+1U<last_draw_.line_indices.size();i+=2U){
                const auto* prepared_a=find_prepared_vertex(last_draw_.line_indices[i]);
                const auto* prepared_b=find_prepared_vertex(last_draw_.line_indices[i+1U]);
                if(prepared_a==nullptr||prepared_b==nullptr)return false;
                const ClipVertex& a=prepared_a->clip;
                const ClipVertex& b=prepared_b->clip;
                ClipVertex clipped_a{},clipped_b{};
                bool visible=false;
                if(!XenosVertexPipeline::clip_line(a,b,clipped_a,clipped_b,visible))
                    return false;
                if(!visible) continue;
                std::array<float,3> sa{},sb{};
                if(!XenosVertexPipeline::to_screen(screen_transform,clipped_a,sa) ||
                   !XenosVertexPipeline::to_screen(screen_transform,clipped_b,sb)) return false;
                if(!render_target.draw_line_interpolated(sa,sb,
                    clipped_a.color,clipped_b.color,
                    1.0F/clipped_a.w,1.0F/clipped_b.w,
                    &clipped_a.texcoord,&clipped_b.texcoord,
                    (fragment_program_enabled_||fragment_control_flow_enabled_)?&XenosCommandProcessor::shade_fragment:nullptr,
                    (fragment_program_enabled_||fragment_control_flow_enabled_)?this:nullptr,
                        (fragment_control_flow_enabled_)?&XenosCommandProcessor::shade_fragment_depth:nullptr)) return false;
            }
            framebuffer_.swap_snapshot_state(render_target);
            return true;
        }
        if (last_draw_.points_available) {
            for(const auto index:last_draw_.point_indices){
                const auto* prepared=find_prepared_vertex(index);
                if(prepared==nullptr)return false;
                const ClipVertex& clip=prepared->clip;
                if(clip.w<=1.0e-6F || clip.x < -clip.w || clip.x > clip.w ||
                   clip.y < -clip.w || clip.y > clip.w ||
                   clip.z < 0.0F || clip.z > clip.w) continue;
                std::array<float,3> screen{};
                if(!XenosVertexPipeline::to_screen(screen_transform,clip,screen) ||
                   !render_target.draw_point_interpolated(
                       screen,clip.color,clip.texcoord,
                       (fragment_program_enabled_||fragment_control_flow_enabled_)?&XenosCommandProcessor::shade_fragment:nullptr,
                       (fragment_program_enabled_||fragment_control_flow_enabled_)?this:nullptr,
                        (fragment_control_flow_enabled_)?&XenosCommandProcessor::shade_fragment_depth:nullptr)) return false;
            }
            framebuffer_.swap_snapshot_state(render_target);
            return true;
        }
        return false;
    }
    [[nodiscard]] std::uint64_t draw_count() const noexcept { return draw_count_; }

    // Execute a guest-provided primary/secondary command stream with
    // access to physical memory for indirect buffers and WAIT_REG_MEM.
    enum class StreamResult : std::uint8_t { Completed, Pending, Error };

    // Detailed scheduler-facing result. Pending is reserved for a valid
    // WAIT_REG_MEM whose condition is currently false; malformed packets,
    // failed physical reads and unsupported commands remain Error.
    template <typename ReadDword>
    [[nodiscard]] StreamResult execute_stream_result(
        std::span<const std::uint32_t> stream,
        ReadDword&& read_dword) noexcept {
        if (stream.size() > maximum_command_stream_dwords)
            return StreamResult::Error;

        // A suspended primary stream is resumed only by presenting the same
        // immutable DWORD sequence again. Keep the cursor at the WAIT packet,
        // so commands committed before it are never dispatched twice.
        std::size_t cursor = 0U;
        if (!pending_stream_.empty()) {
            if (stream.size() != pending_stream_.size() ||
                !std::equal(stream.begin(), stream.end(),
                            pending_stream_.begin()))
                return StreamResult::Error;
            cursor = pending_stream_cursor_;
        } else {
            wait_pending_ = false;
        }
        const auto suspend_at = [&](std::size_t packet_cursor) noexcept {
            try {
                pending_stream_.assign(stream.begin(), stream.end());
            } catch (...) {
                std::vector<std::uint32_t>{}.swap(pending_stream_);
                pending_stream_cursor_ = 0U;
                wait_pending_ = false;
                return StreamResult::Error;
            }
            pending_stream_cursor_ = packet_cursor;
            wait_pending_ = true;
            return StreamResult::Pending;
        };
        const auto abort_submission = [&]() noexcept {
            // A failed submission cannot resume; release its potentially
            // large retained command copy instead of keeping idle capacity.
            std::vector<std::uint32_t>{}.swap(pending_stream_);
            pending_stream_cursor_ = 0U;
            std::vector<std::uint32_t>{}.swap(pending_indirect_root_);
            std::vector<std::vector<std::uint32_t>>{}.swap(
                pending_indirect_descendants_);
            pending_indirect_child_index_ = 0U;
            pending_indirect_resume_ = false;
            wait_pending_ = false;
            return StreamResult::Error;
        };
        std::size_t total_indirect_dwords = 0;
        std::size_t total_indirect_nodes = 0;
        bool resuming_indirect_tree = pending_indirect_resume_;
        std::vector<std::vector<std::uint32_t>> staged_descendants;
        std::size_t staged_child_index = 0U;
        if (resuming_indirect_tree) {
            staged_descendants = std::move(pending_indirect_descendants_);
            staged_child_index = pending_indirect_child_index_;
            pending_indirect_child_index_ = 0U;
            pending_indirect_resume_ = false;
        }
        while (cursor < stream.size()) {
            const auto packet_cursor = cursor;
            Pm4PacketView packet{};
            if (decode_one(stream, cursor, packet) != Pm4DecodeResult::Ok)
                return abort_submission();
            if (packet.type == Pm4PacketType::Type3 &&
                (packet.opcode == native_pm4_indirect_buffer_opcode ||
                 packet.opcode == native_pm4_indirect_buffer_pfd_opcode)) {
                const bool reuse_cached_tree = resuming_indirect_tree;
                resuming_indirect_tree = false;
                const auto cached_root = reuse_cached_tree
                    ? std::span<const std::uint32_t>(pending_indirect_root_)
                    : std::span<const std::uint32_t>{};
                const bool indirect_completed = execute_indirect_buffer(
                    packet, read_dword, 0U, total_indirect_dwords,
                    total_indirect_nodes, false, reuse_cached_tree,
                    cached_root, staged_descendants, staged_child_index);
                if (!indirect_completed) {
                    if (wait_pending_) {
                        // Preserve the root command words as well as the
                        // descendants. The guest may mutate its indirect
                        // buffer while the scheduler is waiting; resumption
                        // must execute the exact tree that was preflighted.
                        pending_indirect_root_ =
                            std::move(indirect_buffer_scratch_[0]);
                        pending_indirect_descendants_ =
                            std::move(staged_descendants);
                        pending_indirect_child_index_ = staged_child_index;
                        pending_indirect_resume_ = true;
                        const auto suspended = suspend_at(packet_cursor);
                        if (suspended != StreamResult::Pending) {
                            std::vector<std::uint32_t>{}.swap(
                                pending_indirect_root_);
                            std::vector<std::vector<std::uint32_t>>{}.swap(
                                pending_indirect_descendants_);
                            pending_indirect_child_index_ = 0U;
                            pending_indirect_resume_ = false;
                        }
                        return suspended;
                    }
                    return abort_submission();
                }
                std::vector<std::uint32_t>{}.swap(pending_indirect_root_);
            } else if (packet.type == Pm4PacketType::Type3 &&
                       packet.opcode == native_pm4_wait_reg_mem_opcode) {
                bool matched = false;
                const auto result =
                    evaluate_wait_reg_mem(packet, read_dword, matched);
                if (result == WaitResult::Pending) {
                    return suspend_at(packet_cursor);
                }
                if (result != WaitResult::Satisfied || !matched) {
                    return abort_submission();
                }
            } else if (!execute_packet_with_memory(packet, read_dword)) {
                return abort_submission();
            }
        }
        // Completion ends the continuation lifetime. Do not retain a
        // command-buffer-sized allocation after the scheduler has finished.
        std::vector<std::uint32_t>{}.swap(pending_stream_);
        std::vector<std::uint32_t>{}.swap(pending_indirect_root_);
        std::vector<std::vector<std::uint32_t>>{}.swap(
            pending_indirect_descendants_);
        pending_indirect_child_index_ = 0U;
        pending_indirect_resume_ = false;
        pending_stream_cursor_ = 0U;
        wait_pending_ = false;
        return StreamResult::Completed;
    }

    // Explicitly discard a suspended primary submission (for reset, device
    // teardown, or guest command-buffer replacement).
    void cancel_pending_stream() noexcept {
        // Cancellation is an explicit lifetime boundary; release storage as
        // well as clearing the logical continuation. An indirect WAIT leaves
        // its root staging vector empty but may retain a large capacity, so
        // discard those per-level allocations too rather than pinning memory
        // after the scheduler abandons the submission.
        std::vector<std::uint32_t>{}.swap(pending_stream_);
        std::vector<std::uint32_t>{}.swap(pending_indirect_root_);
        std::vector<std::vector<std::uint32_t>>{}.swap(
            pending_indirect_descendants_);
        pending_indirect_child_index_ = 0U;
        pending_indirect_resume_ = false;
        for (auto& buffer : indirect_buffer_scratch_)
            std::vector<std::uint32_t>{}.swap(buffer);
        pending_stream_cursor_ = 0U;
        wait_pending_ = false;
    }

    template <typename ReadDword>
    [[nodiscard]] bool execute_stream(std::span<const std::uint32_t> stream,
                                      ReadDword&& read_dword) noexcept {
        return execute_stream_result(stream, std::forward<ReadDword>(read_dword)) ==
            StreamResult::Completed;
    }

    // Xenos register aperture exposed by the Xbox 360 guest MMIO map.
    // Register values are stored as host integers; guest accesses are big-endian.
    static constexpr std::uint32_t mmio_base = 0x7FC80000U;
    static constexpr std::uint32_t mmio_size = 0x00020000U;

    [[nodiscard]] bool read_mmio(std::uint32_t address,
                                 std::span<std::uint8_t> output) const noexcept {
        if (output.empty() || output.size() > 4U ||
            address < mmio_base || address - mmio_base >= mmio_size ||
            (address & 3U) + output.size() > 4U)
            return false;
        const auto index = (address - mmio_base) / 4U;
        if (index >= registers_.size()) return false;
        const auto value = registers_[index];
        const auto byte_offset = address & 3U;
        for (std::size_t i = 0; i < output.size(); ++i) {
            const auto shift = 24U - static_cast<unsigned>(byte_offset + i) * 8U;
            output[i] = static_cast<std::uint8_t>(value >> shift);
        }
        return true;
    }

    [[nodiscard]] bool write_mmio(std::uint32_t address,
                                  std::span<const std::uint8_t> input) noexcept {
        if (input.empty() || input.size() > 4U ||
            address < mmio_base || address - mmio_base >= mmio_size ||
            (address & 3U) + input.size() > 4U)
            return false;
        const auto index = (address - mmio_base) / 4U;
        if (index >= registers_.size()) return false;
        auto value = registers_[index];
        const auto byte_offset = address & 3U;
        for (std::size_t i = 0; i < input.size(); ++i) {
            const auto shift = 24U - static_cast<unsigned>(byte_offset + i) * 8U;
            const auto mask = static_cast<std::uint32_t>(0xFFU) << shift;
            value = (value & ~mask) |
                (static_cast<std::uint32_t>(input[i]) << shift);
        }
        return write_register(static_cast<std::uint16_t>(index), value);
    }

    // Command-processor interrupt register indices cross-checked against
    // Xenia's Xenos register table; field positions and basic mask/status/ack
    // behavior are cross-checked against public Yamato definitions and drivers.
    // Exact Xenos source-generation conditions remain to be validated.
    // Scratch-register writeback window, cross-checked against Xenia's
    // Xenos register table and CommandProcessor::WriteRegister behavior.
    static constexpr std::uint16_t scratch_umsk_index = 0x01DCU;
    static constexpr std::uint16_t scratch_addr_index = 0x01DDU;
    static constexpr std::uint16_t scratch_reg0_index = 0x0578U;
    static constexpr std::uint16_t scratch_reg7_index = 0x057FU;

    static constexpr std::uint16_t cp_int_cntl_index = 0x01F2U;
    static constexpr std::uint16_t cp_int_status_index = 0x01F3U;
    static constexpr std::uint16_t cp_int_ack_index = 0x01F4U;

    // CP interrupt bit positions cross-checked against the Yamato register
    // unions. The same positions name MASK, STATUS and ACK fields; this does
    // not by itself define when sources assert or how acknowledgement behaves.
    static constexpr std::uint32_t cp_int_rb_bit = 0x80000000U;
    static constexpr std::uint32_t cp_int_ib1_bit = 0x40000000U;
    static constexpr std::uint32_t cp_int_ib2_bit = 0x20000000U;
    static constexpr std::uint32_t cp_int_ib_error_bit = 0x08000000U;
    static constexpr std::uint32_t cp_int_protected_mode_error_bit = 0x02000000U;
    static constexpr std::uint32_t cp_int_opcode_error_bit = 0x00800000U;
    static constexpr std::uint32_t cp_int_t0_packet_in_ib_bit = 0x00400000U;
    static constexpr std::uint32_t cp_int_software_bit = 0x00001000U;
    static constexpr std::uint32_t cp_int_defined_bits =
        cp_int_rb_bit | cp_int_ib1_bit | cp_int_ib2_bit |
        cp_int_ib_error_bit | cp_int_protected_mode_error_bit |
        cp_int_opcode_error_bit | cp_int_t0_packet_in_ib_bit |
        cp_int_software_bit;

    static constexpr std::uint16_t cp_rb_base_index = 0x01C0U;
    static constexpr std::uint16_t cp_rb_cntl_index = 0x01C1U;
    static constexpr std::uint16_t cp_rb_rptr_addr_index = 0x01C3U;
    static constexpr std::uint16_t cp_rb_rptr_index = 0x01C4U;
    static constexpr std::uint16_t cp_rb_wptr_index = 0x01C5U;

    [[nodiscard]] std::uint32_t ring_buffer_base() const noexcept {
        return registers_[cp_rb_base_index] & 0xFFFFFFFCU;
    }
    [[nodiscard]] std::uint32_t ring_buffer_size_dwords() const noexcept {
        const auto size_log2 = registers_[cp_rb_cntl_index] & 0x3FU;
        if (size_log2 <= 1U) return 8U;
        if (size_log2 > 22U) return 1U << 23U;
        return 1U << (size_log2 + 1U);
    }
    [[nodiscard]] std::uint32_t ring_buffer_read_pointer_address() const noexcept {
        return registers_[cp_rb_rptr_addr_index] & 0xFFFFFFFCU;
    }
    [[nodiscard]] std::uint32_t ring_buffer_read_pointer() const noexcept {
        return registers_[cp_rb_rptr_index];
    }
    [[nodiscard]] std::uint32_t ring_buffer_write_pointer() const noexcept {
        return registers_[cp_rb_wptr_index];
    }
    void set_ring_buffer_read_pointer(std::uint32_t value) noexcept {
        registers_[cp_rb_rptr_index] = value;
    }

    // Consume complete PM4 packets from the guest ring. The caller supplies
    // physical-memory reads; the read pointer advances only after a packet
    // has been decoded and accepted by the command processor.
    template <typename ReadDword, typename WriteDword>
    [[nodiscard]] bool process_ring_buffer(ReadDword&& read_dword,
                                           WriteDword&& write_dword) noexcept {
        const auto size_dwords = ring_buffer_size_dwords();
        const auto base = ring_buffer_base();
        auto read_index = ring_buffer_read_pointer();
        const auto write_index = ring_buffer_write_pointer();
        if (base == 0U || size_dwords < 8U ||
            read_index >= size_dwords || write_index >= size_dwords)
            return false;

        std::size_t packets_processed = 0;
        // Bound aggregate indirect-buffer traffic for the entire ring service
        // pass, not independently for each top-level IB packet.
        std::size_t indirect_dwords_consumed = 0U;
        std::size_t indirect_nodes_consumed = 0U;
        std::vector<std::vector<std::uint32_t>> staged_descendants;
        std::size_t staged_child_index = 0U;
        while (read_index != write_index) {
            const auto available_dwords = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(write_index) + size_dwords -
                 read_index) % size_dwords);
            if (available_dwords == 0U) return false;
            std::uint32_t header = 0;
            const auto header_address = static_cast<std::uint64_t>(base) +
                static_cast<std::uint64_t>(read_index) * 4U;
            if (!read_dword(header_address, header)) return false;

            const auto raw_type = static_cast<std::uint8_t>(header >> 30U);
            std::size_t packet_dwords = 1U;
            if (raw_type == 0U || raw_type == 3U) {
                packet_dwords = static_cast<std::size_t>(
                    (header >> 16U) & 0x3FFFU) + 2U;
            } else if (raw_type == 1U) {
                // Xenos Type-1 has a fixed three-dword layout: header and
                // two register values. Keep it distinct from Type-0/Type-3,
                // whose payload length is encoded in the header.
                packet_dwords = 3U;
            } else if (raw_type != 2U) {
                return false;
            }
            if (packet_dwords > 16385U ||
                packet_dwords > size_dwords ||
                packet_dwords > available_dwords)
                return false;

            try {
                ring_scratch_.resize(packet_dwords);
            } catch (...) {
                return false;
            }
            // The header was already fetched to determine packet length.
            // Reuse it instead of issuing a second guest-memory read.
            ring_scratch_[0] = header;
            for (std::size_t i = 1; i < packet_dwords; ++i) {
                const auto ring_index =
                    (static_cast<std::uint64_t>(read_index) + i) % size_dwords;
                const auto address = static_cast<std::uint64_t>(base) +
                    ring_index * 4U;
                if (!read_dword(address, ring_scratch_[i])) {
                    // Drop the incomplete logical packet while retaining its
                    // capacity for a later retry. No guest command is executed
                    // until every DWORD has been staged and decoded.
                    ring_scratch_.clear();
                    return false;
                }
            }
            Pm4PacketView ring_packet{};
            std::size_t packet_cursor = 0;
            const auto packet_decode = decode_one(ring_scratch_, packet_cursor, ring_packet);
            if (packet_decode != Pm4DecodeResult::Ok) {
                ring_scratch_.clear();
                return false;
            }
            if (ring_packet.type == Pm4PacketType::Type3 &&
                ring_packet.opcode == native_pm4_wait_reg_mem_opcode) {
                bool matched = false;
                const auto wait_result = evaluate_wait_reg_mem(ring_packet, read_dword, matched);
                if (wait_result == WaitResult::Error) {
                    ring_scratch_.clear();
                    return false;
                }
                if (!matched) {
                    // Keep RPTR on the WAIT packet. The guest may continue
                    // updating memory/registers; the next GPU scheduler tick
                    // re-evaluates it without blocking the host thread.
                    // The packet has been fully evaluated, so its staging
                    // bytes can be discarded while retaining the capacity.
                    ring_scratch_.clear();
                    const auto pending_writeback = ring_buffer_read_pointer_address();
                    if (pending_writeback != 0U &&
                        !write_dword(pending_writeback, read_index))
                        return false;
                    // Publish the pending state only after RPTR writeback has
                    // succeeded. A failed guest-visible cursor update must not
                    // leave the scheduler believing this WAIT was committed.
                    wait_pending_ = true;
                    return true;
                }
                wait_pending_ = false;
            } else if (ring_packet.type == Pm4PacketType::Type3 &&
                       (ring_packet.opcode == native_pm4_indirect_buffer_opcode ||
                        ring_packet.opcode == native_pm4_indirect_buffer_pfd_opcode)) {
                if (!execute_indirect_buffer(ring_packet, read_dword, 0U,
                                             indirect_dwords_consumed,
                                             indirect_nodes_consumed, false, false, {},
                                             staged_descendants,
                                             staged_child_index)) {
                    ring_scratch_.clear();
                    return false;
                }
                wait_pending_ = false;
            } else {
                // ring_packet is already decoded from ring_scratch_. Dispatch
                // this view directly instead of decoding the same DWORDs a
                // second time through execute_stream_with_memory().
                if (!execute_packet_with_memory(ring_packet, read_dword)) {
                    ring_scratch_.clear();
                    return false;
                }
                wait_pending_ = false;
            }

            // Dispatch and all callbacks that consume ring_packet.payload are
            // complete. Drop the logical packet bytes but retain the vector's
            // capacity for the next ring packet.
            ring_scratch_.clear();
            read_index = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(read_index) + packet_dwords) %
                size_dwords);
            set_ring_buffer_read_pointer(read_index);
            if (++packets_processed >= 65536U) return false;
        }
        const auto writeback_address = ring_buffer_read_pointer_address();
        if (writeback_address != 0U &&
            !write_dword(writeback_address, read_index))
            return false;
        return true;
    }

    // Bound one submitted primary command stream to 4 MiB of DWORD data.
    static constexpr std::size_t maximum_command_stream_dwords = 1U << 20U;

    // Executes a complete bounded stream. When a guest-memory reader is
    // installed, route the submission through the memory-aware interpreter so
    // indirect buffers, WAIT_REG_MEM and DMA packets use the same bus view.
    // Without a reader, retain the lightweight host-owned synthetic path.
    [[nodiscard]] bool execute_stream(std::span<const std::uint32_t> stream) noexcept {
        if (stream.size() > maximum_command_stream_dwords) return false;
        if (physical_read_ != nullptr || physical_read_range_ != nullptr) {
            const auto read_dword = [this](std::uint64_t address,
                                           std::uint32_t& value) noexcept {
                if (address > (std::numeric_limits<std::uint32_t>::max)() ||
                    (address & 3U) != 0U)
                    return false;
                const auto guest_address = static_cast<std::uint32_t>(address);
                if (physical_read_range_ != nullptr) {
                    std::array<std::uint32_t, 1> word{};
                    if (!physical_read_range_(physical_read_range_context_,
                                              guest_address, word))
                        return false;
                    value = word[0];
                    return true;
                }
                return physical_read_(physical_read_context_, guest_address, value);
            };
            return execute_stream(stream, read_dword);
        }
        std::size_t cursor = 0;
        while (cursor < stream.size()) {
            Pm4PacketView packet{};
            const auto decoded = decode_one(stream, cursor, packet);
            if (decoded != Pm4DecodeResult::Ok || !execute_packet(packet)) return false;
        }
        return true;
    }

    // Ring-buffer execution has guest-memory access and must route native
    // DRAW_INDX packets through the DMA index decoder. The memory-aware path
    // is also used for streams fetched from guest command buffers; retaining
    // the memory-less overload above keeps synthetic host-owned streams useful.
    template <typename ReadDword>
    [[nodiscard]] bool execute_stream_with_memory(
        std::span<const std::uint32_t> stream, ReadDword&& read_dword) noexcept {
        // Keep the memory-aware entry point on the same dispatcher as the
        // general stream path. That path owns indirect-buffer preflight,
        // nested WAIT_REG_MEM evaluation, and stream-wide work limits; its
        // fallback packet dispatcher still routes shader loads and indexed
        // draws through this memory reader.
        return execute_stream(stream, std::forward<ReadDword>(read_dword));
    }

    enum class WaitResult : std::uint8_t { Satisfied, Pending, Error };

    template <typename ReadDword>
    [[nodiscard]] WaitResult evaluate_wait_reg_mem(
        const Pm4PacketView& packet, ReadDword&& read_dword,
        bool& matched) const noexcept {
        matched = false;
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            packet.opcode != native_pm4_wait_reg_mem_opcode ||
            packet.payload.size() != 5U)
            return WaitResult::Error;
        const auto wait_info = packet.payload[0];
        const auto poll_address = packet.payload[1];
        const auto reference = packet.payload[2];
        const auto mask = packet.payload[3];
        const auto memory_space = (wait_info & 0x10U) != 0U;
        std::uint32_t value = 0U;
        if (memory_space) {
            // WAIT_REG_MEM reads through the same guest-memory view supplied
            // for this command stream. Requiring a separately installed
            // PhysicalRead callback made otherwise valid stream readers fail
            // and could observe a different memory domain than IB/DMA reads.
            const auto aligned_address = poll_address & ~0x3U;
            if (!read_dword(static_cast<std::uint64_t>(aligned_address), value))
                return WaitResult::Error;
            // Xenos encodes the GPU memory endian mode in address[1:0].
            std::uint32_t converted = 0U;
            if (!apply_xenos_endian(value, poll_address & 0x3U, converted))
                return WaitResult::Error;
            value = converted;
        } else {
            if (poll_address >= registers_.size()) return WaitResult::Error;
            value = registers_[poll_address];
        }
        switch (wait_info & 0x7U) {
            case 0U: matched = false; break; // Never.
            case 1U: matched = (value & mask) < reference; break;
            case 2U: matched = (value & mask) <= reference; break;
            case 3U: matched = (value & mask) == reference; break;
            case 4U: matched = (value & mask) != reference; break;
            case 5U: matched = (value & mask) >= reference; break;
            case 6U: matched = (value & mask) > reference; break;
            case 7U: matched = true; break; // Always.
        }
        return matched ? WaitResult::Satisfied : WaitResult::Pending;
    }

    template <typename ReadDword>
    [[nodiscard]] bool execute_packet_with_memory(
        const Pm4PacketView& packet, ReadDword&& read_dword) noexcept {
        if (packet.type == Pm4PacketType::Type3 &&
            packet.opcode == native_pm4_im_load_opcode)
            return execute_load_shader(packet, read_dword);
        if (packet.type == Pm4PacketType::Type3 &&
            (packet.opcode == native_pm4_draw_indx_opcode ||
             packet.opcode == native_pm4_draw_indx_2_opcode))
            return execute_draw_packet(packet, read_dword);
        return execute_packet(packet);
    }

    // Decode native Xenos indexed draws. DMA index data is fetched from guest
    // physical memory and retained with the primitive topology. Vertex fetch,
    // shader execution, clipping and rasterization are subsequent GPU stages.
    template <typename ReadDword>
    [[nodiscard]] bool execute_draw_packet(
        const Pm4PacketView& packet, ReadDword&& read_dword) noexcept {
        if (packet.type != Pm4PacketType::Type3 || packet.predicate)
            return false;
        const bool has_viz_token = packet.opcode == native_pm4_draw_indx_opcode;
        const std::size_t first = has_viz_token ? 1U : 0U;
        if (packet.payload.size() < first + 1U) return false;

        const auto initiator = packet.payload[first];
        // Reuse a complete staging submission. The previous last_draw_ is
        // exchanged into this scratch only after the new packet passes every
        // validation step, so malformed DMA never destroys the visible draw.
        auto& draw = draw_submission_scratch_;
        draw.primitive_type = 0U;
        draw.source_select = 0U;
        draw.major_mode = 0U;
        draw.index_format = 0U;
        draw.index_count = 0U;
        draw.index_address = 0U;
        draw.index_byte_length = 0U;
        draw.endian_mode = 0U;
        draw.indexed = false;
        draw.indices_available = false;
        draw.indices.clear();
        draw.triangles_available = false;
        draw.triangle_indices.clear();
        draw.lines_available = false;
        draw.line_indices.clear();
        draw.points_available = false;
        draw.point_indices.clear();
        draw.adjacency_available = false;
        draw.adjacency_indices.clear();
        draw.primitive_type = initiator & 0x3FU;
        draw.source_select = (initiator >> 6U) & 0x3U;
        draw.major_mode = (initiator >> 8U) & 0x3U;
        // Only the linear major mode is currently assembled below. Reject
        // other encodings until their Xenos semantics are implemented; do not
        // silently interpret them as the linear primitive path.
        if (draw.major_mode != 0U) return false;
        draw.index_format = (initiator >> 11U) & 0x1U;
        draw.index_count = (initiator >> 16U) & 0xFFFFU;
        const auto remaining = packet.payload.size() - first - 1U;

        if (draw.source_select == 0U) {
            if (remaining < 2U) return false;
            draw.indexed = true;
            draw.index_address = packet.payload[first + 1U];
            const auto dma_size = packet.payload[first + 2U];
            const std::uint32_t index_size_bytes =
                draw.index_format == 0U ? 2U : 4U;
            draw.index_address &= ~(index_size_bytes - 1U);
            const auto num_words = dma_size & 0x00FFFFFFU;
            draw.endian_mode = dma_size >> 30U;
            const std::uint64_t byte_length =
                static_cast<std::uint64_t>(num_words) * sizeof(std::uint32_t);
            if (byte_length > UINT32_MAX) return false;
            draw.index_byte_length = static_cast<std::uint32_t>(byte_length);

            // Xenos index DMA addresses are 32-bit guest addresses. Reject a
            // range that wraps the guest address space before issuing any read.
            constexpr std::uint64_t guest_address_space_size =
                std::uint64_t{1} << 32U;
            const auto dma_end_address =
                static_cast<std::uint64_t>(draw.index_address) + byte_length;
            if (dma_end_address > guest_address_space_size)
                return false;

            const auto requested_index_bytes =
                static_cast<std::uint64_t>(draw.index_count) * index_size_bytes;
            const auto required_dma_words =
                (requested_index_bytes + 3U) / 4U;
            // DMA size is expressed in DWORDs. Validate the complete source
            // range for every endian mode before the first guest-memory read;
            // byte swapping changes interpretation, never the accessible span.
            if (required_dma_words > num_words)
                return false;
            if (draw.index_count != 0U) {
                try {
                    draw.indices.reserve(draw.index_count);
                } catch (...) {
                    return false;
                }
                if (draw.endian_mode > 3U) return false;
                if (draw.index_format == 1U) {
                    for (std::uint32_t i = 0; i < draw.index_count; ++i) {
                        std::uint32_t value = 0;
                        const auto address =
                            static_cast<std::uint64_t>(draw.index_address) +
                            static_cast<std::uint64_t>(i) * 4U;
                        if (!read_dword(address, value)) return false;
                        std::uint32_t converted = 0U;
                        if (!apply_xenos_endian(value, draw.endian_mode, converted))
                            return false;
                        draw.indices.push_back(converted);
                    }
                } else {
                    std::uint32_t cached_word = 0;
                    std::uint64_t cached_address = 0;
                    bool cache_valid = false;
                    for (std::uint32_t i = 0; i < draw.index_count; ++i) {
                        const auto address =
                            static_cast<std::uint64_t>(draw.index_address) +
                            static_cast<std::uint64_t>(i / 2U) * 4U;
                        if (!cache_valid || address != cached_address) {
                            if (!read_dword(address, cached_word)) return false;
                            std::uint32_t converted = 0U;
                            if (!apply_xenos_endian(cached_word, draw.endian_mode,
                                                    converted))
                                return false;
                            cached_word = converted;
                            cached_address = address;
                            cache_valid = true;
                        }
                        draw.indices.push_back((i & 1U) == 0U
                            ? (cached_word >> 16U) & 0xFFFFU
                            : cached_word & 0xFFFFU);
                    }
                }
                draw.indices_available = true;
            }
        } else if (draw.source_select == 2U) {
            draw.indices_available = true;
            try {
                draw.indices.reserve(draw.index_count);
                for (std::uint32_t i = 0; i < draw.index_count; ++i)
                    draw.indices.push_back(i);
            } catch (...) {
                return false;
            }
        } else if (draw.source_select == 1U) {
            // Immediate-mode payload requires a distinct vertex-data decoder.
            // Preserve the submission metadata without treating it as DMA.
            draw.indices_available = false;
        } else {
            return false;
        }

        // Assemble the common native triangle topologies once the DMA or
        // auto-index stream has been decoded. This preserves winding and
        // strip parity for the downstream vertex-fetch/raster stages.
        if (draw.indices_available) {
            const auto& indices = draw.indices;
            try {
                if (draw.primitive_type == 0x04U) { // TRIANGLE_LIST
                    if ((indices.size() % 3U) != 0U) return false;
                    draw.triangle_indices = indices;
                    draw.triangles_available = true;
                } else if (draw.primitive_type == 0x05U) { // TRIANGLE_FAN
                    if (indices.size() >= 3U) {
                        draw.triangle_indices.reserve((indices.size() - 2U) * 3U);
                        for (std::size_t i = 1; i + 1U < indices.size(); ++i) {
                            draw.triangle_indices.push_back(indices[0]);
                            draw.triangle_indices.push_back(indices[i]);
                            draw.triangle_indices.push_back(indices[i + 1U]);
                        }
                    }
                    draw.triangles_available = true;
                } else if (draw.primitive_type == 0x06U) { // TRIANGLE_STRIP
                    if (indices.size() >= 3U) {
                        draw.triangle_indices.reserve((indices.size() - 2U) * 3U);
                        for (std::size_t i = 0; i + 2U < indices.size(); ++i) {
                            if ((i & 1U) == 0U) {
                                draw.triangle_indices.push_back(indices[i]);
                                draw.triangle_indices.push_back(indices[i + 1U]);
                            } else {
                                draw.triangle_indices.push_back(indices[i + 1U]);
                                draw.triangle_indices.push_back(indices[i]);
                            }
                            draw.triangle_indices.push_back(indices[i + 2U]);
                        }
                    }
                    draw.triangles_available = true;
                } else if (draw.primitive_type == 0x01U) { // POINT_LIST
                    draw.point_indices = indices;
                    draw.points_available = true;
                } else if (draw.primitive_type == 0x02U) { // LINE_LIST
                    if ((indices.size() & 1U) != 0U) return false;
                    draw.line_indices = indices;
                    draw.lines_available = true;
                } else if (draw.primitive_type == 0x03U ||
                           draw.primitive_type == 0x0CU) { // LINE_STRIP / LINE_LOOP
                    if (indices.size() >= 2U) {
                        const auto segments = indices.size() - 1U +
                            (draw.primitive_type == 0x0CU ? 1U : 0U);
                        draw.line_indices.reserve(segments * 2U);
                        for (std::size_t i = 0; i + 1U < indices.size(); ++i) {
                            draw.line_indices.push_back(indices[i]);
                            draw.line_indices.push_back(indices[i + 1U]);
                        }
                        if (draw.primitive_type == 0x0CU) {
                            draw.line_indices.push_back(indices.back());
                            draw.line_indices.push_back(indices.front());
                        }
                    }
                    draw.lines_available = true;
                } else if (draw.primitive_type == 0x08U) {
                    // Xenos primitive type 0x08 is RECTANGLE_LIST, not
                    // triangle adjacency. Its three-vertex rectangle encoding
                    // requires the dedicated vertex-shader expansion path,
                    // which is not implemented yet. Reject it rather than
                    // misassemble its indices as unrelated geometry.
                    return false;
                } else if (draw.primitive_type == 0x09U) {
                    // Primitive type 0x09 is unused/reserved on Xenos.
                    return false;
                } else {
                    // Do not publish draws whose primitive topology has no
                    // implemented assembler. Metadata-only acceptance would
                    // make unsupported guest commands appear successfully
                    // processed while producing no geometry.
                    return false;
                }
            } catch (...) {
                return false;
            }
        }
        // When a translated vertex shader and native VFETCH program are both
        // installed, derive the active guest streams directly from the shader's
        // fetch instructions and the maximum index in this PM4 draw. This removes
        // the requirement for a frontend to separately manufacture a layout.
        XenosVertexPipeline::Layout auto_vertex_layout{};
        const XenosVertexPipeline::Layout* draw_layout =
            vertex_layout_valid_ ? &vertex_layout_ : nullptr;
        bool install_auto_vertex_layout = false;
        if (draw_layout == nullptr &&
            (vertex_program_enabled_ || vertex_control_flow_enabled_) &&
            !native_fetch_program_.empty() && draw.indices_available &&
            !draw.indices.empty()) {
            auto& vertex_fetches = vertex_fetch_constants_scratch_;
            vertex_fetches.clear();
            bool has_vertex_fetch = false;
            std::uint32_t maximum_index = 0U;
            try {
                vertex_fetches.reserve(native_fetch_program_.size());
                for (const auto& fetch : native_fetch_program_) {
                    if (fetch.kind != XenosDecodedFetch::Kind::Vertex) continue;
                    has_vertex_fetch = true;
                    vertex_fetches.push_back(fetch.raw);
                }
                for (const auto index : draw.indices)
                    maximum_index = (std::max)(maximum_index, index);
            } catch (...) {
                vertex_fetches.clear();
                return false;
            }
            if (has_vertex_fetch) {
                if (maximum_index == UINT32_MAX || vertex_fetches.empty() ||
                    !build_vertex_layout_from_fetch(vertex_fetches,
                        maximum_index + 1U, vertex_position_input_,
                        vertex_color_input_, auto_vertex_layout,
                        vertex_texcoord_input_))
                    return false;
                draw_layout = &auto_vertex_layout;
                install_auto_vertex_layout = true;
            }
        }

        // Preflight every referenced vertex before committing or rasterizing a
        // draw. A bad index must not leave a partially rendered framebuffer.
        if (draw_layout != nullptr &&
            (draw.triangles_available || draw.lines_available ||
             draw.points_available)) {
            const auto indices_in_range = [&](std::span<const std::uint32_t> values) noexcept {
                for (const auto index : values) {
                    for (std::size_t element = 0U;
                         element < draw_layout->element_count; ++element) {
                        const auto stream_index =
                            draw_layout->elements[element].stream;
                        if (stream_index >= draw_layout->streams.size() ||
                            index >= draw_layout->streams[stream_index].vertex_count)
                            return false;
                    }
                }
                return true;
            };
            if ((draw.triangles_available &&
                 !indices_in_range(draw.triangle_indices)) ||
                (draw.lines_available &&
                 !indices_in_range(draw.line_indices)) ||
                (draw.points_available &&
                 !indices_in_range(draw.point_indices)))
                return false;
        }

        if (install_auto_vertex_layout) {
            vertex_layout_ = auto_vertex_layout;
            vertex_layout_valid_ = true;
        }
        // Keep both sides of the transactional draw double-buffer sized
        // for the next submission. Without this reserve, the first draw leaves
        // an empty scratch buffer and the second draw doubles retained memory.
        try {
            last_draw_.indices.reserve(draw_submission_scratch_.indices.capacity());
            last_draw_.triangle_indices.reserve(
                draw_submission_scratch_.triangle_indices.capacity());
            last_draw_.line_indices.reserve(
                draw_submission_scratch_.line_indices.capacity());
            last_draw_.point_indices.reserve(
                draw_submission_scratch_.point_indices.capacity());
            last_draw_.adjacency_indices.reserve(
                draw_submission_scratch_.adjacency_indices.capacity());
        } catch (...) {
            return false;
        }
        using std::swap;
        swap(last_draw_, draw_submission_scratch_);
        ++draw_count_;
        // Once a title-specific fetch layout is decoded and installed, every
        // native draw submission now flows through the same vertex-fetch and
        // raster path instead of requiring a separate frontend call.
        if (vertex_layout_valid_ &&
            (last_draw_.triangles_available || last_draw_.lines_available ||
             last_draw_.points_available))
            return render_last_draw();
        return true;
    }

    // Type-0 packets write consecutive MMIO registers. The register file is
    // intentionally a bounded software model; device-specific side effects
    // are added only when their Xenos register semantics are implemented.
    [[nodiscard]] bool execute_mem_write(const Pm4PacketView& packet) noexcept {
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            packet.payload.size() < 2U ||
            (!physical_writeback_ && !physical_writeback_range_))
            return false;
        const auto encoded_address = packet.payload[0];
        // This first implementation accepts only the documented no-swap
        // aligned form. Other Xenos endian modes must be decoded explicitly.
        if ((encoded_address & 3U) != 0U) return false;
        const auto value_count = packet.payload.size() - 1U;
        // Validate the complete physical range before the first write. A
        // packet crossing 0xFFFFFFFF must not leave earlier DWORDs committed.
        if (value_count - 1U >
            (static_cast<std::uint64_t>(UINT32_MAX) - encoded_address) / 4U)
            return false;
        const auto values = packet.payload.subspan(1U);
        if (physical_writeback_range_)
            return physical_writeback_range_(physical_writeback_range_context_,
                                             encoded_address, values);
        // A scalar callback cannot preflight the whole destination range.
        // Keep compatibility for a single DWORD, but fail closed for a packet
        // containing multiple values instead of risking a partial DMA commit.
        if (values.size() != 1U || physical_writeback_ == nullptr)
            return false;
        return physical_writeback_(physical_writeback_context_,
                                   encoded_address, values.front());
    }

    // PM4_EVENT_WRITE_SHD reports shader completion by writing a guest
    // DWORD. The timestamp/counter variant and endian-swizzled destinations
    // remain unsupported until the counter and Xenos endian paths are modeled.
    [[nodiscard]] bool execute_event_write_shd(
        const Pm4PacketView& packet) noexcept {
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            packet.payload.size() != 3U || !physical_writeback_)
            return false;
        const auto initiator = packet.payload[0];
        const auto encoded_address = packet.payload[1];
        if ((initiator & 0x80000000U) != 0U ||
            (encoded_address & 3U) != 0U)
            return false;
        if (!physical_writeback_(physical_writeback_context_,
                                 encoded_address, packet.payload[2]))
            return false;
        if (event_write_completion_count_ !=
            std::numeric_limits<std::uint64_t>::max())
            ++event_write_completion_count_;
        return true;
    }

    [[nodiscard]] bool execute_reg_rmw(const Pm4PacketView& packet) noexcept {
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            packet.payload.size() != 3U)
            return false;
        const auto info = packet.payload[0];
        const auto target = static_cast<std::uint16_t>(info & 0x1FFFU);
        const auto and_operand = packet.payload[1];
        const auto or_operand = packet.payload[2];
        const auto and_register = static_cast<std::uint16_t>(and_operand & 0x1FFFU);
        const auto or_register = static_cast<std::uint16_t>(or_operand & 0x1FFFU);
        if (target >= registers_.size() ||
            ((info & 0x80000000U) != 0U && and_register >= registers_.size()) ||
            ((info & 0x40000000U) != 0U && or_register >= registers_.size()))
            return false;
        auto value = registers_[target];
        value &= (info & 0x80000000U) != 0U
            ? registers_[and_register] : and_operand;
        value |= (info & 0x40000000U) != 0U
            ? registers_[or_register] : or_operand;
        return write_register(target, value);
    }

    [[nodiscard]] bool execute_set_constant(const Pm4PacketView& packet,
                                               bool direct_register_index) noexcept {
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            packet.payload.size() < 2U)
            return false;
        const auto offset_type = packet.payload[0];
        std::uint32_t index = 0;
        if (direct_register_index) {
            index = offset_type & 0xFFFFU;
        } else {
            index = offset_type & 0x7FFU;
            const auto type = (offset_type >> 16U) & 0xFFU;
            switch (type) {
                case 0U: index += 0x4000U; break; // ALU constants
                case 1U: index += 0x4800U; break; // Fetch constants
                case 2U: index += 0x4900U; break; // Boolean constants
                case 3U: index += 0x4908U; break; // Loop constants
                case 4U: index += 0x2000U; break; // Register constants
                default: return false;
            }
        }
        const auto value_count = packet.payload.size() - 1U;
        if (index >= registers_.size() ||
            value_count > registers_.size() - index)
            return false;
        for (std::size_t i = 0; i < value_count; ++i)
            if (!write_register(static_cast<std::uint16_t>(index + i),
                                packet.payload[i + 1U]))
                return false;
        return true;
    }

    [[nodiscard]] bool execute_load_shader_immediate(
        const Pm4PacketView& packet) {
        if(packet.type!=Pm4PacketType::Type3||packet.predicate||
           packet.payload.size()<3U)
            return false;
        const auto shader_type=packet.payload[0];
        const auto start_size=packet.payload[1];
        const auto start=start_size>>16U;
        const auto size_dwords=start_size&0xFFFFU;
        if(shader_type>1U||start!=0U||size_dwords==0U||
           size_dwords%3U!=0U||size_dwords>packet.payload.size()-2U)
            return false;
        const auto shader=packet.payload.subspan(2U,size_dwords);
        const XenosShaderProgram::State initial_state{};
        const bool loaded = shader_type==0U
            ? load_native_vertex_shader(shader,initial_state)
            : load_native_pixel_shader(shader,initial_state);
        // packet.payload is a non-owning span into the caller's command
        // buffer. Its lifetime and capacity belong to that caller; do not
        // attempt to clear or trim it here.
        return loaded;
    }

    template<typename ReadDword>
    [[nodiscard]] bool execute_load_shader(
        const Pm4PacketView& packet,ReadDword&& read_dword) {
        if(packet.type!=Pm4PacketType::Type3||packet.predicate||
           packet.payload.size()!=2U)
            return false;
        const auto address_type=packet.payload[0];
        const auto shader_type=address_type&0x3U;
        const auto address=address_type&~0x3U;
        const auto start_size=packet.payload[1];
        const auto start=start_size>>16U;
        const auto size_dwords=start_size&0xFFFFU;
        if(shader_type>1U||start!=0U||size_dwords==0U||
           size_dwords%3U!=0U||(address&3U)!=0U)
            return false;
        const auto end=static_cast<std::uint64_t>(address)+
            static_cast<std::uint64_t>(size_dwords)*sizeof(std::uint32_t);
        if(end>(std::uint64_t{1}<<32U))return false;
        // Reuse one per-device staging buffer for PM4_LOAD_SHADER. The
        // translated program is copied into its own live storage by the
        // stage loader, so this buffer can be safely overwritten next load.
        auto& shader=shader_load_scratch_;
        try { shader.resize(size_dwords); }
        catch (...) {
            shader.clear();
            (void)trim_idle_scratch(shader, 256U * 1024U);
            return false;
        }
        for(std::uint32_t i=0;i<size_dwords;++i){
            if(!read_dword(static_cast<std::uint64_t>(address)+
                    static_cast<std::uint64_t>(i)*4U,shader[i])){
                // Do not expose a partially staged shader as a logical
                // pending image. Keep capacity for a later complete retry.
                shader.clear();
                (void)trim_idle_scratch(shader, 256U * 1024U);
                return false;
            }
        }
        const XenosShaderProgram::State initial_state{};
        return shader_type==0U
            ? load_native_vertex_shader(shader,initial_state)
            : load_native_pixel_shader(shader,initial_state);
    }

    // PM4_LOAD_ALU_CONSTANT copies a bounded DWORD range from guest
    // physical memory into one of the Xenos constant/register banks. Read the
    // entire source first so a failed DMA cannot leave partially updated GPU
    // state. The address field is bus-masked exactly as in Xenia's CP path.
    [[nodiscard]] bool execute_load_alu_constant(
        const Pm4PacketView& packet) noexcept {
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            packet.payload.size() != 3U ||
            (physical_read_ == nullptr && physical_read_range_ == nullptr))
            return false;
        const std::uint32_t source =
            packet.payload[0] & 0x3FFFFFFFU;
        const std::uint32_t offset_type = packet.payload[1];
        const std::uint32_t count = packet.payload[2] & 0x0FFFU;
        if ((source & 3U) != 0U || count == 0U)
            return false;

        std::uint32_t destination = offset_type & 0x7FFU;
        switch ((offset_type >> 16U) & 0xFFU) {
            case 0U: destination += 0x4000U; break; // ALU constants
            case 1U: destination += 0x4800U; break; // Fetch constants
            case 2U: destination += 0x4900U; break; // Boolean constants
            case 3U: destination += 0x4908U; break; // Loop constants
            case 4U: destination += 0x2000U; break; // Registers
            default: return false;
        }
        if (destination >= registers_.size() ||
            count > registers_.size() - destination ||
            static_cast<std::uint64_t>(source) +
                static_cast<std::uint64_t>(count) * 4U >
                (std::uint64_t{1} << 32U))
            return false;

        // Reuse per-device staging storage for repeated constant DMA.
        // Keep register updates transactional: no destination is changed
        // until every source DWORD has been read successfully.
        auto& values = alu_constant_scratch_;
        try { values.resize(count); }
        catch (...) {
            values.clear();
            (void)trim_idle_scratch(values, 64U * 1024U);
            return false;
        }
        bool source_read_ok = true;
        if (physical_read_range_ != nullptr) {
            source_read_ok = physical_read_range_(
                physical_read_range_context_, source, values);
        } else {
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto address = source + i * 4U;
                if (!physical_read_(physical_read_context_, address, values[i])) {
                    source_read_ok = false;
                    break;
                }
            }
        }
        if (!source_read_ok) {
            values.clear();
            (void)trim_idle_scratch(values, 64U * 1024U);
            return false;
        }
        for (std::uint32_t i = 0; i < count; ++i)
            if (!write_register(static_cast<std::uint16_t>(destination + i),
                                values[i])) {
                values.clear();
                (void)trim_idle_scratch(values, 64U * 1024U);
                return false;
            }
        values.clear();
        (void)trim_idle_scratch(values, 64U * 1024U);
        return true;
    }

    [[nodiscard]] bool execute_type0(const Pm4PacketView& packet) noexcept {
        if (packet.type != Pm4PacketType::Type0 || packet.predicate ||
            packet.dword_count != packet.payload.size() + 1U ||
            packet.payload.empty() || packet.register_index >= registers_.size() ||
            (!packet.one_register_write &&
             packet.payload.size() > registers_.size() - packet.register_index))
            return false;
        if (packet.one_register_write) {
            for (const auto value : packet.payload)
                if (!write_register(packet.register_index, value)) return false;
        } else {
            for (std::size_t i = 0; i < packet.payload.size(); ++i)
                if (!write_register(static_cast<std::uint16_t>(
                        packet.register_index + i), packet.payload[i])) return false;
        }
        return true;
    }

    // Xenos Type-1 packets carry two 11-bit register indices in the
    // header followed by exactly two register values.
    [[nodiscard]] bool execute_type1(const Pm4PacketView& packet) noexcept {
        if (packet.type != Pm4PacketType::Type1 || packet.predicate ||
            packet.dword_count != 3U || packet.payload.size() != 2U ||
            packet.register_index >= 0x800U ||
            packet.register_index2 >= 0x800U)
            return false;
        return write_register(packet.register_index, packet.payload[0]) &&
               write_register(packet.register_index2, packet.payload[1]);
    }

    void sync_vertex_constants(XenosShaderProgram::State& state) const noexcept {
        for (std::uint32_t constant = 0; constant < 256U; ++constant) {
            const auto base = static_cast<std::uint16_t>(0x4000U + constant * 4U);
            for (std::uint32_t component = 0; component < 4U; ++component) {
                const auto slot = constant * 4U + component;
                if (alu_constant_written_[slot])
                    state.constants[constant][component] =
                        std::bit_cast<float>(registers_[base + component]);
            }
        }
        for (std::uint32_t word = 0; word < 8U; ++word) {
            if (!bool_constant_written_[word]) continue;
            const auto bits = registers_[0x4900U + word];
            for (std::uint32_t bit = 0; bit < 32U; ++bit)
                state.bool_constants[word * 32U + bit] =
                    ((bits >> bit) & 1U) != 0U;
        }
    }

    // Assert one or more documented CP interrupt sources. The register
    // layout and ACK behavior follow the public Yamato register definitions;
    // exact Xenos source-generation conditions remain the caller's responsibility.
    [[nodiscard]] bool raise_cp_interrupt(std::uint32_t sources) noexcept {
        sources &= cp_int_defined_bits;
        if (sources == 0U) return false;
        registers_[cp_int_status_index] |= sources;
        if ((registers_[cp_int_status_index] & registers_[cp_int_cntl_index] &
             cp_int_defined_bits) != 0U)
            (void)request_interrupt();
        return true;
    }

    [[nodiscard]] bool write_register(std::uint16_t index,
                                      std::uint32_t value) noexcept {
        if (index >= registers_.size()) return false;
        if (index == cp_int_cntl_index) {
            registers_[index] = value & cp_int_defined_bits;
            if ((registers_[cp_int_status_index] & registers_[index]) != 0U)
                (void)request_interrupt();
            return true;
        }
        if (index == cp_int_status_index) {
            // CP_INT_STATUS is hardware-produced; guest writes do not alter it.
            return true;
        }
        if (index == cp_int_ack_index) {
            // Acknowledge only the CP source-status bits. The Xenon external
            // interrupt latch is independent and is cleared by the CPU's
            // exception/interrupt path, never by a GPU register write.
            registers_[cp_int_status_index] &= ~(value & cp_int_defined_bits);
            return true;
        }
        registers_[index] = value;
        // Each enabled scratch register mirrors its DWORD to SCRATCH_ADDR
        // plus its four-byte slot offset. This uses the same tracked physical
        // writeback callback as PM4_MEM_WRITE so CPU reservations observe it.
        if (index >= scratch_reg0_index && index <= scratch_reg7_index) {
            const auto scratch_slot =
                static_cast<std::uint32_t>(index - scratch_reg0_index);
            const auto enabled_mask = std::uint32_t{1} << scratch_slot;
            if ((registers_[scratch_umsk_index] & enabled_mask) != 0U &&
                physical_writeback_ != nullptr) {
                const auto address =
                    static_cast<std::uint64_t>(registers_[scratch_addr_index]) +
                    static_cast<std::uint64_t>(scratch_slot) * 4U;
                if (address > (std::numeric_limits<std::uint32_t>::max)() ||
                    (address & 3U) != 0U ||
                    !physical_writeback_(physical_writeback_context_,
                        static_cast<std::uint32_t>(address), value))
                    return false;
            }
        }
        // Keep the live vertex constant bank coherent with PM4 register writes.
        // Xenos ALU constants occupy four consecutive DWORD registers per
        // float4, beginning at 0x4000. Updating on every write means shaders
        // observe constants programmed after shader installation and before
        // the draw, rather than a stale caller-provided snapshot.
        if (index >= 0x4000U && index < 0x4400U) {
            const auto relative = static_cast<std::uint32_t>(index - 0x4000U);
            const auto constant_index = relative / 4U;
            const auto component = relative % 4U;
            vertex_state_.constants[constant_index][component] =
                std::bit_cast<float>(value);
            alu_constant_written_[relative] = true;
        }
        if (index >= 0x4900U && index < 0x4908U) {
            const auto word = static_cast<std::uint32_t>(index - 0x4900U);
            for (std::uint32_t bit = 0; bit < 32U; ++bit)
                vertex_state_.bool_constants[word * 32U + bit] =
                    ((value >> bit) & 1U) != 0U;
            bool_constant_written_[word] = true;
        }
        // RB_BLENDCONTROL0 (Xenos register 0x2201). Decode the common
        // straight-alpha source-over mode; unsupported equations are retained
        // in the register bank but never silently approximated as this mode.
        if (index == 0x2201U) {
            constexpr std::uint32_t kBlendControlDisabled = 0x00010001U;
            constexpr std::uint32_t kSourceAlphaOver =
                0x07060706U; // src-alpha / inv-src-alpha, ADD, RGB + alpha.
            if (value == kBlendControlDisabled) {
                framebuffer_.set_alpha_blending(false);
                blend_state_supported_ = true;
            } else if (value == kSourceAlphaOver) {
                framebuffer_.set_alpha_blending(true);
                blend_state_supported_ = true;
            } else {
                framebuffer_.set_alpha_blending(false);
                blend_state_supported_ = false;
            }
        }
        return true;
    }

    [[nodiscard]] std::uint32_t register_value(std::uint16_t index) const noexcept {
        return index < registers_.size() ? registers_[index] : 0U;
    }
    [[nodiscard]] static Pm4DecodeResult decode_one(
        std::span<const std::uint32_t> stream, std::size_t& cursor,
        Pm4PacketView& packet) noexcept {
        if (cursor >= stream.size()) return Pm4DecodeResult::EndOfStream;
        const std::uint32_t header = stream[cursor];
        const auto raw_type = static_cast<std::uint8_t>(header >> 30U);

        if (raw_type == 1U) {
            // Xenos Type-1: bits 29:22 reserved, two 11-bit register
            // indices in bits 21:11 and 10:0, then two data dwords.
            if ((header & 0x3FC00000U) != 0U)
                return Pm4DecodeResult::UnsupportedPacketType;
            if (stream.size() - cursor < 3U)
                return Pm4DecodeResult::TruncatedPacket;
            packet = {Pm4PacketType::Type1, 0,
                      static_cast<std::uint16_t>(header & 0x7FFU), false,
                      stream.subspan(cursor + 1U, 2U), 3U, false,
                      static_cast<std::uint16_t>((header >> 11U) & 0x7FFU)};
            cursor += 3U;
            return Pm4DecodeResult::Ok;
        }

        if (raw_type == 2U) {
            // Type-2 is the one-dword NOP/padding packet. Its remaining
            // header bits are reserved and must not be silently discarded.
            if (header != 0x80000000U)
                return Pm4DecodeResult::UnsupportedPacketType;
            packet = {Pm4PacketType::Type2, 0, 0, false, {}, 1};
            ++cursor;
            return Pm4DecodeResult::Ok;
        }

        // Type-3 reserves bits 7:1; only bit 0 is the predicate flag.
        // Reject malformed headers before consuming any payload.
        if (raw_type == 3U && (header & 0x000000FEU) != 0U)
            return Pm4DecodeResult::UnsupportedPacketType;

        const std::size_t encoded_count =
            static_cast<std::size_t>((header >> 16U) & 0x3FFFU);
        const std::size_t payload_count =
            raw_type == 0U ? encoded_count + 1U : encoded_count + 1U;
        if (payload_count > stream.size() - cursor - 1U)
            return Pm4DecodeResult::TruncatedPacket;

        if (raw_type == 0U) {
            packet = {Pm4PacketType::Type0, 0,
                      static_cast<std::uint16_t>(header & 0x7FFFU), false,
                      stream.subspan(cursor + 1U, payload_count), payload_count + 1U,
                      (header & 0x00008000U) != 0U};
        } else {
            packet = {Pm4PacketType::Type3,
                      static_cast<std::uint8_t>((header >> 8U) & 0xFFU), 0,
                      (header & 1U) != 0,
                      stream.subspan(cursor + 1U, payload_count), payload_count + 1U};
        }
        cursor += payload_count + 1U;
        return Pm4DecodeResult::Ok;
    }
private:
    void release_idle_shader_translation_scratch() noexcept {
        native_alu_translation_scratch_.clear();
        native_control_translation_scratch_.clear();
        fragment_flow_translation_scratch_.clear();
        vertex_flow_translation_scratch_.clear();
        vertex_alu_translation_scratch_.clear();
        vertex_alu_translated_slots_scratch_.clear();
        fragment_instruction_translation_scratch_.clear();
        native_fetch_decode_scratch_.clear();

        // Retain at most 1 MiB across all idle translation buffers. Keep
        // smaller/recently reusable allocations first; oversized remaining
        // buffers are released as whole vector allocations.
        constexpr std::size_t maximum_retained_bytes = 1024U * 1024U;
        std::size_t retained_bytes = 0U;
        const auto account_or_trim = [&retained_bytes](auto& buffer) noexcept {
            using Value = typename std::decay_t<decltype(buffer)>::value_type;
            const auto capacity = buffer.capacity();
            const auto bytes = capacity >
                    (std::numeric_limits<std::size_t>::max)() / sizeof(Value)
                ? (std::numeric_limits<std::size_t>::max)()
                : capacity * sizeof(Value);
            const auto remaining = maximum_retained_bytes - retained_bytes;
            if (bytes > remaining) {
                (void)trim_idle_scratch(buffer, remaining);
            } else {
                retained_bytes += bytes;
            }
        };
        account_or_trim(native_alu_translation_scratch_);
        account_or_trim(native_control_translation_scratch_);
        account_or_trim(fragment_flow_translation_scratch_);
        account_or_trim(vertex_flow_translation_scratch_);
        account_or_trim(vertex_alu_translation_scratch_);
        account_or_trim(vertex_alu_translated_slots_scratch_);
        account_or_trim(fragment_instruction_translation_scratch_);
        account_or_trim(native_fetch_decode_scratch_);
    }

    // Cap retained indirect staging across all recursion levels. Inactive
    // deeper levels are evicted before growing the current level; active
    // ancestors are never invalidated while their stream is being decoded.
    static constexpr std::size_t maximum_retained_indirect_buffer_dwords =
        1U << 20U;

    [[nodiscard]] std::size_t retained_indirect_buffer_dwords() const noexcept {
        std::size_t total = 0U;
        for (const auto& buffer : indirect_buffer_scratch_) {
            const auto capacity = buffer.capacity();
            if (capacity > maximum_retained_indirect_buffer_dwords - total)
                return maximum_retained_indirect_buffer_dwords + 1U;
            total += capacity;
        }
        return total;
    }

    // Xenos indirect buffers are nested command streams in guest physical
    // memory. Bound both recursion and aggregate traffic so a corrupt title
    // cannot turn one ring-buffer submission into unbounded host work.
    template <typename ReadDword>
    [[nodiscard]] bool preflight_indirect_tree(
        const Pm4PacketView& packet, ReadDword&& read_dword,
        unsigned depth, std::size_t& total_dwords,
        std::size_t& total_nodes,
        std::vector<std::vector<std::uint32_t>>& staged_descendants,
        std::span<const std::uint32_t> already_staged = {}) const noexcept {
        constexpr unsigned kMaximumDepth = 8U;
        constexpr std::size_t kMaximumDwords = 1U << 20U;
        // A DWORD budget alone still permits hundreds of thousands of tiny
        // child buffers. Bound per-node bookkeeping and recursive fan-out too.
        constexpr std::size_t kMaximumNodes = 4096U;
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            (packet.opcode != native_pm4_indirect_buffer_opcode &&
             packet.opcode != native_pm4_indirect_buffer_pfd_opcode) ||
            packet.payload.size() != 2U || depth >= kMaximumDepth ||
            total_nodes >= kMaximumNodes)
            return false;
        ++total_nodes;
        const auto address = packet.payload[0];
        const auto count = packet.payload[1];
        if ((address & 3U) != 0U || count == 0U ||
            (count & ~0x000FFFFFU) != 0U ||
            count > kMaximumDwords - total_dwords ||
            static_cast<std::uint64_t>(address) +
                static_cast<std::uint64_t>(count) * sizeof(std::uint32_t) >
                (std::uint64_t{1} << 32U))
            return false;
        total_dwords += count;
        std::span<const std::uint32_t> staged = already_staged;
        if (!staged.empty()) {
            // Root words are already staged by the caller.
            if (staged.size() != count) return false;
        } else {
            // The active ancestor buffers already own retained capacity while
            // the descendant tree is preflighted. Reject an oversized child
            // before reading its guest memory or allocating staging storage.
            const auto retained_dwords = retained_indirect_buffer_dwords();
            if (retained_dwords > maximum_retained_indirect_buffer_dwords ||
                count > maximum_retained_indirect_buffer_dwords - retained_dwords)
                return false;
            try {
                staged_descendants.emplace_back(count);
            } catch (...) {
                return false;
            }
            auto& child_words = staged_descendants.back();
            for (std::size_t i = 0; i < child_words.size(); ++i) {
                if (!read_dword(static_cast<std::uint64_t>(address) +
                                i * sizeof(std::uint32_t), child_words[i]))
                    return false;
            }
            staged = child_words;
        }
        std::size_t cursor = 0U;
        while (cursor < staged.size()) {
            Pm4PacketView nested{};
            if (decode_one(staged, cursor, nested) != Pm4DecodeResult::Ok)
                return false;
            if (nested.type == Pm4PacketType::Type3 &&
                (nested.opcode == native_pm4_indirect_buffer_opcode ||
                 nested.opcode == native_pm4_indirect_buffer_pfd_opcode) &&
                !preflight_indirect_tree(nested, read_dword, depth + 1U,
                                         total_dwords, total_nodes,
                                         staged_descendants))
                return false;
        }
        return true;
    }

    template <typename ReadDword>
    [[nodiscard]] bool execute_indirect_buffer(
        const Pm4PacketView& packet, ReadDword&& read_dword,
        unsigned depth, std::size_t& total_dwords,
        std::size_t& total_nodes,
        bool descendant_tree_preflighted,
        bool reuse_cached_tree,
        std::span<const std::uint32_t> already_staged,
        std::vector<std::vector<std::uint32_t>>& staged_descendants,
        std::size_t& staged_child_index) noexcept {
        // execute_stream enters this helper at depth 0 for the first
        // indirect-buffer packet. Permit at most eight total levels
        // (depths 0 through 7); reject the ninth before fetching it.
        constexpr unsigned kMaximumIndirectDepth = 8U;
        constexpr std::size_t kMaximumIndirectDwords = 1U << 20U;
        constexpr std::size_t kMaximumIndirectNodes = 4096U;
        // Reject an exhausted stream-wide node budget before allocating or
        // reading another root buffer. The recursive preflight accounts for
        // the accepted node after its contents have been staged.
        if (packet.type != Pm4PacketType::Type3 || packet.predicate ||
            (packet.opcode != native_pm4_indirect_buffer_opcode &&
             packet.opcode != native_pm4_indirect_buffer_pfd_opcode) ||
            packet.payload.size() != 2U || depth >= kMaximumIndirectDepth ||
            (!descendant_tree_preflighted &&
             total_nodes >= kMaximumIndirectNodes))
            return false;

        const std::uint32_t address = packet.payload[0];
        const std::uint32_t count = packet.payload[1];
        if ((address & 3U) != 0U || count == 0U ||
            (count & ~0x000FFFFFU) != 0U ||
            (!descendant_tree_preflighted &&
             count > kMaximumIndirectDwords - total_dwords))
            return false;
        const std::uint64_t end_address = static_cast<std::uint64_t>(address) +
            static_cast<std::uint64_t>(count) * sizeof(std::uint32_t);
        if (end_address > (std::uint64_t{1} << 32U)) return false;
        // The first call preflights and accounts for the complete tree.
        // Descendant execution reuses that accounting instead of charging
        // the same DWORDs a second time.
        if (!descendant_tree_preflighted) total_dwords += count;

        // Each recursion level owns a separate reusable staging buffer.
        // Evict stale deeper-level capacity before growing this level, but
        // preserve active ancestors (indices below depth) and this level.
        auto& stream = indirect_buffer_scratch_[depth];
        const auto fail_staging = [&stream]() noexcept {
            stream.clear();
            return false;
        };
        std::size_t retained_elsewhere = 0U;
        for (std::size_t level = 0U; level < indirect_buffer_scratch_.size();
             ++level) {
            if (level == depth) continue;
            const auto capacity = indirect_buffer_scratch_[level].capacity();
            if (capacity > maximum_retained_indirect_buffer_dwords -
                               retained_elsewhere) {
                retained_elsewhere = maximum_retained_indirect_buffer_dwords;
                break;
            }
            retained_elsewhere += capacity;
        }
        if (count > maximum_retained_indirect_buffer_dwords -
                        retained_elsewhere) {
            for (std::size_t level = depth + 1U;
                 level < indirect_buffer_scratch_.size(); ++level) {
                std::vector<std::uint32_t>{}.swap(indirect_buffer_scratch_[level]);
            }
        }
        retained_elsewhere = 0U;
        for (std::size_t level = 0U; level < indirect_buffer_scratch_.size();
             ++level) {
            if (level == depth) continue;
            const auto capacity = indirect_buffer_scratch_[level].capacity();
            if (capacity > maximum_retained_indirect_buffer_dwords -
                               retained_elsewhere) {
                retained_elsewhere = maximum_retained_indirect_buffer_dwords;
                break;
            }
            retained_elsewhere += capacity;
        }
        if (count > maximum_retained_indirect_buffer_dwords -
                        retained_elsewhere) return fail_staging();
        try {
            if (stream.capacity() < count) stream.reserve(count);
            if (retained_indirect_buffer_dwords() >
                maximum_retained_indirect_buffer_dwords) {
                // reserve() may over-allocate beyond the requested count.
                // Reclaim inactive deeper levels before rejecting this level.
                for (std::size_t level = depth + 1U;
                     level < indirect_buffer_scratch_.size(); ++level) {
                    std::vector<std::uint32_t>{}.swap(
                        indirect_buffer_scratch_[level]);
                }
                if (retained_indirect_buffer_dwords() >
                    maximum_retained_indirect_buffer_dwords) {
                    std::vector<std::uint32_t>{}.swap(stream);
                    return false;
                }
            }
            stream.resize(count);
        } catch (...) {
            stream.clear();
            return false;
        }
        if (reuse_cached_tree && already_staged.size() != count)
            return fail_staging();
        if (!already_staged.empty()) {
            // Execute the exact child/root words inspected by the tree
            // preflight; do not refetch mutable guest command memory.
            if (already_staged.size() != count) return fail_staging();
            std::copy(already_staged.begin(), already_staged.end(),
                      stream.begin());
        } else {
            for (std::size_t i = 0; i < stream.size(); ++i) {
                if (!read_dword(static_cast<std::uint64_t>(address) +
                                i * sizeof(std::uint32_t), stream[i]))
                    return fail_staging();
            }
        }

        // Cache the entire descendant tree in traversal order. Child execution
        // consumes these exact vectors rather than rereading guest command RAM.
        // Allocation failures are handled by preflight_indirect_tree.
        // Root-level storage remains temporary and bounded by the tree limits.
        // Validate every packet boundary in this level before dispatching
        // any command. Otherwise a malformed trailing packet could make a
        // retry replay side effects from valid commands at the front.
        // Preflight the complete descendant tree as well. A malformed child
        // must not be discovered only after earlier parent commands commit.
        std::size_t staged_children_expected_end = staged_descendants.size();
        if (!descendant_tree_preflighted && !reuse_cached_tree) {
            std::size_t preflight_total_dwords = total_dwords - count;
            if (!preflight_indirect_tree(packet, read_dword, depth,
                                         preflight_total_dwords,
                                         total_nodes, staged_descendants,
                                         stream))
                return fail_staging();
            staged_children_expected_end = staged_descendants.size();
        }
        std::size_t validation_cursor = 0U;
        while (validation_cursor < stream.size()) {
            Pm4PacketView validated{};
            if (decode_one(stream, validation_cursor, validated) !=
                Pm4DecodeResult::Ok)
                return fail_staging();
            if (validated.type == Pm4PacketType::Type3 &&
                (validated.opcode == native_pm4_indirect_buffer_opcode ||
                 validated.opcode == native_pm4_indirect_buffer_pfd_opcode)) {
                if (validated.predicate || validated.payload.size() != 2U ||
                    depth + 1U >= kMaximumIndirectDepth)
                    return fail_staging();
                const std::uint32_t child_address = validated.payload[0];
                const std::uint32_t child_count = validated.payload[1];
                if ((child_address & 3U) != 0U || child_count == 0U ||
                    (child_count & ~0x000FFFFFU) != 0U ||
                    static_cast<std::uint64_t>(child_address) +
                            static_cast<std::uint64_t>(child_count) *
                                sizeof(std::uint32_t) >
                        (std::uint64_t{1} << 32U))
                    return fail_staging();
            }
        }

        // Evaluate every WAIT in the staged tree before dispatching any
        // command with side effects. A blocked wait must not leave earlier
        // parent/child commands committed and then replay them on retry.
        if (!descendant_tree_preflighted) {
            bool nested_wait_pending = false;
            const auto preflight_waits =
                [&](auto&& self, std::span<const std::uint32_t> words,
                    std::size_t& child_index) noexcept -> bool {
                    std::size_t wait_cursor = 0U;
                    while (wait_cursor < words.size()) {
                        Pm4PacketView candidate{};
                        if (decode_one(words, wait_cursor, candidate) !=
                            Pm4DecodeResult::Ok)
                            return false;
                        if (candidate.type != Pm4PacketType::Type3)
                            continue;
                        if (candidate.opcode == native_pm4_indirect_buffer_opcode ||
                            candidate.opcode ==
                                native_pm4_indirect_buffer_pfd_opcode) {
                            if (child_index >= staged_descendants.size())
                                return false;
                            const auto child =
                                std::span<const std::uint32_t>(
                                    staged_descendants[child_index++]);
                            if (!self(self, child, child_index)) return false;
                        } else if (candidate.opcode ==
                                   native_pm4_wait_reg_mem_opcode) {
                            bool matched = false;
                            const auto result = evaluate_wait_reg_mem(
                                candidate, read_dword, matched);
                            if (result == WaitResult::Pending) {
                                nested_wait_pending = true;
                                return false;
                            }
                            if (result != WaitResult::Satisfied || !matched)
                                return false;
                        }
                    }
                    return true;
                };
            // staged_descendants is shared across all top-level IB packets
            // in one submission. Start at this tree's first child, not at
            // index zero, which may belong to an earlier completed IB.
            std::size_t wait_child_index = staged_child_index;
            if (!preflight_waits(preflight_waits, stream, wait_child_index) ||
                wait_child_index != staged_children_expected_end) {
                // Expose a genuine unsatisfied nested WAIT to the scheduler.
                // Read failures and malformed packets remain errors, not waits.
                wait_pending_ = nested_wait_pending;
                // Keep the root level intact for the scheduler to move into
                // persistent continuation state. Other failures discard it.
                if (nested_wait_pending) return false;
                return fail_staging();
            }
            wait_pending_ = false;
        }

        std::size_t cursor = 0;
        while (cursor < stream.size()) {
            Pm4PacketView nested{};
            if (decode_one(stream, cursor, nested) != Pm4DecodeResult::Ok)
                return fail_staging();
            if (nested.type == Pm4PacketType::Type3 &&
                (nested.opcode == native_pm4_indirect_buffer_opcode ||
                 nested.opcode == native_pm4_indirect_buffer_pfd_opcode)) {
                if (staged_child_index >= staged_descendants.size())
                    return fail_staging();
                const auto child_staging =
                    std::span<const std::uint32_t>(
                        staged_descendants[staged_child_index++]);
                if (!execute_indirect_buffer(
                        nested, read_dword, depth + 1U, total_dwords,
                        total_nodes, true, false, child_staging,
                        staged_descendants, staged_child_index))
                    return fail_staging();
            } else if (nested.type == Pm4PacketType::Type3 &&
                       nested.opcode == native_pm4_wait_reg_mem_opcode) {
                // The complete staged tree's waits were satisfied in the
                // side-effect-free preflight above. Do not read them twice.
                continue;
            } else if (!execute_packet_with_memory(nested, read_dword)) {
                return fail_staging();
            }
        }
        // The top-level invocation owns the complete staged subtree. Every
        // cached descendant must be consumed exactly once, in preorder, before
        // this submission can be reported successful.
        if (!descendant_tree_preflighted &&
            staged_child_index != staged_children_expected_end)
            return fail_staging();
        // Retain capacity for reuse without counting completed command words
        // as live staging data after this recursion frame returns.
        stream.clear();
        return true;
    }

    // Keep the 128 KiB MMIO register file off the host stack. XenonCore embeds
    // this processor and many machine instances can coexist in frontend/tests.
    std::vector<std::uint32_t> registers_ = std::vector<std::uint32_t>(0x8000U, 0U);
    DrawSubmission last_draw_{};
    DrawSubmission draw_submission_scratch_{};
    std::vector<std::uint32_t> referenced_indices_scratch_{};
    std::vector<PreparedVertex> prepared_vertices_scratch_{};
    std::vector<std::array<std::uint32_t,3>> vertex_fetch_constants_scratch_{};
    XenosVertexPipeline::Layout vertex_layout_{};
    bool vertex_layout_valid_{false};
    std::uint64_t draw_count_{0};
    std::uint64_t event_write_completion_count_{0};
    std::vector<std::uint32_t> ring_scratch_{};
    // One bounded/reused staging allocation per supported nesting level.
    std::array<std::vector<std::uint32_t>, 8> indirect_buffer_scratch_{};
    std::vector<std::uint32_t> shader_load_scratch_{};
    std::vector<std::uint32_t> alu_constant_scratch_{};
    PhysicalWriteback physical_writeback_{nullptr};
    void* physical_writeback_context_{nullptr};
    PhysicalWritebackRange physical_writeback_range_{nullptr};
    void* physical_writeback_range_context_{nullptr};
    PhysicalRead physical_read_{nullptr};
    void* physical_read_context_{nullptr};
    PhysicalReadRange physical_read_range_{nullptr};
    void* physical_read_range_context_{nullptr};
    InterruptRequest interrupt_request_{nullptr};
    void* interrupt_request_context_{nullptr};
    bool interrupt_enabled_{true};
    bool interrupt_pending_{false};
    bool wait_pending_{false};
    std::vector<std::uint32_t> pending_stream_{};
    // Root IB words are retained too: guest command RAM can change while
    // WAIT_REG_MEM is pending, but the resumed submission must use its
    // originally preflighted command tree.
    std::vector<std::uint32_t> pending_indirect_root_{};
    std::vector<std::vector<std::uint32_t>> pending_indirect_descendants_{};
    std::size_t pending_indirect_child_index_{0U};
    bool pending_indirect_resume_{false};
    std::size_t pending_stream_cursor_{0U};
    bool blend_state_supported_{true};
    std::array<bool, 1024> alu_constant_written_{};
    std::array<bool, 8> bool_constant_written_{};
    // Translation scratch is owned by this command processor and reused
    // across shader reloads. The installed programs remain separate so a
    // failed translation never partially replaces a live shader.
    std::vector<XenosShaderProgram::Instruction> native_alu_translation_scratch_{};
    std::vector<XenosNativeControlFlow> native_control_translation_scratch_{};
    std::vector<XenosShaderProgram::FlowInstruction> fragment_flow_translation_scratch_{};
    std::vector<XenosShaderProgram::FlowInstruction> vertex_flow_translation_scratch_{};
    std::vector<XenosShaderProgram::Instruction> vertex_alu_translation_scratch_{};
    std::vector<std::uint8_t> vertex_alu_translated_slots_scratch_{};
    std::vector<XenosShaderProgram::Instruction> fragment_instruction_translation_scratch_{};
    std::vector<XenosDecodedFetch> native_fetch_decode_scratch_{};
    std::vector<XenosDecodedFetch> native_fetch_program_{};
    std::vector<XenosShaderProgram::Instruction> fragment_program_{};
    std::vector<XenosShaderProgram::FlowInstruction> fragment_flow_program_{};
    std::vector<XenosShaderProgram::Instruction> fragment_alu_program_{};
    XenosShaderProgram::State fragment_state_{};
    bool fragment_program_enabled_{false};
    bool fragment_control_flow_enabled_{false};
    std::vector<XenosShaderProgram::Instruction> vertex_program_{};
    XenosShaderProgram::State vertex_state_{};
    std::uint8_t vertex_position_input_{0U},vertex_color_input_{1U},
        vertex_texcoord_input_{2U},vertex_position_output_{0U},
        vertex_color_output_{1U},vertex_texcoord_output_{2U};
    bool vertex_program_enabled_{false};
    std::vector<XenosShaderProgram::FlowInstruction> vertex_flow_program_{};
    std::vector<XenosShaderProgram::Instruction> vertex_alu_program_{};
    bool vertex_control_flow_enabled_{false};
    std::array<TextureReadContext,16> texture_read_contexts_{};
    std::array<XenosTexture,16> texture_bindings_{};
    std::array<XenosTexture::ReadDword,16> texture_readers_{};
    std::array<void*,16> texture_contexts_{};
    static bool shade_fragment_depth(void* context,
        const std::array<float,4>& color,const std::array<float,4>& uv,
        float depth,std::array<float,4>& output,float& output_depth) noexcept {
        auto* self=static_cast<XenosCommandProcessor*>(context);
        if(self==nullptr||!self->fragment_control_flow_enabled_)return false;
        auto state=self->fragment_state_;
        XenosShaderProgram::FragmentInput input{};
        input.color=color;input.texcoord=uv;input.depth=depth;
        XenosShaderProgram::FragmentOutput result{};
        if(!XenosShaderProgram::execute_fragment_control_flow(
            self->fragment_flow_program_,self->fragment_alu_program_,
            input,state,result)||result.discard)return false;
        output=result.color;
        output_depth=result.depth;
        return true;
    }
    static bool shade_fragment(void* context,const std::array<float,4>& color,
        const std::array<float,4>& uv,float depth,
        std::array<float,4>& output) noexcept {
        auto* self=static_cast<XenosCommandProcessor*>(context);
        if(self==nullptr||
           (!self->fragment_program_enabled_&&!self->fragment_control_flow_enabled_))
            return false;
        auto state=self->fragment_state_;
        state.instruction_pointer=0U;
        state.instruction_budget=static_cast<std::uint32_t>(
            (std::min<std::size_t>)(65536U,self->fragment_program_.size()));
        XenosShaderProgram::FragmentInput input{};
        input.color=color;input.texcoord=uv;input.depth=depth;
        XenosShaderProgram::FragmentOutput result{};
        const bool executed=self->fragment_control_flow_enabled_
            ? XenosShaderProgram::execute_fragment_control_flow(
                self->fragment_flow_program_,self->fragment_alu_program_,
                input,state,result)
            : XenosShaderProgram::execute_fragment(
                self->fragment_program_,input,state,result);
        if(!executed)return false;
        if(result.discard)return false;
        output=result.color;
        return true;
    }
    XenosFramebuffer framebuffer_{};
    // Reused transactional target; published only after a complete draw.
    XenosFramebuffer framebuffer_render_scratch_{};
};

} // namespace onix360::gpu
