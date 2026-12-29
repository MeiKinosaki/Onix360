#pragma once
#include "onix360/xex/xex_header.hpp"
#include "onix360/kernel/xex_import_resolver.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include <array>
#include <map>
#include <optional>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace onix360::xex {
struct ImportLibraryRecord {
    std::string name;
    std::uint32_t library_id{}, version{}, minimum_version{};
    std::uint16_t version_name_index{}, import_count{};
    // Each value is a guest virtual address of an import record, not an ordinal.
    std::vector<std::uint32_t> import_thunks;
};
enum class ImportTableError : std::uint8_t {
    Ok, MissingHeader, Truncated, InvalidSize, InvalidStringTable,
    InvalidLibrary, TooManyLibraries, InvalidName, InvalidThunkAddress,
    InvalidThunkRecord, ResourceExhausted
};
struct ImportTable {
    std::vector<ImportLibraryRecord> libraries;
};

[[nodiscard]] inline std::string normalize_import_library_name(std::string_view name) {
    const auto equals_ascii_case_insensitive = [](std::string_view left,
                                                   std::string_view right) {
        if (left.size() != right.size()) return false;
        for (std::size_t i = 0; i < left.size(); ++i) {
            const auto lower = [](unsigned char ch) {
                return ch >= 'A' && ch <= 'Z'
                    ? static_cast<unsigned char>(ch + ('a' - 'A')) : ch;
            };
            if (lower(static_cast<unsigned char>(left[i])) !=
                lower(static_cast<unsigned char>(right[i]))) return false;
        }
        return true;
    };
    if (equals_ascii_case_insensitive(name, "xboxkrnl")) return "xboxkrnl.exe";
    if (equals_ascii_case_insensitive(name, "xam")) return "xam.xex";
    return std::string(name);
}

[[nodiscard]] inline ImportTableError parse_import_table(
    std::span<const std::uint8_t> file, std::uint32_t offset,
    ImportTable& output) {
    auto be16=[&](std::size_t p){return static_cast<std::uint16_t>((file[p]<<8)|file[p+1]);};
    auto be32=[&](std::size_t p){return (std::uint32_t(file[p])<<24)|(std::uint32_t(file[p+1])<<16)|(std::uint32_t(file[p+2])<<8)|file[p+3];};
    if(offset>file.size() || file.size()-offset<12) return ImportTableError::Truncated;
    const auto total=be32(offset), strings_size=be32(offset+4), strings_count=be32(offset+8);
    if(total<12 || total>file.size()-offset || strings_size<4 ||
       strings_size>total-12 || strings_count>256)
        return ImportTableError::InvalidSize;
    const auto strings_begin=std::size_t(offset)+12;
    const auto strings_end=strings_begin+strings_size;
    std::vector<std::string> names;
    std::size_t cursor=strings_begin;
    for(std::uint32_t i=0;i<strings_count;++i) {
        if(cursor>=strings_end) return ImportTableError::InvalidStringTable;
        auto end=cursor;
        while(end<strings_end && file[end]) ++end;
        if(end==strings_end) return ImportTableError::InvalidStringTable;
        if(end==cursor || end-cursor>128) return ImportTableError::InvalidName;
        names.emplace_back(reinterpret_cast<const char*>(file.data()+cursor),end-cursor);
        cursor=end+1;
        cursor=(cursor+3u)&~std::size_t(3u);
        if(cursor>strings_end && i+1<strings_count) return ImportTableError::InvalidStringTable;
    }
    ImportTable parsed;
    cursor=strings_begin+strings_size;
    while(cursor<std::size_t(offset)+total) {
        if(std::size_t(offset)+total-cursor<0x28) return ImportTableError::InvalidLibrary;
        const auto size=be32(cursor);
        if(size<0x28 || size>std::size_t(offset)+total-cursor || (size-0x28)%4)
            return ImportTableError::InvalidLibrary;
        const auto name_index=be16(cursor+0x24);
        const auto count=be16(cursor+0x26);
        if(name_index>=names.size() || count>(size-0x28)/4)
            return ImportTableError::InvalidLibrary;
        ImportLibraryRecord lib;
        lib.name=names[name_index]; lib.library_id=be32(cursor+0x18);
        lib.version=be32(cursor+0x1C); lib.minimum_version=be32(cursor+0x20);
        lib.version_name_index=name_index; lib.import_count=count;
        lib.import_thunks.reserve(count);
        for(std::uint16_t i=0;i<count;++i) lib.import_thunks.push_back(be32(cursor+0x28+i*4));
        parsed.libraries.push_back(std::move(lib));
        if(parsed.libraries.size()>64) return ImportTableError::TooManyLibraries;
        cursor+=size;
    }
    output=std::move(parsed);
    return ImportTableError::Ok;
}

// XEX import records are consumed in order: type 0 is a variable/function
// descriptor; an immediately following type-1 record with the same ordinal
// turns that descriptor into a function import and identifies its code thunk.
// Function descriptors receive the loader marker; variable descriptors receive
// the resolved guest variable address.
[[nodiscard]] inline ImportTableError decode_import_records(
    const ImportTable& table, const memory::PhysicalMemory& guest_memory,
    std::vector<kernel::XexImport>& output) {
    std::vector<kernel::XexImport> decoded;
    for (const auto& library : table.libraries) {
        const std::string library_name = normalize_import_library_name(library.name);
        // XEX records are consumed in sequence: a type-0 value
        // descriptor for a function is immediately followed by its type-1
        // executable thunk with the same ordinal. This matches the loader
        // behavior documented by Xenia's SetupLibraryImports.
        std::optional<std::size_t> pending_function_descriptor;
        for (const auto address : library.import_thunks) {
            if ((address & 3U) != 0 ||
                guest_memory.check_access(address, 4, memory::Access::Read) !=
                    memory::MemoryResult::Ok)
                return ImportTableError::InvalidThunkAddress;
            std::array<std::uint8_t, 4> bytes{};
            if (guest_memory.read(address, bytes) != memory::MemoryResult::Ok)
                return ImportTableError::InvalidThunkAddress;
            const std::uint32_t value = (std::uint32_t(bytes[0]) << 24U) |
                (std::uint32_t(bytes[1]) << 16U) |
                (std::uint32_t(bytes[2]) << 8U) | bytes[3];
            const auto type = static_cast<std::uint8_t>(value >> 24U);
            const auto ordinal = static_cast<std::uint16_t>(value);
            if (type == 0U) {
                // Each type-0 record starts a new descriptor; only a
                // following type-1 record can turn the immediately previous
                // descriptor into a function import.
                pending_function_descriptor = decoded.size();
                decoded.push_back({library_name, ordinal, 0,
                    kernel::ImportKind::Variable, address});
            } else if (type == 1U) {
                if (!pending_function_descriptor)
                    return ImportTableError::InvalidThunkRecord;
                auto& item = decoded[*pending_function_descriptor];
                if (item.ordinal != ordinal)
                    return ImportTableError::InvalidThunkRecord;
                item.kind = kernel::ImportKind::Function;
                item.thunk_address = address;
                pending_function_descriptor.reset();
            } else {
                return ImportTableError::InvalidThunkRecord;
            }
        }
        // A type-0 record without a matching function thunk is a variable
        // import, and therefore remains a valid standalone descriptor.
    }
    output = std::move(decoded);
    return ImportTableError::Ok;
}

// Decode import records from guest virtual addresses. The import-library
// table stores Xenon VAs; reading them as physical offsets bypasses the MMU
// and is incorrect once the image is mapped at a non-identity address.
[[nodiscard]] inline ImportTableError decode_import_records_virtual(
    const ImportTable& table, const memory::AddressSpace& address_space,
    const memory::PhysicalMemory& guest_memory,
    std::vector<kernel::XexImport>& output) {
    std::vector<kernel::XexImport> decoded;
    for (const auto& library : table.libraries) {
        const std::string library_name = normalize_import_library_name(library.name);
        std::optional<std::size_t> pending_function_descriptor;
        for (const auto address : library.import_thunks) {
            if ((address & 3U) != 0)
                return ImportTableError::InvalidThunkAddress;
            const auto translated = address_space.translate_range(
                address, 4, memory::Access::Read, guest_memory);
            if (translated.result != memory::MemoryResult::Ok)
                return ImportTableError::InvalidThunkAddress;
            std::array<std::uint8_t, 4> bytes{};
            if (guest_memory.read(translated.physical_address, bytes) !=
                memory::MemoryResult::Ok)
                return ImportTableError::InvalidThunkAddress;
            const std::uint32_t value = (std::uint32_t(bytes[0]) << 24U) |
                (std::uint32_t(bytes[1]) << 16U) |
                (std::uint32_t(bytes[2]) << 8U) | bytes[3];
            const auto type = static_cast<std::uint8_t>(value >> 24U);
            const auto ordinal = static_cast<std::uint16_t>(value);
            if (type == 0U) {
                pending_function_descriptor = decoded.size();
                decoded.push_back({library_name, ordinal, 0,
                    kernel::ImportKind::Variable, address});
            } else if (type == 1U) {
                if (!pending_function_descriptor)
                    return ImportTableError::InvalidThunkRecord;
                auto& item = decoded[*pending_function_descriptor];
                if (item.ordinal != ordinal)
                    return ImportTableError::InvalidThunkRecord;
                item.kind = kernel::ImportKind::Function;
                item.thunk_address = address;
                pending_function_descriptor.reset();
            } else {
                return ImportTableError::InvalidThunkRecord;
            }
        }
    }
    output = std::move(decoded);
    return ImportTableError::Ok;
}

// End-to-end bridge: parse/decode the guest thunk records, then resolve
// each ordinal through the registered kernel/XAM export table.
[[nodiscard]] inline ImportTableError resolve_import_table(
    const ImportTable& table, memory::PhysicalMemory& guest_memory,
    const kernel::XexImportResolver& resolver,
    kernel::ImportResolveError& resolution_error) {
    std::vector<kernel::XexImport> imports;
    const auto decoded = decode_import_records(table, guest_memory, imports);
    if (decoded != ImportTableError::Ok) return decoded;
    resolution_error = resolver.resolve(imports, guest_memory);
    return ImportTableError::Ok;
}

[[nodiscard]] inline ImportTableError parse_import_table(
    std::span<const std::uint8_t> file, const Header& header,
    ImportTable& output) {
    if (!header.has_import_libraries) return ImportTableError::MissingHeader;
    return parse_import_table(file, header.import_libraries_offset, output);
}
} // namespace onix360::xex
