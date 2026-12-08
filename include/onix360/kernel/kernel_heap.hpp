#pragma once

#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <vector>

namespace onix360::kernel {

// Deterministic guest-physical heap for early xboxkrnl memory services.
// The heap owns only its configured RAM interval; it never grows host RAM.
class KernelHeap {
public:
    KernelHeap(memory::PhysicalMemory& ram, std::uint32_t base,
               std::uint32_t size) noexcept
        : ram_(&ram), base_(base), size_(size) {
        if (size == 0 || base > ram.size() ||
            size > ram.size() - static_cast<std::size_t>(base)) {
            valid_ = false;
            return;
        }
        // The constructor is noexcept because heap creation is part of
        // machine setup. A host allocation failure must leave an invalid,
        // empty heap rather than terminate the emulator.
        try {
            valid_ = free_.emplace(base, size).second;
        } catch (...) {
            valid_ = false;
        }
    }

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] std::uint32_t base() const noexcept { return base_; }
    [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t allocation_count() const noexcept {
        return allocated_.size();
    }
    [[nodiscard]] std::uint64_t free_bytes() const noexcept {
        std::uint64_t total = 0;
        for (const auto& [address, bytes] : free_) {
            (void)address;
            total += bytes;
        }
        return total;
    }
    [[nodiscard]] std::uint32_t largest_free_block() const noexcept {
        std::uint32_t largest = 0;
        for (const auto& [address, bytes] : free_) {
            (void)address;
            largest = (std::max)(largest, bytes);
        }
        return largest;
    }
    [[nodiscard]] bool owns_address(std::uint32_t address) const noexcept {
        return valid_ && address >= base_ &&
            static_cast<std::uint64_t>(address) <
                static_cast<std::uint64_t>(base_) + size_;
    }

    // Expensive diagnostic used by tests and debug builds. The free and
    // allocated maps must partition the configured heap without overlap,
    // gaps, out-of-range blocks, or adjacent unmerged free blocks.
    [[nodiscard]] bool validate() const noexcept {
        if (!valid_) return false;
        std::uint64_t total = 0;
        std::uint64_t previous_end = base_;
        bool first_block = true;
        bool previous_was_free = false;
        auto free_it = free_.begin();
        auto allocated_it = allocated_.begin();
        while (free_it != free_.end() || allocated_it != allocated_.end()) {
            const bool take_free = allocated_it == allocated_.end() ||
                (free_it != free_.end() && free_it->first < allocated_it->first);
            const std::uint64_t start = take_free ? free_it->first : allocated_it->first;
            const std::uint64_t bytes = take_free ? free_it->second : allocated_it->second;
            if (bytes == 0 || start < base_ ||
                start + bytes > static_cast<std::uint64_t>(base_) + size_ ||
                (!first_block && start != previous_end))
                return false;
            if (take_free && !first_block && previous_was_free) return false;
            previous_end = start + bytes;
            total += bytes;
            first_block = false;
            previous_was_free = take_free;
            if (take_free) ++free_it;
            else ++allocated_it;
        }
        return total == size_ && previous_end ==
            static_cast<std::uint64_t>(base_) + size_;
    }

    // Alignment must be a power of two. Allocation is first-fit and returns
    // a guest physical address; zero is never returned as a valid block.
    [[nodiscard]] std::optional<std::uint32_t> allocate(
        std::uint32_t bytes, std::uint32_t alignment = 16) {
        if (!valid_ || bytes == 0 || alignment == 0 ||
            (alignment & (alignment - 1U)) != 0)
            return std::nullopt;

        // Build the new partition off to the side. std::map insertion can
        // throw under host memory pressure; mutating the live free list first
        // would otherwise lose the original block and corrupt the heap.
        try {
            auto staged_free = free_;
            auto staged_allocated = allocated_;
            for (auto it = staged_free.begin(); it != staged_free.end(); ++it) {
                const std::uint64_t start = it->first;
                const std::uint64_t end = start + it->second;
                const std::uint64_t aligned =
                    (start + alignment - 1U) & ~static_cast<std::uint64_t>(alignment - 1U);
                if (aligned > end || bytes > end - aligned ||
                    aligned > std::numeric_limits<std::uint32_t>::max())
                    continue;

                const auto block_start = it->first;
                const auto block_size = it->second;
                const auto allocation_end = aligned + bytes;
                const auto address = static_cast<std::uint32_t>(aligned);
                staged_free.erase(it);
                if (aligned > block_start &&
                    !staged_free.emplace(block_start,
                        static_cast<std::uint32_t>(aligned - block_start)).second)
                    return std::nullopt;
                if (allocation_end < static_cast<std::uint64_t>(block_start) + block_size &&
                    !staged_free.emplace(static_cast<std::uint32_t>(allocation_end),
                        static_cast<std::uint32_t>(static_cast<std::uint64_t>(block_start) +
                                                   block_size - allocation_end)).second)
                    return std::nullopt;
                if (!staged_allocated.emplace(address, bytes).second)
                    return std::nullopt;
                free_.swap(staged_free);
                allocated_.swap(staged_allocated);
                return address;
            }
        } catch (...) {
            return std::nullopt;
        }
        return std::nullopt;
    }

    // Allocate page-granular backing and install a guest virtual mapping.
    // Mapping is committed only after the physical allocation succeeds;
    // a failed map rolls the allocation back.
    [[nodiscard]] std::optional<std::uint32_t> allocate_mapped_pages(
        memory::AddressSpace& address_space, std::uint64_t virtual_base,
        std::uint32_t bytes, std::uint8_t permissions = 3U) {
        if (bytes == 0 || (bytes % memory::PhysicalMemory::page_size) != 0 ||
            (virtual_base % memory::PhysicalMemory::page_size) != 0 ||
            virtual_base > std::numeric_limits<std::uint64_t>::max() - (bytes - 1U) ||
            (permissions & 7U) == 0U || (permissions & ~7U) != 0U)
            return std::nullopt;
        std::vector<memory::AddressSpace::PageMapping> mappings;
        try {
            mappings.reserve(bytes / memory::PhysicalMemory::page_size);
            for (std::uint32_t offset = 0; offset < bytes;
                 offset += static_cast<std::uint32_t>(memory::PhysicalMemory::page_size))
                mappings.push_back({virtual_base + offset, 0, permissions});
        } catch (...) {
            return std::nullopt;
        }
        for (const auto& mapping : mappings)
            if (address_space.has_page_mapping(mapping.virtual_address))
                return std::nullopt;

        const auto physical = allocate(bytes,
            static_cast<std::uint32_t>(memory::PhysicalMemory::page_size));
        if (!physical) return std::nullopt;
        for (std::size_t i = 0; i < mappings.size(); ++i)
            mappings[i].physical_address = static_cast<std::uint64_t>(*physical) +
                i * memory::PhysicalMemory::page_size;
        if (address_space.map_pages(mappings) != memory::MemoryResult::Ok) {
            (void)release(*physical);
            return std::nullopt;
        }
        return physical;
    }

    // Unmap all virtual pages before returning backing memory to the heap.
    [[nodiscard]] bool release_mapped_pages(memory::AddressSpace& address_space,
        std::uint64_t virtual_base, std::uint32_t physical_base,
        std::uint32_t bytes) {
        if (bytes == 0 || (bytes % memory::PhysicalMemory::page_size) != 0 ||
            (virtual_base % memory::PhysicalMemory::page_size) != 0 ||
            virtual_base > std::numeric_limits<std::uint64_t>::max() - (bytes - 1U) ||
            !allocated_.contains(physical_base) || allocated_.at(physical_base) != bytes)
            return false;
        std::vector<memory::AddressSpace::PageMapping> mapped_pages;
        try {
            mapped_pages.reserve(bytes / memory::PhysicalMemory::page_size);
            for (std::uint32_t offset = 0; offset < bytes;
                 offset += static_cast<std::uint32_t>(memory::PhysicalMemory::page_size)) {
                const auto va = virtual_base + offset;
                const auto mapping = address_space.query_page_mapping(va);
                if (mapping) {
                    if (mapping->physical_address !=
                        static_cast<std::uint64_t>(physical_base) + offset)
                        return false;
                    mapped_pages.push_back(*mapping);
                } else if (address_space.has_page_mapping(va)) {
                    // A BAT mapping shadows the allocation's software page.
                    return false;
                }
                // Missing software pages are valid here: NtFreeVirtualMemory
                // may release a reservation after one or more MEM_DECOMMITs.
            }
        } catch (...) {
            return false;
        }

        // Remove all still-committed aliases before returning the complete
        // physical reservation to the allocator. Previously decommitted pages
        // are already unmapped and remain part of the same owned allocation.
        if (!address_space.unmap_pages_exact(mapped_pages)) return false;
        return release(physical_base);
    }

    // Only the exact base of a live allocation may be released.
    [[nodiscard]] bool release(std::uint32_t address) {
        if (!valid_) return false;
        const auto allocation = allocated_.find(address);
        if (allocation == allocated_.end()) return false;
        const auto bytes = allocation->second;
        // Releasing a block also needs a strong exception guarantee: a failed
        // host allocation must leave the guest heap's ownership maps intact.
        try {
            auto staged_free = free_;
            auto staged_allocated = allocated_;
            staged_allocated.erase(address);

            auto next = staged_free.lower_bound(address);
            auto previous = next;
            const bool has_previous = previous != staged_free.begin();
            if (has_previous) --previous;

            std::uint32_t merged_start = address;
            std::uint64_t merged_size = bytes;
            if (has_previous &&
                static_cast<std::uint64_t>(previous->first) + previous->second == address) {
                merged_start = previous->first;
                merged_size += previous->second;
                staged_free.erase(previous);
            }
            next = staged_free.lower_bound(address);
            if (next != staged_free.end() && merged_size + merged_start == next->first) {
                merged_size += next->second;
                staged_free.erase(next);
            }
            if (merged_size > std::numeric_limits<std::uint32_t>::max())
                return false;
            if (!staged_free.emplace(merged_start,
                    static_cast<std::uint32_t>(merged_size)).second)
                return false;
            free_.swap(staged_free);
            allocated_.swap(staged_allocated);
            return true;
        } catch (...) {
            return false;
        }
    }

private:
    memory::PhysicalMemory* ram_{};
    std::uint32_t base_{};
    std::uint32_t size_{};
    bool valid_{};
    std::map<std::uint32_t, std::uint32_t> free_;
    std::map<std::uint32_t, std::uint32_t> allocated_;
};

} // namespace onix360::kernel
