#pragma once

#include "onix360/input/controller_state.hpp"
#include "onix360/input/xinput_backend.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/cpu/xenon_state.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace onix360::kernel {

// Frontend-owned snapshot consumed by the XAM XamInputGetState export.
// The frontend updates these slots from its controller backend; the guest
// receives only the serialized Xbox 360 XINPUT_STATE structure.
struct XamInputControllerSlot {
    bool connected{};
    std::uint32_t packet_number{};
    input::ControllerState state{};
};

struct XamInputGetStateContext {
    memory::PhysicalMemory* ram{};
    const memory::AddressSpace* address_space{};
    std::array<XamInputControllerSlot, 4> controllers{};

    // Refresh all guest-visible slots from the host XInput backend. The same
    // interface is intentionally mockable for deterministic service tests.
    template <typename Backend>
    void refresh_controllers(const Backend& backend) noexcept {
        for (std::size_t i = 0; i < controllers.size(); ++i) {
            input::ControllerState next{};
            std::uint32_t packet = 0;
            auto& slot = controllers[i];
            if (backend.poll(next, static_cast<unsigned>(i), &packet)) {
                slot.connected = true;
                slot.packet_number = packet;
                slot.state = next;
            } else {
                slot.connected = false;
                slot.packet_number = 0;
                slot.state = {};
            }
        }
    }
};

inline constexpr std::uint32_t kErrorSuccess = 0;
inline constexpr std::uint32_t kErrorInvalidParameter = 87;
inline constexpr std::uint32_t kErrorDeviceNotConnected = 1167;

// XAM ordinal 0x0191. Guest ABI: r3=user index, r4=guest XINPUT_STATE*,
// return value in r3. Xbox 360 PowerPC guest fields are serialized big-endian.
[[nodiscard]] inline void xam_input_get_state(
    cpu::XenonThreadState& thread, void* opaque) noexcept {
    auto* context = static_cast<XamInputGetStateContext*>(opaque);
    const auto user_index = thread.gpr[3];
    const auto output_address = thread.gpr[4];
    if (!context || !context->ram || !context->address_space ||
        user_index >= context->controllers.size() ||
        output_address == 0 || output_address > UINT32_MAX) {
        thread.gpr[3] = kErrorInvalidParameter;
        return;
    }

    const auto& slot = context->controllers[static_cast<std::size_t>(user_index)];
    if (!slot.connected) {
        thread.gpr[3] = kErrorDeviceNotConnected;
        return;
    }

    const auto translated = context->address_space->translate_range(
        output_address, 16, memory::Access::Write, *context->ram);
    if (translated.result != memory::MemoryResult::Ok) {
        thread.gpr[3] = kErrorInvalidParameter;
        return;
    }

    const auto put_u16 = [](std::array<std::uint8_t, 16>& bytes,
                            std::size_t offset, std::uint16_t value) {
        bytes[offset] = static_cast<std::uint8_t>(value >> 8U);
        bytes[offset + 1U] = static_cast<std::uint8_t>(value);
    };
    const auto put_u32 = [](std::array<std::uint8_t, 16>& bytes,
                            std::size_t offset, std::uint32_t value) {
        bytes[offset] = static_cast<std::uint8_t>(value >> 24U);
        bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 16U);
        bytes[offset + 2U] = static_cast<std::uint8_t>(value >> 8U);
        bytes[offset + 3U] = static_cast<std::uint8_t>(value);
    };

    std::array<std::uint8_t, 16> bytes{};
    put_u32(bytes, 0, slot.packet_number);
    put_u16(bytes, 4, slot.state.buttons);
    bytes[6] = slot.state.left_trigger;
    bytes[7] = slot.state.right_trigger;
    put_u16(bytes, 8, static_cast<std::uint16_t>(slot.state.left_x));
    put_u16(bytes, 10, static_cast<std::uint16_t>(slot.state.left_y));
    put_u16(bytes, 12, static_cast<std::uint16_t>(slot.state.right_x));
    put_u16(bytes, 14, static_cast<std::uint16_t>(slot.state.right_y));

    if (context->ram->write(translated.physical_address, bytes) != memory::MemoryResult::Ok) {
        thread.gpr[3] = kErrorInvalidParameter;
        return;
    }
    thread.gpr[3] = kErrorSuccess;
}

} // namespace onix360::kernel
