#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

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
};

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
};

struct ClipVertex {
    float x{}, y{}, z{}, w{1.0F};
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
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
            if (s.stride == 0U || bytes == 0U || s.endian > 3U ||
                static_cast<std::uint32_t>(e.offset) + bytes > s.stride)
                return false;
        }
        if (layout.position_element >= layout.element_count) return false;
        return true;
    }

    [[nodiscard]] static bool fetch(const Layout& layout, std::uint32_t index,
                                    ReadDword reader, void* context,
                                    GuestVertex& output) noexcept {
        if (!valid(layout) || reader == nullptr) return false;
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
        }
        if (!vertex.has_position) return false;
        output = vertex;
        return true;
    }

    [[nodiscard]] static bool transform(const Layout& layout,
                                        const GuestVertex& input,
                                        ClipVertex& output) noexcept {
        if (!valid(layout) || !input.has_position) return false;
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
        if (!std::isfinite(result.x) || !std::isfinite(result.y) ||
            !std::isfinite(result.z) || !std::isfinite(result.w) ||
            std::fabs(result.w) < 1.0e-8F)
            return false;
        output = result;
        return true;
    }

    [[nodiscard]] static bool to_screen(const Layout& layout,
                                        const ClipVertex& input,
                                        std::array<float, 3>& output) noexcept {
        if (!valid(layout) || input.w <= 0.0F || !std::isfinite(input.w))
            return false;
        const float inv_w = 1.0F / input.w;
        const float nx = input.x * inv_w;
        const float ny = input.y * inv_w;
        const float nz = input.z * inv_w;
        if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz))
            return false;
        output = {
            static_cast<float>(layout.viewport_x) + (nx * 0.5F + 0.5F) * layout.viewport_width,
            static_cast<float>(layout.viewport_y) + (1.0F - (ny * 0.5F + 0.5F)) * layout.viewport_height,
            layout.depth_min + (nz * 0.5F + 0.5F) *
                (layout.depth_max - layout.depth_min)};
        return true;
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

private:
    [[nodiscard]] static constexpr std::uint32_t element_size(
        VertexElementFormat format) noexcept {
        switch (format) {
            case VertexElementFormat::Float32x2: return 8U;
            case VertexElementFormat::Float32x3: return 12U;
            case VertexElementFormat::Float32x4: return 16U;
            case VertexElementFormat::Float16x2: return 4U;
            case VertexElementFormat::Float16x4: return 8U;
            case VertexElementFormat::UNorm8x4: return 4U;
            case VertexElementFormat::SNorm16x2: return 4U;
        }
        return 0U;
    }

    [[nodiscard]] static bool read_bytes(std::uint64_t address,
        std::span<std::uint8_t> bytes, std::uint32_t endian,
        ReadDword reader, void* context) noexcept {
        if (address > UINT32_MAX || bytes.empty() || bytes.size() > 16U)
            return false;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            const auto current = address + i;
            if (current > UINT32_MAX) return false;
            std::uint32_t word = 0;
            const auto aligned = static_cast<std::uint32_t>(current & ~3ULL);
            if (!reader(context, aligned, word)) return false;
            switch (endian) {
                case 0U: break;
                case 1U:
                    word = ((word & 0x00FF00FFU) << 8U) |
                           ((word & 0xFF00FF00U) >> 8U);
                    break;
                case 2U:
                    word = ((word & 0x000000FFU) << 24U) |
                           ((word & 0x0000FF00U) << 8U) |
                           ((word & 0x00FF0000U) >> 8U) |
                           ((word & 0xFF000000U) >> 24U);
                    break;
                case 3U: word = (word << 16U) | (word >> 16U); break;
                default: return false;
            }
            const auto shift = 24U - static_cast<unsigned>(current & 3ULL) * 8U;
            bytes[i] = static_cast<std::uint8_t>(word >> shift);
        }
        return true;
    }

    [[nodiscard]] static float half_to_float(std::uint16_t h) noexcept {
        const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000U) << 16U;
        std::uint32_t exponent = (h >> 10U) & 0x1FU;
        std::uint32_t mantissa = h & 0x03FFU;
        std::uint32_t bits = 0;
        if (exponent == 0U) {
            if (mantissa == 0U) bits = sign;
            else {
                int shift = 0;
                while ((mantissa & 0x0400U) == 0U) { mantissa <<= 1U; ++shift; }
                mantissa &= 0x03FFU;
                bits = sign | (static_cast<std::uint32_t>(127 - 15 - shift) << 23U) |
                       (mantissa << 13U);
            }
        } else if (exponent == 31U) {
            bits = sign | 0x7F800000U | (mantissa << 13U);
        } else {
            bits = sign | ((exponent + 112U) << 23U) | (mantissa << 13U);
        }
        return std::bit_cast<float>(bits);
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
                for (std::size_t i=0;i<2U;++i) {
                    const auto raw = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(bytes[i*2]) << 8U) |
                        bytes[i*2+1]);
                    const auto signed_value = std::bit_cast<std::int16_t>(raw);
                    out[i] = signed_value == (std::numeric_limits<std::int16_t>::min)()
                        ? -1.0F : static_cast<float>(signed_value) / 32767.0F;
                }
                return true;
        }
        return false;
    }
};

} // namespace onix360::gpu
