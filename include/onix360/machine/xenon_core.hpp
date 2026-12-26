#pragma once

#include "onix360/cpu/powerpc_interpreter.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/memory/xenon_address_layout.hpp"
#include "onix360/kernel/kernel_runtime.hpp"
#include "onix360/xex/xex_image_loader.hpp"
#include "onix360/audio/audio_engine.hpp"
#include "onix360/input/controller_state.hpp"
#include "onix360/input/xinput_backend.hpp"
#include "onix360/input/keyboard_mouse_backend.hpp"
#include "onix360/gpu/xenos_command_processor.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace onix360::machine {

enum class RunResult : std::uint8_t {
    Executed,
    FetchFault,
    UnsupportedInstruction,
    DataMemoryFault,
    InstructionAlignmentFault,
    DataAlignmentFault,
    ExceptionTaken,
    Paused,
};

enum class LaunchResult : std::uint8_t { Started, EntryPointNotExecutable };

struct GuestControllerInput {
    input::XInputBackend::ActionStates actions{};
    std::uint16_t buttons{};
    float left_x{};
    float left_y{};
    float right_x{};
    float right_y{};
    std::uint8_t left_trigger{};
    std::uint8_t right_trigger{};
    bool connected{false};
};

struct XenonCore {
    struct PerformanceCounters {
        std::uint64_t step_calls{};
        std::uint64_t guest_data_reads{};
        std::uint64_t guest_data_writes{};
        std::uint64_t guest_instruction_fetches{};
        std::uint64_t mmu_translation_requests{};
    };
    PerformanceCounters performance_counters{};

    void reset_performance_counters() noexcept {
        performance_counters = {};
    }

    cpu::XenonThreadState state{};
    // Last guest instruction/fault telemetry for retail-title boot diagnosis.
    std::uint64_t last_instruction_pc{0};
    std::uint64_t last_fault_address{0};
    std::uint32_t last_instruction_word{0};
    RunResult last_stop_reason{RunResult::Executed};
    kernel::KernelRuntime* kernel_runtime{nullptr};
    gpu::XenosCommandProcessor gpu{};
    // Reusable guest PM4 staging buffer; transient and excluded from save states.
    std::vector<std::uint32_t> gpu_command_scratch{};
    input::ControllerState controller{};
    input::XInputBackend xinput{};
    input::KeyboardMouseBackend keyboard_mouse{};

    void set_keyboard_mouse_window(void* window) noexcept {
        keyboard_mouse.set_focus_window(window);
    }

    [[nodiscard]] static constexpr memory::XenonAddressRegionInfo
    classify_guest_address(std::uint32_t address) noexcept {
        return memory::classify_xenon_address(address);
    }

    input::ControllerMapping controller_mapping{};
    GuestControllerInput guest_controller_input{};
    struct GuestInputContext { XenonCore* core{}; memory::PhysicalMemory* ram{}; };
    GuestInputContext guest_input_context{};
    std::uint32_t guest_input_packet_number{0};
    bool guest_input_override_enabled{false};
    unsigned guest_input_override_user{0};

    // Supplies a deterministic controller snapshot for frontend adapters,
    // replay and tests. Normal operation continues to poll the host XInput
    // backend unless this explicit override is enabled.
    void set_guest_controller_snapshot(const GuestControllerInput& snapshot,
                                       std::uint32_t packet_number,
                                       unsigned user_index = 0) noexcept {
        guest_controller_input = snapshot;
        guest_input_packet_number = packet_number;
        guest_input_override_user = user_index;
        guest_input_override_enabled = true;
    }

    [[nodiscard]] bool poll_controller(unsigned user_index = 0) noexcept {
        const bool connected = xinput.poll(controller, user_index);
        if (!connected) guest_controller_input = {};
        return connected;
    }

    // Samples the host controller and publishes a normalized, mapped snapshot
    // for the machine/input layer. This is not yet an emulated XInput kernel API.
    [[nodiscard]] bool poll_guest_controller(int deadzone_preset = 2,
                                              unsigned user_index = 0) noexcept {
        if (guest_input_override_enabled) {
            if (user_index != guest_input_override_user ||
                !guest_controller_input.connected) return false;
            return true;
        }
        input::XInputBackend::ActionStates actions{};
        input::ControllerState raw{};
        std::uint32_t packet_number = 0;
        if (!xinput.poll_mapped(controller_mapping, actions, &raw, user_index,
                                &packet_number)) {
            if (!keyboard_mouse.poll(raw, user_index, &packet_number)) {
                guest_input_packet_number = 0;
                controller = {};
                guest_controller_input = {};
                return false;
            }
            for (std::size_t i = 0; i < actions.size(); ++i)
                actions[i] = controller_mapping.active(
                    static_cast<input::GameAction>(i), raw);
        }
        controller = raw;
        guest_input_packet_number = packet_number;
        const auto clamp_preset = deadzone_preset < 0 || deadzone_preset > 4
            ? 2 : deadzone_preset;
        guest_controller_input.actions = actions;
        guest_controller_input.buttons = raw.buttons;
        guest_controller_input.left_x = raw.left_x_normalized_for_preset(clamp_preset);
        guest_controller_input.left_y = raw.left_y_normalized_for_preset(clamp_preset);
        guest_controller_input.right_x = raw.right_x_normalized_for_preset(clamp_preset);
        guest_controller_input.right_y = raw.right_y_normalized_for_preset(clamp_preset);
        guest_controller_input.left_trigger = raw.left_trigger;
        guest_controller_input.right_trigger = raw.right_trigger;
        guest_controller_input.connected = true;
        return true;
    }

    // Register the source-listed XAM input export as a guest-callable
    // service. The XEX import thunk is linked by KernelRuntime's resolver.
    [[nodiscard]] bool register_guest_xam_input_get_state(
        std::uint32_t host_trampoline_address, memory::PhysicalMemory& ram,
        std::uint16_t service_id = 0x0191U) {
        if (!kernel_runtime || guest_input_context.core) return false;
        guest_input_context = {this, &ram};
        if (!kernel_runtime->register_context_function_export(
                "xam.xex", 0x0191U, service_id, host_trampoline_address,
                &XenonCore::xam_input_get_state_service, &guest_input_context, ram)) {
            guest_input_context = {};
            return false;
        }
        return true;
    }

    // XAM ordinal 0x0193: forward guest motor speeds to the host XInput device.
    [[nodiscard]] bool register_guest_xam_input_set_state(
        std::uint32_t host_trampoline_address, memory::PhysicalMemory& ram,
        std::uint16_t service_id = 0x0193U) {
        if (!kernel_runtime || !guest_input_context.core) return false;
        return kernel_runtime->register_context_function_export(
            "xam.xex", 0x0193U, service_id, host_trampoline_address,
            &XenonCore::xam_input_set_state_service, &guest_input_context, ram);
    }

    static void xam_input_set_state_service(
        cpu::XenonThreadState& guest, void* opaque) noexcept {
        auto& context = *static_cast<GuestInputContext*>(opaque);
        if (!context.core || !context.ram || guest.gpr[3] >= 4U ||
            guest.gpr[4] == 0U || guest.gpr[4] > UINT32_MAX) {
            guest.gpr[3] = 87U; // ERROR_INVALID_PARAMETER
            return;
        }
        std::array<std::uint8_t, 4> bytes{};
        if (context.core->read_guest(*context.ram, guest.gpr[4], bytes) !=
            memory::MemoryResult::Ok) {
            guest.gpr[3] = 487U; // ERROR_INVALID_ADDRESS
            return;
        }
        const auto left = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(bytes[0]) << 8U) | bytes[1]);
        const auto right = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(bytes[2]) << 8U) | bytes[3]);
        if (!context.core->xinput.set_vibration(
                static_cast<unsigned>(guest.gpr[3]), left, right)) {
            guest.gpr[3] = 1167U; // ERROR_DEVICE_NOT_CONNECTED / backend unavailable
            return;
        }
        guest.gpr[3] = 0U; // ERROR_SUCCESS
    }

    // XAM ordinal 0x0192: report a connected host controller through the
    // retail XINPUT_CAPABILITIES guest ABI (20 bytes, big-endian fields).
    [[nodiscard]] bool register_guest_xam_input_get_capabilities(
        std::uint32_t host_trampoline_address, memory::PhysicalMemory& ram,
        std::uint16_t service_id = 0x0192U) {
        if (!kernel_runtime || !guest_input_context.core) return false;
        return kernel_runtime->register_context_function_export(
            "xam.xex", 0x0192U, service_id, host_trampoline_address,
            &XenonCore::xam_input_get_capabilities_service, &guest_input_context, ram);
    }

    static void xam_input_get_capabilities_service(
        cpu::XenonThreadState& guest, void* opaque) noexcept {
        auto& context = *static_cast<GuestInputContext*>(opaque);
        if (!context.core || !context.ram || guest.gpr[3] >= 4U ||
            guest.gpr[4] > 1U || guest.gpr[5] == 0U || guest.gpr[5] > 0xFFFFFFFFULL) {
            guest.gpr[3] = 87U; // ERROR_INVALID_PARAMETER
            return;
        }
        auto& core = *context.core;
        if (!core.poll_guest_controller(2, static_cast<unsigned>(guest.gpr[3]))) {
            guest.gpr[3] = 1167U; // ERROR_DEVICE_NOT_CONNECTED
            return;
        }
        // XINPUT_CAPABILITIES: type/subtype/flags, XINPUT_GAMEPAD and vibration.
        // Report the standard gamepad controls exposed by the XInput backend.
        const std::array<std::uint8_t, 20> capabilities{
            0x01U, 0x01U, 0x00U, 0x00U, // gamepad type, subtype, flags
            0xF3U, 0xFFU,             // supported buttons
            0xFFU, 0xFFU,             // trigger range
            0x7FU, 0xFFU, 0x80U, 0x00U, // left stick range
            0x7FU, 0xFFU, 0x80U, 0x00U, // right stick range
            0xFFU, 0xFFU, 0xFFU, 0xFFU  // vibration motor range
        };
        if (core.write_guest(*context.ram, guest.gpr[5], capabilities) !=
            memory::MemoryResult::Ok) {
            guest.gpr[3] = 487U; // ERROR_INVALID_ADDRESS
            return;
        }
        guest.gpr[3] = 0U; // ERROR_SUCCESS
    }

    [[nodiscard]] static std::array<std::uint8_t, 16> encode_xam_input_state(
        const GuestControllerInput& input, std::uint32_t packet_number) noexcept {
        const auto be16 = [](std::uint16_t value, std::size_t offset,
                             std::array<std::uint8_t,16>& bytes) {
            bytes[offset] = static_cast<std::uint8_t>(value >> 8U);
            bytes[offset + 1U] = static_cast<std::uint8_t>(value);
        };
        const auto axis = [](float value) {
            const auto scaled = value <= -1.0F ? -32768.0F :
                (value >= 1.0F ? 32767.0F : value * 32767.0F);
            return static_cast<std::uint16_t>(static_cast<std::int16_t>(scaled));
        };
        std::array<std::uint8_t,16> bytes{};
        bytes[0] = static_cast<std::uint8_t>(packet_number >> 24U);
        bytes[1] = static_cast<std::uint8_t>(packet_number >> 16U);
        bytes[2] = static_cast<std::uint8_t>(packet_number >> 8U);
        bytes[3] = static_cast<std::uint8_t>(packet_number);
        be16(input.buttons, 4, bytes);
        bytes[6] = input.left_trigger;
        bytes[7] = input.right_trigger;
        be16(axis(input.left_x), 8, bytes);
        be16(axis(input.left_y), 10, bytes);
        be16(axis(input.right_x), 12, bytes);
        be16(axis(input.right_y), 14, bytes);
        return bytes;
    }

    [[nodiscard]] memory::MemoryResult write_xam_input_state(
        memory::PhysicalMemory& ram, std::uint64_t guest_address,
        const GuestControllerInput& input, std::uint32_t packet_number) const noexcept {
        const auto snapshot = encode_xam_input_state(input, packet_number);
        return write_guest(ram, guest_address, snapshot);
    }

    static void xam_input_get_state_service(
        cpu::XenonThreadState& guest, void* opaque) noexcept {
        auto& context = *static_cast<GuestInputContext*>(opaque);
        if (!context.core || !context.ram || guest.gpr[3] >= 4U ||
            guest.gpr[4] == 0U) {
            guest.gpr[3] = 87U; // ERROR_INVALID_PARAMETER
            return;
        }
        auto& core = *context.core;
        if (!core.poll_guest_controller(2, static_cast<unsigned>(guest.gpr[3]))) {
            guest.gpr[3] = 1167U; // ERROR_DEVICE_NOT_CONNECTED
            return;
        }
        if (core.write_xam_input_state(*context.ram, guest.gpr[4],
                core.guest_controller_input, core.guest_input_packet_number) !=
            memory::MemoryResult::Ok) {
            guest.gpr[3] = 487U; // ERROR_INVALID_ADDRESS
            return;
        }
        guest.gpr[3] = 0U; // ERROR_SUCCESS
    }

    // Explicit subsystem bridges used by the machine scheduler and tests.
    void attach_kernel_runtime(kernel::KernelRuntime& runtime) noexcept {
        kernel_runtime = &runtime;
    }

    // Explicit cooperative guest-thread entry points. The caller decides
    // scheduling boundaries; run() remains a single-context bounded loop.
    [[nodiscard]] std::optional<std::uint32_t> create_guest_thread(
        const cpu::XenonThreadState& initial, std::uint8_t priority = 16) {
        return kernel_runtime ? kernel_runtime->create_guest_thread(initial, priority)
                              : std::nullopt;
    }
    [[nodiscard]] bool schedule_guest_thread() noexcept {
        return kernel_runtime && kernel_runtime->schedule_guest_thread(state);
    }
    [[nodiscard]] bool yield_guest_thread() noexcept {
        return kernel_runtime && kernel_runtime->yield_guest_thread(state);
    }
    [[nodiscard]] bool block_guest_thread() noexcept {
        return kernel_runtime && kernel_runtime->block_guest_thread(state);
    }
    [[nodiscard]] bool unblock_guest_thread(std::uint32_t id) noexcept {
        return kernel_runtime && kernel_runtime->unblock_guest_thread(id);
    }
    [[nodiscard]] bool terminate_guest_thread() noexcept {
        return kernel_runtime && kernel_runtime->terminate_guest_thread(state);
    }

    void bind_gpu_physical_writeback(memory::PhysicalMemory& ram) noexcept {
        gpu.set_physical_writeback(
            +[](void* opaque, std::uint32_t guest_address,
                std::uint32_t value) noexcept {
                auto& physical_ram = *static_cast<memory::PhysicalMemory*>(opaque);
                const auto physical_address =
                    resolve_untranslated_guest_address(guest_address);
                return physical_ram.write_u32_be(physical_address, value) ==
                    memory::MemoryResult::Ok;
            }, &ram);
        gpu.set_physical_writeback_range(
            +[](void* opaque, std::uint32_t guest_address,
                std::span<const std::uint32_t> values) noexcept {
                auto& physical_ram = *static_cast<memory::PhysicalMemory*>(opaque);
                const auto physical_address =
                    resolve_untranslated_guest_address(guest_address);
                return physical_ram.write_u32_be(physical_address, values) ==
                    memory::MemoryResult::Ok;
            }, &ram);
        gpu.set_physical_read(
            +[](void* opaque, std::uint32_t guest_address,
                std::uint32_t& value) noexcept {
                auto& physical_ram = *static_cast<memory::PhysicalMemory*>(opaque);
                const auto physical_address =
                    resolve_untranslated_guest_address(guest_address);
                return physical_ram.read_u32_be(
                    physical_address, value, memory::Access::Read) ==
                    memory::MemoryResult::Ok;
            }, &ram);
        gpu.set_physical_read_range(
            +[](void* opaque, std::uint32_t guest_address,
                std::span<std::uint32_t> values) noexcept {
                auto& physical_ram = *static_cast<memory::PhysicalMemory*>(opaque);
                const auto physical_address =
                    resolve_untranslated_guest_address(guest_address);
                return physical_ram.read_u32_be(
                    physical_address, values, memory::Access::Read) ==
                    memory::MemoryResult::Ok;
            }, &ram);
        gpu.set_interrupt_request(
            +[](void* opaque) noexcept {
                static_cast<XenonCore*>(opaque)->state.request_external_interrupt();
            }, this);
    }

    [[nodiscard]] bool process_gpu_ring_buffer(
        memory::PhysicalMemory& ram) noexcept {
        bind_gpu_physical_writeback(ram);
        const auto read_dword = [this, &ram](std::uint64_t address,
                                             std::uint32_t& value) noexcept {
            const auto physical_address =
                resolve_untranslated_guest_address(address);
            return ram.read_u32_be(
                physical_address, value, memory::Access::Read) ==
                memory::MemoryResult::Ok;
        };
        const auto write_dword = [this, &ram](std::uint64_t address,
                                              std::uint32_t value) noexcept {
            const auto physical_address =
                resolve_untranslated_guest_address(address);
            return ram.write_u32_be(physical_address, value) ==
                memory::MemoryResult::Ok;
        };
        return gpu.process_ring_buffer(read_dword, write_dword);
    }

    [[nodiscard]] bool execute_gpu_command_buffer(
        memory::PhysicalMemory& ram, std::uint64_t guest_address,
        std::size_t dword_count) {
        constexpr std::size_t max_command_dwords = 1U << 20U;
        if (dword_count == 0 || dword_count > max_command_dwords ||
            guest_address > std::numeric_limits<std::uint64_t>::max() - dword_count * 4U)
            return false;
        // Reuse per-machine storage instead of allocating a fresh vector for
        // every guest submission. This bounds repeated allocation churn on
        // low-memory hosts; failed reads never submit a partially filled stream.
        bind_gpu_physical_writeback(ram);
        try {
            gpu_command_scratch.resize(dword_count);
        } catch (...) {
            return false;
        }
        if (!mmu_enabled && !hashed_mmu_enabled) {
            // The untranslated physical path can validate and decode the
            // complete command image in one range read. Besides avoiding one
            // bus validation per DWORD, this ensures a protected later page
            // rejects the submission before any staging element is published.
            const auto physical_address =
                resolve_untranslated_guest_address(guest_address);
            if (ram.read_u32_be(
                    physical_address,
                    std::span<std::uint32_t>(gpu_command_scratch),
                    memory::Access::Read) != memory::MemoryResult::Ok)
                return false;
        } else {
            // Translated guest addresses still use the virtual bus one DWORD
            // at a time; the current bus interface does not expose a bulk
            // translation contract for a whole command-buffer range.
            std::array<std::uint8_t, 4> bytes{};
            for (std::size_t i = 0; i < dword_count; ++i) {
                if (read_guest(ram, guest_address + i * 4U, bytes) !=
                    memory::MemoryResult::Ok)
                    return false;
                gpu_command_scratch[i] =
                    (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                    (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                    (static_cast<std::uint32_t>(bytes[2]) << 8U) |
                    static_cast<std::uint32_t>(bytes[3]);
            }
        }
        // The primary command stream is fetched through the CPU-visible
        // guest MMU above. Xenos DMA operands and indirect-buffer addresses,
        // however, are physical GPU addresses and must not be translated a
        // second time through the Xenon CPU address space.
        const auto read_dword = [&ram](std::uint64_t address,
                                       std::uint32_t& value) noexcept {
            const auto physical_address = resolve_untranslated_guest_address(address);
            return ram.read_u32_be(physical_address, value, memory::Access::Read) ==
                memory::MemoryResult::Ok;
        };
        return gpu.execute_stream(gpu_command_scratch, read_dword);
    }

    [[nodiscard]] bool submit_audio_pcm16(
        const std::vector<std::int16_t>& interleaved_stereo) {
        return audio.submit_pcm16(interleaved_stereo);
    }
    [[nodiscard]] std::size_t pending_audio_frames() const noexcept {
        return audio.frames();
    }
    [[nodiscard]] bool play_audio_pending(std::uint32_t sample_rate = 48000U) noexcept {
        return audio.play_pending(sample_rate);
    }
    audio::AudioEngine audio{};
    memory::AddressSpace address_space{};
    bool mmu_enabled{false};
    // Experimental generic 32-bit PowerPC OEA HTAB path. This is not yet
    // the Xbox 360's custom hypervisor/L2 address-translation mechanism.
    memory::PowerPcHashedPageTable hashed_page_table{};
    bool hashed_mmu_enabled{false};
    bool execution_paused{false};
    // Only sessions that explicitly adopt a guest thread enforce scheduler gating.
    bool guest_scheduler_enabled{false};

    // Unified in-memory checkpoint: CPU architectural context, physical
    // RAM/permissions, software and hashed-MMU translations, Xenos GPU state,
    // and optional guest-kernel scheduler/synchronization state. Audio and
    // host-device backend state remain outside this machine checkpoint.
    struct Snapshot {
        cpu::XenonThreadState cpu;
        memory::PhysicalMemory::Snapshot physical_memory;
        memory::AddressSpace::Snapshot address_space;
        memory::PowerPcHashedPageTable::Snapshot hashed_page_table;
        bool mmu_enabled{false};
        bool hashed_mmu_enabled{false};
        bool execution_paused{false};
        gpu::XenosCommandProcessor::Snapshot gpu;
        std::optional<kernel::KernelRuntime::Snapshot> kernel;
    };

    // Snapshot capture is a machine-wide read transaction: callers must
    // quiesce this XenonCore and serialize access to the supplied RAM against
    // step(), GPU command submission, interrupt callbacks, and RAM mutation.
    // The current single-owner execution contract does not make capture safe
    // while another host thread is executing the machine.
    // Capture into a caller-owned object without exposing a partially
    // populated checkpoint. Allocation failures in any subsystem are reported
    // as false; the destination is replaced only after every component has
    // been captured successfully. As with the value-returning overload, the
    // caller must quiesce the machine and serialize access to RAM.
    [[nodiscard]] bool capture_snapshot(
        Snapshot& destination, const memory::PhysicalMemory& ram) const noexcept {
        try {
            Snapshot staged;
            staged.cpu = state;
            ram.capture_snapshot(staged.physical_memory);
            staged.address_space = address_space.capture_snapshot();
            staged.hashed_page_table = hashed_page_table.capture_snapshot();
            staged.mmu_enabled = mmu_enabled;
            staged.hashed_mmu_enabled = hashed_mmu_enabled;
            staged.execution_paused = execution_paused;
            if (!gpu.capture_snapshot(staged.gpu)) return false;
            if (kernel_runtime)
                staged.kernel = kernel_runtime->capture_snapshot();
            destination = std::move(staged);
            return true;
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] Snapshot capture_snapshot(
        const memory::PhysicalMemory& ram) const {
        Snapshot snapshot{state, ram.capture_snapshot(),
                          address_space.capture_snapshot(),
                          hashed_page_table.capture_snapshot(),
                          mmu_enabled, hashed_mmu_enabled, execution_paused,
                          gpu.capture_snapshot()};
        if (kernel_runtime) snapshot.kernel = kernel_runtime->capture_snapshot();
        return snapshot;
    }

    // Restore is a machine-wide publication transaction. Callers must
    // quiesce execution and serialize access to this XenonCore and RAM for the
    // entire validation/commit sequence; staging prevents malformed input from
    // partially publishing state, but is not a host-thread synchronization
    // primitive.
    // Validate all components against temporary subsystem instances before
    // committing any live state. A malformed snapshot leaves the machine intact.
    [[nodiscard]] bool restore_snapshot(
        const Snapshot& snapshot, memory::PhysicalMemory& ram) {
        memory::PhysicalMemory validated_ram(ram.size());
        if (!validated_ram.restore_snapshot(snapshot.physical_memory))
            return false;
        memory::AddressSpace validated_address_space;
        if (!validated_address_space.restore_snapshot(snapshot.address_space))
            return false;
        memory::PowerPcHashedPageTable validated_hashed_table;
        if (!validated_hashed_table.restore_snapshot(
                snapshot.hashed_page_table, validated_ram))
            return false;
        gpu::XenosCommandProcessor validated_gpu;
        if (!validated_gpu.restore_snapshot(snapshot.gpu))
            return false;
        const auto invalidate_reservation = [](cpu::XenonThreadState& context) noexcept {
            // PhysicalMemory restore advances every reservation generation.
            // A saved effective address alone cannot recreate a valid
            // lwarx/ldarx token, so restored execution must issue a new reserve.
            context.reservation_valid = false;
            context.reservation_address = 0;
            context.reservation_physical_valid = false;
            context.reservation_physical_address = 0;
            context.reservation_page_epoch = 0;
            context.reservation_generation = 0;
        };
        // A checkpoint represents the complete attached machine topology.
        // Accepting a kernel-less checkpoint into a core with a live kernel
        // would leave scheduler/handle state from a different timeline active.
        if (snapshot.kernel.has_value() != (kernel_runtime != nullptr))
            return false;

        kernel::KernelRuntime validated_kernel;
        if (snapshot.kernel) {
            auto staged_kernel_snapshot = *snapshot.kernel;
            for (auto& thread : staged_kernel_snapshot.threads.threads)
                invalidate_reservation(thread.context);
            if (!validated_kernel.restore_snapshot(staged_kernel_snapshot))
                return false;
        }

        // Every component below has already been validated in staging
        // objects. Publish physical bytes/permissions by vector swap so the
        // RAM object address remains stable for host callbacks and no second
        // allocation or validation failure can occur during commit.
        ram.swap_snapshot_state(validated_ram);
        if (snapshot.kernel)
            kernel_runtime->swap_snapshot_state(validated_kernel);
        // The staged GPU snapshot was fully restored and validated above.
        // Exchange only guest-visible state; preserve live host callback wiring.
        gpu.swap_snapshot_state(validated_gpu);
        address_space = std::move(validated_address_space);
        // The HTAB configuration was validated against staged RAM. Its move
        // assignment is noexcept, as is AddressSpace's move assignment.
        hashed_page_table = std::move(validated_hashed_table);
        state = snapshot.cpu;
        // RAM publication invalidated every physical reservation generation;
        // never resurrect a stale CPU reservation from the saved context.
        invalidate_reservation(state);
        // GPU snapshot publication deliberately suppresses host callbacks.
        // Reconcile the restored device line only after installing the saved
        // CPU context, so no IRQ can mutate a partially restored machine.
        if (snapshot.gpu.interrupt_enabled && snapshot.gpu.interrupt_pending)
            state.request_external_interrupt();
        mmu_enabled = snapshot.mmu_enabled;
        hashed_mmu_enabled = snapshot.hashed_mmu_enabled;
        execution_paused = snapshot.execution_paused;
        return true;
    }

    void pause() noexcept { execution_paused = true; }
    void resume() noexcept { execution_paused = false; }
    [[nodiscard]] bool is_paused() const noexcept { return execution_paused; }

    [[nodiscard]] memory::MemoryResult configure_hashed_mmu(
        std::uint32_t sdr1, memory::PhysicalMemory& ram) noexcept {
        const auto result = hashed_page_table.configure_from_sdr1(sdr1, ram);
        hashed_mmu_enabled = result == memory::MemoryResult::Ok;
        return result;
    }

    [[nodiscard]] memory::MemoryResult map_guest_page(std::uint64_t virtual_address,
        std::uint64_t physical_address, std::uint8_t permissions) noexcept {
        const auto result = address_space.map_page(virtual_address, physical_address, permissions);
        if (result == memory::MemoryResult::Ok) mmu_enabled = true;
        return result;
    }

    struct InterpreterBusContext {
        XenonCore* core{};
        memory::PhysicalMemory* ram{};
    };

    [[nodiscard]] static std::uint64_t resolve_untranslated_guest_address(
        std::uint64_t guest_address) noexcept {
        if (guest_address <= 0xFFFFFFFFULL) {
            const auto alias = memory::xenon_physical_alias_address(
                static_cast<std::uint32_t>(guest_address));
            if (alias) return *alias;
        }
        return guest_address;
    }

    // Shared dispatch policy for CPU callbacks and host-facing guest-memory
    // helpers. Physical aliases precede the experimental OEA MMU paths.
    enum class GuestAddressRoute : std::uint8_t {
        DirectRam, PhysicalAlias, VirtualMmu
    };

    [[nodiscard]] static constexpr GuestAddressRoute classify_guest_address_route(
        std::uint64_t guest_address, bool software_mmu_enabled) noexcept {
        if (guest_address <= 0xFFFFFFFFULL &&
            memory::xenon_physical_alias_address(
                static_cast<std::uint32_t>(guest_address)).has_value())
            return GuestAddressRoute::PhysicalAlias;
        return software_mmu_enabled ? GuestAddressRoute::VirtualMmu
                                    : GuestAddressRoute::DirectRam;
    }

    // Physical aliases are separate windows over the same 512 MiB backing
    // store. A transfer crossing a window boundary must wrap to offset zero
    // rather than incorrectly continuing past the end of physical RAM.
    [[nodiscard]] static constexpr std::size_t physical_alias_chunk_size(
        std::uint32_t guest_address, std::size_t remaining) noexcept {
        const auto alias = memory::xenon_physical_alias_address(guest_address);
        if (!alias || remaining == 0U) return 0U;
        return (std::min)(remaining,
            static_cast<std::size_t>(memory::XenonAddressLayout::physical_alias_window_size - *alias));
    }

    [[nodiscard]] static memory::MemoryResult read_physical_alias(
        memory::PhysicalMemory& ram, std::uint64_t guest_address,
        std::span<std::uint8_t> output, memory::Access access) noexcept {
        if (guest_address > 0xFFFFFFFFULL ||
            output.size() > 0x100000000ULL - guest_address)
            return memory::MemoryResult::OutOfRange;
        std::size_t offset = 0U;
        while (offset < output.size()) {
            if (guest_address > 0xFFFFFFFFULL)
                return memory::MemoryResult::OutOfRange;
            const auto alias = memory::xenon_physical_alias_address(
                static_cast<std::uint32_t>(guest_address));
            if (!alias) return memory::MemoryResult::Unmapped;
            const auto chunk = physical_alias_chunk_size(
                static_cast<std::uint32_t>(guest_address), output.size() - offset);
            const auto result = ram.read(*alias, output.subspan(offset, chunk), access);
            if (result != memory::MemoryResult::Ok) return result;
            offset += chunk;
            guest_address += chunk;
        }
        return memory::MemoryResult::Ok;
    }

    [[nodiscard]] static memory::MemoryResult write_physical_alias(
        memory::PhysicalMemory& ram, std::uint64_t guest_address,
        std::span<const std::uint8_t> input) noexcept {
        if (guest_address > 0xFFFFFFFFULL ||
            input.size() > 0x100000000ULL - guest_address)
            return memory::MemoryResult::OutOfRange;
        std::size_t offset = 0U;
        while (offset < input.size()) {
            if (guest_address > 0xFFFFFFFFULL)
                return memory::MemoryResult::OutOfRange;
            const auto alias = memory::xenon_physical_alias_address(
                static_cast<std::uint32_t>(guest_address));
            if (!alias) return memory::MemoryResult::Unmapped;
            const auto chunk = physical_alias_chunk_size(
                static_cast<std::uint32_t>(guest_address), input.size() - offset);
            const auto result = ram.write(*alias, input.subspan(offset, chunk));
            if (result != memory::MemoryResult::Ok) return result;
            offset += chunk;
            guest_address += chunk;
        }
        return memory::MemoryResult::Ok;
    }

    [[nodiscard]] static bool xenos_mmio_range_contains(
        std::uint64_t guest_address, std::size_t length) noexcept {
        if (guest_address > 0xFFFFFFFFULL || length == 0U ||
            guest_address < gpu::XenosCommandProcessor::mmio_base)
            return false;
        const auto offset = guest_address -
            gpu::XenosCommandProcessor::mmio_base;
        return offset < gpu::XenosCommandProcessor::mmio_size &&
            length <= gpu::XenosCommandProcessor::mmio_size -
                static_cast<std::size_t>(offset);
    }

    [[nodiscard]] static bool xenos_mmio_access(
        XenonCore& core, std::uint64_t guest_address,
        std::span<std::uint8_t> output) noexcept {
        if (!xenos_mmio_range_contains(guest_address, output.size()))
            return false;
        std::size_t offset = 0;
        while (offset < output.size()) {
            const auto address = static_cast<std::uint32_t>(guest_address + offset);
            const auto chunk = (std::min)(output.size() - offset,
                4U - static_cast<std::size_t>(address & 3U));
            if (!core.gpu.read_mmio(address, output.subspan(offset, chunk)))
                return false;
            offset += chunk;
        }
        return true;
    }

    [[nodiscard]] static bool xenos_mmio_write(
        XenonCore& core, std::uint64_t guest_address,
        std::span<const std::uint8_t> input) noexcept {
        if (guest_address > 0xFFFFFFFFULL || input.empty() ||
            guest_address < gpu::XenosCommandProcessor::mmio_base ||
            guest_address - gpu::XenosCommandProcessor::mmio_base >=
                gpu::XenosCommandProcessor::mmio_size ||
            input.size() > gpu::XenosCommandProcessor::mmio_size -
                static_cast<std::size_t>(guest_address -
                    gpu::XenosCommandProcessor::mmio_base))
            return false;
        std::size_t offset = 0;
        while (offset < input.size()) {
            const auto address = static_cast<std::uint32_t>(guest_address + offset);
            const auto chunk = (std::min)(input.size() - offset,
                4U - static_cast<std::size_t>(address & 3U));
            if (!core.gpu.write_mmio(address, input.subspan(offset, chunk)))
                return false;
            offset += chunk;
        }
        return true;
    }

    [[nodiscard]] static bool interpreter_read(
        void* opaque, std::uint64_t guest_address,
        std::span<std::uint8_t> output) noexcept {
        auto& context = *static_cast<InterpreterBusContext*>(opaque);
        auto& core = *context.core;
        auto& ram = *context.ram;
        ++core.performance_counters.guest_data_reads;
        if (xenos_mmio_access(core, guest_address, output)) return true;
        const auto route = classify_guest_address_route(
            guest_address, core.mmu_enabled || core.hashed_mmu_enabled);
        if (route == GuestAddressRoute::PhysicalAlias)
            return read_physical_alias(ram, guest_address, output, memory::Access::Read) ==
                memory::MemoryResult::Ok;
        if (route == GuestAddressRoute::DirectRam)
            return ram.read(guest_address, output, memory::Access::Read) ==
                memory::MemoryResult::Ok;
        ++core.performance_counters.mmu_translation_requests;
        cpu::AddressSpaceMemoryBus bus{&core.address_space, &ram, &core.state,
            core.hashed_mmu_enabled ? &core.hashed_page_table : nullptr};
        const auto callbacks = bus.callbacks();
        return callbacks.read(callbacks.context, guest_address, output);
    }

    [[nodiscard]] static bool interpreter_write(
        void* opaque, std::uint64_t guest_address,
        std::span<const std::uint8_t> input) noexcept {
        auto& context = *static_cast<InterpreterBusContext*>(opaque);
        auto& core = *context.core;
        auto& ram = *context.ram;
        ++core.performance_counters.guest_data_writes;
        if (xenos_mmio_write(core, guest_address, input)) {
            constexpr std::uint64_t write_pointer_address =
                static_cast<std::uint64_t>(gpu::XenosCommandProcessor::mmio_base) +
                static_cast<std::uint64_t>(
                    gpu::XenosCommandProcessor::cp_rb_wptr_index) * 4U;
            if (guest_address == write_pointer_address && input.size() == 4U)
                return core.process_gpu_ring_buffer(ram);
            return true;
        }
        const auto route = classify_guest_address_route(
            guest_address, core.mmu_enabled || core.hashed_mmu_enabled);
        if (route == GuestAddressRoute::PhysicalAlias)
            return write_physical_alias(ram, guest_address, input) == memory::MemoryResult::Ok;
        if (route == GuestAddressRoute::DirectRam)
            return ram.write(guest_address, input) == memory::MemoryResult::Ok;
        ++core.performance_counters.mmu_translation_requests;
        cpu::AddressSpaceMemoryBus bus{&core.address_space, &ram, &core.state,
            core.hashed_mmu_enabled ? &core.hashed_page_table : nullptr};
        const auto callbacks = bus.callbacks();
        return callbacks.write(callbacks.context, guest_address, input);
    }

    [[nodiscard]] static bool interpreter_reservation_generation(
        void* opaque, std::uint64_t guest_address, std::uint64_t& physical,
        std::uint64_t& page_epoch, std::uint16_t& generation) noexcept {
        auto& context = *static_cast<InterpreterBusContext*>(opaque);
        auto& core = *context.core;
        auto& ram = *context.ram;
        if (xenos_mmio_range_contains(guest_address, 1U))
            return false;
        const auto route = classify_guest_address_route(
            guest_address, core.mmu_enabled || core.hashed_mmu_enabled);
        if (route == GuestAddressRoute::PhysicalAlias) {
            physical = resolve_untranslated_guest_address(guest_address);
        } else if (route == GuestAddressRoute::DirectRam) {
            physical = guest_address;
        } else {
            ++core.performance_counters.mmu_translation_requests;
            cpu::AddressSpaceMemoryBus translated_bus{&core.address_space, &ram,
                &core.state, core.hashed_mmu_enabled ? &core.hashed_page_table : nullptr};
            const auto translated = translated_bus.translate(
                guest_address, 1U, memory::Access::Read);
            if (translated.result != memory::MemoryResult::Ok) return false;
            physical = translated.physical_address;
        }
        const auto token = ram.reservation_generation(physical);
        if (!token) return false;
        page_epoch = token->page_epoch;
        generation = token->granule_generation;
        return true;
    }

    [[nodiscard]] static bool interpreter_fetch(
        void* opaque, std::uint64_t guest_address,
        std::span<std::uint8_t> output) noexcept {
        auto& context = *static_cast<InterpreterBusContext*>(opaque);
        auto& core = *context.core;
        auto& ram = *context.ram;
        ++core.performance_counters.guest_instruction_fetches;
        if (xenos_mmio_access(core, guest_address, output)) return true;
        const auto route = classify_guest_address_route(
            guest_address, core.mmu_enabled || core.hashed_mmu_enabled);
        if (route == GuestAddressRoute::PhysicalAlias)
            return read_physical_alias(ram, guest_address, output, memory::Access::Execute) ==
                memory::MemoryResult::Ok;
        if (route == GuestAddressRoute::DirectRam)
            return ram.read(guest_address, output, memory::Access::Execute) ==
                memory::MemoryResult::Ok;
        ++core.performance_counters.mmu_translation_requests;
        cpu::AddressSpaceMemoryBus bus{&core.address_space, &ram, &core.state,
            core.hashed_mmu_enabled ? &core.hashed_page_table : nullptr};
        const auto callbacks = bus.callbacks();
        return callbacks.fetch(callbacks.context, guest_address, output);
    }

    // Install all PE section mappings emitted by the validated XEX loader.
    // This enables the software guest MMU before the first guest instruction.
    [[nodiscard]] memory::MemoryResult map_validated_xex(
        const xex::ValidatedXexImage& image) noexcept {
        const auto mappings = image.page_mappings();
        if (mappings.empty()) return memory::MemoryResult::Unmapped;
        const auto result = address_space.map_pages(mappings);
        if (result == memory::MemoryResult::Ok) mmu_enabled = true;
        return result;
    }

    // Only the loader-minted validation token can start execution.
    // Explicit guest data accessors share the same translator as instruction fetch.
    [[nodiscard]] memory::MemoryResult read_guest(
        memory::PhysicalMemory& ram, std::uint64_t guest_address,
        std::span<std::uint8_t> output) const noexcept {
        const auto route = classify_guest_address_route(
            guest_address, mmu_enabled || hashed_mmu_enabled);
        if (route == GuestAddressRoute::PhysicalAlias)
            return read_physical_alias(ram, guest_address, output, memory::Access::Read);
        if (hashed_mmu_enabled) {
            auto& self = *const_cast<XenonCore*>(this);
            cpu::AddressSpaceMemoryBus bus{&self.address_space, &ram, &self.state,
                                            &self.hashed_page_table};
            const auto translated = bus.translate(
                guest_address, output.size(), memory::Access::Read);
            if (translated.result != memory::MemoryResult::Ok) return translated.result;
            return ram.read(translated.physical_address, output, memory::Access::Read);
        }
        std::uint64_t physical_address = resolve_untranslated_guest_address(guest_address);
        if (mmu_enabled) {
            const auto translated = address_space.translate_range(
                guest_address, output.size(), memory::Access::Read, ram);
            if (translated.result != memory::MemoryResult::Ok) return translated.result;
            physical_address = translated.physical_address;
        }
        return ram.read(physical_address, output, memory::Access::Read);
    }

    [[nodiscard]] memory::MemoryResult write_guest(
        memory::PhysicalMemory& ram, std::uint64_t guest_address,
        std::span<const std::uint8_t> input) const noexcept {
        const auto route = classify_guest_address_route(
            guest_address, mmu_enabled || hashed_mmu_enabled);
        if (route == GuestAddressRoute::PhysicalAlias)
            return write_physical_alias(ram, guest_address, input);
        if (hashed_mmu_enabled) {
            auto& self = *const_cast<XenonCore*>(this);
            cpu::AddressSpaceMemoryBus bus{&self.address_space, &ram, &self.state,
                                            &self.hashed_page_table};
            const auto translated = bus.translate(
                guest_address, input.size(), memory::Access::Write);
            if (translated.result != memory::MemoryResult::Ok) return translated.result;
            return ram.write(translated.physical_address, input);
        }
        std::uint64_t physical_address = resolve_untranslated_guest_address(guest_address);
        if (mmu_enabled) {
            const auto translated = address_space.translate_range(
                guest_address, input.size(), memory::Access::Write, ram);
            if (translated.result != memory::MemoryResult::Ok) return translated.result;
            physical_address = translated.physical_address;
        }
        return ram.write(physical_address, input);
    }

    [[nodiscard]] LaunchResult start_xex(
        const xex::ValidatedXexImage& image, memory::PhysicalMemory& ram) noexcept {
        std::uint32_t first_instruction = 0;
        std::uint64_t fetch_address = image.entry_point();
        const std::uint64_t guest_entry =
            (mmu_enabled || hashed_mmu_enabled)
                ? image.guest_entry_point() : image.entry_point();
        if (hashed_mmu_enabled) {
            cpu::AddressSpaceMemoryBus bus{&address_space, &ram, &state,
                                            &hashed_page_table};
            const auto translated = bus.translate(
                guest_entry, 4, memory::Access::Execute);
            if (translated.result != memory::MemoryResult::Ok)
                return LaunchResult::EntryPointNotExecutable;
            fetch_address = translated.physical_address;
        } else if (mmu_enabled) {
            const auto translated = address_space.translate(
                guest_entry, memory::Access::Execute, ram);
            if (translated.result != memory::MemoryResult::Ok)
                return LaunchResult::EntryPointNotExecutable;
            fetch_address = translated.physical_address;
        }
        if (ram.fetch_u32(fetch_address, first_instruction) != memory::MemoryResult::Ok)
            return LaunchResult::EntryPointNotExecutable;
        const auto configured_segments = state.segment_registers;
        state.reset(guest_entry);
        if (hashed_mmu_enabled) state.segment_registers = configured_segments;
        return LaunchResult::Started;
    }

    // Execution ownership contract: step() is the serialized machine-thread
    // entry point. WAIT_REG_MEM polling and CP ring-buffer processing happen
    // inline on this call path; GPU callbacks therefore share the same RAM
    // owner and do not imply a concurrent GPU worker. Frontends must not call
    // step(), execute_gpu_command_buffer(), or RAM mutation APIs concurrently
    // for the same XenonCore/PhysicalMemory pair until an explicit scheduler
    // and memory synchronization layer is introduced.
    [[nodiscard]] RunResult step(memory::PhysicalMemory& ram) noexcept {
        ++performance_counters.step_calls;
        if (execution_paused) return RunResult::Paused;
        // A guest WAIT_REG_MEM must be polled while the CPU continues running:
        // the condition may be changed by ordinary guest stores, not only by
        // another CP_RB_WPTR write. Never block the host execution thread.
        if (gpu.wait_pending() && !process_gpu_ring_buffer(ram)) {
            last_stop_reason = RunResult::DataMemoryFault;
            return RunResult::DataMemoryFault;
        }
        last_instruction_pc = state.pc;
        last_instruction_word = 0;
        last_fault_address = 0;
        last_stop_reason = RunResult::Executed;
        // Interim timing model: one DEC tick per interpreted instruction.
        // Replace with core-cycle accounting when instruction latency is modeled.
        state.advance_decrementer(1U);
        state.advance_timebase(1U);
        // Sample pending IRQs at instruction boundaries; masked requests stay latched.
        if (state.take_external_interrupt()) return RunResult::ExceptionTaken;
        if (state.take_decrementer_interrupt()) return RunResult::ExceptionTaken;
        // APCs are delivered only for threads currently inside an alertable
        // wait; the runtime saves the wait continuation and restores it when
        // the APC routine returns through the sentinel.
        if (kernel_runtime && guest_scheduler_enabled &&
            kernel_runtime->complete_guest_apc(state))
            return RunResult::Executed;
        if (kernel_runtime && guest_scheduler_enabled &&
            kernel_runtime->dispatch_pending_guest_apc(state))
            return RunResult::Executed;
        if ((state.pc & 0x3U) != 0) {
            state.raise_exception(0x600U, state.pc);
            return RunResult::ExceptionTaken;
        }
        InterpreterBusContext bus_context{this, &ram};
        const cpu::MemoryAccess bus{&bus_context, &XenonCore::interpreter_read,
                                    &XenonCore::interpreter_write,
                                    &XenonCore::interpreter_fetch,
                                    &XenonCore::interpreter_reservation_generation};
        std::uint32_t instruction = 0;
        const auto fetched = cpu::fetch_virtual_instruction(state.pc, bus, instruction);
        if (fetched != cpu::StepResult::Executed) {
            last_fault_address = state.pc;
            state.raise_exception(0x400U, state.pc);
            last_stop_reason = RunResult::ExceptionTaken;
            return RunResult::ExceptionTaken;
        }
        last_instruction_word = instruction;
        if (instruction == 0x44000042U) { // sc 2: XEX kernel import thunk
            const auto call_pc = state.pc;
            if (kernel_runtime && kernel_runtime->dispatch_import_thunk(state.pc, state)) {
                // A thread service may block or terminate the current guest.
                // Never continue executing the outgoing context when the
                // scheduler has no runnable thread; run() will retry dispatch
                // on the next batch so a later signal can wake a blocked one.
                if (guest_scheduler_enabled &&
                    !kernel_runtime->thread_scheduler().current_id())
                    return RunResult::Paused;
                if (state.pc == call_pc) state.pc += 4U;
                return RunResult::Executed;
            }
            state.raise_exception(0xC00U);
            return RunResult::ExceptionTaken;
        }
        if (instruction == 0x44000002U) { // sc 0: explicit development service
            if (kernel_runtime && kernel_runtime->dispatch(state)) {
                state.pc += 4U;
                return RunResult::Executed;
            }
            state.raise_exception(0xC00U);
            return RunResult::ExceptionTaken;
        }
        std::uint64_t fault_address = 0;
        const auto result = cpu::execute(state, instruction, {},
                                         &fault_address, &bus);
        switch (result) {
        case cpu::StepResult::Executed: return RunResult::Executed;
        case cpu::StepResult::UnsupportedInstruction:
            last_stop_reason = RunResult::ExceptionTaken;
            state.raise_exception(0x700U);
            return RunResult::ExceptionTaken;
        case cpu::StepResult::MemoryFault:
            last_fault_address = fault_address;
            last_stop_reason = RunResult::ExceptionTaken;
            state.raise_exception(0x300U, fault_address);
            return RunResult::ExceptionTaken;
        case cpu::StepResult::AlignmentFault:
            last_fault_address = fault_address;
            last_stop_reason = RunResult::ExceptionTaken;
            state.raise_exception(0x600U, fault_address);
            return RunResult::ExceptionTaken;
        case cpu::StepResult::ProgramException:
            last_stop_reason = RunResult::ExceptionTaken;
            state.raise_exception(0x700U);
            return RunResult::ExceptionTaken;
        case cpu::StepResult::FloatingPointUnavailable:
            last_stop_reason = RunResult::ExceptionTaken;
            state.raise_exception(0x800U);
            return RunResult::ExceptionTaken;
        case cpu::StepResult::InterruptDelivered:
            // The interpreter's single-step API can report an already-delivered
            // asynchronous interrupt; the core must not reinterpret it as an
            // unsupported opcode.
            return RunResult::ExceptionTaken;
        }
        return RunResult::UnsupportedInstruction;
    }
    struct RunBatchResult {
        std::size_t instructions_executed{0};
        RunResult stop_reason{RunResult::Executed};
        bool instruction_limit_reached{false};
        std::uint64_t guest_pc{0};
        std::uint64_t instruction_pc{0};
        std::uint64_t fault_address{0};
        std::uint32_t instruction_word{0};
        std::uint32_t exception_vector{0};
        // Set by GameSession when a guest-submitted Xenos ring packet cannot be consumed.
        bool gpu_command_fault{false};
    };

    // Bounded guest execution loop. It stops immediately on a fault or
    // unsupported instruction and never spins without an instruction budget.
    [[nodiscard]] RunBatchResult run(
        memory::PhysicalMemory& ram, std::size_t instruction_budget) noexcept {
        RunBatchResult batch{};
        if (execution_paused) {
            batch.stop_reason = RunResult::Paused;
            return batch;
        }
        // If a guest thread blocked or exited after the previous batch,
        // resume only by selecting a genuinely runnable guest context.
        if (kernel_runtime && guest_scheduler_enabled &&
            !kernel_runtime->thread_scheduler().current_id() &&
            !kernel_runtime->schedule_guest_thread(state)) {
            batch.stop_reason = RunResult::Paused;
            return batch;
        }
        if (instruction_budget == 0) {
            batch.instruction_limit_reached = true;
            return batch;
        }
        while (batch.instructions_executed < instruction_budget) {
            const RunResult result = step(ram);
            if (result != RunResult::Executed) {
                batch.stop_reason = result;
                last_stop_reason = result;
                break;
            }
            ++batch.instructions_executed;
        }
        if (batch.instructions_executed == instruction_budget &&
            batch.stop_reason == RunResult::Executed)
            batch.instruction_limit_reached = true;
        batch.guest_pc = state.pc;
        batch.instruction_pc = last_instruction_pc;
        batch.fault_address = last_fault_address;
        batch.instruction_word = last_instruction_word;
        batch.exception_vector = state.exception_pending ? state.exception_vector : 0U;
        return batch;
    }

};

} // namespace onix360::machine
