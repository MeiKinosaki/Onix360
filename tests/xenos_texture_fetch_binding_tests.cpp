#include "onix360/gpu/xenos_command_processor.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>

using namespace onix360::gpu;

namespace {
struct GuestMemory {
    std::array<std::uint32_t, 16384> words{};
    static bool read(void* opaque, std::uint32_t address,
                     std::uint32_t& value) noexcept {
        auto* self = static_cast<GuestMemory*>(opaque);
        if (self == nullptr || address < 0x1000U ||
            (address & 3U) != 0U) return false;
        const auto index = (address - 0x1000U) / 4U;
        if (index >= self->words.size()) return false;
        value = self->words[index];
        return true;
    }
};
bool near(float a, float b) { return std::fabs(a-b) < 0.0001F; }
}

int main() {
    GuestMemory memory{};
    // Four distinct RGBA texels, in guest big-endian DWORD order.
    memory.words[0] = 0xFF0000FFU;
    memory.words[1] = 0x00FF00FFU;
    memory.words[64] = 0x0000FFFFU;
    memory.words[65] = 0xFFFFFFFFU;

    XenosCommandProcessor gpu;
    constexpr std::uint32_t fetch_constant = 3U;
    constexpr std::uint16_t base =
        static_cast<std::uint16_t>(0x4800U + fetch_constant * 6U);
    // Type=2, pitch_blocks=0, linear layout.
    if (!gpu.write_register(base, 2U | (2U << 22U)) ||
        !gpu.write_register(base+1U, (6U) | (1U << 12U)) ||
        !gpu.write_register(base+2U, 1U | (1U << 13U)) ||
        !gpu.write_register(base+3U, 0U) ||
        !gpu.write_register(base+4U, 0U) ||
        !gpu.write_register(base+5U, 1U << 9U)) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Native TextureFetch opcode=1, fetch-constant index=3, 2D dimension=1.
    const std::array<std::uint32_t,3> native_fetch{
        1U | (fetch_constant << 20U),
        (1U << 12U) | (1U << 14U), 1U << 14U};
    if (!gpu.load_native_fetch_program(native_fetch)) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    XenosTexture::Sampler sampler{};
    sampler.min_filter = XenosTexture::Filter::Nearest;
    sampler.mag_filter = XenosTexture::Filter::Nearest;
    if (!gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory)) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    std::array<float,4> sampled{};
    if (!gpu.sample_bound_texture(2U, 0.25F, 0.25F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],0.0F) ||
        !near(sampled[2],0.0F) || !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    if (!gpu.sample_bound_texture(2U, 0.75F, 0.75F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],1.0F) ||
        !near(sampled[2],1.0F) || !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    // Native fetch instruction requested linear min/mag filtering even
    // though the fallback sampler passed by the caller was nearest.
    if (!gpu.sample_bound_texture(2U, 0.5F, 0.5F, 0.0F, sampled) ||
        !near(sampled[0],0.5F) || !near(sampled[1],0.5F) ||
        !near(sampled[2],0.5F) || !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // A 32-texel pitch for RGBA8 is only 128 bytes and violates the
    // Xenos 256-byte linear-row requirement. Reject it and preserve binding.
    if (!gpu.write_register(base, 2U | (1U << 22U)) ||
        gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.25F, 0.25F, 0.0F, sampled))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    if (!gpu.write_register(base, 2U | (2U << 22U))) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Endian mode 2 reverses each fetched DWORD before texel lane decoding.
    if (!gpu.write_register(base+1U, 6U | (2U << 6U) | (1U << 12U)))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    memory.words[0] = 0x11223344U;
    if (!gpu.bind_native_texture_fetch(0U, 3U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(3U, 0.25F, 0.25F, 0.0F, sampled) ||
        !near(sampled[0],0x44/255.0F) ||
        !near(sampled[1],0x33/255.0F) ||
        !near(sampled[2],0x22/255.0F) ||
        !near(sampled[3],0x11/255.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Separate mip allocation: base image is page 1, mip chain page 2.
    // Use a 4x4 base image so two mip levels expose the exact subresource
    // stride: a 2x2 RGBA8 level occupies 256-byte rows x 32 padded rows
    // (8192 bytes), with no additional 4-KB rounding between levels.
    // Restore endian mode 0 rather than inheriting the previous test's mode 2.
    memory.words[1024] = 0x336699FFU; // mip 1 at 0x2000
    memory.words[3072] = 0xAABBCCFFU; // mip 2 at 0x4000 (8192-byte offset)
    if (!gpu.write_register(base+1U, 6U | (1U << 12U)) ||
        !gpu.write_register(base+2U, 3U | (3U << 13U)) ||
        !gpu.write_register(base+4U, 2U << 6U) ||
        !gpu.write_register(base+5U, (2U << 12U) | (1U << 9U)) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.25F, 0.25F, 1.0F, sampled) ||
        !near(sampled[0],0x33/255.0F) ||
        !near(sampled[1],0x66/255.0F) ||
        !near(sampled[2],0x99/255.0F) ||
        !near(sampled[3],1.0F) ||
        !gpu.sample_bound_texture(2U, 0.5F, 0.5F, 2.0F, sampled) ||
        !near(sampled[0],0xAA/255.0F) ||
        !near(sampled[1],0xBB/255.0F) ||
        !near(sampled[2],0xCC/255.0F) ||
        !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    // NPOT base dimensions (6x4): sampling levels must be 3x2 then
    // 1x1, while the separately allocated mip storage retains the padded
    // 32x32 block footprint. The selected center texel in mip 1 is (1,1).
    memory.words[1089] = 0x123456FFU; // 0x2000 + 1*256 + 1*4
    memory.words[3072] = 0xABCDEFffU; // second padded mip at 0x4000
    if (!gpu.write_register(base+1U, 6U | (1U << 12U)) ||
        !gpu.write_register(base+2U, 5U | (3U << 13U)) ||
        !gpu.write_register(base+4U, 2U << 6U) ||
        !gpu.write_register(base+5U, (2U << 12U) | (1U << 9U)) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.5F, 0.75F, 1.0F, sampled) ||
        !near(sampled[0],0x12/255.0F) ||
        !near(sampled[1],0x34/255.0F) ||
        !near(sampled[2],0x56/255.0F) ||
        !near(sampled[3],1.0F) ||
        !gpu.sample_bound_texture(2U, 0.5F, 0.5F, 2.0F, sampled) ||
        !near(sampled[0],0xAB/255.0F) ||
        !near(sampled[1],0xCD/255.0F) ||
        !near(sampled[2],0xEF/255.0F) ||
        !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // A nonzero mip address equal to the base address uses an aliased
    // Xenos allocation mode that this separate-allocation path does not
    // implement. Reject it and preserve the previously valid texture binding.
    if (!gpu.write_register(base+4U, 2U << 6U) ||
        !gpu.write_register(base+5U, (1U << 12U) | (1U << 9U)) ||
        gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.5F, 0.75F, 1.0F, sampled) ||
        !near(sampled[0],0x12/255.0F) ||
        !near(sampled[1],0x34/255.0F) ||
        !near(sampled[2],0x56/255.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Restore a single-level descriptor before malformed-layout checks.
    if (!gpu.write_register(base+2U, 1U | (1U << 13U)) ||
        !gpu.write_register(base+4U, 0U) ||
        !gpu.write_register(base+5U, 1U << 9U) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory)) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Native linear BC1/DXT1 fetch constant: format 18, 4x4 texture.
    // One 8-byte block contains red/green RGB565 endpoints and selectors 0/1.
    memory.words[0] = 0x00F8E007U;
    memory.words[1] = 0x04000000U;
    const auto fail_bc1 = [](const char* stage) {
        std::cerr << "BC1 linear fetch failed: " << stage << '\n';
        return EXIT_FAILURE;
    };
    // BC1 stores 8 bytes per 4x4 block: four 32-texel pitch blocks
    // are required to satisfy the 256-byte linear-row alignment.
    if (!gpu.write_register(base, 2U | (4U << 22U)) ||
        !gpu.write_register(base+1U, 18U | (1U << 12U)) ||
        !gpu.write_register(base+2U, 3U | (3U << 13U)) ||
        !gpu.write_register(base+3U, 0U) ||
        !gpu.write_register(base+4U, 0U) ||
        !gpu.write_register(base+5U, 1U << 9U))
        return fail_bc1("descriptor registers");
    if (!gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory))
        return fail_bc1("texture binding");
    if (!gpu.sample_bound_texture(2U, 0.125F, 0.125F, 0.0F, sampled))
        return fail_bc1("sample first texel");
    if (!near(sampled[0],1.0F) || !near(sampled[1],0.0F) ||
        !near(sampled[3],1.0F))
        return fail_bc1("first texel expected opaque red");
    if (!gpu.sample_bound_texture(2U, 0.375F, 0.125F, 0.0F, sampled))
        return fail_bc1("sample second texel");
    if (!near(sampled[0],0.0F) || !near(sampled[1],1.0F) ||
        !near(sampled[3],1.0F))
        return fail_bc1("second texel expected opaque green");

    // Native linear BC3/DXT3 fetch constant: format 19, 4x4 texture,
    // 256-byte row pitch. The 16-byte block contains opaque alpha and
    // red/green RGB565 endpoints with selectors 0 and 1.
    memory.words[0] = 0xFFFFFFFFU;
    memory.words[1] = 0xFFFFFFFFU;
    memory.words[2] = 0x00F8E007U;
    memory.words[3] = 0x04000000U;
    if (!gpu.write_register(base, 2U | (2U << 22U)) ||
        !gpu.write_register(base+1U, 19U | (1U << 12U)) ||
        !gpu.write_register(base+2U, 3U | (3U << 13U)) ||
        !gpu.write_register(base+3U, 0U) ||
        !gpu.write_register(base+4U, 0U) ||
        !gpu.write_register(base+5U, 1U << 9U) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.125F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],0.0F) ||
        !near(sampled[3],1.0F) ||
        !gpu.sample_bound_texture(2U, 0.375F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],0.0F) || !near(sampled[1],1.0F) ||
        !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Native linear BC3/DXT5 fetch constant: verify the alpha endpoint
    // indices are preserved through descriptor binding and shader sampling.
    memory.words[0] = 0xFF000800U;
    memory.words[1] = 0x00000000U;
    memory.words[2] = 0x00F8E007U;
    memory.words[3] = 0x04000000U;
    if (!gpu.write_register(base+1U, 20U | (1U << 12U)) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.125F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[3],1.0F) ||
        !gpu.sample_bound_texture(2U, 0.375F, 0.125F, 0.0F, sampled) ||
        !near(sampled[1],1.0F) || !near(sampled[3],0.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Native tiled BC1/BC2/BC3 descriptors use fetch pitch in 32-texel
    // units. Convert it to 32 compressed blocks (4 descriptor pitch units)
    // before configuring the Xenos macro-tile layout.
    memory.words[0] = 0x00F8E007U;
    memory.words[1] = 0x00000000U;
    memory.words[16] = 0x00F8E007U; // DXT1 tile block x=8: +64 bytes
    memory.words[17] = 0x00000004U;
    if (!gpu.write_register(base, 2U | (4U << 22U) | (1U << 31U)) ||
        !gpu.write_register(base+1U, 18U | (1U << 12U)) ||
        !gpu.write_register(base+2U, 127U | (3U << 13U)) ||
        !gpu.write_register(base+3U, 0U) ||
        !gpu.write_register(base+4U, 0U) ||
        !gpu.write_register(base+5U, 1U << 9U) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.00390625F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],0.0F) ||
        !gpu.sample_bound_texture(2U, 0.25390625F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],0.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // BC2 and BC3 use 16-byte blocks; the same tiled block coordinate
    // therefore resolves to +64 bytes for block x=8.
    memory.words[0] = 0xFFFFFFFFU;
    memory.words[1] = 0xFFFFFFFFU;
    memory.words[2] = 0x00F8E007U;
    memory.words[3] = 0x00000000U;
    memory.words[16] = 0xFFFFFFFFU;
    memory.words[17] = 0xFFFFFFFFU;
    memory.words[18] = 0x00F8E007U;
    memory.words[19] = 0x00000000U;
    if (!gpu.write_register(base, 2U | (4U << 22U) | (1U << 31U)) ||
        !gpu.write_register(base+1U, 19U | (1U << 12U)) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.25390625F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],0.0F) ||
        !near(sampled[3],1.0F) ||
        !gpu.write_register(base+1U, 20U | (1U << 12U)) ||
        !gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory) ||
        !gpu.sample_bound_texture(2U, 0.25390625F, 0.125F, 0.0F, sampled) ||
        !near(sampled[0],1.0F) || !near(sampled[1],0.0F) ||
        !near(sampled[3],1.0F))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Tiled BC mip chains remain unsupported and must fail closed.
    if (!gpu.write_register(base+4U, 1U << 6U) ||
        gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    if (!gpu.write_register(base+4U, 0U)) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Unsupported tiled descriptors with an insufficient block pitch are
    // rejected without corrupting the previously configured texture binding.
    if (!gpu.write_register(base, 2U | (2U << 22U) | (1U << 31U)) ||
        gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    // Unsupported tiled descriptors must be rejected without corrupting the
    // already configured binding in another shader slot.
    if (!gpu.write_register(base, 2U | (1U << 22U) | (1U << 31U)) ||
        gpu.bind_native_texture_fetch(0U, 2U, sampler,
            &GuestMemory::read, &memory)) do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);
    if (!gpu.sample_bound_texture(2U, 0.25F, 0.25F, 0.0F, sampled))
        do { std::cerr << "FAIL at line " << __LINE__ << '\\n'; return EXIT_FAILURE; } while (false);

    std::cout << "Native Xenos texture fetch binding integration passed.\n";
    return EXIT_SUCCESS;
}
