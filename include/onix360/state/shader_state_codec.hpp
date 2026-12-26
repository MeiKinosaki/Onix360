#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "onix360/gpu/xenos_shader.hpp"

namespace onix360::state {

// Explicit little-endian wire primitives for the future v11 shader section.
// No C++ object bytes, padding, pointers, or host addresses are persisted.
class ShaderStateCodec {
public:
    using Program = gpu::XenosShaderProgram;

    static void encode_instruction(std::vector<std::uint8_t>& out,
                                   const Program::Instruction& value) {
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
        destination = value;
        offset = p;
        return true;
    }

    static void encode_flow_instruction(std::vector<std::uint8_t>& out,
                                        const Program::FlowInstruction& value) {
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
        destination = value;
        offset = p;
        return true;
    }

private:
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
