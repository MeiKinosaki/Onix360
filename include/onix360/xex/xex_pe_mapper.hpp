#pragma once

#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <new>
#include <stdexcept>
#include <span>
#include <vector>
#include <utility>

namespace onix360::xex {

enum class PeMapError : std::uint8_t {
    None, TooSmall, BadDosSignature, BadPeSignature, WrongMachine,
    InvalidOptionalHeader, InvalidSectionTable, InvalidImageRange, InvalidEntryPoint,
    InvalidRelocations, UnsupportedRelocation, MemoryFailure, MissingRelocations,
    ResourceExhausted
};

// RawSections reads each section from PointerToRawData, as in a conventional PE file.
// MemoryImage treats the transformed XEX payload as an image already laid out by RVA.
// Auto selects MemoryImage only when every section's raw byte range is present at its RVA;
// otherwise it retains the conventional RawSections behavior.
enum class PeImageLayout : std::uint8_t { RawSections, MemoryImage, Auto };

struct PeMapResult {
    PeMapError error{PeMapError::None};
    std::uint32_t image_base{};
    std::uint32_t image_size{};
    std::uint32_t entry_rva{};
    std::uint32_t stack_reserve_size{};
    std::uint32_t stack_commit_size{};
    std::uint64_t mapped_entry{};
    std::vector<memory::AddressSpace::PageMapping> page_mappings{};
    [[nodiscard]] explicit operator bool() const noexcept {
        return error == PeMapError::None;
    }
};

class XexPeMapper {
public:
    static constexpr std::uint16_t kPowerPcBeMachine = 0x01F2;
    static constexpr std::uint16_t kPe32Magic = 0x010B;
    static constexpr std::uint16_t kXboxSubsystem = 14;

    // Read PE SizeOfImage without allocating the mapped image.
    [[nodiscard]] static std::optional<std::uint32_t> image_size(
        std::span<const std::uint8_t> image) noexcept {
        if (image.size() < 0x40 || le16(image, 0) != 0x5A4D) return std::nullopt;
        const auto pe_offset = le32(image, 0x3C);
        if (!range(image.size(), pe_offset, 24) ||
            le32(image, static_cast<std::size_t>(pe_offset)) != 0x00004550)
            return std::nullopt;
        const auto coff = static_cast<std::size_t>(pe_offset) + 4;
        const auto optional_size = le16(image, coff + 16);
        const auto optional = coff + 20;
        if (optional_size < 60 || !range(image.size(), optional, optional_size) ||
            le16(image, optional) != kPe32Magic) return std::nullopt;
        const auto size = le32(image, optional + 56);
        if (size == 0 || size > 512u * 1024u * 1024u) return std::nullopt;
        return size;
    }

    [[nodiscard]] static PeMapResult map(
        std::span<const std::uint8_t> image,
        memory::PhysicalMemory& memory,
        std::uint64_t physical_base,
        std::uint32_t guest_image_base,
        std::uint32_t xex_entry_point = 0,
        PeImageLayout layout = PeImageLayout::RawSections) {
        PeMapResult result;
        try {
        if (image.size() < 0x40) return fail(PeMapError::TooSmall);
        if (le16(image, 0) != 0x5A4D) return fail(PeMapError::BadDosSignature);
        const auto pe_offset = le32(image, 0x3C);
        if (!range(image.size(), pe_offset, 24)) return fail(PeMapError::BadPeSignature);
        if (le32(image, pe_offset) != 0x00004550) return fail(PeMapError::BadPeSignature);
        const auto coff = static_cast<std::size_t>(pe_offset) + 4;
        if (le16(image, coff) != kPowerPcBeMachine) return fail(PeMapError::WrongMachine);
        const auto section_count = le16(image, coff + 2);
        const auto optional_size = le16(image, coff + 16);
        const auto optional = coff + 20;
        if (optional_size < 96 || !range(image.size(), optional, optional_size))
            return fail(PeMapError::InvalidOptionalHeader);
        if (le16(image, optional) != kPe32Magic ||
            le16(image, optional + 68) != kXboxSubsystem)
            return fail(PeMapError::InvalidOptionalHeader);
        const auto entry_rva = le32(image, optional + 16);
        const auto preferred_base = le32(image, optional + 28);
        const auto section_alignment = le32(image, optional + 32);
        const auto file_alignment = le32(image, optional + 36);
        const auto size_of_image = le32(image, optional + 56);
        const auto size_of_headers = le32(image, optional + 60);
        // Preserve PE32 stack sizing for guest ABI setup; mapping does not
        // allocate or assume a guest stack.
        const auto stack_reserve_size = le32(image, optional + 72);
        const auto stack_commit_size = le32(image, optional + 76);
        const auto directory_count = le32(image, optional + 92);
        const auto selected_entry_rva = xex_entry_point == 0 ? entry_rva :
            (xex_entry_point >= guest_image_base ? xex_entry_point - guest_image_base : 0xFFFFFFFFu);
        const auto is_power_of_two = [](std::uint32_t value) noexcept {
            return value != 0 && (value & (value - 1u)) == 0;
        };
        // PE32 requires power-of-two section/file alignment. Standard images
        // use 512-byte to 64-KiB file alignment; low-alignment images must use
        // the same value for both fields. The complete image and headers must
        // end on their declared alignment boundaries.
        if (!is_power_of_two(section_alignment) ||
            !is_power_of_two(file_alignment) ||
            file_alignment > 0x10000u ||
            section_alignment < file_alignment ||
            (section_alignment < memory::PhysicalMemory::page_size
                ? section_alignment != file_alignment
                : file_alignment < 0x200u) ||
            (size_of_image % section_alignment) != 0u ||
            (size_of_headers % file_alignment) != 0u)
            return fail(PeMapError::InvalidOptionalHeader);
        if (size_of_image == 0 || size_of_image > 512u * 1024u * 1024u ||
            size_of_headers == 0 || size_of_headers > image.size() || size_of_headers > size_of_image ||
            selected_entry_rva >= size_of_image)
            return fail(PeMapError::InvalidImageRange);
        const auto section_table = optional + optional_size;
        const std::uint64_t section_bytes = static_cast<std::uint64_t>(section_count) * 40u;
        if (section_count == 0 || section_count > 96 ||
            !range(image.size(), section_table, section_bytes))
            return fail(PeMapError::InvalidSectionTable);
        if (layout == PeImageLayout::Auto) {
            bool memory_image_ranges_fit = true;
            bool raw_section_ranges_fit = true;
            for (std::uint16_t i = 0; i < section_count; ++i) {
                const auto sh = section_table + static_cast<std::size_t>(i) * 40u;
                const auto virtual_address = le32(image, sh + 12);
                const auto raw_offset = le32(image, sh + 20);
                const auto raw_size = le32(image, sh + 16);
                if (raw_size != 0) {
                    memory_image_ranges_fit = memory_image_ranges_fit &&
                        range(image.size(), virtual_address, raw_size);
                    raw_section_ranges_fit = raw_section_ranges_fit &&
                        range(image.size(), raw_offset, raw_size);
                }
            }
            // If both representations are plausible, prefer conventional PE
            // semantics. The XEX loader knows its transformed payload format
            // and selects MemoryImage explicitly instead of guessing.
            layout = memory_image_ranges_fit && !raw_section_ranges_fit
                ? PeImageLayout::MemoryImage : PeImageLayout::RawSections;
        }
        // AddressSpace installs loader-produced mappings at 4 KiB granularity.
        // Reject misaligned bases before staging or writing the image; otherwise
        // the returned page map would be rejected only after RAM was modified.
        constexpr auto page_mask = memory::PhysicalMemory::page_size - 1u;
        if ((physical_base & page_mask) != 0U ||
            (guest_image_base & page_mask) != 0U)
            return fail(PeMapError::InvalidImageRange);
        if (physical_base > memory.size() || size_of_image > memory.size() - physical_base ||
            guest_image_base > std::numeric_limits<std::uint32_t>::max() - size_of_image)
            return fail(PeMapError::MemoryFailure);

        // Preflight the entire physical destination before writing any image
        // bytes. A denied page must not leave earlier pages partially mapped.
        if (memory.check_access(physical_base, size_of_image,
                                memory::Access::Write) != memory::MemoryResult::Ok)
            return fail(PeMapError::MemoryFailure);

        std::vector<std::uint8_t> mapped(size_of_image, 0);
        std::copy_n(image.begin(), size_of_headers, mapped.begin());
        if (layout == PeImageLayout::MemoryImage)
            std::copy_n(image.begin(), std::min<std::size_t>(image.size(), size_of_image),
                        mapped.begin());
        std::vector<std::uint8_t> page_access(
            (static_cast<std::size_t>(size_of_image) + memory::PhysicalMemory::page_size - 1) /
                memory::PhysicalMemory::page_size,
            0);
        const auto header_last_page = (static_cast<std::size_t>(size_of_headers) - 1u) /
                                      memory::PhysicalMemory::page_size;
        for (std::size_t page = 0; page <= header_last_page; ++page)
            page_access[page] |= static_cast<std::uint8_t>(memory::Access::Read);

        // PE sections must occupy disjoint virtual ranges. Overlapping
        // sections make page-level R/W/X permissions ambiguous and can
        // accidentally widen executable or writable access after mapping.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> section_ranges;
        section_ranges.reserve(section_count);
        // In conventional PE layout, raw file ranges must also be disjoint.
        // Otherwise two sections can alias the same source bytes even though
        // their destination RVAs do not overlap.
        std::vector<std::pair<std::uint64_t, std::uint64_t>> raw_section_ranges;
        raw_section_ranges.reserve(section_count);
        for (std::uint16_t i = 0; i < section_count; ++i) {
            const auto sh = section_table + static_cast<std::size_t>(i) * 40u;
            const auto virtual_size = le32(image, sh + 8);
            const auto virtual_address = le32(image, sh + 12);
            const auto raw_size = le32(image, sh + 16);
            const auto span = std::max(virtual_size, raw_size);
            if (span == 0) continue;
            // Section RVAs obey SectionAlignment in both transformed XEX
            // memory images and conventional PE files.
            if ((virtual_address % section_alignment) != 0u)
                return fail(PeMapError::InvalidSectionTable);
            if (layout == PeImageLayout::RawSections && raw_size != 0) {
                const auto raw_offset = le32(image, sh + 20);
                if ((raw_offset % file_alignment) != 0u ||
                    (raw_size % file_alignment) != 0u)
                    return fail(PeMapError::InvalidSectionTable);
            }
            if (virtual_address < size_of_headers ||
                virtual_address > size_of_image ||
                span > size_of_image - virtual_address)
                return fail(PeMapError::InvalidSectionTable);
            const auto section_end = virtual_address + span;
            for (const auto& [other_begin, other_end] : section_ranges) {
                if (virtual_address < other_end && other_begin < section_end)
                    return fail(PeMapError::InvalidSectionTable);
            }
            section_ranges.emplace_back(virtual_address, section_end);

            if (layout == PeImageLayout::RawSections) {
                const auto raw_size = le32(image, sh + 16);
                const auto raw_offset = le32(image, sh + 20);
                if (raw_size != 0) {
                    if (raw_offset < size_of_headers ||
                        !range(image.size(), raw_offset, raw_size))
                        return fail(PeMapError::InvalidSectionTable);
                    const auto raw_end = static_cast<std::uint64_t>(raw_offset) + raw_size;
                    for (const auto& [other_begin, other_end] : raw_section_ranges) {
                        if (raw_offset < other_end && other_begin < raw_end)
                            return fail(PeMapError::InvalidSectionTable);
                    }
                    raw_section_ranges.emplace_back(raw_offset, raw_end);
                }
            }
        }

        // PowerPC instructions are four-byte aligned. Reject a malformed
        // entry RVA here, before allocating/staging or committing guest memory.
        if ((selected_entry_rva & 3U) != 0U)
            return fail(PeMapError::InvalidEntryPoint);

        // The entry point must resolve to bytes in an executable PE section.
        // Merely checking SizeOfImage allowed malformed images to jump into
        // headers, gaps, or non-executable data after a successful map.
        bool entry_point_is_executable = false;
        for (std::uint16_t i = 0; i < section_count; ++i) {
            const auto sh = section_table + static_cast<std::size_t>(i) * 40u;
            const auto virtual_size = le32(image, sh + 8);
            const auto virtual_address = le32(image, sh + 12);
            const auto raw_size = le32(image, sh + 16);
            const auto span = std::max(virtual_size, raw_size);
            const auto characteristics = le32(image, sh + 36);
            if ((characteristics & 0x20000000u) != 0 &&
                selected_entry_rva >= virtual_address &&
                static_cast<std::uint64_t>(selected_entry_rva) <
                    static_cast<std::uint64_t>(virtual_address) + span) {
                entry_point_is_executable = true;
                break;
            }
        }
        if (!entry_point_is_executable)
            return fail(PeMapError::InvalidEntryPoint);

        for (std::uint16_t i = 0; i < section_count; ++i) {
            const auto sh = section_table + static_cast<std::size_t>(i) * 40u;
            const auto virtual_size = le32(image, sh + 8);
            const auto virtual_address = le32(image, sh + 12);
            const auto raw_size = le32(image, sh + 16);
            const auto raw_offset = le32(image, sh + 20);
            const auto characteristics = le32(image, sh + 36);
            const auto copy_size = raw_size;
            if (virtual_address > size_of_image ||
                std::max(virtual_size, raw_size) > size_of_image - virtual_address ||
                (layout == PeImageLayout::RawSections &&
                 (!range(image.size(), raw_offset, copy_size) ||
                  (copy_size != 0 && raw_offset < size_of_headers))) ||
                (layout == PeImageLayout::MemoryImage &&
                 !range(image.size(), virtual_address, copy_size)))
                return fail(PeMapError::InvalidSectionTable);
            if (copy_size && layout == PeImageLayout::RawSections)
                std::copy_n(image.begin() + raw_offset, copy_size, mapped.begin() + virtual_address);
            const auto mapped_section_span = std::max(virtual_size, raw_size);
            const auto first_page = virtual_address / memory::PhysicalMemory::page_size;
            const auto last_page = (virtual_address +
                std::max(mapped_section_span, 1u) - 1u) /
                memory::PhysicalMemory::page_size;
            std::uint8_t access = 0;
            if (characteristics & 0x40000000u)
                access |= static_cast<std::uint8_t>(memory::Access::Read);
            if (characteristics & 0x80000000u)
                access |= static_cast<std::uint8_t>(memory::Access::Write);
            if (characteristics & 0x20000000u)
                access |= static_cast<std::uint8_t>(memory::Access::Execute);
            for (auto page = first_page; page <= last_page && page < page_access.size(); ++page) {
                const auto combined = static_cast<std::uint8_t>(page_access[page] | access);
                const auto writable = (combined &
                    static_cast<std::uint8_t>(memory::Access::Write)) != 0;
                const auto executable = (combined &
                    static_cast<std::uint8_t>(memory::Access::Execute)) != 0;
                // PhysicalMemory enforces permissions at page granularity.
                // If distinct PE sections share a page, unioning their flags
                // must not silently create a writable-executable page.
                if (writable && executable)
                    return fail(PeMapError::InvalidSectionTable);
                page_access[page] = combined;
            }
        }

        // A moved PE image without a relocation directory cannot safely
        // execute at the requested guest base. Never silently keep preferred
        // absolute addresses when the loader had to relocate the image.
        const std::int64_t relocation_delta =
            static_cast<std::int64_t>(guest_image_base) -
            static_cast<std::int64_t>(preferred_base);
        const bool has_relocation_directory =
            directory_count > 5 && optional_size >= 96 + 6 * 8;
        if (!has_relocation_directory && relocation_delta != 0)
            return fail(PeMapError::MissingRelocations);
        // Apply PE32 HIGHLOW relocations only; all other non-ABSOLUTE forms
        // are rejected instead of silently producing a corrupt image.
        if (has_relocation_directory) {
            const auto reloc_rva = le32(image, optional + 96 + 5 * 8);
            const auto reloc_size = le32(image, optional + 96 + 5 * 8 + 4);
            if (!reloc_rva && !reloc_size && relocation_delta != 0)
                return fail(PeMapError::MissingRelocations);
            // No rebasing is required at the preferred image base. Some retail
            // payloads carry a non-empty but zero-filled relocation directory;
            // do not parse an unused directory unless its contents are needed.
            if ((reloc_rva || reloc_size) && relocation_delta != 0) {
                if (!reloc_rva || reloc_size < 8 || (reloc_size & 3u) != 0u ||
                    reloc_rva > mapped.size() || reloc_size > mapped.size() - reloc_rva)
                    return fail(PeMapError::InvalidRelocations);
                // The relocation directory itself must be backed by one
                // declared section. SizeOfImage also includes headers and
                // alignment gaps, which are not valid metadata storage.
                bool directory_is_in_section = false;
                const auto reloc_end = static_cast<std::uint64_t>(reloc_rva) + reloc_size;
                for (std::uint16_t section_index = 0;
                     section_index < section_count; ++section_index) {
                    const auto directory_sh = section_table +
                        static_cast<std::size_t>(section_index) * 40u;
                    const auto directory_virtual_size = le32(image, directory_sh + 8);
                    const auto directory_virtual_address = le32(image, directory_sh + 12);
                    const auto directory_raw_size = le32(image, directory_sh + 16);
                    // Raw PE files must physically contain the directory
                    // in the section's raw bytes; virtual zero-fill is not
                    // initialized relocation metadata. MemoryImage instead
                    // requires the transformed input to contain those RVA bytes.
                    const auto directory_span = layout == PeImageLayout::RawSections
                        ? directory_raw_size
                        : std::max(directory_virtual_size, directory_raw_size);
                    const auto directory_section_end =
                        static_cast<std::uint64_t>(directory_virtual_address) +
                        directory_span;
                    const bool directory_source_bytes_exist =
                        layout != PeImageLayout::MemoryImage ||
                        range(image.size(), reloc_rva, reloc_size);
                    if (directory_source_bytes_exist &&
                        reloc_rva >= directory_virtual_address &&
                        reloc_end <= directory_section_end) {
                        directory_is_in_section = true;
                        break;
                    }
                }
                if (!directory_is_in_section)
                    return fail(PeMapError::InvalidRelocations);
                const std::int64_t delta = relocation_delta;
                std::size_t cursor = reloc_rva;
                const std::size_t end = cursor + reloc_size;
                // A single image word must not be rebased more than once.
                // Keep the set local to this mapping transaction so duplicate
                // entries across separate blocks are rejected as well.
                std::vector<std::uint32_t> relocated_targets;
                while (cursor < end) {
                    if (end - cursor < 8) return fail(PeMapError::InvalidRelocations);
                    const auto page_rva = le32(mapped, cursor);
                    const auto block_size = le32(mapped, cursor + 4);
                    // Each IMAGE_BASE_RELOCATION block describes one 4 KiB
                    // page. Reject unaligned or out-of-image page bases before
                    // interpreting any 12-bit per-entry offsets.
                    if ((page_rva & 0x0FFFu) != 0 || page_rva >= mapped.size())
                        return fail(PeMapError::InvalidRelocations);
                    if (block_size < 8 || block_size > end - cursor ||
                        (block_size & 3u) != 0u)
                        return fail(PeMapError::InvalidRelocations);
                    for (std::size_t off = cursor + 8; off < cursor + block_size; off += 2) {
                        const auto item = le16(mapped, off);
                        const auto type = item >> 12;
                        const auto target = static_cast<std::uint64_t>(page_rva) + (item & 0x0FFFu);
                        if (type == 0) continue;
                        if (type != 3)
                            return fail(PeMapError::UnsupportedRelocation);
                        if (target > mapped.size() || 4 > mapped.size() - target)
                            return fail(PeMapError::InvalidRelocations);
                        // Relocation targets must belong wholly to one declared
                        // section. SizeOfImage also contains headers and alignment
                        // gaps; patching those bytes can turn malformed metadata
                        // into a guest pointer while still passing a flat bounds check.
                        bool target_is_in_section = false;
                        const auto target_access_end = target + 4u;
                        for (std::uint16_t section_index = 0;
                             section_index < section_count; ++section_index) {
                            const auto target_sh = section_table +
                                static_cast<std::size_t>(section_index) * 40u;
                            const auto target_virtual_size = le32(image, target_sh + 8);
                            const auto target_virtual_address = le32(image, target_sh + 12);
                            const auto target_raw_size = le32(image, target_sh + 16);
                            const auto target_span = std::max(target_virtual_size, target_raw_size);
                            const auto target_end = static_cast<std::uint64_t>(
                                target_virtual_address) + target_span;
                            const auto target_raw_end = static_cast<std::uint64_t>(
                                target_virtual_address) + target_raw_size;
                            // A HIGHLOW fixup must be wholly owned by exactly one
                            // section. Merely finding one containing section is not
                            // sufficient: malformed overlapping sections can make a
                            // four-byte fixup straddle ownership boundaries.
                            if (target < target_end &&
                                target_access_end > target_virtual_address) {
                                const bool wholly_owned =
                                    target >= target_virtual_address &&
                                    target_access_end <= target_end;
                                // A HIGHLOW fixup changes initialized pointer bytes,
                                // never zero-fill. MemoryImage requires those bytes
                                // to exist in the transformed input at the target RVA.
                                const bool target_source_bytes_exist =
                                    layout == PeImageLayout::RawSections
                                        ? target_access_end <= target_raw_end
                                        : range(image.size(), target, 4u);
                                if (!wholly_owned || !target_source_bytes_exist ||
                                    target_is_in_section)
                                    return fail(PeMapError::InvalidRelocations);
                                target_is_in_section = true;
                            }
                        }
                        if (!target_is_in_section)
                            return fail(PeMapError::InvalidRelocations);
                        const auto target_rva = static_cast<std::uint32_t>(target);
                        if (std::find(relocated_targets.begin(), relocated_targets.end(),
                                      target_rva) != relocated_targets.end())
                            return fail(PeMapError::InvalidRelocations);
                        relocated_targets.push_back(target_rva);
                        // The image machine is PowerPC big-endian. PE headers and relocation
                        // directory fields are little-endian, but relocated guest
                        // pointers inside the mapped image use target byte order.
                        const auto old_value = be32(mapped, static_cast<std::size_t>(target));
                        const auto new_value = static_cast<std::uint32_t>(
                            static_cast<std::uint64_t>(old_value) + delta);
                        put_be32(mapped, static_cast<std::size_t>(target), new_value);
                    }
                    cursor += block_size;
                }
            }
        }

        // Finish every potentially allocating part of the result before
        // mutating guest RAM. In particular, a page_mappings allocation failure
        // must not escape after the image bytes or physical permissions changed.
        result.image_base = guest_image_base;
        result.image_size = size_of_image;
        result.entry_rva = selected_entry_rva;
        result.stack_reserve_size = stack_reserve_size;
        result.stack_commit_size = stack_commit_size;
        result.mapped_entry = physical_base + selected_entry_rva;
        result.page_mappings.reserve(page_access.size());
        for (std::size_t page = 0; page < page_access.size(); ++page) {
            if (page_access[page] == 0) continue;
            const auto offset = page * memory::PhysicalMemory::page_size;
            result.page_mappings.push_back({
                static_cast<std::uint64_t>(guest_image_base) + offset,
                physical_base + offset,
                page_access[page]});
        }

        // Prepare the complete permission transaction before publishing bytes.
        std::vector<memory::PhysicalMemory::PagePermissionRange> permission_ranges;
        permission_ranges.reserve(page_access.size());
        for (std::size_t page = 0; page < page_access.size(); ++page) {
            const auto offset = page * memory::PhysicalMemory::page_size;
            const auto length = std::min(memory::PhysicalMemory::page_size,
                                         mapped.size() - offset);
            permission_ranges.push_back({
                physical_base + offset, length, page_access[page]});
        }

        // All parsing, relocation, allocations, and permission-range validation
        // are complete before the backing bytes and page permissions are published.
        if (memory.check_access(physical_base, mapped.size(), memory::Access::Write) !=
            memory::MemoryResult::Ok ||
            memory.publish_backing_with_permissions(
                physical_base, mapped, permission_ranges) !=
                memory::MemoryResult::Ok)
            return fail(PeMapError::MemoryFailure);
        return result;
        } catch (const std::bad_alloc&) {
            // All dynamic storage is staged before publish_backing_with_permissions.
            // Resource exhaustion therefore returns an error without publishing
            // partial image bytes or page permissions.
            return fail(PeMapError::ResourceExhausted);
        } catch (const std::length_error&) {
            // A container rejected an unrepresentable staging size. Treat this
            // as an input/resource limit rather than leaking a C++ exception.
            return fail(PeMapError::ResourceExhausted);
        }
    }

private:
    static PeMapResult fail(PeMapError error) { return {error}; }
    static bool range(std::size_t size, std::uint64_t offset, std::uint64_t length) {
        return offset <= size && length <= size - offset;
    }
    static std::uint16_t le16(std::span<const std::uint8_t> b, std::size_t o) {
        return static_cast<std::uint16_t>(b[o] | (static_cast<std::uint16_t>(b[o + 1]) << 8));
    }
    static std::uint32_t le32(std::span<const std::uint8_t> b, std::size_t o) {
        return static_cast<std::uint32_t>(b[o]) |
            (static_cast<std::uint32_t>(b[o + 1]) << 8) |
            (static_cast<std::uint32_t>(b[o + 2]) << 16) |
            (static_cast<std::uint32_t>(b[o + 3]) << 24);
    }
    static std::uint32_t be32(std::span<const std::uint8_t> b, std::size_t o) {
        return (static_cast<std::uint32_t>(b[o]) << 24) |
            (static_cast<std::uint32_t>(b[o + 1]) << 16) |
            (static_cast<std::uint32_t>(b[o + 2]) << 8) |
            static_cast<std::uint32_t>(b[o + 3]);
    }
    static void put_be32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
        b[o] = static_cast<std::uint8_t>(v >> 24);
        b[o + 1] = static_cast<std::uint8_t>(v >> 16);
        b[o + 2] = static_cast<std::uint8_t>(v >> 8);
        b[o + 3] = static_cast<std::uint8_t>(v);
    }
};

} // namespace onix360::xex
