#pragma once

#include "onix360/kernel/kernel_synchronization.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/memory/physical_memory.hpp"
#include <array>
#include <cstdint>
#include <map>

namespace onix360::kernel {

// Maps guest Xbox 360 dispatcher objects to deterministic host-side objects.
// Guest structures are always accessed through the guest address space and
// encoded big-endian; no host pointer is ever stored in guest memory.
class GuestKernelObjectRegistry {
public:
    enum class ObjectKind : std::uint8_t { Event, Semaphore };

    [[nodiscard]] bool initialize_event(std::uint32_t guest_address,
        std::uint32_t event_type, bool initially_signaled,
        KernelSynchronization& sync, const memory::AddressSpace& space,
        memory::PhysicalMemory& ram) {
        if ((guest_address & 3U) != 0 || event_type > 1U ||
            objects_.contains(guest_address) ||
            !guest_range(guest_address, 0x10, memory::Access::Write, space, ram))
            return false;
        const auto id = sync.create_event(event_type == 0U, initially_signaled);
        if (!id) return false;
        std::array<std::uint8_t, 0x10> bytes{};
        put_be32(bytes, 0, event_type);
        put_be32(bytes, 4, initially_signaled ? 1U : 0U);
        if (!write_guest(guest_address, bytes, space, ram)) {
            (void)sync.close_event(*id);
            return false;
        }
        objects_.emplace(guest_address, Object{*id, ObjectKind::Event});
        return true;
    }

    [[nodiscard]] bool initialize_semaphore(std::uint32_t guest_address,
        std::uint32_t initial_count, std::uint32_t limit,
        KernelSynchronization& sync, const memory::AddressSpace& space,
        memory::PhysicalMemory& ram) {
        if ((guest_address & 3U) != 0 || limit == 0 || initial_count > limit ||
            objects_.contains(guest_address) ||
            !guest_range(guest_address, 0x14, memory::Access::Write, space, ram))
            return false;
        const auto id = sync.create_semaphore(initial_count, limit);
        if (!id) return false;
        std::array<std::uint8_t, 0x14> bytes{};
        put_be32(bytes, 0, 2U); // dispatcher semaphore type
        put_be32(bytes, 4, initial_count);
        put_be32(bytes, 0x10, limit);
        if (!write_guest(guest_address, bytes, space, ram)) {
            (void)sync.close_semaphore(*id);
            return false;
        }
        objects_.emplace(guest_address, Object{*id, ObjectKind::Semaphore});
        return true;
    }

    [[nodiscard]] bool set_event(std::uint32_t guest_address,
        KernelSynchronization& sync, const memory::AddressSpace& space,
        memory::PhysicalMemory& ram) {
        const auto object = find(guest_address, ObjectKind::Event, space, ram);
        if (!object) return false;
        (void)sync.set_event(object->id);
        const auto state = sync.event_signaled(object->id);
        return state && write_u32(guest_address + 4U, *state ? 1U : 0U, space, ram);
    }

    [[nodiscard]] bool reset_event(std::uint32_t guest_address,
        KernelSynchronization& sync, const memory::AddressSpace& space,
        memory::PhysicalMemory& ram) {
        const auto object = find(guest_address, ObjectKind::Event, space, ram);
        if (!object || !sync.reset_event(object->id)) return false;
        return write_u32(guest_address + 4U, 0U, space, ram);
    }

    [[nodiscard]] bool release_semaphore(std::uint32_t guest_address,
        std::uint32_t increment, KernelSynchronization& sync,
        const memory::AddressSpace& space, memory::PhysicalMemory& ram) {
        const auto object = find(guest_address, ObjectKind::Semaphore, space, ram);
        if (!object || increment == 0) return false;
        const auto released = sync.release_semaphore(object->id, increment);
        if (!released) return false;
        const auto count = sync.semaphore_count(object->id);
        return count && write_u32(guest_address + 4U, *count, space, ram);
    }

    [[nodiscard]] bool contains(std::uint32_t guest_address) const noexcept {
        return objects_.contains(guest_address);
    }
    [[nodiscard]] std::size_t size() const noexcept { return objects_.size(); }

private:
    struct Object { std::uint32_t id{}; ObjectKind kind{}; };

    [[nodiscard]] const Object* find(std::uint32_t address, ObjectKind kind,
        const memory::AddressSpace& space, const memory::PhysicalMemory& ram) const {
        const auto it = objects_.find(address);
        if (it == objects_.end() || it->second.kind != kind ||
            !guest_range(address, kind == ObjectKind::Event ? 0x10U : 0x14U,
                         memory::Access::Read, space, ram) ||
            !guest_range(address, kind == ObjectKind::Event ? 0x10U : 0x14U,
                         memory::Access::Write, space, ram))
            return nullptr;
        return &it->second;
    }

    [[nodiscard]] static bool guest_range(std::uint32_t address, std::size_t size,
        memory::Access access, const memory::AddressSpace& space,
        const memory::PhysicalMemory& ram) noexcept {
        return space.translate_range(address, size, access, ram).result ==
            memory::MemoryResult::Ok;
    }

    [[nodiscard]] static bool write_guest(std::uint32_t address,
        std::span<const std::uint8_t> bytes, const memory::AddressSpace& space,
        memory::PhysicalMemory& ram) noexcept {
        const auto translated = space.translate_range(address, bytes.size(),
            memory::Access::Write, ram);
        return translated.result == memory::MemoryResult::Ok &&
            ram.write(translated.physical_address, bytes) == memory::MemoryResult::Ok;
    }

    [[nodiscard]] static bool write_u32(std::uint32_t address, std::uint32_t value,
        const memory::AddressSpace& space, memory::PhysicalMemory& ram) noexcept {
        const std::array<std::uint8_t, 4> bytes{
            static_cast<std::uint8_t>(value >> 24U),
            static_cast<std::uint8_t>(value >> 16U),
            static_cast<std::uint8_t>(value >> 8U),
            static_cast<std::uint8_t>(value)};
        return write_guest(address, bytes, space, ram);
    }

    static void put_be32(std::span<std::uint8_t> bytes, std::size_t offset,
        std::uint32_t value) noexcept {
        bytes[offset] = static_cast<std::uint8_t>(value >> 24U);
        bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 16U);
        bytes[offset + 2U] = static_cast<std::uint8_t>(value >> 8U);
        bytes[offset + 3U] = static_cast<std::uint8_t>(value);
    }

    std::map<std::uint32_t, Object> objects_;
};

} // namespace onix360::kernel
