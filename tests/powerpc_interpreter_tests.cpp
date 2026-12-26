#include "onix360/cpu/powerpc_interpreter.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
int failures = 0;
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}
constexpr std::uint32_t branch_form(unsigned op, unsigned bo, unsigned bi, unsigned displacement, bool link = false) {
    return (op << 26U) | ((bo & 31U) << 21U) | ((bi & 31U) << 16U) |
           (displacement & 0xFFFCU) | (link ? 1U : 0U);
}
constexpr std::uint32_t d_form(unsigned op, unsigned rt, unsigned ra, unsigned imm) {
    return (op << 26U) | (rt << 21U) | (ra << 16U) | (imm & 0xFFFFU);
}
constexpr std::uint32_t compare_form(unsigned bf, bool is64, unsigned ra, unsigned rb, unsigned xo) {
    return (31U << 26U) | ((bf & 7U) << 23U) | (static_cast<unsigned>(is64) << 21U) |
           (ra << 16U) | (rb << 11U) | (xo << 1U);
}
constexpr std::uint32_t rlwinm_form(unsigned rs, unsigned ra, unsigned sh, unsigned mb, unsigned me, bool rc = false) {
    return (21U << 26U) | (rs << 21U) | (ra << 16U) | (sh << 11U) |
           (mb << 6U) | (me << 1U) | (rc ? 1U : 0U);
}
constexpr std::uint32_t x_form(unsigned rt, unsigned ra, unsigned rb, unsigned xo, bool rc = false) {
    return (31U << 26U) | (rt << 21U) | (ra << 16U) |
           (rb << 11U) | (xo << 1U) | (rc ? 1U : 0U);
}
struct TlbMaintenanceContext {
    std::uint64_t invalidated_address{};
    unsigned page_invalidations{};
    unsigned full_flushes{};
};
void invalidate_test_translation(void* opaque, std::uint64_t address) noexcept {
    auto& context = *static_cast<TlbMaintenanceContext*>(opaque);
    context.invalidated_address = address;
    ++context.page_invalidations;
}
void flush_test_translations(void* opaque) noexcept {
    ++static_cast<TlbMaintenanceContext*>(opaque)->full_flushes;
}
struct Sdr1WriteContext {
    std::uint32_t value{};
    onix360::memory::MemoryResult result{onix360::memory::MemoryResult::Ok};
    unsigned calls{};
};
onix360::memory::MemoryResult configure_test_sdr1(void* opaque,
                                                   std::uint32_t value) noexcept {
    auto& context = *static_cast<Sdr1WriteContext*>(opaque);
    ++context.calls;
    context.value = value;
    return context.result;
}
struct ReservationTokenContext {
    std::uint64_t physical_base{0x2000U};
    std::uint64_t page_epoch{3U};
    std::uint16_t generation{7U};
};
bool reservation_token(void* opaque, std::uint64_t effective_address,
                       std::uint64_t& physical, std::uint64_t& page_epoch,
                       std::uint16_t& generation) noexcept {
    const auto& context = *static_cast<ReservationTokenContext*>(opaque);
    physical = context.physical_base + effective_address;
    page_epoch = context.page_epoch;
    generation = context.generation;
    return true;
}
}

int main() {
    const auto vx_form = [](unsigned vd, unsigned va, unsigned vb, unsigned xo,
                            bool record = false) {
        return (4U << 26U) | (vd << 21U) | (va << 16U) |
               (vb << 11U) | ((xo & 0x7FFU) | (record ? 1U : 0U));
    };
    using namespace onix360::cpu;

    // Exercise segment Ks/Kp, N and T controls through the complete
    // hashed-page-table translation path, rather than testing only helpers.
    {
        using namespace onix360;
        memory::PhysicalMemory segment_ram(1U << 20U);
        memory::PowerPcHashedPageTable segment_htab;
        cpu::XenonThreadState segment_state;
        constexpr std::uint32_t vsid = 0x123456U;
        constexpr std::uint64_t ea = 0x20000120ULL;
        constexpr std::uint32_t frame = 0x30000U;
        check(segment_htab.configure(0x10000U, 1024U, segment_ram) ==
                  memory::MemoryResult::Ok &&
              segment_htab.insert(vsid, ea, frame, 1U, segment_ram) ==
                  memory::MemoryResult::Ok,
              "prepares hashed mapping for segment-register access controls");
        segment_state.reset();
        segment_state.segment_registers[2] =
            vsid | cpu::segment_key_problem_mask;
        segment_state.msr = std::uint64_t{1} << 14U; // problem state
        cpu::AddressSpaceMemoryBus segment_bus{
            nullptr, &segment_ram, &segment_state, &segment_htab};
        const auto read_result = segment_bus.translate(
            ea, 4U, memory::Access::Read);
        const auto denied_write = segment_bus.translate(
            ea, 4U, memory::Access::Write);
        check(read_result.result == memory::MemoryResult::Ok &&
              read_result.physical_address == frame + 0x120U &&
              denied_write.result == memory::MemoryResult::PermissionDenied,
              "Kp selects problem-state PTE protection and denies PP=01 writes");
        segment_state.segment_registers[2] = vsid;
        const auto supervisor_key_write = segment_bus.translate(
            ea, 4U, memory::Access::Write);
        check(supervisor_key_write.result == memory::MemoryResult::Ok,
              "Kp clear selects Ks and permits PP=01 writes");
        segment_state.segment_registers[2] =
            vsid | cpu::segment_no_execute_mask;
        const auto no_execute = segment_bus.translate(
            ea, 4U, memory::Access::Execute);
        check(no_execute.result == memory::MemoryResult::PermissionDenied,
              "segment N bit blocks instruction fetch despite executable PTE");
        segment_state.segment_registers[2] =
            vsid | cpu::segment_direct_store_mask;
        const auto direct_store = segment_bus.translate(
            ea, 4U, memory::Access::Read);
        check(direct_store.result == memory::MemoryResult::Unmapped,
              "segment T bit rejects hashed translation for direct-store segment");
    }

    // Exhaustively cover the PTE PP permission helper for both segment keys.
    // Execute follows the read permission in this adapter; segment N is
    // checked separately by AddressSpaceMemoryBus::translate().
    {
        using onix360::memory::Access;
        constexpr std::array<Access, 3> accesses{
            Access::Read, Access::Write, Access::Execute};
        constexpr std::array<const char*, 3> access_names{
            "read", "write", "execute"};
        for (unsigned key_value = 0; key_value < 2U; ++key_value) {
            const bool key = key_value != 0U;
            for (std::uint8_t pp = 0; pp < 4U; ++pp) {
                for (std::size_t access_index = 0;
                     access_index < accesses.size(); ++access_index) {
                    const auto access = accesses[access_index];
                    const bool expected = access == Access::Write
                        ? (key ? pp == 2U : pp != 3U)
                        : (key ? pp != 0U : true);
                    check(AddressSpaceMemoryBus::pte_allows_access(
                              pp, key, access) == expected,
                          key ? (pp == 0U
                              ? "Kp PP=00 denies all access"
                              : access_names[access_index])
                              : (pp == 3U && access == Access::Write
                                  ? "Ks PP=11 denies writes"
                                  : access_names[access_index]));
                }
            }
        }
        check(!AddressSpaceMemoryBus::pte_allows_access(
                  4U, false, Access::Read),
              "reserved PP value is rejected");
    }
    constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
    XenonThreadState s;
    s.reservation_valid = true;
    s.reservation_address = 0x1234U;
    s.reservation_physical_valid = true;
    s.reservation_physical_address = 0x5678U;
    s.reservation_generation = 42U;
    s.reset(0x2000U);
    check(!s.reservation_valid && !s.reservation_physical_valid &&
          s.reservation_address == 0U &&
          s.reservation_physical_address == 0U &&
          s.reservation_generation == 0U,
          "thread reset clears effective and translated physical reservation state");

    // mcrxr transfers XER[SO,OV,CA] into the selected CR field and clears
    // the three source bits without disturbing unrelated XER state.
    s.reset(0x2000U);
    constexpr std::uint32_t mcrxr_cr2 =
        (31U << 26U) | (2U << 23U) | (512U << 1U);
    constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
    constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
    s.xer = xer_so | xer_ov | xer_ca | 0x1234U;
    check(execute(s, mcrxr_cr2) == StepResult::Executed &&
          s.condition_field(2) == 0xEU &&
          (s.xer & (xer_so | xer_ov | xer_ca)) == 0U &&
          (s.xer & 0x1234U) == 0x1234U,
          "MCRXR transfers XER[SO,OV,CA] to CR and clears only those XER bits");

    // Immediate compare instructions (CMPLI/CMPI) update the selected CR field.
    s.reset(0x1010U);
    const auto immediate_compare = [](unsigned opcode, unsigned bf, bool is64,
                                      unsigned ra, unsigned immediate) {
        return (opcode << 26U) | ((bf & 7U) << 23U) |
               (static_cast<unsigned>(is64) << 21U) | (ra << 16U) |
               (immediate & 0xFFFFU);
    };
    s.gpr[4] = 0x00000000FFFFFFFFULL;
    check(execute(s, immediate_compare(10, 2, false, 4, 1)) == StepResult::Executed &&
          s.condition_field(2) == 0x4U,
          "CMPLI compares low 32-bit operands as unsigned values");
    s.gpr[4] = 0xFFFFFFFFFFFFFFFFULL;
    check(execute(s, immediate_compare(10, 3, true, 4, 1)) == StepResult::Executed &&
          s.condition_field(3) == 0x4U,
          "CMPLDI compares full 64-bit operands as unsigned values");
    s.gpr[4] = 0x00000000FFFFFFFFULL;
    check(execute(s, immediate_compare(11, 4, false, 4, 1)) == StepResult::Executed &&
          s.condition_field(4) == 0x8U,
          "CMPI compares low 32-bit operands as signed values");
    s.gpr[4] = 0x0000000000000001ULL;
    check(execute(s, immediate_compare(11, 5, true, 4, 0xFFFFU)) == StepResult::Executed &&
          s.condition_field(5) == 0x4U,
          "CMPDI sign-extends its immediate for 64-bit signed comparison");
    s.xer = std::uint64_t{1} << 31U;
    check(execute(s, immediate_compare(11, 6, false, 4, 1)) == StepResult::Executed &&
          s.condition_field(6) == 0x3U,
          "CMPI copies XER summary overflow into the CR field");

    // Xenon 64-bit DS-form memory operations use big-endian data and
    // update the base register only after a successful transfer.
    std::array<std::uint8_t, 32> ds_memory{};
    ds_memory[8] = 0x80U; ds_memory[9] = 0x00U;
    ds_memory[10] = 0x00U; ds_memory[11] = 0x00U;
    ds_memory[12] = 0x00U; ds_memory[13] = 0x00U;
    ds_memory[14] = 0x00U; ds_memory[15] = 0x05U;
    ds_memory[16] = 0x80U; ds_memory[17] = 0x00U;
    ds_memory[18] = 0x00U; ds_memory[19] = 0x00U;
    ds_memory[20] = 0x00U; ds_memory[21] = 0x00U;
    ds_memory[22] = 0x00U; ds_memory[23] = 0x05U;
    s.reset(0x10E0U);
    s.gpr[4] = 0U;
    const auto ds_form = [](unsigned opcode, unsigned rt, unsigned ra,
                            unsigned displacement, unsigned xo) {
        return (opcode << 26U) | (rt << 21U) | (ra << 16U) |
               (displacement & 0xFFFCU) | (xo & 3U);
    };
    check(execute(s, ds_form(58U, 3U, 4U, 8U, 0U), ds_memory) ==
              StepResult::Executed &&
          s.gpr[3] == 0x8000000000000005ULL,
          "LD loads a big-endian 64-bit doubleword");
    s.reset(0x10E4U);
    s.gpr[4] = 0U;
    check(execute(s, ds_form(58U, 3U, 4U, 8U, 2U), ds_memory) ==
              StepResult::Executed &&
          s.gpr[3] == 0xFFFFFFFF80000000ULL,
          "LWA sign-extends a big-endian 32-bit word to 64 bits");
    s.reset(0x10E8U);
    s.gpr[4] = 0U;
    s.gpr[3] = 0x1122334455667788ULL;
    check(execute(s, ds_form(62U, 3U, 4U, 24U, 0U), ds_memory) ==
              StepResult::Executed &&
          ds_memory[24] == 0x11U && ds_memory[25] == 0x22U &&
          ds_memory[30] == 0x77U && ds_memory[31] == 0x88U,
          "STD stores a big-endian 64-bit doubleword");
    s.reset(0x10ECU);
    s.gpr[4] = 24U;
    check(execute(s, ds_form(58U, 3U, 4U, 0xFFF0U, 1U), ds_memory) ==
              StepResult::Executed &&
          s.gpr[3] == 0x8000000000000005ULL && s.gpr[4] == 8U,
          "LDU loads from a negative DS displacement and updates RA to EA");
    s.reset(0x10F0U);
    s.gpr[4] = 8U;
    s.gpr[3] = 0xAABBCCDDEEFF0011ULL;
    check(execute(s, ds_form(62U, 3U, 4U, 8U, 1U), ds_memory) ==
              StepResult::Executed && s.gpr[4] == 16U &&
          ds_memory[16] == 0xAAU && ds_memory[23] == 0x11U,
          "STDU stores a doubleword and updates its base register");
    s.reset(0x10F4U);
    s.gpr[4] = 1U;
    std::uint64_t ds_fault = 0U;
    check(execute(s, ds_form(58U, 3U, 4U, 0U, 0U), ds_memory,
                  &ds_fault) == StepResult::AlignmentFault &&
          ds_fault == 1U,
          "LD reports the effective address on an alignment fault");
    s.reset(0x10F8U);
    s.gpr[4] = 0U;
    check(execute(s, ds_form(58U, 4U, 4U, 8U, 1U), ds_memory) ==
              StepResult::UnsupportedInstruction && s.gpr[4] == 0U,
          "LDU rejects RA equal to RT without modifying the base");
    s.reset(0x10FCU);
    s.gpr[4] = 0U;
    check(execute(s, ds_form(62U, 3U, 4U, 8U, 2U), ds_memory) ==
              StepResult::UnsupportedInstruction,
          "STD rejects reserved DS-form XO values");

    // Memory and instruction-stream ordering barriers must decode and retire.
    s.reset(0x10F0U);
    const std::uint32_t sync_full = (31U << 26U) | (598U << 1U);
    check(execute(s, sync_full) == StepResult::Executed && s.pc == 0x10F4U,
          "SYNC executes and advances the Xenon PC");
    s.reset(0x10F8U);
    const std::uint32_t lwsync = (31U << 26U) | (1U << 21U) | (598U << 1U);
    check(execute(s, lwsync) == StepResult::Executed && s.pc == 0x10FCU,
          "LWSYNC executes and advances the Xenon PC");
    s.reset(0x1100U);
    const std::uint32_t eieio = (31U << 26U) | (854U << 1U);
    check(execute(s, eieio) == StepResult::Executed && s.pc == 0x1104U,
          "EIEIO executes and advances the Xenon PC");
    s.reset(0x1108U);
    const std::uint32_t isync = (19U << 26U) | (150U << 1U);
    check(execute(s, isync) == StepResult::Executed && s.pc == 0x110CU,
          "ISYNC executes and advances the Xenon PC");
    // Register compare instructions (CMP/CMPD/CMPL/CMPLD).
    s.reset(0x1020U);
    s.gpr[4] = 0xFFFFFFFFULL;
    s.gpr[5] = 1U;
    check(execute(s, compare_form(1, false, 4, 5, 0)) == StepResult::Executed &&
          s.condition_field(1) == 0x8U,
          "CMP compares 32-bit register operands as signed values");
    s.reset(0x1030U);
    s.gpr[4] = 0xFFFFFFFFULL;
    s.gpr[5] = 1U;
    check(execute(s, compare_form(2, false, 4, 5, 32)) == StepResult::Executed &&
          s.condition_field(2) == 0x4U,
          "CMPL compares 32-bit register operands as unsigned values");
    s.reset(0x1040U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = 1U;
    check(execute(s, compare_form(3, true, 4, 5, 0)) == StepResult::Executed &&
          s.condition_field(3) == 0x8U,
          "CMPD compares full 64-bit register operands as signed values");
    s.reset(0x1050U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = 1U;
    check(execute(s, compare_form(4, true, 4, 5, 32)) == StepResult::Executed &&
          s.condition_field(4) == 0x4U,
          "CMPLD compares full 64-bit register operands as unsigned values");
    s.reset(0x1060U);
    s.gpr[4] = 7U;
    s.gpr[5] = 7U;
    s.xer = std::uint64_t{1} << 31U;
    check(execute(s, compare_form(5, true, 4, 5, 0)) == StepResult::Executed &&
          s.condition_field(5) == 0x3U,
          "CMPD copies XER summary overflow into the selected CR field");

    // System call enters the 0xC00 vector and RFI resumes after SC.
    s.reset(0x1000U);
    s.msr = 0x8000U;
    check(execute(s, 0x44000002U) == StepResult::Executed &&
          s.exception_pending && s.exception_vector == 0xC00U &&
          s.pc == 0xC00U && s.srr0 == 0x1004U && s.srr1 == 0x8000U &&
          s.msr == 0,
          "SC saves guest context and enters system-call exception vector");
    const std::uint32_t sc_rfi = (19U << 26U) | (50U << 1U);
    check(execute(s, sc_rfi) == StepResult::Executed &&
          !s.exception_pending && s.pc == 0x1004U && s.msr == 0x8000U,
          "RFI returns from system-call exception to the next instruction");
    // Noncanonical SC encodings are rejected without partial exception entry.
    s.reset(0x1800U);
    s.msr = 0x8000U;
    s.srr0 = 0x1111U;
    s.srr1 = 0x2222U;
    check(execute(s, 0x44000022U) == StepResult::UnsupportedInstruction &&
          s.pc == 0x1800U && s.msr == 0x8000U &&
          s.srr0 == 0x1111U && s.srr1 == 0x2222U &&
          !s.exception_pending,
          "noncanonical SC reserved-bit encoding is rejected without changing CPU state");
    s.reset(0x1900U);
    s.msr = 0x4000U;
    check(execute(s, 0x44000006U) == StepResult::UnsupportedInstruction &&
          s.pc == 0x1900U && s.msr == 0x4000U &&
          !s.exception_pending,
          "SC with unsupported level/reserved encoding is rejected without side effects");

    s.reset(0x1000U);
    s.set_condition_field(1, 0xAU);
    const std::uint32_t mcrf = (19U << 26U) | (3U << 23U) | (1U << 18U);
    check(execute(s, mcrf) == StepResult::Executed &&
          s.condition_field(3) == 0xAU,
          "MCRF copies the selected condition-register field");
    s.cr = 0;
    s.cr |= std::uint32_t{1} << (31U - 2U);
    s.cr |= std::uint32_t{1} << (31U - 7U);
    const std::uint32_t crand = (19U << 26U) | (9U << 21U) |
        (2U << 16U) | (7U << 11U) | (257U << 1U);
    check(execute(s, crand) == StepResult::Executed &&
          ((s.cr >> (31U - 9U)) & 1U) == 1U,
          "CRAND combines two selected CR bits");
    const std::uint32_t crxor = (19U << 26U) | (10U << 21U) |
        (2U << 16U) | (8U << 11U) | (193U << 1U);
    check(execute(s, crxor) == StepResult::Executed &&
          ((s.cr >> (31U - 10U)) & 1U) == 1U,
          "CRXOR writes the exclusive-or of selected CR bits");
    // BCLR decrements CTR only when BO requests a count test, and branches
    // to the pre-link LR value. This path is common in compiler-generated
    // function returns and indirect control flow.
    s.reset(0x1010U);
    s.lr = 0xABCDEF00U;
    s.ctr = 2U;
    const std::uint32_t bclr_ctr_nonzero = (19U << 26U) | (0x10U << 21U) |
        (16U << 1U);
    check(execute(s, bclr_ctr_nonzero) == StepResult::Executed &&
          s.ctr == 1U && s.pc == 0xABCDEF00U,
          "BCLR decrements CTR and branches when the count condition remains nonzero");
    s.reset(0x1020U);
    s.lr = 0xABCDEF00U;
    s.ctr = 1U;
    check(execute(s, bclr_ctr_nonzero) == StepResult::Executed &&
          s.ctr == 0U && s.pc == 0x1024U,
          "BCLR falls through when the decremented CTR reaches zero");
    s.reset(0x1030U);
    s.lr = 0xABCDEF00U;
    s.ctr = 5U;
    const std::uint32_t bclrl_ctr_preserved = (19U << 26U) | (0x14U << 21U) |
        (16U << 1U) | 1U;
    check(execute(s, bclrl_ctr_preserved) == StepResult::Executed &&
          s.pc == 0xABCDEF00U && s.lr == 0x1034U && s.ctr == 5U,
          "BCLRL links the return address without decrementing CTR when ignored");
    // SRAWI sign-extends the 32-bit word and sets XER[CA] only when
    // discarded low bits include a one from a negative source.
    s.reset(0x1A00U);
    s.gpr[3] = 0x80000003U;
    s.xer = 0;
    const std::uint32_t srawi_shift2 = (31U << 26U) | (3U << 21U) |
        (4U << 16U) | (2U << 11U) | (824U << 1U);
    check(execute(s, srawi_shift2) == StepResult::Executed &&
          s.gpr[4] == 0xFFFFFFFFE0000000ULL &&
          (s.xer & xer_ca) != 0U && s.pc == 0x1A04U,
          "SRAWI sign-extends a negative word and sets carry for discarded one bits");
    s.reset(0x1A10U);
    s.gpr[3] = 0x80000000U;
    s.xer = xer_ca;
    check(execute(s, srawi_shift2) == StepResult::Executed &&
          s.gpr[4] == 0xFFFFFFFFE0000000ULL &&
          (s.xer & xer_ca) == 0U,
          "SRAWI clears carry when all discarded bits are zero");
    s.reset(0x1A20U);
    s.gpr[3] = 0x7FFFFFFFU;
    const std::uint32_t srawi_zero = (31U << 26U) | (3U << 21U) |
        (4U << 16U) | (0U << 11U) | (824U << 1U) | 1U;
    check(execute(s, srawi_zero) == StepResult::Executed &&
          s.gpr[4] == 0x7FFFFFFFU && (s.xer & xer_ca) == 0U &&
          s.condition_field(0) == 0x4U,
          "SRAWI shift zero preserves value and Rc updates CR0");

    s.gpr[1] = 0xA5A5A5A5U;
    s.gpr[2] = 0x12345678U;
    const std::uint32_t rlwimi = (20U << 26U) | (2U << 21U) | (1U << 16U) |
        (8U << 11U) | (8U << 6U) | (15U << 1U);
    check(execute(s, rlwimi) == StepResult::Executed &&
          static_cast<std::uint32_t>(s.gpr[1]) == 0xA556A5A5U,
          "RLWIMI inserts selected rotated bits while preserving other bits");
    s.gpr[1] = 0x12345678U;
    s.gpr[3] = 3U;
    const std::uint32_t rlwnm = (23U << 26U) | (1U << 21U) | (4U << 16U) |
        (3U << 11U) | (0U << 6U) | (31U << 1U);
    check(execute(s, rlwnm) == StepResult::Executed &&
          static_cast<std::uint32_t>(s.gpr[4]) == 0x91A2B3C0U,
          "RLWNM rotates by RB and applies the full-word mask");
    s.set_condition_field(2, 0x8U);
    s.gpr[1] = 0x1111U;
    s.gpr[2] = 0x2222U;
    const std::uint32_t isel_cr2_lt = (31U << 26U) | (4U << 21U) |
        (1U << 16U) | (2U << 11U) | (8U << 6U) | (15U << 1U);
    check(execute(s, isel_cr2_lt) == StepResult::Executed && s.gpr[4] == 0x1111U,
          "ISEL chooses RA when the selected CR bit is set");
    s.set_condition_field(2, 0x4U);
    check(execute(s, isel_cr2_lt) == StepResult::Executed && s.gpr[4] == 0x2222U,
          "ISEL chooses RB when the selected CR bit is clear");
    s.gpr[0] = 0xCAFEBABE12345678ULL;
    s.set_condition_field(2, 0x8U); // BI=8 selects the RA source.
    const std::uint32_t isel_r0 = (31U << 26U) | (5U << 21U) |
        (2U << 11U) | (8U << 6U) | (15U << 1U);
    check(execute(s, isel_r0) == StepResult::Executed &&
          s.gpr[5] == 0xCAFEBABE12345678ULL,
          "ISEL reads GPR0 when the RA field is zero");
    s.gpr[0] = 0U;
    s.gpr[1] = 0x0000000010000000ULL;
    check(execute(s, x_form(1, 6, 0, 26)) == StepResult::Executed &&
          s.gpr[6] == 3U,
          "CNTLZW counts leading zeroes in the low word");
    s.gpr[1] = 0xFFFFFFFF00000000ULL;
    check(execute(s, x_form(1, 7, 0, 26)) == StepResult::Executed &&
          s.gpr[7] == 32U,
          "CNTLZW returns 32 for a zero low word");

    s.gpr[1] = 0x0000000000000001ULL;
    check(execute(s, x_form(1, 8, 0, 58)) == StepResult::Executed &&
          s.gpr[8] == 63U,
          "CNTLZD counts leading zeroes across the full doubleword");
    s.gpr[1] = 0U;
    check(execute(s, x_form(1, 9, 0, 58)) == StepResult::Executed &&
          s.gpr[9] == 64U,
          "CNTLZD returns 64 for a zero doubleword");
    s.gpr[1] = 0x8000000000000000ULL;
    check(execute(s, x_form(1, 10, 0, 58)) == StepResult::Executed &&
          s.gpr[10] == 0U,
          "CNTLZD returns zero when the most significant bit is set");
    s.gpr[1] = 0x80FF010203040506ULL;
    check(execute(s, x_form(1, 2, 0, 122)) == StepResult::Executed &&
          s.gpr[2] == 0x0108010102010202ULL,
          "POPCNTB counts bits independently in each byte");
    check(execute(s, x_form(1, 3, 0, 378)) == StepResult::Executed &&
          s.gpr[3] == 7U,
          "POPCNTW counts the seven set bits in the low word");
    check(execute(s, x_form(1, 4, 0, 506)) == StepResult::Executed &&
          s.gpr[4] == 18U,
          "POPCNTD counts all eighteen set bits in the doubleword");
    s.gpr[1] = 0x0000000080000001ULL;
    check(execute(s, x_form(1, 5, 0, 986)) == StepResult::Executed &&
          s.gpr[5] == 0xFFFFFFFF80000001ULL,
          "EXTSW sign-extends the low word to 64 bits");
    s.xer = (std::uint64_t{1} << 31U) |
            (std::uint64_t{1} << 30U) |
            (std::uint64_t{1} << 29U) | 0x1234U;
    check(execute(s, (31U << 26U) | (3U << 23U) | (512U << 1U)) == StepResult::Executed,
          "MCRXR transfers XER status bits into CR");
    check(s.condition_field(3) == 0xEU && s.xer == 0x1234U,
          "MCRXR preserves unrelated XER bits and clears SO/OV/CA");
    s.reset(0x1000);
    // MSR[FP]=0 must trap before touching FPR/FPSCR; enabling FP permits execution.
    constexpr std::uint64_t test_msr_fp = std::uint64_t{1} << 13U;
    s.fpr[3] = std::bit_cast<std::uint64_t>(99.0);
    const std::uint32_t fpu_gate_probe = (63U << 26U) | (3U << 21U) | (1U << 16U) | (2U << 11U) | (21U << 1U);
    check(execute(s, fpu_gate_probe) == StepResult::FloatingPointUnavailable && std::bit_cast<double>(s.fpr[3]) == 99.0,
          "FPU arithmetic traps with MSR[FP] clear without changing destination");
    check(execute_with_exception_delivery(s, fpu_gate_probe) == StepResult::FloatingPointUnavailable && s.exception_pending && s.exception_vector == 0x800U && s.srr0 == 0x1000U,
          "FPU unavailable exception is delivered through vector 0x800");
    s.reset(0x1000);
    s.msr |= test_msr_fp;
    // Initial double-precision FPU arithmetic coverage.
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.5);
    s.fpr[2] = std::bit_cast<std::uint64_t>(2.25);
    const std::uint32_t fadd = (63U << 26U) | (3U << 21U) | (1U << 16U) | (2U << 11U) | (21U << 1U);
    check(execute(s, fadd) == StepResult::Executed, "FADD double executes");
    check(std::bit_cast<double>(s.fpr[3]) == 3.75, "FADD writes IEEE-754 result");

    // Single-precision A-form operations round operands and results to binary32.
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.25);
    s.fpr[2] = std::bit_cast<std::uint64_t>(2.5);
    const std::uint32_t fadds = (59U << 26U) | (7U << 21U) |
        (1U << 16U) | (2U << 11U) | (21U << 1U);
    check(execute(s, fadds) == StepResult::Executed, "FADDS executes");
    check(s.fpr[7] == std::bit_cast<std::uint64_t>(
              static_cast<double>(static_cast<float>(3.75))),
          "FADDS stores the binary32-rounded result in the FPR");

    s.fpr[1] = std::bit_cast<std::uint64_t>(1.5);
    s.fpr[2] = std::bit_cast<std::uint64_t>(2.25);
    const std::uint32_t fmuls = (59U << 26U) | (8U << 21U) |
        (1U << 16U) | (25U << 1U) | (2U << 6U);
    check(execute(s, fmuls) == StepResult::Executed, "FMULS executes using FRC");
    check(s.fpr[8] == std::bit_cast<std::uint64_t>(
              static_cast<double>(static_cast<float>(3.375))),
          "FMULS reads FRC and stores a binary32-rounded result");

    s.fpr[1] = std::bit_cast<std::uint64_t>(2.0);
    s.fpr[2] = std::bit_cast<std::uint64_t>(11.0);
    s.fpr[3] = std::bit_cast<std::uint64_t>(-7.0);
    const std::uint32_t fsel = (63U << 26U) | (9U << 21U) |
        (1U << 16U) | (2U << 11U) | (3U << 6U) | (23U << 1U);
    check(execute(s, fsel) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[9]) == 11.0,
          "FSEL selects FRB when FRA is nonnegative");
    s.fpr[1] = std::bit_cast<std::uint64_t>(-2.0);
    check(execute(s, fsel) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[9]) == -7.0,
          "FSEL selects FRC when FRA is negative");
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.5);
    s.fpr[2] = std::bit_cast<std::uint64_t>(2.25);
    s.fpscr = 0xA0000000U;
    check(execute(s, fadd | 1U) == StepResult::Executed, "FADD. executes with Rc set");
    check(s.condition_field(1) == 0xA,
          "FADD. copies FPSCR[0:3] into CR1");
    const std::uint32_t fsub = (63U << 26U) | (4U << 21U) | (2U << 16U) | (1U << 11U) | (20U << 1U);
    check(execute(s, fsub) == StepResult::Executed, "FSUB double executes");
    check(std::bit_cast<double>(s.fpr[4]) == 0.75, "FSUB computes FRA minus FRB");
    const std::uint32_t fdiv = (63U << 26U) | (5U << 21U) | (2U << 16U) | (1U << 11U) | (18U << 1U);
    check(execute(s, fdiv) == StepResult::Executed, "FDIV double executes");
    check(std::bit_cast<double>(s.fpr[5]) == 1.5, "FDIV computes FRA divided by FRB");
    s.fpr[1] = std::bit_cast<std::uint64_t>(81.0);
    const std::uint32_t fsqrt = (63U << 26U) | (8U << 21U) |
        (1U << 16U) | (22U << 1U);
    check(execute(s, fsqrt) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[8]) == 9.0,
          "FSQRT computes the double-precision square root");
    s.fpr[1] = std::bit_cast<std::uint64_t>(-1.0);
    check(execute(s, fsqrt) == StepResult::Executed &&
          std::isnan(std::bit_cast<double>(s.fpr[8])),
          "FSQRT propagates invalid negative-domain result");
    s.fpr[1] = std::bit_cast<std::uint64_t>(81.0);
    const std::uint32_t fsqrts = (59U << 26U) | (9U << 21U) |
        (1U << 16U) | (22U << 1U);
    check(execute(s, fsqrts) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[9]) == 9.0,
          "FSQRTS computes and rounds the single-precision square root");
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.5);
    s.fpr[6] = std::bit_cast<std::uint64_t>(4.0);
    const std::uint32_t fmul = (63U << 26U) | (7U << 21U) | (1U << 16U) | (6U << 6U) | (25U << 1U);
    check(execute(s, fmul) == StepResult::Executed, "FMUL double executes");
    check(std::bit_cast<double>(s.fpr[7]) == 6.0, "FMUL uses FRC operand");
    s.fpr[1] = std::bit_cast<std::uint64_t>(2.0);
    s.fpr[2] = std::bit_cast<std::uint64_t>(4.0);
    s.fpr[3] = std::bit_cast<std::uint64_t>(3.0);
    const auto double_fma = [](unsigned frt, unsigned fra, unsigned frb,
                               unsigned frc, unsigned xo) {
        return (63U << 26U) | (frt << 21U) | (fra << 16U) |
               (frb << 11U) | (frc << 6U) | (xo << 1U);
    };
    check(execute(s, double_fma(10,1,2,3,29)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[10]) == 10.0, "FMADD uses fused multiply-add");
    check(execute(s, double_fma(11,1,2,3,28)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[11]) == 2.0, "FMSUB uses fused multiply-subtract");
    check(execute(s, double_fma(12,1,2,3,31)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[12]) == -10.0, "FNMADD negates fused multiply-add");
    check(execute(s, double_fma(13,1,2,3,30)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[13]) == -2.0, "FNMSUB negates fused multiply-subtract");
    s.fpscr = 0xA1234567U;
    const std::uint32_t mffs = (63U << 26U) | (18U << 21U) | (583U << 1U) | 1U;
    check(execute(s, mffs) == StepResult::Executed &&
          s.fpr[18] == 0xA1234567U && s.condition_field(1) == 0xAU,
          "MFFS copies FPSCR to FPR and updates CR1 when Rc is set");
    s.fpscr = 0x01234567U;
    const std::uint32_t mtfsfi = (63U << 26U) | (4U << 23U) |
        (0xAU << 12U) | (134U << 1U) | 1U;
    check(execute(s, mtfsfi) == StepResult::Executed &&
          ((s.fpscr >> 12U) & 0xFU) == 0xAU &&
          s.condition_field(1) == ((s.fpscr >> 28U) & 0xFU),
          "MTFSFI updates a selected FPSCR nibble and records CR1");
    const std::uint32_t mcrfs = (63U << 26U) | (2U << 23U) |
        (3U << 18U) | (64U << 1U);
    check(execute(s, mcrfs) == StepResult::Executed &&
          s.condition_field(2) == 0x3U,
          "MCRFS copies the selected FPSCR field into CR");
    const std::uint32_t mtfsb1_fx = (63U << 26U) | (0U << 21U) | (38U << 1U);
    check(execute(s, mtfsb1_fx) == StepResult::Executed &&
          (s.fpscr & 0x80000000U) != 0U,
          "MTFSB1 sets the selected FPSCR bit");
    const std::uint32_t mtfsb0_fx = (63U << 26U) | (0U << 21U) | (70U << 1U);
    check(execute(s, mtfsb0_fx) == StepResult::Executed &&
          (s.fpscr & 0x80000000U) == 0U,
          "MTFSB0 clears the selected FPSCR bit");
    s.fpr[19] = 0xF000000AULL;
    s.fpscr = 0x01234567U;
    const std::uint32_t mtfsf = (63U << 26U) | (0x81U << 17U) |
        (19U << 11U) | (711U << 1U) | 1U;
    check(execute(s, mtfsf) == StepResult::Executed &&
          s.fpscr == 0xF123456AU && s.condition_field(1) == 0xFU,
          "MTFSF updates only selected FPSCR fields");

    // Single-precision arithmetic opcodes use IEEE-754 single rounding.
    const auto single_fp = [](unsigned frt, unsigned fra, unsigned frb, unsigned xo,
                              unsigned frc = 0, bool rc = false) {
        return (59U << 26U) | (frt << 21U) | (fra << 16U) |
               (frb << 11U) | (frc << 6U) | (xo << 1U) | (rc ? 1U : 0U);
    };
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.5);
    s.fpr[2] = std::bit_cast<std::uint64_t>(2.25);
    check(execute(s, single_fp(3, 1, 2, 21)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[3]) == 3.75, "FADDS computes single-precision sum");
    check(execute(s, single_fp(4, 2, 1, 20)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[4]) == 0.75, "FSUBS computes single-precision difference");
    check(execute(s, single_fp(5, 2, 1, 18)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[5]) == 1.5, "FDIVS computes single-precision quotient");
    check(execute(s, single_fp(6, 1, 0, 25, 2)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[6]) == 3.375, "FMULS reads FRC and rounds single precision");
    s.fpscr = 0x50000000U;
    check(execute(s, single_fp(7, 1, 2, 21, 0, true)) == StepResult::Executed &&
          s.condition_field(1) == 0x5U, "FADDS. copies FPSCR summary to CR1");
    s.fpr[1] = std::bit_cast<std::uint64_t>(2.0);
    s.fpr[2] = std::bit_cast<std::uint64_t>(4.0);
    s.fpr[3] = std::bit_cast<std::uint64_t>(3.0);
    check(execute(s, single_fp(14,1,2,29,3)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[14]) == 10.0, "FMADDS uses fused single-precision multiply-add");
    check(execute(s, single_fp(15,1,2,28,3)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[15]) == 2.0, "FMSUBS uses fused single-precision multiply-subtract");
    check(execute(s, single_fp(16,1,2,31,3)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[16]) == -10.0, "FNMADDS negates fused single-precision multiply-add");
    check(execute(s, single_fp(17,1,2,30,3)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[17]) == -2.0, "FNMSUBS negates fused single-precision multiply-subtract");

    // Reciprocal and reciprocal-square-root estimate instruction coverage.
    s.fpr[1] = std::bit_cast<std::uint64_t>(4.0);
    const std::uint32_t fres = (63U << 26U) | (22U << 21U) |
        (1U << 16U) | (24U << 1U);
    check(execute(s, fres) == StepResult::Executed &&
          std::fabs(std::bit_cast<double>(s.fpr[22]) - 0.25) < 1.0e-6,
          "FRES produces a single-precision reciprocal estimate");
    const std::uint32_t frsqrte = (63U << 26U) | (23U << 21U) |
        (1U << 16U) | (26U << 1U);
    check(execute(s, frsqrte) == StepResult::Executed &&
          std::fabs(std::bit_cast<double>(s.fpr[23]) - 0.5) < 1.0e-6,
          "FRSQRTE produces a single-precision reciprocal square-root estimate");
    s.fpr[1] = std::bit_cast<std::uint64_t>(-4.0);
    check(execute(s, frsqrte) == StepResult::Executed &&
          std::isnan(std::bit_cast<double>(s.fpr[23])),
          "FRSQRTE returns NaN for a negative finite input");

    // FCTID/FCTIDZ convert a double in FPR to a signed 64-bit integer.
    s.fpr[2] = std::bit_cast<std::uint64_t>(-12.75);
    const std::uint32_t fctidz = (63U << 26U) | (24U << 21U) |
        (2U << 11U) | (815U << 1U);
    check(execute(s, fctidz) == StepResult::Executed &&
          std::bit_cast<std::int64_t>(s.fpr[24]) == -12,
          "FCTIDZ truncates a negative double toward zero");
    const std::uint32_t fctid = (63U << 26U) | (25U << 21U) |
        (2U << 11U) | (814U << 1U);
    s.fpscr = 0U;
    check(execute(s, fctid) == StepResult::Executed &&
          std::bit_cast<std::int64_t>(s.fpr[25]) == -13,
          "FCTID uses nearest-even rounding for negative half interval");
    s.fpr[2] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::infinity());
    check(execute(s, fctidz) == StepResult::Executed &&
          s.fpr[24] == 0x8000000000000000ULL,
          "FCTIDZ returns integer-indefinite for infinity");

    // FRIN/FRIZ/FRIP/FRIM round floating-point values to integral values.
    s.fpr[3] = std::bit_cast<std::uint64_t>(-2.25);
    const auto round_instruction = [](unsigned xo, unsigned fd) {
        return (63U << 26U) | (fd << 21U) | (3U << 11U) | (xo << 1U);
    };
    check(execute(s, round_instruction(424U, 26U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[26]) == -2.0,
          "FRIZ rounds toward zero");
    check(execute(s, round_instruction(456U, 27U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[27]) == -2.0,
          "FRIP rounds toward positive infinity");
    check(execute(s, round_instruction(488U, 28U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[28]) == -3.0,
          "FRIM rounds toward negative infinity");
    s.fpr[3] = std::bit_cast<std::uint64_t>(2.5);
    s.fpscr = 0U;
    check(execute(s, round_instruction(392U, 29U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[29]) == 3.0,
          "FRIN rounds positive halfway values away from zero");
    s.fpr[3] = std::bit_cast<std::uint64_t>(-2.5);
    s.fpscr = 3U; // FRIN must ignore the FPSCR rounding-control field.
    check(execute(s, round_instruction(392U, 30U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[30]) == -3.0,
          "FRIN rounds negative halfway values away from zero regardless of FPSCR[RN]");
    s.fpr[3] = std::bit_cast<std::uint64_t>(2.5);
    s.fpscr = 1U;
    check(execute(s, round_instruction(392U, 31U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[31]) == 3.0,
          "FRIN ignores round-toward-zero FPSCR mode");
    s.fpr[3] = std::bit_cast<std::uint64_t>(-2.5);
    s.fpscr = 2U;
    check(execute(s, round_instruction(392U, 0U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[0]) == -3.0,
          "FRIN ignores round-toward-positive FPSCR mode");
    s.fpr[3] = std::bit_cast<std::uint64_t>(-0.25);
    s.fpscr = 0U;
    check(execute(s, round_instruction(392U, 1U)) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[1]) == 0.0 &&
          std::signbit(std::bit_cast<double>(s.fpr[1])),
          "FRIN preserves the sign of a rounded negative zero");
    s.fpr[3] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::infinity());
    check(execute(s, round_instruction(392U, 2U)) == StepResult::Executed &&
          std::isinf(std::bit_cast<double>(s.fpr[2])) &&
          std::bit_cast<double>(s.fpr[2]) > 0.0,
          "FRIN preserves positive infinity");
    s.fpr[3] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::quiet_NaN());
    check(execute(s, round_instruction(392U, 3U)) == StepResult::Executed &&
          std::isnan(std::bit_cast<double>(s.fpr[3])),
          "FRIN preserves a quiet NaN result");

    // FCFID converts a signed 64-bit integer stored in an FPR to double.
    s.fpr[20] = std::bit_cast<std::uint64_t>(std::int64_t{-9007199254740991LL});
    const std::uint32_t fcfid = (63U << 26U) | (21U << 21U) |
        (20U << 11U) | (846U << 1U);
    check(execute(s, fcfid) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[21]) == -9007199254740991.0,
          "FCFID converts a signed 64-bit integer to double precision");
    s.fpr[20] = std::bit_cast<std::uint64_t>(std::int64_t{123456789});
    check(execute(s, fcfid | 1U) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[21]) == 123456789.0,
          "FCFID records FPSCR summary in CR1 when Rc is set");

    // FPU memory transfers and compare/conversion coverage.
    std::array<std::uint8_t, 64> fpu_ram{};
    s.gpr[0] = 0;
    s.fpr[8] = std::bit_cast<std::uint64_t>(3.5);
    const std::uint32_t stfd = (54U << 26U) | (8U << 21U) | 16U;
    check(execute(s, stfd, fpu_ram) == StepResult::Executed, "STFD stores double");
    check(fpu_ram[16] == 0x40 && fpu_ram[17] == 0x0C, "STFD stores big-endian IEEE-754 bytes");
    const std::uint32_t lfd = (50U << 26U) | (9U << 21U) | 16U;
    check(execute(s, lfd, fpu_ram) == StepResult::Executed, "LFD loads double");
    check(std::bit_cast<double>(s.fpr[9]) == 3.5, "LFD restores double value");
    s.fpr[10] = std::bit_cast<std::uint64_t>(1.25);
    const std::uint32_t stfs = (52U << 26U) | (10U << 21U) | 24U;
    check(execute(s, stfs, fpu_ram) == StepResult::Executed, "STFS stores single");
    const std::uint32_t lfs = (48U << 26U) | (11U << 21U) | 24U;
    check(execute(s, lfs, fpu_ram) == StepResult::Executed, "LFS loads single");
    check(std::bit_cast<double>(s.fpr[11]) == 1.25, "LFS converts single to internal double");
    const std::uint32_t fcmpu = (63U << 26U) | (2U << 23U) | (1U << 16U) | (2U << 11U);
    check(execute(s, fcmpu) == StepResult::Executed, "FCMPU executes");
    check(s.condition_field(2) == 0x8, "FCMPU writes less-than condition field");
    s.fpr[1] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::quiet_NaN());
    s.fpr[2] = std::bit_cast<std::uint64_t>(1.0);
    const std::uint32_t fcmpo = (63U << 26U) | (3U << 23U) |
        (1U << 16U) | (2U << 11U) | (32U << 1U);
    s.fpscr = 0U;
    check(execute(s, fcmpo) == StepResult::Executed &&
          s.condition_field(3) == 0x1U && (s.fpscr & 0xA0000000U) == 0xA0000000U,
          "FCMPO sets unordered condition and invalid-operation FPSCR summary for NaN");
    const std::uint32_t fcmpu_nan = (63U << 26U) | (4U << 23U) |
        (1U << 16U) | (2U << 11U);
    s.fpscr = 0U;
    check(execute(s, fcmpu_nan) == StepResult::Executed &&
          s.condition_field(4) == 0x1U && (s.fpscr & (1U << 3U)) != 0U &&
          (s.fpscr & 0xA0000000U) == 0U,
          "FCMPU reports unordered NaN without ordered-compare invalid summary");

    const std::uint32_t frsp = (63U << 26U) | (12U << 1U);
    check(execute(s, frsp) == StepResult::Executed, "FRSP executes");

    s.fpr[1] = std::bit_cast<std::uint64_t>(-3.5);
    const std::uint32_t fneg = (63U << 26U) | (3U << 21U) |
        (1U << 16U) | (40U << 1U);
    check(execute(s, fneg) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[3]) == 3.5,
          "FNEG uses the full XO field and negates FRA");
    const std::uint32_t fabs_ins = (63U << 26U) | (4U << 21U) |
        (1U << 16U) | (264U << 1U);
    check(execute(s, fabs_ins) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[4]) == 3.5,
          "FABS uses the full XO field and clears the sign");
    const std::uint32_t fnabs = (63U << 26U) | (5U << 21U) |
        (1U << 16U) | (136U << 1U);
    check(execute(s, fnabs) == StepResult::Executed &&
          std::bit_cast<double>(s.fpr[5]) == -3.5,
          "FNABS uses the full XO field and returns negative absolute value");
    const std::uint32_t fmr = (63U << 26U) | (6U << 21U) |
        (1U << 16U) | (72U << 1U);
    check(execute(s, fmr) == StepResult::Executed &&
          s.fpr[6] == s.fpr[1],
          "FMR copies FRA using the full XO field");

    s.fpr[1] = std::bit_cast<std::uint64_t>(12.5);
    s.fpr[31] = std::bit_cast<std::uint64_t>(-99.0); // FRA is reserved for FCTIW.
    const std::uint32_t fctiw = (63U << 26U) | (15U << 21U) |
        (31U << 16U) | (1U << 11U) | (14U << 1U);
    s.fpscr = 0U;
    check(execute(s, fctiw) == StepResult::Executed &&
          s.fpr[15] == 0xFFF800000000000CULL,
          "FCTIW rounds halfway values to even");
    s.fpscr = 2U;
    check(execute(s, fctiw) == StepResult::Executed &&
          s.fpr[15] == 0xFFF800000000000DULL,
          "FCTIW honors FPSCR round-toward-positive mode");
    s.fpscr = 3U;
    check(execute(s, fctiw) == StepResult::Executed &&
          s.fpr[15] == 0xFFF800000000000CULL,
          "FCTIW honors FPSCR round-toward-negative mode");
    s.fpr[1] = std::bit_cast<std::uint64_t>(-123.875);
    s.fpr[31] = std::bit_cast<std::uint64_t>(99.0); // FRA must not be read.
    const std::uint32_t fctiwz = (63U << 26U) | (14U << 21U) |
        (31U << 16U) | (1U << 11U) | (15U << 1U);
    check(execute(s, fctiwz) == StepResult::Executed,
          "FCTIWZ executes");
    check(s.fpr[14] == 0xFFF80000FFFFFF85ULL,
          "FCTIWZ truncates toward zero and stores the signed word format");
    s.fpr[1] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::infinity());
    check(execute(s, fctiwz) == StepResult::Executed &&
          s.fpr[14] == 0xFFF8000080000000ULL,
          "FCTIWZ returns integer-indefinite for infinity");
    s.fpr[1] = std::bit_cast<std::uint64_t>(1.0);
    s.fpr[2] = std::bit_cast<std::uint64_t>(0.0);
    const std::uint32_t fdiv_zero = (63U << 26U) | (13U << 21U) |
        (1U << 16U) | (2U << 11U) | (18U << 1U);
    check(execute(s, fdiv_zero) == StepResult::Executed, "FDIV by zero executes with FPSCR status");
    check((s.fpscr & 0x84000000U) == 0x84000000U, "FDIV by zero sets sticky FX and ZX flags");

    s.fpr[1] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::max());
    s.fpr[2] = s.fpr[1];
    s.fpscr = 0U;
    const std::uint32_t fadd_overflow = (63U << 26U) | (14U << 21U) |
        (1U << 16U) | (2U << 11U) | (21U << 1U);
    check(execute(s, fadd_overflow) == StepResult::Executed &&
          std::isinf(std::bit_cast<double>(s.fpr[14])) &&
          (s.fpscr & 0x90000000U) == 0x90000000U,
          "FADD overflow records sticky FX and OX");

    s.fpr[1] = std::bit_cast<std::uint64_t>(
        std::numeric_limits<double>::infinity());
    s.fpr[2] = s.fpr[1];
    s.fpscr = 0U;
    const std::uint32_t fsub_invalid = (63U << 26U) | (15U << 21U) |
        (1U << 16U) | (2U << 11U) | (20U << 1U);
    check(execute(s, fsub_invalid) == StepResult::Executed &&
          std::isnan(std::bit_cast<double>(s.fpr[15])) &&
          (s.fpscr & 0xA0000000U) == 0xA0000000U,
          "FSUB infinity minus infinity records sticky FX and VX");

    // Indexed Xenon floating-point transfers use X-form XO decoding.
    // STFIWX above ran with FP enabled; clear it again so the unavailable
    // exception checks below exercise the architectural MSR[FP]=0 path.
    s.msr &= ~(std::uint64_t{1} << 13U);
    std::array<std::uint8_t, 64> indexed_fp_ram{};
    s.reset(0x10F0U);
    // STFIWX is a floating-point instruction and requires MSR[FP] enabled.
    s.msr |= (std::uint64_t{1} << 13U);
    s.gpr[4] = 8U;
    s.gpr[5] = 8U;
    s.fpr[7] = 0x1122334455667788ULL;
    check(execute(s, x_form(7U, 4U, 5U, 983U), indexed_fp_ram) ==
              StepResult::Executed && indexed_fp_ram[16] == 0x55U &&
              indexed_fp_ram[17] == 0x66U && indexed_fp_ram[18] == 0x77U &&
              indexed_fp_ram[19] == 0x88U,
          "STFIWX stores the low FPR word without floating-point conversion");
    s.gpr[4] = 0U;
    s.gpr[5] = 20U;
    s.fpr[7] = 0xA1B2C3D4E5F60718ULL;
    check(execute(s, x_form(7U, 4U, 5U, 983U), indexed_fp_ram) ==
              StepResult::Executed && indexed_fp_ram[20] == 0xE5U &&
              indexed_fp_ram[21] == 0xF6U && indexed_fp_ram[22] == 0x07U &&
              indexed_fp_ram[23] == 0x18U,
          "STFIWX uses RB alone when RA is r0");
    s.gpr[4] = 8U;
    s.gpr[5] = 9U;
    check(execute(s, x_form(7U, 4U, 5U, 983U), indexed_fp_ram) ==
              StepResult::AlignmentFault,
          "STFIWX rejects an unaligned effective address");
    // With MSR[FP] clear, STFIWX must trap before touching guest memory.
    s.msr &= ~(std::uint64_t{1} << 13U);
    const auto stfiwx_before = indexed_fp_ram;
    check(execute(s, x_form(7U, 4U, 5U, 983U), indexed_fp_ram) ==
              StepResult::FloatingPointUnavailable &&
          indexed_fp_ram == stfiwx_before,
          "STFIWX raises floating-point-unavailable without a memory write");
    XenonThreadState indexed_fp_exception_state{};
    indexed_fp_exception_state.reset(0x10F0U);
    indexed_fp_exception_state.gpr[4] = 8U;
    indexed_fp_exception_state.gpr[5] = 8U;
    indexed_fp_exception_state.fpr[7] = 0x1122334455667788ULL;
    const auto indexed_fp_exception_memory_before = indexed_fp_ram;
    check(execute_with_exception_delivery(
              indexed_fp_exception_state, x_form(7U, 4U, 5U, 983U),
              indexed_fp_ram) == StepResult::FloatingPointUnavailable &&
          indexed_fp_exception_state.exception_pending &&
          indexed_fp_exception_state.exception_vector == 0x800U &&
          indexed_fp_exception_state.srr0 == 0x10F0U &&
          indexed_fp_ram == indexed_fp_exception_memory_before,
          "indexed STFIWX delivers vector 0x800 and preserves guest memory when MSR[FP] is clear");

    const std::array<std::uint32_t, 3> indexed_fp_unavailable_ops{
        x_form(2U, 4U, 5U, 727U), // STFDX
        x_form(2U, 4U, 5U, 599U), // LFDX
        x_form(2U, 4U, 5U, 631U)  // LFDUX
    };
    const std::array<const char*, 3> indexed_fp_unavailable_messages{
        "STFDX delivers vector 0x800 without changing FPR, base register, or memory",
        "LFDX delivers vector 0x800 without changing FPR, base register, or memory",
        "LFDUX delivers vector 0x800 without changing FPR, base register, or memory"
    };
    for (std::size_t op = 0; op < indexed_fp_unavailable_ops.size(); ++op) {
        XenonThreadState unavailable_state{};
        unavailable_state.reset(0x1200U + op * 4U);
        unavailable_state.gpr[4] = 8U;
        unavailable_state.gpr[5] = 8U;
        unavailable_state.fpr[2] = 0xA1B2C3D4E5F60718ULL;
        const auto memory_before = indexed_fp_ram;
        const auto fpr_before = unavailable_state.fpr[2];
        const auto base_before = unavailable_state.gpr[4];
        const auto result = execute_with_exception_delivery(
            unavailable_state, indexed_fp_unavailable_ops[op], indexed_fp_ram);
        check(result == StepResult::FloatingPointUnavailable &&
              unavailable_state.exception_pending &&
              unavailable_state.exception_vector == 0x800U &&
              unavailable_state.srr0 == 0x1200U + op * 4U &&
              unavailable_state.fpr[2] == fpr_before &&
              unavailable_state.gpr[4] == base_before &&
              indexed_fp_ram == memory_before,
              indexed_fp_unavailable_messages[op]);
    }
    // Indexed FP memory faults must be delivered architecturally without
    // partially updating memory, FPR destinations, or update-form base registers.
    {
        XenonThreadState alignment_state{};
        alignment_state.reset(0x1300U);
        alignment_state.msr |= (std::uint64_t{1} << 13U);
        alignment_state.gpr[4] = 8U;
        alignment_state.gpr[5] = 9U; // EA=17: STFIWX requires word alignment.
        alignment_state.fpr[7] = 0x1122334455667788ULL;
        const auto memory_before = indexed_fp_ram;
        check(execute_with_exception_delivery(
                  alignment_state, x_form(7U, 4U, 5U, 983U), indexed_fp_ram) ==
                  StepResult::AlignmentFault &&
              alignment_state.exception_pending &&
              alignment_state.exception_vector == 0x600U &&
              alignment_state.srr0 == 0x1300U &&
              alignment_state.gpr[4] == 8U &&
              indexed_fp_ram == memory_before,
              "unaligned indexed STFIWX delivers vector 0x600 without changing memory or RA");
    }

    const std::array<std::uint32_t, 3> indexed_fp_memory_fault_ops{
        x_form(2U, 4U, 5U, 727U), // STFDX
        x_form(2U, 4U, 5U, 599U), // LFDX
        x_form(2U, 4U, 5U, 631U)  // LFDUX
    };
    const std::array<const char*, 3> indexed_fp_memory_fault_messages{
        "STFDX delivers vector 0x300 without a partial memory write",
        "LFDX delivers vector 0x300 without changing its destination FPR",
        "LFDUX delivers vector 0x300 without changing its destination FPR or RA"
    };
    for (std::size_t op = 0; op < indexed_fp_memory_fault_ops.size(); ++op) {
        XenonThreadState fault_state{};
        fault_state.reset(0x1320U + op * 4U);
        fault_state.msr |= (std::uint64_t{1} << 13U);
        fault_state.gpr[4] = 64U;
        fault_state.gpr[5] = 8U; // EA=72, outside indexed_fp_ram.
        fault_state.fpr[2] = 0xA1B2C3D4E5F60718ULL;
        const auto memory_before = indexed_fp_ram;
        const auto fpr_before = fault_state.fpr[2];
        const auto base_before = fault_state.gpr[4];
        const auto pc = 0x1320U + op * 4U;
        check(execute_with_exception_delivery(
                  fault_state, indexed_fp_memory_fault_ops[op], indexed_fp_ram) ==
                  StepResult::MemoryFault &&
              fault_state.exception_pending &&
              fault_state.exception_vector == 0x300U &&
              fault_state.srr0 == pc &&
              fault_state.fpr[2] == fpr_before &&
              fault_state.gpr[4] == base_before &&
              indexed_fp_ram == memory_before,
              indexed_fp_memory_fault_messages[op]);
    }

    // Force MSR[FP] off here: earlier floating-point tests may have enabled it.
    // Do not rely on the state left by preceding test cases.
    s.msr &= ~(std::uint64_t{1} << 13U);
    s.gpr[4] = 8U;
    s.gpr[5] = 8U;
    s.fpr[2] = 0x1122334455667788ULL;
    indexed_fp_ram.fill(0xA5U);
    const auto indexed_fp_ram_before = indexed_fp_ram;
    const auto indexed_fp_value_before = s.fpr[2];
    check(execute(s, x_form(2U, 4U, 5U, 727U), indexed_fp_ram) ==
              StepResult::FloatingPointUnavailable &&
          indexed_fp_ram == indexed_fp_ram_before &&
          s.fpr[2] == indexed_fp_value_before,
          "STFDX traps with MSR[FP] clear without modifying memory or FPRs");
    check(execute(s, x_form(2U, 4U, 5U, 599U), indexed_fp_ram) ==
              StepResult::FloatingPointUnavailable &&
          s.fpr[2] == indexed_fp_value_before,
          "LFDX traps with MSR[FP] clear without modifying the destination FPR");
    const auto indexed_fp_base_before = s.gpr[4];
    check(execute(s, x_form(2U, 4U, 5U, 631U), indexed_fp_ram) ==
              StepResult::FloatingPointUnavailable &&
          s.gpr[4] == indexed_fp_base_before,
          "LFDUX does not update RA when MSR[FP] is clear");
    s.msr |= (std::uint64_t{1} << 13U);
    s.gpr[4] = 8U;
    s.gpr[5] = 8U;
    s.fpr[2] = std::bit_cast<std::uint64_t>(6.25);
    const std::uint32_t stfdx = x_form(2U, 4U, 5U, 727U);
    check(execute(s, stfdx, indexed_fp_ram) == StepResult::Executed &&
          indexed_fp_ram[16] == 0x40U && indexed_fp_ram[17] == 0x19U,
          "STFDX stores indexed big-endian double precision");
    s.fpr[3] = 0U;
    check(execute(s, x_form(3U, 4U, 5U, 599U), indexed_fp_ram) ==
              StepResult::Executed &&
          s.fpr[3] == std::bit_cast<std::uint64_t>(6.25),
          "LFDX loads indexed double precision");
    s.fpr[4] = std::bit_cast<std::uint64_t>(1.5);
    check(execute(s, x_form(4U, 4U, 5U, 663U), indexed_fp_ram) ==
              StepResult::Executed &&
          indexed_fp_ram[16] == 0x3FU && indexed_fp_ram[17] == 0xC0U,
          "STFSX converts and stores indexed single precision");
    s.fpr[5] = 0U;
    check(execute(s, x_form(5U, 4U, 5U, 535U), indexed_fp_ram) ==
              StepResult::Executed &&
          std::bit_cast<double>(s.fpr[5]) == 1.5,
          "LFSX converts indexed single precision to internal double");
    s.gpr[4] = 8U;
    s.gpr[5] = 24U;
    check(execute(s, x_form(6U, 4U, 5U, 631U), indexed_fp_ram) ==
              StepResult::Executed && s.gpr[4] == 32U,
          "LFDUX updates RA after a successful indexed double load");
    s.gpr[4] = 64U;
    s.gpr[5] = 8U;
    const auto failed_update_base = s.gpr[4];
    check(execute(s, x_form(6U, 4U, 5U, 631U), indexed_fp_ram) ==
              StepResult::MemoryFault && s.gpr[4] == failed_update_base,
          "LFDUX preserves RA when the indexed memory access faults");

    // VMX vector maximum XO encodings (VX form).

    s.vr[1].lane = {0x01020304U, 0x7F80FF00U, 0x80000001U, 0xFFFFFFFFU};
    s.vr[2].lane = {0x04030201U, 0x0101FE01U, 0x7F000002U, 0x00000000U};
    check(execute(s, vx_form(3, 1, 2, 514U)) == StepResult::Executed,
          "VMX VMAXUB executes");
    check(s.vr[3].lane[0] == 0x04030304U &&
          s.vr[3].lane[1] == 0x7F80FF01U,
          "VMAXUB compares each byte as unsigned");
    check(execute(s, vx_form(4, 1, 2, 642U)) == StepResult::Executed,
          "VMX VMAXUW executes");
    check(s.vr[4].lane[0] == 0x04030201U &&
          s.vr[4].lane[2] == 0x80000001U,
          "VMAXUW compares unsigned words");
    check(execute(s, vx_form(5, 1, 2, 770U)) == StepResult::Executed,
          "VMX VMAXSB executes");
    check(s.vr[5].lane[0] == 0x04030304U,
          "VMAXSB compares signed byte lanes");
    check(execute(s, vx_form(6, 1, 2, 898U)) == StepResult::Executed,
          "VMX VMAXSW executes");
    check(s.vr[6].lane[2] == 0x7F000002U,
          "VMAXSW compares signed words");

    s.reset(0x1000); // Keep the legacy integer tests independent of FPU PC changes.
    s.gpr[3] = 10;
    check(execute(s, d_form(14, 4, 3, 5)) == StepResult::Executed, "ADDI executes");
    check(s.gpr[4] == 15 && s.pc == 0x1004, "ADDI writes RT and advances PC");

    // D-form ADDI/ADDIS interpret RA=0 as literal zero, even when GPR[0] is nonzero.
    s.gpr[0] = 0x123456789ABCDEF0ULL;
    check(execute(s, d_form(14, 6, 0, 0xFFFC)) == StepResult::Executed,
          "ADDI rD,0,SIMM executes with nonzero GPR0");
    check(s.gpr[6] == 0xFFFFFFFFFFFFFFFCULL,
          "ADDI uses literal zero for RA=0 and sign-extends SIMM");
    check(execute(s, d_form(15, 7, 0, 0x0001)) == StepResult::Executed,
          "ADDIS rD,0,SIMM executes with nonzero GPR0");
    check(s.gpr[7] == 0x10000ULL,
          "ADDIS uses literal zero for RA=0 before shifting SIMM");

    check(execute(s, d_form(14, 5, 0, 0xFFFF)) == StepResult::Executed, "ADDI accepts negative immediate");
    check(s.gpr[5] == UINT64_MAX, "ADDI sign-extends immediate");

    // Immediate logical instructions use zero-extended 16-bit immediates.
    s.gpr[1] = 0x1234000000000000ULL;
    check(execute(s, d_form(24, 1, 2, 0x00F0)) == StepResult::Executed, "ORI executes");
    check(s.gpr[2] == 0x12340000000000F0ULL, "ORI zero-extends immediate and writes RA");
    s.gpr[1] = 0x00000000000000F0ULL;
    check(execute(s, d_form(25, 1, 3, 0x0001)) == StepResult::Executed, "ORIS executes");
    check(s.gpr[3] == 0x00000000000100F0ULL, "ORIS shifts immediate by 16");
    s.gpr[1] = 0xFFFF0000000000FFULL;
    check(execute(s, d_form(26, 1, 4, 0x00F0)) == StepResult::Executed, "XORI executes");
    check(s.gpr[4] == 0xFFFF00000000000FULL, "XORI applies zero-extended immediate");
    s.gpr[1] = 0x00000000000100F0ULL;
    check(execute(s, d_form(27, 1, 5, 0x0001)) == StepResult::Executed, "XORIS executes");
    check(s.gpr[5] == 0x00000000000000F0ULL, "XORIS shifts immediate by 16");
    s.gpr[1] = 0x80000000000000FFULL;
    check(execute(s, d_form(28, 1, 6, 0x00F0)) == StepResult::Executed, "ANDI. executes");
    check(s.gpr[6] == 0xF0 && s.condition_field(0) == 0x4, "ANDI. masks and updates CR0");
    s.gpr[1] = 0x80000000000100F0ULL;
    check(execute(s, d_form(29, 1, 7, 0x0001)) == StepResult::Executed, "ANDIS. executes");
    check(s.gpr[7] == 0x0000000000010000ULL && s.condition_field(0) == 0x4,
          "ANDIS. shifts mask and updates CR0");

    s.gpr[6] = 2;
    check(execute(s, d_form(15, 7, 6, 1)) == StepResult::Executed, "ADDIS executes");
    check(s.gpr[7] == 0x10002, "ADDIS shifts signed immediate by 16");

    s.gpr[8] = 0xF0;
    s.gpr[9] = 0xCC;
    check(execute(s, x_form(8, 10, 9, 444)) == StepResult::Executed, "OR executes");
    check(s.gpr[10] == 0xFC, "OR computes bitwise result");
    check(execute(s, x_form(8, 11, 9, 316)) == StepResult::Executed, "XOR executes");
    check(s.gpr[11] == 0x3C, "XOR computes bitwise result");
    check(execute(s, x_form(8, 12, 9, 28)) == StepResult::Executed, "AND executes");
    check(s.gpr[12] == 0xC0, "AND computes bitwise result");

    // CNTLZW counts leading zeroes in the low 32 bits and supports Rc.
    s.gpr[8] = 0x0000000000000001ULL;
    check(execute(s, x_form(8, 9, 0, 26)) == StepResult::Executed, "CNTLZW executes");
    check(s.gpr[9] == 31, "CNTLZW counts 31 leading zeroes");
    s.gpr[8] = 0x0000000080000000ULL;
    check(execute(s, x_form(8, 10, 0, 26)) == StepResult::Executed, "CNTLZW handles top bit set");
    check(s.gpr[10] == 0, "CNTLZW returns zero when bit 31 is set");
    s.gpr[8] = 0;
    s.xer = (std::uint64_t{1} << 31U);
    check(execute(s, x_form(8, 11, 0, 26, true)) == StepResult::Executed,
          "CNTLZW. executes with record bit set");
    check(s.gpr[11] == 32 && s.condition_field(0) == 0x5,
          "CNTLZW. records positive result and preserves XER[SO]");

    // Word shifts operate on the low 32 bits and zero/sign extend appropriately.
    s.gpr[1] = 0x0000000080000001ULL;
    s.gpr[2] = 1;
    check(execute(s, x_form(1, 3, 2, 24)) == StepResult::Executed, "SLW executes");
    check(s.gpr[3] == 2, "SLW shifts left and zero-extends word result");
    s.gpr[1] = 0x0000000080000001ULL;
    s.gpr[2] = 1;
    check(execute(s, x_form(1, 4, 2, 536)) == StepResult::Executed, "SRW executes");
    check(s.gpr[4] == 0x40000000ULL, "SRW shifts right logically");
    s.gpr[1] = 0x0000000080000001ULL;
    s.gpr[2] = 32;
    check(execute(s, x_form(1, 5, 2, 24)) == StepResult::Executed, "SLW handles shift >= 32");
    check(s.gpr[5] == 0, "SLW returns zero when RB bit 5 is set");
    s.gpr[1] = 0x00000000FFFFFFF3ULL;
    s.gpr[2] = 2;
    check(execute(s, x_form(1, 6, 2, 792)) == StepResult::Executed, "SRAW executes");
    check(s.gpr[6] == 0xFFFFFFFFFFFFFFFCULL, "SRAW sign-extends arithmetic word result");
    check((s.xer & xer_ca) != 0, "SRAW sets CA when negative one bits are shifted out");
    s.gpr[1] = 0x000000007FFFFFF0ULL;
    s.gpr[2] = 2;
    check(execute(s, x_form(1, 7, 2, 792)) == StepResult::Executed, "SRAW handles positive operand");
    check(s.gpr[7] == 0x1FFFFFFCULL && (s.xer & xer_ca) == 0,
          "SRAW positive result does not set CA");

    // SRAWI uses the SH field encoded in the RB position, not GPR[RB].
    s.gpr[1] = 0x00000000FFFFFFF0ULL;
    s.gpr[2] = 0x12345678ULL;
    s.xer &= ~xer_ca;
    const std::uint32_t srawi_shift_zero = (31U << 26U) | (1U << 21U) | (8U << 16U) | (824U << 1U);
    check(execute(s, srawi_shift_zero) == StepResult::Executed,
          "SRAWI executes using immediate shift amount");
    check(s.gpr[8] == 0xFFFFFFFFFFFFFFF0ULL && (s.xer & xer_ca) == 0,
          "SRAWI shift by zero sign-extends and preserves clear CA");
    const std::uint32_t srawi_shift_two = (31U << 26U) | (1U << 21U) |
        (9U << 16U) | (2U << 11U) | (824U << 1U);
    s.gpr[1] = 0x00000000FFFFFFF3ULL;
    check(execute(s, srawi_shift_two) == StepResult::Executed,
          "SRAWI executes with shift amount two");
    check(s.gpr[9] == 0xFFFFFFFFFFFFFFFCULL && (s.xer & xer_ca) != 0,
          "SRAWI sets CA when discarded negative bits contain ones");
    const std::uint32_t srawi_positive_two = (31U << 26U) | (1U << 21U) |
        (10U << 16U) | (2U << 11U) | (824U << 1U);
    s.gpr[1] = 0x000000007FFFFFF3ULL;
    check(execute(s, srawi_positive_two) == StepResult::Executed,
          "SRAWI executes with positive operand");
    check(s.gpr[10] == 0x1FFFFFFCULL && (s.xer & xer_ca) == 0,
          "SRAWI positive operand does not set CA");
    s.gpr[1] = 0x00000000FFFFFFF0ULL;
    check(execute(s, rlwinm_form(1, 8, 0, 0, 31)) == StepResult::Executed,
          "RLWINM helper remains usable after shift tests");

    // Doubleword shifts: counts >= 64 produce zero or sign fill.
    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 1;
    check(execute(s, x_form(1, 3, 2, 27)) == StepResult::Executed, "SLD executes");
    check(s.gpr[3] == 2, "SLD shifts left 64-bit value");
    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 1;
    check(execute(s, x_form(1, 4, 2, 539)) == StepResult::Executed, "SRD executes");
    check(s.gpr[4] == 0x4000000000000000ULL, "SRD shifts right logically");
    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 64;
    check(execute(s, x_form(1, 5, 2, 27)) == StepResult::Executed, "SLD handles shift >= 64");
    check(s.gpr[5] == 0, "SLD returns zero for shift >= 64");
    s.gpr[1] = 0xFFFFFFFFFFFFFFF3ULL;
    s.gpr[2] = 2;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(1, 6, 2, 794)) == StepResult::Executed, "SRAD executes");
    check(s.gpr[6] == 0xFFFFFFFFFFFFFFFCULL, "SRAD sign-fills shifted result");
    check((s.xer & xer_ca) != 0, "SRAD sets CA when discarded negative bits contain ones");
    s.gpr[1] = 0x7FFFFFFFFFFFFFF0ULL;
    s.gpr[2] = 2;
    s.xer |= xer_ca;
    check(execute(s, x_form(1, 7, 2, 794)) == StepResult::Executed, "SRAD handles positive value");
    check(s.gpr[7] == 0x1FFFFFFFFFFFFFFCULL && (s.xer & xer_ca) == 0,
          "SRAD positive result clears CA");
    s.gpr[1] = 0x8000000000000000ULL;
    s.gpr[2] = 64;
    check(execute(s, x_form(1, 8, 2, 794)) == StepResult::Executed, "SRAD handles shift >= 64");
    check(s.gpr[8] == UINT64_MAX && (s.xer & xer_ca) == 0,
          "SRAD saturates sign and only sets CA for discarded one bits");
    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 128U; // Bits above RB[57:63] are ignored; the low seven bits are zero.
    check(execute(s, x_form(1, 9, 2, 27)) == StepResult::Executed &&
          s.gpr[9] == s.gpr[1],
          "SLD ignores shift-register bits above the low seven-bit shift field");
    check(execute(s, x_form(1, 10, 2, 539)) == StepResult::Executed &&
          s.gpr[10] == s.gpr[1],
          "SRD ignores shift-register bits above the low seven-bit shift field");
    s.xer &= ~xer_ca;
    check(execute(s, x_form(1, 11, 2, 794)) == StepResult::Executed &&
          s.gpr[11] == s.gpr[1] && (s.xer & xer_ca) == 0U,
          "SRAD ignores high shift-register bits and clears CA for shift zero");


    s.gpr[13] = 20;
    s.gpr[14] = 22;
    check(execute(s, x_form(15, 13, 14, 266)) == StepResult::Executed, "ADD executes");
    check(s.gpr[15] == 42, "ADD computes sum");
    check(execute(s, x_form(15, 13, 14, 40)) == StepResult::Executed, "SUBF executes");
    check(s.gpr[15] == 2, "SUBF computes RB minus RA");

    s.gpr[17] = 0xFFFFFFFFFFFFFFF0ULL;
    s.gpr[18] = 5;
    check(execute(s, compare_form(2, true, 17, 18, 0)) == StepResult::Executed, "CMP signed 64-bit executes");
    check(s.condition_field(2) == 0x9, "CMP sets selected CR field to LT and preserves SO");
    check(execute(s, compare_form(3, true, 17, 18, 32)) == StepResult::Executed, "CMPL unsigned 64-bit executes");
    check(s.condition_field(3) == 0x5, "CMPL sets selected CR field to GT and preserves SO");

    s.gpr[19] = 0x80000001U;
    check(execute(s, rlwinm_form(19, 20, 1, 0, 31, true)) == StepResult::Executed, "RLWINM executes");
    check(s.gpr[20] == 3, "RLWINM rotates 32-bit word and applies full mask");
    check(s.condition_field(0) == 0x5, "RLWINM record form evaluates 32-bit result and preserves SO");

    s.xer = (std::uint64_t{1} << 31U);
    s.gpr[8] = 1; s.gpr[9] = 2;
    check(execute(s, x_form(8, 16, 9, 444, true)) == StepResult::Executed, "OR. record form executes");
    check(s.condition_field(0) == 0x5, "record form updates CR0 GT and SO");

    // SUBFIC computes SIMM - RA and sets CA when no borrow occurs.
    s.gpr[2] = 3;
    check(execute(s, d_form(8, 9, 2, 5)) == StepResult::Executed, "SUBFIC executes");
    check(s.gpr[9] == 2 && (s.xer & xer_ca) != 0, "SUBFIC sets carry when no borrow");
    s.gpr[2] = 8;
    check(execute(s, d_form(8, 9, 2, 5)) == StepResult::Executed, "SUBFIC executes with borrow");
    check(s.gpr[9] == UINT64_MAX - 2U && (s.xer & xer_ca) == 0,
          "SUBFIC clears carry when borrow occurs");
    s.gpr[2] = 7;
    check(execute(s, x_form(10, 2, 0, 104)) == StepResult::Executed, "NEG executes");
    check(s.gpr[10] == UINT64_MAX - 6U, "NEG computes two's-complement negation");

    // ADDIC updates XER[CA] on unsigned carry-out; ADDIC. also records CR0.
    s.gpr[26] = UINT64_MAX;
    check(execute(s, d_form(12, 27, 26, 1)) == StepResult::Executed, "ADDIC executes");
    check(s.gpr[27] == 0 && (s.xer & (std::uint64_t{1} << 29U)) != 0,
          "ADDIC wraps and sets XER carry");
    s.gpr[26] = 7;
    check(execute(s, d_form(13, 27, 26, 1)) == StepResult::Executed, "ADDIC. executes");
    check(s.gpr[27] == 8 && s.condition_field(0) == 0x5, "ADDIC. updates CR0 and preserves XER[SO]");

    // ADDE and SUBFE consume and update XER[CA].
    s.gpr[3] = UINT64_MAX;
    s.gpr[4] = 0;
    s.xer |= xer_ca;
    check(execute(s, x_form(5, 3, 4, 138)) == StepResult::Executed, "ADDE executes");
    check(s.gpr[5] == 0 && (s.xer & xer_ca) != 0, "ADDE consumes carry-in and sets carry-out");
    s.gpr[3] = 5;
    s.gpr[4] = 3;
    s.xer |= xer_ca;
    check(execute(s, x_form(6, 3, 4, 136)) == StepResult::Executed, "SUBFE executes");
    check(s.gpr[6] == UINT64_MAX - 1U && (s.xer & xer_ca) == 0,
          "SUBFE computes complemented minuend and clears carry when no unsigned carry-out");
    s.gpr[3] = 5;
    s.gpr[4] = 3;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(6, 3, 4, 136)) == StepResult::Executed, "SUBFE executes without carry-in");
    check(s.gpr[6] == UINT64_MAX - 2U && (s.xer & xer_ca) == 0,
          "SUBFE clears carry-out when borrow occurs");

    // ADDZE and SUBFZE use XER[CA] as their carry-in.
    s.gpr[3] = UINT64_MAX;
    s.xer |= xer_ca;
    check(execute(s, x_form(7, 3, 0, 202)) == StepResult::Executed, "ADDZE executes");
    check(s.gpr[7] == 0 && (s.xer & xer_ca) != 0, "ADDZE wraps and retains carry-out");
    s.gpr[3] = 5;
    s.xer |= xer_ca;
    check(execute(s, x_form(8, 3, 0, 200)) == StepResult::Executed, "SUBFZE executes");
    check(s.gpr[8] == UINT64_MAX - 4U && (s.xer & xer_ca) == 0,
          "SUBFZE computes complement plus carry-in");
    s.gpr[3] = 5;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(8, 3, 0, 200)) == StepResult::Executed, "SUBFZE executes without carry-in");
    check(s.gpr[8] == UINT64_MAX - 5U && (s.xer & xer_ca) == 0,
          "SUBFZE computes complement without carry-in");

    // SUBFZE OE updates OV and sticky SO without changing its result.
    constexpr std::uint64_t xer_ov_test = std::uint64_t{1} << 30U;
    constexpr std::uint64_t xer_so_test = std::uint64_t{1} << 31U;
    s.gpr[3] = 0x8000000000000000ULL;
    s.xer = xer_ca;
    check(execute(s, x_form(8, 3, 0, 200) | (1U << 10U)) ==
              StepResult::Executed,
          "SUBFZE with OE executes");
    check(s.gpr[8] == 0x8000000000000000ULL &&
          (s.xer & (xer_ov_test | xer_so_test)) ==
              (xer_ov_test | xer_so_test),
          "SUBFZE OE sets OV and sticky SO on signed overflow");
    s.gpr[3] = 5;
    s.xer = xer_ca | xer_ov_test | xer_so_test;
    check(execute(s, x_form(8, 3, 0, 200) | (1U << 10U)) ==
              StepResult::Executed,
          "SUBFZE OE executes without overflow");
    check(s.gpr[8] == UINT64_MAX - 4U &&
          (s.xer & xer_ov_test) == 0 &&
          (s.xer & xer_so_test) != 0,
          "SUBFZE OE clears OV but preserves sticky SO when no overflow");

    // ADDME and SUBFME compute operand + carry-in - 1.
    s.gpr[3] = 0;
    s.xer |= xer_ca;
    check(execute(s, x_form(9, 3, 0, 234)) == StepResult::Executed, "ADDME executes");
    check(s.gpr[9] == 0 && (s.xer & xer_ca) != 0,
          "ADDME with carry-in one returns zero and sets carry-out");
    s.gpr[3] = 0;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(9, 3, 0, 234)) == StepResult::Executed, "ADDME executes without carry-in");
    check(s.gpr[9] == UINT64_MAX && (s.xer & xer_ca) == 0,
          "ADDME without carry-in wraps to all ones");
    s.gpr[3] = 5;
    s.xer |= xer_ca;
    check(execute(s, x_form(10, 3, 0, 232)) == StepResult::Executed, "SUBFME executes");
    check(s.gpr[10] == UINT64_MAX - 5U && (s.xer & xer_ca) != 0,
          "SUBFME computes complemented operand plus carry-in minus one");

    // SUBFE and ADDZE OE update signed overflow and sticky summary overflow.
    s.gpr[3] = 0x8000000000000000ULL;
    s.gpr[4] = 1;
    s.xer = 0;
    check(execute(s, x_form(11, 3, 4, 136) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[11] == 0x8000000000000000ULL &&
          (s.xer & (xer_ov_test | xer_so_test)) ==
              (xer_ov_test | xer_so_test),
          "SUBFE OE detects signed overflow from complemented RA plus RB");
    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.xer = xer_ca;
    check(execute(s, x_form(12, 3, 0, 202) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[12] == 0x8000000000000000ULL &&
          (s.xer & (xer_ov_test | xer_so_test)) ==
              (xer_ov_test | xer_so_test),
          "ADDZE OE detects signed maximum plus carry overflow");
    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.xer = xer_so_test;
    check(execute(s, x_form(12, 3, 0, 202) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[12] == 0x7FFFFFFFFFFFFFFFULL &&
          (s.xer & xer_ov_test) == 0 &&
          (s.xer & xer_so_test) != 0,
          "ADDZE OE clears OV and preserves sticky SO without carry-in");

    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.gpr[4] = 0;
    s.xer = 1ULL << 29U;
    check(execute(s, x_form(13, 3, 4, 138) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[13] == 0x8000000000000000ULL &&
          (s.xer & (xer_ov_test | xer_so_test)) ==
              (xer_ov_test | xer_so_test),
          "ADDE OE detects signed overflow from carry-in");
    s.gpr[3] = 1;
    s.gpr[4] = 2;
    s.xer = xer_so_test;
    check(execute(s, x_form(13, 3, 4, 138) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[13] == 3 &&
          (s.xer & xer_ov_test) == 0 &&
          (s.xer & xer_so_test) != 0,
          "ADDE OE clears OV and preserves sticky SO without overflow");

    // OE forms for ADDME/SUBFME update OV and sticky SO at signed boundaries.
    s.gpr[3] = 0x8000000000000000ULL;
    s.xer = 0;
    check(execute(s, x_form(9, 3, 0, 234) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[9] == 0x7FFFFFFFFFFFFFFFULL &&
          (s.xer & (xer_ov_test | xer_so_test)) ==
              (xer_ov_test | xer_so_test),
          "ADDME OE detects negative-boundary underflow and sets OV/SO");
    s.gpr[3] = 0x8000000000000000ULL;
    s.xer = xer_ca | xer_so_test;
    check(execute(s, x_form(9, 3, 0, 234) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[9] == 0x8000000000000000ULL &&
          (s.xer & xer_ov_test) == 0 &&
          (s.xer & xer_so_test) != 0,
          "ADDME OE clears OV without clearing sticky SO when CA prevents overflow");
    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.xer = 0;
    check(execute(s, x_form(10, 3, 0, 232) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[10] == 0x7FFFFFFFFFFFFFFFULL &&
          (s.xer & (xer_ov_test | xer_so_test)) ==
              (xer_ov_test | xer_so_test),
          "SUBFME OE detects positive-boundary overflow and sets OV/SO");
    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.xer = xer_ca | xer_so_test;
    check(execute(s, x_form(10, 3, 0, 232) | (1U << 10U)) ==
              StepResult::Executed &&
          s.gpr[10] == 0x8000000000000000ULL &&
          (s.xer & xer_ov_test) == 0 &&
          (s.xer & xer_so_test) != 0,
          "SUBFME OE clears OV without clearing sticky SO when CA prevents overflow");

    // Doubleword arithmetic shift must sign-fill and update XER[CA].
    s.gpr[1] = 0x8000000000000003ULL;
    s.gpr[2] = 1;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(1, 11, 2, 794)) == StepResult::Executed,
          "SRAD executes for a negative operand");
    check(s.gpr[11] == 0xC000000000000001ULL && (s.xer & xer_ca) != 0,
          "SRAD sign-fills and sets CA for discarded one bits");
    s.gpr[1] = 0x8000000000000000ULL;
    s.gpr[2] = 1;
    s.xer |= xer_ca;
    check(execute(s, x_form(1, 12, 2, 794)) == StepResult::Executed,
          "SRAD executes when discarded bits are zero");
    check(s.gpr[12] == 0xC000000000000000ULL && (s.xer & xer_ca) == 0,
          "SRAD clears CA when no discarded one bits are shifted out");
    s.gpr[1] = 0x7FFFFFFFFFFFFFFFULL;
    s.gpr[2] = 64;
    check(execute(s, x_form(1, 13, 2, 794)) == StepResult::Executed,
          "SRAD handles shift amount 64");
    check(s.gpr[13] == 0 && (s.xer & xer_ca) == 0,
          "SRAD shift by 64 produces zero for positive operands");
    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 64;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(1, 14, 2, 794)) == StepResult::Executed,
          "SRAD handles a negative operand shifted by 64");
    check(s.gpr[14] == UINT64_MAX && (s.xer & xer_ca) != 0,
          "SRAD shift by 64 sign-fills and sets CA for discarded one bits");
    s.gpr[1] = 0x8000000000000000ULL;
    s.xer |= xer_ca;
    check(execute(s, x_form(1, 15, 2, 794)) == StepResult::Executed,
          "SRAD handles negative shift by 64 with no discarded one bits");
    check(s.gpr[15] == UINT64_MAX && (s.xer & xer_ca) == 0,
          "SRAD shift by 64 clears CA when lower bits are all zero");
    s.gpr[1] = 0x8000000000000003ULL;
    s.gpr[2] = 1;
    s.xer &= ~(std::uint64_t{1} << 31U);
    check(execute(s, x_form(1, 16, 2, 794, true)) == StepResult::Executed,
          "SRAD. executes with record bit set");
    check(s.gpr[16] == 0xC000000000000001ULL && s.condition_field(0) == 0x8,
          "SRAD. records the 64-bit negative result in CR0");

    // SRAW variable shifts at and beyond the 32-bit word boundary.
    s.gpr[1] = 0x0000000080000001ULL;
    s.gpr[2] = 32;
    s.xer &= ~xer_ca;
    check(execute(s, x_form(1, 17, 2, 792)) == StepResult::Executed,
          "SRAW executes with shift amount 32");
    check(s.gpr[17] == UINT64_MAX && (s.xer & xer_ca) != 0,
          "SRAW shift by 32 sign-extends and sets CA for discarded ones");
    s.gpr[1] = 0x0000000080000000ULL;
    s.gpr[2] = 63;
    s.xer |= xer_ca;
    check(execute(s, x_form(1, 18, 2, 792)) == StepResult::Executed,
          "SRAW executes with shift amount 63");
    check(s.gpr[18] == UINT64_MAX && (s.xer & xer_ca) == 0,
          "SRAW shift by 63 clears CA when discarded low bits are zero");
    s.gpr[1] = 0x000000007FFFFFFFULL;
    s.gpr[2] = 32;
    check(execute(s, x_form(1, 19, 2, 792)) == StepResult::Executed,
          "SRAW executes for a positive operand at shift 32");
    check(s.gpr[19] == 0 && (s.xer & xer_ca) == 0,
          "SRAW shift by 32 produces zero and clears CA for positive operands");

    // SLW: word shifts at 31 and with RB[5] set (32/63) zero the result.
    s.gpr[1] = 0x0000000080000001ULL;
    s.gpr[2] = 31;
    check(execute(s, x_form(1, 20, 2, 24)) == StepResult::Executed,
          "SLW executes at shift amount 31");
    check(s.gpr[20] == 0x80000000ULL,
          "SLW shift by 31 keeps the low-word result and zero-extends");
    s.gpr[2] = 32;
    check(execute(s, x_form(1, 21, 2, 24)) == StepResult::Executed,
          "SLW executes when RB bit 5 is set");
    check(s.gpr[21] == 0, "SLW shift by 32 produces zero");
    s.gpr[2] = 63;
    check(execute(s, x_form(1, 22, 2, 24)) == StepResult::Executed,
          "SLW executes at shift amount 63");
    check(s.gpr[22] == 0, "SLW shift by 63 produces zero");

    // SRW: word shifts at 31 and with RB[5] set (32/63) zero the result.
    s.gpr[1] = 0x0000000080000001ULL;
    s.gpr[2] = 31;
    check(execute(s, x_form(1, 29, 2, 536)) == StepResult::Executed,
          "SRW executes at shift amount 31");
    check(s.gpr[29] == 1, "SRW shift by 31 is logical and zero-extends");
    s.gpr[2] = 32;
    check(execute(s, x_form(1, 30, 2, 536)) == StepResult::Executed,
          "SRW executes when RB bit 5 is set");
    check(s.gpr[30] == 0, "SRW shift by 32 produces zero");
    s.gpr[2] = 63;
    check(execute(s, x_form(1, 31, 2, 536)) == StepResult::Executed,
          "SRW executes at shift amount 63");
    check(s.gpr[31] == 0, "SRW shift by 63 produces zero");

    // Doubleword logical shifts: 63 is valid; 64 and 127 produce zero.
    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 63;
    check(execute(s, x_form(1, 23, 2, 27)) == StepResult::Executed,
          "SLD executes at shift amount 63");
    check(s.gpr[23] == 0x8000000000000000ULL,
          "SLD shift by 63 moves the low bit to the sign position");
    s.gpr[2] = 64;
    check(execute(s, x_form(1, 24, 2, 27)) == StepResult::Executed,
          "SLD executes at shift amount 64");
    check(s.gpr[24] == 0, "SLD shift by 64 produces zero");
    s.gpr[2] = 127;
    check(execute(s, x_form(1, 25, 2, 27)) == StepResult::Executed,
          "SLD executes at shift amount 127");
    check(s.gpr[25] == 0, "SLD shift by 127 produces zero");

    s.gpr[1] = 0x8000000000000001ULL;
    s.gpr[2] = 63;
    check(execute(s, x_form(1, 26, 2, 539)) == StepResult::Executed,
          "SRD executes at shift amount 63");
    check(s.gpr[26] == 1, "SRD shift by 63 keeps the original top bit");
    s.gpr[2] = 64;
    check(execute(s, x_form(1, 27, 2, 539)) == StepResult::Executed,
          "SRD executes at shift amount 64");
    check(s.gpr[27] == 0, "SRD shift by 64 produces zero");
    s.gpr[2] = 127;
    check(execute(s, x_form(1, 28, 2, 539)) == StepResult::Executed,
          "SRD executes at shift amount 127");
    check(s.gpr[28] == 0, "SRD shift by 127 produces zero");

    // SRAWI record form: verify CR0 uses the sign of the 32-bit result.
    s.gpr[1] = 0x0000000080000001ULL;
    s.xer &= ~(std::uint64_t{1} << 31U);
    const std::uint32_t srawi_record_zero = (31U << 26U) | (1U << 21U) | (9U << 16U) | (824U << 1U) | 1U;
    check(execute(s, srawi_record_zero) == StepResult::Executed,
          "SRAWI. executes with record bit set");
    check(s.gpr[9] == 0xFFFFFFFF80000001ULL && s.condition_field(0) == 0x8,
          "SRAWI. records a negative sign-extended word in CR0");
    s.gpr[1] = 0x0000000000000004ULL;
    const std::uint32_t srawi_record_zero_positive = (31U << 26U) | (1U << 21U) | (10U << 16U) | (824U << 1U) | 1U;
    check(execute(s, srawi_record_zero_positive) == StepResult::Executed,
          "SRAWI. executes for a positive word");
    check(s.gpr[10] == 4 && s.condition_field(0) == 0x4,
          "SRAWI. records a positive nonzero result in CR0");

    std::array<std::uint8_t, 64> ram{};
    s.gpr[21] = 0x12345678U;
    check(execute(s, d_form(36, 21, 0, 8), ram) == StepResult::Executed, "STW executes");
    check(ram[8] == 0x12 && ram[9] == 0x34 && ram[10] == 0x56 && ram[11] == 0x78,
          "STW stores big-endian word");
    check(execute(s, d_form(32, 22, 0, 9), ram) == StepResult::AlignmentFault,
          "LWZ rejects a misaligned effective address");
    check(execute(s, d_form(40, 16, 0, 25), ram) == StepResult::AlignmentFault,
          "LHZ rejects a misaligned effective address");
    s.gpr[22] = 0;
    check(execute(s, d_form(32, 22, 0, 8), ram) == StepResult::Executed, "LWZ executes");
    check(s.gpr[22] == 0x12345678U, "LWZ loads big-endian word");
    ram[12] = 0xAB;
    check(execute(s, d_form(34, 23, 0, 12), ram) == StepResult::Executed, "LBZ executes");
    check(s.gpr[23] == 0xAB, "LBZ zero extends byte");
    s.gpr[24] = 0xCD;
    check(execute(s, d_form(38, 24, 0, 13), ram) == StepResult::Executed, "STB executes");
    check(ram[13] == 0xCD, "STB stores low byte");

    // Update forms write the effective address back to RA only after success.
    s.gpr[28] = 4;
    check(execute(s, d_form(33, 29, 28, 8), ram) == StepResult::Executed, "LWZU executes");
    if (s.gpr[29] != 0xABCD0000U || s.gpr[28] != 12)
        std::cerr << "LWZU actual RT=" << std::hex << s.gpr[29]
                  << " RA=" << s.gpr[28] << std::dec << '\n';
    check(s.gpr[29] == 0xABCD0000U && s.gpr[28] == 12, "LWZU loads and updates RA");
    s.gpr[28] = 16;
    s.gpr[30] = 0xA1B2C3D4U;
    check(execute(s, d_form(37, 30, 28, 4), ram) == StepResult::Executed, "STWU executes");
    check(s.gpr[28] == 20 && ram[20] == 0xA1 && ram[23] == 0xD4,
          "STWU stores and updates RA");
    s.gpr[28] = 63;
    const auto ra_before_fault = s.gpr[28];
    check(execute(s, d_form(33, 29, 28, 1), ram) == StepResult::MemoryFault,
          "LWZU reports out-of-range access");
    check(s.gpr[28] == ra_before_fault, "LWZU fault leaves RA unchanged");
    const auto before_fault_pc = s.pc;
    check(execute(s, d_form(32, 25, 0, 64), ram) == StepResult::MemoryFault,
          "out-of-range LWZ reports memory fault");
    check(s.pc == before_fault_pc, "memory fault does not advance PC");

    const auto branch_pc = s.pc;
    check(execute(s, (18U << 26U) | 0x10U | 1U) == StepResult::Executed, "B with link executes");
    check(s.pc == branch_pc + 0x10U && s.lr == branch_pc + 4U, "B updates PC and LR");
    const auto bc_pc = s.pc;
    s.set_condition_field(0, 0x2);
    check(execute(s, branch_form(16, 12, 2, 0x20U)) == StepResult::Executed, "BC conditional branch executes");
    check(s.pc == bc_pc + 0x20U, "BC takes branch when CR bit matches BO");
    const auto not_taken_pc = s.pc;
    check(execute(s, branch_form(16, 4, 2, 0x20U)) == StepResult::Executed, "BC not-taken path executes");
    check(s.pc == not_taken_pc + 4U, "BC advances normally when condition fails");

    // Halfword accesses are big-endian; LHA sign-extends while LHZ zero-extends.
    ram[24] = 0x80;
    ram[25] = 0x01;
    check(execute(s, d_form(40, 16, 0, 24), ram) == StepResult::Executed, "LHZ executes");
    check(s.gpr[16] == 0x8001, "LHZ zero-extends big-endian halfword");
    check(execute(s, d_form(42, 17, 0, 24), ram) == StepResult::Executed, "LHA executes");
    check(s.gpr[17] == 0xFFFFFFFFFFFF8001ULL, "LHA sign-extends big-endian halfword");
    s.gpr[18] = 0x1234;
    check(execute(s, d_form(44, 18, 0, 26), ram) == StepResult::Executed, "STH executes");
    check(ram[26] == 0x12 && ram[27] == 0x34, "STH stores big-endian halfword");
    s.gpr[28] = 28;
    check(execute(s, d_form(41, 19, 28, 0), ram) == StepResult::Executed, "LHZU executes");
    check(s.gpr[19] == 0 && s.gpr[28] == 28, "LHZU loads and updates RA");
    s.gpr[28] = 30;
    s.gpr[20] = 0xBEEF;
    check(execute(s, d_form(45, 20, 28, 0), ram) == StepResult::Executed, "STHU executes");
    check(ram[30] == 0xBE && ram[31] == 0xEF && s.gpr[28] == 30,
          "STHU stores and updates RA");
    s.gpr[28] = 64;
    const auto halfword_ra_before_fault = s.gpr[28];
    check(execute(s, d_form(41, 19, 28, 0), ram) == StepResult::MemoryFault,
          "LHZU reports out-of-range access");
    check(s.gpr[28] == halfword_ra_before_fault, "LHZU fault leaves RA unchanged");

    const auto old_pc = s.pc;
    check(execute(s, 0x100007FFU) == StepResult::UnsupportedInstruction, "unknown vector instruction is rejected");
    check(s.pc == old_pc, "unsupported instruction does not advance PC");

    // Additional integer ISA coverage used by Xenon game code.
    s.gpr[1] = 0xF0F0F0F0F0F0F0F0ULL;
    s.gpr[2] = 0x0FF00FF00FF00FF0ULL;
    check(execute(s, x_form(1, 3, 2, 60)) == StepResult::Executed, "ANDC executes");
    check(s.gpr[3] == 0xF000F000F000F000ULL, "ANDC clears bits selected by RB");
    check(execute(s, x_form(1, 4, 2, 124)) == StepResult::Executed, "NOR executes");
    check(s.gpr[4] == 0x000F000F000F000FULL, "NOR complements bitwise OR");
    s.gpr[1] = 0x80;
    check(execute(s, x_form(1, 5, 0, 954)) == StepResult::Executed, "EXTSB executes");
    check(s.gpr[5] == 0xFFFFFFFFFFFFFF80ULL, "EXTSB sign extends low byte");
    s.gpr[1] = 0x8001;
    check(execute(s, x_form(1, 6, 0, 922)) == StepResult::Executed, "EXTSH executes");
    check(s.gpr[6] == 0xFFFFFFFFFFFF8001ULL, "EXTSH sign extends low halfword");
    s.gpr[1] = 0x0000000100000000ULL;
    check(execute(s, x_form(1, 7, 0, 58)) == StepResult::Executed, "CNTLZD executes");
    check(s.gpr[7] == 31, "CNTLZD counts leading zeroes across 64 bits");
    s.gpr[1] = 0;
    check(execute(s, x_form(1, 8, 0, 58)) == StepResult::Executed, "CNTLZD handles zero");
    check(s.gpr[8] == 64, "CNTLZD returns 64 for zero");

    // RFI restores the saved execution context and resumes at SRR0.
    s.pc = 0x700;
    s.srr0 = 0x12345678;
    s.srr1 = 0x0000000000009030ULL;
    s.msr = 0;
    s.exception_pending = true;
    s.exception_vector = 0x700;
    const std::uint32_t rfi = (19U << 26U) | (50U << 1U);
    check(execute(s, rfi) == StepResult::Executed, "RFI executes");
    check(s.pc == 0x12345678 && s.msr == 0x9030,
          "RFI restores SRR0 and SRR1 without incrementing restored PC");
    check(!s.exception_pending && s.exception_vector == 0,
          "RFI clears pending exception state");

    // Xenon/PowerPC TLB maintenance is routed through the active memory bus.
    TlbMaintenanceContext tlb_context{};
    MemoryAccess tlb_bus{};
    tlb_bus.context = &tlb_context;
    tlb_bus.invalidate_translation_page = invalidate_test_translation;
    tlb_bus.flush_translation_cache = flush_test_translations;
    s.msr = 0U;
    s.gpr[7] = 0x12345ABCULL;
    check(execute(s, x_form(0U, 0U, 7U, 306U), {}, nullptr, &tlb_bus) ==
              StepResult::Executed &&
          tlb_context.page_invalidations == 1U &&
          tlb_context.invalidated_address == 0x12345ABCULL,
          "TLBIE invalidates the translation selected by RB through the memory bus");
    check(execute(s, x_form(0U, 0U, 0U, 370U), {}, nullptr, &tlb_bus) ==
              StepResult::Executed && tlb_context.full_flushes == 1U,
          "TLBIA flushes the translation cache through the memory bus");
    check(execute(s, x_form(0U, 0U, 0U, 566U), {}, nullptr, &tlb_bus) ==
              StepResult::Executed,
          "TLBSYNC executes as a synchronization barrier");
    s.msr = 0x4000U;
    const auto tlbie_calls_before_privilege = tlb_context.page_invalidations;
    check(execute(s, x_form(0U, 0U, 7U, 306U), {}, nullptr, &tlb_bus) ==
              StepResult::ProgramException &&
          tlb_context.page_invalidations == tlbie_calls_before_privilege,
          "TLBIE is privileged and does not invalidate in problem state");
    s.msr = 0U;
    check(execute(s, x_form(0U, 0U, 7U, 306U)) ==
              StepResult::UnsupportedInstruction,
          "TLBIE requires an attached memory-bus invalidation interface");

    // SPR and condition-register moves used by compiled PowerPC code.
    const auto encode_spr = [](unsigned rt, unsigned spr, unsigned xo) {
        return (31U << 26U) | (rt << 21U) | ((spr & 0x1FU) << 16U) |
               ((spr >> 5U) << 11U) | (xo << 1U);
    };
    // SDR1 is wired only to the explicitly experimental generic OEA HTAB bus.
    // The register is committed to CPU state only after the bus accepts it.
    s.reset(0x1680U);
    Sdr1WriteContext sdr1_context{};
    MemoryAccess sdr1_bus{};
    sdr1_bus.context = &sdr1_context;
    sdr1_bus.configure_hashed_page_table = configure_test_sdr1;
    s.gpr[6] = 0x00FF0000U;
    check(execute(s, encode_spr(6, 25, 467), {}, nullptr, &sdr1_bus) ==
              StepResult::Executed && s.sdr1 == 0x00FF0000U &&
          sdr1_context.calls == 1U && sdr1_context.value == 0x00FF0000U,
          "MTSPR SDR1 configures the attached OEA page-table adapter");
    check(execute(s, encode_spr(7, 25, 339)) == StepResult::Executed &&
          s.gpr[7] == 0x00FF0000U,
          "MFSPR SDR1 reads the committed page-table configuration");
    sdr1_context.result = onix360::memory::MemoryResult::OutOfRange;
    s.gpr[6] = 0x00FE0000U;
    check(execute(s, encode_spr(6, 25, 467), {}, nullptr, &sdr1_bus) ==
              StepResult::MemoryFault && s.sdr1 == 0x00FF0000U &&
          sdr1_context.calls == 2U,
          "rejected SDR1 configuration leaves the prior CPU register unchanged");
    s.msr = 0x4000U;
    check(execute(s, encode_spr(6, 25, 467), {}, nullptr, &sdr1_bus) ==
              StepResult::ProgramException && s.sdr1 == 0x00FF0000U &&
          sdr1_context.calls == 2U,
          "MTSPR SDR1 remains privileged and does not call the adapter in problem state");
    s.msr = 0U;
    check(execute(s, encode_spr(6, 25, 467)) == StepResult::UnsupportedInstruction &&
          s.sdr1 == 0x00FF0000U,
          "MTSPR SDR1 requires an attached page-table configuration interface");

    s.lr = 0x1122334455667788ULL;
    check(execute(s, encode_spr(4, 8, 339)) == StepResult::Executed, "MFSPR reads LR");
    check(s.gpr[4] == s.lr, "MFSPR copies LR to RT");
    s.ctr = 0x8877665544332211ULL;
    check(execute(s, encode_spr(5, 9, 339)) == StepResult::Executed, "MFSPR reads CTR");
    check(s.gpr[5] == s.ctr, "MFSPR copies CTR to RT");
    check(execute(s, encode_spr(16, 287, 339)) == StepResult::Executed &&
          s.gpr[16] == 0x00710000U,
          "MFSPR reads the Xenon PVR identification value");
    s.gpr[16] = 0xFFFFFFFFU;
    check(execute(s, encode_spr(16, 287, 467)) == StepResult::UnsupportedInstruction &&
          s.gpr[16] == 0xFFFFFFFFU,
          "MTSPR rejects writes to the read-only PVR");
    s.msr = 0x4000U;
    s.gpr[16] = 0xCAFEBABEU;
    check(execute(s, encode_spr(16, 287, 339)) == StepResult::ProgramException &&
          s.gpr[16] == 0xCAFEBABEU,
          "MFSPR PVR is privileged in problem state");
    s.msr = 0;
    s.gpr[6] = 0xAABBCCDDEEFF0011ULL;
    check(execute(s, encode_spr(6, 8, 467)) == StepResult::Executed, "MTSPR writes LR");
    check(s.lr == s.gpr[6], "MTSPR copies RS to LR");
    s.gpr[7] = 0x123456789ABCDEF0ULL;
    check(execute(s, encode_spr(7, 9, 467)) == StepResult::Executed, "MTSPR writes CTR");
    check(s.ctr == s.gpr[7], "MTSPR copies RS to CTR");
    // DSISR is SPR 18 and is privileged in problem state.
    s.dsisr = 0x02000000U;
    check(execute(s, encode_spr(9, 18, 339)) == StepResult::Executed &&
          s.gpr[9] == 0x02000000U, "MFSPR reads DSISR");
    s.gpr[8] = 0x08000000U;
    check(execute(s, encode_spr(8, 18, 467)) == StepResult::Executed &&
          s.dsisr == 0x08000000U, "MTSPR writes DSISR");
    s.msr = 0x4000U;
    s.gpr[9] = 0xCAFEBABEU;
    const auto protected_dsisr = s.dsisr;
    check(execute(s, encode_spr(9, 18, 339)) == StepResult::ProgramException &&
          s.gpr[9] == 0xCAFEBABEU,
          "MFSPR DSISR is privileged in problem state");
    check(execute(s, encode_spr(8, 18, 467)) == StepResult::ProgramException &&
          s.dsisr == protected_dsisr,
          "MTSPR DSISR is privileged in problem state");
    s.msr = 0;

    // DAR/SRR0/SRR1 are privileged Xenon-visible SPRs.
    s.dar = 0x12345678ABCDEF00ULL;
    s.srr0 = 0x0000000087654321ULL;
    s.srr1 = 0x0000000000009030ULL;
    check(execute(s, encode_spr(10, 19, 339)) == StepResult::Executed &&
          s.gpr[10] == s.dar, "MFSPR reads DAR");
    check(execute(s, encode_spr(11, 26, 339)) == StepResult::Executed &&
          s.gpr[11] == s.srr0, "MFSPR reads SRR0");
    check(execute(s, encode_spr(12, 27, 339)) == StepResult::Executed &&
          s.gpr[12] == s.srr1, "MFSPR reads SRR1");
    s.gpr[13] = 0xAABBCCDDEEFF0011ULL;
    s.gpr[14] = 0x1122334455667788ULL;
    s.gpr[15] = 0x8877665544332211ULL;
    check(execute(s, encode_spr(13, 19, 467)) == StepResult::Executed &&
          s.dar == s.gpr[13], "MTSPR writes DAR");
    check(execute(s, encode_spr(14, 26, 467)) == StepResult::Executed &&
          s.srr0 == s.gpr[14], "MTSPR writes SRR0");
    check(execute(s, encode_spr(15, 27, 467)) == StepResult::Executed &&
          s.srr1 == s.gpr[15], "MTSPR writes SRR1");
    s.msr = 0x4000U; // Problem state.
    s.gpr[10] = 0xCAFEBABEU;
    const auto protected_dar = s.dar;
    check(execute(s, encode_spr(10, 19, 339)) == StepResult::ProgramException &&
          s.gpr[10] == 0xCAFEBABEU,
          "MFSPR DAR is privileged and does not write RT in problem state");
    check(execute(s, encode_spr(10, 26, 339)) == StepResult::ProgramException &&
          execute(s, encode_spr(10, 27, 339)) == StepResult::ProgramException,
          "MFSPR SRR0 and SRR1 are privileged in problem state");
    check(execute(s, encode_spr(10, 19, 467)) == StepResult::ProgramException &&
          s.dar == protected_dar,
          "MTSPR DAR is privileged and leaves DAR unchanged in problem state");
    check(execute(s, encode_spr(10, 26, 467)) == StepResult::ProgramException &&
          execute(s, encode_spr(10, 27, 467)) == StepResult::ProgramException,
          "MTSPR SRR0 and SRR1 are privileged in problem state");
    s.msr = 0;
    s.cr = 0x12345678U;
    check(execute(s, (31U << 26U) | (8U << 21U) | (19U << 1U)) == StepResult::Executed,
          "MFCR executes");
    check(s.gpr[8] == 0x12345678U, "MFCR copies complete CR to RT");
    s.gpr[9] = 0xA5B6C7D8U;
    const std::uint32_t mtcrf_cr0_cr2 = (31U << 26U) | (9U << 21U) |
        (0xA0U << 12U) | (144U << 1U);
    check(execute(s, mtcrf_cr0_cr2) == StepResult::Executed, "MTCRF executes");
    if (!(s.condition_field(0) == 0xA && s.condition_field(2) == 0xB &&
          s.condition_field(1) == 0x2)) {
        std::cerr << "MTCRF actual CR=" << std::hex << s.cr
                  << " fields=" << static_cast<unsigned>(s.condition_field(0)) << ","
                  << static_cast<unsigned>(s.condition_field(1)) << ","
                  << static_cast<unsigned>(s.condition_field(2)) << std::dec << '\n';
        ++failures;
    }
    const auto unsupported_spr_pc = s.pc;
    check(execute(s, encode_spr(10, 268, 339)) == StepResult::UnsupportedInstruction,
          "MFSPR rejects unsupported SPR without fabricating a value");
    check(s.pc == unsupported_spr_pc, "unsupported MFSPR leaves PC unchanged");

    // Keep enough backing RAM for reservation-granule tests at offsets
    // 16 and 32; those stores must execute so the test measures invalidation,
    // not an unrelated out-of-range memory fault.
    std::array<std::uint8_t, 64> indexed_ram{
        0x12,0x34,0x56,0x78
    };
    const auto indexed = [](unsigned rt, unsigned ra, unsigned rb, unsigned xo, bool rc = false) {
        return (31U << 26U) | (rt << 21U) | (ra << 16U) |
               (rb << 11U) | (xo << 1U) | (rc ? 1U : 0U);
    };

    // Indexed byte/halfword loads and stores, including update variants.
    indexed_ram[4] = 0x80; indexed_ram[5] = 0x01;
    s.gpr[3] = 0; s.gpr[5] = 4;
    check(execute(s, indexed(9, 3, 5, 87), indexed_ram) == StepResult::Executed &&
          s.gpr[9] == 0x80U, "LBZX zero-extends indexed byte");
    check(execute(s, indexed(10, 3, 5, 279), indexed_ram) == StepResult::Executed &&
          s.gpr[10] == 0x8001U, "LHZX zero-extends indexed halfword");
    check(execute(s, indexed(11, 3, 5, 343), indexed_ram) == StepResult::Executed &&
          s.gpr[11] == 0xFFFFFFFFFFFF8001ULL, "LHAX sign-extends indexed halfword");
    s.gpr[12] = 0x5AU;
    check(execute(s, indexed(12, 3, 5, 215), indexed_ram) == StepResult::Executed &&
          indexed_ram[4] == 0x5A, "STBX stores indexed byte");
    s.gpr[12] = 0xBEEFU;
    check(execute(s, indexed(12, 3, 5, 407), indexed_ram) == StepResult::Executed &&
          indexed_ram[4] == 0xBE && indexed_ram[5] == 0xEF,
          "STHX stores indexed big-endian halfword");
    s.gpr[3] = 0; s.gpr[5] = 4;
    check(execute(s, indexed(13, 3, 5, 311), indexed_ram) == StepResult::Executed &&
          s.gpr[13] == 0xBEEFU && s.gpr[3] == 4U,
          "LHZUX loads halfword and updates RA");
    s.gpr[3] = 0; s.gpr[5] = 4;
    check(execute(s, indexed(14, 3, 5, 375), indexed_ram) == StepResult::Executed &&
          s.gpr[14] == 0xFFFFFFFFFFFFBEEFULL && s.gpr[3] == 4U,
          "LHAUX sign-extends and updates RA");
    s.gpr[3] = 0; s.gpr[5] = 4; s.gpr[12] = 0x1234U;
    check(execute(s, indexed(12, 3, 5, 439), indexed_ram) == StepResult::Executed &&
          indexed_ram[4] == 0x12 && indexed_ram[5] == 0x34 && s.gpr[3] == 4U,
          "STHUX stores and updates RA");
    s.gpr[3] = 0; s.gpr[5] = 4; s.gpr[12] = 0x66U;
    check(execute(s, indexed(12, 3, 5, 247), indexed_ram) == StepResult::Executed &&
          indexed_ram[4] == 0x66 && s.gpr[3] == 4U,
          "STBUX stores byte and updates RA");
    indexed_ram[4] = 0x12; indexed_ram[5] = 0x34;
    s.gpr[3] = 0; s.gpr[5] = 4;
    check(execute(s, indexed(15, 3, 5, 790), indexed_ram) == StepResult::Executed &&
          s.gpr[15] == 0x3412U, "LHBRX reverses indexed halfword byte order");
    s.gpr[3] = 0; s.gpr[5] = 4; s.gpr[16] = 0xABCDU;
    check(execute(s, indexed(16, 3, 5, 918), indexed_ram) == StepResult::Executed &&
          indexed_ram[4] == 0xCD && indexed_ram[5] == 0xAB,
          "STHBRX stores indexed halfword in reversed byte order");

    // Update-form indexed operations have architectural operand constraints:
    // RA cannot be zero, and an update load cannot overwrite its own base.
    s.reset(0x17A0U);
    s.gpr[6] = 0xCAFEBABEU;
    const auto invalid_update_load_pc = s.pc;
    check(execute(s, indexed(6, 0, 5, 55), indexed_ram) ==
              StepResult::UnsupportedInstruction &&
          s.pc == invalid_update_load_pc && s.gpr[6] == 0xCAFEBABEU,
          "LWZUX rejects RA=0 without changing destination or PC");

    s.reset(0x17A4U);
    s.gpr[6] = 0xF0000000U;
    const auto overlapping_update_load_pc = s.pc;
    check(execute(s, indexed(6, 6, 5, 311), indexed_ram) ==
              StepResult::UnsupportedInstruction &&
          s.pc == overlapping_update_load_pc && s.gpr[6] == 0xF0000000U,
          "LHZUX rejects RT=RA without changing base or PC");

    s.reset(0x17A8U);
    s.gpr[12] = 0xA1B2C3D4U;
    const auto invalid_update_store_pc = s.pc;
    const auto indexed_before_invalid_store = indexed_ram;
    check(execute(s, indexed(12, 0, 5, 183), indexed_ram) ==
              StepResult::UnsupportedInstruction &&
          s.pc == invalid_update_store_pc && s.gpr[12] == 0xA1B2C3D4U &&
          indexed_ram == indexed_before_invalid_store,
          "STWUX rejects RA=0 without modifying source, memory, or PC");

    s.reset(0x17ACU);
    s.gpr[3] = 0U;
    s.gpr[5] = 4U;
    s.gpr[12] = 0xBEEFU;
    check(execute(s, indexed(12, 3, 5, 439), indexed_ram) ==
              StepResult::Executed && s.gpr[3] == 4U,
          "STHUX permits a distinct source register and commits RA after store");


    // Halfword min/max instructions distinguish signed from unsigned lanes.
    s.vr[1].lane = {0x7FFF8000U, 0xFFFF0001U, 0x80007FFFU, 0x1234FEDCU};
    s.vr[2].lane = {0x0001FFFFU, 0x0001FFFFU, 0x7FFF8000U, 0xFEDC1234U};
    check(execute(s, vx_form(12, 1, 2, 194U)) == StepResult::Executed &&
          s.vr[12].lane == std::array<std::uint32_t,4>{0x00018000U,0x00010001U,0x7FFF7FFFU,0x12341234U},
          "VMX VMINUH compares unsigned halfword lanes");
    check(execute(s, vx_form(13, 1, 2, 450U)) == StepResult::Executed &&
          s.vr[13].lane == std::array<std::uint32_t,4>{0x00018000U,0xFFFFFFFFU,0x80008000U,0xFEDCFEDCU},
          "VMX VMINSH compares signed halfword lanes");
    check(execute(s, vx_form(14, 1, 2, 706U)) == StepResult::Executed &&
          s.vr[14].lane == std::array<std::uint32_t,4>{0x7FFFFFFFU,0xFFFFFFFFU,0x80008000U,0xFEDCFEDCU},
          "VMX VMAXUH compares unsigned halfword lanes");
    check(execute(s, vx_form(15, 1, 2, 962U)) == StepResult::Executed &&
          s.vr[15].lane == std::array<std::uint32_t,4>{0x7FFFFFFFU,0x00010001U,0x7FFF7FFFU,0x12341234U},
          "VMX VMAXSH compares signed halfword lanes");

    // Unsigned and signed saturating halfword operations.
    s.vr[1].lane = {0xFFFF0000U,0x7FFF8000U,0x00010002U,0xFFFF0001U};
    s.vr[2].lane = {0x00010001U,0x0001FFFFU,0xFFFF0003U,0x00010002U};
    s.vscr = 0U;
    check(execute(s, vx_form(18,1,2,576U)) == StepResult::Executed &&
          s.vr[18].lane == std::array<std::uint32_t,4>{
              0xFFFF0001U,0x8000FFFFU,0xFFFF0005U,0xFFFF0003U} &&
          (s.vscr & 1U) != 0U,
          "VMX VADDUHS saturates unsigned halfwords and sets VSCR[SAT]");
    s.vscr = 0U;
    check(execute(s, vx_form(19,1,2,1600U)) == StepResult::Executed &&
          s.vr[19].lane == std::array<std::uint32_t,4>{
              0xFFFE0000U,0x7FFE0000U,0x00000000U,0xFFFE0000U} &&
          (s.vscr & 1U) != 0U,
          "VMX VSUBUHS saturates unsigned halfword underflow");
    s.vr[1].lane = {0x7FFF8000U,0x4000C000U,0x7FFF0001U,0x8000FFFFU};
    s.vr[2].lane = {0x0001FFFFU,0x4000C000U,0x0001FFFFU,0xFFFF0001U};
    s.vscr = 0U;
    check(execute(s, vx_form(20,1,2,832U)) == StepResult::Executed &&
          s.vr[20].lane == std::array<std::uint32_t,4>{
              0x7FFF8000U,0x7FFF8000U,0x7FFF0000U,0x80000000U} &&
          (s.vscr & 1U) != 0U,
          "VMX VADDSHS saturates signed halfword sums");
    // Use a distinct RHS vector to force signed subtraction saturation.
    s.vr[2].lane = {0x0001FFFFU,0x4000C000U,0xFFFFFFFFU,0xFFFF0001U};
    s.vscr = 0U;
    check(execute(s, vx_form(21,1,2,1856U)) == StepResult::Executed &&
          s.vr[21].lane == std::array<std::uint32_t,4>{
              0x7FFE8001U,0x00000000U,0x7FFF0002U,0x8001FFFEU} &&
          (s.vscr & 1U) != 0U,
          "VMX VSUBSHS saturates signed halfword differences");

    // Signed and unsigned saturating word operations.
    s.vr[1].lane = {0x7FFFFFFFU,0x80000000U,0x00000064U,0xFFFFFF9CU};
    s.vr[2].lane = {0x00000001U,0xFFFFFFFFU,0x000000C8U,0xFFFFFFCEU};
    s.vscr = 0U;
    check(execute(s, vx_form(29,1,2,896U)) == StepResult::Executed &&
          s.vr[29].lane == std::array<std::uint32_t,4>{
              0x7FFFFFFFU,0x80000000U,0x0000012CU,0xFFFFFF6AU} &&
          (s.vscr & 1U) != 0U,
          "VMX VADDSWS saturates signed word overflow");
    s.vr[2].lane = {0xFFFFFFFFU,0x00000001U,0xFFFFFF38U,0x00000032U};
    s.vscr = 0U;
    check(execute(s, vx_form(30,1,2,1920U)) == StepResult::Executed &&
          s.vr[30].lane == std::array<std::uint32_t,4>{
              0x7FFFFFFFU,0x80000000U,0x0000012CU,0xFFFFFF6AU} &&
          (s.vscr & 1U) != 0U,
          "VMX VSUBSWS saturates signed word overflow");
    s.vr[1].lane = {0xFFFFFFFFU,0x00000000U,0x00000064U,0x00000001U};
    s.vr[2].lane = {0x00000001U,0x00000001U,0x000000C8U,0x00000002U};
    s.vscr = 0U;
    check(execute(s, vx_form(31,1,2,640U)) == StepResult::Executed &&
          s.vr[31].lane == std::array<std::uint32_t,4>{
              0xFFFFFFFFU,0x00000001U,0x0000012CU,0x00000003U} &&
          (s.vscr & 1U) != 0U,
          "VMX VADDUWS saturates unsigned word overflow");
    s.vr[1].lane = {0x00000000U,0xFFFFFFFFU,0x00000064U,0x00000001U};
    s.vr[2].lane = {0x00000001U,0x00000001U,0x000000C8U,0x00000002U};
    s.vscr = 0U;
    check(execute(s, vx_form(17,1,2,1664U)) == StepResult::Executed &&
          s.vr[17].lane == std::array<std::uint32_t,4>{
              0x00000000U,0xFFFFFFFEU,0x00000000U,0x00000000U} &&
          (s.vscr & 1U) != 0U,
          "VMX VSUBUWS saturates unsigned word underflow");

    // Saturating byte arithmetic and sticky VSCR[SAT].
    s.vr[1].lane = {0xFF010203U, 0xFEFF0001U, 0x01020304U, 0xF0F0F0F0U};
    s.vr[2].lane = {0x0102FE04U, 0x020101FFU, 0x01020304U, 0x10101010U};
    s.vscr = 0U;
    check(execute(s, vx_form(22, 1, 2, 512U)) == StepResult::Executed &&
          s.vr[22].lane == std::array<std::uint32_t,4>{
              0xFF03FF07U,0xFFFF01FFU,0x02040608U,0xFFFFFFFFU} &&
          (s.vscr & 1U) != 0U,
          "VMX VADDUBS saturates unsigned bytes and sets VSCR[SAT]");
    s.vr[1].lane = {0x000102FFU, 0xFF010203U, 0x807F0001U, 0x01020304U};
    s.vr[2].lane = {0x01010001U, 0x01020304U, 0x01010002U, 0x01020304U};
    check(execute(s, vx_form(23, 1, 2, 1536U)) == StepResult::Executed &&
          s.vr[23].lane == std::array<std::uint32_t,4>{
              0x000002FEU,0xFE000000U,0x7F7E0000U,0x00000000U} &&
          (s.vscr & 1U) != 0U,
          "VMX VSUBUBS clamps unsigned underflow and preserves sticky VSCR[SAT]");
    s.vr[1].lane = {0x7F80FE01U, 0x01020304U, 0x807F0001U, 0x10203040U};
    s.vr[2].lane = {0x0101FF01U, 0xFFFE0102U, 0x80FF0001U, 0x01020304U};
    s.vscr = 0U;
    check(execute(s, vx_form(24, 1, 2, 768U)) == StepResult::Executed &&
          s.vr[24].lane == std::array<std::uint32_t,4>{
              0x7F81FD02U,0x00000406U,0x807E0002U,0x11223344U} &&
          (s.vscr & 1U) != 0U,
          "VMX VADDSBS clamps signed byte overflow and underflow");
    s.vr[1].lane = {0x807F0102U, 0x7F80FF00U, 0x10203040U, 0x00000000U};
    s.vr[2].lane = {0x0101FF01U, 0xFF0101FFU, 0x01020304U, 0x00000000U};
    s.vscr = 0U;
    check(execute(s, vx_form(25, 1, 2, 1792U)) == StepResult::Executed &&
          s.vr[25].lane == std::array<std::uint32_t,4>{
              0x807E0201U,0x7F80FE01U,0x0F1E2D3CU,0x00000000U} &&
          (s.vscr & 1U) != 0U,
          "VMX VSUBSBS clamps signed byte overflow and underflow");
    s.vr[26].lane = {0xFFFFFFFFU,0xFFFFFFFFU,0xFFFFFFFFU,0x00000001U};
    check(execute(s, vx_form(27, 0, 26, 1604U)) == StepResult::Executed &&
          s.vscr == 1U, "VMX MTVSCR writes and can clear VSCR[SAT]");
    check(execute(s, vx_form(28, 0, 0, 1540U)) == StepResult::Executed &&
          s.vr[28].lane == std::array<std::uint32_t,4>{0U,0U,0U,1U},
          "VMX MFVSCR right-justifies VSCR in the destination vector");
    s.vr[26].lane[3] = 0U;
    check(execute(s, vx_form(27, 0, 26, 1604U)) == StepResult::Executed &&
          s.vscr == 0U, "VMX MTVSCR clears sticky VSCR[SAT]");

    // VX-form VMX arithmetic: opcode extension includes its low bit.
    s.vr[1].lane = {0xFF01FE02U, 0xFFFFFFFFU, 0xFFFF0001U, 0x3F800000U};
    s.vr[2].lane = {0x01020304U, 0x00000002U, 0x00020003U, 0x40000000U};
    check(execute(s, vx_form(3, 1, 2, 0)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0x00030106U, "VMX VADDUBM wraps each byte independently");
    check(execute(s, vx_form(3, 1, 2, 64)) == StepResult::Executed &&
          s.vr[3].lane[2] == 0x00010004U, "VMX VADDUHM wraps each halfword independently");
    check(execute(s, vx_form(3, 1, 2, 128)) == StepResult::Executed &&
          s.vr[3].lane[1] == 1U, "VMX VADDUWM wraps 32-bit lanes");
    check(execute(s, vx_form(3, 1, 2, 1024)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0xFEFFFBFEU, "VMX VSUBUBM uses the 11-bit opcode field");
    check(execute(s, vx_form(3, 1, 2, 10)) == StepResult::Executed &&
          std::bit_cast<float>(s.vr[3].lane[3]) == 3.0F, "VMX VADDFP adds four float lanes");
    check(execute(s, vx_form(3, 1, 2, 1028)) == StepResult::Executed &&
          s.vr[3].lane[0] == (0xFF01FE02U & 0x01020304U), "VMX VAND executes");
    check(execute(s, vx_form(3, 1, 2, 1220)) == StepResult::Executed &&
          s.vr[3].lane[0] == (0xFF01FE02U ^ 0x01020304U), "VMX VXOR executes");
    check(execute(s, vx_form(3, 1, 2, 1156)) == StepResult::Executed &&
          s.vr[3].lane[0] == (0xFF01FE02U | 0x01020304U), "VMX VOR executes");
    s.vr[1].lane = {0x80000001U, 0x12345678U, 0xFFFFFFFFU, 0x40000000U};
    s.vr[2].lane = {1U, 4U, 31U, 2U};
    check(execute(s, vx_form(9, 1, 2, 452U)) == StepResult::Executed &&
          s.vr[9].lane[0] == 0x00000002U &&
          s.vr[9].lane[1] == 0x23456780U &&
          s.vr[9].lane[2] == 0x80000000U,
          "VMX VSLW shifts each word left by the low five bits of its count");
    check(execute(s, vx_form(10, 1, 2, 708U)) == StepResult::Executed &&
          s.vr[10].lane[0] == 0x40000000U &&
          s.vr[10].lane[1] == 0x01234567U,
          "VMX VSRW performs logical word shifts");
    check(execute(s, vx_form(11, 1, 2, 964U)) == StepResult::Executed &&
          std::bit_cast<std::int32_t>(s.vr[11].lane[0]) == -1073741824 &&
          std::bit_cast<std::int32_t>(s.vr[11].lane[1]) == 0x01234567,
          "VMX VSRAW performs arithmetic signed word shifts");

    s.vr[1].lane = {
        std::bit_cast<std::uint32_t>(1.5F),
        std::bit_cast<std::uint32_t>(-2.0F),
        std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN()),
        std::bit_cast<std::uint32_t>(4.0F)};
    s.vr[2].lane = {
        std::bit_cast<std::uint32_t>(2.5F),
        std::bit_cast<std::uint32_t>(-3.0F),
        std::bit_cast<std::uint32_t>(1.0F),
        std::bit_cast<std::uint32_t>(-4.0F)};
    check(execute(s, vx_form(7, 1, 2, 1034U)) == StepResult::Executed &&
          std::bit_cast<float>(s.vr[7].lane[0]) == 2.5F &&
          std::bit_cast<float>(s.vr[7].lane[1]) == -2.0F,
          "VMX VMAXFP selects the larger value in each lane");
    check(execute(s, vx_form(8, 1, 2, 1098U)) == StepResult::Executed &&
          std::bit_cast<float>(s.vr[8].lane[0]) == 1.5F &&
          std::bit_cast<float>(s.vr[8].lane[1]) == -3.0F,
          "VMX VMINFP selects the smaller value in each lane");

    s.vr[1].lane = {
        std::bit_cast<std::uint32_t>(4.0F),
        std::bit_cast<std::uint32_t>(16.0F),
        std::bit_cast<std::uint32_t>(0.25F),
        std::bit_cast<std::uint32_t>(-4.0F)};
    check(execute(s, vx_form(5, 1, 0, 266U)) == StepResult::Executed &&
          std::fabs(std::bit_cast<float>(s.vr[5].lane[0]) - 0.25F) < 1.0e-6F &&
          std::fabs(std::bit_cast<float>(s.vr[5].lane[1]) - 0.0625F) < 1.0e-6F,
          "VMX VREFP computes per-lane reciprocal estimates");
    check(execute(s, vx_form(6, 1, 0, 330U)) == StepResult::Executed &&
          std::fabs(std::bit_cast<float>(s.vr[6].lane[0]) - 0.5F) < 1.0e-6F &&
          std::fabs(std::bit_cast<float>(s.vr[6].lane[1]) - 0.25F) < 1.0e-6F &&
          std::isnan(std::bit_cast<float>(s.vr[6].lane[3])),
          "VMX VRSQRTEFP computes reciprocal square roots and NaN for negative lanes");
    s.vr[1].lane = {0xAAAAAAAAU, 0x00000000U, 0xFFFFFFFFU, 0x12345678U};
    s.vr[2].lane = {0x55555555U, 0xFFFFFFFFU, 0x00000000U, 0x87654321U};
    s.vr[4].lane = {0xF0F0F0F0U, 0xAAAAAAAAU, 0x55555555U, 0xFFFF0000U};
    const std::uint32_t vsel = (4U << 26U) | (3U << 21U) |
        (1U << 16U) | (2U << 11U) | (4U << 6U) | 42U;
    check(execute(s, vsel) == StepResult::Executed,
          "VMX VSEL executes with its third vector operand");
    check(s.vr[3].lane == std::array<std::uint32_t,4>{
              0x5A5A5A5AU, 0xAAAAAAAAU, 0xAAAAAAAAU, 0x87655678U},
          "VMX VSEL selects each bit from VA or VB using VC");
    s.vr[1].lane = {0x00010203U, 0x04050607U, 0x08090A0BU, 0x0C0D0E0FU};
    s.vr[2].lane = {0x10111213U, 0x14151617U, 0x18191A1BU, 0x1C1D1E1FU};
    s.vr[4].lane = {0x000F101FU, 0x010E111EU, 0x020D121DU, 0x030C131CU};
    const std::uint32_t vperm = (4U << 26U) | (3U << 21U) |
        (1U << 16U) | (2U << 11U) | (4U << 6U) | 43U;
    check(execute(s, vperm) == StepResult::Executed,
          "VMX VPERM executes with VA, VB and VC");
    check(s.vr[3].lane == std::array<std::uint32_t,4>{
              0x000F101FU, 0x010E111EU, 0x020D121DU, 0x030C131CU},
          "VMX VPERM selects bytes across concatenated VA and VB");
    s.vr[1].lane = {0xFF0180FEU, 0x80000001U, 0xFFFFFFFFU, 0x7FFFFFFFU};
    s.vr[2].lane = {0x0102FF7FU, 0x7FFFFFFFU, 0x00000000U, 0x80000000U};
    check(execute(s, vx_form(3, 1, 2, 2)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0x0101807FU, "VMX VMINUB compares each byte as unsigned");
    check(execute(s, vx_form(3, 1, 2, 258)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0xFF0180FEU, "VMX VMINSB compares each byte as signed");
    check(execute(s, vx_form(3, 1, 2, 130)) == StepResult::Executed &&
          s.vr[3].lane[1] == 0x7FFFFFFFU &&
          s.vr[3].lane[2] == 0U, "VMX VMINUW compares 32-bit lanes as unsigned");
    s.vr[1].lane = {0x01020304U, 0x00020004U, 0x11223344U, 0xAABBCCDDU};
    s.vr[2].lane = {0x01090304U, 0x00020005U, 0x11223344U, 0xAABBCC00U};
    check(execute(s, vx_form(3, 1, 2, 6U)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0xFF00FFFFU,
          "VMX VCMPEQUB returns byte masks for equal elements");
    check(execute(s, vx_form(4, 1, 2, 70U)) == StepResult::Executed &&
          s.vr[4].lane[1] == 0xFFFF0000U,
          "VMX VCMPEQUH returns halfword masks for equal elements");
    check(execute(s, vx_form(5, 1, 2, 134U)) == StepResult::Executed &&
          s.vr[5].lane[2] == 0xFFFFFFFFU &&
          s.vr[5].lane[3] == 0U,
          "VMX VCMPEQUW returns word masks for equal elements");
    s.vr[1].lane = {0xFF000201U, 0x0002FF04U, 0x80000002U, 0x7FFFFFFFU};
    s.vr[2].lane = {0x01010001U, 0x00010005U, 0x7FFFFFFFU, 0x80000000U};
    check(execute(s, vx_form(6, 1, 2, 518U)) == StepResult::Executed &&
          s.vr[6].lane[0] == 0xFF00FF00U,
          "VMX VCMPGTUB compares unsigned byte lanes");
    check(execute(s, vx_form(7, 1, 2, 774U)) == StepResult::Executed &&
          s.vr[7].lane[0] == 0x0000FF00U,
          "VMX VCMPGTSB compares signed byte lanes");
    check(execute(s, vx_form(8, 1, 2, 838U)) == StepResult::Executed &&
          s.vr[8].lane[1] == 0xFFFF0000U,
          "VMX VCMPGTSH compares signed halfword lanes");
    check(execute(s, vx_form(9, 1, 2, 646U)) == StepResult::Executed &&
          s.vr[9].lane[2] == 0xFFFFFFFFU,
          "VMX VCMPGTUW compares unsigned word lanes");
    check(execute(s, vx_form(10, 1, 2, 902U)) == StepResult::Executed &&
          s.vr[10].lane[2] == 0U && s.vr[10].lane[3] == 0xFFFFFFFFU,
          "VMX VCMPGTSW compares signed word lanes");
    s.vr[1].lane = {1U, 2U, 3U, 4U};
    s.vr[2].lane = {1U, 2U, 3U, 4U};
    check(execute(s, vx_form(20, 1, 2, 134U, true)) == StepResult::Executed &&
          s.condition_field(6) == 0x8U,
          "VMX compare record sets CR6 when every element matches");
    s.vr[2].lane = {5U, 6U, 7U, 8U};
    check(execute(s, vx_form(20, 1, 2, 134U, true)) == StepResult::Executed &&
          s.condition_field(6) == 0x2U,
          "VMX compare record sets CR6 when no element matches");
    s.vr[2].lane = {1U, 6U, 3U, 8U};
    check(execute(s, vx_form(20, 1, 2, 134U, true)) == StepResult::Executed &&
          s.condition_field(6) == 0x0U,
          "VMX compare record clears CR6 result bits for mixed element results");
    s.vr[1].lane = {std::bit_cast<std::uint32_t>(1.0F),
                    std::bit_cast<std::uint32_t>(2.0F),
                    std::bit_cast<std::uint32_t>(-1.0F),
                    std::bit_cast<std::uint32_t>(0.0F)};
    s.vr[2].lane = {std::bit_cast<std::uint32_t>(1.0F),
                    std::bit_cast<std::uint32_t>(1.0F),
                    std::bit_cast<std::uint32_t>(-2.0F),
                    std::bit_cast<std::uint32_t>(0.0F)};
    check(execute(s, vx_form(11, 1, 2, 198U)) == StepResult::Executed &&
          s.vr[11].lane == std::array<std::uint32_t,4>{
              0xFFFFFFFFU, 0U, 0U, 0xFFFFFFFFU},
          "VMX VCMPEQFP compares floating-point lanes");
    check(execute(s, vx_form(12, 1, 2, 454U)) == StepResult::Executed &&
          s.vr[12].lane == std::array<std::uint32_t,4>{
              0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU},
          "VMX VCMPGEFP compares floating-point lanes");
    check(execute(s, vx_form(13, 1, 2, 710U)) == StepResult::Executed &&
          s.vr[13].lane == std::array<std::uint32_t,4>{
              0U, 0xFFFFFFFFU, 0xFFFFFFFFU, 0U},
          "VMX VCMPGTFP compares floating-point lanes");
    s.vr[1].lane = {0x10203040U, 0x50607080U, 0x90A0B0C0U, 0xD0E0F001U};
    check(execute(s, vx_form(17, 1U, 3U, 524U)) == StepResult::Executed &&
          s.vr[17].lane == std::array<std::uint32_t,4>{
              0x40404040U, 0x40404040U, 0x40404040U, 0x40404040U},
          "VMX VSPLTB broadcasts the selected byte");
    check(execute(s, vx_form(18, 1U, 5U, 588U)) == StepResult::Executed &&
          s.vr[18].lane == std::array<std::uint32_t,4>{
              0xB0C0B0C0U, 0xB0C0B0C0U, 0xB0C0B0C0U, 0xB0C0B0C0U},
          "VMX VSPLTH broadcasts the selected halfword");
    check(execute(s, vx_form(19, 1U, 2U, 652U)) == StepResult::Executed &&
          s.vr[19].lane == std::array<std::uint32_t,4>{
              0x90A0B0C0U, 0x90A0B0C0U, 0x90A0B0C0U, 0x90A0B0C0U},
          "VMX VSPLTW broadcasts the selected word");
    check(execute(s, vx_form(14, 0x1EU, 0U, 780U)) == StepResult::Executed &&
          s.vr[14].lane == std::array<std::uint32_t,4>{
              0xFEFEFEFEU, 0xFEFEFEFEU, 0xFEFEFEFEU, 0xFEFEFEFEU},
          "VMX VSPLTISB broadcasts a signed byte immediate");
    check(execute(s, vx_form(15, 0x11U, 0U, 844U)) == StepResult::Executed &&
          s.vr[15].lane == std::array<std::uint32_t,4>{
              0xFFF1FFF1U, 0xFFF1FFF1U, 0xFFF1FFF1U, 0xFFF1FFF1U},
          "VMX VSPLTISH broadcasts a signed halfword immediate");
    check(execute(s, vx_form(16, 0x1FU, 0U, 908U)) == StepResult::Executed &&
          s.vr[16].lane == std::array<std::uint32_t,4>{
              0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU},
          "VMX VSPLTISW broadcasts a signed word immediate");
    s.vr[1].lane = {0x01030507U, 0x00020004U, 0x00000002U, 0xFEFCFAF8U};
    s.vr[2].lane = {0x02040608U, 0x00040006U, 0x00000004U, 0x00020406U};
    check(execute(s, vx_form(3, 1, 2, 4)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0x02040608U,
          "VMX VAVGUB rounds unsigned byte averages upward");
    check(execute(s, vx_form(3, 1, 2, 68)) == StepResult::Executed &&
          s.vr[3].lane[1] == 0x00030005U,
          "VMX VAVGUH rounds unsigned halfword averages upward");
    check(execute(s, vx_form(3, 1, 2, 132)) == StepResult::Executed &&
          s.vr[3].lane[2] == 0x00000003U,
          "VMX VAVGUW rounds unsigned word averages upward");
    check(execute(s, vx_form(3, 1, 2, 260)) == StepResult::Executed &&
          s.vr[3].lane[3] == 0xFFFFFFFFU,
          "VMX VAVGSB rounds signed byte averages toward positive infinity");
    s.vr[1].lane[1] = 0xFFFEFFFCU;
    s.vr[2].lane[1] = 0x00020004U;
    check(execute(s, vx_form(3, 1, 2, 324)) == StepResult::Executed &&
          s.vr[3].lane[1] == 0U,
          "VMX VAVGSH handles negative and positive halfword lanes");
    s.vr[1].lane[2] = 0xFFFFFFFEU;
    s.vr[2].lane[2] = 0U;
    check(execute(s, vx_form(3, 1, 2, 388)) == StepResult::Executed &&
          s.vr[3].lane[2] == 0xFFFFFFFFU,
          "VMX VAVGSW rounds negative odd word averages correctly");
    s.vr[1].lane = {0xFF0180FEU, 0x80000001U, 0xFFFFFFFFU, 0x7FFFFFFFU};
    s.vr[2].lane = {0x0102FF7FU, 0x7FFFFFFFU, 0x00000000U, 0x80000000U};
    check(execute(s, vx_form(3, 1, 2, 386)) == StepResult::Executed &&
          s.vr[3].lane[0] == 0xFF0180FEU &&
          s.vr[3].lane[1] == 0x80000001U &&
          s.vr[3].lane[3] == 0x80000000U, "VMX VMINSW compares 32-bit lanes as signed");
    std::array<std::uint8_t, 32> vector_ram{
        0x01,0x23,0x45,0x67, 0x89,0xAB,0xCD,0xEF,
        0x10,0x32,0x54,0x76, 0x98,0xBA,0xDC,0xFE,
        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0
    };
    s.gpr[5] = 3;
    check(execute(s, indexed(10, 0, 5, 103), vector_ram) == StepResult::Executed &&
          s.vr[10].lane == std::array<std::uint32_t,4>{
              0x01234567U,0x89ABCDEFU,0x10325476U,0x98BADCFEU},
          "LVX loads aligned 128-bit vector in big-endian lane order");
    s.vr[11].lane = {0x11223344U,0x55667788U,0x99AABBCCU,0xDDEEFF00U};
    s.gpr[5] = 19;
    check(execute(s, indexed(11, 0, 5, 231), vector_ram) == StepResult::Executed,
          "STVX stores aligned 128-bit vector");
    check(vector_ram[16] == 0x11 && vector_ram[19] == 0x44 &&
          vector_ram[20] == 0x55 && vector_ram[23] == 0x88 &&
          vector_ram[24] == 0x99 && vector_ram[27] == 0xCC &&
          vector_ram[28] == 0xDD && vector_ram[31] == 0x00,
          "STVX writes four big-endian vector lanes");
    check(execute(s, indexed(12, 0, 5, 359), vector_ram) == StepResult::Executed &&
          s.vr[12].lane == s.vr[11].lane, "LVXL loads vector from aligned block");
    s.gpr[5] = 32;
    check(execute(s, indexed(12, 0, 5, 103), vector_ram) == StepResult::MemoryFault,
          "LVX reports vector read beyond memory");


    // LMW/STMW: complete big-endian register-window transfers.
    std::array<std::uint8_t, 16> multiple_ram{
        0x11,0x22,0x33,0x44, 0x55,0x66,0x77,0x88,
        0x99,0xAA,0xBB,0xCC, 0xDD,0xEE,0xF0,0x01
    };
    s.reset(0x2000);
    check(execute(s, d_form(46, 28, 0, 0), multiple_ram) == StepResult::Executed,
          "LMW loads GPR28 through GPR31");
    check(s.gpr[28] == 0x11223344U && s.gpr[29] == 0x55667788U &&
          s.gpr[30] == 0x99AABBCCU && s.gpr[31] == 0xDDEEF001U,
          "LMW loads all registers in big-endian order");
    s.gpr[28] = 0x01020304U; s.gpr[29] = 0x11223344U;
    s.gpr[30] = 0x55667788U; s.gpr[31] = 0x99AABBCCU;
    check(execute(s, d_form(47, 28, 0, 0), multiple_ram) == StepResult::Executed,
          "STMW stores GPR28 through GPR31");
    check(multiple_ram[0] == 0x01 && multiple_ram[3] == 0x04 &&
          multiple_ram[4] == 0x11 && multiple_ram[7] == 0x44 &&
          multiple_ram[8] == 0x55 && multiple_ram[11] == 0x88 &&
          multiple_ram[12] == 0x99 && multiple_ram[15] == 0xCC,
          "STMW writes all registers in big-endian order");
    const auto multiple_fault_pc = s.pc;
    check(execute(s, d_form(46, 28, 0, 1), multiple_ram) == StepResult::AlignmentFault,
          "LMW rejects unaligned address");
    check(s.pc == multiple_fault_pc, "unaligned LMW leaves PC unchanged");
    std::array<std::uint8_t, 8> short_multiple_ram{};
    check(execute(s, d_form(46, 28, 0, 0), short_multiple_ram) == StepResult::MemoryFault,
          "LMW reports incomplete memory range");

    // RT=31 is the one-register boundary case for both opcodes.
    s.reset(0x2040);
    check(execute(s, d_form(46, 31, 0, 12), multiple_ram) == StepResult::Executed &&
          s.gpr[31] == 0x99AABBCCU,
          "LMW with RT=31 loads the final GPR only");
    s.gpr[31] = 0xCAFEBABEU;
    check(execute(s, d_form(47, 31, 0, 12), multiple_ram) == StepResult::Executed &&
          multiple_ram[12] == 0xCA && multiple_ram[13] == 0xFE &&
          multiple_ram[14] == 0xBA && multiple_ram[15] == 0xBE,
          "STMW with RS=31 stores the final GPR only");

    // Indexed loads/stores: XO 23 is LWZX; XO 20 is LWARX.
    s.reset(0x3000);
    s.gpr[3] = 0; s.gpr[5] = 0;
    check(execute(s, indexed(6, 3, 5, 23), indexed_ram) == StepResult::Executed &&
          s.gpr[6] == 0x12345678U, "LWZX reads indexed word");
    check(execute(s, indexed(7, 3, 5, 20), indexed_ram) == StepResult::Executed &&
          s.gpr[7] == 0x12345678U && s.reservation_valid,
          "LWARX loads word and establishes reservation");
    s.gpr[7] = 0xA1B2C3D4U;
    check(execute(s, indexed(7, 3, 5, 150, true), indexed_ram) == StepResult::Executed,
          "STWCX executes with Rc set");
    check(indexed_ram[0] == 0xA1 && indexed_ram[1] == 0xB2 &&
          indexed_ram[2] == 0xC3 && indexed_ram[3] == 0xD4 &&
          s.condition_field(0) == 0x2 && !s.reservation_valid,
          "STWCX stores when reservation matches and sets CR0 EQ");
    s.gpr[7] = 0x55667788U;
    check(execute(s, indexed(7, 3, 5, 150, true), indexed_ram) == StepResult::Executed,
          "STWCX without reservation completes as failed conditional store");
    check(indexed_ram[0] == 0xA1 && s.condition_field(0) == 0,
          "failed STWCX does not modify memory and clears CR0 EQ");
    check(execute(s, indexed(7, 3, 5, 20), indexed_ram) == StepResult::Executed,
          "LWARX can establish a new reservation");
    const std::array<std::uint8_t, 2> adjacent_before{indexed_ram[4], indexed_ram[5]};
    s.gpr[5] = 4; s.gpr[7] = 0xCAFEBABEU;
    check(execute(s, indexed(7, 3, 5, 150, true), indexed_ram) == StepResult::Executed &&
          s.condition_field(0) == 0 && indexed_ram[4] == adjacent_before[0] &&
          indexed_ram[5] == adjacent_before[1],
          "STWCX at a different word fails without modifying adjacent memory");
    s.gpr[5] = 0;
    check(execute(s, indexed(7, 3, 5, 20), indexed_ram) == StepResult::Executed,
          "LWARX restores reservation at exact word address");
    s.gpr[8] = 0xDEADBEEFU;
    check(execute(s, d_form(36, 8, 3, 4), indexed_ram) == StepResult::Executed,
          "ordinary store executes while reservation is active");
    check(!s.reservation_valid, "overlapping ordinary store invalidates reservation");

    // Reservation invalidation is based on the architectural 32-byte
    // granule, not exact byte overlap.
    s.reset(0x3050);
    s.gpr[3] = 0; s.gpr[5] = 0;
    check(execute(s, indexed(7, 3, 5, 20), indexed_ram) == StepResult::Executed,
          "LWARX establishes reservation before granule-boundary checks");
    s.gpr[8] = 0xCAFEBABEU;
    check(execute(s, d_form(36, 8, 3, 16), indexed_ram) == StepResult::Executed &&
          !s.reservation_valid,
          "ordinary store elsewhere in the same 32-byte granule invalidates reservation");

    s.reset(0x3060);
    s.gpr[3] = 0; s.gpr[5] = 0;
    check(execute(s, indexed(7, 3, 5, 20), indexed_ram) == StepResult::Executed,
          "LWARX establishes reservation before unrelated-granule store");
    s.gpr[8] = 0x10203040U;
    check(execute(s, d_form(36, 8, 3, 32), indexed_ram) == StepResult::Executed &&
          s.reservation_valid,
          "ordinary store in a different 32-byte granule preserves reservation");

    s.reset(0x3070);
    s.gpr[3] = 0; s.gpr[5] = 0;
    check(execute(s, indexed(7, 3, 5, 20), indexed_ram) == StepResult::Executed,
          "LWARX establishes reservation before failed write");
    s.gpr[8] = 0x55667788U;
    const auto failed_store = execute(s, d_form(36, 8, 3, 0),
                                      std::span<std::uint8_t>{});
    check(failed_store == StepResult::MemoryFault && s.reservation_valid,
          "failed ordinary store does not invalidate reservation");


    // External writes are detected through the translated physical granule token,
    // even when the interpreter's local write wrapper did not observe the write.
    {
        ReservationTokenContext token_context{};
        const MemoryAccess token_bus{&token_context, nullptr, nullptr, nullptr,
                                     &reservation_token};
        std::array<std::uint8_t, 64> token_ram{};
        s.reset(0x30E0U);
        s.gpr[3] = 0U; s.gpr[5] = 0U;
        check(execute(s, indexed(7, 3, 5, 20), token_ram, nullptr,
                      &token_bus) == StepResult::Executed &&
              s.reservation_physical_valid &&
              s.reservation_physical_address == 0x2000U &&
              s.reservation_page_epoch == 3U && s.reservation_generation == 7U,
              "LWARX captures translated physical granule and generation token");
        s.gpr[7] = 0x01020304U;
        check(execute(s, indexed(7, 3, 5, 150, true), token_ram, nullptr,
                      &token_bus) == StepResult::Executed &&
              s.condition_field(0) == 0x2U &&
              token_ram[0] == 0x01U && token_ram[3] == 0x04U,
              "STWCX succeeds when physical reservation identity and generation remain unchanged");
        // Isolate the failed conditional store from the preceding
        // successful STWCX payload; a rejected store must preserve these
        // zero bytes rather than undo an earlier successful transaction.
        std::fill(token_ram.begin(), token_ram.end(), 0U);
        token_context.generation++;
        s.gpr[7] = 0xAABBCCDDU;
        check(execute(s, indexed(7, 3, 5, 150, true), token_ram, nullptr,
                      &token_bus) == StepResult::Executed &&
              s.condition_field(0) == 0U && token_ram[0] == 0U,
              "STWCX fails after an external physical write changes reservation generation");

        token_context.generation = 9U;
        token_context.page_epoch = 4U;
        token_context.physical_base = 0x3000U;
        s.reset(0x30E4U);
        s.gpr[3] = 0U; s.gpr[5] = 0U;
        check(execute(s, indexed(7, 3, 5, 20), token_ram, nullptr,
                      &token_bus) == StepResult::Executed,
              "LWARX captures a new physical reservation identity");
        token_context.physical_base = 0x3020U;
        s.gpr[7] = 0x11223344U;
        check(execute(s, indexed(7, 3, 5, 150, true), token_ram, nullptr,
                      &token_bus) == StepResult::Executed &&
              s.condition_field(0) == 0U && token_ram[0] == 0U,
              "STWCX rejects a changed physical reservation granule even at the same effective address");
    }

    // 64-bit reservation instructions use the same 32-byte reservation granule.
    s.reset(0x3100);
    s.gpr[3] = 8; s.gpr[5] = 0;
    indexed_ram[8] = 0x01; indexed_ram[9] = 0x23;
    indexed_ram[10] = 0x45; indexed_ram[11] = 0x67;
    indexed_ram[12] = 0x89; indexed_ram[13] = 0xAB;
    indexed_ram[14] = 0xCD; indexed_ram[15] = 0xEF;
    check(execute(s, indexed(6, 3, 5, 84), indexed_ram) == StepResult::Executed &&
          s.gpr[6] == 0x0123456789ABCDEFULL && s.reservation_valid &&
          s.reservation_address == 8U,
          "LDARX loads a big-endian doubleword and establishes reservation");
    s.gpr[7] = 0xFEDCBA9876543210ULL;
    check(execute(s, indexed(7, 3, 5, 214, true), indexed_ram) == StepResult::Executed &&
          indexed_ram[8] == 0xFE && indexed_ram[9] == 0xDC &&
          indexed_ram[14] == 0x32 && indexed_ram[15] == 0x10 &&
          s.condition_field(0) == 0x2 && !s.reservation_valid,
          "STDCX stores reserved doubleword and sets CR0 EQ");
    s.gpr[7] = 0x1111222233334444ULL;
    check(execute(s, indexed(7, 3, 5, 214, true), indexed_ram) == StepResult::Executed &&
          indexed_ram[8] == 0xFE && indexed_ram[15] == 0x10 &&
          s.condition_field(0) == 0,
          "STDCX without reservation fails without modifying memory");

    // Indexed 64-bit loads/stores and algebraic word loads.
    s.reset(0x3200);
    s.gpr[3] = 8; s.gpr[5] = 0;
    check(execute(s, indexed(6, 3, 5, 21), indexed_ram) == StepResult::Executed &&
          s.gpr[6] == 0xFEDCBA9876543210ULL,
          "LDX reads a big-endian indexed doubleword");
    check(execute(s, indexed(6, 3, 5, 53), indexed_ram) == StepResult::Executed &&
          s.gpr[6] == 0xFEDCBA9876543210ULL && s.gpr[3] == 8U,
          "LDUX loads indexed doubleword and updates RA");
    s.gpr[7] = 0x0123456789ABCDEFULL;
    check(execute(s, indexed(7, 3, 5, 149), indexed_ram) == StepResult::Executed &&
          indexed_ram[8] == 0x01 && indexed_ram[15] == 0xEF,
          "STDX stores indexed doubleword in big-endian order");
    s.gpr[3] = 8;
    check(execute(s, indexed(7, 3, 5, 181), indexed_ram) == StepResult::Executed &&
          indexed_ram[8] == 0x01 && indexed_ram[15] == 0xEF && s.gpr[3] == 8U,
          "STDUX stores indexed doubleword and updates RA");
    indexed_ram[4] = 0x80; indexed_ram[5] = 0x00;
    indexed_ram[6] = 0x00; indexed_ram[7] = 0x01;
    s.gpr[3] = 4;
    check(execute(s, indexed(9, 3, 5, 341), indexed_ram) == StepResult::Executed &&
          s.gpr[9] == 0xFFFFFFFF80000001ULL,
          "LWAX sign-extends indexed word to 64 bits");
    s.gpr[3] = 4;
    check(execute(s, indexed(9, 3, 5, 373), indexed_ram) == StepResult::Executed &&
          s.gpr[9] == 0xFFFFFFFF80000001ULL && s.gpr[3] == 4U,
          "LWAUX sign-extends indexed word and updates RA");

    // X-form integer logical instructions, including Rc/CR0 behavior.
    s.reset(0x4800);
    s.gpr[3] = 0xF0F00FF0F0F00FF0ULL;
    s.gpr[4] = 0x0FF0FF0F0FF0FF0FULL;
    check(execute(s, x_form(3, 5, 4, 28)) == StepResult::Executed &&
          s.gpr[5] == (s.gpr[3] & s.gpr[4]), "AND computes register bitwise intersection");
    check(execute(s, x_form(3, 6, 4, 60)) == StepResult::Executed &&
          s.gpr[6] == (s.gpr[3] & ~s.gpr[4]), "ANDC computes A AND NOT B");
    check(execute(s, x_form(3, 7, 4, 444)) == StepResult::Executed &&
          s.gpr[7] == (s.gpr[3] | s.gpr[4]), "OR computes register bitwise union");
    check(execute(s, x_form(3, 8, 4, 316)) == StepResult::Executed &&
          s.gpr[8] == (s.gpr[3] ^ s.gpr[4]), "XOR computes register exclusive-or");
    check(execute(s, x_form(3, 9, 4, 124)) == StepResult::Executed &&
          s.gpr[9] == ~(s.gpr[3] | s.gpr[4]), "NOR computes complement of OR");
    check(execute(s, x_form(3, 10, 4, 284)) == StepResult::Executed &&
          s.gpr[10] == ~(s.gpr[3] ^ s.gpr[4]), "EQV computes complement of XOR");
    check(execute(s, x_form(3, 11, 4, 412)) == StepResult::Executed &&
          s.gpr[11] == (s.gpr[3] | ~s.gpr[4]), "ORC computes A OR NOT B");
    check(execute(s, x_form(3, 12, 4, 476)) == StepResult::Executed &&
          s.gpr[12] == ~(s.gpr[3] & s.gpr[4]), "NAND computes complement of AND");
    check(execute(s, x_form(3, 13, 4, 28, true)) == StepResult::Executed &&
          s.gpr[13] == (s.gpr[3] & s.gpr[4]) &&
          s.condition_field(0) == 0x4U, "AND. updates CR0 for positive nonzero result");

    // XL-form BCLR: branch through LR, with BO/BI condition handling.
    s.reset(0x5000);
    s.lr = 0x2347;
    const std::uint32_t bclr = (19U << 26U) | (20U << 21U) | (16U << 1U);
    check(execute(s, bclr) == StepResult::Executed && s.pc == 0x2344U,
          "BCLR branches to aligned link-register target");
    s.reset(0x5100);
    s.lr = 0x3450;
    s.set_condition_field(0, 0x2U); // EQ=1
    const std::uint32_t bclr_if_eq = (19U << 26U) | (12U << 21U) |
        (2U << 16U) | (16U << 1U);
    check(execute(s, bclr_if_eq) == StepResult::Executed && s.pc == 0x3450U,
          "BCLR honors selected CR condition bit");
    s.reset(0x5200);
    s.lr = 0x4560;
    s.set_condition_field(0, 0x4U); // EQ=0
    check(execute(s, bclr_if_eq) == StepResult::Executed && s.pc == 0x5204U,
          "BCLR falls through when CR condition is false");
    s.reset(0x5300);
    s.lr = 0x5670;
    s.ctr = 2;
    const std::uint32_t bclr_ctr = (19U << 26U) | (16U << 21U) |
        (16U << 1U);
    check(execute(s, bclr_ctr) == StepResult::Executed && s.pc == 0x5670U &&
          s.ctr == 1U, "BCLR decrements CTR and branches when count test passes");

    // XL-form BCCTR: branch through CTR; unlike BCLR it must not decrement CTR.
    s.reset(0x5400);
    s.ctr = 0x6783;
    const std::uint32_t bcctr = (19U << 26U) | (20U << 21U) | (528U << 1U);
    check(execute(s, bcctr) == StepResult::Executed && s.pc == 0x6780U &&
          s.ctr == 0x6783U, "BCCTR branches to aligned CTR target without decrement");
    s.reset(0x5500);
    s.ctr = 0x7890;
    s.set_condition_field(0, 0x2U);
    const std::uint32_t bcctr_if_eq = (19U << 26U) | (12U << 21U) |
        (2U << 16U) | (528U << 1U);
    check(execute(s, bcctr_if_eq) == StepResult::Executed && s.pc == 0x7890U,
          "BCCTR honors CR condition");
    s.reset(0x5600);
    s.ctr = 0x89A0;
    s.set_condition_field(0, 0x4U);
    check(execute(s, bcctr_if_eq) == StepResult::Executed && s.pc == 0x5604U,
          "BCCTR falls through when CR condition is false");
    s.reset(0x5700);
    s.ctr = 0x9AB0;
    const std::uint32_t invalid_bcctr = (19U << 26U) | (16U << 21U) |
        (528U << 1U);
    check(execute(s, invalid_bcctr) == StepResult::UnsupportedInstruction &&
          s.pc == 0x5700U, "BCCTR rejects BO encoding that requests CTR decrement");

    // Link variants must capture the old target before updating LR.
    s.reset(0x5800);
    s.lr = 0xA123;
    const std::uint32_t bclrl = bclr | 1U;
    check(execute(s, bclrl) == StepResult::Executed && s.pc == 0xA120U &&
          s.lr == 0x5804U, "BCLRL branches to old LR and writes return address");
    s.reset(0x5900);
    s.ctr = 0xB123;
    const std::uint32_t bcctrl = bcctr | 1U;
    check(execute(s, bcctrl) == StepResult::Executed && s.pc == 0xB120U &&
          s.ctr == 0xB123U && s.lr == 0x5904U,
          "BCCTRL branches to old CTR, preserves CTR and writes return address");

    // Integer multiply/divide coverage (X-form and D-form).
    s.reset(0x6000);
    s.gpr[3] = 0x100000000ULL;
    check(execute(s, d_form(7, 4, 3, 0xFFFEU)) == StepResult::Executed &&
          s.gpr[4] == 0xFFFFFFFE00000000ULL,
          "MULLI multiplies 64-bit RA by signed immediate");
    s.reset(0x6008);
    s.gpr[3] = 0xFFFFFFFFULL;
    s.gpr[4] = 2U;
    check(execute(s, x_form(5, 3, 4, 75)) == StepResult::Executed &&
          s.gpr[5] == UINT64_MAX,
          "MULHW returns the signed high word and sign-extends it");
    s.reset(0x600C);
    s.gpr[3] = 0xFFFFFFFFULL;
    s.gpr[4] = 2U;
    check(execute(s, x_form(6, 3, 4, 11)) == StepResult::Executed &&
          s.gpr[6] == 1U,
          "MULHWU returns the unsigned high word");
    s.reset(0x6010);
    s.gpr[3] = 0x7FFFFFFFULL;
    s.gpr[5] = 2U;
    check(execute(s, x_form(6, 3, 5, 235)) == StepResult::Executed &&
          s.gpr[6] == 0xFFFFFFFFFFFFFFFEULL,
          "MULLW keeps low 32-bit product and sign-extends result");
    s.reset(0x6020);
    s.gpr[3] = static_cast<std::uint64_t>(static_cast<std::int64_t>(-21));
    s.gpr[5] = 4U;
    check(execute(s, x_form(6, 3, 5, 491)) == StepResult::Executed &&
          s.gpr[6] == 0xFFFFFFFFFFFFFFFBU,
          "DIVW performs signed division rounded toward zero");
    s.reset(0x6030);
    s.gpr[3] = 21U;
    s.gpr[5] = 4U;
    check(execute(s, x_form(6, 3, 5, 459)) == StepResult::Executed &&
          s.gpr[6] == 5U,
          "DIVWU performs unsigned word division");
    // OE variants report signed overflow in XER[OV,SO]; SO remains sticky.
    // Reuse the architectural masks declared with the MCRXR regression above.
    s.reset(0x6040);
    s.gpr[3] = 0x7FFFFFFFU;
    s.gpr[5] = 2U;
    check(execute(s, x_form(6, 3, 5, 235) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & (xer_ov | xer_so)) == (xer_ov | xer_so),
          "MULLW with OE sets OV and sticky SO on signed overflow");
    s.reset(0x6050);
    s.gpr[3] = 6U;
    s.gpr[5] = 7U;
    s.xer = xer_so | xer_ov;
    check(execute(s, x_form(6, 3, 5, 235) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & xer_ov) == 0 && (s.xer & xer_so) != 0,
          "MULLW with OE clears OV without clearing sticky SO");
    s.reset(0x6060);
    s.gpr[3] = 123U;
    s.gpr[5] = 0U;
    check(execute(s, x_form(6, 3, 5, 491) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & (xer_ov | xer_so)) == (xer_ov | xer_so),
          "DIVW with OE reports divide-by-zero overflow");
    s.reset(0x6070);
    s.gpr[3] = static_cast<std::uint32_t>(INT32_MIN);
    s.gpr[5] = UINT32_MAX;
    check(execute(s, x_form(6, 3, 5, 491) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & (xer_ov | xer_so)) == (xer_ov | xer_so),
          "DIVW with OE reports signed minimum divided by negative one");
    s.reset(0x6080);
    s.gpr[3] = UINT64_MAX;
    s.gpr[5] = 1U;
    s.xer = xer_ov | xer_so;
    check(execute(s, x_form(6, 3, 5, 266) | (1U << 10U)) == StepResult::Executed &&
          s.gpr[6] == 0U && (s.xer & xer_ov) == 0 && (s.xer & xer_so) != 0,
          "ADD with OE does not report overflow for negative one plus one");
    s.reset(0x6090);
    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.gpr[5] = 1U;
    check(execute(s, x_form(6, 3, 5, 266) | (1U << 10U)) == StepResult::Executed &&
          s.gpr[6] == 0x8000000000000000ULL &&
          (s.xer & (xer_ov | xer_so)) == (xer_ov | xer_so),
          "ADD with OE reports maximum positive plus one");
    s.reset(0x60A0);
    s.gpr[3] = 0x8000000000000000ULL;
    s.gpr[5] = 1U;
    check(execute(s, x_form(6, 3, 5, 40) | (1U << 10U)) == StepResult::Executed &&
          s.gpr[6] == 0x8000000000000001ULL &&
          (s.xer & (xer_ov | xer_so)) == (xer_ov | xer_so),
          "SUBF with OE reports signed subtraction overflow");
    s.reset(0x60B0);
    s.gpr[3] = 123U;
    s.gpr[5] = 0U;
    check(execute(s, x_form(6, 3, 5, 459) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & (xer_ov | xer_so)) == (xer_ov | xer_so),
          "DIVWU with OE reports division by zero");
    s.reset(0x60C0);
    s.gpr[3] = 1U;
    s.gpr[5] = 2U;
    s.xer = xer_ov | xer_so;
    check(execute(s, x_form(6, 3, 5, 266) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & xer_ov) == 0 && (s.xer & xer_so) != 0,
          "ADD with OE clears OV on success and preserves sticky SO");
    s.reset(0x60D0);
    s.gpr[3] = 0x7FFFFFFFFFFFFFFFULL;
    s.gpr[5] = 1U;
    check(execute(s, x_form(6, 3, 5, 778, true)) == StepResult::Executed &&
          s.condition_field(0) == 0x9U,
          "ADD. with OE records negative result and sticky SO in CR0");
    s.reset(0x60E0);
    s.gpr[3] = 123U;
    s.gpr[5] = 7U;
    s.xer = xer_ov | xer_so;
    check(execute(s, x_form(6, 3, 5, 459) | (1U << 10U)) == StepResult::Executed &&
          (s.xer & xer_ov) == 0 && (s.xer & xer_so) != 0,
          "DIVWU with OE clears OV on success and preserves sticky SO");



    // Privileged machine-state register access: MFMSR / MTMSR.
    s.reset(0x6100);
    s.msr = 0x8000U;
    const std::uint32_t mfmsr = (31U << 26U) | (7U << 21U) | (83U << 1U);
    check(execute(s, mfmsr) == StepResult::Executed &&
          s.gpr[7] == 0x8000U && s.pc == 0x6104U,
          "MFMSR reads MSR in privileged state");
    s.reset(0x6110);
    s.msr = 0x4000U; // PR=1: problem state.
    s.gpr[7] = 0x1234U;
    check(execute(s, mfmsr) == StepResult::ProgramException &&
          s.gpr[7] == 0x1234U && s.pc == 0x6110U,
          "MFMSR is rejected in problem state without modifying destination");
    s.reset(0x6120);
    s.msr = 0x4000U;
    s.gpr[7] = 0x8000U;
    const std::uint32_t mtmsr = (31U << 26U) | (7U << 21U) | (146U << 1U);
    check(execute(s, mtmsr) == StepResult::ProgramException &&
          s.msr == 0x4000U && s.pc == 0x6120U,
          "MTMSR is rejected in problem state without changing MSR");
    s.reset(0x6130);
    s.gpr[7] = 0x8000U;
    check(execute(s, mtmsr) == StepResult::Executed &&
          s.msr == 0x8000U && s.pc == 0x6134U,
          "MTMSR updates MSR in privileged state");
    s.reset(0x6140);
    s.msr = 0x4000U;
    check(execute_with_exception_delivery(s, mfmsr) == StepResult::ProgramException &&
          s.exception_pending && s.exception_vector == 0x700U &&
          s.srr0 == 0x6140U && s.srr1 == 0x4000U && s.pc == 0x700U,
          "privileged instruction violation enters program exception vector");

    // XFX SPR access: the ten-bit SPR number is split across instruction fields.
    const auto xfx_spr = [](unsigned rt, unsigned spr, unsigned xo) {
        return (31U << 26U) | (rt << 21U) | ((spr & 0x1FU) << 16U) |
               (((spr >> 5U) & 0x1FU) << 11U) | (xo << 1U);
    };
    s.reset(0x6150);
    s.xer = 0x00000000A0000000ULL;
    check(execute(s, xfx_spr(8, 1, 339)) == StepResult::Executed &&
          s.gpr[8] == s.xer && s.pc == 0x6154U,
          "MFSPR reads XER using split SPR encoding");
    s.reset(0x6160);
    s.lr = 0x12345678ULL;
    check(execute(s, xfx_spr(9, 8, 339)) == StepResult::Executed &&
          s.gpr[9] == 0x12345678ULL, "MFSPR reads LR");
    s.reset(0x6170);
    s.ctr = 0x87654321ULL;
    check(execute(s, xfx_spr(10, 9, 339)) == StepResult::Executed &&
          s.gpr[10] == 0x87654321ULL, "MFSPR reads CTR");
    s.reset(0x6180);
    s.gpr[11] = 0x13579BDFULL;
    check(execute(s, xfx_spr(11, 1, 467)) == StepResult::Executed &&
          s.xer == 0x13579BDFULL, "MTSPR writes XER");
    s.reset(0x6190);
    s.gpr[12] = 0x2468ACE0ULL;
    check(execute(s, xfx_spr(12, 8, 467)) == StepResult::Executed &&
          s.lr == 0x2468ACE0ULL, "MTSPR writes LR");
    s.reset(0x61A0);
    s.gpr[13] = 0xABCDEF01ULL;
    check(execute(s, xfx_spr(13, 9, 467)) == StepResult::Executed &&
          s.ctr == 0xABCDEF01ULL, "MTSPR writes CTR");
    s.reset(0x61B0);
    check(execute(s, xfx_spr(14, 268, 339)) == StepResult::UnsupportedInstruction &&
          s.pc == 0x61B0U,
          "MFSPR rejects unimplemented time-base SPR without changing PC");

    // MFTB reads TBL (268) and TBU (269), using the XFX split TBR field.
    s.reset(0x61C0);
    s.timebase_ticks = 0x89ABCDEF12345678ULL;
    check(execute(s, xfx_spr(15, 268, 371)) == StepResult::Executed &&
          s.gpr[15] == 0x12345678U && s.pc == 0x61C4U,
          "MFTB reads lower time-base word");
    s.reset(0x61D0);
    s.timebase_ticks = 0x89ABCDEF12345678ULL;
    check(execute(s, xfx_spr(16, 269, 371)) == StepResult::Executed &&
          s.gpr[16] == 0x89ABCDEFU && s.pc == 0x61D4U,
          "MFTB reads upper time-base word");
    s.reset(0x61E0);
    check(execute(s, xfx_spr(17, 270, 371)) == StepResult::UnsupportedInstruction &&
          s.pc == 0x61E0U,
          "MFTB rejects unsupported TBR without changing PC");

    s.reset(0x61F0);
    s.timebase_ticks = 0x1122334455667788ULL;
    s.gpr[18] = 0xAABBCCDDU;
    check(execute(s, xfx_spr(18, 284, 467)) == StepResult::Executed &&
          s.timebase_ticks == 0x11223344AABBCCDDULL,
          "MTSPR writes TBL while preserving TBU");
    s.reset(0x6200);
    s.timebase_ticks = 0x1122334455667788ULL;
    s.gpr[19] = 0xDEADBEEFU;
    check(execute(s, xfx_spr(19, 285, 467)) == StepResult::Executed &&
          s.timebase_ticks == 0xDEADBEEF55667788ULL,
          "MTSPR writes TBU while preserving TBL");
    s.reset(0x6210);
    s.msr = 0x4000U;
    s.gpr[20] = 0x12345678U;
    check(execute_with_exception_delivery(s, xfx_spr(20, 284, 467)) == StepResult::ProgramException &&
          s.exception_pending && s.exception_vector == 0x700U &&
          s.timebase_ticks == 0,
          "MTSPR TBL write is rejected in problem state");

    // MFSR/MTSR access the architectural SR bank and require supervisor state.
    s.reset(0x6220);
    s.segment_registers[3] = 0xA1234567U;
    const auto mfsr_r3 = (31U << 26U) | (21U << 21U) | (3U << 16U) | (595U << 1U);
    check(execute(s, mfsr_r3) == StepResult::Executed &&
          s.gpr[21] == 0xA1234567U && s.pc == 0x6224U,
          "MFSR reads selected segment register");
    s.reset(0x6230);
    s.gpr[22] = 0xB7654321U;
    const auto mtsr_r7 = (31U << 26U) | (22U << 21U) | (7U << 16U) | (210U << 1U);
    check(execute(s, mtsr_r7) == StepResult::Executed &&
          s.segment_registers[7] == 0xB7654321U,
          "MTSR writes selected segment register");
    // Direct MFSR/MTSR use the instruction's SR field; sweep every
    // architectural register rather than testing only one selector.
    s.reset(0x6238U);
    bool direct_segment_register_sweep = true;
    for (unsigned sr = 0U; sr < 16U; ++sr) {
        const auto value = 0xD0000000U | (sr << 12U) | (sr * 0x31U);
        const auto mtsr = (31U << 26U) | (22U << 21U) |
                          (sr << 16U) | (210U << 1U);
        const auto mfsr = (31U << 26U) | (21U << 21U) |
                          (sr << 16U) | (595U << 1U);
        s.gpr[22] = value;
        if (execute(s, mtsr) != StepResult::Executed ||
            s.segment_registers[sr] != value ||
            execute(s, mfsr) != StepResult::Executed ||
            s.gpr[21] != value) {
            direct_segment_register_sweep = false;
            break;
        }
    }
    check(direct_segment_register_sweep,
          "MTSR and MFSR write and read all sixteen direct SR selectors");

    s.reset(0x6240);
    s.msr = 0x4000U;
    check(execute_with_exception_delivery(s, mfsr_r3) == StepResult::ProgramException &&
          s.exception_pending && s.exception_vector == 0x700U,
          "MFSR is privileged and traps in problem state");
    s.reset(0x6250);
    s.msr = 0x4000U;
    s.gpr[22] = 0xFFFFFFFFU;
    check(execute_with_exception_delivery(s, mtsr_r7) == StepResult::ProgramException &&
          s.exception_pending && s.exception_vector == 0x700U &&
          s.segment_registers[7] == 0,
          "MTSR is privileged and does not modify SR in problem state");

    s.segment_registers[4] = 0xFFFFFFFFU;
    s.reset(0x6258);
    s.msr = 0x4000U;
    s.gpr[22] = 0xFFFFFFFFU;
    s.gpr[23] = 0x70000000U; // RB[0:3] selects SR7.
    const auto mtsrin_r7 = x_form(22, 0, 23, 242);
    check(execute_with_exception_delivery(s, mtsrin_r7) ==
              StepResult::ProgramException &&
          s.exception_pending && s.exception_vector == 0x700U &&
          s.segment_registers[7] == 0,
          "MTSRIN is privileged and leaves selected SR unchanged in problem state");

    s.reset(0x6260);
    check(s.segment_registers[4] == 0,
          "thread reset clears all segment registers");

    // Segment-register N bit prevents instruction fetch from its 256 MiB segment.
    s.reset(0x7000);
    s.segment_registers[0] = 0;
    check(segment_allows_instruction_fetch(s, 0x01234567U),
          "segment with N clear permits instruction fetch");
    const auto segment_fields = decode_segment_register(
        0xE1234567U | segment_no_execute_mask);
    check(segment_fields.vsid == (0xA1234567U & segment_vsid_mask),
          "segment register decoder extracts the 24-bit VSID field");
    check(segment_fields.key_supervisor && segment_fields.key_problem,
          "segment register decoder extracts both protection key bits");
    check(decode_segment_register(segment_key_supervisor_mask).key_supervisor &&
          !decode_segment_register(segment_key_supervisor_mask).key_problem,
          "segment register Ks is the architectural bit 1");
    check(decode_segment_register(segment_key_problem_mask).key_problem &&
          !decode_segment_register(segment_key_problem_mask).key_supervisor,
          "segment register Kp is the architectural bit 2");
    check(segment_fields.no_execute && segment_fields.direct_store,
          "segment register decoder extracts N and direct-store bits");
    const auto plain_segment = decode_segment_register(0x00123456U);
    check(plain_segment.vsid == 0x00123456U &&
          !plain_segment.key_supervisor && !plain_segment.key_problem &&
          !plain_segment.no_execute && !plain_segment.direct_store,
          "segment register decoder handles a plain VSID");
    constexpr std::uint64_t hash_test_ea = 0x12345ABCULL;
    static_assert(segment_page_index(hash_test_ea) == 0x2345U);
    static_assert(segment_primary_hash(0x00123456U, hash_test_ea) == 0x00121713U);
    static_assert(segment_secondary_hash(0x00123456U, hash_test_ea) == 0xFFEDE8ECU);
    check(segment_page_index(hash_test_ea) == 0x2345U,
          "PowerPC hashed-page-table page index uses EA bits 12 through 27");
    check(segment_primary_hash(0x00123456U, hash_test_ea) == 0x00121713U,
          "PowerPC primary page hash combines VSID and page index");
    check(segment_secondary_hash(0x00123456U, hash_test_ea) == 0xFFEDE8ECU,
          "PowerPC secondary page hash complements the primary hash");
    s.segment_registers[1] = segment_no_execute_mask;
    check(!segment_allows_instruction_fetch(s, 0x11234567U),
          "segment N bit blocks instruction fetch");
    check(segment_allows_instruction_fetch(s, 0x01234567U),
          "N bit in one segment does not block another segment");
    s.segment_registers[15] = segment_no_execute_mask;
    check(!segment_allows_instruction_fetch(s, 0xF0000000U),
          "segment 15 no-execute protection is selected by EA high nibble");

    // End-to-end synthetic fetch through AddressSpaceMemoryBus and SR protection.
    {
        onix360::memory::PhysicalMemory ram(8192);
        onix360::memory::AddressSpace mmu;
        check(mmu.map_page(0x1000, 0x0000, 5U) == onix360::memory::MemoryResult::Ok,
              "maps executable guest page for segment fetch test");
        const std::array<std::uint8_t, 4> initial_instruction{
            0x60U, 0x00U, 0x00U, 0x00U};
        (void)ram.write_backing(0U, initial_instruction);
        s.reset(0x1000);
        onix360::cpu::AddressSpaceMemoryBus bus{&mmu, &ram, &s};
        const auto callbacks = bus.callbacks();
        std::uint32_t fetched_word = 0;
        std::array<std::uint8_t,4> fetched_bytes{};
        s.segment_registers[0] = onix360::cpu::segment_no_execute_mask;
        check(!callbacks.fetch(callbacks.context, 0x1000, fetched_bytes),
              "bus denies instruction fetch when segment N bit is set");
        s.segment_registers[0] = 0;
        check(callbacks.fetch(callbacks.context, 0x1000, fetched_bytes) &&
              fetched_bytes[0] == 0x60U && fetched_bytes[3] == 0x00U,
              "bus fetch succeeds after segment execute permission is restored");
        onix360::cpu::AddressSpaceMemoryBus unbound_bus{&mmu, &ram, nullptr};
        const auto unbound_callbacks = unbound_bus.callbacks();
        check(!unbound_callbacks.fetch(unbound_callbacks.context, 0x1000, fetched_bytes),
              "bus fails closed when no thread state is bound for segment permission checks");
        fetched_word = (static_cast<std::uint32_t>(fetched_bytes[0]) << 24U) |
                       (static_cast<std::uint32_t>(fetched_bytes[1]) << 16U) |
                       (static_cast<std::uint32_t>(fetched_bytes[2]) << 8U) |
                       fetched_bytes[3];
        check(fetched_word == 0x60000000U,
              "segment-protected bus preserves big-endian instruction bytes");
    }

    // End-to-end segment T-bit translation through the guest HTAB/PTE walker.
    {
        onix360::memory::PhysicalMemory ram(1U << 20U);
        onix360::memory::AddressSpace software_mmu;
        onix360::memory::PowerPcHashedPageTable htab;
        constexpr std::uint32_t vsid = 0x12345U;
        constexpr std::uint64_t effective = 0x234U;
        check(htab.configure(0x10000, 1024, ram) == onix360::memory::MemoryResult::Ok,
              "configures HTAB for bus integration");
        check(htab.insert(vsid, effective, 0x8000, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "inserts segment translation PTE");
        const std::array<std::uint8_t, 4> mapped_instruction{
            0x60U, 0x00U, 0x00U, 0x00U};
        (void)ram.write_backing(0x8234U, mapped_instruction);
        s.reset(effective);
        s.segment_registers[0] =
            vsid;
        onix360::cpu::AddressSpaceMemoryBus bus{
            &software_mmu, &ram, &s, &htab};
        check(bus.configure_htab_from_sdr1(0x00010000U) ==
                  onix360::memory::MemoryResult::Ok,
              "configures integrated HTAB through guest SDR1 value");
        const auto callbacks = bus.callbacks();

        // Exercise real TLB maintenance against this bus cache, not only
        // the interpreter's callback mock used by the instruction unit tests.
        check(htab.insert(vsid, 0x1000U, 0x9000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps a second page for selective TLB maintenance");
        const auto warm_page = bus.translate(
            effective, 4U, onix360::memory::Access::Read);
        const auto preserve_page = bus.translate(
            0x1000U, 4U, onix360::memory::Access::Read);
        const auto cache_has = [&](std::uint64_t page) {
            return std::any_of(bus.hashed_translation_cache.begin(),
                bus.hashed_translation_cache.end(),
                [&](const auto& entry) {
                    return entry.valid && entry.vsid == vsid &&
                           entry.effective_page == page;
                });
        };
        check(warm_page.result == onix360::memory::MemoryResult::Ok &&
              preserve_page.result == onix360::memory::MemoryResult::Ok &&
              cache_has(0x0000U) && cache_has(0x1000U),
              "warms two real HTAB cache entries before TLBIE");
        s.gpr[7] = 0x2BC;
        check(execute(s, x_form(0U, 0U, 7U, 306U), {}, nullptr, &callbacks) ==
                  StepResult::Executed &&
              !cache_has(0x0000U) && cache_has(0x1000U),
              "TLBIE invalidates only the selected effective page");
        check(bus.translate(effective, 4U, onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok && cache_has(0x0000U),
              "TLBIE target translation can be refilled");
        check(execute(s, x_form(0U, 0U, 0U, 370U), {}, nullptr, &callbacks) ==
                  StepResult::Executed &&
              std::none_of(bus.hashed_translation_cache.begin(),
                  bus.hashed_translation_cache.end(),
                  [](const auto& entry) { return entry.valid; }),
              "TLBIA invalidates every real HTAB cache entry");
        check(bus.translate(0x1000U, 4U, onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok && cache_has(0x1000U),
              "TLBIA target translation can be refilled");
        check(execute(s, x_form(0U, 0U, 0U, 566U), {}, nullptr, &callbacks) ==
                  StepResult::Executed && cache_has(0x1000U),
              "TLBSYNC orders translation maintenance without flushing the cache");

        // MTSR/MTSRIN must select translations by the newly installed
        // segment VSID even when the effective page is already cached under
        // another VSID. Keep the old entry valid for the original mapping.
        constexpr std::uint32_t alternate_vsid = 0x23456U;
        check(htab.insert(alternate_vsid, effective, 0xA000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps the same effective page under a second VSID");
        const std::array<std::uint8_t,4> alternate_data{
            0xDEU,0xADU,0xBEU,0xEFU};
        check(ram.write_backing(0xA234U, alternate_data) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds alternate VSID physical frame");
        check(bus.translate(effective, 4U, onix360::memory::Access::Read).result ==
                  onix360::memory::MemoryResult::Ok &&
              cache_has(0x0000U),
              "warms original VSID after installing the alternate PTE");
        s.gpr[22] = alternate_vsid;
        check(execute(s, x_form(22, 0, 0, 210), {}, nullptr, &callbacks) ==
                  StepResult::Executed &&
              s.segment_registers[0] == alternate_vsid,
              "MTSR installs the alternate VSID for segment zero");
        std::array<std::uint8_t,4> vsid_readback{};
        check(callbacks.read(callbacks.context, effective, vsid_readback) &&
              vsid_readback == alternate_data,
              "MTSR lookup selects the alternate VSID mapping");
        check(std::any_of(bus.hashed_translation_cache.begin(),
                  bus.hashed_translation_cache.end(),
                  [&](const auto& entry) {
                      return entry.valid && entry.vsid == vsid &&
                             entry.effective_page == 0U;
                  }) &&
              std::any_of(bus.hashed_translation_cache.begin(),
                  bus.hashed_translation_cache.end(),
                  [&](const auto& entry) {
                      return entry.valid && entry.vsid == alternate_vsid &&
                             entry.effective_page == 0U;
                  }),
              "distinct VSID mappings coexist in the translation cache");
        s.gpr[22] = vsid;
        check(execute(s, x_form(22, 0, 0, 210), {}, nullptr, &callbacks) ==
                  StepResult::Executed &&
              callbacks.read(callbacks.context, effective, vsid_readback) &&
              vsid_readback == mapped_instruction,
              "restoring the original VSID selects its original mapping");

        s.gpr[22] = alternate_vsid;
        s.gpr[23] = 0U; // RB[0:3] selects segment zero for MTSRIN.
        check(execute(s, x_form(22, 0, 23, 242), {}, nullptr, &callbacks) ==
                  StepResult::Executed &&
              s.segment_registers[0] == alternate_vsid &&
              callbacks.read(callbacks.context, effective, vsid_readback) &&
              vsid_readback == alternate_data,
              "MTSRIN changes the selected segment and its translation");
        s.gpr[22] = vsid;
        check(execute(s, x_form(22, 0, 23, 242), {}, nullptr, &callbacks) ==
                  StepResult::Executed &&
              callbacks.read(callbacks.context, effective, vsid_readback) &&
              vsid_readback == mapped_instruction,
              "MTSRIN restores the original segment translation");

        std::array<std::uint8_t,4> fetched{};
        check(callbacks.fetch(callbacks.context, effective, fetched) &&
              fetched[0] == 0x60U && fetched[3] == 0x00U,
              "instruction fetch resolves through segment VSID and HTAB PTE");
        const auto fetch_pte = htab.lookup(vsid, effective, ram);
        std::array<std::uint8_t,4> fetch_pte1{};
        check(fetch_pte.result == onix360::memory::MemoryResult::Ok &&
              ram.read(fetch_pte.pte_address + 4U, fetch_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              (fetch_pte1[2] & 0x08U) != 0U &&
              (fetch_pte1[2] & 0x04U) == 0U,
              "instruction fetch sets PTE referenced bit without setting changed bit");
        const std::array<std::uint8_t,4> replacement{0x12U,0x34U,0x56U,0x78U};
        check(callbacks.write(callbacks.context, effective, replacement),
              "data write resolves through segment HTAB translation");
        const auto write_pte = htab.lookup(vsid, effective, ram);
        std::array<std::uint8_t,4> write_pte1{};
        check(write_pte.result == onix360::memory::MemoryResult::Ok &&
              ram.read(write_pte.pte_address + 4U, write_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              (write_pte1[2] & 0x0CU) == 0x0CU,
              "data write preserves referenced bit and sets PTE changed bit");
        std::array<std::uint8_t,4> readback{};
        check(callbacks.read(callbacks.context, effective, readback) &&
              readback == replacement,
              "data read resolves the same translated physical page");

        // Hardware R/C metadata updates must not invalidate a translation
        // cache entry, while a guest-visible PTE1 remap must invalidate it.
        const auto lookups_before_repeat = htab.lookup_counters().lookups;
        check(callbacks.read(callbacks.context, effective, readback) &&
              readback == replacement &&
              htab.lookup_counters().lookups == lookups_before_repeat,
              "cached HTAB translation survives an R/C-only metadata update");
        // A warm TLB entry must still validate the physical write needed
        // to set PTE1.R when the backing page's permissions change.
        constexpr std::uint64_t permission_probe_ea = 0x6000U;
        check(htab.insert(vsid, permission_probe_ea, 0x30000U, 0U, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps a fresh page for cached PTE metadata permission validation");
        const auto permission_probe_pte =
            htab.lookup(vsid, permission_probe_ea, ram);
        check(permission_probe_pte.result == onix360::memory::MemoryResult::Ok &&
              bus.translate(permission_probe_ea, 4U,
                            onix360::memory::Access::Read, false).result ==
                  onix360::memory::MemoryResult::Ok,
              "warms a translation while its PTE1 R bit is still clear");
        const auto pte_storage_page =
            permission_probe_pte.pte_address &
            ~std::uint64_t{onix360::memory::PhysicalMemory::page_size - 1U};
        const auto read_execute_permissions =
            static_cast<std::uint8_t>(onix360::memory::Access::Read) |
            static_cast<std::uint8_t>(onix360::memory::Access::Execute);
        check(ram.set_page_permissions(
                  pte_storage_page,
                  onix360::memory::PhysicalMemory::page_size,
                  read_execute_permissions) ==
                  onix360::memory::MemoryResult::Ok &&
              bus.translate(permission_probe_ea, 4U,
                            onix360::memory::Access::Read, false).result ==
                  onix360::memory::MemoryResult::PermissionDenied,
              "cached translation rejects an R-bit update when PTE storage becomes read-only");
        std::array<std::uint8_t, 4> permission_probe_pte1{};
        check(ram.read(permission_probe_pte.pte_address + 4U,
                       permission_probe_pte1) ==
                  onix360::memory::MemoryResult::Ok &&
              (permission_probe_pte1[2] & 0x0CU) == 0U,
              "rejected cached access leaves PTE1 R/C bits unchanged");
        check(ram.set_page_permissions(
                  pte_storage_page,
                  onix360::memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Write) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Execute)) ==
                  onix360::memory::MemoryResult::Ok &&
              bus.translate(permission_probe_ea, 4U,
                            onix360::memory::Access::Read, false).result ==
                  onix360::memory::MemoryResult::Ok,
              "cached translation succeeds again after PTE storage write permission is restored");

        std::array<std::uint8_t, 4> permission_probe_data{};
        check(callbacks.read(callbacks.context, permission_probe_ea,
                             permission_probe_data),
              "reads mapped data and completes its PTE referenced-bit update");
        const auto permission_probe_lookups = htab.lookup_counters().lookups;
        const auto no_read_permissions =
            static_cast<std::uint8_t>(onix360::memory::Access::Write) |
            static_cast<std::uint8_t>(onix360::memory::Access::Execute);
        check(ram.set_page_permissions(
                  0x30000U, onix360::memory::PhysicalMemory::page_size,
                  no_read_permissions) == onix360::memory::MemoryResult::Ok &&
              !callbacks.read(callbacks.context, permission_probe_ea,
                              permission_probe_data),
              "cached data translation rejects access after its physical frame becomes unreadable");
        check(ram.set_page_permissions(
                  0x30000U, onix360::memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Write) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Execute)) ==
                  onix360::memory::MemoryResult::Ok &&
              callbacks.read(callbacks.context, permission_probe_ea,
                             permission_probe_data) &&
              htab.lookup_counters().lookups == permission_probe_lookups,
              "cached data translation resumes after physical read permission returns without a new HTAB walk");

        // Instruction fetch must recheck physical execute permission even
        // when the effective-to-physical translation is already cached.
        constexpr std::uint64_t execute_probe_ea = 0x7000U;
        constexpr std::uint64_t execute_probe_pa = 0x31000U;
        const std::array<std::uint8_t, 4> execute_probe_instruction{
            0x60U, 0x00U, 0x00U, 0x00U};
        check(htab.insert(vsid, execute_probe_ea, execute_probe_pa, 0U, ram) ==
                  onix360::memory::MemoryResult::Ok &&
              ram.write_backing(execute_probe_pa, execute_probe_instruction) ==
                  onix360::memory::MemoryResult::Ok,
              "maps and seeds a separate page for cached instruction-fetch permissions");
        std::array<std::uint8_t, 4> fetched_probe{};
        check(bus.translate(execute_probe_ea, fetched_probe.size(),
                            onix360::memory::Access::Execute).result ==
                  onix360::memory::MemoryResult::Ok &&
              callbacks.fetch(callbacks.context, execute_probe_ea, fetched_probe) &&
              fetched_probe == execute_probe_instruction,
              "warms HTAB cache and successfully fetches from executable physical frame");
        const auto execute_probe_lookups = htab.lookup_counters().lookups;
        const auto no_execute_permissions =
            static_cast<std::uint8_t>(onix360::memory::Access::Read) |
            static_cast<std::uint8_t>(onix360::memory::Access::Write);
        check(ram.set_page_permissions(
                  execute_probe_pa,
                  onix360::memory::PhysicalMemory::page_size,
                  no_execute_permissions) ==
                  onix360::memory::MemoryResult::Ok &&
              !callbacks.fetch(callbacks.context, execute_probe_ea, fetched_probe),
              "cached instruction fetch is denied after physical execute permission is removed");
        const auto execute_failure = bus.last_access();
        check(execute_failure.result ==
                  onix360::memory::MemoryResult::PermissionDenied &&
              ram.set_page_permissions(
                  execute_probe_pa,
                  onix360::memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(onix360::memory::Access::Read) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Write) |
                  static_cast<std::uint8_t>(onix360::memory::Access::Execute)) ==
                  onix360::memory::MemoryResult::Ok &&
              callbacks.fetch(callbacks.context, execute_probe_ea, fetched_probe) &&
              fetched_probe == execute_probe_instruction &&
              htab.lookup_counters().lookups == execute_probe_lookups,
              "cached instruction fetch resumes after execute permission returns without a new HTAB walk");

        const auto cached_pte = htab.lookup(vsid, effective, ram);
        const auto lookups_before_remap = htab.lookup_counters().lookups;
        const std::array<std::uint8_t, 4> remapped_data{
            0x91U, 0x82U, 0x73U, 0x64U};
        check(ram.write_backing(0x9234U, remapped_data) ==
                  onix360::memory::MemoryResult::Ok,
              "seeds replacement physical frame for guest PTE remap");
        const std::uint32_t remapped_pte1 = 0x9000U;
        const std::array<std::uint8_t, 4> remapped_pte1_bytes{
            static_cast<std::uint8_t>(remapped_pte1 >> 24U),
            static_cast<std::uint8_t>(remapped_pte1 >> 16U),
            static_cast<std::uint8_t>(remapped_pte1 >> 8U),
            static_cast<std::uint8_t>(remapped_pte1)};
        check(cached_pte.result == onix360::memory::MemoryResult::Ok &&
              ram.write_backing(cached_pte.pte_address + 4U,
                                remapped_pte1_bytes) ==
                  onix360::memory::MemoryResult::Ok,
              "rewrites guest PTE1 to point at a different physical frame");
        readback.fill(0U);
        check(callbacks.read(callbacks.context, effective, readback) &&
              readback == remapped_data &&
              htab.lookup_counters().lookups > lookups_before_remap,
              "HTAB cache refills after guest PTE remapping");

        constexpr std::uint64_t crossing_ea = 0x2FFCU;
        check(htab.insert(vsid, 0x2000U, 0xA000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok &&
              htab.insert(vsid, 0x3000U, 0xB000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps adjacent virtual pages to adjacent physical pages");
        const auto crossing = bus.translate(
            crossing_ea, 8, onix360::memory::Access::Read);
        check(crossing.result == onix360::memory::MemoryResult::Ok &&
              crossing.physical_address == 0xAFFCU,
              "hashed MMU translates an access spanning adjacent pages");

        // Virtual adjacency does not imply physical-frame adjacency. Bus
        // callbacks must gather/scatter each page independently.
        constexpr std::uint64_t discontiguous_ea = 0x4FFCU;
        check(htab.insert(vsid, 0x4000U, 0xC000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok &&
              htab.insert(vsid, 0x5000U, 0xE000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps adjacent virtual pages to discontiguous physical frames");
        const std::array<std::uint8_t, 4> first_frame{0x10U,0x11U,0x12U,0x13U};
        const std::array<std::uint8_t, 4> second_frame{0x20U,0x21U,0x22U,0x23U};
        (void)ram.write_backing(0xCFFCU, first_frame);
        (void)ram.write_backing(0xE000U, second_frame);
        std::array<std::uint8_t, 8> gathered{};
        check(callbacks.read(callbacks.context, discontiguous_ea, gathered) &&
              gathered == std::array<std::uint8_t,8>{
                  0x10U,0x11U,0x12U,0x13U,0x20U,0x21U,0x22U,0x23U},
              "HTAB read gathers bytes across noncontiguous physical frames");
        const std::array<std::uint8_t, 8> scattered{
            0xA0U,0xA1U,0xA2U,0xA3U,0xB0U,0xB1U,0xB2U,0xB3U};
        check(callbacks.write(callbacks.context, discontiguous_ea, scattered),
              "HTAB write scatters bytes across noncontiguous physical frames");
        std::array<std::uint8_t, 4> first_after{}, second_after{};
        (void)ram.read(0xCFFCU, first_after);
        (void)ram.read(0xE000U, second_after);
        check(first_after == std::array<std::uint8_t,4>{0xA0U,0xA1U,0xA2U,0xA3U} &&
              second_after == std::array<std::uint8_t,4>{0xB0U,0xB1U,0xB2U,0xB3U},
              "HTAB cross-frame store writes each physical fragment");

        // A missing second PTE must be discovered during preflight, before
        // the first physical fragment is changed.
        check(htab.insert(vsid, 0xF000U, 0x12000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps first page of a deliberately incomplete cross-page range");
        const std::array<std::uint8_t, 4> protected_sentinel{
            0x5AU,0x5AU,0x5AU,0x5AU};
        (void)ram.write_backing(0x12FFCU, protected_sentinel);
        check(!callbacks.write(callbacks.context, 0xFFFCU, scattered),
              "HTAB cross-page store rejects an unmapped second page");
        std::array<std::uint8_t, 4> sentinel_after{};
        (void)ram.read(0x12FFCU, sentinel_after);
        check(sentinel_after == protected_sentinel,
              "failed HTAB cross-page store leaves first frame unchanged");

        // A failed cross-page read must not expose a prefix copied from the
        // first frame when the second virtual page has no translation.
        check(htab.insert(vsid, 0x9000U, 0x18000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps first page of an incomplete cross-page read range");
        const std::array<std::uint8_t, 4> readable_prefix{
            0x31U, 0x32U, 0x33U, 0x34U};
        (void)ram.write_backing(0x18FFCU, readable_prefix);
        std::array<std::uint8_t, 8> read_output{
            0xE1U, 0xE2U, 0xE3U, 0xE4U, 0xE5U, 0xE6U, 0xE7U, 0xE8U};
        const auto read_output_before = read_output;
        check(!callbacks.read(callbacks.context, 0x9FFCU, read_output) &&
              read_output == read_output_before,
              "failed HTAB cross-page read leaves caller output unchanged");

        // The first page permits user writes, but the second page denies
        // them through PP=11. The whole range must be rejected in preflight.
        check(htab.insert(vsid, 0x7000U, 0x14000U, 2, ram) ==
                  onix360::memory::MemoryResult::Ok &&
              htab.insert(vsid, 0x8000U, 0x16000U, 3, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps cross-page store with a protected second PTE");
        const std::array<std::uint8_t, 4> permission_sentinel{
            0x6BU,0x6BU,0x6BU,0x6BU};
        (void)ram.write_backing(0x14FFCU, permission_sentinel);
        s.segment_registers[0] = segment_key_problem_mask | vsid;
        s.msr = (1ULL << 14U); // Problem state selects Kp.
        check(!callbacks.write(callbacks.context, 0x7FFCU, scattered),
              "HTAB cross-page store rejects PP=11 on the second page");
        std::array<std::uint8_t, 4> permission_after{};
        (void)ram.read(0x14FFCU, permission_after);
        check(permission_after == permission_sentinel,
              "permission fault on second page leaves first frame unchanged");

        s.segment_registers[0] =
            segment_key_problem_mask | vsid;
        s.msr = (1ULL << 14U); // Problem state selects Kp.
        check(!callbacks.read(callbacks.context, effective, readback),
              "user key is denied by PP=00");

        // A read that crosses into a PTE denied to the problem-state key
        // must not publish bytes gathered from the first, readable page.
        check(htab.insert(vsid, 0xD000U, 0x1A000U, 2, ram) ==
                  onix360::memory::MemoryResult::Ok &&
              htab.insert(vsid, 0xE000U, 0x1B000U, 0, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "maps cross-page read with a protected second PTE");
        const std::array<std::uint8_t, 4> readable_permission_prefix{
            0x41U, 0x42U, 0x43U, 0x44U};
        (void)ram.write_backing(0x1AFFCU, readable_permission_prefix);
        std::array<std::uint8_t, 8> permission_read_output{
            0xF1U, 0xF2U, 0xF3U, 0xF4U, 0xF5U, 0xF6U, 0xF7U, 0xF8U};
        const auto permission_read_before = permission_read_output;
        check(!callbacks.read(callbacks.context, 0xDFFCU,
                              permission_read_output) &&
              permission_read_output == permission_read_before,
              "HTAB cross-page read permission fault preserves caller output");

        constexpr std::uint64_t user_rw_ea = 0x11000U;
        check(htab.insert(vsid, user_rw_ea, 0x9000, 2, ram) ==
                  onix360::memory::MemoryResult::Ok,
              "inserts user read-write PTE");
        check(callbacks.write(callbacks.context, user_rw_ea, replacement),
              "user key with PP=10 is granted read-write access");
        check(callbacks.read(callbacks.context, user_rw_ea, readback) &&
              readback == replacement,
              "user key can read PP=10 mapping");
        // Exercise the complete MSR[PR] -> SR Ks/Kp -> PTE PP path.
        // Each PTE is mapped to a distinct physical frame to prevent aliasing.
        {
            constexpr std::uint64_t matrix_ea_base = 0x9000U;
            constexpr std::uint64_t matrix_pa_base = 0x18000U;
            const std::array<std::uint8_t, 4> instruction{
                0x60U, 0x00U, 0x00U, 0x00U};
            const std::array<std::uint8_t, 4> data{
                0xA1U, 0xB2U, 0xC3U, 0xD4U};
            for (unsigned pr = 0; pr < 2U; ++pr) {
                for (unsigned selected_key = 0; selected_key < 2U;
                     ++selected_key) {
                    const auto key_mask = selected_key == 0U
                        ? segment_key_supervisor_mask
                        : segment_key_problem_mask;
                    s.msr = pr != 0U ? (1ULL << 14U) : 0U;
                    s.segment_registers[0] = vsid | key_mask;
                    for (std::uint8_t pp = 0; pp < 4U; ++pp) {
                        const auto ea = matrix_ea_base +
                            static_cast<std::uint64_t>(pp) * 0x1000U;
                        const auto pa = matrix_pa_base +
                            static_cast<std::uint64_t>(pp) * 0x1000U;
                        check(htab.insert(vsid, ea, static_cast<std::uint32_t>(pa),
                                          pp, ram) ==
                                  onix360::memory::MemoryResult::Ok,
                              "installs integrated Ks/Kp permission matrix PTE");
                        (void)ram.write_backing(pa, instruction);
                        const bool active_key = selected_key == 0U
                            ? (pr == 0U) : (pr != 0U);
                        const bool expected_read = !active_key || pp != 0U;
                        const bool expected_write = !active_key
                            ? pp != 3U : pp == 2U;
                        const bool expected_execute = expected_read;
                        std::array<std::uint8_t, 4> actual{};
                        check(callbacks.read(callbacks.context, ea, actual) ==
                                  expected_read,
                              "MSR[PR] selects the expected key for PTE reads");
                        check(callbacks.write(callbacks.context, ea, data) ==
                                  expected_write,
                              "MSR[PR] selects the expected key for PTE writes");
                        check(callbacks.fetch(callbacks.context, ea, actual) ==
                                  expected_execute,
                              "MSR[PR] selects the expected key for PTE fetches");
                    }
                }
            }
            s.msr = 0U;
            s.segment_registers[0] = vsid;
        }

        // N=1 inhibits instruction fetch for this segment but does not
        // revoke ordinary data access to a valid PTE mapping.
        s.segment_registers[0] = segment_no_execute_mask | vsid;
        check(!callbacks.fetch(callbacks.context, effective, fetched),
              "hashed translation enforces segment N bit on instruction fetch");
        check(callbacks.read(callbacks.context, user_rw_ea, readback) &&
              readback == replacement,
              "segment N bit leaves ordinary data reads available");
        s.segment_registers[0] = vsid;
        check(callbacks.fetch(callbacks.context, effective, fetched),
              "clearing segment N restores instruction fetch through HTAB");

        // T=1 denotes direct-store addressing, which this hashed-page-table
        // adapter does not implement; fail closed for both code and data.
        s.segment_registers[0] = segment_translation_mask | vsid;
        check(!callbacks.fetch(callbacks.context, effective, fetched),
              "direct-store segment is rejected instead of treated as hashed-page translation");
        check(!callbacks.read(callbacks.context, effective, readback),
              "direct-store segment fails closed for ordinary data reads");
    }

    // Indexed segment-register operations select SR from EA[0:3] in RB.
    s.reset(0x6270);
    s.segment_registers[10] = 0xD2345678U;
    s.gpr[23] = 0xA0000000U;
    check(execute(s, x_form(24, 0, 23, 659)) == StepResult::Executed &&
          s.gpr[24] == 0xD2345678U && s.pc == 0x6274U,
          "MFSRIN reads the segment register selected by RB effective address");
    // Sweep all sixteen SR selectors and verify MFSRIN samples RB
    // before writing RT, including the RT==RB aliasing case.
    s.reset(0x6278U);
    bool mfsrin_all_segments = true;
    for (unsigned sr = 0U; sr < 16U; ++sr) {
        const auto expected = 0xA5000000U | (sr << 16U) | (sr * 0x101U);
        s.segment_registers[sr] = expected;
        s.gpr[23] = sr << 28U;
        if (execute(s, x_form(24, 0, 23, 659)) != StepResult::Executed ||
            s.gpr[24] != expected) {
            mfsrin_all_segments = false;
            break;
        }
    }
    check(mfsrin_all_segments,
          "MFSRIN selects and reads every one of the sixteen segment registers");
    s.reset(0x627CU);
    s.segment_registers[12] = 0xC1234567U;
    s.gpr[7] = 0xC0000000U;
    check(execute(s, x_form(7, 0, 7, 659)) == StepResult::Executed &&
          s.gpr[7] == 0xC1234567U,
          "MFSRIN reads selector from RB before overwriting aliased RT/RB");

    s.reset(0x6280);
    s.gpr[25] = 0xE7654321U;
    s.gpr[26] = 0xF0000000U;
    check(execute(s, x_form(25, 0, 26, 242)) == StepResult::Executed &&
          s.segment_registers[15] == 0xE7654321U,
          "MTSRIN writes the segment register selected by RB effective address");
    // MTSRIN must cover the complete selector space and sample RT/RB
    // before committing the selected segment-register write.
    s.reset(0x6288U);
    bool mtsrin_all_segments = true;
    for (unsigned sr = 0U; sr < 16U; ++sr) {
        const auto value = 0xB6000000U | (sr << 16U) | (sr * 0x111U);
        s.gpr[25] = value;
        s.gpr[26] = sr << 28U;
        if (execute(s, x_form(25, 0, 26, 242)) != StepResult::Executed ||
            s.segment_registers[sr] != value) {
            mtsrin_all_segments = false;
            break;
        }
    }
    check(mtsrin_all_segments,
          "MTSRIN writes all sixteen segment registers selected by RB");
    s.reset(0x628CU);
    s.gpr[7] = 0xC1234567U; // RT=RB; high nibble selects SR12.
    check(execute(s, x_form(7, 0, 7, 242)) == StepResult::Executed &&
          s.segment_registers[12] == 0xC1234567U,
          "MTSRIN samples aliased RT/RB before writing selected segment register");

    s.reset(0x6290);
    s.msr = 0x4000U;
    s.gpr[23] = 0xA0000000U;
    s.gpr[24] = 0xCAFEBABEU;
    check(execute_with_exception_delivery(s, x_form(24, 0, 23, 659)) ==
              StepResult::ProgramException && s.exception_pending &&
          s.exception_vector == 0x700U && s.gpr[24] == 0xCAFEBABEU,
          "MFSRIN privilege fault preserves destination GPR and delivers program exception");
    s.reset(0x62A0);
    s.msr = 0x4000U;
    s.gpr[25] = 0xFFFFFFFFU;
    s.gpr[26] = 0xF0000000U;
    check(execute_with_exception_delivery(s, x_form(25, 0, 26, 242)) ==
              StepResult::ProgramException && s.pc == 0x700U &&
          s.segment_registers[15] == 0,
          "MTSRIN is privileged and leaves SR unchanged in problem state");

    // Cache-management instructions decode without inventing host cache effects.
    std::array<std::uint8_t, 64> cache_hint_memory{};
    cache_hint_memory.fill(0xA5U);
    for (const unsigned cache_xo : {54U, 86U, 246U, 278U, 982U}) {
        s.reset(0x62A0U);
        s.gpr[4] = 16U;
        const auto before = cache_hint_memory;
        check(execute(s, x_form(0, 0, 4, cache_xo), cache_hint_memory) ==
                  StepResult::Executed &&
              s.pc == 0x62A4U && cache_hint_memory == before,
              "cache flush, prefetch and instruction-invalidate hints retire without corrupting guest RAM");
    }
    s.reset(0x62A8U);
    s.gpr[4] = 16U;
    check(execute(s, x_form(0, 0, 4, 470), cache_hint_memory) ==
              StepResult::Executed && s.pc == 0x62ACU,
          "DCBI retires in supervisor state");
    s.reset(0x62B0U);
    s.msr = 0x4000U;
    const auto dcbi_user_pc = s.pc;
    check(execute(s, x_form(0, 0, 4, 470), cache_hint_memory) ==
              StepResult::ProgramException && s.pc == dcbi_user_pc,
          "DCBI is privileged in problem state");

    // DCBZ zeros the aligned 32-byte cache block, independent of EA low bits.
    {
        std::array<std::uint8_t, 96> dcbz_memory{};
        dcbz_memory.fill(0xA5U);
        s.reset(0x62A8U);
        s.gpr[4] = 37U;
        const auto dcbz_result = execute(s, x_form(0, 0, 4, 1014), dcbz_memory);
        const bool dcbz_prefix_unchanged = std::all_of(
            dcbz_memory.begin(), dcbz_memory.begin() + 32,
            [](std::uint8_t value) { return value == 0xA5U; });
        const bool dcbz_block_zeroed = std::all_of(
            dcbz_memory.begin() + 32, dcbz_memory.begin() + 64,
            [](std::uint8_t value) { return value == 0U; });
        const bool dcbz_suffix_unchanged = std::all_of(
            dcbz_memory.begin() + 64, dcbz_memory.end(),
            [](std::uint8_t value) { return value == 0xA5U; });
        if (dcbz_result != StepResult::Executed || s.pc != 0x62ACU ||
            !dcbz_prefix_unchanged || !dcbz_block_zeroed || !dcbz_suffix_unchanged) {
            std::cerr << "DCBZ diagnostics: result=" << static_cast<unsigned>(dcbz_result)
                      << " pc=0x" << std::hex << s.pc << std::dec
                      << " prefix=" << dcbz_prefix_unchanged
                      << " block=" << dcbz_block_zeroed
                      << " suffix=" << dcbz_suffix_unchanged << '\n';
            check(false, "DCBZ zeros exactly the aligned 32-byte cache block");
        }
        dcbz_memory.fill(0x5AU);
        s.reset(0x62ACU);
        s.gpr[4] = 96U;
        check(execute_with_exception_delivery(s, x_form(0, 0, 4, 1014),
                  dcbz_memory) == StepResult::MemoryFault &&
              s.pc == 0x300U && s.dar == 96U &&
              std::all_of(dcbz_memory.begin(), dcbz_memory.end(),
                          [](std::uint8_t value) { return value == 0x5AU; }),
              "DCBZ reports a data-storage exception without partial block writes");
    }

    // Decrementer SPR access and timer interrupt edge behavior.
    s.reset(0x62B0);
    s.decrementer = 0x12345678U;
    check(execute(s, xfx_spr(27, 22, 339)) == StepResult::Executed &&
          s.gpr[27] == 0x12345678U && s.pc == 0x62B4U,
          "MFSPR reads DEC in supervisor state");
    s.reset(0x62C0);
    s.gpr[28] = 0x87654321U;
    check(execute(s, xfx_spr(28, 22, 467)) == StepResult::Executed &&
          s.decrementer == 0x87654321U && s.pc == 0x62C4U,
          "MTSPR writes DEC in supervisor state");
    s.reset(0x62D0);
    s.msr = 0x4000U;
    s.gpr[27] = 0xCAFEBABEU;
    check(execute(s, xfx_spr(27, 22, 339)) == StepResult::ProgramException &&
          s.gpr[27] == 0xCAFEBABEU && s.pc == 0x62D0U,
          "MFSPR DEC is rejected in problem state without changing destination");
    s.reset(0x62E0);
    s.msr = 0x4000U;
    s.gpr[28] = 0xCAFEBABEU;
    check(execute(s, xfx_spr(28, 22, 467)) == StepResult::ProgramException &&
          s.decrementer == 0xFFFFFFFFU && s.pc == 0x62E0U,
          "MTSPR DEC is rejected in problem state without changing DEC");

    s.reset(0x62F0);
    s.write_decrementer(2U);
    s.advance_decrementer(1U);
    check(s.decrementer == 1U && !s.decrementer_interrupt_pending,
          "DEC does not request an interrupt before crossing below zero");
    s.advance_decrementer(1U);
    check(s.decrementer == 0U && !s.decrementer_interrupt_pending,
          "DEC reaching zero does not yet request the decrementer interrupt");
    s.advance_decrementer(1U);
    check(s.decrementer == 0xFFFFFFFFU && s.decrementer_interrupt_pending,
          "DEC requests an interrupt on the nonnegative-to-negative transition");
    check(!s.take_decrementer_interrupt() && s.decrementer_interrupt_pending &&
          s.pc == 0x62F0U,
          "DEC interrupt remains pending while MSR external-interrupt enable is clear");
    s.msr = 0x8000U;
    check(s.take_decrementer_interrupt() && !s.decrementer_interrupt_pending &&
          s.exception_pending && s.exception_vector == 0x900U &&
          s.srr0 == 0x62F0U && s.srr1 == 0x8000U && s.pc == 0x900U,
          "enabled DEC interrupt enters vector 0x900 and saves machine state");
    s.reset(0x6300);
    s.write_decrementer(0xFFFFFFFFU);
    s.advance_decrementer(5U);
    check(s.decrementer == 0xFFFFFFFAU && !s.decrementer_interrupt_pending,
          "DEC already negative does not generate a duplicate edge-triggered request");

    // Pending interrupt arbitration: external input precedes DEC and the
    // lower-priority request remains latched until the next boundary.
    s.reset(0x6310);
    s.msr = 0x8000U;
    s.request_decrementer_interrupt();
    s.request_external_interrupt();
    check(s.take_pending_interrupt() && s.exception_vector == 0x500U &&
          s.srr0 == 0x6310U && !s.external_interrupt_pending &&
          s.decrementer_interrupt_pending,
          "pending external interrupt is delivered before DEC");
    s.clear_exception();
    s.pc = 0x6320U;
    s.msr = 0x8000U;
    check(s.take_pending_interrupt() && s.exception_vector == 0x900U &&
          s.srr0 == 0x6320U && !s.decrementer_interrupt_pending,
          "latched DEC interrupt is delivered after external interrupt");

    // 64-bit integer multiply/divide subset. High-half multiplication uses
    // portable 32-bit limbs and is therefore valid on MSVC as well as GCC/Clang.
    s.reset(0x6400U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = 2U;
    check(execute(s, x_form(3, 4, 5, 233)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX - 1U,
          "MULLD returns the low 64 bits without compiler-specific wide integers");
    s.reset(0x6410U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = UINT64_MAX;
    check(execute(s, x_form(3, 4, 5, 9)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX - 1U,
          "MULHDU returns the unsigned high half of a 64-bit product");
    s.reset(0x6420U);
    s.gpr[4] = UINT64_MAX; // -1
    s.gpr[5] = 3U;
    check(execute(s, x_form(3, 4, 5, 73)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX,
          "MULHD returns the signed high half of a negative product");
    s.reset(0x6430U);
    s.gpr[4] = std::bit_cast<std::uint64_t>(INT64_MIN);
    s.gpr[5] = 2U;
    check(execute(s, x_form(3, 4, 5, 73)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX,
          "MULHD handles the most-negative signed operand without overflow");
    s.reset(0x6440U);
    s.gpr[4] = std::bit_cast<std::uint64_t>(INT64_MIN);
    s.gpr[5] = UINT64_MAX; // -1
    check(execute(s, x_form(3, 4, 5, 489)) == StepResult::Executed &&
          s.gpr[3] == 0U,
          "DIVD avoids signed overflow for INT64_MIN divided by -1");
    s.reset(0x6450U);
    s.gpr[4] = 100U;
    s.gpr[5] = 9U;
    check(execute(s, x_form(3, 4, 5, 489)) == StepResult::Executed &&
          s.gpr[3] == 11U,
          "DIVD performs signed doubleword division");
    s.reset(0x6460U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = 3U;
    check(execute(s, x_form(3, 4, 5, 457)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX / 3U,
          "DIVDU performs unsigned doubleword division");
    s.reset(0x6470U);
    s.gpr[4] = 99U;
    s.gpr[5] = 0U;
    s.xer = std::uint64_t{1} << 31U;
    check(execute(s, x_form(3, 4, 5, 1001)) == StepResult::Executed &&
          s.gpr[3] == 0U && (s.xer & (std::uint64_t{1} << 30U)) != 0U &&
          (s.xer & (std::uint64_t{1} << 31U)) != 0U,
          "DIVDO reports divide-by-zero overflow and preserves sticky SO");
    s.reset(0x6480U);
    s.gpr[4] = 99U;
    s.gpr[5] = 0U;
    check(execute(s, x_form(3, 4, 5, 969)) == StepResult::Executed &&
          s.gpr[3] == 0U &&
          (s.xer & (std::uint64_t{1} << 30U)) != 0U,
          "DIVDUO reports divide-by-zero overflow");

    s.reset(0x6490U);
    s.gpr[4] = std::uint64_t{1} << 63U;
    s.gpr[5] = 2U;
    check(execute(s, x_form(3, 4, 5, 745)) == StepResult::Executed &&
          s.gpr[3] == 0U &&
          (s.xer & (std::uint64_t{1} << 30U)) != 0U &&
          (s.xer & (std::uint64_t{1} << 31U)) != 0U,
          "MULLDO detects signed doubleword multiplication overflow");
    s.reset(0x64A0U);
    s.gpr[4] = 6U;
    s.gpr[5] = 7U;
    s.xer = (std::uint64_t{1} << 30U) | (std::uint64_t{1} << 31U);
    check(execute(s, x_form(3, 4, 5, 745)) == StepResult::Executed &&
          s.gpr[3] == 42U &&
          (s.xer & (std::uint64_t{1} << 30U)) == 0U &&
          (s.xer & (std::uint64_t{1} << 31U)) != 0U,
          "MULLDO clears OV after a non-overflowing product and preserves sticky SO");
    s.reset(0x64B0U);
    s.gpr[4] = std::bit_cast<std::uint64_t>(INT64_MIN);
    s.gpr[5] = UINT64_MAX;
    check(execute(s, x_form(3, 4, 5, 1001)) == StepResult::Executed &&
          s.gpr[3] == 0U &&
          (s.xer & (std::uint64_t{1} << 30U)) != 0U &&
          (s.xer & (std::uint64_t{1} << 31U)) != 0U,
          "DIVDO detects the signed INT64_MIN divided by -1 overflow case");
    s.reset(0x64C0U);
    s.gpr[4] = std::bit_cast<std::uint64_t>(-100LL);
    s.gpr[5] = 9U;
    check(execute(s, x_form(3, 4, 5, 1001)) == StepResult::Executed &&
          s.gpr[3] == std::bit_cast<std::uint64_t>(-11LL) &&
          (s.xer & (std::uint64_t{1} << 30U)) == 0U,
          "DIVDO performs signed division and clears OV on success");

    // Carry-chain integer instructions: verify both the arithmetic result
    // and XER[CA] for carry-in and no-borrow semantics.
    constexpr std::uint64_t test_xer_ca = std::uint64_t{1} << 29U;
    s.reset(0x6500U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = 0U;
    check(execute(s, x_form(3, 4, 5, 138)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX && (s.xer & test_xer_ca) == 0U,
          "ADDE with carry-in clear preserves maximum operand without carry-out");
    s.reset(0x6510U);
    s.gpr[4] = UINT64_MAX;
    s.gpr[5] = 0U;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 5, 138)) == StepResult::Executed &&
          s.gpr[3] == 0U && (s.xer & test_xer_ca) != 0U,
          "ADDE consumes carry-in and reports carry-out");
    s.reset(0x6520U);
    s.gpr[4] = 5U;
    s.gpr[5] = 5U;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 5, 136)) == StepResult::Executed &&
          s.gpr[3] == 0U && (s.xer & test_xer_ca) != 0U,
          "SUBFE with carry-in set computes RB minus RA without borrow");
    s.reset(0x6530U);
    s.gpr[4] = 5U;
    s.gpr[5] = 5U;
    s.xer = 0U;
    check(execute(s, x_form(3, 4, 5, 136)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX && (s.xer & test_xer_ca) == 0U,
          "SUBFE with carry-in clear subtracts the borrow and clears CA");
    s.reset(0x6540U);
    s.gpr[4] = UINT64_MAX;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 0, 202)) == StepResult::Executed &&
          s.gpr[3] == 0U && (s.xer & test_xer_ca) != 0U,
          "ADDZE propagates carry-in through the zero-extended operand");
    s.reset(0x6550U);
    s.gpr[4] = 0U;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 0, 200)) == StepResult::Executed &&
          s.gpr[3] == 0U && (s.xer & test_xer_ca) != 0U,
          "SUBFZE propagates carry-in through the complemented operand");
    s.reset(0x6560U);
    s.gpr[4] = 0U;
    s.xer = 0U;
    check(execute(s, x_form(3, 4, 0, 200)) == StepResult::Executed &&
          s.gpr[3] == UINT64_MAX && (s.xer & test_xer_ca) == 0U,
          "SUBFZE without carry-in produces negative one and clears CA");

    // OE forms must set OV on signed overflow, keep SO sticky, and clear
    // OV without clearing an already-set SO when the next operation fits.
    constexpr std::uint64_t test_xer_ov = std::uint64_t{1} << 30U;
    constexpr std::uint64_t test_xer_so = std::uint64_t{1} << 31U;
    s.reset(0x6570U);
    s.gpr[4] = 0x7FFFFFFFFFFFFFFFULL;
    s.gpr[5] = 0U;
    check(execute(s, x_form(3, 4, 5, 650)) == StepResult::Executed &&
          s.gpr[3] == 0x7FFFFFFFFFFFFFFFULL &&
          (s.xer & (test_xer_ov | test_xer_so)) == 0U,
          "ADDEO clears OV and preserves clear SO when no signed overflow occurs");
    s.reset(0x6580U);
    s.gpr[4] = 0x7FFFFFFFFFFFFFFFULL;
    s.gpr[5] = 0U;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 5, 650)) == StepResult::Executed &&
          s.gpr[3] == 0x8000000000000000ULL &&
          (s.xer & (test_xer_ov | test_xer_so)) == (test_xer_ov | test_xer_so),
          "ADDEO detects signed overflow caused by carry-in");
    s.reset(0x6590U);
    s.gpr[4] = 7U;
    s.gpr[5] = 8U;
    s.xer = test_xer_so | test_xer_ov;
    check(execute(s, x_form(3, 4, 5, 650)) == StepResult::Executed &&
          s.gpr[3] == 15U && (s.xer & test_xer_ov) == 0U &&
          (s.xer & test_xer_so) != 0U,
          "ADDEO clears OV after a fitting result but preserves sticky SO");
    s.reset(0x65A0U);
    s.gpr[4] = 0x8000000000000000ULL;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 0, 714)) == StepResult::Executed &&
          s.gpr[3] == 0x8000000000000001ULL &&
          (s.xer & test_xer_ov) == 0U,
          "ADDZEO does not report overflow for a negative operand plus one");
    s.reset(0x65B0U);
    s.gpr[4] = 0x7FFFFFFFFFFFFFFFULL;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 0, 714)) == StepResult::Executed &&
          s.gpr[3] == 0x8000000000000000ULL &&
          (s.xer & (test_xer_ov | test_xer_so)) == (test_xer_ov | test_xer_so),
          "ADDZEO reports signed overflow at the positive boundary");
    s.reset(0x65C0U);
    s.gpr[4] = 0x8000000000000000ULL;
    s.xer = test_xer_ca;
    check(execute(s, x_form(3, 4, 0, 712)) == StepResult::Executed &&
          s.gpr[3] == 0x8000000000000000ULL &&
          (s.xer & (test_xer_ov | test_xer_so)) == (test_xer_ov | test_xer_so),
          "SUBFZEO reports signed overflow when carry-in crosses the positive boundary");
    s.reset(0x65D0U);
    s.gpr[4] = 0x7FFFFFFFFFFFFFFFULL;
    s.xer = 0U;
    check(execute(s, x_form(3, 4, 0, 712)) == StepResult::Executed &&
          s.gpr[3] == 0x8000000000000000ULL &&
          (s.xer & test_xer_ov) == 0U,
          "SUBFZEO avoids signed overflow when complemented operand crosses to INT64_MIN");
    // LSWI/STSWI transfer byte strings through sequential GPRs in big-endian
    // order, wrap at r31, and treat NB=0 as a 32-byte transfer.
    {
        std::array<std::uint8_t, 48> string_memory{};
        for (unsigned i = 0; i < string_memory.size(); ++i)
            string_memory[i] = static_cast<std::uint8_t>(i + 1U);
        s.reset(0x65E0U);
        s.gpr[4] = 8U;
        check(execute(s, x_form(30U, 4U, 5U, 597U), string_memory) ==
                  StepResult::Executed &&
              s.gpr[30] == 0x090A0B0CU && s.gpr[31] == 0x0D000000U,
              "LSWI loads five bytes into consecutive GPRs with zero padding");
        s.reset(0x65E4U);
        s.gpr[4] = 16U;
        s.gpr[31] = 0xA1B2C3D4U;
        s.gpr[0] = 0xE5F60708U;
        check(execute(s, x_form(31U, 4U, 6U, 725U), string_memory) ==
                  StepResult::Executed &&
              string_memory[16] == 0xA1U && string_memory[17] == 0xB2U &&
              string_memory[18] == 0xC3U && string_memory[19] == 0xD4U &&
              string_memory[20] == 0xE5U && string_memory[21] == 0xF6U,
              "STSWI stores six bytes across r31-to-r0 wrap in big-endian order");
        s.reset(0x65E8U);
        s.gpr[4] = 0U;
        check(execute(s, x_form(5U, 4U, 0U, 597U), string_memory) ==
                  StepResult::Executed &&
              s.gpr[5] == 0x01020304U && s.gpr[12] == 0x1D1E1F20U,
              "LSWI NB=0 transfers all 32 bytes");
        std::array<std::uint8_t, 8> short_memory{};
        short_memory.fill(0x5AU);
        s.reset(0x65ECU);
        s.gpr[4] = 6U;
        s.gpr[7] = 0x1122334455667788ULL;
        check(execute(s, x_form(7U, 4U, 9U, 597U), short_memory) ==
                  StepResult::MemoryFault &&
              s.gpr[7] == 0x1122334455667788ULL,
              "LSWI memory fault leaves destination GPRs unchanged");
        s.reset(0x65F0U);
        s.gpr[4] = 6U;
        s.gpr[7] = 0xAABBCCDDU;
        check(execute(s, x_form(7U, 4U, 9U, 725U), short_memory) ==
                  StepResult::MemoryFault &&
              std::all_of(short_memory.begin(), short_memory.end(),
                          [](std::uint8_t value) { return value == 0x5AU; }),
              "STSWI memory fault leaves guest memory unchanged");
    }

    // Indexed string transfers use XER[BC] and RA+RB, not RB as a byte count.
    {
        std::array<std::uint8_t, 128> indexed_memory{};
        for (unsigned i = 0; i < indexed_memory.size(); ++i)
            indexed_memory[i] = static_cast<std::uint8_t>(i + 1U);
        s.reset(0x6600U);
        s.gpr[4] = 8U;
        s.gpr[5] = 3U;
        s.xer = 5U;
        check(execute(s, x_form(30U, 4U, 5U, 533U), indexed_memory) ==
                  StepResult::Executed &&
              s.gpr[30] == 0x0C0D0E0FU && s.gpr[31] == 0x10000000U &&
              s.xer == 5U,
              "LSWX loads XER[BC] bytes from RA+RB and preserves byte count");

        s.reset(0x6604U);
        s.gpr[4] = 16U;
        s.gpr[5] = 2U;
        s.gpr[31] = 0xA1B2C3D4U;
        s.gpr[0] = 0xE5F60708U;
        s.xer = 6U;
        check(execute(s, x_form(31U, 4U, 5U, 661U), indexed_memory) ==
                  StepResult::Executed &&
              indexed_memory[18] == 0xA1U && indexed_memory[19] == 0xB2U &&
              indexed_memory[20] == 0xC3U && indexed_memory[21] == 0xD4U &&
              indexed_memory[22] == 0xE5U && indexed_memory[23] == 0xF6U &&
              s.xer == 6U,
              "STSWX stores XER[BC] bytes across r31-to-r0 wrap and preserves byte count");

        s.reset(0x6608U);
        s.gpr[4] = 0U;
        s.gpr[5] = 0U;
        s.xer = 0x80U;
        check(execute(s, x_form(7U, 4U, 5U, 533U), indexed_memory) ==
                  StepResult::Executed && s.gpr[7] == 0U && s.xer == 0x80U,
              "LSWX with XER[BC]=0 performs no transfer and preserves XER");

        std::array<std::uint8_t, 8> short_memory{};
        short_memory.fill(0x5AU);
        s.reset(0x660CU);
        s.gpr[4] = 0U;
        s.gpr[5] = 0U;
        s.gpr[7] = 0x1122334455667788ULL;
        s.xer = 9U;
        check(execute(s, x_form(7U, 4U, 5U, 533U), short_memory) ==
                  StepResult::MemoryFault &&
              s.gpr[7] == 0x1122334455667788ULL && s.xer == 9U,
              "LSWX memory fault preserves destination GPRs and XER[BC]");
        s.reset(0x6610U);
        s.gpr[4] = 0U;
        s.gpr[5] = 0U;
        s.gpr[7] = 0xAABBCCDDU;
        s.xer = 9U;
        check(execute(s, x_form(7U, 4U, 5U, 661U), short_memory) ==
                  StepResult::MemoryFault && s.xer == 9U &&
              std::all_of(short_memory.begin(), short_memory.end(),
                          [](std::uint8_t value) { return value == 0x5AU; }),
              "STSWX memory fault preserves guest memory and XER[BC]");
    }

    if (failures == 0) std::cout << "Onix360 PowerPC interpreter tests passed\n";

    // A PTE write invalidates translations whose PTE metadata shares the
    // modified physical backing page, but must retain unrelated cached pages.
    {
        onix360::memory::PhysicalMemory selective_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable selective_htab;
        onix360::cpu::XenonThreadState selective_state;
        constexpr std::uint32_t vsid = 0x612345U;
        constexpr std::uint64_t changed_ea = 0x12000000ULL;
        constexpr std::uint32_t old_frame = 0x30000U;
        constexpr std::uint32_t new_frame = 0x50000U;
        constexpr std::uint32_t independent_frame = 0x70000U;
        const std::array<std::uint8_t, 4> changed_old{0x10U,0x20U,0x30U,0x40U};
        const std::array<std::uint8_t, 4> changed_new{0x91U,0x82U,0x73U,0x64U};
        const std::array<std::uint8_t, 4> independent_data{0xA1U,0xB2U,0xC3U,0xD4U};
        check(selective_htab.configure(0x10000U, 1024U, selective_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              selective_htab.insert(vsid, changed_ea, old_frame, 2U,
                                    selective_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              selective_ram.write(old_frame, changed_old) ==
                  onix360::memory::MemoryResult::Ok &&
              selective_ram.write(new_frame, changed_new) ==
                  onix360::memory::MemoryResult::Ok &&
              selective_ram.write(independent_frame, independent_data) ==
                  onix360::memory::MemoryResult::Ok,
              "configures primary HTAB mapping and data frames for selective cache invalidation");
        const auto changed_pte = selective_htab.lookup(
            vsid, changed_ea, selective_ram);
        std::uint64_t independent_ea = 0U;
        onix360::memory::PowerPcHashedPageTable::Lookup independent_pte{};
        bool found_independent_pte_page = false;
        for (std::uint64_t page = 1U; page < 512U; ++page) {
            const auto candidate = changed_ea + page * 0x1000U;
            if (selective_htab.insert(vsid, candidate, independent_frame, 2U,
                                      selective_ram) !=
                onix360::memory::MemoryResult::Ok)
                continue;
            const auto candidate_pte = selective_htab.lookup(
                vsid, candidate, selective_ram);
            if (candidate_pte.result == onix360::memory::MemoryResult::Ok &&
                (candidate_pte.pte_address & ~std::uint64_t{0xFFFU}) !=
                    (changed_pte.pte_address & ~std::uint64_t{0xFFFU})) {
                independent_ea = candidate;
                independent_pte = candidate_pte;
                found_independent_pte_page = true;
                break;
            }
        }
        check(changed_pte.result == onix360::memory::MemoryResult::Ok &&
              found_independent_pte_page,
              "finds a second mapping whose PTE resides on a different physical metadata page");
        selective_state.reset();
        selective_state.segment_registers[1] = vsid;
        onix360::cpu::AddressSpaceMemoryBus selective_bus{
            nullptr, &selective_ram, &selective_state, &selective_htab};
        const auto selective_callbacks = selective_bus.callbacks();
        std::array<std::uint8_t, 4> changed_read{}, independent_read{};
        check(selective_callbacks.read(selective_callbacks.context,
                                       changed_ea, changed_read) &&
              selective_callbacks.read(selective_callbacks.context,
                                       independent_ea, independent_read) &&
              changed_read == changed_old &&
              independent_read == independent_data,
              "warms two independent HTAB translation-cache entries");
        const auto lookups_before_pte_change =
            selective_htab.lookup_counters().lookups;
        check(selective_ram.write_u32_be(
                  changed_pte.pte_address + 4U, new_frame | 2U) ==
                  onix360::memory::MemoryResult::Ok,
              "rewrites only the first mapping PTE1");
        changed_read.fill(0U);
        check(selective_callbacks.read(selective_callbacks.context,
                                       changed_ea, changed_read) &&
              changed_read == changed_new &&
              selective_htab.lookup_counters().lookups >
                  lookups_before_pte_change,
              "changed mapping is re-walked and observes its replacement frame");
        const auto lookups_after_changed_page =
            selective_htab.lookup_counters().lookups;
        independent_read.fill(0U);
        check(selective_callbacks.read(selective_callbacks.context,
                                       independent_ea, independent_read) &&
              independent_read == independent_data &&
              selective_htab.lookup_counters().lookups ==
                  lookups_after_changed_page,
              "unrelated cached mapping remains valid without another HTAB walk");
        // Clearing PTE0.Valid must also invalidate the cached translation:
        // the next access must walk the table and observe an unmapped page.
        const auto lookups_before_invalidate =
            selective_htab.lookup_counters().lookups;
        check(selective_ram.write_u32_be(changed_pte.pte_address, 0U) ==
                  onix360::memory::MemoryResult::Ok,
              "clears the valid bit in the remapped guest PTE0");
        changed_read.fill(0U);
        const bool invalid_mapping_read = selective_callbacks.read(
            selective_callbacks.context, changed_ea, changed_read);
        const auto invalid_mapping_access = selective_bus.last_access();
        check(!invalid_mapping_read &&
              selective_htab.lookup_counters().lookups >
                  lookups_before_invalidate &&
              invalid_mapping_access.result ==
                  onix360::memory::MemoryResult::Unmapped,
              "invalidated cached translation is re-walked and rejected when PTE0.Valid is clear");
        independent_read.fill(0U);
        const auto lookups_before_independent_recheck =
            selective_htab.lookup_counters().lookups;
        check(selective_callbacks.read(selective_callbacks.context,
                                       independent_ea, independent_read) &&
              independent_read == independent_data &&
              selective_htab.lookup_counters().lookups ==
                  lookups_before_independent_recheck,
              "unrelated cached translation survives invalidation of the first PTE");
        (void)independent_pte;
    }


    // Force a mapping into the secondary hash group by filling every slot
    // in its primary group. Its cached translation must still track PTE edits
    // without disturbing an unrelated mapping in a different PTE page.
    {
        onix360::memory::PhysicalMemory collision_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable collision_htab;
        onix360::cpu::XenonThreadState collision_state;
        constexpr std::uint32_t collision_vsid = 0x523456U;
        constexpr std::uint64_t secondary_ea = 0x10000000ULL;
        constexpr std::uint32_t first_frame = 0x30000U;
        constexpr std::uint32_t replacement_frame = 0x50000U;
        constexpr std::uint32_t unrelated_frame = 0x70000U;
        const std::array<std::uint8_t, 4> first_data{0x11U,0x22U,0x33U,0x44U};
        const std::array<std::uint8_t, 4> replacement_data{0x91U,0x82U,0x73U,0x64U};
        const std::array<std::uint8_t, 4> unrelated_data{0xA1U,0xB2U,0xC3U,0xD4U};
        check(collision_htab.configure(0x10000U, 1024U, collision_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              collision_ram.write(first_frame, first_data) ==
                  onix360::memory::MemoryResult::Ok &&
              collision_ram.write(replacement_frame, replacement_data) ==
                  onix360::memory::MemoryResult::Ok &&
              collision_ram.write(unrelated_frame, unrelated_data) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB secondary-group collision fixture");
        bool primary_group_filled = true;
        for (std::uint64_t slot = 1U; slot <=
             onix360::memory::PowerPcHashedPageTable::entries_per_group; ++slot) {
            const auto colliding_ea = secondary_ea + slot * 0x400000ULL;
            if (collision_htab.insert(collision_vsid, colliding_ea,
                                      first_frame, 2U, collision_ram) !=
                onix360::memory::MemoryResult::Ok) {
                primary_group_filled = false;
                break;
            }
        }
        check(primary_group_filled,
              "fills all eight PTE slots in the target primary hash group");
        check(collision_htab.insert(collision_vsid, secondary_ea,
                                    first_frame, 2U, collision_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "inserts target mapping through its secondary hash group");
        const auto secondary_pte = collision_htab.lookup(
            collision_vsid, secondary_ea, collision_ram);
        check(secondary_pte.result == onix360::memory::MemoryResult::Ok &&
              secondary_pte.secondary,
              "lookup identifies the target mapping as a secondary-hash PTE");

        std::uint64_t unrelated_ea = 0U;
        onix360::memory::PowerPcHashedPageTable::Lookup unrelated_pte{};
        bool found_unrelated_page = false;
        for (std::uint64_t page = 1U; page < 1024U; ++page) {
            const auto candidate = secondary_ea + page * 0x1000ULL;
            if (collision_htab.insert(collision_vsid, candidate,
                                      unrelated_frame, 2U, collision_ram) !=
                onix360::memory::MemoryResult::Ok)
                continue;
            const auto candidate_pte = collision_htab.lookup(
                collision_vsid, candidate, collision_ram);
            if (candidate_pte.result == onix360::memory::MemoryResult::Ok &&
                (candidate_pte.pte_address & ~std::uint64_t{0xFFFU}) !=
                    (secondary_pte.pte_address & ~std::uint64_t{0xFFFU})) {
                unrelated_ea = candidate;
                unrelated_pte = candidate_pte;
                found_unrelated_page = true;
                break;
            }
        }
        check(found_unrelated_page,
              "finds an unrelated mapping in a distinct physical PTE metadata page");
        collision_state.reset();
        collision_state.segment_registers[1] = collision_vsid;
        onix360::cpu::AddressSpaceMemoryBus collision_bus{
            nullptr, &collision_ram, &collision_state, &collision_htab};
        const auto collision_callbacks = collision_bus.callbacks();
        std::array<std::uint8_t, 4> secondary_read{}, unrelated_read{};
        check(collision_callbacks.read(collision_callbacks.context,
                                       secondary_ea, secondary_read) &&
              collision_callbacks.read(collision_callbacks.context,
                                       unrelated_ea, unrelated_read) &&
              secondary_read == first_data &&
              unrelated_read == unrelated_data,
              "warms secondary and unrelated HTAB cache entries");
        const auto lookups_before_secondary_remap =
            collision_htab.lookup_counters().lookups;
        check(collision_ram.write_u32_be(
                  secondary_pte.pte_address + 4U,
                  replacement_frame | 2U) ==
                  onix360::memory::MemoryResult::Ok,
              "rewrites PTE1 belonging to the secondary hash group");
        secondary_read.fill(0U);
        check(collision_callbacks.read(collision_callbacks.context,
                                       secondary_ea, secondary_read) &&
              secondary_read == replacement_data &&
              collision_htab.lookup_counters().lookups >
                  lookups_before_secondary_remap,
              "secondary-hash cache entry is refreshed after PTE1 remap");
        const auto lookups_after_secondary_remap =
            collision_htab.lookup_counters().lookups;
        unrelated_read.fill(0U);
        check(collision_callbacks.read(collision_callbacks.context,
                                       unrelated_ea, unrelated_read) &&
              unrelated_read == unrelated_data &&
              collision_htab.lookup_counters().lookups ==
                  lookups_after_secondary_remap,
              "unrelated cache entry survives secondary PTE1 remap");
        check(collision_ram.write_u32_be(secondary_pte.pte_address, 0U) ==
                  onix360::memory::MemoryResult::Ok,
              "clears PTE0.Valid for the secondary-hash mapping");
        secondary_read.fill(0U);
        const bool removed_secondary_read = collision_callbacks.read(
            collision_callbacks.context, secondary_ea, secondary_read);
        check(!removed_secondary_read &&
              collision_bus.last_access().result ==
                  onix360::memory::MemoryResult::Unmapped,
              "removed secondary-hash PTE is rejected after a fresh lookup");
        unrelated_read.fill(0U);
        const auto lookups_before_unrelated_final =
            collision_htab.lookup_counters().lookups;
        check(collision_callbacks.read(collision_callbacks.context,
                                       unrelated_ea, unrelated_read) &&
              unrelated_read == unrelated_data &&
              collision_htab.lookup_counters().lookups ==
                  lookups_before_unrelated_final,
              "unrelated mapping remains cached after secondary PTE removal");
        (void)unrelated_pte;
    }


    // The 64-entry translation cache uses round-robin replacement. Verify
    // that the 65th distinct page evicts only the oldest entry, then that
    // subsequent misses advance the replacement slot predictably.
    {
        onix360::memory::PhysicalMemory cache_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable cache_htab;
        onix360::cpu::XenonThreadState cache_state;
        constexpr std::uint32_t cache_vsid = 0x334455U;
        constexpr std::uint64_t cache_base_ea = 0x14000000ULL;
        constexpr std::uint32_t cache_frame = 0x30000U;
        constexpr std::size_t cache_capacity = 64U;
        constexpr std::size_t page_count = cache_capacity + 1U;
        const std::array<std::uint8_t, 4> cache_payload{
            0xC1U, 0xD2U, 0xE3U, 0xF4U};
        check(cache_htab.configure(0x10000U, 1024U, cache_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              cache_ram.write(cache_frame, cache_payload) ==
                  onix360::memory::MemoryResult::Ok,
              "configures HTAB cache-capacity fixture");
        bool all_pages_mapped = true;
        for (std::size_t page = 0; page < page_count; ++page) {
            const auto ea = cache_base_ea + page * 0x1000ULL;
            if (cache_htab.insert(cache_vsid, ea, cache_frame, 2U,
                                  cache_ram) !=
                onix360::memory::MemoryResult::Ok) {
                all_pages_mapped = false;
                break;
            }
        }
        check(all_pages_mapped,
              "maps 65 distinct effective pages for a 64-entry cache");
        cache_state.reset();
        cache_state.segment_registers[1] = cache_vsid;
        onix360::cpu::AddressSpaceMemoryBus cache_bus{
            nullptr, &cache_ram, &cache_state, &cache_htab};
        const auto cache_callbacks = cache_bus.callbacks();
        std::array<std::uint8_t, 4> cache_read{};
        bool warmed_all_slots = true;
        for (std::size_t page = 0; page < cache_capacity; ++page) {
            cache_read.fill(0U);
            const auto ea = cache_base_ea + page * 0x1000ULL;
            if (!cache_callbacks.read(cache_callbacks.context, ea, cache_read) ||
                cache_read != cache_payload) {
                warmed_all_slots = false;
                break;
            }
        }
        check(warmed_all_slots,
              "warms all 64 hashed translation cache entries");
        const auto lookups_before_overflow =
            cache_htab.lookup_counters().lookups;
        cache_read.fill(0U);
        check(cache_callbacks.read(
                  cache_callbacks.context,
                  cache_base_ea + cache_capacity * 0x1000ULL, cache_read) &&
              cache_read == cache_payload &&
              cache_htab.lookup_counters().lookups ==
                  lookups_before_overflow + 1U,
              "65th distinct page incurs one HTAB walk and replaces oldest cache entry");
        const auto lookups_after_overflow =
            cache_htab.lookup_counters().lookups;
        cache_read.fill(0U);
        check(cache_callbacks.read(cache_callbacks.context,
                                   cache_base_ea + 0x1000ULL, cache_read) &&
              cache_read == cache_payload &&
              cache_htab.lookup_counters().lookups ==
                  lookups_after_overflow,
              "second-oldest entry remains cached after first-slot eviction");
        cache_read.fill(0U);
        check(cache_callbacks.read(cache_callbacks.context,
                                   cache_base_ea, cache_read) &&
              cache_read == cache_payload &&
              cache_htab.lookup_counters().lookups ==
                  lookups_after_overflow + 1U,
              "oldest entry is evicted and must be walked again");
        const auto lookups_after_oldest_refill =
            cache_htab.lookup_counters().lookups;
        cache_read.fill(0U);
        check(cache_callbacks.read(cache_callbacks.context,
                                   cache_base_ea + 0x1000ULL, cache_read) &&
              cache_read == cache_payload &&
              cache_htab.lookup_counters().lookups ==
                  lookups_after_oldest_refill + 1U,
              "round-robin replacement advances to the next cache slot");
    }


    // Reconfiguring SDR1 changes the active HTAB and must invalidate every
    // cached translation. A rejected SDR1 value must leave the prior setup
    // and its cache usable.
    {
        onix360::memory::PhysicalMemory sdr1_ram(1U << 20U);
        onix360::memory::PowerPcHashedPageTable sdr1_htab;
        onix360::cpu::XenonThreadState sdr1_state;
        constexpr std::uint32_t sdr1_vsid = 0x456789U;
        constexpr std::uint64_t sdr1_ea = 0x22000120ULL;
        constexpr std::uint32_t old_frame = 0x30000U;
        constexpr std::uint32_t new_frame = 0x50000U;
        const std::array<std::uint8_t, 4> old_table_data{
            0x12U, 0x34U, 0x56U, 0x78U};
        const std::array<std::uint8_t, 4> new_table_data{
            0x9AU, 0xBCU, 0xDEU, 0xF0U};
        check(sdr1_htab.configure(0x10000U, 1024U, sdr1_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              sdr1_htab.insert(sdr1_vsid, sdr1_ea, old_frame, 2U,
                               sdr1_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              sdr1_ram.write(old_frame + 0x120U, old_table_data) ==
                  onix360::memory::MemoryResult::Ok &&
              sdr1_ram.write(new_frame + 0x120U, new_table_data) ==
                  onix360::memory::MemoryResult::Ok,
              "prepares original HTAB and data for SDR1 reconfiguration");
        sdr1_state.reset();
        sdr1_state.segment_registers[2] = sdr1_vsid;
        onix360::cpu::AddressSpaceMemoryBus sdr1_bus{
            nullptr, &sdr1_ram, &sdr1_state, &sdr1_htab};
        const auto sdr1_callbacks = sdr1_bus.callbacks();
        std::array<std::uint8_t, 4> sdr1_read{};
        check(sdr1_callbacks.read(sdr1_callbacks.context, sdr1_ea, sdr1_read) &&
              sdr1_read == old_table_data &&
              std::any_of(sdr1_bus.hashed_translation_cache.begin(),
                          sdr1_bus.hashed_translation_cache.end(),
                          [](const auto& entry) { return entry.valid; }),
              "warms a translation from the original SDR1 table");
        // Execute guest MTSPR against the real AddressSpaceMemoryBus callback.
        sdr1_state.gpr[6] = 0x00010000U;
        const auto sdr1_generation_before_guest_write =
            sdr1_htab.configuration_generation();
        check(onix360::cpu::execute(
                  sdr1_state, encode_spr(6, 25, 467), {}, nullptr,
                  &sdr1_callbacks) == onix360::cpu::StepResult::Executed &&
              sdr1_state.sdr1 == 0x00010000U &&
              sdr1_htab.configuration_generation() !=
                  sdr1_generation_before_guest_write &&
              std::none_of(sdr1_bus.hashed_translation_cache.begin(),
                           sdr1_bus.hashed_translation_cache.end(),
                           [](const auto& entry) { return entry.valid; }),
              "guest MTSPR SDR1 reaches the real OEA bus and flushes its translation cache");
        sdr1_read.fill(0U);
        check(sdr1_callbacks.read(sdr1_callbacks.context, sdr1_ea, sdr1_read) &&
              sdr1_read == old_table_data,
              "translation refills after guest SDR1 reprogramming");
        sdr1_state.gpr[6] = 0x0002FE00U;
        const auto invalid_sdr1_result = onix360::cpu::execute(
            sdr1_state, encode_spr(6, 25, 467), {}, nullptr, &sdr1_callbacks);
        sdr1_read.fill(0U);
        check(invalid_sdr1_result == onix360::cpu::StepResult::MemoryFault &&
              sdr1_state.sdr1 == 0x00010000U &&
              sdr1_callbacks.read(sdr1_callbacks.context, sdr1_ea, sdr1_read) &&
              sdr1_read == old_table_data,
              "guest MTSPR rejects malformed SDR1 without destroying the active translation");
        check(sdr1_htab.configure(0x20000U, 1024U, sdr1_ram) ==
                  onix360::memory::MemoryResult::Ok &&
              sdr1_htab.insert(sdr1_vsid, sdr1_ea, new_frame, 2U,
                               sdr1_ram) ==
                  onix360::memory::MemoryResult::Ok,
              "prepares replacement HTAB at a distinct physical base");
        const auto old_generation = sdr1_htab.configuration_generation();
        check(sdr1_bus.configure_htab_from_sdr1(0x00020000U) ==
                  onix360::memory::MemoryResult::Ok &&
              sdr1_htab.configuration_generation() != old_generation &&
              std::none_of(sdr1_bus.hashed_translation_cache.begin(),
                           sdr1_bus.hashed_translation_cache.end(),
                           [](const auto& entry) { return entry.valid; }),
              "valid SDR1 switch advances HTAB generation and flushes all cached translations");
        sdr1_read.fill(0U);
        check(sdr1_callbacks.read(sdr1_callbacks.context, sdr1_ea, sdr1_read) &&
              sdr1_read == new_table_data,
              "next access walks replacement HTAB and observes its physical frame");
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
