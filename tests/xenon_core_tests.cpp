#include "onix360/machine/xenon_core.hpp"
#include <memory>

#include <array>
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {
void kernel_test_service(onix360::cpu::XenonThreadState& state) noexcept {
    state.gpr[3] = 0xBEEFU;
}
int failures = 0;
void check(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
}

int main() {
    using namespace onix360;
    memory::PhysicalMemory ram(0x4000);
    // FPU-unavailable is a distinct Xenon exception, not a generic
    // program/illegal-instruction exception (0x700).
    const std::uint32_t fpu_probe =
        (63U << 26U) | (3U << 21U) | (1U << 16U) |
        (2U << 11U) | (21U << 1U);
    const std::array<std::uint8_t, 4> fpu_probe_bytes{
        static_cast<std::uint8_t>(fpu_probe >> 24U),
        static_cast<std::uint8_t>(fpu_probe >> 16U),
        static_cast<std::uint8_t>(fpu_probe >> 8U),
        static_cast<std::uint8_t>(fpu_probe)};
    check(ram.write(0x180U, fpu_probe_bytes) == memory::MemoryResult::Ok,
          "place FPU instruction for unavailable-unit exception test");
    auto fpu_exception_core_storage = std::make_unique<machine::XenonCore>();
    auto& fpu_exception_core = *fpu_exception_core_storage;
    fpu_exception_core.state.reset(0x180U);
    fpu_exception_core.state.fpr[3] = std::bit_cast<std::uint64_t>(99.0);
    const auto fpu_exception_result = fpu_exception_core.step(ram);
    check(fpu_exception_result == machine::RunResult::ExceptionTaken &&
          fpu_exception_core.state.exception_pending &&
          fpu_exception_core.state.exception_vector == 0x800U &&
          fpu_exception_core.state.pc == 0x800U &&
          std::bit_cast<double>(fpu_exception_core.state.fpr[3]) == 99.0,
          "routes unavailable FPU to 0x800 without changing destination");

    const std::array<std::uint8_t, 4> addi{0x38, 0x60, 0x00, 0x2A};
    check(ram.write(0x100, addi) == memory::MemoryResult::Ok,
          "place ADDI instruction in guest RAM");
    auto core_storage = std::make_unique<machine::XenonCore>();
    auto& core = *core_storage;
    core.state.reset(0x100);
    check(core.step(ram) == machine::RunResult::Executed,
          "core fetches and executes instruction from guest RAM");
    check(core.state.gpr[3] == 42 && core.state.pc == 0x104,
          "core updates GPR and PC after instruction execution");

    // Public Xenon guest-memory helpers must split a range across virtual
    // pages even when those pages are backed by non-contiguous physical RAM.
    memory::PhysicalMemory split_range_ram(0x10000U);
    auto split_range_core_storage = std::make_unique<machine::XenonCore>();
    auto& split_range_core = *split_range_core_storage;
    constexpr std::uint8_t guest_read_write =
        static_cast<std::uint8_t>(memory::Access::Read) |
        static_cast<std::uint8_t>(memory::Access::Write);
    check(split_range_core.map_guest_page(0x3000U, 0x1000U,
              guest_read_write) == memory::MemoryResult::Ok &&
          split_range_core.map_guest_page(0x4000U, 0x5000U,
              guest_read_write) == memory::MemoryResult::Ok,
          "maps non-contiguous backing pages for Xenon bulk guest access");
    const std::array<std::uint8_t, 4> split_first{0x10U,0x20U,0x30U,0x40U};
    const std::array<std::uint8_t, 4> split_second{0x50U,0x60U,0x70U,0x80U};
    check(split_range_ram.write(0x1FFCU, split_first) == memory::MemoryResult::Ok &&
          split_range_ram.write(0x5000U, split_second) == memory::MemoryResult::Ok,
          "seeds non-contiguous physical frames for Xenon bulk guest access");
    std::array<std::uint8_t, 8> split_read{};
    const std::array<std::uint8_t, 8> split_expected{
        0x10U,0x20U,0x30U,0x40U,0x50U,0x60U,0x70U,0x80U};
    check(split_range_core.read_guest(split_range_ram, 0x3FFCU, split_read) ==
              memory::MemoryResult::Ok && split_read == split_expected,
          "Xenon read_guest gathers a range across non-contiguous virtual pages");
    const std::array<std::uint8_t, 8> split_replacement{
        0xA0U,0xB0U,0xC0U,0xD0U,0xE0U,0xF0U,0x11U,0x22U};
    check(split_range_core.write_guest(split_range_ram, 0x3FFCU,
              split_replacement) == memory::MemoryResult::Ok,
          "Xenon write_guest commits a range across non-contiguous virtual pages");
    std::array<std::uint8_t, 4> split_written_first{};
    std::array<std::uint8_t, 4> split_written_second{};
    check(split_range_ram.read(0x1FFCU, split_written_first) ==
              memory::MemoryResult::Ok &&
          split_range_ram.read(0x5000U, split_written_second) ==
              memory::MemoryResult::Ok &&
          std::equal(split_written_first.begin(), split_written_first.end(),
                     split_replacement.begin()) &&
          std::equal(split_written_second.begin(), split_written_second.end(),
                     split_replacement.begin() + 4),
          "Xenon bulk guest store updates both physical frames without flattening them");

    // Count data callbacks independently from instruction fetches.
    memory::PhysicalMemory telemetry_ram(0x4000U);
    const std::array<std::uint8_t,8> telemetry_program{
        0x80,0x64,0x02,0x00, // lwz r3, 0x200(r4)
        0x90,0x64,0x02,0x04  // stw r3, 0x204(r4)
    };
    const std::array<std::uint8_t,4> telemetry_value{0x12,0x34,0x56,0x78};
    check(telemetry_ram.write(0x100U,telemetry_program)==memory::MemoryResult::Ok &&
          telemetry_ram.write(0x200U,telemetry_value)==memory::MemoryResult::Ok,
          "prepares load/store program and guest data for access counters");
    auto telemetry_core_storage = std::make_unique<machine::XenonCore>();
    auto& telemetry_core = *telemetry_core_storage;
    telemetry_core.state.reset(0x100U);
    telemetry_core.state.gpr[4]=0U;
    check(telemetry_core.step(telemetry_ram)==machine::RunResult::Executed &&
          telemetry_core.state.gpr[3]==0x12345678U,
          "guest load executes through instrumented data-read callback");
    check(telemetry_core.step(telemetry_ram)==machine::RunResult::Executed,
          "guest store executes through instrumented data-write callback");
    const auto data_counters=telemetry_core.performance_counters;
    std::array<std::uint8_t,4> telemetry_written{};
    check(data_counters.step_calls==2U &&
          data_counters.guest_instruction_fetches==2U &&
          data_counters.guest_data_reads==1U &&
          data_counters.guest_data_writes==1U &&
          data_counters.mmu_translation_requests==0U &&
          telemetry_ram.read(0x204U,telemetry_written)==memory::MemoryResult::Ok &&
          telemetry_written==telemetry_value,
          "telemetry separates two instruction fetches, one data read and one data write");
    // Virtual page execute permissions must reach the same fetch callback
    // used by XenonCore, not merely pass an AddressSpace translation check.
    memory::PhysicalMemory execute_ram(0x8000);
    memory::AddressSpace execute_space;
    cpu::XenonThreadState execute_state{};
    execute_state.reset(0x1000U);
    check(execute_space.map_page(0x1000U, 0x2000U,
              static_cast<std::uint8_t>(memory::Access::Read) |
              static_cast<std::uint8_t>(memory::Access::Execute)) ==
              memory::MemoryResult::Ok,
          "map guest code page with read and execute permissions");
    const std::array<std::uint8_t,4> execute_addi{0x38,0x60,0x00,0x2A};
    check(execute_ram.write(0x2000U, execute_addi) == memory::MemoryResult::Ok,
          "write instruction bytes to executable physical backing");
    cpu::AddressSpaceMemoryBus execute_bus{
        &execute_space, &execute_ram, &execute_state, nullptr};
    auto execute_callbacks = execute_bus.callbacks();
    std::array<std::uint8_t,4> fetched_instruction{};
    check(execute_callbacks.fetch(execute_callbacks.context, 0x1000U,
              fetched_instruction) && fetched_instruction == execute_addi,
          "Xenon instruction fetch callback reads an executable virtual page");
    std::uint8_t previous_permissions = 0U;
    check(execute_space.protect_range(0x1000U, memory::PhysicalMemory::page_size,
              static_cast<std::uint8_t>(memory::Access::Read), previous_permissions) &&
          previous_permissions == 5U &&
          !execute_callbacks.fetch(execute_callbacks.context, 0x1000U,
              fetched_instruction),
          "removing virtual execute permission blocks Xenon instruction fetch");
    check(execute_space.protect_range(0x1000U, memory::PhysicalMemory::page_size,
              static_cast<std::uint8_t>(memory::Access::Execute), previous_permissions) &&
          previous_permissions == 1U &&
          execute_callbacks.fetch(execute_callbacks.context, 0x1000U,
              fetched_instruction),
          "execute-only virtual page permits fetch while denying data read");
    check(!execute_callbacks.read(execute_callbacks.context, 0x1000U,
              std::span<std::uint8_t>(fetched_instruction.data(), 1U)),
          "execute-only virtual page rejects ordinary data reads");

    memory::AddressSpace transactional_space;
    check(transactional_space.map_page(0x3000U, 0x4000U, 5U) ==
              memory::MemoryResult::Ok,
          "map first page for protection transaction test");
    std::uint8_t unchanged_old_permissions = 0x7FU;
    check(!transactional_space.protect_range(0x3000U,
              memory::PhysicalMemory::page_size * 2U, 1U,
              unchanged_old_permissions) &&
          unchanged_old_permissions == 0x7FU &&
          transactional_space.query_page_mapping(0x3000U)->permissions == 5U,
          "failed multi-page protection leaves every mapped page and output unchanged");
    check(transactional_space.map_bat(0U, 0x01000000U, 0x00000000U,
              memory::AddressSpace::minimum_bat_size, 7U) ==
              memory::MemoryResult::Ok,
          "install BAT mapping for protection exclusion test");
    check(!transactional_space.protect_range(0x01000000U,
              memory::AddressSpace::minimum_bat_size, 1U,
              unchanged_old_permissions) &&
          unchanged_old_permissions == 0x7FU,
          "page protection rejects BAT windows without mutating output state");

    memory::PhysicalMemory privilege_ram(0x4000);
    const std::uint32_t mfmsr_r3 = (31U << 26U) | (3U << 21U) | (83U << 1U);
    const std::array<std::uint8_t,4> mfmsr_bytes{
        static_cast<std::uint8_t>(mfmsr_r3 >> 24U),
        static_cast<std::uint8_t>(mfmsr_r3 >> 16U),
        static_cast<std::uint8_t>(mfmsr_r3 >> 8U),
        static_cast<std::uint8_t>(mfmsr_r3)};
    check(privilege_ram.write(0x100U, mfmsr_bytes) == memory::MemoryResult::Ok,
          "place privileged MFMSR instruction");
    auto privilege_core_storage = std::make_unique<machine::XenonCore>();
    auto& privilege_core = *privilege_core_storage;
    privilege_core.state.reset(0x100U);
    privilege_core.state.msr = (std::uint64_t{1} << 14U);
    check(privilege_core.step(privilege_ram) == machine::RunResult::ExceptionTaken &&
          privilege_core.state.pc == 0x700U &&
          privilege_core.state.srr0 == 0x100U &&
          privilege_core.state.exception_vector == 0x700U,
          "privileged MFMSR delivers a program exception through vector 0x700");
    const std::array<std::uint8_t,4> alias_bytes{0x11,0x22,0x33,0x44};
    std::array<std::uint8_t,4> alias_readback{};
    check(core.write_guest(ram, 0xA0000200U, alias_bytes) == memory::MemoryResult::Ok &&
          core.read_guest(ram, 0xC0000200U, alias_readback) == memory::MemoryResult::Ok &&
          alias_readback == alias_bytes,
          "XenonCore resolves 64 KiB and 16 MiB physical aliases to shared RAM");
    check(machine::XenonCore::classify_guest_address_route(
              0x00002000U, false) ==
              machine::XenonCore::GuestAddressRoute::DirectRam &&
          machine::XenonCore::classify_guest_address_route(
              0x00002000U, true) ==
              machine::XenonCore::GuestAddressRoute::VirtualMmu &&
          machine::XenonCore::classify_guest_address_route(
              0xA0000200U, true) ==
              machine::XenonCore::GuestAddressRoute::PhysicalAlias &&
          machine::XenonCore::classify_guest_address_route(
              0x100000000ULL, true) ==
              machine::XenonCore::GuestAddressRoute::VirtualMmu,
          "shared guest address routing preserves direct, virtual-MMU and physical-alias precedence");

    memory::PhysicalMemory routed_ram(0x4000U);
    auto routed_core_storage = std::make_unique<machine::XenonCore>();
    auto& routed_core = *routed_core_storage;
    const std::array<std::uint8_t,4> conflicting_mapping_bytes{
        0xAAU,0xBBU,0xCCU,0xDDU};
    std::array<std::uint8_t,4> physical_alias_readback{};
    check(routed_core.map_guest_page(0xA0000000U,0x1000U,7U) ==
              memory::MemoryResult::Ok &&
          routed_ram.write(0x1200U,conflicting_mapping_bytes) ==
              memory::MemoryResult::Ok &&
          routed_core.write_guest(routed_ram,0xA0000200U,alias_bytes) ==
              memory::MemoryResult::Ok &&
          routed_core.read_guest(routed_ram,0xC0000200U,alias_readback) ==
              memory::MemoryResult::Ok &&
          alias_readback==alias_bytes &&
          routed_ram.read(0x0200U,physical_alias_readback)==memory::MemoryResult::Ok &&
          physical_alias_readback==alias_bytes &&
          routed_ram.read(0x1200U,alias_readback)==memory::MemoryResult::Ok &&
          alias_readback==conflicting_mapping_bytes,
          "physical aliases bypass conflicting virtual mappings and target shared RAM while guest MMU is enabled");

    check(machine::XenonCore::physical_alias_chunk_size(
              0xBFFFFFFFU, 2U) == 1U &&
          machine::XenonCore::physical_alias_chunk_size(
              0xC0000000U, 2U) == 2U &&
          machine::XenonCore::physical_alias_chunk_size(
              0xDFFFFFFFU, 2U) == 1U &&
          machine::XenonCore::physical_alias_chunk_size(
              0xE0000000U, 2U) == 2U,
          "physical alias transfers split at both 512 MiB window boundaries");
    std::array<std::uint8_t, 2> overflow_probe{0x77U, 0x88U};
    check(core.read_guest(ram, 0xFFFFFFFFULL, overflow_probe) ==
              memory::MemoryResult::OutOfRange &&
          core.write_guest(ram, 0xFFFFFFFFULL, overflow_probe) ==
              memory::MemoryResult::OutOfRange,
          "physical alias transfers reject 32-bit address wrap before touching RAM");
    // LWARX through the Xenon 0xA0000000 alias must retain the same
    // physical reservation identity as a later write through the RAM address.
    const auto indexed_instruction = [](unsigned rt, unsigned ra,
                                        unsigned rb, unsigned xo,
                                        bool record = false) {
        return (31U << 26U) | (rt << 21U) | (ra << 16U) |
               (rb << 11U) | (xo << 1U) | static_cast<unsigned>(record);
    };
    const auto encode_instruction = [](std::uint32_t word) {
        return std::array<std::uint8_t, 4>{
            static_cast<std::uint8_t>(word >> 24U),
            static_cast<std::uint8_t>(word >> 16U),
            static_cast<std::uint8_t>(word >> 8U),
            static_cast<std::uint8_t>(word)};
    };
    const auto alias_lwarx = encode_instruction(
        indexed_instruction(6U, 3U, 4U, 20U));
    const auto alias_stwcx = encode_instruction(
        indexed_instruction(6U, 3U, 4U, 150U, true));
    check(ram.write(0x300U, alias_lwarx) == memory::MemoryResult::Ok &&
          ram.write(0x304U, alias_stwcx) == memory::MemoryResult::Ok,
          "places LWARX/STWCX pair for Xenon physical-alias reservation test");
    auto alias_reservation_core_storage = std::make_unique<machine::XenonCore>();
    auto& alias_reservation_core = *alias_reservation_core_storage;
    alias_reservation_core.state.reset(0x300U);
    alias_reservation_core.state.gpr[3] = 0xA0000000U;
    alias_reservation_core.state.gpr[4] = 0x200U;
    check(alias_reservation_core.step(ram) == machine::RunResult::Executed &&
          alias_reservation_core.state.reservation_valid &&
          alias_reservation_core.state.reservation_physical_valid &&
          alias_reservation_core.state.reservation_physical_address == 0x200U,
          "LWARX through 0xA0000000 alias captures physical RAM address");
    const std::array<std::uint8_t, 4> alias_external_write{
        0xDEU, 0xADU, 0xBEU, 0xEFU};
    check(ram.write(0x200U, alias_external_write) == memory::MemoryResult::Ok,
          "external physical write changes the aliased reservation granule");
    alias_reservation_core.state.gpr[6] = 0x11223344U;
    check(alias_reservation_core.step(ram) == machine::RunResult::Executed &&
          alias_reservation_core.state.condition_field(0) == 0U &&
          ram.read(0x200U, alias_readback) == memory::MemoryResult::Ok &&
          alias_readback == alias_external_write,
          "STWCX through alias fails after physical-address write invalidates token");

    // Exercise LWARX -> Xenos DMA -> STWCX through the hashed page table.
    // CPU effective addresses map to non-contiguous physical pages, while the
    // GPU command buffer is fetched through a third guest virtual page.
    memory::PhysicalMemory hashed_reservation_ram(1U << 20U);
    auto hashed_reservation_core_storage = std::make_unique<machine::XenonCore>();
    auto& hashed_reservation_core = *hashed_reservation_core_storage;
    constexpr std::uint32_t hashed_reservation_vsid = 0x23456U;
    constexpr std::uint64_t hashed_code_ea = 0x234U;
    constexpr std::uint64_t hashed_data_ea = 0x1234U;
    constexpr std::uint64_t hashed_command_ea = 0x2234U;
    constexpr std::uint32_t hashed_data_pa = 0x9000U;
    constexpr std::uint32_t hashed_command_pa = 0xA000U;
    check(hashed_reservation_core.configure_hashed_mmu(
              0x00010000U, hashed_reservation_ram) == memory::MemoryResult::Ok &&
          hashed_reservation_core.hashed_page_table.insert(
              hashed_reservation_vsid, hashed_code_ea, 0x8000U, 0,
              hashed_reservation_ram) == memory::MemoryResult::Ok &&
          hashed_reservation_core.hashed_page_table.insert(
              hashed_reservation_vsid, hashed_data_ea, hashed_data_pa, 0,
              hashed_reservation_ram) == memory::MemoryResult::Ok &&
          hashed_reservation_core.hashed_page_table.insert(
              hashed_reservation_vsid, hashed_command_ea, hashed_command_pa, 0,
              hashed_reservation_ram) == memory::MemoryResult::Ok,
          "configures non-contiguous hashed pages for CPU and GPU reservation test");
    hashed_reservation_core.state.segment_registers[0] =
        hashed_reservation_vsid;
    const auto hashed_lwarx = encode_instruction(
        indexed_instruction(6U, 3U, 4U, 20U));
    const auto hashed_stwcx = encode_instruction(
        indexed_instruction(6U, 3U, 4U, 150U, true));
    check(hashed_reservation_ram.write(0x8234U, hashed_lwarx) ==
              memory::MemoryResult::Ok &&
          hashed_reservation_ram.write(0x8238U, hashed_stwcx) ==
              memory::MemoryResult::Ok,
          "writes LWARX/STWCX program into translated code page");
    const std::array<std::uint8_t, 4> hashed_initial_word{
        0x11U, 0x22U, 0x33U, 0x44U};
    check(hashed_reservation_ram.write(0x9234U, hashed_initial_word) ==
              memory::MemoryResult::Ok,
          "initializes translated physical data page");
    hashed_reservation_core.state.reset(hashed_code_ea);
    hashed_reservation_core.state.segment_registers[0] =
        hashed_reservation_vsid;
    hashed_reservation_core.state.gpr[3] = 0x1000U;
    hashed_reservation_core.state.gpr[4] = 0x234U;
    check(hashed_reservation_core.step(hashed_reservation_ram) ==
              machine::RunResult::Executed &&
          hashed_reservation_core.state.gpr[6] == 0x11223344U &&
          hashed_reservation_core.state.reservation_physical_valid &&
          hashed_reservation_core.state.reservation_physical_address ==
              0x9234U,
          "LWARX captures physical reservation identity through hashed MMU");
    const std::array<std::uint32_t, 4> hashed_dma_words{
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
        0x9234U, 0xDEADBEEFU, 0x80000000U};
    std::array<std::uint8_t, 16> hashed_dma_bytes{};
    for (std::size_t i = 0U; i < hashed_dma_words.size(); ++i) {
        hashed_dma_bytes[i * 4U] =
            static_cast<std::uint8_t>(hashed_dma_words[i] >> 24U);
        hashed_dma_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(hashed_dma_words[i] >> 16U);
        hashed_dma_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(hashed_dma_words[i] >> 8U);
        hashed_dma_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(hashed_dma_words[i]);
    }
    check(hashed_reservation_ram.write(
              hashed_command_pa + 0x234U, hashed_dma_bytes) ==
              memory::MemoryResult::Ok &&
          hashed_reservation_core.execute_gpu_command_buffer(
              hashed_reservation_ram, hashed_command_ea, hashed_dma_words.size()),
          "Xenos DMA command is fetched through hashed guest virtual mapping");
    hashed_reservation_core.state.gpr[6] = 0x55667788U;
    check(hashed_reservation_core.step(hashed_reservation_ram) ==
              machine::RunResult::Executed &&
          hashed_reservation_core.state.condition_field(0) == 0U &&
          !hashed_reservation_core.state.reservation_valid,
          "STWCX fails after Xenos DMA changes the translated physical granule");
    std::array<std::uint8_t, 4> hashed_dma_readback{};
    check(hashed_reservation_ram.read(0x9234U, hashed_dma_readback) ==
              memory::MemoryResult::Ok &&
          hashed_dma_readback ==
              std::array<std::uint8_t, 4>{0xDEU, 0xADU, 0xBEU, 0xEFU},
          "failed translated STWCX preserves the Xenos DMA value");

    // Positive control: an external write to the next 32-byte physical
    // granule must not invalidate the reservation made through the same HTAB.
    hashed_reservation_core.state.reset(hashed_code_ea);
    hashed_reservation_core.state.segment_registers[0] =
        hashed_reservation_vsid;
    hashed_reservation_core.state.gpr[3] = 0x1000U;
    hashed_reservation_core.state.gpr[4] = 0x234U;
    check(hashed_reservation_core.step(hashed_reservation_ram) ==
              machine::RunResult::Executed &&
          hashed_reservation_core.state.reservation_physical_valid &&
          hashed_reservation_core.state.reservation_physical_address ==
              0x9234U,
          "HTAB LWARX re-establishes the translated physical reservation");
    const std::array<std::uint8_t, 4> unrelated_granule_write{
        0xCAU, 0xFEU, 0xBAU, 0xBEU};
    check(hashed_reservation_ram.write(0x9254U, unrelated_granule_write) ==
              memory::MemoryResult::Ok,
          "external write changes only the adjacent physical reservation granule");
    hashed_reservation_core.state.gpr[6] = 0xA1B2C3D4U;
    check(hashed_reservation_core.step(hashed_reservation_ram) ==
              machine::RunResult::Executed &&
          hashed_reservation_core.state.condition_field(0) == 2U &&
          !hashed_reservation_core.state.reservation_valid &&
          hashed_reservation_ram.read(0x9234U, hashed_dma_readback) ==
              memory::MemoryResult::Ok &&
          hashed_dma_readback ==
              std::array<std::uint8_t, 4>{0xA1U, 0xB2U, 0xC3U, 0xD4U},
          "STWCX succeeds when only a different physical granule changed");

    // The real XenonCore step loop must use the segment/HTAB bus, not only
    // the standalone translation helper.
    memory::PhysicalMemory hashed_ram(1U << 20U);
    auto hashed_core_storage = std::make_unique<machine::XenonCore>();
    auto& hashed_core = *hashed_core_storage;
    check(hashed_core.configure_hashed_mmu(0x00010000U, hashed_ram) ==
              memory::MemoryResult::Ok,
          "XenonCore configures HTAB from SDR1");
    constexpr std::uint32_t guest_vsid = 0x12345U;
    constexpr std::uint64_t guest_ea = 0x234U;
    check(hashed_core.hashed_page_table.insert(
              guest_vsid, guest_ea, 0x8000U, 0, hashed_ram) ==
              memory::MemoryResult::Ok,
          "XenonCore test installs guest segment PTE");
    const std::array<std::uint8_t,4> hashed_addi{0x38,0x60,0x00,0x2A};
    check(hashed_ram.write(0x8234U, hashed_addi) == memory::MemoryResult::Ok,
          "places instruction at translated physical address");
    hashed_core.state.reset(guest_ea);
    hashed_core.state.segment_registers[0] = guest_vsid;
    check(hashed_core.step(hashed_ram) == machine::RunResult::Executed &&
          hashed_core.state.gpr[3] == 42 && hashed_core.state.pc == guest_ea + 4U,
          "XenonCore fetch and execute uses segment VSID and HTAB PTE");

    const auto hashed_access_counters = hashed_core.performance_counters;
    check(hashed_access_counters.step_calls == 1U &&
          hashed_access_counters.guest_instruction_fetches == 1U &&
          hashed_access_counters.mmu_translation_requests == 1U &&
          hashed_access_counters.guest_data_reads == 0U &&
          hashed_access_counters.guest_data_writes == 0U,
          "CPU counters distinguish instruction fetches from MMU translation requests");
    hashed_core.reset_performance_counters();
    check(hashed_core.performance_counters.step_calls == 0U &&
          hashed_core.performance_counters.mmu_translation_requests == 0U,
          "CPU performance counters reset without allocating storage");
    const auto hashed_pte = hashed_core.hashed_page_table.lookup(
        guest_vsid, guest_ea, hashed_ram);
    std::array<std::uint8_t,4> hashed_pte1{};
    check(hashed_pte.result == memory::MemoryResult::Ok &&
          hashed_ram.read(hashed_pte.pte_address + 4U, hashed_pte1) ==
              memory::MemoryResult::Ok && (hashed_pte1[2] & 0x08U) != 0U,
          "XenonCore instruction fetch sets PTE reference bit");

    std::cerr << "CHECKPOINT 1\n";
    // The scheduler-facing run loop must honor its instruction budget.
    memory::PhysicalMemory batch_ram(0x4000);
    const std::array<std::uint8_t, 4> addi_r3_1{0x38, 0x60, 0x00, 0x01};
    const std::array<std::uint8_t, 4> addi_r4_2{0x38, 0x80, 0x00, 0x02};
    check(batch_ram.write(0x100, addi_r3_1) == memory::MemoryResult::Ok &&
          batch_ram.write(0x104, addi_r4_2) == memory::MemoryResult::Ok,
          "place two instructions for bounded execution");
    auto batch_core_storage = std::make_unique<machine::XenonCore>();
    auto& batch_core = *batch_core_storage;
    batch_core.state.reset(0x100);
    const auto one_step = batch_core.run(batch_ram, 1);
    check(one_step.instructions_executed == 1 && one_step.instruction_limit_reached &&
          batch_core.state.gpr[3] == 1 && batch_core.state.gpr[4] == 0 &&
          batch_core.state.pc == 0x104,
          "run loop executes exactly the requested instruction budget");
    const auto zero_steps = batch_core.run(batch_ram, 0);
    check(zero_steps.instructions_executed == 0 && zero_steps.instruction_limit_reached &&
          batch_core.state.pc == 0x104,
          "zero instruction budget does not advance guest state");
    const auto next_step = batch_core.run(batch_ram, 1);
    check(next_step.instructions_executed == 1 && batch_core.state.gpr[4] == 2 &&
          batch_core.state.pc == 0x108,
          "run loop resumes at the next guest instruction");

    // ESC pause/resume bridge: a paused machine must not advance CPU or timers.
    memory::PhysicalMemory pause_ram(0x4000);
    check(pause_ram.write(0x100, addi_r3_1) == memory::MemoryResult::Ok,
          "place synthetic instruction for pause/resume test");
    auto pause_core_storage = std::make_unique<machine::XenonCore>();
    auto& pause_core = *pause_core_storage;
    pause_core.state.reset(0x100);
    pause_core.pause();
    const auto paused_batch = pause_core.run(pause_ram, 8);
    check(pause_core.is_paused() && paused_batch.instructions_executed == 0 &&
          paused_batch.stop_reason == machine::RunResult::Paused &&
          pause_core.state.pc == 0x100 && pause_core.state.timebase_ticks == 0,
          "paused XenonCore does not execute instructions or advance timebase");
    check(pause_core.step(pause_ram) == machine::RunResult::Paused &&
          pause_core.state.pc == 0x100,
          "single-step also respects pause state");
    pause_core.resume();
    const auto resumed_batch = pause_core.run(pause_ram, 1);
    check(!pause_core.is_paused() && resumed_batch.instructions_executed == 1 &&
          pause_core.state.gpr[3] == 1 && pause_core.state.pc == 0x104,
          "resume continues execution at the saved guest PC");

    std::cerr << "CHECKPOINT 2\n";
    // A bounded batch must stop at the first guest exception and report
    // the reason without counting the faulting instruction as executed.
    memory::PhysicalMemory fault_batch_ram(0x4000);
    const std::array<std::uint8_t, 12> fault_batch_code{
        0x38, 0x60, 0x00, 0x01, // addi r3,r0,1
        0x38, 0x80, 0x00, 0x02, // addi r4,r0,2
        0x10, 0x00, 0x07, 0xFF  // unsupported vector instruction encoding
    };
    check(fault_batch_ram.write(0x100, fault_batch_code) == memory::MemoryResult::Ok,
          "place valid instructions followed by unsupported instruction");
    auto fault_batch_core_storage = std::make_unique<machine::XenonCore>();
    auto& fault_batch_core = *fault_batch_core_storage;
    fault_batch_core.state.reset(0x100);
    const auto fault_batch = fault_batch_core.run(fault_batch_ram, 5);
    check(fault_batch.instructions_executed == 2 &&
          !fault_batch.instruction_limit_reached &&
          fault_batch.stop_reason == machine::RunResult::ExceptionTaken,
          "run loop stops and reports the first guest exception");
    check(fault_batch_core.state.gpr[3] == 1 && fault_batch_core.state.gpr[4] == 2 &&
          fault_batch_core.state.pc == 0x700 &&
          fault_batch_core.state.srr0 == 0x108,
          "faulting instruction is not counted and exception state is preserved");

    check(ram.set_page_permissions(0x100, memory::PhysicalMemory::page_size,
          static_cast<std::uint8_t>(memory::Access::Read)) == memory::MemoryResult::Ok,
          "remove execute permission from code page");
    core.state.pc = 0x100;
    check(core.step(ram) == machine::RunResult::ExceptionTaken,
          "core raises instruction-storage exception for non-executable page");
    check(core.state.pc == 0x400 && core.state.srr0 == 0x100 &&
          core.state.exception_pending && core.state.exception_vector == 0x400,
          "instruction-storage exception saves PC and selects vector 0x400");

    std::cerr << "CHECKPOINT 3\n";
    // The machine core owns the staged GPU, controller and audio queue.
    auto subsystem_core_storage = std::make_unique<machine::XenonCore>();
    auto& subsystem_core = *subsystem_core_storage;
    check(subsystem_core.gpu.configure_framebuffer(4, 4),
          "machine-owned Xenos framebuffer configures");
    subsystem_core.gpu.framebuffer();
    subsystem_core.controller.buttons = input::A;
    check(subsystem_core.controller.pressed(input::A),
          "machine-owned controller state is accessible");
    check(!subsystem_core.poll_guest_controller(2) &&
          !subsystem_core.guest_controller_input.connected,
          "machine input bridge clears guest snapshot when host XInput is unavailable");
    check(subsystem_core.guest_controller_input.left_x == 0.0F &&
          subsystem_core.guest_controller_input.left_y == 0.0F &&
          !subsystem_core.guest_controller_input.actions[static_cast<std::size_t>(input::GameAction::Confirm)],
          "disconnected host controller cannot leave stale guest input active");
    // XAM input ABI: XINPUT_STATE is 16 bytes, big-endian guest memory.
    machine::GuestControllerInput encoded_input{};
    encoded_input.buttons = static_cast<std::uint16_t>(input::A | input::B | input::DpadUp);
    encoded_input.left_trigger = 17;
    encoded_input.right_trigger = 231;
    encoded_input.left_x = -1.0F;
    encoded_input.left_y = 0.5F;
    encoded_input.right_x = 1.0F;
    encoded_input.right_y = -0.5F;
    const auto encoded_state = machine::XenonCore::encode_xam_input_state(
        encoded_input, 0x12345678U);
    check(encoded_state[0] == 0x12 && encoded_state[1] == 0x34 &&
          encoded_state[2] == 0x56 && encoded_state[3] == 0x78 &&
          encoded_state[4] == static_cast<std::uint8_t>(encoded_input.buttons >> 8U) &&
          encoded_state[5] == static_cast<std::uint8_t>(encoded_input.buttons) &&
          encoded_state[6] == 17 && encoded_state[7] == 231 &&
          encoded_state[8] == 0x80 && encoded_state[9] == 0x00 &&
          encoded_state[10] == 0x3F && encoded_state[11] == 0xFF &&
          encoded_state[12] == 0x7F && encoded_state[13] == 0xFF &&
          encoded_state[14] == 0xC0 && encoded_state[15] == 0x01,
          "XAM input encoder writes packet, buttons, triggers and signed axes in guest byte order");

    // Exercise an imported XamInputGetState thunk through the actual Xenon
    // instruction dispatcher. The non-Windows CI backend reports disconnected.
    memory::PhysicalMemory xam_ram(0x4000);
    kernel::KernelRuntime xam_runtime;
    auto xam_core_storage = std::make_unique<machine::XenonCore>();
    auto& xam_core = *xam_core_storage;
    xam_core.attach_kernel_runtime(xam_runtime);
    check(xam_core.register_guest_xam_input_get_state(0x800, xam_ram),
          "register source-listed XamInputGetState guest service and trampoline");
    const std::array xam_imports{
        kernel::XexImport{"xam.xex", 0x0191, 0x220,
            kernel::ImportKind::Function, 0x200}
    };
    check(xam_runtime.resolve_imports(xam_imports, xam_ram) ==
              kernel::ImportResolveError::None,
          "resolve XamInputGetState XEX import to guest thunk");
    xam_core.state.reset(0x220);
    xam_core.state.gpr[3] = 0;      // controller index
    xam_core.state.gpr[4] = 0x300;  // guest XINPUT_STATE pointer
    check(xam_core.step(xam_ram) == machine::RunResult::Executed &&
          xam_core.state.gpr[3] == 1167U && xam_core.state.pc == 0x224,
          "guest XamInputGetState dispatch reports disconnected controller in headless CI");
    xam_core.state.pc = 0x220;
    xam_core.state.gpr[3] = 4;
    xam_core.state.gpr[4] = 0x300;
    check(xam_core.step(xam_ram) == machine::RunResult::Executed &&
          xam_core.state.gpr[3] == 87U,
          "guest XamInputGetState rejects invalid controller index");

    check(subsystem_core.audio.submit_pcm16({100, -100}),
          "machine-owned PCM queue accepts a stereo frame");
    check(subsystem_core.audio.frames() == 1,
          "machine-owned PCM queue tracks submitted frame count");

    std::cerr << "CHECKPOINT 4\n";
    // Guest thread scheduling is exposed through the machine core.
    kernel::KernelRuntime thread_runtime;
    auto thread_core_storage = std::make_unique<machine::XenonCore>();
    auto& thread_core = *thread_core_storage;
    thread_core.attach_kernel_runtime(thread_runtime);
    cpu::XenonThreadState low_priority{}, high_priority{};
    low_priority.reset(0x1000);
    high_priority.reset(0x2000);
    const auto high_id = thread_core.create_guest_thread(high_priority, 20);
    const auto low_id = thread_core.create_guest_thread(low_priority, 20);
    check(low_id && high_id, "machine core creates guest threads through kernel runtime");
    check(thread_core.schedule_guest_thread() && thread_core.state.pc == 0x2000,
          "machine core dispatches first equal-priority guest thread");
    thread_core.state.pc = 0x2010;
    check(thread_core.yield_guest_thread() && thread_core.state.pc == 0x1000,
          "machine core yields and switches guest execution context");
    check(thread_runtime.thread_scheduler().current_id() == low_id,
          "machine core exposes current scheduled guest thread");
    check(thread_core.terminate_guest_thread() && thread_core.state.pc == 0x2010,
          "machine core terminates thread and resumes ready context");
    check(thread_runtime.thread_scheduler().current_id() == high_id,
          "terminated guest thread is no longer current");

    std::cerr << "CHECKPOINT 5\n";
    // XEX launch authorization is covered by xex_synthetic_boot_tests,
    // which obtains the non-forgeable token from XexImageLoader. This unit
    // test intentionally exercises CPU/memory behavior only.

    std::cerr << "CHECKPOINT 6\n";
    core.state.pc = 0x5000;
    check(core.step(ram) == machine::RunResult::ExceptionTaken,
          "core raises instruction-storage exception outside physical RAM");
    check(core.state.pc == 0x400 && core.state.srr0 == 0x5000,
          "out-of-range instruction fetch records faulting PC");

    core.state.pc = 0x102;
    check(core.step(ram) == machine::RunResult::ExceptionTaken,
          "core raises alignment exception for misaligned instruction fetch");
    check(core.state.pc == 0x600 && core.state.srr0 == 0x102 &&
          core.state.dar == 0x102 && core.state.exception_vector == 0x600,
          "alignment exception saves PC, fault address and vector");
    memory::PhysicalMemory data_ram(0x4000);
    const std::array<std::uint8_t, 4> lwz_r4_r3{0x80, 0x83, 0x00, 0x00};
    check(data_ram.write(0x200, lwz_r4_r3) == memory::MemoryResult::Ok,
          "place LWZ instruction for data-alignment exception test");
    auto data_core_storage = std::make_unique<machine::XenonCore>();
    auto& data_core = *data_core_storage;
    data_core.state.reset(0x200);
    data_core.state.gpr[3] = 0x101;
    check(data_core.step(data_ram) == machine::RunResult::ExceptionTaken,
          "misaligned LWZ enters alignment exception");
    check(data_core.state.pc == 0x600 && data_core.state.srr0 == 0x200 &&
          data_core.state.dar == 0x101,
          "data alignment exception saves effective address in DAR");

    std::cerr << "CHECKPOINT 7\n";
    // Exercise guest virtual instruction fetch through the page translator.
    memory::PhysicalMemory virtual_ram(0x4000);
    check(virtual_ram.write(0x100, addi) == memory::MemoryResult::Ok,
          "place instruction at translated physical address");
    auto virtual_core_storage = std::make_unique<machine::XenonCore>();
    auto& virtual_core = *virtual_core_storage;
    virtual_core.state.reset(0x1100);
    check(virtual_core.map_guest_page(0x1000, 0x0000,
          static_cast<std::uint8_t>(memory::Access::Read) |
          static_cast<std::uint8_t>(memory::Access::Write) |
          static_cast<std::uint8_t>(memory::Access::Execute)) == memory::MemoryResult::Ok,
          "map guest virtual page to physical page");
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed,
          "fetches instruction through virtual address translation");
    check(virtual_core.state.gpr[3] == 42 && virtual_core.state.pc == 0x1104,
          "translated fetch preserves virtual PC progression");

    std::cerr << "CHECKPOINT 8\n";
    // D-form data instructions must translate their effective virtual address,
    // not index the physical RAM span directly.
    const std::array<std::uint8_t, 4> lwz_virtual{0x80, 0x83, 0x00, 0x00};
    const std::array<std::uint8_t, 4> stw_virtual{0x90, 0x83, 0x00, 0x04};
    const std::array<std::uint8_t, 4> physical_value{0xDE, 0xAD, 0xBE, 0xEF};
    check(virtual_ram.write(0x104, lwz_virtual) == memory::MemoryResult::Ok &&
          virtual_ram.write(0x108, stw_virtual) == memory::MemoryResult::Ok,
          "place virtual LWZ and STW instructions in translated code page");
    check(virtual_ram.write(0x2000, physical_value) == memory::MemoryResult::Ok,
          "initialize data at translated physical page");
    check(virtual_core.map_guest_page(0x3000, 0x2000,
          static_cast<std::uint8_t>(memory::Access::Read) |
          static_cast<std::uint8_t>(memory::Access::Write)) == memory::MemoryResult::Ok,
          "map guest data page to a different physical page");
    virtual_core.state.pc = 0x1104;
    virtual_core.state.gpr[3] = 0x3000;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed &&
          virtual_core.state.gpr[4] == 0xDEADBEEFU,
          "LWZ reads through the guest virtual-to-physical mapping");
    virtual_core.state.pc = 0x1108;
    virtual_core.state.gpr[4] = 0x12345678U;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed,
          "STW writes through the guest virtual-to-physical mapping");
    std::array<std::uint8_t, 4> stored_value{};
    check(virtual_ram.read(0x2004, stored_value) == memory::MemoryResult::Ok &&
          stored_value == std::array<std::uint8_t, 4>{0x12, 0x34, 0x56, 0x78},
          "STW updates translated physical memory in big-endian order");

    check(virtual_core.map_guest_page(0x4000, 0x2000,
          static_cast<std::uint8_t>(memory::Access::Read)) == memory::MemoryResult::Ok,
          "map a read-only guest data page");
    const std::array<std::uint8_t, 4> stw_read_only{0x90, 0x83, 0x00, 0x00};
    check(virtual_ram.write(0x10C, stw_read_only) == memory::MemoryResult::Ok,
          "place STW instruction for guest write-protection test");
    virtual_core.state.pc = 0x110C;
    virtual_core.state.gpr[3] = 0x4000;
    check(virtual_core.step(virtual_ram) == machine::RunResult::ExceptionTaken &&
          virtual_core.state.exception_vector == 0x300,
          "STW to read-only virtual page raises data-storage exception");
    check(virtual_core.state.dar == 0x4000,
          "data-storage protection exception records faulting guest address in DAR");
    const std::array<std::uint8_t, 4> lwz_unmapped{0x80, 0x83, 0x00, 0x00};
    check(virtual_ram.write(0x118, lwz_unmapped) == memory::MemoryResult::Ok,
          "place LWZ for unmapped guest data test");
    virtual_core.state.pc = 0x1118;
    virtual_core.state.gpr[3] = 0x6000;
    check(virtual_core.step(virtual_ram) == machine::RunResult::ExceptionTaken &&
          virtual_core.state.exception_vector == 0x300 &&
          virtual_core.state.dar == 0x6000,
          "unmapped guest data access raises DSI and records DAR");
    virtual_core.state.pc = 0x9000;
    check(virtual_core.step(virtual_ram) == machine::RunResult::ExceptionTaken &&
          virtual_core.state.exception_vector == 0x400 &&
          virtual_core.state.dar == 0x9000,
          "unmapped guest instruction fetch raises ISI and records faulting PC");

    std::cerr << "CHECKPOINT 9\n";
    // Indexed LWZX/STWX use the same translated guest memory bus.
    const auto xform = [](unsigned rt, unsigned ra, unsigned rb, unsigned xo) {
        return (31U << 26U) | (rt << 21U) | (ra << 16U) | (rb << 11U) | (xo << 1U);
    };
    const auto encode_be = [](std::uint32_t word) {
        return std::array<std::uint8_t, 4>{
            static_cast<std::uint8_t>(word >> 24U),
            static_cast<std::uint8_t>(word >> 16U),
            static_cast<std::uint8_t>(word >> 8U),
            static_cast<std::uint8_t>(word)};
    };
    const auto lwzx = encode_be(xform(4, 3, 5, 23));
    const auto stwx = encode_be(xform(4, 3, 5, 151));
    check(virtual_ram.write(0x110, lwzx) == memory::MemoryResult::Ok &&
          virtual_ram.write(0x114, stwx) == memory::MemoryResult::Ok,
          "place indexed LWZX and STWX instructions");
    check(virtual_core.map_guest_page(0x5000, 0x2000,
          static_cast<std::uint8_t>(memory::Access::Read) |
          static_cast<std::uint8_t>(memory::Access::Write)) == memory::MemoryResult::Ok,
          "map indexed data virtual page");
    virtual_core.state.gpr[3] = 0x5000;
    virtual_core.state.gpr[5] = 0;
    virtual_core.state.pc = 0x1110;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed &&
          virtual_core.state.gpr[4] == 0xDEADBEEFU,
          "LWZX loads from translated indexed virtual address");
    virtual_core.state.gpr[4] = 0xCAFEBABEU;
    virtual_core.state.pc = 0x1114;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed,
          "STWX stores to translated indexed virtual address");
    check(virtual_ram.read(0x2000, stored_value) == memory::MemoryResult::Ok &&
          stored_value == std::array<std::uint8_t, 4>{0xCA, 0xFE, 0xBA, 0xBE},
          "STWX updates translated physical memory");
    const auto lbzx = encode_be(xform(6, 3, 5, 87));
    const auto stbx = encode_be(xform(7, 3, 5, 215));
    const auto lhzx = encode_be(xform(8, 3, 5, 279));
    const auto sthx = encode_be(xform(9, 3, 5, 407));
    check(virtual_ram.write(0x118, lbzx) == memory::MemoryResult::Ok &&
          virtual_ram.write(0x11C, stbx) == memory::MemoryResult::Ok &&
          virtual_ram.write(0x120, lhzx) == memory::MemoryResult::Ok &&
          virtual_ram.write(0x124, sthx) == memory::MemoryResult::Ok,
          "place indexed byte and halfword instructions");
    virtual_core.state.gpr[3] = 0x5000;
    virtual_core.state.gpr[5] = 1;
    virtual_core.state.pc = 0x1118;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed &&
          virtual_core.state.gpr[6] == 0xFEU,
          "LBZX reads byte through translated guest memory");
    virtual_core.state.gpr[5] = 2;
    virtual_core.state.gpr[7] = 0x77U;
    virtual_core.state.pc = 0x111C;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed,
          "STBX writes byte through translated guest memory");
    std::array<std::uint8_t, 4> indexed_bytes{};
    check(virtual_ram.read(0x2000, indexed_bytes) == memory::MemoryResult::Ok &&
          indexed_bytes == std::array<std::uint8_t, 4>{0xCA, 0xFE, 0x77, 0xBE},
          "STBX changes only indexed translated byte");
    virtual_core.state.gpr[5] = 0;
    virtual_core.state.pc = 0x1120;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed &&
          virtual_core.state.gpr[8] == 0xCAFEU,
          "LHZX reads big-endian halfword through guest MMU");
    virtual_core.state.gpr[9] = 0x1234U;
    virtual_core.state.pc = 0x1124;
    check(virtual_core.step(virtual_ram) == machine::RunResult::Executed,
          "STHX writes halfword through guest MMU");
    check(virtual_ram.read(0x2000, indexed_bytes) == memory::MemoryResult::Ok &&
          indexed_bytes == std::array<std::uint8_t, 4>{0x12, 0x34, 0x77, 0xBE},
          "STHX updates translated memory in big-endian order");

    std::cerr << "CHECKPOINT 10\n";
    const std::array<std::uint8_t, 4> guest_data{0x11, 0x22, 0x33, 0x44};
    check(virtual_core.write_guest(virtual_ram, 0x1120, guest_data) == memory::MemoryResult::Ok,
          "writes data through guest virtual address");
    std::array<std::uint8_t, 4> guest_read{};
    check(virtual_core.read_guest(virtual_ram, 0x1120, guest_read) == memory::MemoryResult::Ok &&
          guest_read == guest_data, "reads data through guest virtual address");
    check(virtual_core.write_guest(virtual_ram, 0x1120, guest_data) ==
          memory::MemoryResult::Ok, "guest write translation remains available");
    check(virtual_core.read_guest(virtual_ram, 0x2120, guest_read) ==
          memory::MemoryResult::Unmapped, "guest data access faults on unmapped page");


    std::cerr << "CHECKPOINT 11\n";
    // Kernel SC dispatch is connected to the machine's CPU execution path.
    kernel::KernelRuntime runtime;
    check(runtime.register_service(0x42U, &kernel_test_service),
          "register host-backed kernel service");
    auto integrated_core_storage = std::make_unique<machine::XenonCore>();
    auto& integrated_core = *integrated_core_storage;
    integrated_core.attach_kernel_runtime(runtime);
    integrated_core.state.reset(0x300);
    integrated_core.state.gpr[0] = 0x42U;
    const std::array<std::uint8_t, 8> sc_then_addi{
        0x44, 0x00, 0x00, 0x02, // sc: dispatch service 0x42
        0x38, 0x83, 0x00, 0x01  // addi r4,r3,1 consumes service result
    };
    check(data_ram.write(0x300, sc_then_addi) == memory::MemoryResult::Ok,
          "write system call and dependent instruction for integrated kernel path");
    const auto kernel_batch = integrated_core.run(data_ram, 2);
    check(kernel_batch.instructions_executed == 2 &&
          kernel_batch.instruction_limit_reached &&
          kernel_batch.stop_reason == machine::RunResult::Executed,
          "bounded CPU run loop executes system call and resumes guest code");
    check(integrated_core.state.gpr[3] == 0xBEEFU &&
          integrated_core.state.gpr[4] == 0xBEF0U &&
          integrated_core.state.pc == 0x308,
          "guest instruction consumes register result returned by kernel service");

    std::cerr << "CHECKPOINT 12\n";
    // Guest big-endian PM4 command buffer flows through guest memory into GPU.
    check(integrated_core.gpu.configure_framebuffer(4, 4),
          "configure integrated GPU framebuffer");
    const std::uint32_t clear_header = (3U << 30U) |
        (static_cast<std::uint32_t>(gpu::XenosCommandProcessor::onix360_clear_opcode) << 8U);
    const std::uint32_t present_header = (3U << 30U) |
        (static_cast<std::uint32_t>(gpu::XenosCommandProcessor::onix360_present_opcode) << 8U);
    const std::array<std::uint32_t, 4> gpu_words{
        clear_header, 0xFF123456U, present_header, 0U};
    std::array<std::uint8_t, 16> gpu_bytes{};
    for (std::size_t i = 0; i < gpu_words.size(); ++i) {
        gpu_bytes[i * 4U] = static_cast<std::uint8_t>(gpu_words[i] >> 24U);
        gpu_bytes[i * 4U + 1U] = static_cast<std::uint8_t>(gpu_words[i] >> 16U);
        gpu_bytes[i * 4U + 2U] = static_cast<std::uint8_t>(gpu_words[i] >> 8U);
        gpu_bytes[i * 4U + 3U] = static_cast<std::uint8_t>(gpu_words[i]);
    }
    check(data_ram.write(0x800, gpu_bytes) == memory::MemoryResult::Ok,
          "write guest PM4 command buffer");
    check(integrated_core.execute_gpu_command_buffer(data_ram, 0x800, gpu_words.size()),
          "machine reads and submits guest PM4 command buffer");
    check(integrated_core.gpu.framebuffer().front_buffer().size() == 16U &&
          integrated_core.gpu.framebuffer().front_buffer()[0] == 0xFF123456U,
          "GPU command buffer clears and presents framebuffer");

    // The untranslated physical command-buffer path uses one complete range
    // read. A permission fault on the later page must reject the submission
    // before the first staged DWORD can execute or alter framebuffer state.
    {
        memory::PhysicalMemory range_command_ram(
            memory::PhysicalMemory::page_size * 2U);
        auto range_command_core_storage = std::make_unique<machine::XenonCore>();
        auto& range_command_core = *range_command_core_storage;
        check(range_command_core.gpu.configure_framebuffer(4U, 4U),
              "configure framebuffer for cross-page command read rejection");
        const auto initial_front_buffer =
            range_command_core.gpu.framebuffer().front_buffer();
        constexpr std::uint64_t cross_page_command_address =
            memory::PhysicalMemory::page_size - 8U;
        check(range_command_ram.write(
                  cross_page_command_address, gpu_bytes) ==
                  memory::MemoryResult::Ok,
              "stage command image across two physical pages");
        check(range_command_ram.set_page_permissions(
                  memory::PhysicalMemory::page_size,
                  memory::PhysicalMemory::page_size,
                  static_cast<std::uint8_t>(memory::Access::Execute)) ==
                  memory::MemoryResult::Ok,
              "remove read permission from the command image's second page");
        check(!range_command_core.execute_gpu_command_buffer(
                  range_command_ram, cross_page_command_address,
                  gpu_words.size()),
              "reject untranslated command buffer when a later page denies reads");
        check(range_command_core.gpu.framebuffer().front_buffer() ==
                  initial_front_buffer,
              "cross-page command read failure executes no partial PM4 commands");
    }

    // A CPU store to CP_RB_WPTR dispatches the Xenos ring synchronously
    // from the interpreter's MMIO write callback. This checks observable
    // instruction -> device command ordering on the serialized machine path.
    {
        auto ring_dispatch_core_storage = std::make_unique<machine::XenonCore>();
        auto& ring_dispatch_core = *ring_dispatch_core_storage;
        constexpr std::uint32_t ring_base = 0x1800U;
        const std::array<std::uint32_t, 3> ring_nop{
            (3U << 30U) | (1U << 16U) |
                (gpu::XenosCommandProcessor::native_pm4_nop_opcode << 8U),
            0U, 0U};
        std::array<std::uint8_t, 12> ring_bytes{};
        for (std::size_t i = 0U; i < ring_nop.size(); ++i) {
            ring_bytes[i * 4U] = static_cast<std::uint8_t>(ring_nop[i] >> 24U);
            ring_bytes[i * 4U + 1U] = static_cast<std::uint8_t>(ring_nop[i] >> 16U);
            ring_bytes[i * 4U + 2U] = static_cast<std::uint8_t>(ring_nop[i] >> 8U);
            ring_bytes[i * 4U + 3U] = static_cast<std::uint8_t>(ring_nop[i]);
        }
        constexpr std::uint32_t stw_r4_0_r3 =
            (36U << 26U) | (4U << 21U) | (3U << 16U);
        const std::array<std::uint8_t, 4> store_instruction{
            static_cast<std::uint8_t>(stw_r4_0_r3 >> 24U),
            static_cast<std::uint8_t>(stw_r4_0_r3 >> 16U),
            static_cast<std::uint8_t>(stw_r4_0_r3 >> 8U),
            static_cast<std::uint8_t>(stw_r4_0_r3)};
        const auto wptr_mmio = gpu::XenosCommandProcessor::mmio_base +
            static_cast<std::uint32_t>(
                gpu::XenosCommandProcessor::cp_rb_wptr_index) * 4U;
        check(data_ram.write(0x280U, store_instruction) ==
                  memory::MemoryResult::Ok &&
              data_ram.write(ring_base, ring_bytes) == memory::MemoryResult::Ok &&
              ring_dispatch_core.gpu.write_register(
                  gpu::XenosCommandProcessor::cp_rb_base_index, ring_base) &&
              ring_dispatch_core.gpu.write_register(
                  gpu::XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
              ring_dispatch_core.gpu.write_register(
                  gpu::XenosCommandProcessor::cp_rb_rptr_index, 0U),
              "prepare CPU-triggered synchronous Xenos ring dispatch");
        ring_dispatch_core.state.reset(0x280U);
        ring_dispatch_core.state.gpr[3] = wptr_mmio;
        ring_dispatch_core.state.gpr[4] =
            static_cast<std::uint32_t>(ring_nop.size());
        check(ring_dispatch_core.step(data_ram) ==
                  machine::RunResult::Executed &&
              ring_dispatch_core.gpu.ring_buffer_read_pointer() ==
                  ring_nop.size(),
              "CPU CP_RB_WPTR store executes the Xenos ring packet inline");
    }

    // CPU-submitted primary command buffers are guest virtual accesses and
    // must pass through the active MMU before the GPU parses their DWORDs.
    auto translated_gpu_core_storage = std::make_unique<machine::XenonCore>();
    auto& translated_gpu_core = *translated_gpu_core_storage;
    check(translated_gpu_core.gpu.configure_framebuffer(4U, 4U),
          "configure framebuffer for translated GPU command buffer");
    check(translated_gpu_core.map_guest_page(0x9000U, 0x0000U,
              static_cast<std::uint8_t>(memory::Access::Read)) ==
              memory::MemoryResult::Ok,
          "map aligned virtual GPU command page to physical backing");
    check(data_ram.write(0x0800U, gpu_bytes) == memory::MemoryResult::Ok &&
          translated_gpu_core.execute_gpu_command_buffer(
              data_ram, 0x9800U, gpu_words.size()),
          "primary GPU command submission reads through guest MMU translation");
    check(translated_gpu_core.gpu.framebuffer().front_buffer().size() == 16U &&
          translated_gpu_core.gpu.framebuffer().front_buffer()[0] == 0xFF123456U,
          "translated primary command buffer reaches Xenos packet execution");

    // A primary command buffer may cross a virtual-page boundary whose
    // adjacent guest pages are backed by non-contiguous physical RAM.
    auto split_page_gpu_core_storage = std::make_unique<machine::XenonCore>();
    auto& split_page_gpu_core = *split_page_gpu_core_storage;
    check(split_page_gpu_core.gpu.configure_framebuffer(4U, 4U),
          "configure framebuffer for split-page GPU command buffer");
    check(split_page_gpu_core.map_guest_page(0x9000U, 0x0000U,
              static_cast<std::uint8_t>(memory::Access::Read)) ==
              memory::MemoryResult::Ok &&
          split_page_gpu_core.map_guest_page(0xA000U, 0x2000U,
              static_cast<std::uint8_t>(memory::Access::Read)) ==
              memory::MemoryResult::Ok,
          "map adjacent virtual GPU command pages to non-contiguous physical backing");
    check(data_ram.write(0x0FFCU,
              std::span<const std::uint8_t>(gpu_bytes.data(), 4U)) ==
              memory::MemoryResult::Ok &&
          data_ram.write(0x2000U,
              std::span<const std::uint8_t>(gpu_bytes.data() + 4U, 12U)) ==
              memory::MemoryResult::Ok &&
          split_page_gpu_core.execute_gpu_command_buffer(
              data_ram, 0x9FFCU, gpu_words.size()),
          "primary GPU command submission reads DWORDs across non-contiguous MMU pages");
    check(split_page_gpu_core.gpu.framebuffer().front_buffer().size() == 16U &&
          split_page_gpu_core.gpu.framebuffer().front_buffer()[0] == 0xFF123456U,
          "cross-page translated command buffer reaches Xenos packet execution");

    auto denied_gpu_core_storage = std::make_unique<machine::XenonCore>();

    auto& denied_gpu_core = *denied_gpu_core_storage;
    check(denied_gpu_core.map_guest_page(0x9000U, 0x0000U,
              static_cast<std::uint8_t>(memory::Access::Write)) ==
              memory::MemoryResult::Ok &&
          !denied_gpu_core.execute_gpu_command_buffer(
              data_ram, 0x9800U, gpu_words.size()),
          "primary GPU command submission respects guest MMU read permissions");

    // PM4_MEM_WRITE is a GPU physical writeback: submit it through the
    // machine command-buffer path, then observe the committed big-endian word.
    const std::array<std::uint32_t, 4> gpu_mem_write_words{
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
        0x1000U, 0x89ABCDEFU, 0x80000000U};
    std::array<std::uint8_t, 16> gpu_mem_write_bytes{};
    for (std::size_t i = 0U; i < gpu_mem_write_words.size(); ++i) {
        gpu_mem_write_bytes[i * 4U] =
            static_cast<std::uint8_t>(gpu_mem_write_words[i] >> 24U);
        gpu_mem_write_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(gpu_mem_write_words[i] >> 16U);
        gpu_mem_write_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(gpu_mem_write_words[i] >> 8U);
        gpu_mem_write_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(gpu_mem_write_words[i]);
    }
    const auto generation_before_gpu_mem_write = data_ram.write_generation();
    const auto reservation_before_gpu_mem_write =
        data_ram.reservation_generation(0x1000U);
    check(data_ram.write(0x900U, gpu_mem_write_bytes) ==
              memory::MemoryResult::Ok &&
          integrated_core.execute_gpu_command_buffer(
              data_ram, 0x900U, gpu_mem_write_words.size()),
          "CPU submits native PM4_MEM_WRITE through XenonCore");
    const auto reservation_after_gpu_mem_write =
        data_ram.reservation_generation(0x1000U);
    check(data_ram.write_generation() == generation_before_gpu_mem_write + 2U,
          "PM4_MEM_WRITE command submission and GPU DMA each use tracked RAM writes");
    check(reservation_before_gpu_mem_write.has_value() &&
          reservation_after_gpu_mem_write.has_value() &&
          reservation_after_gpu_mem_write->page_epoch ==
              reservation_before_gpu_mem_write->page_epoch &&
          reservation_after_gpu_mem_write->granule_generation ==
              reservation_before_gpu_mem_write->granule_generation + 1U,
          "PM4_MEM_WRITE invalidates the physical reservation token for its destination granule");
    std::uint32_t gpu_visible_word = 0U;
    check(data_ram.read_u32_be(0x1000U, gpu_visible_word) ==
              memory::MemoryResult::Ok && gpu_visible_word == 0x89ABCDEFU &&
          data_ram.read_u32_be(0x1004U, gpu_visible_word) ==
              memory::MemoryResult::Ok && gpu_visible_word == 0x80000000U,
          "CPU physical RAM reads observe both contiguous DWORDs written by Xenos DMA");

    // Exercise the actual PM4 DMA path across a 32-byte reservation boundary.
    // The two DWORDs begin at 0x101C, so they touch the 0x1000 and 0x1020
    // physical reservation granules respectively.
    const std::array<std::uint32_t, 4> crossing_granule_dma_words{
        gpu_mem_write_words[0], 0x101CU, 0x01020304U, 0xA1B2C3D4U};
    std::array<std::uint8_t, 16> crossing_granule_dma_bytes{};
    for (std::size_t i = 0U; i < crossing_granule_dma_words.size(); ++i) {
        crossing_granule_dma_bytes[i * 4U] =
            static_cast<std::uint8_t>(crossing_granule_dma_words[i] >> 24U);
        crossing_granule_dma_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(crossing_granule_dma_words[i] >> 16U);
        crossing_granule_dma_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(crossing_granule_dma_words[i] >> 8U);
        crossing_granule_dma_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(crossing_granule_dma_words[i]);
    }
    const auto first_granule_before_dma =
        data_ram.reservation_generation(0x101CU);
    const auto second_granule_before_dma =
        data_ram.reservation_generation(0x1020U);
    check(data_ram.write(0x920U, crossing_granule_dma_bytes) ==
              memory::MemoryResult::Ok &&
          integrated_core.execute_gpu_command_buffer(
              data_ram, 0x920U, crossing_granule_dma_words.size()),
          "Xenos DMA commits a DWORD range crossing a physical reservation boundary");
    const auto first_granule_after_dma =
        data_ram.reservation_generation(0x101CU);
    const auto second_granule_after_dma =
        data_ram.reservation_generation(0x1020U);
    check(first_granule_before_dma.has_value() &&
          second_granule_before_dma.has_value() &&
          first_granule_after_dma.has_value() &&
          second_granule_after_dma.has_value() &&
          first_granule_after_dma->granule_generation ==
              first_granule_before_dma->granule_generation + 1U &&
          second_granule_after_dma->granule_generation ==
              second_granule_before_dma->granule_generation + 1U,
          "cross-granule Xenos DMA invalidates both physical reservation tokens");

    // A single native PM4_MEM_WRITE range crossing a reservation-granule
    // boundary must advance both physical tokens exactly once.
    const std::array<std::uint32_t, 4> cross_granule_gpu_words{
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
        0x121CU, 0xA1B2C3D4U, 0xE5F60718U};
    std::array<std::uint8_t, 16> cross_granule_gpu_bytes{};
    for (std::size_t i = 0U; i < cross_granule_gpu_words.size(); ++i) {
        cross_granule_gpu_bytes[i * 4U] =
            static_cast<std::uint8_t>(cross_granule_gpu_words[i] >> 24U);
        cross_granule_gpu_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(cross_granule_gpu_words[i] >> 16U);
        cross_granule_gpu_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(cross_granule_gpu_words[i] >> 8U);
        cross_granule_gpu_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(cross_granule_gpu_words[i]);
    }
    const auto first_cross_granule_token =
        data_ram.reservation_generation(0x121CU);
    const auto second_cross_granule_token =
        data_ram.reservation_generation(0x1220U);
    check(first_cross_granule_token.has_value() &&
          second_cross_granule_token.has_value() &&
          data_ram.write(0xA20U, cross_granule_gpu_bytes) ==
              memory::MemoryResult::Ok &&
          integrated_core.execute_gpu_command_buffer(
              data_ram, 0xA20U, cross_granule_gpu_words.size()),
          "Xenos accepts one contiguous PM4_MEM_WRITE across a reservation-granule boundary");
    const auto first_cross_granule_after =
        data_ram.reservation_generation(0x121CU);
    const auto second_cross_granule_after =
        data_ram.reservation_generation(0x1220U);
    check(first_cross_granule_after.has_value() &&
          second_cross_granule_after.has_value() &&
          first_cross_granule_after->page_epoch ==
              first_cross_granule_token->page_epoch &&
          second_cross_granule_after->page_epoch ==
              second_cross_granule_token->page_epoch &&
          first_cross_granule_after->granule_generation ==
              first_cross_granule_token->granule_generation + 1U &&
          second_cross_granule_after->granule_generation ==
              second_cross_granule_token->granule_generation + 1U,
          "cross-granule Xenos DMA advances both touched reservation tokens exactly once");

    const std::array<std::uint8_t, 4> dma_boundary_sentinel{
        0xA1U, 0xB2U, 0xC3U, 0xD4U};
    const auto dma_boundary_address =
        static_cast<std::uint32_t>(data_ram.size() - 4U);
    check(data_ram.write_backing(dma_boundary_address, dma_boundary_sentinel) ==
              memory::MemoryResult::Ok,
          "prepare final physical DWORD sentinel for GPU DMA boundary test");
    const std::array<std::uint32_t, 4> out_of_range_gpu_mem_write_words{
        gpu_mem_write_words[0], dma_boundary_address, 0x11223344U, 0x55667788U};
    std::array<std::uint8_t, 16> out_of_range_gpu_mem_write_bytes{};
    for (std::size_t i = 0U; i < out_of_range_gpu_mem_write_words.size(); ++i) {
        out_of_range_gpu_mem_write_bytes[i * 4U] =
            static_cast<std::uint8_t>(out_of_range_gpu_mem_write_words[i] >> 24U);
        out_of_range_gpu_mem_write_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(out_of_range_gpu_mem_write_words[i] >> 16U);
        out_of_range_gpu_mem_write_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(out_of_range_gpu_mem_write_words[i] >> 8U);
        out_of_range_gpu_mem_write_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(out_of_range_gpu_mem_write_words[i]);
    }
    const auto generation_before_out_of_range_gpu_dma = data_ram.write_generation();
    check(data_ram.write(0xA40U, out_of_range_gpu_mem_write_bytes) ==
              memory::MemoryResult::Ok &&
          !integrated_core.execute_gpu_command_buffer(
              data_ram, 0xA40U, out_of_range_gpu_mem_write_words.size()),
          "Xenos rejects a PM4_MEM_WRITE whose range crosses physical RAM end");
    check(data_ram.write_generation() ==
              generation_before_out_of_range_gpu_dma + 1U,
          "rejected GPU DMA records command submission but commits no partial range");
    std::array<std::uint8_t, 4> dma_boundary_after{};
    check(data_ram.read(dma_boundary_address, dma_boundary_after,
                        memory::Access::Read) == memory::MemoryResult::Ok &&
          dma_boundary_after == dma_boundary_sentinel,
          "out-of-range PM4_MEM_WRITE leaves final valid RAM DWORD unchanged");
    std::array<std::uint8_t, 4> gpu_writeback_result{};
    check(data_ram.read(0x1000U, gpu_writeback_result,
                        memory::Access::Read) == memory::MemoryResult::Ok &&
          gpu_writeback_result ==
              std::array<std::uint8_t, 4>{0x89U, 0xABU, 0xCDU, 0xEFU},
          "GPU physical writeback is visible to CPU physical RAM reads");

    std::array<std::uint8_t, 4> cpu_guest_readback{};
    check(integrated_core.read_guest(data_ram, 0x1000U, cpu_guest_readback) ==
              memory::MemoryResult::Ok &&
          cpu_guest_readback == gpu_writeback_result,
          "Xenon guest reads immediately observe Xenos DMA writes");

    // Conversely, guest CPU writes must be visible to Xenos physical DMA
    // reads without a stale device-side copy.
    const std::array<std::uint8_t, 16> cpu_dma_source{
        0x3FU, 0x80U, 0x00U, 0x00U, 0x40U, 0x00U, 0x00U, 0x00U,
        0x40U, 0x40U, 0x00U, 0x00U, 0x40U, 0x80U, 0x00U, 0x00U};
    check(integrated_core.write_guest(data_ram, 0x1100U, cpu_dma_source) ==
              memory::MemoryResult::Ok,
          "Xenon guest writes source data for Xenos constant DMA");
    const std::array<std::uint32_t, 4> cpu_to_gpu_dma_words{
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_load_alu_constant_opcode << 8U),
        0x1100U, 4U, 4U};
    std::array<std::uint8_t, 16> cpu_to_gpu_dma_bytes{};
    for (std::size_t i = 0U; i < cpu_to_gpu_dma_words.size(); ++i) {
        cpu_to_gpu_dma_bytes[i * 4U] =
            static_cast<std::uint8_t>(cpu_to_gpu_dma_words[i] >> 24U);
        cpu_to_gpu_dma_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(cpu_to_gpu_dma_words[i] >> 16U);
        cpu_to_gpu_dma_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(cpu_to_gpu_dma_words[i] >> 8U);
        cpu_to_gpu_dma_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(cpu_to_gpu_dma_words[i]);
    }
    check(data_ram.write(0x980U, cpu_to_gpu_dma_bytes) ==
              memory::MemoryResult::Ok &&
          integrated_core.execute_gpu_command_buffer(
              data_ram, 0x980U, cpu_to_gpu_dma_words.size()) &&
          integrated_core.gpu.register_value(0x4004U) == 0x3F800000U &&
          integrated_core.gpu.register_value(0x4005U) == 0x40000000U &&
          integrated_core.gpu.register_value(0x4006U) == 0x40400000U &&
          integrated_core.gpu.register_value(0x4007U) == 0x40800000U,
          "Xenos constant DMA immediately observes Xenon guest RAM writes");

    const std::array<std::uint32_t, 4> failed_cpu_to_gpu_dma_words{
        cpu_to_gpu_dma_words[0], 0xFFFFFFF0U, 4U, 4U};
    std::array<std::uint8_t, 16> failed_cpu_to_gpu_dma_bytes{};
    for (std::size_t i = 0U; i < failed_cpu_to_gpu_dma_words.size(); ++i) {
        failed_cpu_to_gpu_dma_bytes[i * 4U] =
            static_cast<std::uint8_t>(failed_cpu_to_gpu_dma_words[i] >> 24U);
        failed_cpu_to_gpu_dma_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(failed_cpu_to_gpu_dma_words[i] >> 16U);
        failed_cpu_to_gpu_dma_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(failed_cpu_to_gpu_dma_words[i] >> 8U);
        failed_cpu_to_gpu_dma_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(failed_cpu_to_gpu_dma_words[i]);
    }
    const auto dma_register_before_failure =
        integrated_core.gpu.register_value(0x4004U);
    check(data_ram.write(0x9C0U, failed_cpu_to_gpu_dma_bytes) ==
              memory::MemoryResult::Ok &&
          !integrated_core.execute_gpu_command_buffer(
              data_ram, 0x9C0U, failed_cpu_to_gpu_dma_words.size()) &&
          integrated_core.gpu.register_value(0x4004U) ==
              dma_register_before_failure,
          "failed Xenos constant DMA leaves destination constants unchanged");

    // EVENT_WRITE_SHD is modeled as a completion DWORD write, not as a
    // fabricated CPU IRQ. Verify that its documented memory side effect
    // traverses the same physical writeback bridge.
    const std::array<std::uint32_t, 5> gpu_event_write_words{
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x1004U, 0x13579BDFU, 0x80000000U};
    std::array<std::uint8_t, 20> gpu_event_write_bytes{};
    for (std::size_t i = 0U; i < gpu_event_write_words.size(); ++i) {
        gpu_event_write_bytes[i * 4U] =
            static_cast<std::uint8_t>(gpu_event_write_words[i] >> 24U);
        gpu_event_write_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(gpu_event_write_words[i] >> 16U);
        gpu_event_write_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(gpu_event_write_words[i] >> 8U);
        gpu_event_write_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(gpu_event_write_words[i]);
    }
    const auto generation_before_gpu_event_write = data_ram.write_generation();
    const auto reservation_before_gpu_event_write =
        data_ram.reservation_generation(0x1004U);
    check(data_ram.write(0x940U, gpu_event_write_bytes) ==
              memory::MemoryResult::Ok &&
          integrated_core.execute_gpu_command_buffer(
              data_ram, 0x940U, gpu_event_write_words.size()),
          "CPU submits PM4_EVENT_WRITE_SHD completion through XenonCore");
    const auto reservation_after_gpu_event_write =
        data_ram.reservation_generation(0x1004U);
    check(data_ram.write_generation() == generation_before_gpu_event_write + 2U,
          "PM4_EVENT_WRITE_SHD completion DMA uses tracked RAM write");
    check(reservation_before_gpu_event_write.has_value() &&
          reservation_after_gpu_event_write.has_value() &&
          reservation_after_gpu_event_write->granule_generation ==
              reservation_before_gpu_event_write->granule_generation + 1U,
          "PM4_EVENT_WRITE_SHD invalidates the physical reservation token for its completion DWORD");
    std::array<std::uint8_t, 4> gpu_event_result{};
    check(data_ram.read(0x1004U, gpu_event_result,
                        memory::Access::Read) == memory::MemoryResult::Ok &&
          gpu_event_result ==
              std::array<std::uint8_t, 4>{0x13U, 0x57U, 0x9BU, 0xDFU},
          "PM4_EVENT_WRITE_SHD completion DWORD is visible in physical RAM");
    check(!integrated_core.state.external_interrupt_pending,
          "shader completion memory write does not fabricate an external IRQ");
    check(integrated_core.gpu.event_write_completion_count() == 1U,
          "successful EVENT_WRITE_SHD advances the completion sequence once");

    const std::array<std::uint32_t, 5> failed_gpu_event_write_words{
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, static_cast<std::uint32_t>(data_ram.size()), 0x2468ACE0U,
        0x80000000U};
    std::array<std::uint8_t, 20> failed_gpu_event_write_bytes{};
    for (std::size_t i = 0U; i < failed_gpu_event_write_words.size(); ++i) {
        failed_gpu_event_write_bytes[i * 4U] =
            static_cast<std::uint8_t>(failed_gpu_event_write_words[i] >> 24U);
        failed_gpu_event_write_bytes[i * 4U + 1U] =
            static_cast<std::uint8_t>(failed_gpu_event_write_words[i] >> 16U);
        failed_gpu_event_write_bytes[i * 4U + 2U] =
            static_cast<std::uint8_t>(failed_gpu_event_write_words[i] >> 8U);
        failed_gpu_event_write_bytes[i * 4U + 3U] =
            static_cast<std::uint8_t>(failed_gpu_event_write_words[i]);
    }
    check(data_ram.write(0x980U, failed_gpu_event_write_bytes) ==
              memory::MemoryResult::Ok &&
          !integrated_core.execute_gpu_command_buffer(
              data_ram, 0x980U, failed_gpu_event_write_words.size()) &&
          integrated_core.gpu.event_write_completion_count() == 1U,
          "failed EVENT_WRITE_SHD does not advance completion sequence");

    // Xenos CP scratch-register writeback must participate in the same
    // physical reservation-generation tracking as PM4 DMA writes.
    {
        memory::PhysicalMemory scratch_ram(0x4000U);
        auto scratch_core_storage = std::make_unique<machine::XenonCore>();
        auto& scratch_core = *scratch_core_storage;
        const std::array<std::uint8_t, 4> initial_scratch_word{
            0x00U, 0x00U, 0x00U, 0x00U};
        check(scratch_ram.write(0x1300U, initial_scratch_word) ==
                  memory::MemoryResult::Ok,
              "initialize Xenos scratch-register writeback destination");
        const auto before_scratch_write =
            scratch_ram.reservation_generation(0x1300U);
        const std::array<std::uint32_t, 6> scratch_write_words{
            0x000001DCU, 0x00000001U, // SCRATCH_ADDR mask: enable SCRATCH0
            0x000001DDU, 0x00001300U, // SCRATCH_ADDR: physical writeback base
            0x00000578U, 0xC0DEC0DEU  // SCRATCH0: value written to guest RAM
        };
        std::array<std::uint8_t, 24> scratch_write_bytes{};
        for (std::size_t i = 0U; i < scratch_write_words.size(); ++i) {
            scratch_write_bytes[i * 4U] =
                static_cast<std::uint8_t>(scratch_write_words[i] >> 24U);
            scratch_write_bytes[i * 4U + 1U] =
                static_cast<std::uint8_t>(scratch_write_words[i] >> 16U);
            scratch_write_bytes[i * 4U + 2U] =
                static_cast<std::uint8_t>(scratch_write_words[i] >> 8U);
            scratch_write_bytes[i * 4U + 3U] =
                static_cast<std::uint8_t>(scratch_write_words[i]);
        }
        check(scratch_ram.write(0x340U, scratch_write_bytes) ==
                  memory::MemoryResult::Ok &&
              scratch_core.execute_gpu_command_buffer(
                  scratch_ram, 0x340U, scratch_write_words.size()),
              "Xenos CP scratch-register write commits through XenonCore writeback");
        const auto after_scratch_write =
            scratch_ram.reservation_generation(0x1300U);
        std::array<std::uint8_t, 4> scratch_readback{};
        check(scratch_ram.read(0x1300U, scratch_readback) ==
                  memory::MemoryResult::Ok &&
              scratch_readback ==
                  std::array<std::uint8_t, 4>{0xC0U, 0xDEU, 0xC0U, 0xDEU},
              "Xenos scratch-register writeback stores the expected big-endian DWORD");
        check(before_scratch_write.has_value() &&
              after_scratch_write.has_value() &&
              after_scratch_write->page_epoch ==
                  before_scratch_write->page_epoch &&
              after_scratch_write->granule_generation ==
                  before_scratch_write->granule_generation + 1U,
              "Xenos scratch-register writeback advances its physical reservation token");
    }

    // End-to-end CPU/GPU reservation coherence for the CP scratch writeback
    // path: this is distinct from merely checking the RAM generation counter.
    {
        memory::PhysicalMemory scratch_reservation_ram(0x4000U);
        auto scratch_reservation_core_storage = std::make_unique<machine::XenonCore>();
        auto& scratch_reservation_core = *scratch_reservation_core_storage;
        const auto lwarx =
            (31U << 26U) | (7U << 21U) | (3U << 16U) |
            (5U << 11U) | (20U << 1U);
        const auto stwcx =
            (31U << 26U) | (7U << 21U) | (3U << 16U) |
            (5U << 11U) | (150U << 1U) | 1U;
        const std::array<std::uint32_t, 2> reservation_program{lwarx, stwcx};
        const std::array<std::uint32_t, 6> scratch_words{
            0x000001DCU, 0x00000001U, // enable SCRATCH0 writeback
            0x000001DDU, 0x00001200U, // physical destination
            0x00000578U, 0x76543210U  // SCRATCH0 payload
        };
        const auto write_words = [&scratch_reservation_ram](
            std::uint32_t address, const auto& words) {
            std::array<std::uint8_t, 24> bytes{};
            for (std::size_t i = 0U; i < words.size(); ++i) {
                bytes[i * 4U] = static_cast<std::uint8_t>(words[i] >> 24U);
                bytes[i * 4U + 1U] = static_cast<std::uint8_t>(words[i] >> 16U);
                bytes[i * 4U + 2U] = static_cast<std::uint8_t>(words[i] >> 8U);
                bytes[i * 4U + 3U] = static_cast<std::uint8_t>(words[i]);
            }
            return scratch_reservation_ram.write(
                address, std::span<const std::uint8_t>(bytes.data(),
                                                       words.size() * 4U)) ==
                   memory::MemoryResult::Ok;
        };
        const std::array<std::uint8_t, 4> initial_word{
            0x10U, 0x20U, 0x30U, 0x40U};
        check(write_words(0x200U, reservation_program) &&
              scratch_reservation_ram.write(0x1200U, initial_word) ==
                  memory::MemoryResult::Ok &&
              write_words(0x340U, scratch_words),
              "prepare CPU program, reserved word and Xenos scratch command");
        scratch_reservation_core.state.reset(0x200U);
        scratch_reservation_core.state.gpr[3] = 0x1200U;
        scratch_reservation_core.state.gpr[5] = 0U;
        check(scratch_reservation_core.step(scratch_reservation_ram) ==
                  machine::RunResult::Executed &&
              scratch_reservation_core.state.gpr[7] == 0x10203040U &&
              scratch_reservation_core.state.reservation_valid,
              "LWARX reserves the physical word before Xenos scratch writeback");
        check(scratch_reservation_core.execute_gpu_command_buffer(
                  scratch_reservation_ram, 0x340U, scratch_words.size()),
              "Xenos SCRATCH0 writes the CPU-reserved physical word");
        scratch_reservation_core.state.gpr[7] = 0xAABBCCDDU;
        check(scratch_reservation_core.step(scratch_reservation_ram) ==
                  machine::RunResult::Executed &&
              scratch_reservation_core.state.condition_field(0U) == 0U &&
              !scratch_reservation_core.state.reservation_valid,
              "STWCX fails and clears reservation after CP scratch writeback");
        std::array<std::uint8_t, 4> scratch_result{};
        check(scratch_reservation_ram.read(0x1200U, scratch_result) ==
                  memory::MemoryResult::Ok &&
              scratch_result ==
                  std::array<std::uint8_t, 4>{0x76U, 0x54U, 0x32U, 0x10U},
              "failed STWCX preserves the value written by CP scratch writeback");
    }

    // End-to-end reservation coherence: PowerPC LWARX observes RAM,
    // Xenos PM4_MEM_WRITE changes the same physical word, and STWCX must fail.
    {
        memory::PhysicalMemory reservation_gpu_ram(0x4000U);
        auto reservation_gpu_core_storage = std::make_unique<machine::XenonCore>();
        auto& reservation_gpu_core = *reservation_gpu_core_storage;
        const auto lwarx =
            (31U << 26U) | (7U << 21U) | (3U << 16U) |
            (5U << 11U) | (20U << 1U);
        const auto stwcx =
            (31U << 26U) | (7U << 21U) | (3U << 16U) |
            (5U << 11U) | (150U << 1U) | 1U;
        const std::array<std::uint32_t, 2> reservation_program{
            lwarx, stwcx};
        std::array<std::uint8_t, 8> reservation_program_bytes{};
        for (std::size_t i = 0U; i < reservation_program.size(); ++i) {
            reservation_program_bytes[i * 4U] =
                static_cast<std::uint8_t>(reservation_program[i] >> 24U);
            reservation_program_bytes[i * 4U + 1U] =
                static_cast<std::uint8_t>(reservation_program[i] >> 16U);
            reservation_program_bytes[i * 4U + 2U] =
                static_cast<std::uint8_t>(reservation_program[i] >> 8U);
            reservation_program_bytes[i * 4U + 3U] =
                static_cast<std::uint8_t>(reservation_program[i]);
        }
        const std::array<std::uint8_t, 4> initial_reserved_word{
            0x11U, 0x22U, 0x33U, 0x44U};
        check(reservation_gpu_ram.write(0x200U, reservation_program_bytes) ==
                  memory::MemoryResult::Ok &&
              reservation_gpu_ram.write(0x1200U, initial_reserved_word) ==
                  memory::MemoryResult::Ok,
              "prepare PowerPC reservation program and target RAM word");
        reservation_gpu_core.state.reset(0x200U);
        reservation_gpu_core.state.gpr[3] = 0x1200U;
        reservation_gpu_core.state.gpr[5] = 0U;
        check(reservation_gpu_core.step(reservation_gpu_ram) ==
                  machine::RunResult::Executed &&
              reservation_gpu_core.state.gpr[7] == 0x11223344U &&
              reservation_gpu_core.state.reservation_valid,
              "XenonCore LWARX establishes a reservation on physical RAM");

        const std::array<std::uint32_t, 4> reservation_gpu_dma_words{
            (3U << 30U) | (1U << 16U) |
                (gpu::XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
            0x1200U, 0x89ABCDEFU, 0x80000000U};
        std::array<std::uint8_t, 16> reservation_gpu_dma_bytes{};
        for (std::size_t i = 0U; i < reservation_gpu_dma_words.size(); ++i) {
            reservation_gpu_dma_bytes[i * 4U] =
                static_cast<std::uint8_t>(reservation_gpu_dma_words[i] >> 24U);
            reservation_gpu_dma_bytes[i * 4U + 1U] =
                static_cast<std::uint8_t>(reservation_gpu_dma_words[i] >> 16U);
            reservation_gpu_dma_bytes[i * 4U + 2U] =
                static_cast<std::uint8_t>(reservation_gpu_dma_words[i] >> 8U);
            reservation_gpu_dma_bytes[i * 4U + 3U] =
                static_cast<std::uint8_t>(reservation_gpu_dma_words[i]);
        }
        check(reservation_gpu_ram.write(0x300U, reservation_gpu_dma_bytes) ==
                  memory::MemoryResult::Ok &&
              reservation_gpu_core.execute_gpu_command_buffer(
                  reservation_gpu_ram, 0x300U, reservation_gpu_dma_words.size()),
              "Xenos PM4_MEM_WRITE updates the reserved PowerPC physical word");
        reservation_gpu_core.state.gpr[7] = 0x55667788U;
        check(reservation_gpu_core.step(reservation_gpu_ram) ==
                  machine::RunResult::Executed &&
              reservation_gpu_core.state.condition_field(0U) == 0U &&
              !reservation_gpu_core.state.reservation_valid,
              "STWCX fails and clears reservation after an intervening Xenos DMA write");
        std::array<std::uint8_t, 4> gpu_written_reserved_word{};
        check(reservation_gpu_ram.read(0x1200U, gpu_written_reserved_word,
                  memory::Access::Read) == memory::MemoryResult::Ok &&
              gpu_written_reserved_word ==
                  std::array<std::uint8_t, 4>{0x89U, 0xABU, 0xCDU, 0xEFU},
              "failed STWCX preserves the newer value written by the Xenos GPU");
    }

    // The explicit Xenos interrupt bridge latches a Xenon external request.
    // It is independent from EVENT_WRITE_SHD until native event routing is
    // specified, and delivery remains governed by MSR[EE] at CPU boundaries.
    auto gpu_irq_core_storage = std::make_unique<machine::XenonCore>();
    auto& gpu_irq_core = *gpu_irq_core_storage;
    const std::array<std::uint8_t, 4> gpu_irq_nop{0x60U, 0x00U, 0x00U, 0x00U};
    check(data_ram.write(0xA00U, gpu_irq_nop) == memory::MemoryResult::Ok,
          "write instruction for GPU IRQ bridge test");
    gpu_irq_core.state.reset(0xA00U);
    gpu_irq_core.state.msr = 0U;
    gpu_irq_core.bind_gpu_physical_writeback(data_ram);
    gpu_irq_core.gpu.set_interrupt_enabled(false);
    check(gpu_irq_core.gpu.request_interrupt() &&
          gpu_irq_core.gpu.interrupt_pending() &&
          !gpu_irq_core.state.external_interrupt_pending,
          "masked Xenos request is latched without asserting Xenon external IRQ");
    gpu_irq_core.gpu.set_interrupt_enabled(true);
    check(gpu_irq_core.state.external_interrupt_pending &&
          gpu_irq_core.gpu.interrupt_pending(),
          "enabling Xenos interrupt delivery forwards a previously pending request");
    check(gpu_irq_core.step(data_ram) == machine::RunResult::Executed &&
          gpu_irq_core.state.pc == 0xA04U &&
          gpu_irq_core.state.external_interrupt_pending,
          "GPU IRQ remains pending while Xenon MSR[EE] is clear");
    gpu_irq_core.state.msr = 0x8000U;
    check(gpu_irq_core.step(data_ram) == machine::RunResult::ExceptionTaken &&
          gpu_irq_core.state.pc == 0x500U &&
          !gpu_irq_core.state.external_interrupt_pending,
          "GPU IRQ is delivered at the next enabled Xenon instruction boundary");
    check(gpu_irq_core.gpu.acknowledge_interrupt() &&
          !gpu_irq_core.gpu.interrupt_pending() &&
          !gpu_irq_core.gpu.acknowledge_interrupt(),
          "Xenos software interrupt latch acknowledges once and clears pending state");

    // Exercise the documented CP source-status path through the real XenonCore
    // interrupt callback, rather than raising only the generic GPU IRQ latch.
    auto cp_irq_core_storage = std::make_unique<machine::XenonCore>();
    auto& cp_irq_core = *cp_irq_core_storage;
    check(data_ram.write(0xA00U, gpu_irq_nop) == memory::MemoryResult::Ok,
          "write instruction for CP source IRQ integration test");
    cp_irq_core.state.reset(0xA00U);
    cp_irq_core.state.msr = 0x8000U;
    cp_irq_core.bind_gpu_physical_writeback(data_ram);
    check(cp_irq_core.gpu.write_register(
              gpu::XenosCommandProcessor::cp_int_cntl_index,
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          cp_irq_core.gpu.raise_cp_interrupt(
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          cp_irq_core.state.external_interrupt_pending,
          "enabled CP ring-buffer source reaches Xenon external IRQ bridge");
    std::array<std::uint8_t, 4> cp_irq_status{};
    check(cp_irq_core.gpu.read_mmio(
              gpu::XenosCommandProcessor::mmio_base +
                  static_cast<std::uint32_t>(
                      gpu::XenosCommandProcessor::cp_int_status_index) * 4U,
              cp_irq_status) &&
          cp_irq_status == std::array<std::uint8_t, 4>{0x80U, 0U, 0U, 0U},
          "XenonCore-integrated CP source remains visible in CP_INT_STATUS");
    check(cp_irq_core.step(data_ram) == machine::RunResult::ExceptionTaken &&
          cp_irq_core.state.pc == 0x500U &&
          !cp_irq_core.state.external_interrupt_pending,
          "XenonCore takes enabled external interrupt from CP source");
    check(cp_irq_core.gpu.write_register(
              gpu::XenosCommandProcessor::cp_int_ack_index,
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          cp_irq_core.gpu.read_mmio(
              gpu::XenosCommandProcessor::mmio_base +
                  static_cast<std::uint32_t>(
                      gpu::XenosCommandProcessor::cp_int_status_index) * 4U,
              cp_irq_status) &&
          cp_irq_status == std::array<std::uint8_t, 4>{0U, 0U, 0U, 0U} &&
          cp_irq_core.gpu.acknowledge_interrupt() &&
          !cp_irq_core.gpu.interrupt_pending(),
          "guest CP source ACK and Xenon external interrupt acknowledgement are independent");

    std::cerr << "CHECKPOINT 13\n";
    // CPU machine owns the audio producer queue; device output remains explicit.
    check(integrated_core.submit_audio_pcm16({321, -321, 123, -123}) &&
          integrated_core.pending_audio_frames() == 2U,
          "machine routes stereo PCM samples into attached audio engine");

    std::cerr << "CHECKPOINT 14\n";
    // The machine instruction-fetch path must honor Execute independently
    // from Read: executable-only guest pages are valid code mappings.
    memory::PhysicalMemory execute_only_ram(0x4000);
    const std::array<std::uint8_t, 4> execute_only_addi{0x38, 0x60, 0x00, 0x07};
    check(execute_only_ram.write(0x1000, execute_only_addi) == memory::MemoryResult::Ok,
          "store synthetic instruction in physical backing page");
    auto execute_only_core_storage = std::make_unique<machine::XenonCore>();
    auto& execute_only_core = *execute_only_core_storage;
    check(execute_only_core.map_guest_page(0x9000, 0x1000,
          static_cast<std::uint8_t>(memory::Access::Execute)) == memory::MemoryResult::Ok,
          "map guest code page with Execute but without Read permission");
    execute_only_core.state.reset(0x9000);
    check(execute_only_core.step(execute_only_ram) == machine::RunResult::Executed &&
          execute_only_core.state.gpr[3] == 7U &&
          execute_only_core.state.pc == 0x9004U,
          "XenonCore fetches and executes from Execute-only virtual page");

    if (failures == 0) std::cout << "Onix360 Xenon core integration tests passed\n";
    // External IRQ requests remain latched while MSR[EE] is disabled,
    // then enter vector 0x500 at the next instruction boundary.
    memory::PhysicalMemory irq_ram(0x4000);
    const std::array<std::uint8_t, 4> irq_nop{0x60, 0x00, 0x00, 0x00};
    check(irq_ram.write(0x300, irq_nop) == memory::MemoryResult::Ok,
          "write synthetic instruction before external interrupt test");
    auto irq_core_storage = std::make_unique<machine::XenonCore>();
    auto& irq_core = *irq_core_storage;
    irq_core.state.reset(0x300);
    irq_core.state.msr = 0;
    irq_core.state.request_external_interrupt();
    check(irq_core.step(irq_ram) == machine::RunResult::Executed &&
          irq_core.state.pc == 0x304 &&
          irq_core.state.external_interrupt_pending,
          "masked external interrupt remains pending while guest executes");
    irq_core.state.msr = 0x8000U;
    const auto saved_irq_pc = irq_core.state.pc;
    check(irq_core.step(irq_ram) == machine::RunResult::ExceptionTaken &&
          irq_core.state.pc == 0x500U &&
          irq_core.state.srr0 == saved_irq_pc &&
          irq_core.state.srr1 == 0x8000U &&
          !irq_core.state.external_interrupt_pending,
          "enabled external interrupt enters vector and saves guest context");

    // Decrementer requests use the PPC decrementer exception vector and
    // remain pending while external exceptions are globally masked.
    memory::PhysicalMemory dec_ram(0x4000);
    check(dec_ram.write(0x600, irq_nop) == memory::MemoryResult::Ok,
          "write synthetic instruction for decrementer interrupt test");
    auto dec_core_storage = std::make_unique<machine::XenonCore>();
    auto& dec_core = *dec_core_storage;
    dec_core.state.reset(0x600);
    dec_core.state.request_decrementer_interrupt();
    check(dec_core.step(dec_ram) == machine::RunResult::Executed &&
          dec_core.state.pc == 0x604 &&
          dec_core.state.decrementer_interrupt_pending,
          "masked decrementer interrupt remains pending");
    dec_core.state.msr = 0x8000U;
    const auto saved_dec_pc = dec_core.state.pc;
    check(dec_core.step(dec_ram) == machine::RunResult::ExceptionTaken &&
          dec_core.state.pc == 0x900U &&
          dec_core.state.srr0 == saved_dec_pc &&
          dec_core.state.srr1 == 0x8000U &&
          !dec_core.state.decrementer_interrupt_pending,
          "enabled decrementer interrupt enters vector 0x900 and saves context");
    // Time Base is a split 64-bit counter with independently readable halves.
    cpu::XenonThreadState tb_state{};
    tb_state.reset(0x700);
    tb_state.advance_timebase(0xFFFFFFFEULL);
    check(tb_state.read_timebase_upper() == 0U &&
          tb_state.read_timebase_lower() == 0xFFFFFFFEU,
          "timebase exposes lower counter before wrap");
    tb_state.advance_timebase(3U);
    check(tb_state.read_timebase_upper() == 1U &&
          tb_state.read_timebase_lower() == 1U,
          "timebase carries into upper half on 32-bit wrap");
    tb_state.write_timebase_lower(0xAABBCCDDU);
    check(tb_state.read_timebase_upper() == 1U &&
          tb_state.read_timebase_lower() == 0xAABBCCDDU,
          "writing TBL preserves TBU");
    tb_state.write_timebase_upper(0x11223344U);
    check(tb_state.read_timebase_upper() == 0x11223344U &&
          tb_state.read_timebase_lower() == 0xAABBCCDDU,
          "writing TBU preserves TBL");
    tb_state.reset();
    check(tb_state.timebase_ticks == 0U,
          "CPU reset clears emulated timebase");

    // DEC underflow latches the decrementer exception request.
    cpu::XenonThreadState timer_state{};
    timer_state.reset(0x700);
    timer_state.write_decrementer(3U);
    timer_state.advance_decrementer(2U);
    check(timer_state.decrementer == 1U &&
          !timer_state.decrementer_interrupt_pending,
          "decrementer counts down without premature interrupt");
    timer_state.advance_decrementer(2U);
    check(timer_state.decrementer == 0xFFFFFFFFU &&
          timer_state.decrementer_interrupt_pending,
          "decrementer underflow latches interrupt request");
    timer_state.write_decrementer(10U);
    check(timer_state.decrementer_interrupt_pending,
          "writing DEC does not silently discard a latched request");
    dec_core.state.request_decrementer_interrupt();
    dec_core.state.reset(0x600);
    check(!dec_core.state.decrementer_interrupt_pending,
          "CPU reset clears pending decrementer interrupt");

    // XenonCore advances the provisional DEC clock once per interpreted
    // instruction and delivers underflow at the following instruction boundary.
    check(dec_ram.write(0x604, irq_nop) == memory::MemoryResult::Ok,
          "write second synthetic instruction for integrated DEC timing");
    auto timed_core_storage = std::make_unique<machine::XenonCore>();
    auto& timed_core = *timed_core_storage;
    timed_core.state.reset(0x600);
    timed_core.state.msr = 0x8000U;
    timed_core.state.write_decrementer(1U);
    check(timed_core.step(dec_ram) == machine::RunResult::Executed &&
          timed_core.state.decrementer == 0U &&
          timed_core.state.timebase_ticks == 1U &&
          timed_core.state.pc == 0x604U,
          "DEC advances by one provisional tick after first instruction");
    check(timed_core.step(dec_ram) == machine::RunResult::ExceptionTaken &&
          timed_core.state.pc == 0x900U &&
          timed_core.state.srr0 == 0x604U &&
          timed_core.state.timebase_ticks == 2U &&
          timed_core.state.decrementer_interrupt_pending == false,
          "DEC underflow is delivered before the next instruction executes");

    // DEC is exposed through the privileged mfspr/mtspr instruction path.
    const auto encode_spr = [](unsigned rs, unsigned spr, unsigned xo) {
        return (31U << 26U) | (rs << 21U) |
            ((spr & 0x1FU) << 16U) | ((spr >> 5U) << 11U) | (xo << 1U);
    };
    const auto encode_be_word = [](std::uint32_t word) {
        return std::array<std::uint8_t, 4>{
            static_cast<std::uint8_t>(word >> 24U),
            static_cast<std::uint8_t>(word >> 16U),
            static_cast<std::uint8_t>(word >> 8U),
            static_cast<std::uint8_t>(word)};
    };
    memory::PhysicalMemory spr_ram(0x4000);
    const auto mfspr_dec = encode_be_word(encode_spr(4U, 22U, 339U));
    const auto mtspr_dec = encode_be_word(encode_spr(5U, 22U, 467U));
    check(spr_ram.write(0x700, mfspr_dec) == memory::MemoryResult::Ok &&
          spr_ram.write(0x704, mtspr_dec) == memory::MemoryResult::Ok,
          "write mfspr DEC and mtspr DEC instructions");
    auto spr_core_storage = std::make_unique<machine::XenonCore>();
    auto& spr_core = *spr_core_storage;
    spr_core.state.reset(0x700);
    spr_core.state.write_decrementer(0x12345679U);
    check(spr_core.step(spr_ram) == machine::RunResult::Executed &&
          spr_core.state.gpr[4] == 0x12345678U,
          "mfspr reads the DEC value after the machine timer tick");
    spr_core.state.gpr[5] = 0xCAFEBABEU;
    spr_core.state.pc = 0x704;
    check(spr_core.step(spr_ram) == machine::RunResult::Executed &&
          spr_core.state.decrementer == 0xCAFEBABEU,
          "mtspr writes the DEC register from a guest GPR");
    auto protected_spr_core_storage = std::make_unique<machine::XenonCore>();
    auto& protected_spr_core = *protected_spr_core_storage;
    protected_spr_core.state.reset(0x700);
    protected_spr_core.state.msr = std::uint64_t{1} << 14U;
    check(protected_spr_core.step(spr_ram) == machine::RunResult::ExceptionTaken &&
          protected_spr_core.state.exception_vector == 0x700U,
          "problem-state mfspr DEC raises a program exception");

    // Unified checkpoint restores CPU, RAM permissions and both software
    // translation layers as one validated machine state.
    memory::PhysicalMemory snapshot_ram(0x40000);
    auto snapshot_core_storage = std::make_unique<machine::XenonCore>();
    auto& snapshot_core = *snapshot_core_storage;
    snapshot_core.state.reset(0x81234U);
    snapshot_core.state.gpr[7] = 0xAABBCCDDEEFF0011ULL;
    snapshot_core.state.msr = 0x8000U;
    check(snapshot_ram.write(0x5234, std::array<std::uint8_t,4>{1,2,3,4}) ==
              memory::MemoryResult::Ok,
          "write RAM bytes before unified machine checkpoint");
    check(snapshot_ram.set_page_permissions(0x5000, memory::PhysicalMemory::page_size,
              static_cast<std::uint8_t>(memory::Access::Read) |
              static_cast<std::uint8_t>(memory::Access::Execute)) ==
              memory::MemoryResult::Ok,
          "set guest RAM permissions before unified machine checkpoint");
    check(snapshot_core.map_guest_page(0x80000, 0x5000, 5U) ==
              memory::MemoryResult::Ok,
          "map guest virtual page before unified machine checkpoint");
    machine::XenonCore::Snapshot machine_snapshot;
    check(snapshot_core.capture_snapshot(machine_snapshot, snapshot_ram),
          "capture unified machine checkpoint through failure-reporting API");

    // A kernel-less checkpoint must not be restored into a machine that has
    // an attached live kernel runtime: doing so would mix two machine timelines.
    kernel::KernelRuntime mismatched_kernel;
    auto mismatched_kernel_core_storage = std::make_unique<machine::XenonCore>();
    auto& mismatched_kernel_core = *mismatched_kernel_core_storage;
    mismatched_kernel_core.attach_kernel_runtime(mismatched_kernel);
    mismatched_kernel_core.state.reset(0x3450U);
    mismatched_kernel_core.state.gpr[9] = 0x1234U;
    std::array<std::uint8_t, 4> mismatch_ram_before{};
    std::array<std::uint8_t, 4> mismatch_ram_after{};
    check(snapshot_ram.read(0x5234U, mismatch_ram_before) == memory::MemoryResult::Ok,
          "capture RAM before rejecting kernel-topology mismatch");
    check(!mismatched_kernel_core.restore_snapshot(machine_snapshot, snapshot_ram) &&
          mismatched_kernel_core.state.pc == 0x3450U &&
          mismatched_kernel_core.state.gpr[9] == 0x1234U &&
          snapshot_ram.read(0x5234U, mismatch_ram_after) == memory::MemoryResult::Ok &&
          mismatch_ram_after == mismatch_ram_before,
          "rejects kernel-less checkpoint on attached-kernel machine without publishing CPU or RAM");

    snapshot_core.state.gpr[7] = 0;
    snapshot_core.state.pc = 0;
    snapshot_core.address_space.flush();
    snapshot_core.mmu_enabled = false;
    const std::array<std::uint8_t,4> snapshot_corruption{9,9,9,9};
    check(snapshot_ram.write_backing(0x5234U, snapshot_corruption) ==
              memory::MemoryResult::Ok,
          "prepare tracked RAM corruption before snapshot restore");
    check(snapshot_core.restore_snapshot(machine_snapshot, snapshot_ram),
          "restore unified CPU RAM and address-space checkpoint");
    std::array<std::uint8_t,4> restored_bytes{};
    check(snapshot_core.state.pc == 0x81234U &&
          snapshot_core.state.gpr[7] == 0xAABBCCDDEEFF0011ULL &&
          snapshot_core.mmu_enabled &&
          snapshot_core.address_space.translate(0x80000, memory::Access::Read,
              snapshot_ram).result == memory::MemoryResult::Ok &&
          snapshot_ram.read(0x5234, restored_bytes) == memory::MemoryResult::Ok &&
          restored_bytes == std::array<std::uint8_t,4>{1,2,3,4} &&
          snapshot_ram.page_permissions(0x5000).value_or(0) == 5U,
          "unified checkpoint restores CPU registers, mappings, RAM and permissions");
    // A pending Xenos IRQ must survive the complete machine restore.
    memory::PhysicalMemory gpu_irq_snapshot_ram(0x4000);
    auto gpu_irq_snapshot_core_storage = std::make_unique<machine::XenonCore>();
    auto& gpu_irq_snapshot_core = *gpu_irq_snapshot_core_storage;
    gpu_irq_snapshot_core.state.reset(0x1000U);
    gpu_irq_snapshot_core.state.msr = 0x8000U;
    gpu_irq_snapshot_core.bind_gpu_physical_writeback(gpu_irq_snapshot_ram);
    check(gpu_irq_snapshot_core.gpu.write_register(
              gpu::XenosCommandProcessor::cp_int_cntl_index,
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          gpu_irq_snapshot_core.gpu.raise_cp_interrupt(
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          gpu_irq_snapshot_core.state.external_interrupt_pending,
          "raise GPU CP interrupt before coordinated machine snapshot");
    // Model the CPU having accepted the external exception while the CP source
    // latch remains asserted; the machine snapshot must preserve both states.
    gpu_irq_snapshot_core.state.external_interrupt_pending = false;
    const auto gpu_irq_machine_snapshot =
        gpu_irq_snapshot_core.capture_snapshot(gpu_irq_snapshot_ram);
    check(gpu_irq_snapshot_core.gpu.write_register(
              gpu::XenosCommandProcessor::cp_int_ack_index,
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          gpu_irq_snapshot_core.gpu.acknowledge_interrupt(),
          "clear live GPU interrupt after capturing machine snapshot");
    check(gpu_irq_snapshot_core.restore_snapshot(
              gpu_irq_machine_snapshot, gpu_irq_snapshot_ram) &&
          gpu_irq_snapshot_core.gpu.interrupt_pending() &&
          gpu_irq_snapshot_core.state.external_interrupt_pending,
          "machine restore reconciles pending GPU IRQ with restored CPU context");
    check(gpu_irq_snapshot_core.step(gpu_irq_snapshot_ram) ==
              machine::RunResult::ExceptionTaken &&
          gpu_irq_snapshot_core.state.exception_vector == 0x500U &&
          !gpu_irq_snapshot_core.state.external_interrupt_pending,
          "restored GPU IRQ is delivered through Xenon external interrupt vector");

    // A checkpoint with a quiet GPU interrupt line must also clear a
    // later live CP request; restoring only asserted IRQs would leak events
    // from the discarded machine timeline into the restored CPU.
    check(gpu_irq_snapshot_core.gpu.write_register(
              gpu::XenosCommandProcessor::cp_int_ack_index,
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          gpu_irq_snapshot_core.gpu.acknowledge_interrupt() &&
          !gpu_irq_snapshot_core.gpu.interrupt_pending() &&
          !gpu_irq_snapshot_core.state.external_interrupt_pending,
          "clear GPU CP and Xenon interrupt latches before quiet checkpoint");
    const auto quiet_gpu_irq_snapshot =
        gpu_irq_snapshot_core.capture_snapshot(gpu_irq_snapshot_ram);
    check(gpu_irq_snapshot_core.gpu.raise_cp_interrupt(
              gpu::XenosCommandProcessor::cp_int_rb_bit) &&
          gpu_irq_snapshot_core.state.external_interrupt_pending,
          "raise a new live GPU request after quiet checkpoint");
    check(gpu_irq_snapshot_core.restore_snapshot(
              quiet_gpu_irq_snapshot, gpu_irq_snapshot_ram) &&
          !gpu_irq_snapshot_core.gpu.interrupt_pending() &&
          !gpu_irq_snapshot_core.state.external_interrupt_pending,
          "quiet machine restore discards GPU IRQs raised on the abandoned timeline");
    std::array<std::uint8_t, 4> restored_quiet_cp_status{};
    check(gpu_irq_snapshot_core.gpu.read_mmio(
              gpu::XenosCommandProcessor::mmio_base +
                  static_cast<std::uint32_t>(
                      gpu::XenosCommandProcessor::cp_int_status_index) * 4U,
              restored_quiet_cp_status) &&
          restored_quiet_cp_status == std::array<std::uint8_t, 4>{0U, 0U, 0U, 0U},
          "quiet machine restore also clears the CP source-status register");

    // The machine snapshot also carries the attached guest kernel runtime.
    kernel::KernelRuntime snapshot_kernel;
    auto kernel_snapshot_core_storage = std::make_unique<machine::XenonCore>();
    auto& kernel_snapshot_core = *kernel_snapshot_core_storage;
    kernel_snapshot_core.attach_kernel_runtime(snapshot_kernel);
    cpu::XenonThreadState kernel_thread_context{};
    kernel_thread_context.reset(0xA000);
    kernel_thread_context.reservation_valid = true;
    kernel_thread_context.reservation_address = 0x82002000U;
    kernel_thread_context.reservation_physical_valid = true;
    kernel_thread_context.reservation_physical_address = 0x2000U;
    kernel_thread_context.reservation_generation = 7U;
    const auto kernel_thread_id = snapshot_kernel.create_guest_thread(kernel_thread_context, 9);
    const auto kernel_event_id = snapshot_kernel.create_guest_event(true, false);
    check(kernel_thread_id && kernel_event_id &&
          kernel_snapshot_core.schedule_guest_thread(),
          "prepare attached kernel runtime for machine snapshot");
    check(snapshot_kernel.wait_guest_event(*kernel_event_id,
              kernel_snapshot_core.state) == kernel::WaitResult::Blocked,
          "block guest thread before machine snapshot");
    const auto full_kernel_machine_snapshot =
        kernel_snapshot_core.capture_snapshot(snapshot_ram);
    check(full_kernel_machine_snapshot.kernel.has_value() &&
          full_kernel_machine_snapshot.kernel->threads.threads.size() == 1 &&
          full_kernel_machine_snapshot.kernel->synchronization.events.size() == 1,
          "machine snapshot includes attached scheduler and synchronization state");

    // The reverse topology mismatch must also fail: a detached destination
    // cannot publish a checkpoint containing scheduler/handle state.
    const auto detached_pc_before_kernel_restore = snapshot_core.state.pc;
    const auto detached_gpr_before_kernel_restore = snapshot_core.state.gpr[11];
    std::array<std::uint8_t, 4> detached_ram_before_kernel_restore{};
    std::array<std::uint8_t, 4> detached_ram_after_kernel_restore{};
    check(snapshot_ram.read(0x5234U, detached_ram_before_kernel_restore) ==
              memory::MemoryResult::Ok,
          "capture RAM before rejecting attached-kernel checkpoint on detached machine");
    check(!snapshot_core.restore_snapshot(full_kernel_machine_snapshot, snapshot_ram) &&
          snapshot_core.state.pc == detached_pc_before_kernel_restore &&
          snapshot_core.state.gpr[11] == detached_gpr_before_kernel_restore &&
          snapshot_ram.read(0x5234U, detached_ram_after_kernel_restore) ==
              memory::MemoryResult::Ok &&
          detached_ram_after_kernel_restore == detached_ram_before_kernel_restore,
          "rejects attached-kernel checkpoint on detached machine without publishing CPU or RAM");

    check(snapshot_kernel.set_guest_event(*kernel_event_id),
          "mutate live kernel after machine snapshot");
    check(kernel_snapshot_core.restore_snapshot(full_kernel_machine_snapshot, snapshot_ram) &&
          snapshot_kernel.thread_scheduler().find(*kernel_thread_id)->status ==
              kernel::ThreadStatus::Blocked &&
          !snapshot_kernel.thread_scheduler().find(*kernel_thread_id)->context.reservation_valid &&
          !snapshot_kernel.thread_scheduler().find(*kernel_thread_id)->context.reservation_physical_valid &&
          snapshot_kernel.thread_scheduler().find(*kernel_thread_id)->context.reservation_address == 0U &&
          snapshot_kernel.thread_scheduler().find(*kernel_thread_id)->context.reservation_generation == 0U,
          "machine restore reinstates blocked guest thread and invalidates stale thread reservations");
    check(snapshot_kernel.set_guest_event(*kernel_event_id) &&
          snapshot_kernel.thread_scheduler().find(*kernel_thread_id)->status ==
              kernel::ThreadStatus::Ready,
          "restored event can release restored guest thread");

    // Restore a machine checkpoint while a guest APC routine is active.
    kernel::KernelRuntime active_apc_kernel;
    auto active_apc_core_storage = std::make_unique<machine::XenonCore>();
    auto& active_apc_core = *active_apc_core_storage;
    active_apc_core.attach_kernel_runtime(active_apc_kernel);
    cpu::XenonThreadState active_thread_context{};
    active_thread_context.reset(0xA000U);
    const auto active_thread_id =
        active_apc_kernel.create_guest_thread(active_thread_context, 9);
    check(active_thread_id && active_apc_core.schedule_guest_thread(),
          "prepare running guest thread for global active APC snapshot");
    auto active_apc_machine_snapshot =
        active_apc_core.capture_snapshot(snapshot_ram);
    cpu::XenonThreadState saved_apc_context =
        active_apc_machine_snapshot.cpu;
    saved_apc_context.pc = 0xA004U;
    saved_apc_context.gpr[3] = kernel::KernelRuntime::kStatusUserApc;
    active_apc_machine_snapshot.kernel->active_apcs[*active_thread_id] =
        saved_apc_context;
    // Model the APC routine having branched through LR to the sentinel;
    // complete_guest_apc consumes the return sentinel from the live PC.
    active_apc_machine_snapshot.cpu.pc =
        kernel::KernelRuntime::kApcReturnSentinel;
    active_apc_machine_snapshot.cpu.lr =
        kernel::KernelRuntime::kApcReturnSentinel;
    active_apc_core.state.pc = 0xB000U;
    check(active_apc_core.restore_snapshot(
              active_apc_machine_snapshot, snapshot_ram),
          "global machine restore accepts active guest APC continuation");
    check(active_apc_core.state.pc ==
              kernel::KernelRuntime::kApcReturnSentinel &&
          active_apc_core.kernel_runtime->complete_guest_apc(
              active_apc_core.state) &&
          active_apc_core.state.pc == 0xA004U &&
          active_apc_core.state.gpr[3] ==
              kernel::KernelRuntime::kStatusUserApc,
          "global machine restore resumes Xenon context after active APC return");

    // A machine with an attached kernel must not execute a stale CPU
    // context when the scheduler has no runnable guest thread. A later event
    // signal must make the blocked context eligible for the next run batch.
    memory::PhysicalMemory scheduler_ram(0x4000);
    const std::array<std::uint8_t, 4> guest_nop{0x60, 0x00, 0x00, 0x00};
    check(scheduler_ram.write(0x1000, guest_nop) == memory::MemoryResult::Ok,
          "write guest NOP for scheduler idle/resume test");
    kernel::KernelRuntime idle_kernel;
    auto idle_core_storage = std::make_unique<machine::XenonCore>();
    auto& idle_core = *idle_core_storage;
    idle_core.attach_kernel_runtime(idle_kernel);
    idle_core.guest_scheduler_enabled = true;
    idle_core.state.reset(0x1000);
    const auto idle_batch = idle_core.run(scheduler_ram, 4);
    check(idle_batch.stop_reason == machine::RunResult::Paused &&
          idle_batch.instructions_executed == 0 &&
          idle_core.state.pc == 0x1000 &&
          idle_core.state.timebase_ticks == 0,
          "does not execute stale CPU state when no guest thread is runnable");
    cpu::XenonThreadState blocked_context{};
    blocked_context.reset(0x1000);
    const auto blocked_id = idle_kernel.create_guest_thread(blocked_context);
    const auto resume_event = idle_kernel.create_guest_event(true, false);
    check(blocked_id && resume_event && idle_core.schedule_guest_thread(),
          "creates and schedules guest thread for idle wakeup test");
    check(idle_kernel.wait_guest_event(*resume_event, idle_core.state) ==
              kernel::WaitResult::Blocked,
          "blocks only runnable guest thread on an event");
    const auto blocked_batch = idle_core.run(scheduler_ram, 4);
    check(blocked_batch.stop_reason == machine::RunResult::Paused &&
          blocked_batch.instructions_executed == 0,
          "keeps machine paused while every guest thread is blocked");
    check(idle_kernel.set_guest_event(*resume_event),
          "signals event to wake blocked guest thread");
    const auto scheduler_resumed_batch = idle_core.run(scheduler_ram, 1);
    check(scheduler_resumed_batch.instructions_executed == 1 &&
          idle_core.state.pc == 0x1004,
          "resumes signaled guest thread on the next execution batch");

    // The unified machine checkpoint must preserve the complete architectural
    // CPU context, not only the integer registers and program counter.
    memory::PhysicalMemory cpu_context_ram(0x4000U);
    auto cpu_context_core_storage = std::make_unique<machine::XenonCore>();
    auto& cpu_context_core = *cpu_context_core_storage;
    auto& cpu_context = cpu_context_core.state;
    cpu_context.reset(0x12345678U);
    cpu_context.gpr[31] = 0xFEDCBA9876543210ULL;
    cpu_context.fpr[17] = 0x400921FB54442D18ULL;
    cpu_context.vr[93].lane = {0x01234567U, 0x89ABCDEFU,
                               0x13579BDFU, 0x2468ACE0U};
    cpu_context.lr = 0x1111222233334444ULL;
    cpu_context.ctr = 0x5555666677778888ULL;
    cpu_context.xer = 0x80000000ULL;
    cpu_context.cr = 0xA5C369F0U;
    cpu_context.msr = 0x8000U;
    cpu_context.segment_registers[7] = 0x61234567U;
    cpu_context.fpscr = 0xA5A500F8U;
    cpu_context.vscr = 0x00010001U;
    cpu_context.srr0 = 0x2222333344445555ULL;
    cpu_context.srr1 = 0x8000U;
    cpu_context.dar = 0xDEADBEEFU;
    cpu_context.exception_pending = true;
    cpu_context.external_interrupt_pending = true;
    cpu_context.decrementer_interrupt_pending = true;
    cpu_context.reservation_valid = true;
    cpu_context.reservation_address = 0xABC0U;
    cpu_context.decrementer = 0x80000001U;
    cpu_context.timebase_ticks = 0x123456789ABCDEF0ULL;
    cpu_context.exception_vector = 0x700U;
    const auto full_cpu_context_snapshot =
        cpu_context_core.capture_snapshot(cpu_context_ram);
    cpu_context.reset(0x2000U);
    check(cpu_context_core.restore_snapshot(full_cpu_context_snapshot,
                                             cpu_context_ram),
          "restore complete CPU architectural context snapshot");
    check(cpu_context.pc == 0x12345678U &&
          cpu_context.gpr[31] == 0xFEDCBA9876543210ULL &&
          cpu_context.fpr[17] == 0x400921FB54442D18ULL &&
          cpu_context.vr[93].lane ==
              std::array<std::uint32_t,4>{0x01234567U, 0x89ABCDEFU,
                                          0x13579BDFU, 0x2468ACE0U} &&
          cpu_context.lr == 0x1111222233334444ULL &&
          cpu_context.ctr == 0x5555666677778888ULL &&
          cpu_context.xer == 0x80000000ULL &&
          cpu_context.cr == 0xA5C369F0U && cpu_context.msr == 0x8000U &&
          cpu_context.segment_registers[7] == 0x61234567U &&
          cpu_context.fpscr == 0xA5A500F8U &&
          cpu_context.vscr == 0x00010001U &&
          cpu_context.srr0 == 0x2222333344445555ULL &&
          cpu_context.srr1 == 0x8000U && cpu_context.dar == 0xDEADBEEFU &&
          cpu_context.exception_pending &&
          cpu_context.external_interrupt_pending &&
          cpu_context.decrementer_interrupt_pending &&
          !cpu_context.reservation_valid &&
          !cpu_context.reservation_physical_valid &&
          cpu_context.reservation_address == 0U &&
          cpu_context.reservation_physical_address == 0U &&
          cpu_context.reservation_generation == 0U &&
          cpu_context.decrementer == 0x80000001U &&
          cpu_context.timebase_ticks == 0x123456789ABCDEF0ULL &&
          cpu_context.exception_vector == 0x700U,
          "snapshot round-trip preserves FPU, VMX, MMU, exception and timer state while invalidating stale reservations");

    auto corrupt_machine_snapshot = machine_snapshot;
    corrupt_machine_snapshot.address_space.pages[0].permissions = 0x80U;
    snapshot_core.state.gpr[7] = 0x55U;
    check(!snapshot_core.restore_snapshot(corrupt_machine_snapshot, snapshot_ram) &&
          snapshot_core.state.gpr[7] == 0x55U,
          "invalid unified checkpoint is rejected without changing live CPU state");

    auto corrupt_htab_machine_snapshot = machine_snapshot;
    corrupt_htab_machine_snapshot.physical_memory.bytes[0x5234U] = 0xEEU;
    corrupt_htab_machine_snapshot.hashed_page_table.configured = true;
    corrupt_htab_machine_snapshot.hashed_page_table.physical_base = 0x1000U;
    corrupt_htab_machine_snapshot.hashed_page_table.group_count = 3U;
    snapshot_core.state.gpr[7] = 0x66U;
    std::array<std::uint8_t, 4> ram_before_rejected_htab{};
    check(snapshot_ram.read(0x5234U, ram_before_rejected_htab) ==
              memory::MemoryResult::Ok,
          "capture live RAM before rejecting malformed HTAB snapshot");
    check(!snapshot_core.restore_snapshot(corrupt_htab_machine_snapshot, snapshot_ram) &&
          snapshot_core.state.gpr[7] == 0x66U &&
          snapshot_ram.read(0x5234U, restored_bytes) == memory::MemoryResult::Ok &&
          restored_bytes == ram_before_rejected_htab &&
          snapshot_core.address_space.translate(0x80000U, memory::Access::Read,
              snapshot_ram).result == memory::MemoryResult::Ok,
          "invalid staged HTAB rejects full restore without publishing staged RAM, CPU or MMU");


    // A machine-wide snapshot must carry a suspended indirect Xenos stream
    // together with guest RAM, then resume it without refetching mutable IBs.
    memory::PhysicalMemory gpu_wait_ram(0x10000U);
    const std::array<std::uint32_t, 3> gpu_wait_root{
        (3U << 30U) | (1U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x7100U, 10U};
    const std::array<std::uint32_t, 10> gpu_wait_child{
        (3U << 30U) | (4U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x4500U, 0xA1B2C3D4U, 0xFFFFFFFFU, 0U,
        (3U << 30U) | (2U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x4400U, 0x2222U};
    for (std::size_t i = 0U; i < gpu_wait_root.size(); ++i)
        check(gpu_wait_ram.write_u32_be(0x7000U + i * 4U,
                                        gpu_wait_root[i]) == memory::MemoryResult::Ok,
              "write root indirect buffer into guest RAM");
    for (std::size_t i = 0U; i < gpu_wait_child.size(); ++i)
        check(gpu_wait_ram.write_u32_be(0x7100U + i * 4U,
                                        gpu_wait_child[i]) == memory::MemoryResult::Ok,
              "write child indirect buffer into guest RAM");
    auto gpu_wait_source_storage = std::make_unique<machine::XenonCore>();
    auto& gpu_wait_source = *gpu_wait_source_storage;
    gpu_wait_source.bind_gpu_physical_writeback(gpu_wait_ram);
    std::size_t gpu_wait_root_reads = 0U;
    std::size_t gpu_wait_child_reads = 0U;
    const auto read_gpu_wait_ram =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= 0x7000U && address < 0x7000U + 12U)
                ++gpu_wait_root_reads;
            if (address >= 0x7100U && address < 0x7100U + 40U)
                ++gpu_wait_child_reads;
            std::array<std::uint32_t, 1> word{};
            if (gpu_wait_ram.read_u32_be(address, word) != memory::MemoryResult::Ok)
                return false;
            value = word[0];
            return true;
        };
    const std::array<std::uint32_t, 3> gpu_wait_submission{
        (3U << 30U) | (1U << 16U) |
            (gpu::XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x7000U, 3U};
    check(gpu_wait_source.gpu.execute_stream_result(
              gpu_wait_submission, read_gpu_wait_ram) ==
              gpu::XenosCommandProcessor::StreamResult::Pending &&
          gpu_wait_source.gpu.wait_pending(),
          "machine GPU suspends on nested WAIT before coordinated checkpoint");
    const auto gpu_wait_machine_snapshot =
        gpu_wait_source.capture_snapshot(gpu_wait_ram);
    const auto root_reads_at_checkpoint = gpu_wait_root_reads;
    const auto child_reads_at_checkpoint = gpu_wait_child_reads;

    auto gpu_wait_restored_storage = std::make_unique<machine::XenonCore>();

    auto& gpu_wait_restored = *gpu_wait_restored_storage;
    memory::PhysicalMemory gpu_wait_restored_ram(0x10000U);
    gpu_wait_restored.bind_gpu_physical_writeback(gpu_wait_restored_ram);
    check(gpu_wait_restored.restore_snapshot(
              gpu_wait_machine_snapshot, gpu_wait_restored_ram) &&
          gpu_wait_restored.gpu.wait_pending(),
          "machine restore reinstates suspended Xenos continuation with RAM");
    // Change both levels after restore. The pending command must still execute
    // the pre-snapshot event write from the saved staging tree.
    check(gpu_wait_restored_ram.write_u32_be(0x7004U, 0x7200U) ==
              memory::MemoryResult::Ok &&
          gpu_wait_restored_ram.write_u32_be(0x7008U, 4U) ==
              memory::MemoryResult::Ok &&
          gpu_wait_restored_ram.write_u32_be(0x7120U, 0x7300U) ==
              memory::MemoryResult::Ok &&
          gpu_wait_restored_ram.write_u32_be(0x7124U, 0xDEADBEEFU) ==
              memory::MemoryResult::Ok &&
          gpu_wait_restored_ram.write_u32_be(0x4500U, 0xA1B2C3D4U) ==
              memory::MemoryResult::Ok,
          "mutate restored guest IB memory and satisfy nested WAIT");
    const auto read_restored_gpu_wait_ram =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= 0x7000U && address < 0x7000U + 12U)
                ++gpu_wait_root_reads;
            if (address >= 0x7100U && address < 0x7100U + 40U)
                ++gpu_wait_child_reads;
            std::array<std::uint32_t, 1> word{};
            if (gpu_wait_restored_ram.read_u32_be(address, word) !=
                memory::MemoryResult::Ok) return false;
            value = word[0];
            return true;
        };
    check(gpu_wait_restored.gpu.execute_stream_result(
              gpu_wait_submission, read_restored_gpu_wait_ram) ==
              gpu::XenosCommandProcessor::StreamResult::Completed &&
          gpu_wait_root_reads == root_reads_at_checkpoint &&
          gpu_wait_child_reads == child_reads_at_checkpoint,
          "restored machine resumes cached indirect tree without guest command rereads");
    std::array<std::uint32_t, 1> gpu_wait_event_result{};
    check(gpu_wait_restored_ram.read_u32_be(0x4400U, gpu_wait_event_result) ==
              memory::MemoryResult::Ok &&
          gpu_wait_event_result[0] == 0x2222U,
          "restored machine commits original cached event write after WAIT");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
