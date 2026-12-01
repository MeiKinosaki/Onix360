#include "onix360/kernel/kernel_runtime.hpp"
#include "onix360/kernel/xam_input_service.hpp"
#include "onix360/input/xinput_backend.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

struct FakeXInputBackend {
    bool poll(onix360::input::ControllerState& output, unsigned user_index,
              std::uint32_t* packet_number) const noexcept {
        if (user_index != 0) {
            output = {};
            if (packet_number) *packet_number = 0;
            return false;
        }
        output = {};
        output.buttons = onix360::input::A;
        output.left_x = 1234;
        if (packet_number) *packet_number = 77;
        return true;
    }
};

int main() {
    using namespace onix360;
    memory::PhysicalMemory ram(0x10000);
    kernel::KernelRuntime runtime;
    memory::AddressSpace address_space;
    (void)address_space.map_page(0x4000, 0x4000, 2U);
    (void)address_space.map_page(0x5000, 0x5000, 1U); // guest read-only
    kernel::XamInputGetStateContext context{};
    context.ram = &ram;
    context.address_space = &address_space;
    context.controllers[1].connected = true;
    context.controllers[1].packet_number = 55;
    context.controllers[1].state.buttons = input::B;
    context.refresh_controllers(FakeXInputBackend{});
    const bool refreshed_connected = context.controllers[0].connected &&
        context.controllers[0].packet_number == 77 &&
        context.controllers[0].state.buttons == input::A &&
        context.controllers[0].state.left_x == 1234;
    const bool disconnected_cleared = !context.controllers[1].connected &&
        context.controllers[1].packet_number == 0 &&
        context.controllers[1].state.buttons == 0;
    context.controllers[0].connected = true;
    context.controllers[0].packet_number = 0x12345678;
    context.controllers[0].state.buttons = input::A | input::Start;
    context.controllers[0].state.left_trigger = 0x40;
    context.controllers[0].state.right_trigger = 0xC0;
    context.controllers[0].state.left_x = -32768;
    context.controllers[0].state.left_y = 32767;
    context.controllers[0].state.right_x = -1;
    context.controllers[0].state.right_y = 1;

    int failures = 0;
    const auto check = [&](bool value, const char* message) {
        if (!value) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
    };

    input::XInputBackend backend;
    input::ControllerState stale_snapshot{};
    stale_snapshot.buttons = input::A;
    stale_snapshot.left_x = 1234;
    std::uint32_t stale_packet = 99;
    check(refreshed_connected, "refreshes connected host controller snapshot");
    check(disconnected_cleared, "clears guest slot after host controller disconnects");

    check(!backend.poll(stale_snapshot, 99, &stale_packet) &&
          stale_snapshot.buttons == 0 && stale_snapshot.left_x == 0 &&
          stale_packet == 0,
          "invalid host controller index clears stale snapshot and packet");

    check(runtime.register_context_function_export(
        "xam.xex", 0x0191, 0x220, 0x200,
        kernel::xam_input_get_state, &context, ram),
        "registers XamInputGetState with source-listed XAM ordinal");

    cpu::XenonThreadState call{};
    call.gpr[0] = 0x220;
    call.gpr[3] = 0;
    call.gpr[4] = 0x4000;
    check(runtime.dispatch(call) && call.gpr[3] == kernel::kErrorSuccess,
          "connected controller returns success");

    std::array<std::uint8_t, 16> output{};
    check(ram.read(0x4000, output) == memory::MemoryResult::Ok &&
          output == std::array<std::uint8_t,16>{
              0x12,0x34,0x56,0x78, 0x10,0x10,0x40,0xC0,
              0x80,0x00,0x7F,0xFF, 0xFF,0xFF,0x00,0x01},
          "writes the 16-byte big-endian XINPUT_STATE layout");

    call.gpr[0] = 0x220;
    call.gpr[3] = 1;
    call.gpr[4] = 0x4000;
    check(runtime.dispatch(call) &&
          call.gpr[3] == kernel::kErrorDeviceNotConnected,
          "disconnected controller returns ERROR_DEVICE_NOT_CONNECTED");

    call.gpr[0] = 0x220;
    call.gpr[3] = 4;
    call.gpr[4] = 0x4000;
    check(runtime.dispatch(call) &&
          call.gpr[3] == kernel::kErrorInvalidParameter,
          "out-of-range controller index returns ERROR_INVALID_PARAMETER");

    call.gpr[0] = 0x220;
    call.gpr[3] = 0;
    call.gpr[4] = 0xFFFF;
    check(runtime.dispatch(call) &&
          call.gpr[3] == kernel::kErrorInvalidParameter,
          "unmapped guest virtual output range is rejected");

    call.gpr[0] = 0x220;
    call.gpr[3] = 0;
    call.gpr[4] = 0;
    check(runtime.dispatch(call) &&
          call.gpr[3] == kernel::kErrorInvalidParameter,
          "null guest XINPUT_STATE pointer is rejected");

    // The first page is mapped, but the second is not. A 16-byte XINPUT_STATE
    // beginning eight bytes before the page boundary must fail as one range.
    call.gpr[0] = 0x220;
    call.gpr[3] = 0;
    call.gpr[4] = 0x4FF8;
    check(runtime.dispatch(call) &&
          call.gpr[3] == kernel::kErrorInvalidParameter,
          "XINPUT_STATE crossing into an unmapped page is rejected");

    std::array<std::uint8_t, 16> read_only_before{};
    read_only_before.fill(0xA5);
    (void)ram.write(0x5000, read_only_before);
    call.gpr[0] = 0x220;
    call.gpr[3] = 0;
    call.gpr[4] = 0x5000;
    check(runtime.dispatch(call) &&
          call.gpr[3] == kernel::kErrorInvalidParameter,
          "read-only guest XINPUT_STATE buffer is rejected");
    std::array<std::uint8_t, 16> read_only_after{};
    check(ram.read(0x5000, read_only_after) == memory::MemoryResult::Ok &&
          read_only_after == read_only_before,
          "rejected read-only guest buffer remains unchanged");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
