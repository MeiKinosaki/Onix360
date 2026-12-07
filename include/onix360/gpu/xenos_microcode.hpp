#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <utility>
#include "onix360/gpu/xenos_vertex_pipeline.hpp"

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

class XenosMicrocodeFetchDecoder {
public:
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
        if(dwords.empty() || dwords.size()%3U!=0U || dwords.size()/3U>65536U)
            return false;
        std::vector<XenosDecodedFetch> decoded;
        decoded.reserve(dwords.size()/3U);
        for(std::size_t i=0;i<dwords.size();i+=3U){
            const std::array<std::uint32_t,3> words{
                dwords[i],dwords[i+1U],dwords[i+2U]};
            XenosDecodedFetch instruction{};
            if(!decode_fetch(words,instruction))return false;
            decoded.push_back(instruction);
        }
        output=std::move(decoded);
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
