#pragma once
#include <array>
#include <cstdint>
namespace onix360::cpu {
struct XenonThreadState {
 std::array<std::uint64_t,32> gpr{};
 std::array<std::uint64_t,32> fpr{}; // IEEE-754 binary64 bit patterns
 struct alignas(16) VectorRegister { std::array<std::uint32_t,4> lane{}; };
 std::array<VectorRegister,128> vr{}; // 128 VMX registers, four 32-bit lanes each
 std::uint64_t pc{0},lr{0},ctr{0},xer{0};
 std::uint32_t cr{0};
 std::uint64_t msr{0};
 // SDR1 is retained only for the opt-in generic PowerPC OEA hashed-page-table model.
 std::uint32_t sdr1{0};
 // Architectural PowerPC segment registers; consumed by the hashed-page-table memory bus.
 std::array<std::uint32_t,16> segment_registers{};
 std::uint32_t fpscr{0};
 // AltiVec Vector Status and Control Register (SAT is numeric bit 0).
 std::uint32_t vscr{0};
 // PowerPC exception-save registers and last fault address.
 std::uint64_t srr0{0},srr1{0},dar{0};
 // Book III-S Data Storage Interrupt Status Register (SPR 18).
 std::uint32_t dsisr{0};
 bool exception_pending{false};
 // Level-triggered external interrupt request; retained while MSR[EE] is clear.
 bool external_interrupt_pending{false};
 // Decrementer exception request, raised by the machine timer/scheduler.
 bool decrementer_interrupt_pending{false};
 // Load-reserve/store-conditional tracks the effective address plus its
 // translated physical reservation granule generation when a bus supplies it.
 bool reservation_valid{false};
 std::uint64_t reservation_address{0};
 bool reservation_physical_valid{false};
 std::uint64_t reservation_physical_address{0};
 std::uint64_t reservation_page_epoch{0};
 std::uint16_t reservation_generation{0};
 // PowerPC DEC register; decremented by explicit emulated timebase ticks.
 std::uint32_t decrementer{0xFFFFFFFFU};
 // Monotonic emulated PowerPC time-base counter; frequency is configured by the machine.
 std::uint64_t timebase_ticks{0};
 std::uint32_t exception_vector{0};
 void raise_exception(std::uint32_t vector,std::uint64_t fault_address=0) noexcept {
  srr0=pc;srr1=msr;dar=fault_address;exception_vector=vector;exception_pending=true;msr=0;pc=vector;
 }
 void clear_exception() noexcept {exception_pending=false;exception_vector=0;}
 void raise_data_storage_exception(std::uint64_t fault_address,
                                   bool store_access) noexcept {
  dsisr = store_access ? 0x02000000U : 0U; // DSISR[6]: store operation.
  raise_exception(0x300U, fault_address);
 }
 void request_external_interrupt() noexcept { external_interrupt_pending = true; }
 void request_decrementer_interrupt() noexcept { decrementer_interrupt_pending = true; }
 void write_decrementer(std::uint32_t value) noexcept { decrementer = value; }
 void advance_timebase(std::uint64_t ticks) noexcept { timebase_ticks += ticks; }
 [[nodiscard]] std::uint32_t read_timebase_lower() const noexcept {
  return static_cast<std::uint32_t>(timebase_ticks);
 }
 [[nodiscard]] std::uint32_t read_timebase_upper() const noexcept {
  return static_cast<std::uint32_t>(timebase_ticks >> 32U);
 }
 void write_timebase_lower(std::uint32_t value) noexcept {
  timebase_ticks = (timebase_ticks & 0xFFFFFFFF00000000ULL) | value;
 }
 void write_timebase_upper(std::uint32_t value) noexcept {
  timebase_ticks = (static_cast<std::uint64_t>(value) << 32U) |
                   (timebase_ticks & 0xFFFFFFFFULL);
 }
 // TBL/TBU writes are exposed through privileged mtspr encodings.

 void advance_decrementer(std::uint32_t ticks) noexcept {
  if (ticks == 0) return;
  const std::uint32_t previous = decrementer;
  decrementer -= ticks;
  // DEC raises its request when the signed counter crosses from
  // nonnegative to negative. A large decrement while already negative
  // must not manufacture a second edge-triggered request.
  const bool was_nonnegative = (previous & 0x80000000U) == 0;
  const bool is_negative = (decrementer & 0x80000000U) != 0;
  if (was_nonnegative && is_negative) decrementer_interrupt_pending = true;
 }
 [[nodiscard]] bool take_decrementer_interrupt() noexcept {
  if (!decrementer_interrupt_pending || !external_interrupt_enabled()) return false;
  decrementer_interrupt_pending = false;
  raise_exception(0x900U);
  return true;
 }
 [[nodiscard]] bool external_interrupt_enabled() const noexcept { return (msr & 0x8000U) != 0; }
 [[nodiscard]] bool take_external_interrupt() noexcept {
  if (!external_interrupt_pending || !external_interrupt_enabled()) return false;
  external_interrupt_pending = false;
  raise_exception(0x500U);
  return true;
 }
 // Deliver one pending asynchronous interrupt using PowerPC priority:
 // external input is checked before the decrementer. Unselected requests
 // remain latched for a later boundary.
 [[nodiscard]] bool take_pending_interrupt() noexcept {
  if (take_external_interrupt()) return true;
  return take_decrementer_interrupt();
 }
 void set_fpscr_exception(std::uint32_t mask) noexcept { fpscr |= mask; }
 void clear_fpscr_exceptions() noexcept { fpscr &= ~0xF8U; }
 void reset(std::uint64_t entry_point=0) noexcept {gpr.fill(0);fpr.fill(0);for(auto& v:vr)v.lane.fill(0);segment_registers.fill(0);pc=entry_point;lr=ctr=xer=msr=0;sdr1=0;cr=fpscr=vscr=0;srr0=srr1=dar=0;dsisr=0;clear_exception();external_interrupt_pending=false;decrementer_interrupt_pending=false;decrementer=0xFFFFFFFFU;timebase_ticks=0;reservation_valid=false;reservation_address=0;reservation_physical_valid=false;reservation_physical_address=0;reservation_page_epoch=0;reservation_generation=0;}
 [[nodiscard]] std::uint8_t condition_field(unsigned field)const noexcept{return field>=8?0:static_cast<std::uint8_t>((cr>>(28U-field*4U))&0xFU);}
 void set_condition_field(unsigned field,std::uint8_t value)noexcept{if(field>=8)return;unsigned shift=28U-field*4U;std::uint32_t mask=0xFU<<shift;cr=(cr&~mask)|((static_cast<std::uint32_t>(value)&0xFU)<<shift);}
};
}