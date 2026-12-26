#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "onix360/gpu/xenos_shader.hpp"

namespace onix360::state {

// Explicit little-endian wire primitives for the future v11 shader section.
// No C++ object bytes, padding, pointers, or host addresses are persisted.
class ShaderStateCodec {
public:
    using Program = gpu::XenosShaderProgram;

    static bool valid_instruction(const Program::Instruction& value) noexcept {
        const auto valid_register = [](std::uint8_t index) {
            return index < 128U;
        };
        if (static_cast<std::uint8_t>(value.opcode) >
                static_cast<std::uint8_t>(Program::Opcode::ExportDepth) ||
            !valid_register(value.destination) ||
            !valid_register(value.source_a) ||
            !valid_register(value.source_b) ||
            !valid_register(value.source_c) ||
            value.constant_index >= 256U || value.texture_slot >= 16U ||
            (value.write_mask & 0xF0U) != 0U)
            return false;
        for (auto lane : value.swizzle) if (lane >= 4U) return false;
        for (auto lane : value.swizzle_b) if (lane >= 4U) return false;
        for (auto lane : value.swizzle_c) if (lane >= 4U) return false;
        if (value.has_scalar_alu &&
            (!gpu::XenosScalarAlu::is_supported_opcode(value.scalar_opcode) ||
             !valid_register(value.scalar_destination) ||
             !valid_register(value.scalar_source_a) ||
             !valid_register(value.scalar_source_b) ||
             value.scalar_component_a >= 4U ||
             value.scalar_component_b >= 4U ||
             (value.scalar_write_mask & 0xF0U) != 0U))
            return false;
        return true;
    }

    static void encode_instruction(std::vector<std::uint8_t>& out,
                                   const Program::Instruction& value) {
        if (!valid_instruction(value))
            throw std::invalid_argument("invalid shader instruction fields");
        put8(out, static_cast<std::uint8_t>(value.opcode));
        put8(out, value.destination); put8(out, value.source_a);
        put8(out, value.source_b); put8(out, value.source_c);
        put16(out, value.constant_index); put8(out, value.texture_slot);
        for (auto lane : value.swizzle) put8(out, lane);
        for (auto lane : value.swizzle_b) put8(out, lane);
        for (auto lane : value.swizzle_c) put8(out, lane);
        put_bool(out, value.negate_a); put_bool(out, value.negate_b);
        put_bool(out, value.saturate); put8(out, value.write_mask);
        put_bool(out, value.export_color); put_bool(out, value.export_depth);
        put_bool(out, value.has_scalar_alu);
        put8(out, static_cast<std::uint8_t>(value.scalar_opcode));
        put8(out, value.scalar_destination); put8(out, value.scalar_source_a);
        put8(out, value.scalar_source_b); put8(out, value.scalar_component_a);
        put8(out, value.scalar_component_b); put_bool(out, value.scalar_negate_a);
        put8(out, value.scalar_write_mask); put_bool(out, value.scalar_predicate);
        put_bool(out, value.scalar_clamp);
    }

    static bool decode_instruction(std::span<const std::uint8_t> bytes,
                                   std::size_t& offset,
                                   Program::Instruction& destination) noexcept {
        constexpr std::size_t wire_size = 37U;
        if (offset > bytes.size() || wire_size > bytes.size() - offset)
            return false;
        std::size_t p = offset;
        Program::Instruction value{};
        std::uint8_t opcode = 0, scalar_opcode = 0;
        if (!get8(bytes,p,opcode) ||
            opcode > static_cast<std::uint8_t>(Program::Opcode::ExportDepth))
            return false;
        value.opcode = static_cast<Program::Opcode>(opcode);
        if (!get8(bytes,p,value.destination) || !get8(bytes,p,value.source_a) ||
            !get8(bytes,p,value.source_b) || !get8(bytes,p,value.source_c) ||
            !get16(bytes,p,value.constant_index) || !get8(bytes,p,value.texture_slot))
            return false;
        for (auto& lane : value.swizzle) if (!get8(bytes,p,lane) || lane >= 4U) return false;
        for (auto& lane : value.swizzle_b) if (!get8(bytes,p,lane) || lane >= 4U) return false;
        for (auto& lane : value.swizzle_c) if (!get8(bytes,p,lane) || lane >= 4U) return false;
        if (!get_bool(bytes,p,value.negate_a) || !get_bool(bytes,p,value.negate_b) ||
            !get_bool(bytes,p,value.saturate) || !get8(bytes,p,value.write_mask) ||
            (value.write_mask & 0xF0U) != 0U ||
            !get_bool(bytes,p,value.export_color) || !get_bool(bytes,p,value.export_depth) ||
            !get_bool(bytes,p,value.has_scalar_alu) || !get8(bytes,p,scalar_opcode))
            return false;
        value.scalar_opcode = static_cast<gpu::XenosScalarAluOpcode>(scalar_opcode);
        if (value.has_scalar_alu &&
            !gpu::XenosScalarAlu::is_supported_opcode(value.scalar_opcode))
            return false;
        if (!get8(bytes,p,value.scalar_destination) ||
            !get8(bytes,p,value.scalar_source_a) ||
            !get8(bytes,p,value.scalar_source_b) ||
            !get8(bytes,p,value.scalar_component_a) ||
            !get8(bytes,p,value.scalar_component_b) ||
            value.scalar_component_a >= 4U || value.scalar_component_b >= 4U ||
            !get_bool(bytes,p,value.scalar_negate_a) ||
            !get8(bytes,p,value.scalar_write_mask) ||
            (value.scalar_write_mask & 0xF0U) != 0U ||
            !get_bool(bytes,p,value.scalar_predicate) ||
            !get_bool(bytes,p,value.scalar_clamp))
            return false;
        if (!valid_instruction(value)) return false;
        destination = value;
        offset = p;
        return true;
    }

    static constexpr std::uint32_t kMaxProgramInstructions = 1U << 20U;

    static void encode_instruction_program(
        std::vector<std::uint8_t>& out,
        const std::vector<Program::Instruction>& instructions) {
        if (instructions.size() > kMaxProgramInstructions)
            throw std::length_error("shader instruction program exceeds codec limit");
        put32(out, static_cast<std::uint32_t>(instructions.size()));
        for (const auto& instruction : instructions)
            encode_instruction(out, instruction);
    }

    static bool decode_instruction_program(
        std::span<const std::uint8_t> bytes, std::size_t& offset,
        std::vector<Program::Instruction>& destination) {
        std::size_t p = offset;
        std::uint32_t count = 0;
        if (!get32(bytes, p, count) || count > kMaxProgramInstructions ||
            static_cast<std::uint64_t>(count) * 37ULL > bytes.size() - p)
            return false;
        std::vector<Program::Instruction> decoded;
        decoded.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            Program::Instruction instruction{};
            if (!decode_instruction(bytes, p, instruction)) return false;
            decoded.push_back(instruction);
        }
        destination = std::move(decoded);
        offset = p;
        return true;
    }

    static void encode_flow_program(
        std::vector<std::uint8_t>& out,
        const std::vector<Program::FlowInstruction>& instructions) {
        if (instructions.size() > kMaxProgramInstructions)
            throw std::length_error("shader flow program exceeds codec limit");
        put32(out, static_cast<std::uint32_t>(instructions.size()));
        for (const auto& instruction : instructions)
            encode_flow_instruction(out, instruction);
    }

    static bool decode_flow_program(
        std::span<const std::uint8_t> bytes, std::size_t& offset,
        std::vector<Program::FlowInstruction>& destination) {
        std::size_t p = offset;
        std::uint32_t count = 0;
        if (!get32(bytes, p, count) || count > kMaxProgramInstructions ||
            static_cast<std::uint64_t>(count) * 14ULL > bytes.size() - p)
            return false;
        std::vector<Program::FlowInstruction> decoded;
        decoded.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            Program::FlowInstruction instruction{};
            if (!decode_flow_instruction(bytes, p, instruction)) return false;
            decoded.push_back(instruction);
        }
        destination = std::move(decoded);
        offset = p;
        return true;
    }

    // Serializes execution data and sampler configuration. Host texture
    // pointers are deliberately omitted; texture_bound is the stable guest
    // binding-presence bitmap restored by the caller.
    static void encode_state(std::vector<std::uint8_t>& out,
                             const Program::State& value,
                             const std::array<bool,16>& texture_bound) {
        for (const auto& reg : value.registers) for (float lane : reg) put_float(out,lane);
        for (const auto& constant : value.constants) for (float lane : constant) put_float(out,lane);
        for (bool flag : value.bool_constants) put_bool(out,flag);
        for (bool flag : texture_bound) put_bool(out,flag);
        for (const auto& sampler : value.samplers) {
            put8(out,static_cast<std::uint8_t>(sampler.min_filter));
            put8(out,static_cast<std::uint8_t>(sampler.mag_filter));
            put8(out,static_cast<std::uint8_t>(sampler.u));
            put8(out,static_cast<std::uint8_t>(sampler.v));
            put_float(out,sampler.min_lod); put_float(out,sampler.max_lod);
            put_float(out,sampler.lod_bias);
        }
        put32(out,value.instruction_pointer); put32(out,value.instruction_budget);
        put_float(out,value.previous_scalar);
        for (float lane : value.exported_color) put_float(out,lane);
        put_float(out,value.exported_depth);
        put_bool(out,value.has_color_export); put_bool(out,value.has_depth_export);
        put_bool(out,value.fragment_killed);
    }

    static bool decode_state(std::span<const std::uint8_t> bytes,
                             std::size_t& offset, Program::State& destination,
                             std::array<bool,16>& texture_bound) noexcept {
        constexpr std::size_t shader_float_bytes = ((128U+256U)*4U+6U)*4U;
        constexpr std::size_t bool_bytes = 256U+16U+3U;
        constexpr std::size_t sampler_bytes = 16U*16U;
        constexpr std::size_t fixed_bytes = shader_float_bytes+bool_bytes+sampler_bytes+8U;
        if(offset>bytes.size()||fixed_bytes>bytes.size()-offset)return false;
        std::size_t p=offset;
        Program::State value{};
        std::array<bool,16> bindings{};
        for(auto& reg:value.registers)for(auto& lane:reg)if(!get_float(bytes,p,lane))return false;
        for(auto& constant:value.constants)for(auto& lane:constant)if(!get_float(bytes,p,lane))return false;
        for(auto& flag:value.bool_constants)if(!get_bool(bytes,p,flag))return false;
        for(auto& flag:bindings)if(!get_bool(bytes,p,flag))return false;
        for(auto& sampler:value.samplers){
            std::uint8_t min_filter=0,mag_filter=0,u=0,v=0;
            if(!get8(bytes,p,min_filter)||min_filter>static_cast<std::uint8_t>(gpu::XenosTexture::Filter::Linear)||
               !get8(bytes,p,mag_filter)||mag_filter>static_cast<std::uint8_t>(gpu::XenosTexture::Filter::Linear)||
               !get8(bytes,p,u)||u>static_cast<std::uint8_t>(gpu::XenosTexture::Address::Mirror)||
               !get8(bytes,p,v)||v>static_cast<std::uint8_t>(gpu::XenosTexture::Address::Mirror))return false;
            sampler.min_filter=static_cast<gpu::XenosTexture::Filter>(min_filter);
            sampler.mag_filter=static_cast<gpu::XenosTexture::Filter>(mag_filter);
            sampler.u=static_cast<gpu::XenosTexture::Address>(u);
            sampler.v=static_cast<gpu::XenosTexture::Address>(v);
            if(!get_float(bytes,p,sampler.min_lod)||!get_float(bytes,p,sampler.max_lod)||
               !get_float(bytes,p,sampler.lod_bias)||!std::isfinite(sampler.min_lod)||
               !std::isfinite(sampler.max_lod)||!std::isfinite(sampler.lod_bias)||
               sampler.min_lod>sampler.max_lod)return false;
        }
        if(!get32(bytes,p,value.instruction_pointer)||!get32(bytes,p,value.instruction_budget)||
           value.instruction_budget>1048576U||!get_float(bytes,p,value.previous_scalar))return false;
        for(auto& lane:value.exported_color)if(!get_float(bytes,p,lane))return false;
        if(!get_float(bytes,p,value.exported_depth)||!get_bool(bytes,p,value.has_color_export)||
           !get_bool(bytes,p,value.has_depth_export)||!get_bool(bytes,p,value.fragment_killed))return false;
        destination=value;
        texture_bound=bindings;
        offset=p;
        return true;
    }

    static bool valid_flow_instruction(
        const Program::FlowInstruction& value) noexcept {
        return static_cast<std::uint8_t>(value.opcode) <=
                   static_cast<std::uint8_t>(Program::FlowOpcode::End) &&
               value.predicate_register < 128U &&
               value.predicate_component < 4U;
    }

    static void encode_flow_instruction(std::vector<std::uint8_t>& out,
                                        const Program::FlowInstruction& value) {
        if (!valid_flow_instruction(value))
            throw std::invalid_argument("invalid shader control-flow fields");
        put8(out, static_cast<std::uint8_t>(value.opcode));
        put32(out, value.target); put32(out, value.alu_index);
        put8(out, value.predicate_register); put8(out, value.predicate_component);
        put16(out, value.loop_count); put8(out, value.predicate_bool_index);
    }

    static bool decode_flow_instruction(std::span<const std::uint8_t> bytes,
                                        std::size_t& offset,
                                        Program::FlowInstruction& destination) noexcept {
        constexpr std::size_t wire_size = 14U;
        if (offset > bytes.size() || wire_size > bytes.size() - offset)
            return false;
        std::size_t p = offset;
        Program::FlowInstruction value{};
        std::uint8_t opcode = 0;
        if (!get8(bytes,p,opcode) ||
            opcode > static_cast<std::uint8_t>(Program::FlowOpcode::End) ||
            !get32(bytes,p,value.target) || !get32(bytes,p,value.alu_index) ||
            !get8(bytes,p,value.predicate_register) ||
            !get8(bytes,p,value.predicate_component) ||
            value.predicate_component >= 4U ||
            !get16(bytes,p,value.loop_count) ||
            !get8(bytes,p,value.predicate_bool_index))
            return false;
        value.opcode = static_cast<Program::FlowOpcode>(opcode);
        if (!valid_flow_instruction(value)) return false;
        destination = value;
        offset = p;
        return true;
    }

private:
    static void put_float(std::vector<std::uint8_t>& out,float value) {
        const auto bits=std::bit_cast<std::uint32_t>(value);
        put32(out,bits);
    }
    static bool get_float(std::span<const std::uint8_t> bytes,std::size_t& p,float& value) noexcept {
        std::uint32_t bits=0;if(!get32(bytes,p,bits))return false;
        value=std::bit_cast<float>(bits);return true;
    }
    static void put8(std::vector<std::uint8_t>& out, std::uint8_t v) { out.push_back(v); }
    static void put_bool(std::vector<std::uint8_t>& out, bool v) { put8(out, v ? 1U : 0U); }
    static void put16(std::vector<std::uint8_t>& out, std::uint16_t v) {
        put8(out,static_cast<std::uint8_t>(v)); put8(out,static_cast<std::uint8_t>(v>>8U));
    }
    static void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
        for (unsigned i=0;i<4U;++i) put8(out,static_cast<std::uint8_t>(v>>(i*8U)));
    }
    static bool get8(std::span<const std::uint8_t> b,std::size_t& p,std::uint8_t& v) noexcept {
        if(p>=b.size()) return false; v=b[p++]; return true;
    }
    static bool get_bool(std::span<const std::uint8_t> b,std::size_t& p,bool& v) noexcept {
        std::uint8_t raw=0; if(!get8(b,p,raw)||raw>1U) return false; v=raw!=0U; return true;
    }
    static bool get16(std::span<const std::uint8_t> b,std::size_t& p,std::uint16_t& v) noexcept {
        std::uint8_t lo=0,hi=0; if(!get8(b,p,lo)||!get8(b,p,hi)) return false;
        v=static_cast<std::uint16_t>(lo|(static_cast<std::uint16_t>(hi)<<8U)); return true;
    }
    static bool get32(std::span<const std::uint8_t> b,std::size_t& p,std::uint32_t& v) noexcept {
        v=0; for(unsigned i=0;i<4U;++i){std::uint8_t part=0;if(!get8(b,p,part))return false;v|=static_cast<std::uint32_t>(part)<<(i*8U);} return true;
    }
};

} // namespace onix360::state
