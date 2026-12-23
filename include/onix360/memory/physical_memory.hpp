#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace onix360::memory {

enum class Access : std::uint8_t { Read = 1, Write = 2, Execute = 4 };

enum class MemoryResult : std::uint8_t {
    Ok,
    Unmapped,
    PermissionDenied,
    OutOfRange,
    AlignmentFault,
};

struct Fault {
    std::uint64_t address{};
    Access access{Access::Read};
    MemoryResult reason{MemoryResult::Ok};
};

class PhysicalMemory {
public:
    static constexpr std::size_t page_size = 4096;
    static constexpr std::size_t reservation_granule_size = 32;

    // Captures guest-visible physical bytes and per-page access permissions.
    // Host pointers and allocator internals are deliberately excluded.
    struct Snapshot {
        std::vector<std::uint8_t> bytes;
        std::vector<std::uint8_t> page_permissions;
    };

    // Reuse caller-owned snapshot capacity when capturing repeatedly (for
    // example, rotating save-state slots) to avoid allocator churn.
    void capture_snapshot(Snapshot& snapshot) const {
        snapshot.bytes.assign(bytes_.begin(), bytes_.end());
        snapshot.page_permissions.assign(page_permissions_.begin(),
                                         page_permissions_.end());
    }

    [[nodiscard]] Snapshot capture_snapshot() const {
        Snapshot snapshot;
        capture_snapshot(snapshot);
        return snapshot;
    }

    // Restore only into a memory object with the same physical size and page
    // layout. Validate completely before changing live memory.
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (snapshot.bytes.size() != bytes_.size() ||
            snapshot.page_permissions.size() != page_permissions_.size())
            return false;
        for (const auto permissions : snapshot.page_permissions)
            if ((permissions & 0xF8U) != 0U) return false;
        std::copy(snapshot.bytes.begin(), snapshot.bytes.end(), bytes_.begin());
        std::copy(snapshot.page_permissions.begin(), snapshot.page_permissions.end(),
                  page_permissions_.begin());
        ++write_generation_;
        invalidate_all_reservation_generations();
        return true;
    }

    // Publish a fully validated memory image without allocation. The
    // PhysicalMemory object address stays stable, so GPU and guest bus host
    // callbacks bound to this object remain valid across restore.
    void swap_snapshot_state(PhysicalMemory& other) noexcept {
        bytes_.swap(other.bytes_);
        page_permissions_.swap(other.page_permissions_);
        // The generation belongs to this live RAM object, not to the staged
        // backing image. Keep it monotonic for observers bound to this object.
        ++write_generation_;
        invalidate_all_reservation_generations();
    }

    explicit PhysicalMemory(std::size_t size_bytes)
        : bytes_(size_bytes, 0), page_permissions_(
              size_bytes / page_size + (size_bytes % page_size != 0U ? 1U : 0U),
              static_cast<std::uint8_t>(Access::Read) |
              static_cast<std::uint8_t>(Access::Write) |
              static_cast<std::uint8_t>(Access::Execute)),
          reservation_granule_generations_(
              size_bytes / reservation_granule_size +
              (size_bytes % reservation_granule_size != 0U ? 1U : 0U), 0U) {}

    [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }

    // Changes for successful writes through write(), write_backing(), and
    // snapshot restore. This is diagnostic only: callers must still account
    // for any future mutation path before using it for cache invalidation.
    [[nodiscard]] std::uint64_t write_generation() const noexcept {
        return write_generation_;
    }

    // Generation token for the physical 32-byte granule containing address.
    // Every successful write path advances all granules it touches.
    [[nodiscard]] std::optional<std::uint64_t> reservation_generation(
        std::uint64_t address) const noexcept {
        if (address >= bytes_.size()) return std::nullopt;
        return reservation_granule_generations_[
            static_cast<std::size_t>(address) / reservation_granule_size];
    }

    // Expose backing storage for inspection only. All mutations must pass
    // through write() or an explicitly privileged, tracked operation.
    [[nodiscard]] std::span<const std::uint8_t> raw_bytes() const noexcept { return bytes_; }

    [[nodiscard]] MemoryResult set_page_permissions(
        std::uint64_t address, std::size_t length, std::uint8_t permissions) noexcept {
        if (length == 0 || address >= bytes_.size() ||
            length > bytes_.size() - static_cast<std::size_t>(address))
            return MemoryResult::OutOfRange;
        const std::size_t first = static_cast<std::size_t>(address) / page_size;
        const std::size_t last = (static_cast<std::size_t>(address) + length - 1U) / page_size;
        for (std::size_t page = first; page <= last; ++page)
            page_permissions_[page] = permissions & 0x7U;
        return MemoryResult::Ok;
    }

    [[nodiscard]] std::optional<std::uint8_t> page_permissions(
        std::uint64_t address) const noexcept {
        if (address >= bytes_.size()) return std::nullopt;
        return page_permissions_[static_cast<std::size_t>(address) / page_size];
    }

    [[nodiscard]] MemoryResult check_access(
        std::uint64_t address, std::size_t length, Access access) const noexcept {
        return validate(address, length, access);
    }

    [[nodiscard]] MemoryResult read(
        std::uint64_t address, std::span<std::uint8_t> output,
        Access access = Access::Read) const noexcept {
        const auto check = validate(address, output.size(), access);
        if (check != MemoryResult::Ok) return check;
        if (output.empty()) return MemoryResult::Ok;
        std::copy_n(bytes_.begin() + static_cast<std::size_t>(address),
                    output.size(), output.begin());
        return MemoryResult::Ok;
    }

    // Read a contiguous guest DWORD range in big-endian order after
    // validating the complete physical range and all page permissions.
    [[nodiscard]] MemoryResult read_u32_be(
        std::uint64_t address, std::span<std::uint32_t> output,
        Access access = Access::Read) const noexcept {
        if (output.empty()) return MemoryResult::Ok;
        if (output.size() > std::numeric_limits<std::size_t>::max() / 4U)
            return MemoryResult::OutOfRange;
        const auto byte_count = output.size() * 4U;
        const auto check = validate(address, byte_count, access);
        if (check != MemoryResult::Ok) return check;
        const auto* source = bytes_.data() + static_cast<std::size_t>(address);
        for (std::size_t i = 0U; i < output.size(); ++i) {
            const auto offset = i * 4U;
            output[i] = (static_cast<std::uint32_t>(source[offset]) << 24U) |
                        (static_cast<std::uint32_t>(source[offset + 1U]) << 16U) |
                        (static_cast<std::uint32_t>(source[offset + 2U]) << 8U) |
                        static_cast<std::uint32_t>(source[offset + 3U]);
        }
        return MemoryResult::Ok;
    }

    [[nodiscard]] MemoryResult write(
        std::uint64_t address, std::span<const std::uint8_t> input) noexcept {
        const auto check = validate(address, input.size(), Access::Write);
        if (check != MemoryResult::Ok) return check;
        if (input.empty()) return MemoryResult::Ok;
        std::copy(input.begin(), input.end(),
                  bytes_.begin() + static_cast<std::size_t>(address));
        if (!input.empty()) {
            ++write_generation_;
            advance_reservation_generations(address, input.size());
        }
        return MemoryResult::Ok;
    }

    // Atomically publish a contiguous sequence of big-endian guest DWORDs.
    // Validate the entire destination first so an out-of-range or protected
    // page cannot leave a partially committed DMA packet.
    [[nodiscard]] MemoryResult write_u32_be(
        std::uint64_t address, std::span<const std::uint32_t> values) noexcept {
        if (values.empty()) return MemoryResult::Ok;
        if (values.size() > std::numeric_limits<std::size_t>::max() / 4U)
            return MemoryResult::OutOfRange;
        const auto byte_count = values.size() * 4U;
        const auto check = validate(address, byte_count, Access::Write);
        if (check != MemoryResult::Ok) return check;
        auto* destination = bytes_.data() + static_cast<std::size_t>(address);
        for (std::size_t i = 0U; i < values.size(); ++i) {
            const auto value = values[i];
            destination[i * 4U] = static_cast<std::uint8_t>(value >> 24U);
            destination[i * 4U + 1U] = static_cast<std::uint8_t>(value >> 16U);
            destination[i * 4U + 2U] = static_cast<std::uint8_t>(value >> 8U);
            destination[i * 4U + 3U] = static_cast<std::uint8_t>(value);
        }
        ++write_generation_;
        advance_reservation_generations(address, byte_count);
        return MemoryResult::Ok;
    }

    // Privileged host-side image commit. It validates physical bounds but
    // intentionally bypasses guest page permissions; callers must complete
    // their own preflight and publish guest permissions only after the copy.
    [[nodiscard]] MemoryResult write_backing(
        std::uint64_t address, std::span<const std::uint8_t> input) noexcept {
        if (input.empty()) return MemoryResult::Ok;
        if (address > bytes_.size() ||
            input.size() > bytes_.size() - static_cast<std::size_t>(address))
            return MemoryResult::OutOfRange;
        std::copy(input.begin(), input.end(),
                  bytes_.begin() + static_cast<std::size_t>(address));
        ++write_generation_;
        advance_reservation_generations(address, input.size());
        return MemoryResult::Ok;
    }

    // Fast big-endian DWORD access for CPU/GPU bus callbacks. These
    // helpers validate permissions and bounds once, avoiding a temporary
    // byte array and a second span copy on every PM4 memory transaction.
    [[nodiscard]] MemoryResult read_u32_be(
        std::uint64_t address, std::uint32_t& value,
        Access access = Access::Read) const noexcept {
        const auto check = validate(address, sizeof(std::uint32_t), access);
        if (check != MemoryResult::Ok) return check;
        const auto offset = static_cast<std::size_t>(address);
        value = (static_cast<std::uint32_t>(bytes_[offset]) << 24U) |
                (static_cast<std::uint32_t>(bytes_[offset + 1U]) << 16U) |
                (static_cast<std::uint32_t>(bytes_[offset + 2U]) << 8U) |
                static_cast<std::uint32_t>(bytes_[offset + 3U]);
        return MemoryResult::Ok;
    }

    [[nodiscard]] MemoryResult write_u32_be(
        std::uint64_t address, std::uint32_t value) noexcept {
        const auto check = validate(address, sizeof(std::uint32_t), Access::Write);
        if (check != MemoryResult::Ok) return check;
        const auto offset = static_cast<std::size_t>(address);
        bytes_[offset] = static_cast<std::uint8_t>(value >> 24U);
        bytes_[offset + 1U] = static_cast<std::uint8_t>(value >> 16U);
        bytes_[offset + 2U] = static_cast<std::uint8_t>(value >> 8U);
        bytes_[offset + 3U] = static_cast<std::uint8_t>(value);
        ++write_generation_;
        advance_reservation_generations(address, sizeof(std::uint32_t));
        return MemoryResult::Ok;
    }

    [[nodiscard]] MemoryResult fetch_u32(
        std::uint64_t address, std::uint32_t& value) const noexcept {
        if ((address & 0x3U) != 0) return MemoryResult::AlignmentFault;
        std::uint8_t bytes[4]{};
        const auto status = read(address, bytes, Access::Execute);
        if (status != MemoryResult::Ok) return status;
        value = (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                (static_cast<std::uint32_t>(bytes[2]) << 8U) |
                static_cast<std::uint32_t>(bytes[3]);
        return MemoryResult::Ok;
    }

private:
    void advance_reservation_generations(
        std::uint64_t address, std::size_t length) noexcept {
        if (length == 0U) return;
        const auto first = static_cast<std::size_t>(address) /
                           reservation_granule_size;
        const auto last = (static_cast<std::size_t>(address) + length - 1U) /
                          reservation_granule_size;
        for (std::size_t granule = first; granule <= last; ++granule)
            ++reservation_granule_generations_[granule];
    }

    void invalidate_all_reservation_generations() noexcept {
        for (auto& generation : reservation_granule_generations_)
            ++generation;
    }

    [[nodiscard]] MemoryResult validate(
        std::uint64_t address, std::size_t length, Access access) const noexcept {
        if (length == 0) return MemoryResult::Ok;
        if (address > bytes_.size() ||
            length > bytes_.size() - static_cast<std::size_t>(address))
            return MemoryResult::OutOfRange;
        const auto required = static_cast<std::uint8_t>(access);
        const std::size_t first = static_cast<std::size_t>(address) / page_size;
        const std::size_t last = (static_cast<std::size_t>(address) + length - 1U) / page_size;
        for (std::size_t page = first; page <= last; ++page) {
            if ((page_permissions_[page] & required) == 0)
                return MemoryResult::PermissionDenied;
        }
        return MemoryResult::Ok;
    }

    std::vector<std::uint8_t> bytes_;
    std::vector<std::uint8_t> page_permissions_;
    std::uint64_t write_generation_{};
    std::vector<std::uint64_t> reservation_granule_generations_;
};

} // namespace onix360::memory
