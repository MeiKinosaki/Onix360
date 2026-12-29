#pragma once

#include "onix360/memory/physical_memory.hpp"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <limits>
#include <optional>
#include <span>
#include <vector>
#include <utility>

namespace onix360::memory {

// Initial software translation cache for 4 KiB guest virtual pages.
class AddressSpace {
public:
    static constexpr std::size_t page_size = PhysicalMemory::page_size;
    static constexpr std::size_t tlb_entries = 32;
    static constexpr std::size_t bat_entries = 8;
    static constexpr std::uint64_t minimum_bat_size = 128U * 1024U;
    static constexpr std::uint64_t maximum_bat_size = 256U * 1024U * 1024U;
    struct Translation { MemoryResult result{MemoryResult::Unmapped}; std::uint64_t physical_address{}; };
    struct TranslationCacheStats {
        std::uint64_t hits{};
        std::uint64_t misses{};
    };
    struct PageMapping { std::uint64_t virtual_address{}; std::uint64_t physical_address{}; std::uint8_t permissions{}; };
    struct BatMapping { std::uint64_t virtual_base{}, physical_base{}, size{};
        std::uint8_t permissions{}; bool valid{}; };
    // Guest-visible translation state. Host caches and pointers are excluded.
    struct Snapshot {
        std::vector<PageMapping> pages;
        std::array<BatMapping, bat_entries> bats{};
    };

    AddressSpace() = default;
    AddressSpace(const AddressSpace&) = delete;
    AddressSpace& operator=(const AddressSpace&) = delete;
    AddressSpace(AddressSpace&& other) noexcept
        : entries_(std::move(other.entries_)), bats_(other.bats_) {
        invalidate_translation_cache();
    }
    AddressSpace& operator=(AddressSpace&& other) noexcept {
        if (this == &other) return *this;
        entries_ = std::move(other.entries_);
        bats_ = other.bats_;
        invalidate_translation_cache();
        reset_translation_cache_stats();
        other.invalidate_translation_cache();
        other.reset_translation_cache_stats();
        return *this;
    }

    [[nodiscard]] Snapshot capture_snapshot() const {
        Snapshot snapshot;
        snapshot.pages.reserve(entries_.size());
        for (const auto& entry : entries_)
            snapshot.pages.push_back({entry.vpn * page_size,
                                      entry.ppn * page_size,
                                      entry.permissions});
        for (std::size_t i = 0; i < bats_.size(); ++i) {
            const auto& bat = bats_[i];
            snapshot.bats[i] = {bat.virtual_base, bat.physical_base, bat.size,
                                bat.permissions, bat.valid};
        }
        return snapshot;
    }

    // Validate into temporary storage first so a bad snapshot never partially
    // changes the live address space.
    // Allocation-aware variant for transactional loaders. Unlike the
    // compatibility wrapper below, this preserves bad_alloc/length_error so
    // callers can distinguish resource exhaustion from an invalid snapshot.
    [[nodiscard]] bool restore_snapshot_checked(const Snapshot& snapshot) {
        std::vector<Entry> restored_entries;
        restored_entries.reserve(snapshot.pages.size());
        for (std::size_t i = 0; i < snapshot.pages.size(); ++i) {
            const auto& page = snapshot.pages[i];
            if ((page.virtual_address & (page_size - 1U)) != 0U ||
                (page.physical_address & (page_size - 1U)) != 0U ||
                (page.permissions & ~7U) != 0U)
                return false;
            for (std::size_t j = 0; j < i; ++j)
                if (snapshot.pages[j].virtual_address == page.virtual_address)
                    return false;
            restored_entries.push_back({page.virtual_address / page_size,
                                         page.physical_address / page_size,
                                         page.permissions});
        }
        for (std::size_t i = 0; i < snapshot.bats.size(); ++i) {
            const auto& bat = snapshot.bats[i];
            if (!bat.valid) continue;
            if (bat.size < minimum_bat_size || bat.size > maximum_bat_size ||
                (bat.size & (bat.size - 1U)) != 0U ||
                (bat.virtual_base & (bat.size - 1U)) != 0U ||
                (bat.physical_base & (bat.size - 1U)) != 0U ||
                bat.size > std::numeric_limits<std::uint64_t>::max() - bat.virtual_base ||
                bat.size > std::numeric_limits<std::uint64_t>::max() - bat.physical_base ||
                (bat.permissions & ~7U) != 0U)
                return false;
            const auto end = bat.virtual_base + bat.size;
            for (std::size_t j = 0; j < i; ++j) {
                const auto& previous = snapshot.bats[j];
                if (!previous.valid) continue;
                const auto previous_end = previous.virtual_base + previous.size;
                if (bat.virtual_base < previous_end &&
                    previous.virtual_base < end)
                    return false;
            }
        }
        entries_.swap(restored_entries);
        invalidate_translation_cache();
        for (std::size_t i = 0; i < bats_.size(); ++i) {
            const auto& source = snapshot.bats[i];
            bats_[i] = {source.virtual_base, source.physical_base, source.size,
                        source.permissions, source.valid};
        }
        return true;
    }

    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) noexcept {
        try { return restore_snapshot_checked(snapshot); }
        catch (...) { return false; }
    }

    [[nodiscard]] MemoryResult map_page(std::uint64_t va, std::uint64_t pa,
                                        std::uint8_t permissions) noexcept {
        if ((va & (page_size - 1U)) || (pa & (page_size - 1U))) return MemoryResult::AlignmentFault;
        if ((permissions & ~7U) != 0) return MemoryResult::PermissionDenied;
        const auto vpn = va / page_size;
        for (auto& e : entries_) if (e.vpn == vpn) {
            e = {vpn, pa / page_size, permissions};
            invalidate_translation_cache();
            return MemoryResult::Ok;
        }
        try { entries_.push_back({vpn, pa / page_size, permissions}); }
        catch (...) { return MemoryResult::OutOfRange; }
        invalidate_translation_cache();
        return MemoryResult::Ok;
    }

    // Change permissions for a fully mapped page range as one transaction.
    // A zero permission mask represents a valid PAGE_NOACCESS mapping. BAT
    // windows are rejected because they cannot be split by this page operation.
    [[nodiscard]] bool protect_range(std::uint64_t virtual_base, std::size_t length,
                                     std::uint8_t permissions,
                                     std::uint8_t& old_permissions) noexcept {
        if (length == 0 || (virtual_base & (page_size - 1U)) != 0U ||
            (length & (page_size - 1U)) != 0U || (permissions & ~7U) != 0U ||
            length > std::numeric_limits<std::uint64_t>::max() - virtual_base)
            return false;
        // Keep the exclusive end representable; a range ending one byte past
        // UINT64_MAX cannot be compared safely with other mapped windows.
        const auto end = virtual_base + length;
        for (const auto& bat : bats_) {
            if (bat.valid && virtual_base < bat.virtual_base + bat.size &&
                end > bat.virtual_base) return false;
        }
        const auto first_vpn = virtual_base / page_size;
        const auto page_count = length / page_size;
        if (page_count == 0U) return false;
        std::vector<Entry*> targets;
        try { targets.reserve(page_count); }
        catch (...) { return false; }
        for (std::size_t i = 0; i < page_count; ++i) {
            const auto vpn = first_vpn + i;
            Entry* found = nullptr;
            for (auto& entry : entries_) {
                if (entry.vpn == vpn) { found = &entry; break; }
            }
            if (!found) return false;
            targets.push_back(found);
        }
        old_permissions = targets.front()->permissions;
        for (auto* entry : targets) entry->permissions = permissions;
        invalidate_translation_cache();
        return true;
    }

    // Return the active software page-table entry for a guest virtual address.
    // BAT windows are deliberately excluded: callers using this query need
    // page-granular ownership and permissions, not a synthetic block mapping.
    [[nodiscard]] std::optional<PageMapping> query_page_mapping(
        std::uint64_t va) const noexcept {
        if ((va & (page_size - 1U)) != 0U) return std::nullopt;
        const auto vpn = va / page_size;
        for (const auto& entry : entries_) {
            if (entry.vpn == vpn)
                return PageMapping{va, entry.ppn * page_size, entry.permissions};
        }
        return std::nullopt;
    }

    [[nodiscard]] bool has_page_mapping(std::uint64_t va) const noexcept {
        if (va & (page_size - 1U)) return false;
        const auto vpn = va / page_size;
        for (const auto& entry : entries_) if (entry.vpn == vpn) return true;
        for (const auto& bat : bats_)
            if (bat.valid && va >= bat.virtual_base && va - bat.virtual_base < bat.size)
                return true;
        return false;
    }

    // Confirm that every requested VA is backed by the exact physical page.
    // BAT windows take precedence during translation, so a page hidden by a
    // BAT must never be treated as the active mapping for heap ownership.
    [[nodiscard]] bool has_exact_page_mappings(
        std::span<const PageMapping> mappings) const noexcept {
        for (std::size_t i = 0; i < mappings.size(); ++i) {
            const auto& mapping = mappings[i];
            if ((mapping.virtual_address & (page_size - 1U)) != 0U ||
                (mapping.physical_address & (page_size - 1U)) != 0U)
                return false;
            for (std::size_t j = 0; j < i; ++j)
                if (mappings[j].virtual_address == mapping.virtual_address)
                    return false;
            for (const auto& bat : bats_)
                if (bat.valid && mapping.virtual_address >= bat.virtual_base &&
                    mapping.virtual_address - bat.virtual_base < bat.size)
                    return false;
            const auto vpn = mapping.virtual_address / page_size;
            const auto ppn = mapping.physical_address / page_size;
            bool found = false;
            for (const auto& entry : entries_) {
                if (entry.vpn != vpn) continue;
                if (entry.ppn != ppn ||
                    (mapping.permissions != 0U && entry.permissions != mapping.permissions))
                    return false;
                found = true;
                break;
            }
            if (!found) return false;
        }
        return true;
    }

    // Remove only an exact set of software page mappings. Validation happens
    // before mutation, and erasing vector entries cannot allocate.
    [[nodiscard]] bool unmap_pages_exact(
        std::span<const PageMapping> mappings) noexcept {
        if (!has_exact_page_mappings(mappings)) return false;
        for (const auto& mapping : mappings) {
            const auto vpn = mapping.virtual_address / page_size;
            entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                [vpn](const Entry& entry) { return entry.vpn == vpn; }), entries_.end());
        }
        invalidate_translation_cache();
        return true;
    }

    // Install a complete loader-produced page map atomically after validating
    // every entry. This is a software page table, not the Xenon hardware TLB.
    // Allocation-aware variant used by loaders that report resource
    // exhaustion separately from malformed/conflicting mappings.
    [[nodiscard]] MemoryResult map_pages_checked(
        std::span<const PageMapping> mappings) {
        for (std::size_t i = 0; i < mappings.size(); ++i) {
            if (has_page_mapping(mappings[i].virtual_address))
                return MemoryResult::PermissionDenied;
            for (std::size_t j = 0; j < i; ++j)
                if (mappings[j].virtual_address == mappings[i].virtual_address)
                    return MemoryResult::PermissionDenied;
        }
        for (const auto& mapping : mappings) {
            if ((mapping.virtual_address & (page_size - 1U)) ||
                (mapping.physical_address & (page_size - 1U)))
                return MemoryResult::AlignmentFault;
            if ((mapping.permissions & ~7U) != 0)
                return MemoryResult::PermissionDenied;
        }
        // Guard the size addition before reserve: an overflow could reserve
        // less than the batch requires and allow map_page() to fail after
        // earlier entries have already been installed.
        if (mappings.size() > entries_.max_size() - entries_.size())
            return MemoryResult::OutOfRange;
        entries_.reserve(entries_.size() + mappings.size());
        for (const auto& mapping : mappings) {
            const auto result = map_page(mapping.virtual_address,
                mapping.physical_address, mapping.permissions);
            if (result != MemoryResult::Ok) return result;
        }
        return MemoryResult::Ok;
    }

    [[nodiscard]] MemoryResult map_pages(
        std::span<const PageMapping> mappings) noexcept {
        try { return map_pages_checked(mappings); }
        catch (...) { return MemoryResult::OutOfRange; }
    }

    // BAT-style block windows. These explicit mappings model large,
    // aligned translation regions; raw architectural BAT SPR decoding is separate.
    [[nodiscard]] MemoryResult map_bat(std::size_t index, std::uint64_t va,
                                       std::uint64_t pa, std::uint64_t size,
                                       std::uint8_t permissions) noexcept {
        if (index >= bat_entries || size < minimum_bat_size || size > maximum_bat_size ||
            (size & (size - 1U)) != 0U || (va & (size - 1U)) != 0U ||
            (pa & (size - 1U)) != 0U)
            return MemoryResult::AlignmentFault;
        if (size > std::numeric_limits<std::uint64_t>::max() - va ||
            size > std::numeric_limits<std::uint64_t>::max() - pa)
            return MemoryResult::OutOfRange;
        if ((permissions & ~7U) != 0)
            return MemoryResult::PermissionDenied;
        // Multiple valid BATs matching one effective address are an
        // architectural programming error. Reject overlap before replacing
        // the selected slot so a failed reprogram leaves the old BAT intact.
        const auto end = va + size;
        for (std::size_t i = 0; i < bats_.size(); ++i) {
            if (i == index || !bats_[i].valid) continue;
            const auto& existing = bats_[i];
            const auto existing_end = existing.virtual_base + existing.size;
            if (va < existing_end && existing.virtual_base < end)
                return MemoryResult::PermissionDenied;
        }
        bats_[index] = {va, pa, size, permissions, true};
        invalidate_translation_cache();
        return MemoryResult::Ok;
    }
    void unmap_bat(std::size_t index) noexcept {
        if (index < bats_.size() && bats_[index].valid) {
            bats_[index].valid = false;
            invalidate_translation_cache();
        }
    }
    void unmap_page(std::uint64_t va) noexcept {
        if (va & (page_size - 1U)) return;
        const auto vpn = va / page_size;
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
            [vpn](const Entry& e) { return e.vpn == vpn; }), entries_.end());
        invalidate_translation_cache();
    }
    void flush() noexcept {
        // A TLB invalidation must not erase persistent BAT register mappings.
        entries_.clear();
        invalidate_translation_cache();
    }

    // Invalidate one cached 4 KiB translation without changing guest
    // page tables. This is the primitive needed by guest TLB-maintenance
    // instructions; BAT mappings and backing mappings remain untouched.
    void invalidate_translation_page(std::uint64_t effective_address) const noexcept {
        const auto vpn = effective_address / page_size;
        auto& slot = translation_cache_[static_cast<std::size_t>(vpn % tlb_entries)];
        if (slot.valid.load(std::memory_order_acquire) &&
            slot.vpn.load(std::memory_order_relaxed) == vpn)
            slot.valid.store(false, std::memory_order_release);
    }

    // Flush only the host translation cache; unlike flush(), this preserves
    // software page mappings and BAT registers.
    void flush_translation_cache() const noexcept {
        invalidate_translation_cache();
    }

    [[nodiscard]] TranslationCacheStats translation_cache_stats() const noexcept {
        return {translation_cache_hits_.load(std::memory_order_relaxed),
                translation_cache_misses_.load(std::memory_order_relaxed)};
    }
    void reset_translation_cache_stats() const noexcept {
        translation_cache_hits_.store(0U, std::memory_order_relaxed);
        translation_cache_misses_.store(0U, std::memory_order_relaxed);
    }
    [[nodiscard]] Translation translate(std::uint64_t va, Access access,
                                        const PhysicalMemory& physical) const noexcept {
        return translate_range(va, 1, access, physical);
    }

    // Translate a complete access across one or more adjacent virtual pages.
    // A single contiguous host span is returned only when physical pages adjoin.
    [[nodiscard]] Translation translate_range(std::uint64_t va, std::size_t length,
                                               Access access,
                                               const PhysicalMemory& physical) const noexcept {
        if (length == 0 || length - 1U > std::numeric_limits<std::uint64_t>::max() - va)
            return {MemoryResult::OutOfRange, 0};
        for (const auto& bat : bats_) {
            if (!bat.valid || va < bat.virtual_base ||
                va - bat.virtual_base >= bat.size) continue;
            const std::uint64_t offset = va - bat.virtual_base;
            if (length > bat.size - offset) return {MemoryResult::Unmapped, 0};
            if (offset > std::numeric_limits<std::uint64_t>::max() - bat.physical_base)
                return {MemoryResult::OutOfRange, 0};
            const auto pa = bat.physical_base + offset;
            if ((bat.permissions & static_cast<std::uint8_t>(access)) == 0)
                return {MemoryResult::PermissionDenied, pa};
            const auto check = physical.check_access(pa, length, access);
            if (check != MemoryResult::Ok) return {check, pa};
            return {MemoryResult::Ok, pa};
        }
        std::uint64_t current_va = va;
        std::size_t remaining = length;
        std::uint64_t first_physical = 0;
        std::uint64_t expected_physical = 0;
        bool first_page = true;
        while (remaining != 0) {
            const auto offset = current_va & (page_size - 1U);
            const auto chunk = std::min<std::size_t>(
                remaining, static_cast<std::size_t>(page_size - offset));
            const auto vpn = current_va / page_size;
            std::uint64_t page_physical = 0U;
            std::uint8_t page_permissions = 0U;
            bool translated_by_bat = false;
            // BATs outrank software page entries for every page in the range,
            // not only when the initial effective address lies inside a BAT.
            for (const auto& bat : bats_) {
                if (!bat.valid || current_va < bat.virtual_base ||
                    current_va - bat.virtual_base >= bat.size) continue;
                const auto bat_offset = current_va - bat.virtual_base;
                if (remaining > bat.size - bat_offset)
                    return {MemoryResult::Unmapped, 0};
                if (bat_offset > std::numeric_limits<std::uint64_t>::max() -
                                     bat.physical_base)
                    return {MemoryResult::OutOfRange, 0};
                page_physical = bat.physical_base + bat_offset;
                if ((bat.permissions & static_cast<std::uint8_t>(access)) == 0)
                    return {MemoryResult::PermissionDenied, page_physical};
                page_permissions = bat.permissions;
                translated_by_bat = true;
                break;
            }
            if (!translated_by_bat) {
                std::uint64_t physical_page = 0U;
                if (!find_cached_entry(vpn, physical_page, page_permissions))
                    return {MemoryResult::Unmapped, 0};
                if (physical_page > (std::numeric_limits<std::uint64_t>::max() -
                                     offset) / page_size)
                    return {MemoryResult::OutOfRange, 0};
                page_physical = physical_page * page_size + offset;
            }
            if ((page_permissions & static_cast<std::uint8_t>(access)) == 0)
                return {MemoryResult::PermissionDenied, page_physical};
            if (first_page) {
                first_physical = page_physical;
                first_page = false;
            } else if (page_physical != expected_physical) {
                // A single host span can represent this access only if adjacent
                // guest pages map to adjacent physical pages.
                return {MemoryResult::Unmapped, 0};
            }
            expected_physical = page_physical + chunk;
            current_va += chunk;
            remaining -= chunk;
        }
        const auto check = physical.check_access(first_physical, length, access);
        if (check != MemoryResult::Ok) return {check, first_physical};
        return {MemoryResult::Ok, first_physical};
    }
private:
    struct Entry { std::uint64_t vpn{}, ppn{}; std::uint8_t permissions{}; };
    // Atomic sequence counters keep concurrent read-only translations from
    // racing while two host threads populate the same direct-mapped slot.
    struct CacheEntry {
        std::atomic<std::uint64_t> sequence{0U};
        std::atomic<std::uint64_t> vpn{0U};
        std::atomic<std::uint64_t> ppn{0U};
        std::atomic<std::uint8_t> permissions{0U};
        std::atomic<bool> valid{false};
    };
    struct BatEntry { std::uint64_t virtual_base{}, physical_base{}, size{};
        std::uint8_t permissions{}; bool valid{}; };

    [[nodiscard]] bool find_cached_entry(std::uint64_t vpn,
        std::uint64_t& ppn, std::uint8_t& permissions) const noexcept {
        auto& slot = translation_cache_[static_cast<std::size_t>(vpn % tlb_entries)];
        const auto before = slot.sequence.load(std::memory_order_acquire);
        if ((before & 1U) == 0U && slot.valid.load(std::memory_order_acquire) &&
            slot.vpn.load(std::memory_order_relaxed) == vpn) {
            const auto cached_ppn = slot.ppn.load(std::memory_order_relaxed);
            const auto cached_permissions = slot.permissions.load(std::memory_order_relaxed);
            const auto after = slot.sequence.load(std::memory_order_acquire);
            if (before == after && (after & 1U) == 0U &&
                slot.valid.load(std::memory_order_acquire)) {
                translation_cache_hits_.fetch_add(1U, std::memory_order_relaxed);
                ppn = cached_ppn;
                permissions = cached_permissions;
                return true;
            }
        }
        translation_cache_misses_.fetch_add(1U, std::memory_order_relaxed);
        for (const auto& entry : entries_) {
            if (entry.vpn != vpn) continue;
            auto sequence = slot.sequence.load(std::memory_order_relaxed);
            for (;;) {
                if ((sequence & 1U) != 0U) {
                    sequence = slot.sequence.load(std::memory_order_acquire);
                    continue;
                }
                if (slot.sequence.compare_exchange_weak(sequence, sequence + 1U,
                        std::memory_order_acquire, std::memory_order_relaxed))
                    break;
            }
            slot.valid.store(false, std::memory_order_relaxed);
            slot.vpn.store(entry.vpn, std::memory_order_relaxed);
            slot.ppn.store(entry.ppn, std::memory_order_relaxed);
            slot.permissions.store(entry.permissions, std::memory_order_relaxed);
            slot.valid.store(true, std::memory_order_relaxed);
            slot.sequence.store(sequence + 2U, std::memory_order_release);
            ppn = entry.ppn;
            permissions = entry.permissions;
            return true;
        }
        return false;
    }

    void invalidate_translation_cache() const noexcept {
        for (auto& entry : translation_cache_)
            entry.valid.store(false, std::memory_order_release);
    }

    std::vector<Entry> entries_{};
    std::array<BatEntry, bat_entries> bats_{};
    mutable std::array<CacheEntry, tlb_entries> translation_cache_{};
    mutable std::atomic<std::uint64_t> translation_cache_hits_{0U};
    mutable std::atomic<std::uint64_t> translation_cache_misses_{0U};
};
} // namespace onix360::memory
