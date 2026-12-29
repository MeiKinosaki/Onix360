#pragma once

#include "onix360/cpu/xenon_state.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/memory/powerpc_hashed_page_table.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <limits>
#include <algorithm>
#include <atomic>
#include <vector>

namespace onix360::cpu {

enum class StepResult {
    Executed,
    UnsupportedInstruction,
    MemoryFault,
    AlignmentFault,
    ProgramException,
    FloatingPointUnavailable,
    InterruptDelivered,
};

struct GuestMemoryAccessResult;

struct MemoryAccess {
    void* context{};
    bool (*read)(void*, std::uint64_t, std::span<std::uint8_t>) noexcept{};
    bool (*write)(void*, std::uint64_t, std::span<const std::uint8_t>) noexcept{};
    bool (*fetch)(void*, std::uint64_t, std::span<std::uint8_t>) noexcept{};
    bool (*reservation_generation)(void*, std::uint64_t, std::uint64_t&, std::uint64_t&, std::uint16_t&) noexcept{};
    void (*invalidate_translation_page)(void*, std::uint64_t) noexcept{};
    void (*flush_translation_cache)(void*) noexcept{};
    GuestMemoryAccessResult (*last_access_result)(void*) noexcept{};
    void (*clear_last_access_result)(void*) noexcept{};
    memory::MemoryResult (*configure_hashed_page_table)(void*, std::uint32_t) noexcept{};
};

// PowerPC segment-register fields: T=direct-store, Ks/Kp keys, N=execute inhibit.
// disables instruction fetches from the selected 256 MiB segment.
inline constexpr std::uint32_t segment_no_execute_mask = std::uint32_t{1} << 28U;
inline constexpr std::uint32_t segment_key_supervisor_mask = std::uint32_t{1} << 30U;
inline constexpr std::uint32_t segment_key_problem_mask = std::uint32_t{1} << 29U;
inline constexpr std::uint32_t segment_direct_store_mask = std::uint32_t{1} << 31U;
inline constexpr std::uint32_t segment_translation_mask = segment_direct_store_mask; // legacy name
inline constexpr std::uint32_t segment_vsid_mask = 0x00FFFFFFU;

struct SegmentRegisterFields {
    std::uint32_t vsid{};
    bool key_supervisor{};
    bool key_problem{};
    bool no_execute{};
    bool direct_store{};
};

[[nodiscard]] constexpr SegmentRegisterFields decode_segment_register(
    std::uint32_t value) noexcept {
    return {value & segment_vsid_mask,
            (value & segment_key_supervisor_mask) != 0,
            (value & segment_key_problem_mask) != 0,
            (value & segment_no_execute_mask) != 0,
            (value & segment_translation_mask) != 0};
}

// Hashed-page-table hash inputs for 4 KiB PowerPC pages. Full PTE walking
// is implemented by PowerPcHashedPageTable and the memory-bus integration below.
[[nodiscard]] constexpr std::uint32_t segment_page_index(
    std::uint64_t effective_address) noexcept {
    return static_cast<std::uint32_t>((effective_address >> 12U) & 0xFFFFU);
}
[[nodiscard]] constexpr std::uint32_t segment_primary_hash(
    std::uint32_t vsid, std::uint64_t effective_address) noexcept {
    return (vsid & segment_vsid_mask) ^ segment_page_index(effective_address);
}
[[nodiscard]] constexpr std::uint32_t segment_secondary_hash(
    std::uint32_t vsid, std::uint64_t effective_address) noexcept {
    return ~segment_primary_hash(vsid, effective_address);
}

[[nodiscard]] inline bool segment_allows_instruction_fetch(
    const XenonThreadState& state, std::uint64_t effective_address) noexcept {
    const unsigned segment = static_cast<unsigned>((effective_address >> 28U) & 0xFU);
    return !decode_segment_register(state.segment_registers[segment]).no_execute;
}

struct GuestMemoryAccessResult {
    std::uint64_t effective_address{};
    std::size_t length{};
    memory::Access access{memory::Access::Read};
    memory::MemoryResult result{memory::MemoryResult::Unmapped};
    std::uint64_t physical_address{};

    [[nodiscard]] constexpr bool succeeded() const noexcept {
        return result == memory::MemoryResult::Ok;
    }
};

struct AddressSpaceMemoryBus {
    memory::AddressSpace* address_space{};
    memory::PhysicalMemory* physical_memory{};
    XenonThreadState* thread_state{};
    memory::PowerPcHashedPageTable* hashed_page_table{};

    struct HashedTranslationEntry {
        bool valid{};
        std::uint32_t vsid{};
        std::uint64_t effective_page{};
        std::uint64_t configuration_generation{};
        std::uint64_t backing_epoch{};
        std::uint64_t physical_pte_page_generation{};
        memory::PowerPcHashedPageTable::Lookup pte{};
    };
    mutable std::array<HashedTranslationEntry, 64> hashed_translation_cache{};
    mutable std::size_t hashed_translation_cache_next{};
    GuestMemoryAccessResult last_guest_access{};

    [[nodiscard]] GuestMemoryAccessResult last_access() const noexcept {
        return last_guest_access;
    }

    void set_guest_access_result(std::uint64_t effective_address,
                                 std::size_t length, memory::Access access,
                                 memory::MemoryResult result,
                                 std::uint64_t physical_address = 0U) noexcept {
        last_guest_access = {effective_address, length, access, result,
                             physical_address};
    }

    void record_failed_access(std::uint64_t effective_address,
                              std::size_t length,
                              memory::Access access) noexcept {
        last_guest_access = {effective_address, length, access,
                             memory::MemoryResult::Unmapped, 0U};
        if (!physical_memory || length == 0U) return;
        std::size_t completed = 0U;
        while (completed < length) {
            if (completed > std::numeric_limits<std::uint64_t>::max() -
                                effective_address) {
                last_guest_access.effective_address = effective_address;
                last_guest_access.result = memory::MemoryResult::OutOfRange;
                return;
            }
            const auto current = effective_address + completed;
            const auto chunk = (std::min)(length - completed,
                memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current & 0xFFFU));
            const auto translated = translate_detailed(current, chunk, access);
            if (!translated.succeeded()) {
                last_guest_access = translated;
                return;
            }
            const auto physical_result = physical_memory->check_access(
                translated.physical_address, chunk, access);
            if (physical_result != memory::MemoryResult::Ok) {
                last_guest_access = {current, chunk, access, physical_result,
                                     translated.physical_address};
                return;
            }
            completed += chunk;
        }
        // Translation preflight succeeded but the actual operation failed.
        // Preserve a conservative unmapped result rather than inventing a cause.
    }

    [[nodiscard]] memory::MemoryResult configure_htab_from_sdr1(
        std::uint32_t sdr1) noexcept {
        if (!hashed_page_table || !physical_memory)
            return memory::MemoryResult::Unmapped;
        const auto result =
            hashed_page_table->configure_from_sdr1(sdr1, *physical_memory);
        if (result == memory::MemoryResult::Ok)
            flush_hashed_translation_cache();
        return result;
    }

    void invalidate_hashed_translation_page(std::uint64_t effective_address) const noexcept {
        if (!thread_state) return;
        const auto segment = static_cast<unsigned>((effective_address >> 28U) & 0xFU);
        const auto vsid = decode_segment_register(
            thread_state->segment_registers[segment]).vsid;
        const auto page = effective_address & ~std::uint64_t{0xFFFU};
        for (auto& entry : hashed_translation_cache) {
            if (entry.valid && entry.vsid == vsid &&
                entry.effective_page == page)
                entry.valid = false;
        }
    }

    void invalidate_hashed_translation_cache_range(
        std::uint64_t physical_address, std::size_t length) const noexcept {
        if (length == 0U ||
            length > std::numeric_limits<std::uint64_t>::max() - physical_address)
            return;
        const auto end = physical_address + length;
        const auto first_metadata_page =
            physical_address & ~std::uint64_t{0xFFFU};
        const auto last_metadata_page =
            (end - 1U) & ~std::uint64_t{0xFFFU};
        for (auto& entry : hashed_translation_cache) {
            if (!entry.valid) continue;
            // A PTEG search depends on the preceding entries in its 4 KiB
            // metadata page. Mutating any PTE in that page can therefore
            // change the result for cached peers on the same page, while
            // entries backed by other metadata pages remain independent.
            const auto pte_metadata_page =
                entry.pte.pte_address & ~std::uint64_t{0xFFFU};
            if (pte_metadata_page >= first_metadata_page &&
                pte_metadata_page <= last_metadata_page)
                entry.valid = false;
        }
    }

    void flush_hashed_translation_cache() const noexcept {
        for (auto& entry : hashed_translation_cache) entry.valid = false;
        hashed_translation_cache_next = 0U;
    }

    [[nodiscard]] memory::PowerPcHashedPageTable::Lookup lookup_hashed_translation(
        std::uint32_t vsid, std::uint64_t effective_address) const noexcept {
        const auto page = effective_address & ~std::uint64_t{0xFFFU};
        for (auto& entry : hashed_translation_cache) {
            if (!entry.valid || entry.vsid != vsid ||
                entry.effective_page != page)
                continue;
            const auto pte_page_generation =
                physical_memory->mapping_page_generation(entry.pte.pte_address);
            const bool current =
                entry.configuration_generation ==
                    hashed_page_table->configuration_generation() &&
                entry.backing_epoch == physical_memory->backing_epoch() &&
                pte_page_generation.has_value() &&
                *pte_page_generation == entry.physical_pte_page_generation &&
                hashed_page_table->validate_cached_lookup(
                    entry.pte, vsid, effective_address, *physical_memory);
            if (!current) {
                entry.valid = false;
                continue;
            }
            auto result = entry.pte;
            result.physical_address += effective_address & 0xFFFU;
            return result;
        }
        auto result = hashed_page_table->lookup(
            vsid, effective_address, *physical_memory);
        if (result.result == memory::MemoryResult::Ok) {
            auto& slot = hashed_translation_cache[
                hashed_translation_cache_next % hashed_translation_cache.size()];
            auto cached_pte = result;
            cached_pte.physical_address &= ~std::uint64_t{0xFFFU};
            const auto pte_page_generation =
                physical_memory->mapping_page_generation(cached_pte.pte_address);
            if (pte_page_generation) {
                slot = {true, vsid, page,
                        hashed_page_table->configuration_generation(),
                        physical_memory->backing_epoch(),
                        *pte_page_generation, cached_pte};
                hashed_translation_cache_next =
                    (hashed_translation_cache_next + 1U) %
                    hashed_translation_cache.size();
            }
        }
        return result;
    }

    [[nodiscard]] static constexpr bool pte_allows_access(
        std::uint8_t pp, bool key, memory::Access access) noexcept {
        if (pp > 3U) return false;
        if (!key) {
            if (access == memory::Access::Write) return pp != 3U;
            return true;
        }
        if (pp == 0U) return false;
        if (access == memory::Access::Write) return pp == 2U;
        return true;
    }

    // Preserve the guest-side context alongside the low-level translation
    // result. Exception delivery can consume this record without guessing
    // whether a failed bool callback represented a permission or mapping fault.
    [[nodiscard]] GuestMemoryAccessResult translate_detailed(
        std::uint64_t effective_address, std::size_t length,
        memory::Access access, bool update_reference_bits = true) const noexcept {
        const auto translated = translate(
            effective_address, length, access, update_reference_bits);
        return {effective_address, length, access, translated.result,
                translated.physical_address};
    }

    [[nodiscard]] memory::AddressSpace::Translation translate(
        std::uint64_t effective_address, std::size_t length,
        memory::Access access,
        bool update_reference_bits = true) const noexcept {
        if (!physical_memory)
            return {memory::MemoryResult::Unmapped, 0};
        const bool use_hashed_table = hashed_page_table && hashed_page_table->configured();
        if (!address_space && !use_hashed_table)
            return {memory::MemoryResult::Unmapped, 0};
        if (use_hashed_table && !thread_state)
            return {memory::MemoryResult::Unmapped, 0};
        if (thread_state) {
            const unsigned segment =
                static_cast<unsigned>((effective_address >> 28U) & 0xFU);
            const auto fields = decode_segment_register(
                thread_state->segment_registers[segment]);
            if (fields.direct_store) return {memory::MemoryResult::Unmapped, 0};
        }
        if (use_hashed_table) {
            if (length == 0 ||
                length - 1U > std::numeric_limits<std::uint64_t>::max() -
                                  effective_address)
                return {memory::MemoryResult::OutOfRange, 0};
            const bool problem_state = (thread_state->msr & (1ULL << 14U)) != 0;
            std::uint64_t first_physical = 0;
            std::size_t completed = 0;
            while (completed < length) {
                const auto current_ea = effective_address + completed;
                const unsigned current_segment =
                    static_cast<unsigned>((current_ea >> 28U) & 0xFU);
                const auto current_fields = decode_segment_register(
                    thread_state->segment_registers[current_segment]);
                if (current_fields.direct_store)
                    return {memory::MemoryResult::Unmapped, 0};
                if (access == memory::Access::Execute && current_fields.no_execute)
                    return {memory::MemoryResult::PermissionDenied, 0};
                const auto page_remaining = memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current_ea & 0xFFFU);
                const auto chunk = (std::min)(length - completed, page_remaining);

                // Kernel allocations are explicit AddressSpace mappings. Use
                // them for committed guest pages while retaining hashed-HTAB
                // translation for ordinary Xenon virtual mappings.
                if (address_space && address_space->has_page_mapping(
                        current_ea & ~std::uint64_t{0xFFFU})) {
                    const auto mapped = address_space->translate_range(
                        current_ea, chunk, access, *physical_memory);
                    if (mapped.result != memory::MemoryResult::Ok)
                        return mapped;
                    if (completed == 0U) first_physical = mapped.physical_address;
                    else if (mapped.physical_address != first_physical + completed)
                        return {memory::MemoryResult::Unmapped,
                                mapped.physical_address};
                    completed += chunk;
                    continue;
                }

                const bool key = problem_state
                    ? current_fields.key_problem : current_fields.key_supervisor;
                const auto pte = lookup_hashed_translation(
                    current_fields.vsid, current_ea);
                if (pte.result != memory::MemoryResult::Ok)
                    return {pte.result, 0};
                if (!pte_allows_access(pte.pp, key, access))
                    return {memory::MemoryResult::PermissionDenied,
                            pte.physical_address};
                if (completed == 0) first_physical = pte.physical_address;
                else if (pte.physical_address != first_physical + completed)
                    return {memory::MemoryResult::Unmapped,
                            pte.physical_address};
                const auto permission = physical_memory->check_access(
                    pte.physical_address, chunk, access);
                if (permission != memory::MemoryResult::Ok)
                    return {permission, pte.physical_address};
                const auto reference_status = update_reference_bits
                    ? hashed_page_table->mark_access(
                          pte, access, *physical_memory)
                    : hashed_page_table->validate_mark_access(
                          pte, access, *physical_memory);
                if (reference_status != memory::MemoryResult::Ok)
                    return {reference_status, 0};
                completed += chunk;
            }
            return {memory::MemoryResult::Ok, first_physical};
        }
        return address_space->translate_range(
            effective_address, length, access, *physical_memory);
    }

    // A guest access may span virtual pages whose PTEs point at unrelated
    // physical frames. Preflight every page before copying any bytes so a
    // missing/protected later page cannot leave a partially completed store.
    [[nodiscard]] GuestMemoryAccessResult validate_htab_range_detailed(
        std::uint64_t effective_address, std::size_t length,
        memory::Access access) const noexcept {
        if (length == 0)
            return {effective_address, 0U, access, memory::MemoryResult::Ok, 0U};
        if (length - 1U > std::numeric_limits<std::uint64_t>::max() -
                              effective_address)
            return {effective_address, length, access,
                    memory::MemoryResult::OutOfRange, 0U};
        if (!physical_memory || !hashed_page_table ||
            !hashed_page_table->configured() || !thread_state)
            return {effective_address, length, access,
                    memory::MemoryResult::Unmapped, 0U};

        std::size_t completed = 0U;
        std::uint64_t first_physical = 0U;
        while (completed < length) {
            const auto current = effective_address + completed;
            const auto chunk = (std::min)(length - completed,
                memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current & 0xFFFU));
            const auto translated = translate(current, chunk, access, false);
            if (translated.result != memory::MemoryResult::Ok)
                return {current, chunk, access, translated.result,
                        translated.physical_address};
            if (completed == 0U) first_physical = translated.physical_address;
            completed += chunk;
        }
        return {effective_address, length, access,
                memory::MemoryResult::Ok, first_physical};
    }

    [[nodiscard]] bool validate_htab_range(
        std::uint64_t effective_address, std::size_t length,
        memory::Access access) const noexcept {
        return validate_htab_range_detailed(
            effective_address, length, access).succeeded();
    }

    [[nodiscard]] bool read_guest(
        std::uint64_t effective_address, std::span<std::uint8_t> output,
        memory::Access access = memory::Access::Read) noexcept {
        set_guest_access_result(effective_address, output.size(), access,
                                memory::MemoryResult::Ok);
        if (!physical_memory) {
            set_guest_access_result(effective_address, output.size(), access,
                                    memory::MemoryResult::Unmapped);
            return false;
        }
        if (output.empty()) return true;
        if (!hashed_page_table || !hashed_page_table->configured()) {
            struct Chunk { std::uint64_t physical{}; std::size_t offset{}; std::size_t size{}; };
            std::vector<Chunk> chunks;
            std::vector<std::uint8_t> staged;
            try {
                chunks.reserve(output.size() / memory::PhysicalMemory::page_size + 2U);
                staged.resize(output.size());
            } catch (...) {
                set_guest_access_result(effective_address, output.size(), access,
                                        memory::MemoryResult::Unmapped);
                return false;
            }
            std::size_t completed = 0;
            while (completed < output.size()) {
                if (completed > std::numeric_limits<std::uint64_t>::max() -
                                    effective_address) {
                    set_guest_access_result(effective_address, output.size(), access,
                                            memory::MemoryResult::OutOfRange);
                    return false;
                }
                const auto current = effective_address + completed;
                const auto page_remaining = memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current & 0xFFFU);
                const auto chunk_size = (std::min)(output.size() - completed, page_remaining);
                const auto translated = translate(current, chunk_size, access);
                if (translated.result != memory::MemoryResult::Ok) {
                    set_guest_access_result(current, chunk_size, access,
                                            translated.result,
                                            translated.physical_address);
                    return false;
                }
                chunks.push_back({translated.physical_address, completed, chunk_size});
                completed += chunk_size;
            }
            for (const auto& chunk : chunks) {
                const auto result = physical_memory->read(chunk.physical,
                    std::span<std::uint8_t>(staged).subspan(chunk.offset, chunk.size),
                    access);
                if (result != memory::MemoryResult::Ok) {
                    set_guest_access_result(
                        effective_address + chunk.offset, chunk.size, access,
                        result, chunk.physical);
                    return false;
                }
            }
            std::copy(staged.begin(), staged.end(), output.begin());
            return true;
        }
        const auto preflight = validate_htab_range_detailed(
            effective_address, output.size(), access);
        if (!preflight.succeeded()) {
            last_guest_access = preflight;
            return false;
        }
        std::vector<std::uint8_t> staged;
        try {
            staged.resize(output.size());
        } catch (...) {
            set_guest_access_result(effective_address, output.size(), access,
                                    memory::MemoryResult::Unmapped);
            return false;
        }
        std::size_t completed = 0;
        while (completed < output.size()) {
            const auto current = effective_address + completed;
            const auto chunk = (std::min)(output.size() - completed,
                memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current & 0xFFFU));
            const auto translated = translate(current, chunk, access);
            if (translated.result != memory::MemoryResult::Ok) {
                set_guest_access_result(current, chunk, access,
                                        translated.result,
                                        translated.physical_address);
                return false;
            }
            const auto result = physical_memory->read(
                translated.physical_address,
                std::span<std::uint8_t>(staged).subspan(completed, chunk), access);
            if (result != memory::MemoryResult::Ok) {
                set_guest_access_result(current, chunk, access, result,
                                        translated.physical_address);
                return false;
            }
            completed += chunk;
        }
        std::copy(staged.begin(), staged.end(), output.begin());
        return true;
    }

    [[nodiscard]] bool write_guest(
        std::uint64_t effective_address,
        std::span<const std::uint8_t> input) noexcept {
        set_guest_access_result(effective_address, input.size(),
                                memory::Access::Write, memory::MemoryResult::Ok);
        if (!physical_memory) {
            set_guest_access_result(effective_address, input.size(),
                                    memory::Access::Write,
                                    memory::MemoryResult::Unmapped);
            return false;
        }
        if (input.empty()) return true;
        if (!hashed_page_table || !hashed_page_table->configured()) {
            struct Chunk { std::uint64_t physical{}; std::size_t offset{}; std::size_t size{}; };
            std::vector<Chunk> chunks;
            try { chunks.reserve(input.size() / memory::PhysicalMemory::page_size + 2U); }
            catch (...) {
                set_guest_access_result(effective_address, input.size(),
                    memory::Access::Write, memory::MemoryResult::Unmapped);
                return false;
            }
            std::size_t completed = 0;
            while (completed < input.size()) {
                if (completed > std::numeric_limits<std::uint64_t>::max() -
                                    effective_address) {
                    set_guest_access_result(effective_address, input.size(),
                        memory::Access::Write, memory::MemoryResult::OutOfRange);
                    return false;
                }
                const auto current = effective_address + completed;
                const auto page_remaining = memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current & 0xFFFU);
                const auto chunk_size = (std::min)(input.size() - completed, page_remaining);
                const auto translated = translate(current, chunk_size, memory::Access::Write);
                if (translated.result != memory::MemoryResult::Ok) {
                    set_guest_access_result(current, chunk_size,
                        memory::Access::Write, translated.result,
                        translated.physical_address);
                    return false;
                }
                chunks.push_back({translated.physical_address, completed, chunk_size});
                completed += chunk_size;
            }
            // All virtual pages and physical ranges are validated before the
            // first write, so a later-page permission fault cannot partially
            // mutate an earlier physical frame.
            for (const auto& chunk : chunks) {
                const auto result = physical_memory->write(
                    chunk.physical, input.subspan(chunk.offset, chunk.size));
                if (result != memory::MemoryResult::Ok) {
                    set_guest_access_result(effective_address + chunk.offset,
                        chunk.size, memory::Access::Write, result, chunk.physical);
                    return false;
                }
            }
            return true;
        }
        const auto preflight = validate_htab_range_detailed(
            effective_address, input.size(), memory::Access::Write);
        if (!preflight.succeeded()) {
            last_guest_access = preflight;
            return false;
        }
        struct HashedWriteChunk {
            std::uint64_t physical{};
            std::size_t offset{};
            std::size_t size{};
        };
        std::vector<HashedWriteChunk> chunks;
        try {
            chunks.reserve(input.size() / memory::PhysicalMemory::page_size + 2U);
        } catch (...) {
            set_guest_access_result(effective_address, input.size(),
                memory::Access::Write, memory::MemoryResult::Unmapped);
            return false;
        }

        // Complete all translations and R/C metadata updates before changing
        // guest data. A later PTE metadata-write failure must not leave an
        // earlier physical page partially modified.
        std::size_t completed = 0;
        while (completed < input.size()) {
            const auto current = effective_address + completed;
            const auto chunk = (std::min)(input.size() - completed,
                memory::PhysicalMemory::page_size -
                    static_cast<std::size_t>(current & 0xFFFU));
            const auto translated = translate(current, chunk, memory::Access::Write);
            if (translated.result != memory::MemoryResult::Ok) {
                set_guest_access_result(current, chunk,
                    memory::Access::Write, translated.result,
                    translated.physical_address);
                return false;
            }
            chunks.push_back({translated.physical_address, completed, chunk});
            completed += chunk;
        }

        for (const auto& chunk : chunks) {
            const auto result = physical_memory->write(
                chunk.physical, input.subspan(chunk.offset, chunk.size));
            if (result != memory::MemoryResult::Ok) {
                set_guest_access_result(effective_address + chunk.offset,
                    chunk.size, memory::Access::Write, result, chunk.physical);
                return false;
            }
        }
        // Invalidate translations whose PTEG metadata page was modified.
        // A PTE edit can affect peer entries in that same page, but unrelated
        // PTE metadata pages remain valid and retain their cached translations.
        for (const auto& chunk : chunks) {
            // The range helper filters by cached PTE backing page. Calling it
            // for every guest write is safe: ordinary data pages cannot match
            // an HTAB PTE address unless they physically alias HTAB storage.
            // Avoid a separate overlap gate so aliases and boundary writes
            // cannot skip invalidation after the physical store succeeds.
            invalidate_hashed_translation_cache_range(
                chunk.physical, chunk.size);
        }
        return true;
    }

    [[nodiscard]] MemoryAccess callbacks() noexcept {
        return {this,
            +[](void* c, std::uint64_t a, std::span<std::uint8_t> out) noexcept {
                auto& b = *static_cast<AddressSpaceMemoryBus*>(c);
                const bool ok = b.read_guest(a, out, memory::Access::Read);
                return ok;
            },
            +[](void* c, std::uint64_t a, std::span<const std::uint8_t> in) noexcept {
                auto& b = *static_cast<AddressSpaceMemoryBus*>(c);
                const bool ok = b.write_guest(a, in);
                return ok;
            },
            +[](void* c, std::uint64_t a, std::span<std::uint8_t> out) noexcept {
                auto& b = *static_cast<AddressSpaceMemoryBus*>(c);
                const bool allowed = b.thread_state &&
                    segment_allows_instruction_fetch(*b.thread_state, a);
                if (!allowed) {
                    b.last_guest_access = {a, out.size(), memory::Access::Execute,
                        memory::MemoryResult::PermissionDenied, 0U};
                    return false;
                }
                const bool ok = b.read_guest(a, out, memory::Access::Execute);
                return ok;
            },
            +[](void* c, std::uint64_t a, std::uint64_t& physical,
                std::uint64_t& page_epoch, std::uint16_t& generation) noexcept {
                auto& b = *static_cast<AddressSpaceMemoryBus*>(c);
                if (!b.physical_memory) return false;
                const auto translated = b.translate(a, 1U, memory::Access::Read);
                if (translated.result != memory::MemoryResult::Ok) return false;
                const auto token = b.physical_memory->reservation_generation(
                    translated.physical_address);
                if (!token) return false;
                physical = translated.physical_address;
                page_epoch = token->page_epoch;
                generation = token->granule_generation;
                return true;
            },
            +[](void* c, std::uint64_t a) noexcept {
                auto& b = *static_cast<AddressSpaceMemoryBus*>(c);
                if (b.address_space)
                    b.address_space->invalidate_translation_page(a);
                b.invalidate_hashed_translation_page(a);
            },
            +[](void* c) noexcept {
                auto& b = *static_cast<AddressSpaceMemoryBus*>(c);
                if (b.address_space) b.address_space->flush_translation_cache();
                b.flush_hashed_translation_cache();
            },
            +[](void* c) noexcept {
                return static_cast<AddressSpaceMemoryBus*>(c)->last_access();
            },
            +[](void* c) noexcept {
                static_cast<AddressSpaceMemoryBus*>(c)->set_guest_access_result(
                    0U, 0U, memory::Access::Read, memory::MemoryResult::Unmapped);
            },
            +[](void* c, std::uint32_t sdr1) noexcept {
                return static_cast<AddressSpaceMemoryBus*>(c)->configure_htab_from_sdr1(sdr1);
            }};
    }
};

struct DecodedInstruction {
    std::uint32_t raw{};
    std::uint8_t primary_opcode{};
    std::uint8_t rt{};
    std::uint8_t ra{};
    std::uint8_t rb{};
    std::uint16_t xo{};
    std::int16_t immediate{};
    bool record{};
};

[[nodiscard]] constexpr std::uint64_t rotate_left_32(std::uint32_t value, unsigned shift) noexcept {
    shift &= 31U;
    if (shift == 0) return value;
    return static_cast<std::uint32_t>((value << shift) | (value >> (32U - shift)));
}

[[nodiscard]] constexpr std::uint32_t mask32(unsigned begin, unsigned end) noexcept {
    std::uint32_t mask = 0;
    for (unsigned bit = begin & 31U;; bit = (bit + 1U) & 31U) {
        mask |= (std::uint32_t{1} << (31U - bit));
        if (bit == (end & 31U)) break;
    }
    return mask;
}

// Portable high-half multiplication for compilers without a native 128-bit integer
// type (notably MSVC). The 32-bit limbs keep every intermediate in uint64_t.
[[nodiscard]] constexpr std::uint64_t multiply_high_unsigned(
    std::uint64_t lhs, std::uint64_t rhs) noexcept {
    const std::uint64_t lhs_low = static_cast<std::uint32_t>(lhs);
    const std::uint64_t lhs_high = lhs >> 32U;
    const std::uint64_t rhs_low = static_cast<std::uint32_t>(rhs);
    const std::uint64_t rhs_high = rhs >> 32U;
    const std::uint64_t low_product = lhs_low * rhs_low;
    const std::uint64_t middle = lhs_high * rhs_low + (low_product >> 32U);
    const std::uint64_t middle_low = static_cast<std::uint32_t>(middle);
    const std::uint64_t middle_high = middle >> 32U;
    const std::uint64_t cross = middle_low + lhs_low * rhs_high;
    return lhs_high * rhs_high + middle_high + (cross >> 32U);
}

[[nodiscard]] constexpr std::uint64_t multiply_high_signed(
    std::uint64_t lhs, std::uint64_t rhs) noexcept {
    std::uint64_t high = multiply_high_unsigned(lhs, rhs);
    if ((lhs >> 63U) != 0U) high -= rhs;
    if ((rhs >> 63U) != 0U) high -= lhs;
    return high;
}

inline void update_cr0(XenonThreadState& state, std::uint64_t value,
                       std::uint64_t sign_bit) noexcept {
    std::uint8_t field = 0;
    if ((value & sign_bit) != 0) field |= 0x8U;
    else if (value != 0) field |= 0x4U;
    else field |= 0x2U;
    if ((state.xer & (std::uint64_t{1} << 31U)) != 0) field |= 0x1U;
    state.set_condition_field(0, field);
}

// Xenon guest code starts in 32-bit effective-address mode (MSR[SF]=0).
// Keep the architectural 64-bit GPR result, but truncate memory EAs until SF is set.
[[nodiscard]] constexpr std::uint64_t normalize_effective_address(
    const XenonThreadState& state, std::uint64_t address) noexcept {
    constexpr std::uint64_t msr_sf = std::uint64_t{1} << 63U;
    return (state.msr & msr_sf) != 0U
        ? address : static_cast<std::uint32_t>(address);
}

[[nodiscard]] constexpr DecodedInstruction decode(std::uint32_t word) noexcept {
    return {
        word,
        static_cast<std::uint8_t>(word >> 26U),
        static_cast<std::uint8_t>((word >> 21U) & 0x1FU),
        static_cast<std::uint8_t>((word >> 16U) & 0x1FU),
        static_cast<std::uint8_t>((word >> 11U) & 0x1FU),
        static_cast<std::uint16_t>((word >> 1U) & 0x3FFU),
        static_cast<std::int16_t>(word & 0xFFFFU),
        (word & 1U) != 0
    };
}

[[nodiscard]] inline StepResult execute(
    XenonThreadState& state, std::uint32_t instruction,
    std::span<std::uint8_t> memory = {},
    std::uint64_t* fault_address = nullptr,
    const MemoryAccess* bus = nullptr) noexcept {
    const auto d = decode(instruction);
    const auto read_memory = [&](std::uint64_t address, std::span<std::uint8_t> output) noexcept {
        if (bus && bus->read) return bus->read(bus->context, address, output);
        if (address > memory.size() || output.size() > memory.size() - static_cast<std::size_t>(address))
            return false;
        for (std::size_t i = 0; i < output.size(); ++i)
            output[i] = memory[static_cast<std::size_t>(address) + i];
        return true;
    };
    const auto write_memory = [&](std::uint64_t address, std::span<const std::uint8_t> input) noexcept {
        bool written = false;
        if (bus && bus->write) {
            written = bus->write(bus->context, address, input);
        } else {
            if (address > memory.size() || input.size() > memory.size() - static_cast<std::size_t>(address))
                return false;
            for (std::size_t i = 0; i < input.size(); ++i)
                memory[static_cast<std::size_t>(address) + i] = input[i];
            written = true;
        }
        if (written && state.reservation_valid && !input.empty()) {
            const std::uint64_t span = static_cast<std::uint64_t>(input.size() - 1U);
            if (span > std::numeric_limits<std::uint64_t>::max() - address) {
                state.reservation_valid = false; // Conservatively invalidate wrapped ranges.
            } else {
                const std::uint64_t first = address & ~std::uint64_t{31};
                const std::uint64_t last = (address + span) & ~std::uint64_t{31};
                const std::uint64_t reserved_granule = state.reservation_address & ~std::uint64_t{31};
                if (first <= reserved_granule && reserved_granule <= last)
                    state.reservation_valid = false;
            }
        }
        return written;
    };
    std::uint64_t result = 0;
    bool writes_result = false;
    bool record_32bit = false;
    std::uint8_t destination = d.rt;
    bool branch_taken = false;
    std::uint64_t branch_target = 0;
    bool update_base = false;
    std::uint64_t updated_address = 0;

    switch (d.primary_opcode) {
    case 17: { // sc: system-call exception (canonical LEV=0 encoding).
        if (instruction != 0x44000002U)
            return StepResult::UnsupportedInstruction;
        // SRR0 points past the trapping instruction so RFI resumes at
        // the following guest instruction.
        state.srr0 = state.pc + 4U;
        state.srr1 = state.msr;
        state.dar = 0;
        state.exception_vector = 0xC00U;
        state.exception_pending = true;
        state.msr = 0;
        branch_target = 0xC00U;
        branch_taken = true;
        break;
    }
    case 18: { // b
        std::int32_t displacement = static_cast<std::int32_t>(instruction & 0x03FFFFFCU);
        if ((displacement & 0x02000000) != 0) displacement |= static_cast<std::int32_t>(0xFC000000U);
        const bool absolute = (instruction & 2U) != 0;
        const bool link = (instruction & 1U) != 0;
        branch_target = absolute ? static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement))
                                 : static_cast<std::uint64_t>(static_cast<std::int64_t>(state.pc) + displacement);
        if (link) state.lr = state.pc + 4U;
        branch_taken = true;
        break;
    }
    case 16: { // bc
        const unsigned bo = (instruction >> 21U) & 0x1FU;
        const unsigned bi = (instruction >> 16U) & 0x1FU;
        bool condition_ok = (bo & 0x10U) != 0;
        if (!condition_ok) {
            const unsigned cr_bit = (state.cr >> (31U - bi)) & 1U;
            condition_ok = cr_bit == ((bo >> 3U) & 1U);
        }
        bool count_ok = true;
        if ((bo & 0x04U) == 0) {
            --state.ctr;
            count_ok = ((state.ctr != 0) != ((bo & 0x02U) != 0));
        }
        const std::int32_t displacement = static_cast<std::int16_t>(instruction & 0xFFFCU);
        const bool absolute = (instruction & 2U) != 0;
        const bool link = (instruction & 1U) != 0;
        branch_taken = condition_ok && count_ok;
        if (branch_taken) {
            branch_target = absolute ? static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement))
                                     : static_cast<std::uint64_t>(static_cast<std::int64_t>(state.pc) + displacement);
        }
        if (link) state.lr = state.pc + 4U;
        break;
    }
    case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39:
    case 40: case 41: case 42: case 43: case 44: case 45: { // D-form byte/halfword/word loads and stores
        const std::int64_t displacement = d.immediate;
        const std::uint64_t base = d.ra == 0 ? 0 : state.gpr[d.ra];
        const std::uint64_t address = normalize_effective_address(
            state, base + static_cast<std::uint64_t>(displacement));
        const bool word_access = d.primary_opcode == 32 || d.primary_opcode == 33 ||
                                 d.primary_opcode == 36 || d.primary_opcode == 37;
        const bool halfword_access = d.primary_opcode >= 40 && d.primary_opcode <= 45;
        const bool load = d.primary_opcode <= 35 || (d.primary_opcode >= 40 && d.primary_opcode <= 43);
        const bool update = d.primary_opcode == 33 || d.primary_opcode == 35 ||
                            d.primary_opcode == 37 || d.primary_opcode == 39 ||
                            d.primary_opcode == 41 || d.primary_opcode == 43 || d.primary_opcode == 45;
        if (update && d.ra == 0) return StepResult::UnsupportedInstruction;
        if (update && load && d.ra == d.rt) return StepResult::UnsupportedInstruction;
        const std::size_t width = word_access ? 4U : (halfword_access ? 2U : 1U);
        if (width > 1U && (address % width) != 0U) {
            if (fault_address) *fault_address = address;
            return StepResult::AlignmentFault;
        }
        std::array<std::uint8_t, 4> bytes{};
        if (load) {
            if (!read_memory(address, std::span<std::uint8_t>(bytes.data(), width))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
            if (word_access) {
                result = (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                         (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                         (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
            } else if (halfword_access) {
                const std::uint16_t value = static_cast<std::uint16_t>(
                    (static_cast<std::uint16_t>(bytes[0]) << 8U) | bytes[1]);
                result = (d.primary_opcode == 42 || d.primary_opcode == 43)
                    ? static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int16_t>(value)))
                    : value;
            } else {
                result = bytes[0];
            }
            writes_result = true;
        } else {
            if (word_access) {
                const std::uint32_t value = static_cast<std::uint32_t>(state.gpr[d.rt]);
                bytes[0] = static_cast<std::uint8_t>(value >> 24U);
                bytes[1] = static_cast<std::uint8_t>(value >> 16U);
                bytes[2] = static_cast<std::uint8_t>(value >> 8U);
                bytes[3] = static_cast<std::uint8_t>(value);
            } else if (halfword_access) {
                const std::uint16_t value = static_cast<std::uint16_t>(state.gpr[d.rt]);
                bytes[0] = static_cast<std::uint8_t>(value >> 8U);
                bytes[1] = static_cast<std::uint8_t>(value);
            } else {
                bytes[0] = static_cast<std::uint8_t>(state.gpr[d.rt]);
            }
            if (!write_memory(address, std::span<const std::uint8_t>(bytes.data(), width))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
        }
        if (update) { update_base = true; updated_address = address; }
        break;
    }
    case 58: case 62: { // DS-form doubleword loads/stores and sign-extending LWA.
        const unsigned form = instruction & 3U;
        const bool load = d.primary_opcode == 58U;
        const bool update = form == 1U;
        const bool load_word_algebraic = load && form == 2U;
        if ((!load && form > 1U) || (load && form == 3U) ||
            (update && (d.ra == 0U || (load && d.ra == d.rt))))
            return StepResult::UnsupportedInstruction;

        const auto displacement = static_cast<std::int16_t>(instruction & 0xFFFCU);
        const std::uint64_t base = d.ra == 0U ? 0U : state.gpr[d.ra];
        const std::uint64_t address = normalize_effective_address(
            state, base + static_cast<std::uint64_t>(
                static_cast<std::int64_t>(displacement)));
        const std::size_t width = load_word_algebraic ? 4U : 8U;
        if ((address & (width - 1U)) != 0U) {
            if (fault_address) *fault_address = address;
            return StepResult::AlignmentFault;
        }

        std::array<std::uint8_t, 8> bytes{};
        if (load) {
            if (!read_memory(address,
                    std::span<std::uint8_t>(bytes.data(), width))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
            std::uint64_t value = 0U;
            for (std::size_t i = 0; i < width; ++i)
                value = (value << 8U) | bytes[i];
            result = load_word_algebraic
                ? static_cast<std::uint64_t>(static_cast<std::int64_t>(
                    static_cast<std::int32_t>(value)))
                : value;
            writes_result = true;
        } else {
            const std::uint64_t value = state.gpr[d.rt];
            for (std::size_t i = 0; i < width; ++i)
                bytes[i] = static_cast<std::uint8_t>(
                    value >> ((width - 1U - i) * 8U));
            if (!write_memory(address,
                    std::span<const std::uint8_t>(bytes.data(), width))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
        }
        if (update) {
            update_base = true;
            updated_address = address;
        }
        break;
    }
    case 46: case 47: { // lmw/stmw: transfer GPR[RT..31] as big-endian words.
        const std::uint64_t base = d.ra == 0 ? 0U : state.gpr[d.ra];
        const std::uint64_t address = normalize_effective_address(state, base +
            static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate)));
        const std::size_t count = static_cast<std::size_t>(32U - d.rt) * 4U;
        if ((address & 3U) != 0U) {
            if (fault_address) *fault_address = address;
            return StepResult::AlignmentFault;
        }
        std::array<std::uint8_t, 128> bytes{};
        if (d.primary_opcode == 46U) {
            // Stage the complete transfer before changing any guest register.
            if (!read_memory(address, std::span<std::uint8_t>(bytes.data(), count))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
            for (unsigned reg = d.rt; reg < 32U; ++reg) {
                const std::size_t offset = static_cast<std::size_t>(reg - d.rt) * 4U;
                state.gpr[reg] = (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
                    (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
                    (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
                    bytes[offset + 3U];
            }
        } else {
            for (unsigned reg = d.rt; reg < 32U; ++reg) {
                const std::size_t offset = static_cast<std::size_t>(reg - d.rt) * 4U;
                const std::uint32_t value = static_cast<std::uint32_t>(state.gpr[reg]);
                bytes[offset] = static_cast<std::uint8_t>(value >> 24U);
                bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 16U);
                bytes[offset + 2U] = static_cast<std::uint8_t>(value >> 8U);
                bytes[offset + 3U] = static_cast<std::uint8_t>(value);
            }
            if (!write_memory(address, std::span<const std::uint8_t>(bytes.data(), count))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
        }
        break;
    }
    case 8: { // subfic: RT = SIMM - RA; XER[CA] indicates no borrow
        const std::uint64_t lhs = static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate));
        const std::uint64_t rhs = state.gpr[d.ra];
        result = lhs - rhs;
        constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
        state.xer = lhs >= rhs ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
        writes_result = true;
        break;
    }
    case 10: case 11: { // cmpli / cmpi: compare immediate and update selected CR field.
        const unsigned bf = (instruction >> 23U) & 7U;
        const bool is_64bit = ((instruction >> 21U) & 1U) != 0U;
        const std::uint64_t lhs_raw = state.gpr[d.ra];
        const std::uint64_t rhs_raw = d.primary_opcode == 10U
            ? static_cast<std::uint64_t>(instruction & 0xFFFFU)
            : static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate));
        int ordering = 0;
        if (d.primary_opcode == 10U) { // Unsigned compare.
            const std::uint64_t lhs = is_64bit ? lhs_raw
                : static_cast<std::uint32_t>(lhs_raw);
            const std::uint64_t rhs = is_64bit ? rhs_raw
                : static_cast<std::uint32_t>(rhs_raw);
            ordering = lhs < rhs ? -1 : (lhs > rhs ? 1 : 0);
        } else { // Signed compare; L selects 64-bit or sign-extended 32-bit operands.
            const std::int64_t lhs = is_64bit
                ? std::bit_cast<std::int64_t>(lhs_raw)
                : static_cast<std::int64_t>(static_cast<std::int32_t>(lhs_raw));
            const std::int64_t rhs = is_64bit
                ? std::bit_cast<std::int64_t>(rhs_raw)
                : static_cast<std::int64_t>(static_cast<std::int32_t>(rhs_raw));
            ordering = lhs < rhs ? -1 : (lhs > rhs ? 1 : 0);
        }
        std::uint8_t field = ordering < 0 ? 0x8U
            : (ordering > 0 ? 0x4U : 0x2U);
        if ((state.xer & (std::uint64_t{1} << 31U)) != 0U)
            field |= 0x1U;
        state.set_condition_field(bf, field);
        break;
    }
    case 12: case 13: { // addic / addic.
        const std::uint64_t lhs = state.gpr[d.ra];
        const std::uint64_t rhs = static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate));
        result = lhs + rhs;
        const bool carry = result < lhs;
        constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
        state.xer = carry ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
        writes_result = true;
        // ADDIC. updates CR0; ADDIC does not.
        if (d.primary_opcode == 13) update_cr0(state, result, std::uint64_t{1} << 63U);
        break;
    }
    case 24: case 25: case 26: case 27: case 28: case 29: { // immediate logical operations
        const std::uint64_t imm = static_cast<std::uint16_t>(instruction & 0xFFFFU);
        const std::uint64_t shifted_imm = imm << ((d.primary_opcode == 25 ||
                                                   d.primary_opcode == 27 ||
                                                   d.primary_opcode == 29) ? 16U : 0U);
        const std::uint64_t source = state.gpr[d.rt];
        switch (d.primary_opcode) {
        case 24: case 25: // ori / oris
            result = source | shifted_imm;
            break;
        case 26: case 27: // xori / xoris
            result = source ^ shifted_imm;
            break;
        case 28: case 29: // andi. / andis.
            result = source & shifted_imm;
            break;
        default:
            return StepResult::UnsupportedInstruction;
        }
        destination = d.ra;
        writes_result = true;
        // ANDI. and ANDIS. always update CR0; they have no Rc bit.
        if (d.primary_opcode == 28 || d.primary_opcode == 29)
            update_cr0(state, result, std::uint64_t{1} << 63U);
        break;
    }
    case 7: { // mulli: signed low-word multiply by sign-extended immediate
        const std::uint64_t rhs = static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate));
        result = state.gpr[d.ra] * rhs; // Unsigned arithmetic gives the low 64 bits without signed-overflow UB.
        writes_result = true;
        break;
    }
    case 14: // addi: RA=0 denotes literal zero, not GPR[0].
        result = (d.ra == 0 ? 0U : state.gpr[d.ra]) +
                 static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate));
        writes_result = true;
        break;
    case 15: // addis: RA=0 denotes literal zero, not GPR[0].
        result = (d.ra == 0 ? 0U : state.gpr[d.ra]) +
                 (static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate)) << 16U);
        writes_result = true;
        break;
    case 20: { // rlwimi: rotate word then insert selected mask bits into RA.
        const unsigned shift = (instruction >> 11U) & 0x1FU;
        const unsigned mb = (instruction >> 6U) & 0x1FU;
        const unsigned me = (instruction >> 1U) & 0x1FU;
        const std::uint32_t mask = mask32(mb, me);
        const auto rotated = static_cast<std::uint32_t>(rotate_left_32(
            static_cast<std::uint32_t>(state.gpr[d.rt]), shift));
        const auto previous = static_cast<std::uint32_t>(state.gpr[d.ra]);
        result = (previous & ~mask) | (rotated & mask);
        destination = d.ra;
        writes_result = true;
        record_32bit = true;
        break;
    }
    case 21: { // rlwinm
        const unsigned shift = (instruction >> 11U) & 0x1FU;
        const unsigned mb = (instruction >> 6U) & 0x1FU;
        const unsigned me = (instruction >> 1U) & 0x1FU;
        const auto rotated = static_cast<std::uint32_t>(rotate_left_32(
            static_cast<std::uint32_t>(state.gpr[d.rt]), shift));
        result = rotated & mask32(mb, me);
        destination = d.ra;
        writes_result = true;
        record_32bit = true;
        break;
    }
    case 23: { // rlwnm: rotate word by RB[0:4], then apply a wrapping mask.
        const unsigned shift = static_cast<unsigned>(state.gpr[d.rb] & 0x1FU);
        const unsigned mb = (instruction >> 6U) & 0x1FU;
        const unsigned me = (instruction >> 1U) & 0x1FU;
        const auto rotated = static_cast<std::uint32_t>(rotate_left_32(
            static_cast<std::uint32_t>(state.gpr[d.rt]), shift));
        result = rotated & mask32(mb, me);
        destination = d.ra;
        writes_result = true;
        record_32bit = true;
        break;
    }
    case 19: {
        if (d.xo == 0U) { // mcrf: copy one CR field to another.
            const unsigned bf = (instruction >> 23U) & 7U;
            const unsigned bfa = (instruction >> 18U) & 7U;
            state.set_condition_field(bf, state.condition_field(bfa));
            break;
        }
        if (d.xo == 257U || d.xo == 129U || d.xo == 289U ||
            d.xo == 225U || d.xo == 33U || d.xo == 449U ||
            d.xo == 417U || d.xo == 193U) { // CR logical bit operations.
            const unsigned bt = (instruction >> 21U) & 0x1FU;
            const unsigned ba = (instruction >> 16U) & 0x1FU;
            const unsigned bb = (instruction >> 11U) & 0x1FU;
            const auto cr_bit = [&state](unsigned bit) noexcept {
                return (state.cr >> (31U - bit)) & 1U;
            };
            const unsigned a = cr_bit(ba), b = cr_bit(bb);
            unsigned value = 0;
            switch (d.xo) {
            case 257: value = a & b; break;          // crand
            case 129: value = a & (b ^ 1U); break;   // crandc
            case 289: value = a ^ b ^ 1U; break;     // creqv
            case 225: value = (a & b) ^ 1U; break;   // crnand
            case 33:  value = (a | b) ^ 1U; break;   // crnor
            case 449: value = a | b; break;          // cror
            case 417: value = a | (b ^ 1U); break;   // crorc
            case 193: value = a ^ b; break;          // crxor
            default: break;
            }
            const std::uint32_t mask = std::uint32_t{1} << (31U - bt);
            state.cr = (state.cr & ~mask) | (static_cast<std::uint32_t>(value) << (31U - bt));
            break;
        }
        if (d.xo == 150U) { // isync: instruction-stream synchronization barrier.
            std::atomic_thread_fence(std::memory_order_acquire);
            break;
        }
        if (d.xo == 528U) { // bcctr: conditional branch to CTR (CTR is not decremented).
            const unsigned bo = (instruction >> 21U) & 0x1FU;
            const unsigned bi = (instruction >> 16U) & 0x1FU;
            // The architecture requires BO[2] = 1 for BCCTR; CTR is the target.
            if ((bo & 0x04U) == 0) return StepResult::UnsupportedInstruction;
            bool condition_ok = (bo & 0x10U) != 0;
            if (!condition_ok) {
                const unsigned cr_bit = (state.cr >> (31U - bi)) & 1U;
                condition_ok = cr_bit == ((bo >> 3U) & 1U);
            }
            if (condition_ok) {
                branch_target = state.ctr & ~std::uint64_t{3};
                branch_taken = true;
            }
            if ((instruction & 1U) != 0) state.lr = state.pc + 4U;
            break;
        }
        if (d.xo == 16U) { // bclr: conditional branch to LR.
            const unsigned bo = (instruction >> 21U) & 0x1FU;
            const unsigned bi = (instruction >> 16U) & 0x1FU;
            bool condition_ok = (bo & 0x10U) != 0;
            if (!condition_ok) {
                const unsigned cr_bit = (state.cr >> (31U - bi)) & 1U;
                condition_ok = cr_bit == ((bo >> 3U) & 1U);
            }
            bool count_ok = true;
            if ((bo & 0x04U) == 0) {
                --state.ctr;
                count_ok = ((state.ctr != 0) != ((bo & 0x02U) != 0));
            }
            if (condition_ok && count_ok) {
                branch_target = state.lr & ~std::uint64_t{3};
                branch_taken = true;
            }
            if ((instruction & 1U) != 0) state.lr = state.pc + 4U;
            break;
        }
        // XL-form privileged return from interrupt (RFI), XO=50.
        if (d.xo != 50U) return StepResult::UnsupportedInstruction;
        // RFI is privileged: problem-state execution raises a program
        // exception and must not restore SRR0/SRR1.
        if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
            return StepResult::ProgramException;
        branch_target = state.srr0;
        state.msr = state.srr1;
        state.clear_exception();
        branch_taken = true;
        break;
    }
    case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55: { // lfs/lfd/stfs/stfd D-form.
        constexpr std::uint64_t msr_fp = std::uint64_t{1} << 13U;
        if ((state.msr & msr_fp) == 0U) return StepResult::FloatingPointUnavailable;
        const bool single = d.primary_opcode == 48 || d.primary_opcode == 49 ||
                            d.primary_opcode == 52 || d.primary_opcode == 53;
        const bool load = d.primary_opcode <= 51;
        const bool update = (d.primary_opcode & 1U) != 0;
        if (update && d.ra == 0) return StepResult::UnsupportedInstruction;
        const std::uint64_t address = (d.ra == 0 ? 0 : state.gpr[d.ra]) +
            static_cast<std::uint64_t>(static_cast<std::int64_t>(d.immediate));
        const std::size_t width = single ? 4U : 8U;
        if ((address & (width - 1U)) != 0U) {
            if (fault_address) *fault_address = address;
            return StepResult::AlignmentFault;
        }
        std::array<std::uint8_t, 8> bytes{};
        if (load && !read_memory(address, std::span<std::uint8_t>(bytes.data(), width))) {
            if (fault_address) *fault_address = address;
            return StepResult::MemoryFault;
        }
        std::uint64_t raw = 0;
        if (load) {
            for (std::size_t n = 0; n < width; ++n) raw = (raw << 8U) | bytes[n];
        }
        if (load) {
            if (single) {
                const float f = std::bit_cast<float>(static_cast<std::uint32_t>(raw));
                state.fpr[d.rt] = std::bit_cast<std::uint64_t>(static_cast<double>(f));
            } else {
                state.fpr[d.rt] = raw;
            }
        } else {
            if (single) raw = std::bit_cast<std::uint32_t>(
                static_cast<float>(std::bit_cast<double>(state.fpr[d.rt])));
            else raw = state.fpr[d.rt];
            for (std::size_t n = 0; n < width; ++n)
                bytes[n] = static_cast<std::uint8_t>(raw >> ((width - 1U - n) * 8U));
            if (!write_memory(address, std::span<const std::uint8_t>(bytes.data(), width))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
        }
        if (update) state.gpr[d.ra] = address;
        break;
    }
    case 59: { // Single-precision FPU arithmetic (A-form).
        constexpr std::uint64_t msr_fp = std::uint64_t{1} << 13U;
        if ((state.msr & msr_fp) == 0U) return StepResult::FloatingPointUnavailable;
        const double a64 = std::bit_cast<double>(state.fpr[d.ra]);
        const double b64 = std::bit_cast<double>(state.fpr[d.rb]);
        const float a = static_cast<float>(a64);
        const float b = static_cast<float>(b64);
        const unsigned fp_xo = (instruction >> 1U) & 0x1FU;
        float value = 0.0F;
        switch (fp_xo) {
        case 18: value = a / b; break; // fdivs
        case 20: value = a - b; break; // fsubs
        case 22: value = std::sqrt(a); break; // fsqrts
        case 21: value = a + b; break; // fadds
        case 25: { // fmuls: FRC is encoded separately from FRB.
            const unsigned frc = (instruction >> 6U) & 0x1FU;
            value = a * static_cast<float>(std::bit_cast<double>(state.fpr[frc]));
            break;
        }
        case 28: case 29: case 30: case 31: {
            const unsigned frc = (instruction >> 6U) & 0x1FU;
            const float c = static_cast<float>(std::bit_cast<double>(state.fpr[frc]));
            const float product_addend = fp_xo == 28U || fp_xo == 30U ? -b : b;
            value = std::fma(a, c, product_addend);
            if (fp_xo == 30U || fp_xo == 31U) value = -value;
            break;
        }
        default: return StepResult::UnsupportedInstruction;
        }
        const double rounded = static_cast<double>(value);
        if (std::isnan(value) && !std::isnan(a) && !std::isnan(b))
            state.fpscr |= 0xA0000000U; // FX | VX
        if (std::isinf(value) && std::isfinite(a) && std::isfinite(b))
            state.fpscr |= 0x90000000U; // FX | OX
        if (fp_xo == 18U && b == 0.0F && a != 0.0F)
            state.fpscr |= 0x84000000U; // FX | ZX
        state.fpr[d.rt] = std::bit_cast<std::uint64_t>(rounded);
        if ((instruction & 1U) != 0)
            state.set_condition_field(1, static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
        break;
    }
    case 63: { // Floating-point arithmetic, compare, and conversion subset.
        constexpr std::uint64_t msr_fp = std::uint64_t{1} << 13U;
        if ((state.msr & msr_fp) == 0U) return StepResult::FloatingPointUnavailable;
        const double a = std::bit_cast<double>(state.fpr[d.ra]);
        const double b = std::bit_cast<double>(state.fpr[d.rb]);
        const unsigned fp_xo = (instruction >> 1U) & 0x1FU;
        if (d.xo == 38U || d.xo == 70U) { // mtfsb1 / mtfsb0
            const unsigned bit = (instruction >> 21U) & 0x1FU;
            const std::uint32_t mask = std::uint32_t{1} << (31U - bit);
            if (d.xo == 38U) state.fpscr |= mask;
            else state.fpscr &= ~mask;
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 134U) { // mtfsfi: write an immediate into one FPSCR field.
            const unsigned bf = (instruction >> 23U) & 7U;
            const unsigned immediate = (instruction >> 12U) & 0xFU;
            const unsigned shift = 28U - bf * 4U;
            const std::uint32_t mask = 0xFU << shift;
            state.fpscr = (state.fpscr & ~mask) |
                (static_cast<std::uint32_t>(immediate) << shift);
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 64U) { // mcrfs: copy an FPSCR field into a CR field.
            const unsigned bf = (instruction >> 23U) & 7U;
            const unsigned bfa = (instruction >> 18U) & 7U;
            const unsigned shift = 28U - bfa * 4U;
            const auto field = static_cast<std::uint8_t>(
                (state.fpscr >> shift) & 0xFU);
            state.set_condition_field(bf, field);
            break;
        }
        if (d.xo == 583U) { // mffs
            state.fpr[d.rt] = static_cast<std::uint64_t>(state.fpscr);
            if ((instruction & 1U) != 0)
                state.set_condition_field(1, static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 711U) { // mtfsf
            const unsigned field_mask = (instruction >> 17U) & 0xFFU;
            const auto source = static_cast<std::uint32_t>(state.fpr[d.rb]);
            for (unsigned field = 0; field < 8; ++field) {
                if ((field_mask & (1U << (7U - field))) == 0U) continue;
                const unsigned shift = 28U - field * 4U;
                const std::uint32_t mask = 0xFU << shift;
                state.fpscr = (state.fpscr & ~mask) | (source & mask);
            }
            if ((instruction & 1U) != 0)
                state.set_condition_field(1, static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 0U || d.xo == 32U) { // fcmpu / fcmpo.
            const unsigned bf = (instruction >> 23U) & 7U;
            const bool unordered = std::isnan(a) || std::isnan(b);
            const std::uint8_t field = unordered ? 0x1U
                : (a < b ? 0x8U : (a > b ? 0x4U : 0x2U));
            state.set_condition_field(bf, field);
            if (unordered) {
                state.fpscr |= (1U << 3U); // VXSNAN/VXVC summary subset.
                if (d.xo == 32U) {
                    // Ordered compare raises the invalid ordered-compare cause.
                    state.fpscr |= 0xA0000080U; // FX | VX | VXVC.
                }
            }
            break;
        }
        if (d.xo == 846U) { // fcfid: convert signed 64-bit integer in FPR to double.
            const auto integer = std::bit_cast<std::int64_t>(state.fpr[d.rb]);
            const double converted = static_cast<double>(integer);
            state.fpr[d.rt] = std::bit_cast<std::uint64_t>(converted);
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 814U || d.xo == 815U) { // fctid / fctidz.
            const double source = std::bit_cast<double>(state.fpr[d.rb]);
            constexpr double int64_min = -9223372036854775808.0;
            constexpr double int64_limit = 9223372036854775808.0;
            std::uint64_t converted = 0x8000000000000000ULL;
            if (std::isfinite(source) &&
                source >= int64_min && source < int64_limit) {
                double rounded = std::trunc(source);
                if (d.xo == 814U) {
                    switch (state.fpscr & 3U) {
                    case 0U: {
                        const double lower = std::floor(source);
                        const double fraction = source - lower;
                        if (fraction < 0.5) rounded = lower;
                        else if (fraction > 0.5) rounded = lower + 1.0;
                        else rounded = std::fmod(lower, 2.0) == 0.0
                            ? lower : lower + 1.0;
                        break;
                    }
                    case 1U: rounded = std::trunc(source); break;
                    case 2U: rounded = std::ceil(source); break;
                    case 3U: rounded = std::floor(source); break;
                    }
                }
                if (rounded >= int64_min && rounded < int64_limit)
                    converted = static_cast<std::uint64_t>(
                        static_cast<std::int64_t>(rounded));
            }
            state.fpr[d.rt] = converted;
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 14U || d.xo == 15U) { // fctiw / fctiwz.
            const double source = std::bit_cast<double>(state.fpr[d.rb]);
            constexpr std::uint64_t integer_word_prefix = 0xFFF8000000000000ULL;
            constexpr std::uint64_t integer_indefinite =
                integer_word_prefix | 0x80000000ULL;
            std::uint64_t converted = integer_indefinite;
            if (std::isfinite(source) &&
                source >= -2147483648.0 && source < 2147483648.0) {
                double rounded = std::trunc(source);
                if (d.xo == 14U) {
                    // FPSCR[RN]: nearest-even, toward zero, +infinity, -infinity.
                    switch (state.fpscr & 3U) {
                    case 0U: {
                        const double lower = std::floor(source);
                        const double fraction = source - lower;
                        if (fraction < 0.5) rounded = lower;
                        else if (fraction > 0.5) rounded = lower + 1.0;
                        else rounded = std::fmod(lower, 2.0) == 0.0
                            ? lower : lower + 1.0;
                        break;
                    }
                    case 1U: rounded = std::trunc(source); break;
                    case 2U: rounded = std::ceil(source); break;
                    case 3U: rounded = std::floor(source); break;
                    }
                }
                if (rounded >= -2147483648.0 && rounded < 2147483648.0) {
                    const auto integer = static_cast<std::int32_t>(rounded);
                    converted = integer_word_prefix |
                        static_cast<std::uint32_t>(integer);
                }
            }
            state.fpr[d.rt] = converted;
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 392U || d.xo == 424U ||
            d.xo == 456U || d.xo == 488U) { // frin / friz / frip / frim.
            const double source = std::bit_cast<double>(state.fpr[d.rb]);
            double rounded = source;
            if (std::isfinite(source)) {
                if (d.xo == 424U) rounded = std::trunc(source);
                else if (d.xo == 456U) rounded = std::ceil(source);
                else if (d.xo == 488U) rounded = std::floor(source);
                else {
                    // FRIN is round-to-nearest with halfway cases away from
                    // zero; unlike FCTID/FCTIW, it does not use FPSCR[RN].
                    rounded = std::round(source);
                }
            }
            state.fpr[d.rt] = std::bit_cast<std::uint64_t>(rounded);
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        if (d.xo == 24U || d.xo == 26U) { // fres / frsqrte estimate operations.
            const float input = static_cast<float>(a);
            const float estimate = d.xo == 24U
                ? (1.0F / input)
                : (1.0F / std::sqrt(input));
            state.fpr[d.rt] = std::bit_cast<std::uint64_t>(
                static_cast<double>(estimate));
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        // Unary X-form operations use the full 10-bit XO, not the
        // five-bit A-form arithmetic XO field.
        if (d.xo == 40U || d.xo == 72U ||
            d.xo == 136U || d.xo == 264U) {
            double unary = a;
            if (d.xo == 40U) unary = -a;                 // fneg
            else if (d.xo == 72U) unary = a;             // fmr
            else if (d.xo == 136U) unary = -std::fabs(a); // fnabs
            else unary = std::fabs(a);                  // fabs
            state.fpr[d.rt] = std::bit_cast<std::uint64_t>(unary);
            if ((instruction & 1U) != 0)
                state.set_condition_field(1,
                    static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
            break;
        }
        double value = 0.0;
        switch (fp_xo) {
        case 12: value = static_cast<double>(static_cast<float>(a)); break; // frsp
        case 18: value = a / b; break; // fdiv
        case 22: value = std::sqrt(a); break; // fsqrt
        case 20: value = a - b; break; // fsub
        case 21: value = a + b; break; // fadd
        case 25: { const unsigned frc = (instruction >> 6U) & 0x1FU;
            value = a * std::bit_cast<double>(state.fpr[frc]); break; } // fmul
        case 28: case 29: case 30: case 31: {
            const unsigned frc = (instruction >> 6U) & 0x1FU;
            const double c = std::bit_cast<double>(state.fpr[frc]);
            const double addend = fp_xo == 28U || fp_xo == 30U ? -b : b;
            value = std::fma(a, c, addend);
            if (fp_xo == 30U || fp_xo == 31U) value = -value;
            break;
        }
        case 23: { // fsel: select FRB for nonnegative FRA, otherwise FRC.
            const unsigned frc = (instruction >> 6U) & 0x1FU;
            value = a >= 0.0 ? b : std::bit_cast<double>(state.fpr[frc]);
            break;
        }
        default: return StepResult::UnsupportedInstruction;
        }
        // Sticky FPSCR summary and primary exception classes.
        if (std::isnan(value) && !std::isnan(a) && !std::isnan(b))
            state.fpscr |= 0xA0000000U; // FX | VX
        if (std::isinf(value) && std::isfinite(a) && std::isfinite(b))
            state.fpscr |= 0x90000000U; // FX | OX
        if (value == 0.0 && a != 0.0 && b != 0.0 &&
            std::isfinite(a) && std::isfinite(b))
            state.fpscr |= 0x88000000U; // FX | UX
        if (fp_xo == 18U && b == 0.0 && a != 0.0)
            state.fpscr |= 0x84000000U; // FX | ZX
        state.fpr[d.rt] = std::bit_cast<std::uint64_t>(value);
        // Floating-point Rc copies FPSCR[0:3] into CR1.
        if ((instruction & 1U) != 0)
            state.set_condition_field(1, static_cast<std::uint8_t>((state.fpscr >> 28U) & 0xFU));
        break;
    }
    case 4: { // VMX/AltiVec three-register arithmetic subset.
        const unsigned vd = d.rt, va = d.ra, vb = d.rb;
        auto& out = state.vr[vd];
        const auto& a = state.vr[va];
        const auto& b = state.vr[vb];
        // VA-form instructions use a six-bit XO and a third vector operand.
        // vsel selects each result bit from VA or VB using the corresponding VC bit.
        const unsigned va_xo = instruction & 0x3FU;
        if (va_xo == 42U) { // vsel
            const unsigned vc = (instruction >> 6U) & 0x1FU;
            const auto& c = state.vr[vc];
            for (unsigned lane = 0; lane < 4; ++lane)
                out.lane[lane] = (a.lane[lane] & ~c.lane[lane]) |
                                 (b.lane[lane] & c.lane[lane]);
            break;
        }
        if (va_xo == 43U) { // vperm
            const unsigned vc = (instruction >> 6U) & 0x1FU;
            const auto& control = state.vr[vc];
            std::array<std::uint8_t,16> source_a{}, source_b{}, selectors{}, result{};
            for (unsigned lane = 0; lane < 4; ++lane) {
                for (unsigned byte = 0; byte < 4; ++byte) {
                    const unsigned shift = 24U - byte * 8U;
                    source_a[lane * 4U + byte] =
                        static_cast<std::uint8_t>(a.lane[lane] >> shift);
                    source_b[lane * 4U + byte] =
                        static_cast<std::uint8_t>(b.lane[lane] >> shift);
                    selectors[lane * 4U + byte] =
                        static_cast<std::uint8_t>(control.lane[lane] >> shift);
                }
            }
            for (unsigned byte = 0; byte < 16; ++byte) {
                const unsigned selector = selectors[byte] & 0x1FU;
                result[byte] = selector < 16U
                    ? source_a[selector] : source_b[selector - 16U];
            }
            for (unsigned lane = 0; lane < 4; ++lane) {
                const unsigned offset = lane * 4U;
                out.lane[lane] =
                    (std::uint32_t(result[offset]) << 24U) |
                    (std::uint32_t(result[offset + 1U]) << 16U) |
                    (std::uint32_t(result[offset + 2U]) << 8U) |
                    std::uint32_t(result[offset + 3U]);
            }
            break;
        }
        // VX-form VMX encodings carry an 11-bit extended opcode including bit 0.
        const unsigned xo = instruction & 0x7FFU;
        if (xo == 1540U) { // mfvscr: right-justify VSCR in the destination vector.
            out.lane.fill(0U);
            out.lane[3] = state.vscr;
            break;
        } else if (xo == 1604U) { // mtvscr: only SAT and NJ are architecturally defined.
            state.vscr = b.lane[3] & 0x00010001U;
            break;
        } else if (xo == 512U || xo == 1536U ||
                   xo == 768U || xo == 1792U) {
            // Saturating byte arithmetic. VMX elements are stored in
            // big-endian byte order within each 32-bit lane.
            bool saturated_any = false;
            for (unsigned lane = 0; lane < 4; ++lane) {
                std::uint32_t packed = 0;
                for (unsigned byte = 0; byte < 4; ++byte) {
                    const unsigned shift = 24U - byte * 8U;
                    const unsigned lhs_u = (a.lane[lane] >> shift) & 0xFFU;
                    const unsigned rhs_u = (b.lane[lane] >> shift) & 0xFFU;
                    unsigned result = 0;
                    if (xo == 512U) {
                        const unsigned wide = lhs_u + rhs_u;
                        saturated_any |= wide > 0xFFU;
                        result = wide > 0xFFU ? 0xFFU : wide;
                    } else if (xo == 1536U) {
                        saturated_any |= lhs_u < rhs_u;
                        result = lhs_u < rhs_u ? 0U : lhs_u - rhs_u;
                    } else {
                        const auto lhs = std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(lhs_u));
                        const auto rhs = std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(rhs_u));
                        const int wide = xo == 768U
                            ? static_cast<int>(lhs) + static_cast<int>(rhs)
                            : static_cast<int>(lhs) - static_cast<int>(rhs);
                        saturated_any |= wide > 127 || wide < -128;
                        const int clamped = wide > 127 ? 127 : (wide < -128 ? -128 : wide);
                        result = static_cast<std::uint8_t>(static_cast<std::int8_t>(clamped));
                    }
                    packed |= (result & 0xFFU) << shift;
                }
                out.lane[lane] = packed;
            }
            if (saturated_any) state.vscr |= 0x1U; // VSCR[SAT] is sticky.
        } else if (xo == 0U || xo == 1024U) { // vaddubm / vsububm
            for (unsigned lane = 0; lane < 4; ++lane) {
                std::uint32_t value = 0;
                for (unsigned byte = 0; byte < 4; ++byte) {
                    const unsigned shift = 24U - byte * 8U;
                    const unsigned x = (a.lane[lane] >> shift) & 0xFFU;
                    const unsigned y = (b.lane[lane] >> shift) & 0xFFU;
                    const unsigned z = xo == 0U ? x + y : x - y;
                    value |= (z & 0xFFU) << shift;
                }
                out.lane[lane] = value;
            }
        } else if (xo == 64U || xo == 1088U) { // vadduhm / vsubuhm
            for (unsigned lane = 0; lane < 4; ++lane) {
                const std::uint32_t x = a.lane[lane], y = b.lane[lane];
                const std::uint32_t hi = xo == 64U
                    ? (((x >> 16U) + (y >> 16U)) & 0xFFFFU)
                    : (((x >> 16U) - (y >> 16U)) & 0xFFFFU);
                const std::uint32_t lo = xo == 64U
                    ? (((x & 0xFFFFU) + (y & 0xFFFFU)) & 0xFFFFU)
                    : (((x & 0xFFFFU) - (y & 0xFFFFU)) & 0xFFFFU);
                out.lane[lane] = (hi << 16U) | lo;
            }
        } else if (xo == 576U || xo == 1600U) { // vadduhs / vsubuhs
            bool saturated_any = false;
            for (unsigned lane = 0; lane < 4; ++lane) {
                std::uint32_t packed = 0;
                for (unsigned half = 0; half < 2; ++half) {
                    const unsigned shift = 16U - half * 16U;
                    const std::uint32_t lhs = (a.lane[lane] >> shift) & 0xFFFFU;
                    const std::uint32_t rhs = (b.lane[lane] >> shift) & 0xFFFFU;
                    std::uint32_t value = 0;
                    if (xo == 576U) {
                        const std::uint32_t wide = lhs + rhs;
                        saturated_any |= wide > 0xFFFFU;
                        value = wide > 0xFFFFU ? 0xFFFFU : wide;
                    } else {
                        saturated_any |= lhs < rhs;
                        value = lhs < rhs ? 0U : lhs - rhs;
                    }
                    packed |= value << shift;
                }
                out.lane[lane] = packed;
            }
            if (saturated_any) state.vscr |= 0x1U;
        } else if (xo == 832U || xo == 1856U) { // vaddshs / vsubshs
            bool saturated_any = false;
            for (unsigned lane = 0; lane < 4; ++lane) {
                std::uint32_t packed = 0;
                for (unsigned half = 0; half < 2; ++half) {
                    const unsigned shift = 16U - half * 16U;
                    const auto lhs = std::bit_cast<std::int16_t>(
                        static_cast<std::uint16_t>(a.lane[lane] >> shift));
                    const auto rhs = std::bit_cast<std::int16_t>(
                        static_cast<std::uint16_t>(b.lane[lane] >> shift));
                    const std::int32_t wide = xo == 832U
                        ? static_cast<std::int32_t>(lhs) + rhs
                        : static_cast<std::int32_t>(lhs) - rhs;
                    saturated_any |= wide > 32767 || wide < -32768;
                    const std::int32_t saturated = wide > 32767 ? 32767
                        : (wide < -32768 ? -32768 : wide);
                    const auto value = std::bit_cast<std::uint16_t>(
                        static_cast<std::int16_t>(saturated));
                    packed |= static_cast<std::uint32_t>(value) << shift;
                }
                out.lane[lane] = packed;
            }
            if (saturated_any) state.vscr |= 0x1U;
        } else if (xo == 640U || xo == 1664U) { // vadduws / vsubuws
            bool saturated_any = false;
            for (unsigned lane = 0; lane < 4; ++lane) {
                const std::uint64_t lhs = a.lane[lane];
                const std::uint64_t rhs = b.lane[lane];
                if (xo == 640U) {
                    const std::uint64_t wide = lhs + rhs;
                    saturated_any |= wide > UINT32_MAX;
                    out.lane[lane] = wide > UINT32_MAX
                        ? UINT32_MAX : static_cast<std::uint32_t>(wide);
                } else {
                    saturated_any |= lhs < rhs;
                    out.lane[lane] = lhs < rhs ? 0U
                        : static_cast<std::uint32_t>(lhs - rhs);
                }
            }
            if (saturated_any) state.vscr |= 0x1U;
        } else if (xo == 896U || xo == 1920U) { // vaddsws / vsubsws
            bool saturated_any = false;
            for (unsigned lane = 0; lane < 4; ++lane) {
                const auto lhs = std::bit_cast<std::int32_t>(a.lane[lane]);
                const auto rhs = std::bit_cast<std::int32_t>(b.lane[lane]);
                const std::int64_t wide = xo == 896U
                    ? static_cast<std::int64_t>(lhs) + rhs
                    : static_cast<std::int64_t>(lhs) - rhs;
                saturated_any |= wide > INT32_MAX || wide < INT32_MIN;
                const auto value = wide > INT32_MAX ? INT32_MAX
                    : (wide < INT32_MIN ? INT32_MIN : static_cast<std::int32_t>(wide));
                out.lane[lane] = std::bit_cast<std::uint32_t>(value);
            }
            if (saturated_any) state.vscr |= 0x1U;
        } else if (xo == 128U || xo == 1152U) { // vadduwm / vsubuwm
            for (unsigned lane = 0; lane < 4; ++lane)
                out.lane[lane] = xo == 128U ? a.lane[lane] + b.lane[lane]
                                            : a.lane[lane] - b.lane[lane];
        } else if (xo == 10U || xo == 74U) { // vaddfp / vsubfp
            for (unsigned lane = 0; lane < 4; ++lane) {
                const float x = std::bit_cast<float>(a.lane[lane]);
                const float y = std::bit_cast<float>(b.lane[lane]);
                out.lane[lane] = std::bit_cast<std::uint32_t>(
                    xo == 10U ? x + y : x - y);
            }
        } else if (xo == 524U || xo == 588U || xo == 652U) {
            // vspltb / vsplth / vspltw select one element from VA and
            // broadcast it across the destination vector.
            const unsigned width = xo == 524U ? 8U : (xo == 588U ? 16U : 32U);
            const unsigned element_count = 128U / width;
            const unsigned index = d.rb & (element_count - 1U);
            std::array<std::uint8_t,16> source{};
            for (unsigned lane = 0; lane < 4; ++lane) {
                const auto word = a.lane[lane];
                for (unsigned byte = 0; byte < 4; ++byte)
                    source[lane * 4U + byte] =
                        static_cast<std::uint8_t>(word >> (24U - byte * 8U));
            }
            std::uint32_t packed = 0;
            if (width == 8U) {
                packed = static_cast<std::uint32_t>(source[index]) * 0x01010101U;
            } else if (width == 16U) {
                const unsigned offset = index * 2U;
                const auto value = (static_cast<std::uint32_t>(source[offset]) << 8U) |
                                   source[offset + 1U];
                packed = (value << 16U) | value;
            } else {
                const unsigned offset = index * 4U;
                packed = (static_cast<std::uint32_t>(source[offset]) << 24U) |
                         (static_cast<std::uint32_t>(source[offset + 1U]) << 16U) |
                         (static_cast<std::uint32_t>(source[offset + 2U]) << 8U) |
                         source[offset + 3U];
            }
            out.lane.fill(packed);
        } else if (xo == 780U || xo == 844U || xo == 908U) {
            // vspltisb / vspltish / vspltisw: sign-extend SIMM5 and
            // broadcast it to every byte, halfword, or word element.
            const unsigned width = xo == 780U ? 8U : (xo == 844U ? 16U : 32U);
            const std::int32_t immediate = static_cast<std::int32_t>(
                static_cast<std::int8_t>((d.ra & 0x10U) != 0U
                    ? (d.ra | 0xE0U) : d.ra));
            const std::uint32_t element_mask = width == 32U
                ? 0xFFFFFFFFU : ((std::uint32_t{1} << width) - 1U);
            const std::uint32_t value =
                static_cast<std::uint32_t>(immediate) & element_mask;
            std::uint32_t packed = value;
            if (width == 8U) packed *= 0x01010101U;
            else if (width == 16U) packed = (value << 16U) | value;
            out.lane.fill(packed);
        } else if ((xo & ~1U) == 198U || (xo & ~1U) == 454U ||
                   (xo & ~1U) == 710U) {
            // vcmpeqfp / vcmpgefp / vcmpgtfp; XO bit 0 is the record bit.
            // Unordered NaN comparisons are false.
            const unsigned compare_xo = xo & ~1U;
            bool all_true = true;
            bool all_false = true;
            for (unsigned lane = 0; lane < 4; ++lane) {
                const float lhs = std::bit_cast<float>(a.lane[lane]);
                const float rhs = std::bit_cast<float>(b.lane[lane]);
                const bool match = compare_xo == 198U ? lhs == rhs :
                    (compare_xo == 454U ? lhs >= rhs : lhs > rhs);
                all_true = all_true && match;
                all_false = all_false && !match;
                out.lane[lane] = match ? 0xFFFFFFFFU : 0U;
            }
            if ((xo & 1U) != 0U)
                state.set_condition_field(6, all_true ? 0x8U :
                    (all_false ? 0x2U : 0x0U));
        } else if ((xo & ~1U) == 6U || (xo & ~1U) == 70U ||
                   (xo & ~1U) == 134U || (xo & ~1U) == 518U ||
                   (xo & ~1U) == 582U || (xo & ~1U) == 646U ||
                   (xo & ~1U) == 774U || (xo & ~1U) == 838U ||
                   (xo & ~1U) == 902U) {
            // VMX equality and greater-than compares for byte/halfword/word lanes.
            // XO bit 0 controls CR6 recording and is not part of the operation.
            const unsigned compare_xo = xo & ~1U;
            const unsigned width = (compare_xo == 6U || compare_xo == 518U ||
                                    compare_xo == 774U) ? 8U :
                (compare_xo == 70U || compare_xo == 582U ||
                 compare_xo == 838U) ? 16U : 32U;
            const bool equality = compare_xo == 6U || compare_xo == 70U ||
                                  compare_xo == 134U;
            const bool signed_compare = compare_xo == 774U ||
                compare_xo == 838U || compare_xo == 902U;
            const unsigned elements = 32U / width;
            const std::uint32_t element_mask = width == 32U
                ? 0xFFFFFFFFU : ((std::uint32_t{1} << width) - 1U);
            bool all_true = true;
            bool all_false = true;
            for (unsigned word = 0; word < 4; ++word) {
                std::uint32_t packed = 0;
                for (unsigned element = 0; element < elements; ++element) {
                    const unsigned shift = 32U - width * (element + 1U);
                    const auto lhs = (a.lane[word] >> shift) & element_mask;
                    const auto rhs = (b.lane[word] >> shift) & element_mask;
                    bool match = false;
                    if (equality) {
                        match = lhs == rhs;
                    } else if (signed_compare && width == 8U) {
                        match = std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(lhs)) >
                                std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(rhs));
                    } else if (signed_compare && width == 16U) {
                        match = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(lhs)) >
                                std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(rhs));
                    } else if (signed_compare) {
                        match = std::bit_cast<std::int32_t>(lhs) >
                                std::bit_cast<std::int32_t>(rhs);
                    } else {
                        match = lhs > rhs;
                    }
                    all_true = all_true && match;
                    all_false = all_false && !match;
                    if (match) packed |= element_mask << shift;
                }
                out.lane[word] = packed;
            }
            if ((xo & 1U) != 0U)
                state.set_condition_field(6, all_true ? 0x8U :
                    (all_false ? 0x2U : 0x0U));
        } else if (xo == 4U || xo == 68U || xo == 132U ||
                   xo == 260U || xo == 324U || xo == 388U) {
            // VMX rounded averages: unsigned/signed byte, halfword and word.
            const bool signed_lanes = xo >= 260U;
            const unsigned width = (xo == 4U || xo == 260U) ? 8U :
                                   (xo == 68U || xo == 324U) ? 16U : 32U;
            const std::uint64_t lane_mask = width == 32U
                ? 0xFFFFFFFFULL : ((std::uint64_t{1} << width) - 1U);
            const unsigned lanes_per_word = 32U / width;
            for (unsigned word = 0; word < 4; ++word) {
                std::uint32_t packed = 0;
                for (unsigned element = 0; element < lanes_per_word; ++element) {
                    const unsigned shift = 32U - width * (element + 1U);
                    const auto raw_a = (a.lane[word] >> shift) & lane_mask;
                    const auto raw_b = (b.lane[word] >> shift) & lane_mask;
                    std::uint64_t result{};
                    if (signed_lanes) {
                        const std::int64_t x = width == 8U
                            ? std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(raw_a))
                            : width == 16U
                                ? std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(raw_a))
                                : std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(raw_a));
                        const std::int64_t y = width == 8U
                            ? std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(raw_b))
                            : width == 16U
                                ? std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(raw_b))
                                : std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(raw_b));
                        const std::int64_t sum = x + y + 1;
                        const std::int64_t average = sum >= 0
                            ? sum / 2 : -(((-sum) + 1) / 2);
                        result = static_cast<std::uint64_t>(average) & lane_mask;
                    } else {
                        result = (raw_a + raw_b + 1U) >> 1U;
                    }
                    packed |= static_cast<std::uint32_t>(result << shift);
                }
                out.lane[word] = packed;
            }
        } else if (xo == 2U || xo == 130U || xo == 194U || xo == 258U || xo == 386U || xo == 450U) {
            // vminub, vminuh, vminuw, vminsb, vminsh and vminsw. Compare
            // lanes at their architectural element width; words are big-endian.
            for (unsigned lane = 0; lane < 4; ++lane) {
                if (xo == 2U) { // unsigned byte minimum
                    std::uint32_t value = 0;
                    for (unsigned byte = 0; byte < 4; ++byte) {
                        const unsigned shift = 24U - byte * 8U;
                        const auto x = (a.lane[lane] >> shift) & 0xFFU;
                        const auto y = (b.lane[lane] >> shift) & 0xFFU;
                        value |= (x < y ? x : y) << shift;
                    }
                    out.lane[lane] = value;
                } else if (xo == 258U) { // signed byte minimum
                    std::uint32_t value = 0;
                    for (unsigned byte = 0; byte < 4; ++byte) {
                        const unsigned shift = 24U - byte * 8U;
                        const auto x = std::bit_cast<std::int8_t>(
                            static_cast<std::uint8_t>(a.lane[lane] >> shift));
                        const auto y = std::bit_cast<std::int8_t>(
                            static_cast<std::uint8_t>(b.lane[lane] >> shift));
                        const auto minimum = x < y ? x : y;
                        value |= static_cast<std::uint32_t>(
                            std::bit_cast<std::uint8_t>(minimum)) << shift;
                    }
                    out.lane[lane] = value;
                } else if (xo == 194U || xo == 450U) { // unsigned/signed halfword minimum
                    std::uint32_t value = 0;
                    for (unsigned half = 0; half < 2; ++half) {
                        const unsigned shift = 16U - half * 16U;
                        const auto ux = static_cast<std::uint16_t>(a.lane[lane] >> shift);
                        const auto uy = static_cast<std::uint16_t>(b.lane[lane] >> shift);
                        std::uint16_t minimum{};
                        if (xo == 194U) minimum = ux < uy ? ux : uy;
                        else {
                            const auto x = std::bit_cast<std::int16_t>(ux);
                            const auto y = std::bit_cast<std::int16_t>(uy);
                            minimum = std::bit_cast<std::uint16_t>(x < y ? x : y);
                        }
                        value |= static_cast<std::uint32_t>(minimum) << shift;
                    }
                    out.lane[lane] = value;
                } else if (xo == 130U) { // unsigned word minimum
                    out.lane[lane] = a.lane[lane] < b.lane[lane]
                        ? a.lane[lane] : b.lane[lane];
                } else { // signed word minimum (xo == 386)
                    const auto x = std::bit_cast<std::int32_t>(a.lane[lane]);
                    const auto y = std::bit_cast<std::int32_t>(b.lane[lane]);
                    out.lane[lane] = std::bit_cast<std::uint32_t>(x < y ? x : y);
                }
            }
        } else if (xo == 514U || xo == 642U || xo == 706U || xo == 770U || xo == 898U || xo == 962U) {
            // vmaxub, vmaxuh, vmaxuw, vmaxsb, vmaxsh and vmaxsw.
            for (unsigned lane = 0; lane < 4; ++lane) {
                if (xo == 706U || xo == 962U) { // unsigned/signed halfword maximum
                    std::uint32_t value = 0;
                    for (unsigned half = 0; half < 2; ++half) {
                        const unsigned shift = 16U - half * 16U;
                        const auto ux = static_cast<std::uint16_t>(a.lane[lane] >> shift);
                        const auto uy = static_cast<std::uint16_t>(b.lane[lane] >> shift);
                        std::uint16_t maximum{};
                        if (xo == 706U) maximum = ux > uy ? ux : uy;
                        else {
                            const auto x = std::bit_cast<std::int16_t>(ux);
                            const auto y = std::bit_cast<std::int16_t>(uy);
                            maximum = std::bit_cast<std::uint16_t>(x > y ? x : y);
                        }
                        value |= static_cast<std::uint32_t>(maximum) << shift;
                    }
                    out.lane[lane] = value;
                } else if (xo == 642U) {
                    out.lane[lane] = a.lane[lane] > b.lane[lane]
                        ? a.lane[lane] : b.lane[lane];
                } else if (xo == 898U) {
                    const auto x = std::bit_cast<std::int32_t>(a.lane[lane]);
                    const auto y = std::bit_cast<std::int32_t>(b.lane[lane]);
                    out.lane[lane] = std::bit_cast<std::uint32_t>(x > y ? x : y);
                } else {
                    std::uint32_t value = 0;
                    for (unsigned byte = 0; byte < 4; ++byte) {
                        const unsigned shift = 24U - byte * 8U;
                        const auto ux = static_cast<std::uint8_t>(a.lane[lane] >> shift);
                        const auto uy = static_cast<std::uint8_t>(b.lane[lane] >> shift);
                        if (xo == 514U) {
                            value |= static_cast<std::uint32_t>(ux > uy ? ux : uy) << shift;
                        } else {
                            const auto sx = std::bit_cast<std::int8_t>(ux);
                            const auto sy = std::bit_cast<std::int8_t>(uy);
                            const auto maximum = sx > sy ? sx : sy;
                            value |= static_cast<std::uint32_t>(
                                std::bit_cast<std::uint8_t>(maximum)) << shift;
                        }
                    }
                    out.lane[lane] = value;
                }
            }
        } else if (xo == 452U || xo == 708U || xo == 964U) {
            // vslw / vsrw / vsraw: each word uses the low five bits of VB.
            for (unsigned lane = 0; lane < 4; ++lane) {
                const unsigned shift = b.lane[lane] & 0x1FU;
                if (xo == 452U)
                    out.lane[lane] = shift == 0U ? a.lane[lane]
                        : static_cast<std::uint32_t>(a.lane[lane] << shift);
                else if (xo == 708U)
                    out.lane[lane] = a.lane[lane] >> shift;
                else {
                    // Explicit sign extension avoids implementation-defined
                    // right shifts of negative signed integers in host C++.
                    std::uint32_t shifted = a.lane[lane] >> shift;
                    if (shift != 0U && (a.lane[lane] & 0x80000000U) != 0U)
                        shifted |= (~std::uint32_t{0}) << (32U - shift);
                    out.lane[lane] = shifted;
                }
            }
        } else if (xo == 1034U || xo == 1098U) { // vmaxfp / vminfp.
            for (unsigned lane = 0; lane < 4; ++lane) {
                const float lhs = std::bit_cast<float>(a.lane[lane]);
                const float rhs = std::bit_cast<float>(b.lane[lane]);
                const float result = xo == 1034U
                    ? std::fmax(lhs, rhs) : std::fmin(lhs, rhs);
                out.lane[lane] = std::bit_cast<std::uint32_t>(result);
            }
        } else if (xo == 266U || xo == 330U) {
            // vrefp / vrsqrtefp: per-lane single-precision estimates.
            for (unsigned lane = 0; lane < 4; ++lane) {
                const float input = std::bit_cast<float>(a.lane[lane]);
                const float estimate = xo == 266U
                    ? (1.0F / input)
                    : (1.0F / std::sqrt(input));
                out.lane[lane] = std::bit_cast<std::uint32_t>(estimate);
            }
        } else if (xo == 1028U || xo == 1092U || xo == 1156U ||
                   xo == 1220U || xo == 1284U) { // vand/vandc/vor/vxor/vnor
            for (unsigned lane = 0; lane < 4; ++lane) {
                if (xo == 1028U) out.lane[lane] = a.lane[lane] & b.lane[lane];
                else if (xo == 1092U) out.lane[lane] = a.lane[lane] & ~b.lane[lane];
                else if (xo == 1156U) out.lane[lane] = a.lane[lane] | b.lane[lane];
                else if (xo == 1220U) out.lane[lane] = a.lane[lane] ^ b.lane[lane];
                else out.lane[lane] = ~(a.lane[lane] | b.lane[lane]);
            }
        } else {
            return StepResult::UnsupportedInstruction;
        }
        break;
    }
    case 31:
        if (d.xo == 306U || d.xo == 370U || d.xo == 566U) {
            // TLB maintenance instructions are supervisor-only. The
            // software MMU exposes cache invalidation through its memory bus;
            // tlbsync is a host-side ordering barrier for this single-core model.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            if ((state.msr & msr_pr) != 0U)
                return StepResult::ProgramException;
            if (d.xo == 306U) { // tlbie RB
                if (!bus || !bus->invalidate_translation_page)
                    return StepResult::UnsupportedInstruction;
                bus->invalidate_translation_page(bus->context, state.gpr[d.rb]);
            } else if (d.xo == 370U) { // tlbia
                if (!bus || !bus->flush_translation_cache)
                    return StepResult::UnsupportedInstruction;
                bus->flush_translation_cache(bus->context);
            } else { // tlbsync
                std::atomic_thread_fence(std::memory_order_seq_cst);
            }
            break;
        }
        if (d.xo == 512U) { // mcrxr: move XER[SO,OV,CA] to CR[BF], then clear them.
            const unsigned field = (instruction >> 23U) & 7U;
            const std::uint8_t xer_field = static_cast<std::uint8_t>(
                (((state.xer >> 31U) & 1U) << 3U) |
                (((state.xer >> 30U) & 1U) << 2U) |
                (((state.xer >> 29U) & 1U) << 1U));
            state.set_condition_field(field, xer_field);
            state.xer &= ~((std::uint64_t{1} << 31U) |
                           (std::uint64_t{1} << 30U) |
                           (std::uint64_t{1} << 29U));
            break;
        }
        // ISEL's BC field overlaps the upper bits of the ten-bit XO field.
        // Decode its five-bit XO separately before the ordinary X-form switch.
        if ((d.xo & 0x1FU) == 15U) {
            const unsigned condition_bit = (instruction >> 6U) & 0x1FU;
            const bool condition =
                ((state.cr >> (31U - condition_bit)) & 1U) != 0U;
            // Unlike D-form addi, ISEL treats rA=0 as the actual
            // contents of GPR0; register zero is not an implicit constant.
            const std::uint64_t if_true = state.gpr[d.ra];
            result = condition ? if_true : state.gpr[d.rb];
            destination = d.rt;
            writes_result = true;
            break;
        }
        if (d.xo == 983U) { // stfiwx: store FPR low word without conversion.
            constexpr std::uint64_t msr_fp = std::uint64_t{1} << 13U;
            if ((state.msr & msr_fp) == 0U)
                return StepResult::FloatingPointUnavailable;
            const std::uint64_t address = normalize_effective_address(
                state, (d.ra == 0U ? 0U : state.gpr[d.ra]) + state.gpr[d.rb]);
            if ((address & 3U) != 0U) {
                if (fault_address) *fault_address = address;
                return StepResult::AlignmentFault;
            }
            const auto word = static_cast<std::uint32_t>(state.fpr[d.rt]);
            const std::array<std::uint8_t, 4> bytes{
                static_cast<std::uint8_t>(word >> 24U),
                static_cast<std::uint8_t>(word >> 16U),
                static_cast<std::uint8_t>(word >> 8U),
                static_cast<std::uint8_t>(word)};
            if (!write_memory(address, bytes)) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
            break;
        }
        if (d.xo == 535U || d.xo == 567U || d.xo == 599U ||
            d.xo == 631U || d.xo == 663U || d.xo == 695U ||
            d.xo == 727U || d.xo == 759U) {
            // All indexed floating-point loads/stores are privileged by
            // MSR[FP], just like their D-form and arithmetic counterparts.
            constexpr std::uint64_t msr_fp = std::uint64_t{1} << 13U;
            if ((state.msr & msr_fp) == 0U)
                return StepResult::FloatingPointUnavailable;
            // Indexed floating-point transfers: LFSX/LFSUX/LFDX/LFDUX
            // and STFSX/STFSUX/STFDX/STFDUX.
            const bool single = d.xo == 535U || d.xo == 567U ||
                                d.xo == 663U || d.xo == 695U;
            const bool store = d.xo == 663U || d.xo == 695U ||
                               d.xo == 727U || d.xo == 759U;
            const bool update = d.xo == 567U || d.xo == 631U ||
                                d.xo == 695U || d.xo == 759U;
            if (update && d.ra == 0U) return StepResult::UnsupportedInstruction;
            const std::uint64_t address = normalize_effective_address(
                state, (d.ra == 0U ? 0U : state.gpr[d.ra]) + state.gpr[d.rb]);
            const std::size_t width = single ? 4U : 8U;
            if ((address & (width - 1U)) != 0U) {
                if (fault_address) *fault_address = address;
                return StepResult::AlignmentFault;
            }
            std::array<std::uint8_t, 8> bytes{};
            if (store) {
                std::uint64_t raw = state.fpr[d.rt];
                if (single) {
                    const float value = static_cast<float>(
                        std::bit_cast<double>(state.fpr[d.rt]));
                    raw = std::bit_cast<std::uint32_t>(value);
                }
                for (std::size_t n = 0; n < width; ++n)
                    bytes[n] = static_cast<std::uint8_t>(
                        raw >> ((width - 1U - n) * 8U));
                if (!write_memory(address,
                        std::span<const std::uint8_t>(bytes.data(), width))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
            } else {
                if (!read_memory(address,
                        std::span<std::uint8_t>(bytes.data(), width))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
                std::uint64_t raw = 0U;
                for (std::size_t n = 0; n < width; ++n)
                    raw = (raw << 8U) | bytes[n];
                if (single) {
                    const float value = std::bit_cast<float>(
                        static_cast<std::uint32_t>(raw));
                    state.fpr[d.rt] = std::bit_cast<std::uint64_t>(
                        static_cast<double>(value));
                } else {
                    state.fpr[d.rt] = raw;
                }
            }
            if (update) state.gpr[d.ra] = address;
            break;
        }
        switch (d.xo) {
        case 597: case 725: { // lswi / stswi: byte string, big-endian GPR packing.
            const bool store = d.xo == 725U;
            const std::size_t count = d.rb == 0U ? 32U : d.rb;
            const std::uint64_t address = normalize_effective_address(
                state, d.ra == 0U ? 0U : state.gpr[d.ra]);
            std::array<std::uint8_t, 32> bytes{};
            if (store) {
                // Stage the complete source before touching guest memory. The
                // register sequence wraps from r31 to r0 as required.
                for (std::size_t i = 0; i < count; ++i) {
                    const unsigned reg = (static_cast<unsigned>(d.rt) +
                                          static_cast<unsigned>(i / 4U)) & 31U;
                    const unsigned shift = 24U -
                        static_cast<unsigned>(i % 4U) * 8U;
                    bytes[i] = static_cast<std::uint8_t>(state.gpr[reg] >> shift);
                }
                if (!write_memory(address,
                        std::span<const std::uint8_t>(bytes.data(), count))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
            } else {
                // Read first so a fault cannot leave a partially updated
                // destination register sequence.
                if (!read_memory(address,
                        std::span<std::uint8_t>(bytes.data(), count))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
                const unsigned register_count =
                    static_cast<unsigned>((count + 3U) / 4U);
                for (unsigned n = 0; n < register_count; ++n) {
                    std::uint32_t value = 0U;
                    for (unsigned lane = 0; lane < 4U; ++lane) {
                        const std::size_t index =
                            static_cast<std::size_t>(n) * 4U + lane;
                        value <<= 8U;
                        if (index < count) value |= bytes[index];
                    }
                    const unsigned reg =
                        (static_cast<unsigned>(d.rt) + n) & 31U;
                    state.gpr[reg] = value;
                }
            }
            break;
        }
        case 533: case 661: { // lswx / stswx: indexed byte-string transfer using XER[BC].
            const bool store = d.xo == 661U;
            const std::size_t count = static_cast<std::size_t>(state.xer & 0x7FU);
            const std::uint64_t address = normalize_effective_address(
                state, (d.ra == 0U ? 0U : state.gpr[d.ra]) + state.gpr[d.rb]);
            std::array<std::uint8_t, 127> bytes{};
            if (count != 0U && store) {
                for (std::size_t i = 0; i < count; ++i) {
                    const unsigned reg = (static_cast<unsigned>(d.rt) +
                                          static_cast<unsigned>(i / 4U)) & 31U;
                    const unsigned shift = 24U -
                        static_cast<unsigned>(i % 4U) * 8U;
                    bytes[i] = static_cast<std::uint8_t>(state.gpr[reg] >> shift);
                }
                if (!write_memory(address,
                        std::span<const std::uint8_t>(bytes.data(), count))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
            } else if (count != 0U) {
                if (!read_memory(address,
                        std::span<std::uint8_t>(bytes.data(), count))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
                const unsigned register_count =
                    static_cast<unsigned>((count + 3U) / 4U);
                std::array<std::uint32_t, 32> staged_registers{};
                for (unsigned n = 0; n < register_count; ++n) {
                    std::uint32_t value = 0U;
                    for (unsigned lane = 0; lane < 4U; ++lane) {
                        const std::size_t index =
                            static_cast<std::size_t>(n) * 4U + lane;
                        value <<= 8U;
                        if (index < count) value |= bytes[index];
                    }
                    staged_registers[n] = value;
                }
                for (unsigned n = 0; n < register_count; ++n) {
                    const unsigned reg =
                        (static_cast<unsigned>(d.rt) + n) & 31U;
                    state.gpr[reg] = staged_registers[n];
                }
            }
            break;
        }
        case 54:  // dcbst: unified guest memory is already coherent; no write-back cache exists.
        case 86:  // dcbf: no emulated data cache to flush.
        case 246: // dcbtst: prefetch hint; intentionally no-op.
        case 278: // dcbt: prefetch hint; intentionally no-op.
        case 982: // icbi: instruction fetches read coherent guest memory directly.
            break;
        case 470: // dcbi: invalidate data-cache block (privileged on PowerPC).
            if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                return StepResult::ProgramException;
            break;
        case 1014: { // dcbz: zero the 32-byte data-cache block containing RA+RB.
            const std::uint64_t effective = (d.ra == 0U ? 0U : state.gpr[d.ra]) +
                                            state.gpr[d.rb];
            const std::uint64_t address = normalize_effective_address(
                state, effective & ~std::uint64_t{31});
            std::array<std::uint8_t, 32> zeros{};
            if (!write_memory(address, zeros)) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
            break;
        }
        case 598: { // sync / lwsync; L=1 selects the lighter barrier.
            const unsigned level = (instruction >> 21U) & 3U;
            if (level == 1U)
                std::atomic_thread_fence(std::memory_order_acq_rel);
            else
                std::atomic_thread_fence(std::memory_order_seq_cst);
            break;
        }
        case 854: // eieio: order externally visible I/O operations.
            std::atomic_thread_fence(std::memory_order_release);
            break;
        case 103: case 359: case 231: case 487: { // LVX/LVXL/STVX/STVXL.
            const bool store_vector = d.xo == 231U || d.xo == 487U;
            const std::uint64_t effective = (d.ra == 0 ? 0U : state.gpr[d.ra]) +
                                            state.gpr[d.rb];
            const std::uint64_t address = effective & ~std::uint64_t{15};
            std::array<std::uint8_t, 16> bytes{};
            if (!store_vector) {
                if (!read_memory(address, bytes)) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
                for (unsigned lane = 0; lane < 4; ++lane) {
                    const unsigned offset = lane * 4U;
                    state.vr[d.rt].lane[lane] =
                        (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
                        (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
                        (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
                        bytes[offset + 3U];
                }
            } else {
                for (unsigned lane = 0; lane < 4; ++lane) {
                    const std::uint32_t value = state.vr[d.rt].lane[lane];
                    const unsigned offset = lane * 4U;
                    bytes[offset] = static_cast<std::uint8_t>(value >> 24U);
                    bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 16U);
                    bytes[offset + 2U] = static_cast<std::uint8_t>(value >> 8U);
                    bytes[offset + 3U] = static_cast<std::uint8_t>(value);
                }
                if (!write_memory(address, bytes)) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
            }
            break;
        }
        case 20: case 84: { // lwarx / ldarx: load and establish a reservation.
            const bool doubleword = d.xo == 84U;
            const std::size_t width = doubleword ? 8U : 4U;
            const std::uint64_t address = normalize_effective_address(
                state, (d.ra == 0 ? 0U : state.gpr[d.ra]) + state.gpr[d.rb]);
            if ((address & (width - 1U)) != 0U) {
                if (fault_address) *fault_address = address;
                return StepResult::AlignmentFault;
            }
            std::array<std::uint8_t, 8> bytes{};
            if (!read_memory(address,
                    std::span<std::uint8_t>(bytes.data(), width))) {
                if (fault_address) *fault_address = address;
                return StepResult::MemoryFault;
            }
            std::uint64_t value = 0U;
            for (std::size_t i = 0; i < width; ++i)
                value = (value << 8U) | bytes[i];
            result = value;
            writes_result = true;
            state.reservation_valid = true;
            state.reservation_address = address;
            state.reservation_physical_valid = false;
            state.reservation_physical_address = 0U;
            state.reservation_page_epoch = 0U;
            state.reservation_generation = 0U;
            if (bus && bus->reservation_generation) {
                std::uint64_t physical = 0U, page_epoch = 0U;
                std::uint16_t generation = 0U;
                state.reservation_physical_valid =
                    bus->reservation_generation(bus->context, address,
                                                physical, page_epoch, generation);
                if (state.reservation_physical_valid) {
                    state.reservation_physical_address = physical;
                    state.reservation_page_epoch = page_epoch;
                    state.reservation_generation = generation;
                }
            }
            break;
        }
        case 150: case 214: { // stwcx. / stdcx.: conditional word or doubleword store.
            if (!d.record) return StepResult::UnsupportedInstruction;
            const bool doubleword = d.xo == 214U;
            const std::size_t width = doubleword ? 8U : 4U;
            const std::uint64_t address = normalize_effective_address(
                state, (d.ra == 0 ? 0U : state.gpr[d.ra]) + state.gpr[d.rb]);
            if ((address & (width - 1U)) != 0U) {
                if (fault_address) *fault_address = address;
                return StepResult::AlignmentFault;
            }
            bool success = state.reservation_valid &&
                state.reservation_address == address;
            if (success && bus && bus->reservation_generation) {
                std::uint64_t physical = 0U, page_epoch = 0U;
                std::uint16_t generation = 0U;
                success = state.reservation_physical_valid &&
                    bus->reservation_generation(bus->context, address,
                                                 physical, page_epoch, generation) &&
                    (physical & ~std::uint64_t{31}) ==
                        (state.reservation_physical_address & ~std::uint64_t{31}) &&
                    page_epoch == state.reservation_page_epoch &&
                    generation == state.reservation_generation;
            }
            state.reservation_valid = false;
            state.reservation_physical_valid = false;
            if (success) {
                const std::uint64_t value = state.gpr[d.rt];
                std::array<std::uint8_t, 8> bytes{};
                for (std::size_t i = 0; i < width; ++i)
                    bytes[i] = static_cast<std::uint8_t>(
                        value >> ((width - 1U - i) * 8U));
                if (!write_memory(address,
                        std::span<const std::uint8_t>(bytes.data(), width))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
            }
            state.set_condition_field(0, static_cast<std::uint8_t>(
                (success ? 0x2U : 0U) | ((state.xer >> 31U) & 1U)));
            break;
        }
        case 21: case 53: case 23: case 55: case 87: case 119:
        case 279: case 311: case 343: case 375:
        case 149: case 181: case 151: case 183: case 215: case 247:
        case 407: case 439: case 534: case 662:
        case 790: case 918: case 341: case 373: { // Indexed integer loads/stores.
            const bool store = d.xo == 149 || d.xo == 181 ||
                               d.xo == 151 || d.xo == 183 || d.xo == 215 ||
                               d.xo == 247 || d.xo == 407 || d.xo == 439 ||
                               d.xo == 662 || d.xo == 918;
            const bool byte_access = d.xo == 87 || d.xo == 119 ||
                                     d.xo == 215 || d.xo == 247;
            const bool half_access = d.xo == 279 || d.xo == 311 ||
                                     d.xo == 343 || d.xo == 375 || d.xo == 790 ||
                                     d.xo == 407 || d.xo == 439 || d.xo == 918;
            const bool doubleword_access = d.xo == 21 || d.xo == 53 ||
                                           d.xo == 149 || d.xo == 181;
            const bool word_algebraic = d.xo == 341 || d.xo == 373;
            const bool reversed = d.xo == 534 || d.xo == 662 ||
                                  d.xo == 790 || d.xo == 918;
            const bool update = d.xo == 53 || d.xo == 55 || d.xo == 119 ||
                                d.xo == 181 || d.xo == 183 || d.xo == 247 ||
                                d.xo == 311 || d.xo == 375 || d.xo == 439 ||
                                d.xo == 373;
            if (update && (d.ra == 0 || (!store && d.ra == d.rt)))
                return StepResult::UnsupportedInstruction;
            const std::size_t width = doubleword_access ? 8U :
                (byte_access ? 1U : (half_access ? 2U : 4U));
            const std::uint64_t address = normalize_effective_address(
                state, (d.ra == 0 ? 0U : state.gpr[d.ra]) + state.gpr[d.rb]);
            if (width > 1U && (address & (width - 1U)) != 0U) {
                if (fault_address) *fault_address = address;
                return StepResult::AlignmentFault;
            }
            std::array<std::uint8_t, 8> bytes{};
            if (!store) {
                if (!read_memory(address,
                        std::span<std::uint8_t>(bytes.data(), width))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
                if (reversed) std::reverse(bytes.begin(), bytes.begin() + width);
                if (width == 8U) {
                    result = 0U;
                    for (std::size_t n = 0; n < width; ++n)
                        result = (result << 8U) | bytes[n];
                } else if (width == 4U) {
                    const std::uint32_t value =
                        (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                        (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                        (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
                    result = word_algebraic
                        ? static_cast<std::uint64_t>(static_cast<std::int64_t>(
                              static_cast<std::int32_t>(value))) : value;
                } else if (width == 2U) {
                    const std::uint16_t value = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(bytes[0]) << 8U) | bytes[1]);
                    result = (d.xo == 343 || d.xo == 375)
                        ? static_cast<std::uint64_t>(static_cast<std::int64_t>(
                              static_cast<std::int16_t>(value))) : value;
                } else {
                    result = bytes[0];
                }
                writes_result = true;
            } else {
                const std::uint64_t value = state.gpr[d.rt];
                for (std::size_t n = 0; n < width; ++n)
                    bytes[n] = static_cast<std::uint8_t>(
                        value >> ((width - 1U - n) * 8U));
                if (reversed) std::reverse(bytes.begin(), bytes.begin() + width);
                if (!write_memory(address,
                        std::span<const std::uint8_t>(bytes.data(), width))) {
                    if (fault_address) *fault_address = address;
                    return StepResult::MemoryFault;
                }
            }
            if (update) state.gpr[d.ra] = address;
            break;
        }
        case 19: // mfcr: RT = CR
            result = state.cr;
            writes_result = true;
            break;
        case 144: { // mtcrf: copy selected CR fields from RS
            const unsigned field_mask = (instruction >> 12U) & 0xFFU;
            const std::uint32_t source = static_cast<std::uint32_t>(state.gpr[d.rt]);
            for (unsigned field = 0; field < 8; ++field) {
                if ((field_mask & (1U << (7U - field))) != 0) {
                    const unsigned shift = 28U - field * 4U;
                    state.set_condition_field(field, static_cast<std::uint8_t>((source >> shift) & 0xFU));
                }
            }
            break;
        }
        case 595: { // mfsr: read one of the sixteen segment registers.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
            const unsigned sr = (instruction >> 16U) & 0xFU;
            result = state.segment_registers[sr];
            writes_result = true;
            break;
        }
        case 210: { // mtsr: write one of the sixteen segment registers.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
            const unsigned sr = (instruction >> 16U) & 0xFU;
            state.segment_registers[sr] = static_cast<std::uint32_t>(state.gpr[d.rt]);
            break;
        }
        case 659: { // mfsrin: read SR selected by the effective-address top nibble in RB.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            constexpr std::uint64_t msr_sf = std::uint64_t{1} << 63U;
            if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
            const auto effective_address =
                normalize_effective_address(state, state.gpr[d.rb]);
            const unsigned shift = (state.msr & msr_sf) != 0U ? 60U : 28U;
            const unsigned sr =
                static_cast<unsigned>((effective_address >> shift) & 0xFU);
            result = state.segment_registers[sr];
            writes_result = true;
            break;
        }
        case 242: { // mtsrin: write SR selected by the effective-address top nibble in RB.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            constexpr std::uint64_t msr_sf = std::uint64_t{1} << 63U;
            if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
            const auto effective_address =
                normalize_effective_address(state, state.gpr[d.rb]);
            const unsigned shift = (state.msr & msr_sf) != 0U ? 60U : 28U;
            const unsigned sr =
                static_cast<unsigned>((effective_address >> shift) & 0xFU);
            state.segment_registers[sr] = static_cast<std::uint32_t>(state.gpr[d.rt]);
            break;
        }
        case 83: { // mfmsr: privileged read of the machine state register.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
            result = static_cast<std::uint32_t>(state.msr);
            writes_result = true;
            break;
        }
        case 146: { // mtmsr: privileged write of the 32-bit machine state register.
            constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
            if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
            state.msr = static_cast<std::uint32_t>(state.gpr[d.rt]);
            break;
        }
        case 339: { // mfspr: supported Xenon-visible SPRs
            const unsigned spr = (((instruction >> 11U) & 0x1FU) << 5U) |
                                 ((instruction >> 16U) & 0x1FU);
            switch (spr) {
            case 1: result = state.xer; break; // XER
            case 8: result = state.lr; break;  // LR
            case 9: result = state.ctr; break; // CTR
            case 18: // DSISR: data-storage exception syndrome.
                if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                    return StepResult::ProgramException;
                result = state.dsisr;
                break;
            case 19: // DAR: data address of the last storage exception.
            case 26: // SRR0: saved instruction address.
            case 27: // SRR1: saved machine state.
                if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                    return StepResult::ProgramException;
                result = spr == 19U ? state.dar : (spr == 26U ? state.srr0 : state.srr1);
                break;
            case 25: { // SDR1 is supervisor-readable in the experimental OEA HTAB model.
                if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                    return StepResult::ProgramException;
                result = state.sdr1;
                break;
            }
            case 22: { // DEC is supervisor-readable on PowerPC.
                constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
                if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
                result = state.decrementer;
                break;
            }
            case 287: { // PVR: Xenon processor identification (SPR 287).
                constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
                if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
                // Base Xenon stepping. Later board/CPU revisions are represented
                // by the same family value until a per-console PVR is configured.
                result = 0x00710000U;
                break;
            }
            default: return StepResult::UnsupportedInstruction;
            }
            writes_result = true;
            break;
        }
        case 371: { // mftb: read the Xenon time-base register (TBR).
            const unsigned tbr = (((instruction >> 11U) & 0x1FU) << 5U) |
                                 ((instruction >> 16U) & 0x1FU);
            switch (tbr) {
            case 268: result = state.read_timebase_lower(); break; // TBL
            case 269: result = state.read_timebase_upper(); break; // TBU
            default: return StepResult::UnsupportedInstruction;
            }
            writes_result = true;
            break;
        }
        case 512: { // mcrxr: move XER[SO,OV,CA] into a CR field and clear them.
            const unsigned bf = (instruction >> 23U) & 7U;
            constexpr std::uint64_t xer_so_ov_ca =
                (std::uint64_t{1} << 31U) |
                (std::uint64_t{1} << 30U) |
                (std::uint64_t{1} << 29U);
            const std::uint8_t field = static_cast<std::uint8_t>(
                ((state.xer >> 31U) & 1U) << 3U |
                ((state.xer >> 30U) & 1U) << 2U |
                ((state.xer >> 29U) & 1U) << 1U);
            state.set_condition_field(bf, field);
            state.xer &= ~xer_so_ov_ca;
            break;
        }
        case 467: { // mtspr: supported Xenon-visible SPRs
            const unsigned spr = (((instruction >> 11U) & 0x1FU) << 5U) |
                                 ((instruction >> 16U) & 0x1FU);
            const std::uint64_t source = state.gpr[d.rt];
            switch (spr) {
            case 1: state.xer = source; break; // XER
            case 8: state.lr = source; break;  // LR
            case 9: state.ctr = source; break; // CTR
            case 18: // DSISR
                if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                    return StepResult::ProgramException;
                state.dsisr = static_cast<std::uint32_t>(source);
                break;
            case 19: // DAR
            case 26: // SRR0
            case 27: { // SRR1
                if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                    return StepResult::ProgramException;
                if (spr == 19U) state.dar = source;
                else if (spr == 26U) state.srr0 = source;
                else state.srr1 = source;
                break;
            }
            case 25: { // SDR1 configures the opt-in generic PowerPC OEA HTAB adapter.
                if ((state.msr & (std::uint64_t{1} << 14U)) != 0)
                    return StepResult::ProgramException;
                if (!bus || !bus->configure_hashed_page_table)
                    return StepResult::UnsupportedInstruction;
                const auto configured = bus->configure_hashed_page_table(
                    bus->context, static_cast<std::uint32_t>(source));
                if (configured != memory::MemoryResult::Ok)
                    return StepResult::MemoryFault;
                state.sdr1 = static_cast<std::uint32_t>(source);
                break;
            }
            case 22: { // DEC is supervisor-writable on PowerPC.
                constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
                if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
                state.write_decrementer(static_cast<std::uint32_t>(source));
                break;
            }
            case 284: // TBL (write alias)
            case 285: { // TBU (write alias)
                constexpr std::uint64_t msr_pr = std::uint64_t{1} << 14U;
                if ((state.msr & msr_pr) != 0) return StepResult::ProgramException;
                if (spr == 284U) state.write_timebase_lower(static_cast<std::uint32_t>(source));
                else state.write_timebase_upper(static_cast<std::uint32_t>(source));
                break;
            }
            default: return StepResult::UnsupportedInstruction;
            }
            break;
        }
        case 0: { // cmp / cmpd / cmpw
            const unsigned bf = (instruction >> 23U) & 7U;
            const bool is_64 = ((instruction >> 21U) & 1U) != 0;
            const std::uint64_t lhs = is_64 ? state.gpr[d.ra] :
                static_cast<std::uint32_t>(state.gpr[d.ra]);
            const std::uint64_t rhs = is_64 ? state.gpr[d.rb] :
                static_cast<std::uint32_t>(state.gpr[d.rb]);
            const bool less = is_64
                ? std::bit_cast<std::int64_t>(lhs) < std::bit_cast<std::int64_t>(rhs)
                : static_cast<std::int32_t>(lhs) < static_cast<std::int32_t>(rhs);
            const bool greater = is_64
                ? std::bit_cast<std::int64_t>(lhs) > std::bit_cast<std::int64_t>(rhs)
                : static_cast<std::int32_t>(lhs) > static_cast<std::int32_t>(rhs);
            std::uint8_t field = less ? 0x8U : (greater ? 0x4U : 0x2U);
            if ((state.xer & (std::uint64_t{1} << 31U)) != 0) field |= 0x1U;
            state.set_condition_field(bf, field);
            break;
        }
        case 32: { // cmpl / cmpld / cmplw
            const unsigned bf = (instruction >> 23U) & 7U;
            const bool is_64 = ((instruction >> 21U) & 1U) != 0;
            const std::uint64_t lhs = is_64 ? state.gpr[d.ra] :
                static_cast<std::uint32_t>(state.gpr[d.ra]);
            const std::uint64_t rhs = is_64 ? state.gpr[d.rb] :
                static_cast<std::uint32_t>(state.gpr[d.rb]);
            const std::uint8_t field = lhs < rhs ? 0x8U : (lhs > rhs ? 0x4U : 0x2U);
            state.set_condition_field(bf, field | ((state.xer >> 31U) & 1U));
            break;
        }
        case 24: { // slw: shift left word; RB[5] forces zero
            const std::uint32_t value = static_cast<std::uint32_t>(state.gpr[d.rt]);
            const unsigned shift = static_cast<unsigned>(state.gpr[d.rb] & 0x3FU);
            result = (shift & 0x20U) != 0 ? 0U : static_cast<std::uint32_t>(value << shift);
            destination = d.ra;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 536: { // srw: logical shift right word; RB[5] forces zero
            const std::uint32_t value = static_cast<std::uint32_t>(state.gpr[d.rt]);
            const unsigned shift = static_cast<unsigned>(state.gpr[d.rb] & 0x3FU);
            result = (shift & 0x20U) != 0 ? 0U : (value >> shift);
            destination = d.ra;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 792: case 824: { // sraw / srawi: arithmetic shift right word
            const std::uint32_t raw = static_cast<std::uint32_t>(state.gpr[d.rt]);
            const std::int32_t value = static_cast<std::int32_t>(raw);
            const unsigned shift = d.xo == 792
                ? static_cast<unsigned>(state.gpr[d.rb] & 0x3FU)
                : static_cast<unsigned>((instruction >> 11U) & 0x1FU);
            const bool negative = value < 0;
            bool shifted_out_one = false;
            if (shift == 0) {
                result = static_cast<std::uint64_t>(static_cast<std::int64_t>(value));
            } else if (shift >= 32U) {
                result = negative ? UINT64_MAX : 0U;
                shifted_out_one = negative && (raw & 0x7FFFFFFFU) != 0;
            } else {
                const std::uint32_t discarded_mask = (std::uint32_t{1} << shift) - 1U;
                shifted_out_one = negative && (raw & discarded_mask) != 0;
                result = static_cast<std::uint64_t>(static_cast<std::int64_t>(value >> shift));
            }
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            state.xer = shifted_out_one ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            destination = d.ra;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 27: { // sld: shift left doubleword; RB[5:6] force zero
            const unsigned shift = static_cast<unsigned>(state.gpr[d.rb] & 0x7FU);
            result = shift >= 64U ? 0U : (state.gpr[d.rt] << shift);
            destination = d.ra;
            writes_result = true;
            break;
        }
        case 539: { // srd: logical shift right doubleword
            const unsigned shift = static_cast<unsigned>(state.gpr[d.rb] & 0x7FU);
            result = shift >= 64U ? 0U : (state.gpr[d.rt] >> shift);
            destination = d.ra;
            writes_result = true;
            break;
        }
        case 794: { // srad: arithmetic shift right doubleword
            const std::uint64_t value = state.gpr[d.rt];
            const unsigned shift = static_cast<unsigned>(state.gpr[d.rb] & 0x7FU);
            const bool negative = (value >> 63U) != 0;
            bool shifted_out_one = false;
            if (shift == 0U) {
                result = value;
            } else if (shift >= 64U) {
                result = negative ? UINT64_MAX : 0U;
                shifted_out_one = negative && (value & 0x7FFFFFFFFFFFFFFFULL) != 0;
            } else {
                const std::uint64_t discarded_mask = (std::uint64_t{1} << shift) - 1U;
                shifted_out_one = negative && (value & discarded_mask) != 0;
                result = value >> shift;
                if (negative) result |= (UINT64_MAX << (64U - shift));
            }
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            state.xer = shifted_out_one ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            destination = d.ra;
            writes_result = true;
            break;
        }
        case 26: { // cntlzw: count leading zero bits in the low 32-bit word
            const std::uint32_t value = static_cast<std::uint32_t>(state.gpr[d.rt]);
            unsigned count = 0;
            while (count < 32U && (value & (std::uint32_t{1} << (31U - count))) == 0)
                ++count;
            result = count;
            destination = d.ra;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 28:  // and
            result = state.gpr[d.rt] & state.gpr[d.rb];
            destination = d.ra;
            writes_result = true;
            break;
        case 60: // andc
            result = state.gpr[d.rt] & ~state.gpr[d.rb];
            destination = d.ra;
            writes_result = true;
            break;
        case 124: // nor
            result = ~(state.gpr[d.rt] | state.gpr[d.rb]);
            destination = d.ra;
            writes_result = true;
            break;
        case 284: // eqv
            result = ~(state.gpr[d.rt] ^ state.gpr[d.rb]);
            destination = d.ra;
            writes_result = true;
            break;
        case 412: // orc
            result = state.gpr[d.rt] | ~state.gpr[d.rb];
            destination = d.ra;
            writes_result = true;
            break;
        case 476: // nand
            result = ~(state.gpr[d.rt] & state.gpr[d.rb]);
            destination = d.ra;
            writes_result = true;
            break;
        case 954: // extsb
            result = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(static_cast<std::int8_t>(state.gpr[d.rt])));
            destination = d.ra;
            writes_result = true;
            break;
        case 922: // extsh
            result = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(static_cast<std::int16_t>(state.gpr[d.rt])));
            destination = d.ra;
            writes_result = true;
            break;
        case 986: // extsw
            result = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(static_cast<std::int32_t>(state.gpr[d.rt])));
            destination = d.ra;
            writes_result = true;
            break;
        case 122: { // popcntb: count set bits independently in each byte.
            const auto value = state.gpr[d.rt];
            result = 0;
            for (unsigned byte = 0; byte < 8U; ++byte) {
                const auto lane = static_cast<std::uint8_t>(value >> (byte * 8U));
                result |= static_cast<std::uint64_t>(std::popcount(lane)) << (byte * 8U);
            }
            destination = d.ra;
            writes_result = true;
            break;
        }
        case 378: // popcntw: count set bits in the low 32-bit word.
            result = std::popcount(static_cast<std::uint32_t>(state.gpr[d.rt]));
            destination = d.ra;
            writes_result = true;
            break;
        case 506: // popcntd: count set bits in the full doubleword.
            result = std::popcount(state.gpr[d.rt]);
            destination = d.ra;
            writes_result = true;
            break;
        case 58: { // cntlzd
            const std::uint64_t value = state.gpr[d.rt];
            unsigned count = 0;
            while (count < 64U && (value & (std::uint64_t{1} << (63U - count))) == 0)
                ++count;
            result = count;
            destination = d.ra;
            writes_result = true;
            break;
        }
        case 104: { // neg (OE=0 only): RT = -RA
            if ((instruction & (1U << 10U)) != 0) return StepResult::UnsupportedInstruction;
            result = std::uint64_t{0} - state.gpr[d.ra];
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 10: case 522: { // addc: RT = RA + RB; XER[CA] receives the unsigned carry-out.
            const std::uint64_t lhs = state.gpr[d.ra];
            const std::uint64_t rhs = state.gpr[d.rb];
            result = lhs + rhs;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            const bool carry = result < lhs;
            state.xer = carry ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if (d.xo == 522U) {
                const bool overflow = ((~(lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 8: case 520: { // subfc: RT = RB - RA; XER[CA] is set when no borrow occurs.
            const std::uint64_t minuend = state.gpr[d.rb];
            const std::uint64_t subtrahend = state.gpr[d.ra];
            const std::uint64_t complemented = ~subtrahend;
            const std::uint64_t partial = complemented + minuend;
            const bool carry1 = partial < complemented;
            result = partial + 1U;
            const bool carry2 = result < partial;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            state.xer = (carry1 || carry2)
                ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if (d.xo == 520U) {
                const bool overflow =
                    (((minuend ^ subtrahend) & (minuend ^ result)) >> 63U) != 0;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 138: case 650: { // adde: RA + RB + XER[CA], optional OE.
            const std::uint64_t lhs = state.gpr[d.ra];
            const std::uint64_t rhs = state.gpr[d.rb];
            const std::uint64_t carry_in = (state.xer >> 29U) & 1U;
            const std::uint64_t partial = lhs + rhs;
            const bool carry1 = partial < lhs;
            result = partial + carry_in;
            const bool carry2 = result < partial;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            state.xer = (carry1 || carry2) ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if (d.xo == 650U) {
                const bool overflow = ((~(lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 136: case 648: { // subfe: ~RA + RB + XER[CA], optional OE.
            const std::uint64_t lhs = ~state.gpr[d.ra];
            const std::uint64_t rhs = state.gpr[d.rb];
            const std::uint64_t carry_in = (state.xer >> 29U) & 1U;
            const std::uint64_t partial = lhs + rhs;
            const bool carry1 = partial < lhs;
            result = partial + carry_in;
            const bool carry2 = result < partial;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            state.xer = (carry1 || carry2) ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if ((instruction & (1U << 10U)) != 0) {
                const bool overflow =
                    ((~(lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 202: case 714: { // addze: RT = RA + XER[CA], optional OE.
            const std::uint64_t lhs = state.gpr[d.ra];
            const std::uint64_t carry_in = (state.xer >> 29U) & 1U;
            result = lhs + carry_in;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            state.xer = (carry_in != 0 && result == 0)
                ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if ((instruction & (1U << 10U)) != 0) {
                const bool overflow = carry_in != 0 &&
                    lhs == 0x7FFFFFFFFFFFFFFFULL;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 200: case 712: { // subfze: RT = ~RA + XER[CA], with optional OE.
            const std::uint64_t lhs = ~state.gpr[d.ra];
            const std::uint64_t carry_in = (state.xer >> 29U) & 1U;
            result = lhs + carry_in;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            state.xer = (carry_in != 0 && result == 0)
                ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if ((instruction & (1U << 10U)) != 0) {
                // Signed overflow: ~RA is INT64_MAX and CA adds one.
                const bool overflow = carry_in != 0 &&
                    state.gpr[d.ra] == 0x8000000000000000ULL;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 232: case 234: case 744: case 746: { // subfme / addme, with optional OE.
            const bool addme = d.xo == 234U || d.xo == 746U;
            const std::uint64_t lhs = addme ? state.gpr[d.ra] : ~state.gpr[d.ra];
            const std::uint64_t carry_in = (state.xer >> 29U) & 1U;
            const std::uint64_t partial = lhs + UINT64_MAX;
            const bool carry1 = partial < lhs;
            result = partial + carry_in;
            const bool carry2 = result < partial;
            constexpr std::uint64_t xer_ca = std::uint64_t{1} << 29U;
            constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
            constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
            state.xer = (carry1 || carry2) ? (state.xer | xer_ca) : (state.xer & ~xer_ca);
            if ((instruction & (1U << 10U)) != 0) {
                const bool overflow = carry_in == 0 &&
                    (addme ? state.gpr[d.ra] == 0x8000000000000000ULL
                           : state.gpr[d.ra] == 0x7FFFFFFFFFFFFFFFULL);
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 233: case 745: { // mulld: low 64 bits; OE reports signed overflow.
            const auto lhs = state.gpr[d.ra];
            const auto rhs = state.gpr[d.rb];
            result = lhs * rhs;
            if (d.xo == 745U) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                const auto high = multiply_high_signed(lhs, rhs);
                const auto expected_high = (result >> 63U) != 0U
                    ? UINT64_MAX : std::uint64_t{0};
                const bool overflow = high != expected_high;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 9: case 521: { // mulhdu: unsigned high half of a 64x64 product.
            result = multiply_high_unsigned(state.gpr[d.ra], state.gpr[d.rb]);
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 73: case 585: { // mulhd: signed high half of a 64x64 product.
            result = multiply_high_signed(state.gpr[d.ra], state.gpr[d.rb]);
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 489: case 1001: { // divd: signed doubleword division.
            const auto dividend = std::bit_cast<std::int64_t>(state.gpr[d.ra]);
            const auto divisor = std::bit_cast<std::int64_t>(state.gpr[d.rb]);
            const bool overflow = divisor == 0 ||
                (dividend == INT64_MIN && divisor == -1);
            const std::int64_t quotient = overflow ? 0 : dividend / divisor;
            if (d.xo == 1001U) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            result = std::bit_cast<std::uint64_t>(quotient);
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 457: case 969: { // divdu: unsigned doubleword division.
            const auto dividend = state.gpr[d.ra];
            const auto divisor = state.gpr[d.rb];
            const bool overflow = divisor == 0U;
            result = overflow ? 0U : dividend / divisor;
            if (d.xo == 969U) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 75: { // mulhw: signed high word of a 32x32-bit product.
            const auto lhs = static_cast<std::int32_t>(state.gpr[d.ra]);
            const auto rhs = static_cast<std::int32_t>(state.gpr[d.rb]);
            const std::int64_t product = static_cast<std::int64_t>(lhs) *
                                         static_cast<std::int64_t>(rhs);
            const auto high = static_cast<std::uint32_t>(
                std::bit_cast<std::uint64_t>(product) >> 32U);
            result = static_cast<std::uint64_t>(static_cast<std::int64_t>(
                static_cast<std::int32_t>(high)));
            destination = d.rt;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 11: { // mulhwu: unsigned high word of a 32x32-bit product.
            const auto lhs = static_cast<std::uint32_t>(state.gpr[d.ra]);
            const auto rhs = static_cast<std::uint32_t>(state.gpr[d.rb]);
            const std::uint64_t product = static_cast<std::uint64_t>(lhs) * rhs;
            result = static_cast<std::uint32_t>(product >> 32U);
            destination = d.rt;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 235: case 747: { // mullw: signed 32-bit product; OE updates XER[OV,SO].
            const auto lhs = static_cast<std::int32_t>(state.gpr[d.ra]);
            const auto rhs = static_cast<std::int32_t>(state.gpr[d.rb]);
            const std::int64_t product = static_cast<std::int64_t>(lhs) * rhs;
            const std::uint32_t low_product = static_cast<std::uint32_t>(product);
            result = static_cast<std::uint64_t>(static_cast<std::int64_t>(
                static_cast<std::int32_t>(low_product)));
            if ((instruction & (1U << 10U)) != 0) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                const bool overflow = product < INT32_MIN || product > INT32_MAX;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 491: case 1003: { // divw: signed word division; OE reports divide-by-zero and signed overflow.
            const auto dividend = static_cast<std::int32_t>(state.gpr[d.ra]);
            const auto divisor = static_cast<std::int32_t>(state.gpr[d.rb]);
            const bool overflow = divisor == 0 || (dividend == INT32_MIN && divisor == -1);
            std::int32_t quotient = 0;
            if (!overflow) quotient = static_cast<std::int32_t>(dividend / divisor);
            if ((instruction & (1U << 10U)) != 0) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            result = static_cast<std::uint64_t>(static_cast<std::int64_t>(quotient));
            destination = d.rt;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 459: case 971: { // divwu: unsigned word division; OE reports divide-by-zero.
            const auto dividend = static_cast<std::uint32_t>(state.gpr[d.ra]);
            const auto divisor = static_cast<std::uint32_t>(state.gpr[d.rb]);
            const bool overflow = divisor == 0U;
            const std::uint32_t quotient = overflow ? 0U : dividend / divisor;
            if (d.xo == 971U) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            result = quotient;
            destination = d.rt;
            writes_result = true;
            record_32bit = true;
            break;
        }
        case 266: case 778: { // add: OE updates XER[OV,SO] using signed 64-bit overflow.
            const std::uint64_t lhs = state.gpr[d.ra];
            const std::uint64_t rhs = state.gpr[d.rb];
            result = lhs + rhs;
            if (d.xo == 778U) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                const bool overflow = ((~(lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 40: case 552: { // subf: RB - RA; OE updates signed 64-bit overflow.
            const std::uint64_t lhs = state.gpr[d.rb];
            const std::uint64_t rhs = state.gpr[d.ra];
            result = lhs - rhs;
            if (d.xo == 552U) {
                constexpr std::uint64_t xer_ov = std::uint64_t{1} << 30U;
                constexpr std::uint64_t xer_so = std::uint64_t{1} << 31U;
                const bool overflow = (((lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0;
                state.xer = overflow ? (state.xer | xer_ov | xer_so)
                                     : (state.xer & ~xer_ov);
            }
            destination = d.rt;
            writes_result = true;
            break;
        }
        case 316: // xor
            result = state.gpr[d.rt] ^ state.gpr[d.rb];
            destination = d.ra;
            writes_result = true;
            break;
        case 444: // or
            result = state.gpr[d.rt] | state.gpr[d.rb];
            destination = d.ra;
            writes_result = true;
            break;
        default:
            return StepResult::UnsupportedInstruction;
        }
        break;
    default:
        return StepResult::UnsupportedInstruction;
    }

    if (writes_result) {
        state.gpr[destination] = result;

        if (d.record) {
            update_cr0(state, result, record_32bit ? (std::uint64_t{1} << 31U)
                                                   : (std::uint64_t{1} << 63U));
        }
    }

    if (update_base) state.gpr[d.ra] = updated_address;
    state.pc = branch_taken ? branch_target : state.pc + 4U;
    return StepResult::Executed;
}

// Fetch one big-endian Xenon instruction through the guest virtual address
// space. Execute permission is checked independently from data-read permission.
[[nodiscard]] inline StepResult fetch_virtual_instruction(
    std::uint64_t guest_pc, const MemoryAccess& bus,
    std::uint32_t& instruction) noexcept {
    if (!bus.fetch) return StepResult::MemoryFault;
    std::array<std::uint8_t,4> bytes{};
    if (!bus.fetch(bus.context,guest_pc,bytes)) return StepResult::MemoryFault;
    instruction=(static_cast<std::uint32_t>(bytes[0])<<24U)|
        (static_cast<std::uint32_t>(bytes[1])<<16U)|
        (static_cast<std::uint32_t>(bytes[2])<<8U)|bytes[3];
    return StepResult::Executed;
}

// Architectural exception delivery wrapper for the interpreter. The low-level
// execute() API remains useful for tests/debuggers that want fault results
// without changing PC; guest execution should use this wrapper to enter the
// PowerPC data-storage (0x300) or alignment (0x600) exception vector.
[[nodiscard]] inline StepResult execute_with_exception_delivery(
    XenonThreadState& state, std::uint32_t instruction,
    std::span<std::uint8_t> memory = {},
    std::uint64_t* fault_address = nullptr,
    const MemoryAccess* bus = nullptr,
    GuestMemoryAccessResult* access_result = nullptr) noexcept {
    std::uint64_t local_fault = 0;
    auto* fault = fault_address ? fault_address : &local_fault;
    if (bus && bus->clear_last_access_result)
        bus->clear_last_access_result(bus->context);
    const auto result = execute(state, instruction, memory, fault, bus);
    if (result == StepResult::MemoryFault) {
        GuestMemoryAccessResult local_access_result{};
        auto* reported_access = access_result ? access_result : &local_access_result;
        *reported_access = {};
        if (bus && bus->last_access_result)
            *reported_access = bus->last_access_result(bus->context);
        // For a multi-page operation, the bus records the first chunk that
        // actually failed. Use that effective address for DAR rather than
        // blindly retaining the instruction's initial EA.
        const bool has_precise_access =
            !reported_access->succeeded() &&
            reported_access->length != 0U;
        if (has_precise_access) {
            *fault = reported_access->effective_address;
        }
        const unsigned primary_opcode = instruction >> 26U;
        // D-form integer stores supported by this interpreter. DSISR[6]
        // identifies a store; detailed cause bits require a richer bus result.
        bool store_access =
            primary_opcode == 36U || primary_opcode == 37U ||
            primary_opcode == 38U || primary_opcode == 39U ||
            primary_opcode == 44U || primary_opcode == 45U ||
            primary_opcode == 47U;
        if (primary_opcode == 31U) {
            const unsigned xo = (instruction >> 1U) & 0x3FFU;
            // Indexed integer stores implemented by the X-form decoder.
            // Keep this list aligned with its store classification.
            switch (xo) {
            case 149U: case 181U: case 151U: case 183U:
            case 215U: case 247U: case 407U: case 439U:
            case 662U: case 918U:
                store_access = true;
                break;
            default:
                break;
            }
        }
        // When the memory bus reports the actual failed operation, prefer
        // that access direction over opcode heuristics. This also covers
        // indexed and floating-point stores without extending opcode lists.
        if (has_precise_access)
            store_access = reported_access->access == memory::Access::Write;
        state.raise_data_storage_exception(*fault, store_access);
    } else if (result == StepResult::AlignmentFault)
        state.raise_exception(0x600U, *fault);
    else if (result == StepResult::ProgramException)
        state.raise_exception(0x700U);
    else if (result == StepResult::FloatingPointUnavailable)
        state.raise_exception(0x800U);
    return result;
}

[[nodiscard]] inline StepResult fetch_and_execute_with_exception_delivery(
    XenonThreadState& state, const MemoryAccess& bus,
    GuestMemoryAccessResult* access_result = nullptr) noexcept {
    // Interrupts are sampled at the instruction boundary, before the next
    // guest fetch. Do not nest an asynchronous interrupt while an exception
    // handler is active; RFI clears exception_pending after restoring context.
    if (!state.exception_pending && state.take_pending_interrupt())
        return StepResult::InterruptDelivered;

    std::uint32_t instruction=0;
    if (bus.clear_last_access_result)
        bus.clear_last_access_result(bus.context);
    const auto fetched=fetch_virtual_instruction(state.pc,bus,instruction);
    if (fetched!=StepResult::Executed) {
        if (access_result) {
            *access_result = {};
            if (bus.last_access_result)
                *access_result = bus.last_access_result(bus.context);
        }
        state.raise_exception(0x400U,state.pc);
        return StepResult::MemoryFault;
    }
    return execute_with_exception_delivery(state,instruction,{},nullptr,&bus,access_result);
}

 


} // namespace onix360::cpu
