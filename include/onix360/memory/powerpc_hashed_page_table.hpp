#pragma once

#include "onix360/memory/physical_memory.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace onix360::memory {

// First-stage 32-bit PowerPC hashed-page-table walker for 4 KiB pages.
// The table is stored in guest physical memory as big-endian PTE0/PTE1 pairs.
// It resolves mappings only; segment-key and PP access checks are a separate stage.
class PowerPcHashedPageTable {
public:
    PowerPcHashedPageTable() = default;
    PowerPcHashedPageTable(const PowerPcHashedPageTable&) = delete;
    PowerPcHashedPageTable& operator=(const PowerPcHashedPageTable&) = delete;

    // Atomic diagnostics make the implicit move operations unavailable.
    // Transfer the guest HTAB configuration and take a consistent counter
    // snapshot when XenonCore itself is moved between session objects.
    PowerPcHashedPageTable(PowerPcHashedPageTable&& other) noexcept
        : base_(other.base_), groups_(other.groups_),
          configured_(other.configured_),
          configuration_generation_(other.configuration_generation_ + 1U) {
        lookup_count_.store(other.lookup_count_.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
        groups_scanned_.store(other.groups_scanned_.load(std::memory_order_relaxed),
                              std::memory_order_relaxed);
        pte_slots_examined_.store(
            other.pte_slots_examined_.load(std::memory_order_relaxed),
            std::memory_order_relaxed);
        pte_words_read_.store(
            other.pte_words_read_.load(std::memory_order_relaxed),
            std::memory_order_relaxed);
        other.base_ = 0U;
        other.groups_ = 0U;
        other.configured_ = false;
        other.reset_lookup_counters();
    }

    PowerPcHashedPageTable& operator=(PowerPcHashedPageTable&& other) noexcept {
        if (this == &other) return *this;
        base_ = other.base_;
        groups_ = other.groups_;
        configured_ = other.configured_;
        ++configuration_generation_;
        lookup_count_.store(other.lookup_count_.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
        groups_scanned_.store(other.groups_scanned_.load(std::memory_order_relaxed),
                              std::memory_order_relaxed);
        pte_slots_examined_.store(
            other.pte_slots_examined_.load(std::memory_order_relaxed),
            std::memory_order_relaxed);
        pte_words_read_.store(
            other.pte_words_read_.load(std::memory_order_relaxed),
            std::memory_order_relaxed);
        other.base_ = 0U;
        other.groups_ = 0U;
        other.configured_ = false;
        other.reset_lookup_counters();
        return *this;
    }
    static constexpr std::size_t entries_per_group = 8;
    static constexpr std::size_t pte_size = 8;
    static constexpr std::size_t minimum_group_count = 1024; // 64 KiB HTAB.
    static constexpr std::size_t maximum_group_count = 524288; // 32 MiB HTAB.
    static constexpr std::uint32_t valid_bit = 0x80000000U;
    static constexpr std::uint32_t secondary_hash_bit = 0x40U;
    static constexpr std::uint32_t vsid_mask = 0x00FFFFFFU;
    static constexpr std::uint32_t rpn_mask = 0xFFFFF000U;
    // PTE1 R/C bits in the big-endian 32-bit PTE1 word.
    static constexpr std::uint32_t referenced_bit = 0x00000800U;
    static constexpr std::uint32_t changed_bit = 0x00000400U;

    struct Lookup {
        MemoryResult result{MemoryResult::Unmapped};
        std::uint64_t physical_address{};
        std::uint8_t pp{};
        bool secondary{};
        std::uint64_t pte_address{};
    };

    struct Snapshot {
        std::uint32_t physical_base{};
        std::size_t group_count{};
        bool configured{};
    };

    // Diagnostic counters for the HTAB walk. They count PTE slots and
    // 32-bit words read by lookup; they are not cycle-accurate timings.
    struct LookupCounters {
        std::uint64_t lookups{};
        std::uint64_t groups_scanned{};
        std::uint64_t pte_slots_examined{};
        std::uint64_t pte_words_read{};
    };

    [[nodiscard]] LookupCounters lookup_counters() const noexcept {
        return {
            lookup_count_.load(std::memory_order_relaxed),
            groups_scanned_.load(std::memory_order_relaxed),
            pte_slots_examined_.load(std::memory_order_relaxed),
            pte_words_read_.load(std::memory_order_relaxed)};
    }

    void reset_lookup_counters() const noexcept {
        lookup_count_.store(0U, std::memory_order_relaxed);
        groups_scanned_.store(0U, std::memory_order_relaxed);
        pte_slots_examined_.store(0U, std::memory_order_relaxed);
        pte_words_read_.store(0U, std::memory_order_relaxed);
    }

    [[nodiscard]] Snapshot capture_snapshot() const noexcept {
        return {base_, groups_, configured_};
    }

    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot,
                                        const PhysicalMemory& ram) noexcept {
        if (!snapshot.configured) {
            base_ = 0;
            groups_ = 0;
            configured_ = false;
            ++configuration_generation_;
            return true;
        }
        const auto result = configure(snapshot.physical_base,
                                      snapshot.group_count, ram);
        return result == MemoryResult::Ok;
    }

    [[nodiscard]] MemoryResult configure(std::uint32_t physical_base,
                                         std::size_t group_count,
                                         const PhysicalMemory& ram) noexcept {
        if (group_count < minimum_group_count ||
            group_count > maximum_group_count ||
            (group_count & (group_count - 1U)) != 0U)
            return MemoryResult::AlignmentFault;
        constexpr std::size_t bytes_per_group = entries_per_group * pte_size;
        const std::size_t table_bytes = group_count * bytes_per_group;
        if ((physical_base % table_bytes) != 0U)
            return MemoryResult::AlignmentFault;
        if (physical_base > ram.size() ||
            table_bytes > ram.size() - physical_base)
            return MemoryResult::OutOfRange;
        base_ = physical_base;
        groups_ = group_count;
        configured_ = true;
        ++configuration_generation_;
        return MemoryResult::Ok;
    }

    [[nodiscard]] bool configured() const noexcept { return configured_; }
    // Changes only when the HTAB configuration changes; R/C-bit updates do
    // not invalidate translations because they do not alter mapping semantics.
    [[nodiscard]] std::uint64_t configuration_generation() const noexcept {
        return configuration_generation_;
    }
    [[nodiscard]] std::size_t group_count() const noexcept { return groups_; }

    [[nodiscard]] bool overlaps_storage(std::uint64_t physical_address,
                                        std::size_t length) const noexcept {
        if (!configured_ || length == 0U) return false;
        // Keep the half-open end calculation below overflow-safe. An invalid
        // wrapping range is conservatively treated as overlapping so callers
        // cannot use it to bypass protection of the HTAB storage.
        if (static_cast<std::uint64_t>(length) >
            std::numeric_limits<std::uint64_t>::max() - physical_address)
            return true;
        constexpr std::uint64_t bytes_per_group =
            entries_per_group * pte_size;
        const std::uint64_t begin = base_;
        const std::uint64_t end = begin +
            static_cast<std::uint64_t>(groups_) * bytes_per_group;
        const std::uint64_t access_end = physical_address +
            static_cast<std::uint64_t>(length);
        return physical_address < end && access_end > begin;
    }

    // Decode the 32-bit OEA SDR1 layout: HTABORG[0:15], HTABMASK[23:31].
    [[nodiscard]] MemoryResult configure_from_sdr1(
        std::uint32_t sdr1, const PhysicalMemory& ram) noexcept {
        // SDR1[16:31] carries HTABORG; [23:31] is HTABMASK in the
        // architectural view used here. Bits 9:15 of the low half are reserved.
        if ((sdr1 & 0x0000FE00U) != 0U)
            return MemoryResult::AlignmentFault;
        const std::uint32_t mask = sdr1 & 0x1FFU;
        unsigned extra_bits = 0;
        bool saw_zero = false;
        for (unsigned bit = 0; bit < 9; ++bit) {
            const bool set = (mask & (1U << bit)) != 0;
            if (set && saw_zero) return MemoryResult::AlignmentFault;
            if (set) ++extra_bits;
            else saw_zero = true;
        }
        const std::size_t groups = std::size_t{1} << (10U + extra_bits);
        const std::uint32_t base = sdr1 & 0xFFFF0000U;
        return configure(base, groups, ram);
    }

    [[nodiscard]] MemoryResult insert(std::uint32_t vsid,
                                      std::uint64_t effective_address,
                                      std::uint32_t physical_page,
                                      std::uint8_t pp,
                                      PhysicalMemory& ram) const noexcept {
        if (!configured_) return MemoryResult::Unmapped;
        if ((physical_page & 0xFFFU) != 0U || pp > 3U)
            return MemoryResult::AlignmentFault;
        const auto primary = page_hash(vsid, effective_address);
        // Replacing an existing mapping must update its current PTEG slot
        // before considering an empty primary slot. Otherwise a new primary
        // duplicate can shadow an older secondary PTE indefinitely.
        auto status = update_in_group(primary, false, vsid, effective_address,
                                      physical_page, pp, ram);
        if (status != MemoryResult::Unmapped) return status;
        status = update_in_group(~primary, true, vsid, effective_address,
                                 physical_page, pp, ram);
        if (status != MemoryResult::Unmapped) return status;
        status = insert_in_group(primary, false, vsid, effective_address,
                                 physical_page, pp, ram);
        if (status == MemoryResult::Ok) return status;
        if (status != MemoryResult::Unmapped) return status;
        return insert_in_group(~primary, true, vsid, effective_address,
                               physical_page, pp, ram);
    }

    [[nodiscard]] Lookup lookup(std::uint32_t vsid,
                                std::uint64_t effective_address,
                                const PhysicalMemory& ram) const noexcept {
        lookup_count_.fetch_add(1U, std::memory_order_relaxed);
        if (!configured_) return {MemoryResult::Unmapped};
        const auto primary = page_hash(vsid, effective_address);
        auto found = lookup_group(primary, false, vsid, effective_address, ram);
        if (found.result == MemoryResult::Ok) return found;
        if (found.result != MemoryResult::Unmapped) return found;
        return lookup_group(~primary, true, vsid, effective_address, ram);
    }

    // Validate a cached translation against the exact PTE and the
    // earlier search slots that could shadow it. Page-wide generations are
    // too coarse: changing an unrelated PTE in the same 4 KiB HTAB page must
    // not evict independent translations.
    [[nodiscard]] bool validate_cached_lookup(
        const Lookup& cached, std::uint32_t vsid, std::uint64_t ea,
        const PhysicalMemory& ram) const noexcept {
        if (!configured_ || cached.result != MemoryResult::Ok ||
            cached.pte_address < base_)
            return false;
        constexpr std::uint64_t bytes_per_group =
            entries_per_group * pte_size;
        const auto table_bytes =
            static_cast<std::uint64_t>(groups_) * bytes_per_group;
        if (cached.pte_address - base_ >= table_bytes)
            return false;

        const auto primary_hash = page_hash(vsid, ea);
        const auto primary_first = group_address(primary_hash);
        const auto secondary_first = group_address(~primary_hash);
        const auto cached_group_first =
            cached.secondary ? secondary_first : primary_first;
        if (cached.pte_address < cached_group_first ||
            cached.pte_address >= cached_group_first + bytes_per_group ||
            ((cached.pte_address - cached_group_first) % pte_size) != 0U)
            return false;

        const auto slot = static_cast<std::size_t>(
            (cached.pte_address - cached_group_first) / pte_size);
        const auto expected = make_pte0(vsid, ea, cached.secondary);
        constexpr std::uint32_t tag_mask =
            valid_bit | (vsid_mask << 7U) | secondary_hash_bit | 0x3FU;

        // A primary match always shadows a secondary match, regardless of
        // where the secondary PTE is stored.
        const auto scan_for_shadow = [&](std::uint64_t group,
                                         std::size_t count,
                                         std::uint32_t tag) noexcept {
            for (std::size_t i = 0; i < count; ++i) {
                std::uint32_t pte0{};
                if (!read_word(ram, group + i * pte_size, pte0))
                    return true;
                if ((pte0 & tag_mask) == tag) return true;
            }
            return false;
        };
        if (cached.secondary &&
            scan_for_shadow(primary_first, entries_per_group,
                            make_pte0(vsid, ea, false)))
            return false;
        if (scan_for_shadow(cached_group_first, slot, expected))
            return false;

        std::uint32_t pte0{}, pte1{};
        if (!read_word(ram, cached.pte_address, pte0) ||
            !read_word(ram, cached.pte_address + 4U, pte1))
            return false;
        return (pte0 & tag_mask) == expected &&
               (pte1 & rpn_mask) ==
                   (static_cast<std::uint32_t>(cached.physical_address) & rpn_mask) &&
               (pte1 & 3U) == cached.pp;
    }

    // Validate the backing PTE1 write needed for R/C bookkeeping without
    // changing guest-visible metadata. Multi-page memory operations call this
    // during preflight so a later protected PTE cannot leave earlier R/C bits
    // partially updated.
    [[nodiscard]] MemoryResult validate_mark_access(
        const Lookup& entry, Access access,
        const PhysicalMemory& ram) const noexcept {
        if (!configured_ || entry.result != MemoryResult::Ok ||
            entry.pte_address < base_)
            return MemoryResult::Unmapped;
        constexpr std::size_t bytes_per_group = entries_per_group * pte_size;
        const std::size_t table_bytes = groups_ * bytes_per_group;
        const auto table_offset = entry.pte_address - base_;
        if (table_offset >= table_bytes ||
            (table_offset % pte_size) != 0U ||
            entry.pte_address > ram.size() ||
            pte_size > ram.size() - entry.pte_address)
            return MemoryResult::Unmapped;
        std::uint32_t pte1{};
        if (!read_word(ram, entry.pte_address + 4U, pte1))
            return MemoryResult::OutOfRange;
        const auto updated_pte1 = pte1 | referenced_bit |
            (access == Access::Write ? changed_bit : 0U);
        if (updated_pte1 == pte1) return MemoryResult::Ok;
        return ram.check_access(entry.pte_address + 4U, 4U, Access::Write);
    }

    [[nodiscard]] MemoryResult mark_access(const Lookup& entry,
                                                Access access,
                                                PhysicalMemory& ram) const noexcept {
        if (!configured_ || entry.result != MemoryResult::Ok ||
            entry.pte_address < base_)
            return MemoryResult::Unmapped;
        constexpr std::size_t bytes_per_group = entries_per_group * pte_size;
        const std::size_t table_bytes = groups_ * bytes_per_group;
        const auto table_offset = entry.pte_address - base_;
        // Lookup is a public value type, so callers can construct or mutate
        // one. Only an aligned PTE slot wholly inside this configured HTAB
        // may have its R/C bits updated.
        if (table_offset >= table_bytes ||
            (table_offset % pte_size) != 0U ||
            entry.pte_address > ram.size() ||
            pte_size > ram.size() - entry.pte_address)
            return MemoryResult::Unmapped;
        std::uint32_t pte1{};
        if (!read_word(ram, entry.pte_address + 4U, pte1))
            return MemoryResult::OutOfRange;
        const auto updated_pte1 = pte1 | referenced_bit |
            (access == Access::Write ? changed_bit : 0U);
        // Avoid redundant backing writes once the architectural R/C bits
        // are already set; those writes would invalidate translation caches.
        if (updated_pte1 == pte1) return MemoryResult::Ok;
        return ram.write_u32_be_metadata(entry.pte_address + 4U, updated_pte1);
    }

    [[nodiscard]] static constexpr std::uint32_t page_hash(
        std::uint32_t vsid, std::uint64_t effective_address) noexcept {
        const auto page_index =
            static_cast<std::uint32_t>((effective_address >> 12U) & 0xFFFFU);
        return (vsid & vsid_mask) ^ page_index;
    }

private:
    [[nodiscard]] std::uint64_t group_address(std::uint32_t hash) const noexcept {
        const auto group = static_cast<std::size_t>(hash) & (groups_ - 1U);
        return static_cast<std::uint64_t>(base_) +
               group * entries_per_group * pte_size;
    }

    [[nodiscard]] static std::uint32_t make_pte0(
        std::uint32_t vsid, std::uint64_t ea, bool secondary) noexcept {
        const auto api = static_cast<std::uint32_t>((ea >> 22U) & 0x3FU);
        return valid_bit | ((vsid & vsid_mask) << 7U) |
               (secondary ? secondary_hash_bit : 0U) | api;
    }

    [[nodiscard]] static std::uint32_t make_pte1(
        std::uint32_t physical_page, std::uint8_t pp) noexcept {
        return (physical_page & rpn_mask) | (pp & 3U);
    }

    [[nodiscard]] static bool read_word(const PhysicalMemory& ram,
                                        std::uint64_t address,
                                        std::uint32_t& value) noexcept {
        std::array<std::uint8_t,4> bytes{};
        if (ram.read(address, bytes) != MemoryResult::Ok) return false;
        value = (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
        return true;
    }

    [[nodiscard]] static bool write_word(PhysicalMemory& ram,
                                         std::uint64_t address,
                                         std::uint32_t value) noexcept {
        const std::array<std::uint8_t,4> bytes{
            static_cast<std::uint8_t>(value >> 24U),
            static_cast<std::uint8_t>(value >> 16U),
            static_cast<std::uint8_t>(value >> 8U),
            static_cast<std::uint8_t>(value)};
        return ram.write(address, bytes) == MemoryResult::Ok;
    }

    [[nodiscard]] MemoryResult update_in_group(
        std::uint32_t hash, bool secondary, std::uint32_t vsid,
        std::uint64_t ea, std::uint32_t physical_page, std::uint8_t pp,
        PhysicalMemory& ram) const noexcept {
        const auto first = group_address(hash);
        const auto expected = make_pte0(vsid, ea, secondary);
        constexpr std::uint32_t tag_mask =
            valid_bit | (vsid_mask << 7U) | secondary_hash_bit | 0x3FU;
        for (std::size_t i = 0; i < entries_per_group; ++i) {
            const auto pte = first + i * pte_size;
            std::uint32_t pte0{};
            if (!read_word(ram, pte, pte0)) return MemoryResult::OutOfRange;
            if ((pte0 & tag_mask) != expected) continue;
            return write_word(ram, pte + 4U, make_pte1(physical_page, pp))
                ? MemoryResult::Ok : MemoryResult::OutOfRange;
        }
        return MemoryResult::Unmapped;
    }

    [[nodiscard]] MemoryResult insert_in_group(
        std::uint32_t hash, bool secondary, std::uint32_t vsid,
        std::uint64_t ea, std::uint32_t physical_page, std::uint8_t pp,
        PhysicalMemory& ram) const noexcept {
        const auto first = group_address(hash);
        for (std::size_t i = 0; i < entries_per_group; ++i) {
            const auto pte = first + i * pte_size;
            std::uint32_t pte0{};
            if (!read_word(ram, pte, pte0)) return MemoryResult::OutOfRange;
            if ((pte0 & valid_bit) != 0U) continue;
            if (!write_word(ram, pte + 4U, make_pte1(physical_page, pp)) ||
                !write_word(ram, pte, make_pte0(vsid, ea, secondary)))
                return MemoryResult::OutOfRange;
            return MemoryResult::Ok;
        }
        return MemoryResult::Unmapped;
    }

    [[nodiscard]] Lookup lookup_group(
        std::uint32_t hash, bool secondary, std::uint32_t vsid,
        std::uint64_t ea, const PhysicalMemory& ram) const noexcept {
        groups_scanned_.fetch_add(1U, std::memory_order_relaxed);
        const auto first = group_address(hash);
        const auto expected = make_pte0(vsid, ea, secondary);
        for (std::size_t i = 0; i < entries_per_group; ++i) {
            const auto pte = first + i * pte_size;
            pte_slots_examined_.fetch_add(1U, std::memory_order_relaxed);
            std::uint32_t pte0{}, pte1{};
            pte_words_read_.fetch_add(1U, std::memory_order_relaxed);
            if (!read_word(ram, pte, pte0))
                return {MemoryResult::OutOfRange};
            pte_words_read_.fetch_add(1U, std::memory_order_relaxed);
            if (!read_word(ram, pte + 4U, pte1))
                return {MemoryResult::OutOfRange};
            if ((pte0 & (valid_bit | (vsid_mask << 7U) |
                         secondary_hash_bit | 0x3FU)) != expected)
                continue;
            const auto page_offset = effective_page_offset(ea);
            // PTE1 reference/change bits are set by the memory access path.
            return {MemoryResult::Ok,
                    static_cast<std::uint64_t>(pte1 & rpn_mask) + page_offset,
                    static_cast<std::uint8_t>(pte1 & 3U), secondary, pte};
        }
        return {MemoryResult::Unmapped};
    }

    [[nodiscard]] static constexpr std::uint64_t effective_page_offset(
        std::uint64_t ea) noexcept { return ea & 0xFFFU; }

    std::uint32_t base_{};
    std::size_t groups_{};
    bool configured_{};
    std::uint64_t configuration_generation_{};
    mutable std::atomic<std::uint64_t> lookup_count_{0U};
    mutable std::atomic<std::uint64_t> groups_scanned_{0U};
    mutable std::atomic<std::uint64_t> pte_slots_examined_{0U};
    mutable std::atomic<std::uint64_t> pte_words_read_{0U};
};

} // namespace onix360::memory
