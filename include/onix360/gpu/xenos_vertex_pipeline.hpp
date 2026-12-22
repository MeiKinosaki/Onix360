#pragma once

#include <array>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>
#include "onix360/gpu/xenos_half_float.hpp"
#include "onix360/gpu/xenos_endian.hpp"

namespace onix360::gpu {

// Guest vertex layouts are supplied by the Xenos fetch-constant decoder.
// Addresses are physical Xbox 360 addresses; reads are performed through the
// machine's physical-memory callback, never by dereferencing guest pointers.
enum class VertexElementFormat : std::uint8_t {
    Float32x2,
    Float32x3,
    Float32x4,
    Float16x2,
    Float16x4,
    UNorm8x4,
    SNorm16x2,
    UNorm16x2,
    Float32x1,
    SNorm8x4,
    UNorm16x4,
    SNorm16x4,
    UInt32x1,
    UInt32x2,
    UInt32x4,
    SInt32x1,
    SInt32x2,
    SInt32x4,
    UNorm10_10_10_2,
    SNorm10_10_10_2,
};

// Canonical byte width for every guest vertex element format. Shared by
// layout validation, fetch-constant decoding, and command submission.
[[nodiscard]] inline constexpr std::uint32_t vertex_element_byte_size(
    VertexElementFormat format) noexcept {
    switch (format) {
        case VertexElementFormat::Float32x1:
        case VertexElementFormat::UInt32x1:
        case VertexElementFormat::SInt32x1:
        case VertexElementFormat::Float16x2:
        case VertexElementFormat::UNorm8x4:
        case VertexElementFormat::SNorm8x4:
        case VertexElementFormat::SNorm16x2:
        case VertexElementFormat::UNorm16x2:
        case VertexElementFormat::UNorm10_10_10_2:
        case VertexElementFormat::SNorm10_10_10_2: return 4U;
        case VertexElementFormat::Float32x2:
        case VertexElementFormat::UInt32x2:
        case VertexElementFormat::SInt32x2:
        case VertexElementFormat::Float16x4:
        case VertexElementFormat::SNorm16x4:
        case VertexElementFormat::UNorm16x4: return 8U;
        case VertexElementFormat::Float32x3: return 12U;
        case VertexElementFormat::Float32x4:
        case VertexElementFormat::UInt32x4:
        case VertexElementFormat::SInt32x4: return 16U;
    }
    return 0U;
}

struct VertexElement {
    std::uint16_t stream{0};
    std::uint16_t offset{0};
    VertexElementFormat format{VertexElementFormat::Float32x4};
};

struct VertexStream {
    std::uint32_t guest_address{0};
    std::uint32_t stride{0};
    std::uint32_t vertex_count{0};
    // Xenos fetch-constant endian selector: 0 none, 1 swap bytes in
    // 16-bit lanes, 2 reverse DWORD bytes, 3 swap 16-bit lanes.
    std::uint32_t endian{0};
};

struct GuestVertex {
    std::array<float, 4> position{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
    bool has_position{false};
    bool has_color{false};
    std::array<float,4> texcoord{};
    bool has_texcoord{false};
};

struct ClipVertex {
    float x{}, y{}, z{}, w{1.0F};
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float,4> texcoord{};
};

class XenosVertexPipeline {
public:
    using ReadDword = bool (*)(void*, std::uint32_t, std::uint32_t&) noexcept;

    struct Layout {
        std::array<VertexStream, 16> streams{};
        std::array<VertexElement, 16> elements{};
        std::uint8_t element_count{0};
        std::uint8_t position_element{0xFFU};
        std::uint8_t color_element{0xFFU};
        std::uint8_t texcoord_element{0xFFU};
        std::array<float, 16> position_matrix{
            1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        std::uint32_t viewport_x{0}, viewport_y{0};
        std::uint32_t viewport_width{640}, viewport_height{480};
        float depth_min{0.0F}, depth_max{1.0F};
    };

    [[nodiscard]] static bool valid(const Layout& layout) noexcept {
        if (layout.element_count == 0U ||
            layout.element_count > layout.elements.size() ||
            layout.viewport_width == 0U || layout.viewport_height == 0U ||
            layout.viewport_width > 1920U || layout.viewport_height > 1080U ||
            !std::isfinite(layout.depth_min) || !std::isfinite(layout.depth_max) ||
            layout.depth_min > layout.depth_max)
            return false;
        for (std::size_t i = 0; i < layout.element_count; ++i) {
            const auto& e = layout.elements[i];
            if (e.stream >= layout.streams.size()) return false;
            const auto& s = layout.streams[e.stream];
            const auto bytes = element_size(e.format);
            const auto stream_span =
                static_cast<std::uint64_t>(s.stride) * s.vertex_count;
            const auto stream_end =
                static_cast<std::uint64_t>(s.guest_address) + stream_span;
            if (s.stride == 0U || s.vertex_count == 0U || bytes == 0U ||
                s.endian > 3U ||
                static_cast<std::uint32_t>(e.offset) + bytes > s.stride ||
                stream_span == 0U || stream_end > (std::uint64_t{1} << 32U))
                return false;
        }
        if (layout.position_element >= layout.element_count) return false;
        return true;
    }

    [[nodiscard]] static bool fetch(const Layout& layout, std::uint32_t index,
                                    ReadDword reader, void* context,
                                    GuestVertex& output) noexcept {
        if (!valid(layout)) return false;
        return fetch_validated(layout,index,reader,context,output);
    }

    // Caller must validate the immutable layout before processing a batch.
    // Keeps per-vertex fetch work free of repeated whole-layout validation.
    [[nodiscard]] static bool fetch_validated(
        const Layout& layout,std::uint32_t index,ReadDword reader,
        void* context,GuestVertex& output) noexcept {
        if (reader == nullptr) return false;
        GuestVertex vertex{};
        for (std::size_t i = 0; i < layout.element_count; ++i) {
            const auto& element = layout.elements[i];
            const auto& stream = layout.streams[element.stream];
            if (index >= stream.vertex_count) return false;
            const std::uint64_t base = static_cast<std::uint64_t>(stream.guest_address) +
                static_cast<std::uint64_t>(index) * stream.stride + element.offset;
            std::array<float, 4> values{0.0F, 0.0F, 0.0F, 1.0F};
            if (!decode_element(base, element.format, stream.endian, reader, context, values))
                return false;
            if (i == layout.position_element) {
                vertex.position = values;
                vertex.has_position = true;
            }
            if (i == layout.color_element) {
                vertex.color = values;
                vertex.has_color = true;
            }
            if (i == layout.texcoord_element) {
                vertex.texcoord = values;
                vertex.has_texcoord = true;
            }
        }
        if (!vertex.has_position) return false;
        output = vertex;
        return true;
    }

    [[nodiscard]] static bool transform(const Layout& layout,
                                        const GuestVertex& input,
                                        ClipVertex& output) noexcept {
        if (!valid(layout)) return false;
        return transform_validated(layout,input,output);
    }

    // Caller must validate the immutable layout before processing a batch.
    [[nodiscard]] static bool transform_validated(
        const Layout& layout,const GuestVertex& input,
        ClipVertex& output) noexcept {
        if (!input.has_position) return false;
        const auto& p = input.position;
        ClipVertex result{};
        result.x = layout.position_matrix[0]*p[0] + layout.position_matrix[1]*p[1] +
                   layout.position_matrix[2]*p[2] + layout.position_matrix[3]*p[3];
        result.y = layout.position_matrix[4]*p[0] + layout.position_matrix[5]*p[1] +
                   layout.position_matrix[6]*p[2] + layout.position_matrix[7]*p[3];
        result.z = layout.position_matrix[8]*p[0] + layout.position_matrix[9]*p[1] +
                   layout.position_matrix[10]*p[2] + layout.position_matrix[11]*p[3];
        result.w = layout.position_matrix[12]*p[0] + layout.position_matrix[13]*p[1] +
                   layout.position_matrix[14]*p[2] + layout.position_matrix[15]*p[3];
        result.color = input.has_color ? input.color :
            std::array<float,4>{1.0F,1.0F,1.0F,1.0F};
        result.texcoord = input.has_texcoord ? input.texcoord :
            std::array<float,4>{0.0F,0.0F,0.0F,1.0F};
        if (!std::isfinite(result.x) || !std::isfinite(result.y) ||
            !std::isfinite(result.z) || !std::isfinite(result.w) ||
            std::fabs(result.w) < 1.0e-8F)
            return false;
        output = result;
        return true;
    }

    [[nodiscard]] static bool clip_triangle(
        const std::array<ClipVertex,3>& input,
        std::array<ClipVertex,9>& output,
        std::size_t& output_count) noexcept {
        // Homogeneous clipping against the six D3D-style clip planes. The
        // Xenos guest depth interval is [0,w]; x and y remain [-w,+w].
        std::array<ClipVertex,12> a{}, b{};
        std::size_t count = 3U;
        const auto outcode=[](const ClipVertex& v) noexcept {
            std::uint8_t code=0U;
            if(v.x < -v.w) code|=1U<<0U;
            if(v.x >  v.w) code|=1U<<1U;
            if(v.y < -v.w) code|=1U<<2U;
            if(v.y >  v.w) code|=1U<<3U;
            if(v.z < 0.0F) code|=1U<<4U;
            if(v.z > v.w) code|=1U<<5U;
            return code;
        };
        std::uint8_t combined_or=0U,combined_and=0x3FU;
        for (std::size_t i=0;i<3U;++i) {
            const auto& v=input[i];
            if(!std::isfinite(v.x)||!std::isfinite(v.y)||
               !std::isfinite(v.z)||!std::isfinite(v.w)) return false;
            const auto code=outcode(v);
            combined_or=static_cast<std::uint8_t>(combined_or|code);
            combined_and=static_cast<std::uint8_t>(combined_and&code);
            a[i]=v;
        }
        // Cohen-Sutherland style trivial tests avoid polygon clipping for
        // triangles wholly inside or wholly outside a common clip plane.
        if(combined_and!=0U){output_count=0U;return true;}
        if(combined_or==0U){
            std::copy(input.begin(), input.end(), output.begin());
            output_count=3U;
            return true;
        }
        const auto distance=[](const ClipVertex& v,std::size_t plane) noexcept {
            switch(plane){
                case 0:return v.x+v.w;
                case 1:return v.w-v.x;
                case 2:return v.y+v.w;
                case 3:return v.w-v.y;
                case 4:return v.z;
                default:return v.w-v.z;
            }
        };
        for(std::size_t plane=0;plane<6U;++plane){
            if(count==0U){output_count=0U;return true;}
            std::size_t next_count=0U;
            ClipVertex previous=a[count-1U];
            float previous_distance=distance(previous,plane);
            bool previous_inside=previous_distance>=0.0F;
            for(std::size_t i=0;i<count;++i){
                const ClipVertex current=a[i];
                const float current_distance=distance(current,plane);
                const bool current_inside=current_distance>=0.0F;
                if(current_inside!=previous_inside){
                    const float denominator=previous_distance-current_distance;
                    if(!std::isfinite(denominator)||std::fabs(denominator)<1.0e-20F)
                        return false;
                    const float t=previous_distance/denominator;
                    if(next_count>=b.size())return false;
                    ClipVertex intersection{};
                    intersection.x=previous.x+(current.x-previous.x)*t;
                    intersection.y=previous.y+(current.y-previous.y)*t;
                    intersection.z=previous.z+(current.z-previous.z)*t;
                    intersection.w=previous.w+(current.w-previous.w)*t;
                    for(std::size_t k=0;k<4U;++k){
                        intersection.color[k]=previous.color[k]+
                            (current.color[k]-previous.color[k])*t;
                        intersection.texcoord[k]=previous.texcoord[k]+
                            (current.texcoord[k]-previous.texcoord[k])*t;
                    }
                    b[next_count++]=intersection;
                }
                if(current_inside){
                    if(next_count>=b.size())return false;
                    b[next_count++]=current;
                }
                previous=current;
                previous_distance=current_distance;
                previous_inside=current_inside;
            }
            count=next_count;
            a=b;
        }
        if(count>output.size())return false;
        for(std::size_t i=0;i<count;++i)output[i]=a[i];
        output_count=count;
        return true;
    }

    // Homogeneous segment clipping against the same six clip planes
    // used by triangles. A fully clipped segment is a successful operation
    // with visible=false; invalid/non-finite input is a failure.
    [[nodiscard]] static bool clip_line(const ClipVertex& input_a,
        const ClipVertex& input_b, ClipVertex& output_a,
        ClipVertex& output_b, bool& visible) noexcept {
        const auto finite_vertex=[](const ClipVertex& v) noexcept {
            if(!std::isfinite(v.x)||!std::isfinite(v.y)||
               !std::isfinite(v.z)||!std::isfinite(v.w)) return false;
            for(float c:v.color) if(!std::isfinite(c)) return false;
            for(float t:v.texcoord) if(!std::isfinite(t)) return false;
            return true;
        };
        if(!finite_vertex(input_a)||!finite_vertex(input_b)) return false;
        const auto outcode=[](const ClipVertex& v) noexcept {
            std::uint8_t code=0U;
            if(v.x < -v.w) code|=1U<<0U;
            if(v.x >  v.w) code|=1U<<1U;
            if(v.y < -v.w) code|=1U<<2U;
            if(v.y >  v.w) code|=1U<<3U;
            if(v.z < 0.0F) code|=1U<<4U;
            if(v.z > v.w) code|=1U<<5U;
            return code;
        };
        const auto code_a=outcode(input_a),code_b=outcode(input_b);
        if((code_a&code_b)!=0U){visible=false;return true;}
        if((code_a|code_b)==0U){
            output_a=input_a;output_b=input_b;visible=true;return true;
        }
        const auto distance=[](const ClipVertex& v,std::size_t plane) noexcept {
            switch(plane){
                case 0:return v.x+v.w;
                case 1:return v.w-v.x;
                case 2:return v.y+v.w;
                case 3:return v.w-v.y;
                case 4:return v.z;
                default:return v.w-v.z;
            }
        };
        float first=0.0F,last=1.0F;
        for(std::size_t plane=0;plane<6U;++plane){
            const float da=distance(input_a,plane);
            const float db=distance(input_b,plane);
            if(da<0.0F&&db<0.0F){visible=false;return true;}
            if((da<0.0F)!=(db<0.0F)){
                const float denominator=da-db;
                if(!std::isfinite(denominator)||std::fabs(denominator)<1.0e-20F)
                    return false;
                const float t=da/denominator;
                if(da<0.0F) first=(std::max)(first,t);
                else last=(std::min)(last,t);
                if(first>last){visible=false;return true;}
            }
        }
        const auto interpolate=[](const ClipVertex& a,const ClipVertex& b,
                                  float t) noexcept {
            ClipVertex v{};
            v.x=a.x+(b.x-a.x)*t; v.y=a.y+(b.y-a.y)*t;
            v.z=a.z+(b.z-a.z)*t; v.w=a.w+(b.w-a.w)*t;
            for(std::size_t i=0;i<4U;++i){
                v.color[i]=a.color[i]+(b.color[i]-a.color[i])*t;
                v.texcoord[i]=a.texcoord[i]+(b.texcoord[i]-a.texcoord[i])*t;
            }
            return v;
        };
        output_a=interpolate(input_a,input_b,first);
        output_b=interpolate(input_a,input_b,last);
        visible=true;
        return true;
    }

    struct ScreenTransform {
        float viewport_x{0.0F}, viewport_y{0.0F};
        float viewport_width{0.0F}, viewport_height{0.0F};
        float depth_min{0.0F}, depth_range{1.0F};
    };

    [[nodiscard]] static bool make_screen_transform(
        const Layout& layout,ScreenTransform& output) noexcept {
        if(!valid(layout))return false;
        output.viewport_x=static_cast<float>(layout.viewport_x);
        output.viewport_y=static_cast<float>(layout.viewport_y);
        output.viewport_width=static_cast<float>(layout.viewport_width);
        output.viewport_height=static_cast<float>(layout.viewport_height);
        output.depth_min=layout.depth_min;
        output.depth_range=layout.depth_max-layout.depth_min;
        return true;
    }

    [[nodiscard]] static bool to_screen(
        const ScreenTransform& transform,const ClipVertex& input,
        std::array<float,3>& output) noexcept {
        if(input.w<=0.0F||!std::isfinite(input.w))return false;
        const float inv_w=1.0F/input.w;
        const float nx=input.x*inv_w;
        const float ny=input.y*inv_w;
        const float nz=input.z*inv_w;
        if(!std::isfinite(nx)||!std::isfinite(ny)||!std::isfinite(nz))
            return false;
        output={
            transform.viewport_x+(nx*0.5F+0.5F)*transform.viewport_width,
            transform.viewport_y+(1.0F-(ny*0.5F+0.5F))*transform.viewport_height,
            transform.depth_min+nz*transform.depth_range};
        return true;
    }

    [[nodiscard]] static bool to_screen(const Layout& layout,
        const ClipVertex& input,std::array<float,3>& output) noexcept {
        ScreenTransform transform{};
        return make_screen_transform(layout,transform)&&
               to_screen(transform,input,output);
    }

    [[nodiscard]] static std::uint32_t pack_color(
        const std::array<float,4>& color) noexcept {
        const auto channel=[](float v) noexcept -> std::uint32_t {
            if (!std::isfinite(v)) return 0U;
            v = v < 0.0F ? 0.0F : (v > 1.0F ? 1.0F : v);
            return static_cast<std::uint32_t>(v * 255.0F + 0.5F);
        };
        return 0xFF000000U | (channel(color[0]) << 16U) |
               (channel(color[1]) << 8U) | channel(color[2]);
    }

    struct NativeVertexFetchInstruction {
        std::uint32_t opcode{0}, source_register{0}, destination_register{0};
        std::uint32_t fetch_constant_index{0}, prefetch_count{0};
        std::uint32_t destination_swizzle{0}, source_swizzle{0}, format{0};
        std::uint32_t component_signed{0}, number_format{0}, signed_fraction_mode{0};
        std::int32_t exponent_adjust{0}, stride_dwords{0}, offset_dwords{0};
        bool source_relative{false}, destination_relative{false};
        bool index_rounded{false}, mini_fetch{false}, predicated{false};
        bool predicate_condition{false};
    };

    // Decode the three-DWORD VFETCH instruction layout used by Xenos shaders.
    [[nodiscard]] static bool decode_native_vfetch(
        const std::array<std::uint32_t,3>& words,
        NativeVertexFetchInstruction& output) noexcept {
        NativeVertexFetchInstruction v{};
        v.opcode = words[0] & 0x1FU;
        v.source_register = (words[0] >> 5U) & 0x3FU;
        v.source_relative = ((words[0] >> 11U) & 1U) != 0U;
        v.destination_register = (words[0] >> 12U) & 0x3FU;
        v.destination_relative = ((words[0] >> 18U) & 1U) != 0U;
        if (((words[0] >> 19U) & 1U) == 0U) return false;
        v.fetch_constant_index = (((words[0] >> 20U) & 0x1FU) * 3U) +
                                 ((words[0] >> 25U) & 0x3U);
        v.prefetch_count = ((words[0] >> 27U) & 0x7U) + 1U;
        v.source_swizzle = (words[0] >> 30U) & 0x3U;
        v.destination_swizzle = words[1] & 0xFFFU;
        v.component_signed = (words[1] >> 12U) & 1U;
        v.number_format = (words[1] >> 13U) & 1U;
        v.signed_fraction_mode = (words[1] >> 14U) & 1U;
        v.index_rounded = ((words[1] >> 15U) & 1U) != 0U;
        v.format = (words[1] >> 16U) & 0x3FU;
        v.exponent_adjust = static_cast<std::int32_t>(words[1] >> 24U);
        if ((v.exponent_adjust & 0x20) != 0) v.exponent_adjust -= 0x40;
        v.mini_fetch = ((words[1] >> 30U) & 1U) != 0U;
        v.predicated = ((words[1] >> 31U) & 1U) != 0U;
        v.stride_dwords = static_cast<std::int32_t>(words[2] & 0xFFU);
        v.offset_dwords = static_cast<std::int32_t>((words[2] >> 8U) & 0x7FFFFFU);
        if ((v.offset_dwords & 0x400000) != 0) v.offset_dwords -= 0x800000;
        v.predicate_condition = (words[2] >> 31U) != 0U;
        // Opcode zero is VFETCH. Predicated and mini fetches require the
        // preceding shader execution state and are rejected by this stage.
        if (v.opcode != 0U || v.fetch_constant_index >= 96U || v.format == 0U ||
            v.stride_dwords < 0 || v.predicated || v.mini_fetch)
            return false;
        output = v;
        return true;
    }

    [[nodiscard]] static bool decode_native_vertex_element(
        std::uint32_t format, bool is_signed, bool is_normalized,
        std::uint16_t stream, std::uint16_t offset,
        VertexElement& element) noexcept {
        VertexElementFormat decoded{};
        switch (format) {
            case 6U:
                decoded = is_signed ? VertexElementFormat::SNorm8x4
                                    : VertexElementFormat::UNorm8x4;
                break;
            case 25U:
                decoded = is_signed ? VertexElementFormat::SNorm16x2
                                    : VertexElementFormat::UNorm16x2;
                break;
            case 26U:
                decoded = is_signed ? VertexElementFormat::SNorm16x4
                                    : VertexElementFormat::UNorm16x4;
                break;
            case 7U: decoded = is_signed ? VertexElementFormat::SNorm10_10_10_2
                                           : VertexElementFormat::UNorm10_10_10_2; break;
            case 33U: decoded = is_signed ? VertexElementFormat::SInt32x1
                                           : VertexElementFormat::UInt32x1; break;
            case 34U: decoded = is_signed ? VertexElementFormat::SInt32x2
                                           : VertexElementFormat::UInt32x2; break;
            case 35U: decoded = is_signed ? VertexElementFormat::SInt32x4
                                           : VertexElementFormat::UInt32x4; break;
            case 31U: decoded = VertexElementFormat::Float16x2; break;
            case 32U: decoded = VertexElementFormat::Float16x4; break;
            case 36U: decoded = VertexElementFormat::Float32x1; break;
            case 37U: decoded = VertexElementFormat::Float32x2; break;
            case 38U: decoded = VertexElementFormat::Float32x4; break;
            case 57U: decoded = VertexElementFormat::Float32x3; break;
            default: return false;
        }
        // Integer vertex formats are normalized by the shader instruction's
        // NUM_FORMAT bit; raw integer conversion is intentionally not treated
        // as normalized data.
        if (!is_normalized &&
            (format == 6U || format == 25U || format == 26U))
            return false;
        element = VertexElement{stream, offset, decoded};
        return true;
    }

    [[nodiscard]] static bool native_fetch_address(
        std::uint32_t fetch_base, std::uint32_t fetch_size_bytes,
        const NativeVertexFetchInstruction& instruction,
        std::uint32_t vertex_index, std::uint32_t element_size_bytes,
        std::uint32_t& address) noexcept {
        if (instruction.mini_fetch || instruction.stride_dwords < 0 ||
            fetch_size_bytes == 0U || element_size_bytes == 0U) return false;
        const std::int64_t relative =
            static_cast<std::int64_t>(instruction.stride_dwords) * 4 *
                vertex_index +
            static_cast<std::int64_t>(instruction.offset_dwords) * 4;
        const std::int64_t start = static_cast<std::int64_t>(fetch_base) + relative;
        const std::int64_t end = static_cast<std::int64_t>(fetch_base) +
                                 fetch_size_bytes;
        if (start < fetch_base ||
            start + element_size_bytes > end || start > UINT32_MAX)
            return false;
        address = static_cast<std::uint32_t>(start);
        return true;
    }

    [[nodiscard]] static bool native_format_element(
        const NativeVertexFetchInstruction& v, std::uint16_t stream,
        std::uint16_t offset, VertexElement& element) noexcept {
        return decode_native_vertex_element(v.format,
            v.component_signed != 0U, v.number_format == 0U,
            stream, offset, element);
    }

private:
    [[nodiscard]] static constexpr std::uint32_t element_size(
        VertexElementFormat format) noexcept {
        return vertex_element_byte_size(format);
    }

    [[nodiscard]] static bool read_bytes(std::uint64_t address,
        std::span<std::uint8_t> bytes, std::uint32_t endian,
        ReadDword reader, void* context) noexcept {
        if (address > UINT32_MAX || bytes.empty() || bytes.size() > 16U)
            return false;
        std::uint32_t cached_address = 0U;
        std::uint32_t cached_word = 0U;
        bool cache_valid = false;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            const auto current = address + i;
            if (current > UINT32_MAX) return false;
            const auto aligned = static_cast<std::uint32_t>(current & ~3ULL);
            if (!cache_valid || aligned != cached_address) {
                std::uint32_t word = 0U;
                if (!reader(context, aligned, word)) return false;
                if (!apply_xenos_endian(word, endian, cached_word)) return false;
                cached_address = aligned;
                cache_valid = true;
            }
            const auto shift = 24U - static_cast<unsigned>(current & 3ULL) * 8U;
            bytes[i] = static_cast<std::uint8_t>(cached_word >> shift);
        }
        return true;
    }

    [[nodiscard]] static float half_to_float(std::uint16_t h) noexcept {
        return detail::half_to_float(h);
    }

    [[nodiscard]] static bool decode_element(std::uint64_t address,
        VertexElementFormat format, std::uint32_t endian,
        ReadDword reader, void* context, std::array<float,4>& out) noexcept {
        const auto size = element_size(format);
        std::array<std::uint8_t,16> bytes{};
        if (size == 0U || !read_bytes(address,
            std::span<std::uint8_t>(bytes.data(), size), endian, reader, context))
            return false;
        switch (format) {
            case VertexElementFormat::Float32x2:
            case VertexElementFormat::Float32x3:
            case VertexElementFormat::Float32x4: {
                const auto count = size / 4U;
                for (std::size_t i=0;i<count;++i) {
                    const std::uint32_t bits =
                        (static_cast<std::uint32_t>(bytes[i*4]) << 24U) |
                        (static_cast<std::uint32_t>(bytes[i*4+1]) << 16U) |
                        (static_cast<std::uint32_t>(bytes[i*4+2]) << 8U) |
                        bytes[i*4+3];
                    out[i] = std::bit_cast<float>(bits);
                    if (!std::isfinite(out[i])) return false;
                }
                return true;
            }
            case VertexElementFormat::Float16x2:
            case VertexElementFormat::Float16x4: {
                const auto count = size / 2U;
                for (std::size_t i=0;i<count;++i) {
                    const auto h = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(bytes[i*2]) << 8U) |
                        bytes[i*2+1]);
                    out[i] = half_to_float(h);
                    if (!std::isfinite(out[i])) return false;
                }
                return true;
            }
            case VertexElementFormat::UNorm8x4:
                for (std::size_t i=0;i<4U;++i) out[i] = bytes[i] / 255.0F;
                return true;
            case VertexElementFormat::SNorm16x2:
            case VertexElementFormat::UNorm16x2:
            case VertexElementFormat::SNorm16x4:
            case VertexElementFormat::UNorm16x4: {
                const std::size_t count = size / 2U;
                for (std::size_t i=0;i<count;++i) {
                    const auto raw = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(bytes[i*2]) << 8U) |
                        bytes[i*2+1]);
                    if (format == VertexElementFormat::UNorm16x2)
                        out[i] = static_cast<float>(raw) / 65535.0F;
                    else {
                        const auto signed_value = std::bit_cast<std::int16_t>(raw);
                        out[i] = signed_value == (std::numeric_limits<std::int16_t>::min)()
                            ? -1.0F : static_cast<float>(signed_value) / 32767.0F;
                    }
                }
                return true;
            }
            case VertexElementFormat::UInt32x1:
            case VertexElementFormat::UInt32x2:
            case VertexElementFormat::UInt32x4:
            case VertexElementFormat::SInt32x1:
            case VertexElementFormat::SInt32x2:
            case VertexElementFormat::SInt32x4: {
                const std::size_t count = size / 4U;
                for (std::size_t i=0;i<count;++i) {
                    const std::uint32_t raw =
                        (static_cast<std::uint32_t>(bytes[i*4]) << 24U) |
                        (static_cast<std::uint32_t>(bytes[i*4+1]) << 16U) |
                        (static_cast<std::uint32_t>(bytes[i*4+2]) << 8U) |
                        bytes[i*4+3];
                    if (format == VertexElementFormat::SInt32x1 ||
                        format == VertexElementFormat::SInt32x2 ||
                        format == VertexElementFormat::SInt32x4)
                        out[i] = static_cast<float>(std::bit_cast<std::int32_t>(raw));
                    else out[i] = static_cast<float>(raw);
                }
                return true;
            }
            case VertexElementFormat::UNorm10_10_10_2:
            case VertexElementFormat::SNorm10_10_10_2: {
                const std::uint32_t raw =
                    (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                    (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                    (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
                for (std::size_t i=0;i<3U;++i) {
                    const std::uint32_t component = (raw >> (i*10U)) & 0x3FFU;
                    if (format == VertexElementFormat::UNorm10_10_10_2)
                        out[i] = static_cast<float>(component) / 1023.0F;
                    else {
                        const auto signed_component = (component & 0x200U)
                            ? static_cast<std::int32_t>(component | 0xFFFFFC00U)
                            : static_cast<std::int32_t>(component);
                        out[i] = signed_component == -512 ? -1.0F
                            : static_cast<float>(signed_component) / 511.0F;
                    }
                }
                const std::uint32_t alpha = raw >> 30U;
                out[3] = static_cast<float>(alpha) / 3.0F;
                return true;
            }
            case VertexElementFormat::Float32x1: {
                const std::uint32_t bits =
                    (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                    (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                    (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
                out[0] = std::bit_cast<float>(bits);
                return std::isfinite(out[0]);
            }
            case VertexElementFormat::SNorm8x4:
                for (std::size_t i=0;i<4U;++i) {
                    const auto v = std::bit_cast<std::int8_t>(bytes[i]);
                    out[i] = v == -128 ? -1.0F : static_cast<float>(v) / 127.0F;
                }
                return true;
        }
        return false;
    }
};

} // namespace onix360::gpu
