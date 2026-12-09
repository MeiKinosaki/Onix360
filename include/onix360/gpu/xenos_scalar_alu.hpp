#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace onix360::gpu {

// Verified scalar-op subset from the Xenos ALU ISA. Operands are resolved by
// the caller; this unit owns scalar result/previous-result/write-mask rules.
enum class XenosScalarAluOpcode : std::uint8_t {
    Adds = 0, AddsPrev = 1, Muls = 2, MulsPrev = 3,
    Seqs = 7, Sgts = 8, Sges = 9, Snes = 10,
    Frcs = 11, Truncs = 12, Floors = 13,
    Subs = 25, SubsPrev = 26, RetainPrev = 50
};

class XenosScalarAlu {
public:
    using Register = std::array<float, 4>;

    [[nodiscard]] static constexpr bool is_supported_opcode(
        XenosScalarAluOpcode opcode) noexcept {
        switch (opcode) {
        case XenosScalarAluOpcode::Adds:
        case XenosScalarAluOpcode::AddsPrev:
        case XenosScalarAluOpcode::Muls:
        case XenosScalarAluOpcode::MulsPrev:
        case XenosScalarAluOpcode::Seqs:
        case XenosScalarAluOpcode::Sgts:
        case XenosScalarAluOpcode::Sges:
        case XenosScalarAluOpcode::Snes:
        case XenosScalarAluOpcode::Frcs:
        case XenosScalarAluOpcode::Truncs:
        case XenosScalarAluOpcode::Floors:
        case XenosScalarAluOpcode::Subs:
        case XenosScalarAluOpcode::SubsPrev:
        case XenosScalarAluOpcode::RetainPrev:
            return true;
        default:
            return false;
        }
    }

    // A false predicate suppresses both the destination write and the update
    // of ps. Scalar results are replicated to every enabled destination lane.
    [[nodiscard]] static bool execute(
        XenosScalarAluOpcode opcode, float a, float b, bool predicate,
        bool clamp, std::uint8_t write_mask, Register& destination,
        float& previous) noexcept {
        if ((write_mask & 0xF0U) != 0U || !is_supported_opcode(opcode))
            return false;
        if (!predicate) return true;

        float result{};
        switch (opcode) {
        case XenosScalarAluOpcode::Adds: result = a + b; break;
        case XenosScalarAluOpcode::AddsPrev: result = a + previous; break;
        case XenosScalarAluOpcode::Muls: result = a * b; break;
        case XenosScalarAluOpcode::MulsPrev: result = a * previous; break;
        case XenosScalarAluOpcode::Seqs: result = a == 0.0F ? 1.0F : 0.0F; break;
        case XenosScalarAluOpcode::Sgts: result = a > 0.0F ? 1.0F : 0.0F; break;
        case XenosScalarAluOpcode::Sges: result = a >= 0.0F ? 1.0F : 0.0F; break;
        case XenosScalarAluOpcode::Snes: result = a != 0.0F ? 1.0F : 0.0F; break;
        case XenosScalarAluOpcode::Frcs: result = a - std::floor(a); break;
        case XenosScalarAluOpcode::Truncs: result = std::trunc(a); break;
        case XenosScalarAluOpcode::Floors: result = std::floor(a); break;
        case XenosScalarAluOpcode::Subs: result = a - b; break;
        case XenosScalarAluOpcode::SubsPrev: result = a - previous; break;
        case XenosScalarAluOpcode::RetainPrev: result = previous; break;
        default: return false;
        }

        if (clamp) result = std::clamp(result, 0.0F, 1.0F);
        if (opcode != XenosScalarAluOpcode::RetainPrev) previous = result;
        for (std::size_t lane = 0; lane < 4; ++lane) {
            if ((write_mask & (1U << lane)) != 0U) destination[lane] = result;
        }
        return true;
    }
};

} // namespace onix360::gpu
