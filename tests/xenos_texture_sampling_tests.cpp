#include "onix360/gpu/xenos_texture.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

namespace {
struct GuestMemory {
    std::uint32_t base{0x1000U};
    std::array<std::uint8_t, 256> bytes{};
    std::size_t read_count{};
};
bool read_dword(void* opaque, std::uint32_t address,
                std::uint32_t& value) noexcept {
    auto& memory = *static_cast<GuestMemory*>(opaque);
    if (address < memory.base || (address & 3U) != 0U ||
        static_cast<std::uint64_t>(address - memory.base) + 4U >
            memory.bytes.size()) return false;
    ++memory.read_count;
    const auto offset = address - memory.base;
    value = (static_cast<std::uint32_t>(memory.bytes[offset]) << 24U) |
            (static_cast<std::uint32_t>(memory.bytes[offset + 1U]) << 16U) |
            (static_cast<std::uint32_t>(memory.bytes[offset + 2U]) << 8U) |
            memory.bytes[offset + 3U];
    return true;
}
void put(GuestMemory& memory, std::uint32_t address,
         std::initializer_list<std::uint8_t> bytes) {
    const auto offset = address - memory.base;
    std::size_t i = 0;
    for (const auto byte : bytes) memory.bytes[offset + i++] = byte;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.002F; }
}

int main() {
    using Texture = onix360::gpu::XenosTexture;
    GuestMemory memory;
    int failures = 0;
    const auto check = [&](bool condition, const char* label) {
        if (!condition) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

    put(memory, 0x1000U, {255,0,0,255, 0,255,0,255});
    Texture texture;
    check(texture.configure_linear(Texture::Format::RGBA8, 0x1000U,
        2U, 1U, 8U, 1U, read_dword, &memory),
        "configures a bounded linear RGBA8 texture");
    check(texture.guest_storage_bytes() == 8U,
        "reports linear RGBA8 guest footprint from its pitched row");
    Texture::Sampler sampler;
    sampler.min_filter = sampler.mag_filter = Texture::Filter::Nearest;
    std::array<float,4> color{};
    const auto rgba_reads_before=memory.read_count;
    check(texture.sample(0.25F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F) &&
        near(color[2],0.0F) && near(color[3],1.0F),
        "nearest sampling reads the first RGBA8 texel");
    check(memory.read_count-rgba_reads_before==1U,
        "RGBA8 texel fetch reads its aligned guest DWORD once");
    check(texture.sample(0.75F,0.5F,0.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],1.0F),
        "nearest sampling reads the second RGBA8 texel");

    sampler.min_filter = sampler.mag_filter = Texture::Filter::Linear;
    const auto bilinear_reads_before=memory.read_count;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],0.5F) && near(color[1],0.5F),
        "linear filtering interpolates neighboring texels");
    check(memory.read_count-bilinear_reads_before==2U,
        "bilinear filtering reuses identical top and bottom row texels");
    const auto exact_texel_reads_before=memory.read_count;
    check(texture.sample(0.25F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F),
        "linear filtering at a texel center returns that texel");
    check(memory.read_count-exact_texel_reads_before==1U,
        "linear filtering at a texel center reads only one texel");

    // LOD bias changes the effective LOD and therefore the min/mag choice.
    const std::array<Texture::Level,2> biased_lod_levels{{
        {0x1000U,2U,1U,8U},{0x1020U,1U,1U,4U}
    }};
    check(texture.configure(Texture::Format::RGBA8,biased_lod_levels,
        read_dword,&memory), "configures explicit mip levels for biased LOD");
    check(texture.guest_storage_bytes() == 12U,
        "sums explicit mip-level guest footprints without adding host allocations");
    sampler.mag_filter=Texture::Filter::Nearest;
    sampler.min_filter=Texture::Filter::Linear;
    sampler.min_lod=0.0F; sampler.max_lod=16.0F; sampler.lod_bias=-1.0F;
    put(memory, 0x1020U, {0,0,255,255});
    check(texture.sample(0.5F,0.5F,1.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],1.0F),
        "negative LOD bias selects magnification filter at effective LOD zero");
    sampler.lod_bias=0.0F;
    check(texture.sample(0.5F,0.5F,0.5F,sampler,color) &&
        near(color[0],0.25F) && near(color[1],0.25F) &&
        near(color[2],0.5F),
        "positive fractional LOD uses minification filtering and blends mip levels");

    put(memory, 0x1020U, {0,0,255,255});
    check(texture.configure_linear(Texture::Format::BGRA8,0x1020U,
        1U,1U,4U,1U,read_dword,&memory) &&
        texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F) && near(color[2],0.0F),
        "BGRA8 channels are reordered to RGBA");

    // An unaligned four-byte texel spans two guest DWORDs. The byte reader
    // must fetch each aligned word once and preserve big-endian byte order.
    put(memory, 0x1010U, {0xAA, 0x11, 0x22, 0x33, 0x44, 0xBB, 0xCC, 0xDD});
    check(texture.configure_linear(Texture::Format::RGBA8,0x1011U,
        1U,1U,4U,1U,read_dword,&memory),
        "configures an unaligned RGBA8 texel spanning two guest DWORDs");
    const auto unaligned_reads_before=memory.read_count;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],0x11U/255.0F) && near(color[1],0x22U/255.0F) &&
        near(color[2],0x33U/255.0F) && near(color[3],0x44U/255.0F),
        "unaligned texel read preserves channel order across DWORD boundary");
    check(memory.read_count-unaligned_reads_before==2U,
        "unaligned texel fetch reads exactly two aligned guest DWORDs");

    // Four unaligned RGBA8 taps overlap aligned guest DWORD boundaries.
    // Each callback word must be fetched once across all four bilinear reads.
    put(memory,0x1040U,{
        0xAA, 255,0,0,255, 0,255,0,255,
        0,0,255,255, 255,255,255,255, 0xBB
    });
    check(texture.configure_linear(Texture::Format::RGBA8,0x1041U,
        2U,2U,8U,1U,read_dword,&memory),
        "configures an unaligned 2x2 RGBA8 texture for bilinear sampling");
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Linear;
    const auto unaligned_bilinear_reads=memory.read_count;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],0.5F) && near(color[1],0.5F) &&
        near(color[2],0.5F) && near(color[3],1.0F),
        "unaligned RGBA8 bilinear taps preserve channel order across DWORD boundaries");
    check(memory.read_count-unaligned_bilinear_reads==5U,
        "unaligned RGBA8 bilinear taps reuse each overlapping guest DWORD once");

    put(memory, 0x1030U, {128,64});
    check(texture.configure_linear(Texture::Format::RG8,0x1030U,
        1U,1U,2U,1U,read_dword,&memory) &&
        texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],128.0F/255.0F) && near(color[1],64.0F/255.0F) &&
        near(color[2],0.0F) && near(color[3],1.0F),
        "RG8 sampling supplies zero blue and opaque alpha");

    // One DXT1 block: red endpoint, green endpoint, first two selectors 0 and 1.
    put(memory,0x1090U,{0x00,0xF8,0xE0,0x07,0x04,0x00,0x00,0x00});
    check(texture.configure_linear(Texture::Format::DXT1,0x1090U,
        4U,4U,8U,1U,read_dword,&memory),
        "configures a linear DXT1 block-compressed texture");
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Nearest;
    const auto dxt1_reads_before=memory.read_count;
    check(texture.sample(0.125F,0.125F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F) && near(color[3],1.0F),
        "DXT1 selector zero decodes the red endpoint");
    check(memory.read_count-dxt1_reads_before==2U,
        "DXT1 block fetch reads two aligned guest DWORDs instead of eight byte callbacks");
    check(texture.sample(0.375F,0.125F,0.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],1.0F) && near(color[3],1.0F),
        "DXT1 selector one decodes the green endpoint");

    sampler.min_filter=sampler.mag_filter=Texture::Filter::Linear;
    const auto dxt1_bilinear_reads_before=memory.read_count;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color),
        "bilinear DXT1 sampling succeeds when all taps share one block");
    check(memory.read_count-dxt1_bilinear_reads_before==2U,
        "bilinear DXT1 sampling reuses the two DWORDs of its shared block");
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Nearest;

    // A 4x4 DXT1 level occupies one 8-byte block, not four pixel rows.
    check(texture.configure_linear(Texture::Format::DXT1,0xFFFFFFF8U,
        4U,4U,8U,1U,read_dword,&memory),
        "accepts a DXT1 block ending exactly at the 32-bit address limit");

    // DXT3 explicit alpha: pixel 0 is fully opaque, pixel 1 is 8/15 alpha.
    put(memory,0x10B0U,{0x8F,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                        0x00,0xF8,0xE0,0x07,0x04,0x00,0x00,0x00});
    check(texture.configure_linear(Texture::Format::DXT3,0x10B0U,
        4U,4U,16U,1U,read_dword,&memory),
        "configures a linear DXT3 block-compressed texture");
    check(texture.sample(0.125F,0.125F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[3],1.0F),
        "DXT3 decodes the colour block and opaque alpha nibble");
    check(texture.sample(0.375F,0.125F,0.0F,sampler,color) &&
        near(color[1],1.0F) && near(color[3],8.0F/15.0F),
        "DXT3 expands explicit four-bit alpha per texel");

    sampler.min_filter=sampler.mag_filter=Texture::Filter::Linear;
    const auto dxt3_bilinear_reads_before=memory.read_count;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color),
        "bilinear DXT3 sampling succeeds when all taps share one block");
    check(memory.read_count-dxt3_bilinear_reads_before==4U,
        "bilinear DXT3 sampling reuses the four DWORDs of its shared block");
    check(color[3]>=0.0F && color[3]<=1.0F,
        "bilinear DXT3 filtering keeps interpolated explicit alpha normalized");
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Nearest;

    // DXT5 alpha endpoints 255/0; selectors 0 and 1 address both endpoints.
    put(memory,0x10C0U,{0xFF,0x00,0x08,0x00,0x00,0x00,0x00,0x00,
                        0x00,0xF8,0xE0,0x07,0x04,0x00,0x00,0x00});
    check(texture.configure_linear(Texture::Format::DXT5,0x10C0U,
        4U,4U,16U,1U,read_dword,&memory),
        "configures a linear DXT5 block-compressed texture");
    check(texture.sample(0.125F,0.125F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[3],1.0F),
        "DXT5 decodes the first alpha endpoint");
    check(texture.sample(0.375F,0.125F,0.0F,sampler,color) &&
        near(color[1],1.0F) && near(color[3],0.0F),
        "DXT5 decodes the second alpha endpoint from three-bit indices");

    // A later sample must observe guest writes: the DWORD/decode caches are
    // deliberately scoped to one sample_level call, never to the texture.
    put(memory,0x10C8U,{0x1F,0x00,0xE0,0x07,0x04,0x00,0x00,0x00});
    const auto dxt5_after_write_reads=memory.read_count;
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Nearest;
    check(texture.sample(0.125F,0.125F,0.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],0.0F) &&
        near(color[2],1.0F) && near(color[3],1.0F),
        "a new DXT5 sample observes updated guest block colour data");
    check(memory.read_count-dxt5_after_write_reads==4U,
        "a new DXT5 sample reloads the four DWORDs after guest memory changes");
    put(memory,0x10C8U,{0x00,0xF8,0xE0,0x07,0x04,0x00,0x00,0x00});

    sampler.min_filter=sampler.mag_filter=Texture::Filter::Linear;
    const auto dxt5_bilinear_reads_before=memory.read_count;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color),
        "bilinear DXT5 sampling succeeds when all taps share one block");
    check(memory.read_count-dxt5_bilinear_reads_before==4U,
        "bilinear DXT5 sampling reuses the four DWORDs of its shared block");
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Linear;
    check(texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F) && near(color[3],1.0F),
        "bilinear DXT5 filtering preserves the decoded colour and alpha palettes");
    sampler.min_filter=sampler.mag_filter=Texture::Filter::Nearest;

    // Xenos tiled BC blocks use the 2D bank/pipe address mapping,
    // with coordinates and pitch expressed in 4x4 compression blocks.
    std::uint64_t bc1_tiled_offset=0U,bc3_tiled_offset=0U;
    check(Texture::xenos_tiled_offset_2d(8U,0U,32U,8U,bc1_tiled_offset) &&
        bc1_tiled_offset==64U,
        "DXT1 tiled block address uses 8-byte block bank/pipe interleave");
    check(Texture::xenos_tiled_offset_2d(8U,0U,32U,16U,bc3_tiled_offset) &&
        bc3_tiled_offset==64U,
        "DXT3/DXT5 tiled block address scales layout by 16 bytes");

    // Block zero is at byte 0; block eight (pixel x=32) is at byte 64.
    put(memory,0x1000U,{0x00,0xF8,0xE0,0x07,0x00,0x00,0x00,0x00});
    put(memory,0x1040U,{0xE0,0x07,0x00,0xF8,0x00,0x00,0x00,0x00});
    check(texture.configure_xenos_tiled_compressed(Texture::Format::DXT1,
        0x1000U,36U,4U,32U,read_dword,&memory) &&
        texture.guest_storage_bytes() == 8192U &&
        texture.sample(0.5F/36.0F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F) &&
        texture.sample(32.5F/36.0F,0.5F,0.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],1.0F),
        "DXT1 sampling follows native Xenos tiled block addresses");
    check(!texture.configure_xenos_tiled_compressed(Texture::Format::DXT1,
        0x1000U,36U,4U,31U,read_dword,&memory),
        "compressed tiled layout rejects non-32-block-aligned pitch");

    // DXT3 and DXT5 use the same tiled block address, with 16-byte blocks.
    put(memory,0x1000U,{0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                        0x00,0xF8,0xE0,0x07,0x00,0x00,0x00,0x00});
    put(memory,0x1040U,{0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                        0xE0,0x07,0x00,0xF8,0x00,0x00,0x00,0x00});
    check(texture.configure_xenos_tiled_compressed(Texture::Format::DXT3,
        0x1000U,36U,4U,32U,read_dword,&memory) &&
        texture.sample(0.5F/36.0F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[3],1.0F) &&
        texture.sample(32.5F/36.0F,0.5F,0.0F,sampler,color) &&
        near(color[1],1.0F) && near(color[3],1.0F),
        "DXT3 sampling follows native Xenos tiled block addresses");

    put(memory,0x1000U,{0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
                        0x00,0xF8,0xE0,0x07,0x00,0x00,0x00,0x00});
    put(memory,0x1040U,{0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
                        0xE0,0x07,0x00,0xF8,0x00,0x00,0x00,0x00});
    check(texture.configure_xenos_tiled_compressed(Texture::Format::DXT5,
        0x1000U,36U,4U,32U,read_dword,&memory) &&
        texture.sample(0.5F/36.0F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[3],1.0F) &&
        texture.sample(32.5F/36.0F,0.5F,0.0F,sampler,color) &&
        near(color[1],1.0F) && near(color[3],1.0F),
        "DXT5 sampling follows native Xenos tiled block addresses");

    put(memory, 0x1040U, {0x3C,0x00,0x38,0x00,0x00,0x00,0x3C,0x00});
    check(texture.configure_linear(Texture::Format::RGBA16F,0x1040U,
        1U,1U,8U,1U,read_dword,&memory) &&
        texture.sample(0.5F,0.5F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.5F) &&
        near(color[2],0.0F) && near(color[3],1.0F),
        "RGBA16F sampling converts IEEE binary16 channels");

    put(memory, 0x1060U, {255,0,0,255, 0,255,0,255,
                          0,0,255,255, 255,255,255,255});
    check(texture.configure_morton(Texture::Format::RGBA8,0x1060U,
        2U,2U,read_dword,&memory) &&
        texture.sample(0.25F,0.25F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F) &&
        texture.sample(0.75F,0.25F,0.0F,sampler,color) &&
        near(color[1],1.0F) &&
        texture.sample(0.25F,0.75F,0.0F,sampler,color) &&
        near(color[2],1.0F),
        "Morton layout fetches texels in interleaved coordinate order");

    std::uint64_t offset = 0;
    // Native Xenos macro-tiled addressing is not Morton ordering.
    check(Texture::xenos_tiled_offset_2d(0U,0U,32U,4U,offset) && offset==0U,
        "Xenos tiled origin maps to byte zero");
    check(Texture::xenos_tiled_offset_2d(1U,0U,32U,4U,offset) && offset==4U,
        "Xenos tiled adjacent X texel maps to the next DWORD");
    check(Texture::xenos_tiled_offset_2d(0U,1U,32U,4U,offset) && offset==16U,
        "Xenos tiled Y least significant bit occupies address bit four");
    check(Texture::xenos_tiled_offset_2d(0U,16U,32U,4U,offset) && offset==2048U,
        "Xenos tiled bank bit selects the second 2-KiB bank");
    check(!Texture::xenos_tiled_offset_2d(0U,0U,31U,4U,offset),
        "Xenos tiled address rejects a non-aligned pitch");
    check(!Texture::xenos_tiled_offset_2d(0U,0U,32U,3U,offset),
        "Xenos tiled address rejects non-power-of-two texel sizes");

    put(memory,0x1080U,{255,0,0,255,0,255,0,255});
    put(memory,0x1090U,{0,0,255,255,255,255,255,255});
    check(texture.configure_xenos_tiled(Texture::Format::RGBA8,0x1080U,
        2U,2U,32U,read_dword,&memory) &&
        texture.guest_storage_bytes() == 4096U &&
        texture.sample(0.25F,0.25F,0.0F,sampler,color) &&
        near(color[0],1.0F)&&near(color[1],0.0F)&&
        texture.sample(0.75F,0.25F,0.0F,sampler,color)&&
        near(color[1],1.0F)&&
        texture.sample(0.25F,0.75F,0.0F,sampler,color)&&
        near(color[2],1.0F),
        "native Xenos tiled texture samples bank/pipe layout");

    check(Texture::morton_offset(1U,1U,2U,2U,4U,offset) && offset == 12U,
        "Morton helper computes the expected final texel offset");
    check(!Texture::morton_offset(2U,0U,2U,2U,4U,offset),
        "Morton helper rejects out-of-range coordinates");
    check(!texture.configure_linear(Texture::Format::RGBA8,0x1000U,
        0U,1U,4U,1U,read_dword,&memory),
        "rejects zero-width texture configuration");
    check(!texture.configure_linear(Texture::Format::RGBA8,0xFFFFFFFCU,
        2U,2U,8U,1U,read_dword,&memory),
        "rejects guest address overflow");

    // Address modes are part of the sampler contract and must wrap,
    // reflect, or clamp normalized coordinates deterministically.
    sampler.min_filter = sampler.mag_filter = Texture::Filter::Nearest;
    sampler.u = Texture::Address::Repeat;
    check(texture.sample(1.25F,0.25F,0.0F,sampler,color) &&
        near(color[0],1.0F) && near(color[1],0.0F),
        "repeat addressing wraps coordinates into the texture");
    sampler.u = Texture::Address::Mirror;
    check(texture.sample(1.25F,0.25F,0.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],1.0F),
        "mirror addressing reflects coordinates beyond the edge");
    sampler.u = Texture::Address::Clamp;
    check(texture.sample(1.25F,0.25F,0.0F,sampler,color) &&
        near(color[0],0.0F) && near(color[1],1.0F),
        "clamp addressing selects the edge texel");
    check(!texture.sample(std::numeric_limits<float>::quiet_NaN(),0.5F,
        0.0F,sampler,color),
        "rejects non-finite texture coordinates");
    auto invalid_sampler = sampler;
    invalid_sampler.min_lod = 2.0F;
    invalid_sampler.max_lod = 1.0F;
    check(!texture.sample(0.5F,0.5F,0.0F,invalid_sampler,color),
        "rejects an inverted sampler LOD range");

    if (failures != 0) return 1;
    std::cout << "Xenos texture sampling tests passed\n";
    return 0;
}
