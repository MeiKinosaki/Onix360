#pragma once

#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"

#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <new>
#include <stdexcept>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace onix360::kernel {

// The kind is taken from the decoded XEX import record, never guessed from
// the ordinal. Function addresses must be registered Xenon guest trampolines;
// variable addresses must point at guest-resident storage.
enum class ImportKind : std::uint8_t { Function = 1, Variable = 2 };

struct XexImport {
    std::string library;
    std::uint16_t ordinal{};
    std::uint64_t thunk_address{};
    ImportKind kind{ImportKind::Function};
    // Address of the 32-bit XEX metadata record; never a patch destination.
    std::uint64_t value_address{};
};

struct KernelExport {
    std::string library;
    std::uint16_t ordinal{};
    std::uint32_t guest_address{};
    ImportKind kind{ImportKind::Function};
};

enum class ImportResolveError : std::uint8_t {
    None, DuplicateExport, MissingExport, InvalidThunk, MemoryWriteFailed,
    KindMismatch, InvalidGuestAddress, DuplicateThunk, TranslationFailed,
    ResourceExhausted
};

class XexImportResolver {
public:
    [[nodiscard]] bool has_export(std::string_view library, std::uint16_t ordinal) const {
        return exports_.find(make_key(library, ordinal)) != exports_.end();
    }

    [[nodiscard]] bool register_export(KernelExport item) {
        if (item.library.empty() || item.guest_address == 0 ||
            (item.kind != ImportKind::Function && item.kind != ImportKind::Variable))
            return false;
        const auto key = make_key(item.library, item.ordinal);
        return exports_.emplace(key, ExportTarget{item.guest_address, item.kind}).second;
    }

    // Resolve XEX import locations expressed as Xenon guest virtual addresses.
    // Translate and permission-check every destination before staging any patch.
    [[nodiscard]] ImportResolveError resolve_virtual(
        std::span<const XexImport> imports,
        const memory::AddressSpace& address_space,
        memory::PhysicalMemory& guest_memory,
        std::uint64_t* failed_address = nullptr,
        memory::MemoryResult* failed_result = nullptr) const {
        try {
        const auto report_failure = [&](std::uint64_t address, memory::MemoryResult result) {
            if (failed_address) *failed_address = address;
            if (failed_result) *failed_result = result;
        };
        std::vector<XexImport> physical_imports;
        physical_imports.reserve(imports.size());
        for (const auto& item : imports) {
            XexImport translated = item;
            if (item.kind == ImportKind::Function) {
                const auto thunk = address_space.translate_range(
                    item.thunk_address, 16, memory::Access::Execute, guest_memory);
                if (thunk.result != memory::MemoryResult::Ok) {
                    report_failure(item.thunk_address, thunk.result);
                    return ImportResolveError::TranslationFailed;
                }
                translated.thunk_address = thunk.physical_address;
            }
            const auto slot = address_space.translate_range(
                item.value_address, 4, memory::Access::Write, guest_memory);
            if (slot.result != memory::MemoryResult::Ok) {
                report_failure(item.value_address, slot.result);
                return ImportResolveError::TranslationFailed;
            }
            translated.value_address = slot.physical_address;
            physical_imports.push_back(std::move(translated));
        }
        return resolve_with_executable_thunk_write(
            physical_imports, guest_memory, true);
        } catch (const std::bad_alloc&) {
            return ImportResolveError::ResourceExhausted;
        } catch (const std::length_error&) {
            return ImportResolveError::ResourceExhausted;
        }
    }

    [[nodiscard]] ImportResolveError resolve(
        std::span<const XexImport> imports,
        memory::PhysicalMemory& guest_memory) const {
        return resolve_with_executable_thunk_write(imports, guest_memory, false);
    }

    // The virtual loader may patch an executable thunk while preserving the
    // guest's final RX permissions. Validate Execute through the MMU first,
    // then use the privileged backing-write path for only that code patch.
    [[nodiscard]] ImportResolveError resolve_with_executable_thunk_write(
        std::span<const XexImport> imports,
        memory::PhysicalMemory& guest_memory,
        bool privileged_executable_thunks) const {
        try {
        struct Patch {
            std::uint64_t address{};
            std::array<std::uint8_t, 16> bytes{};
            std::size_t size{};
            bool executable_code{};
        };
        std::vector<Patch> patches;
        patches.reserve(imports.size() * 2U);

        const auto append_patch = [&](std::uint64_t address,
                                      std::span<const std::uint8_t> bytes,
                                      std::vector<Patch>& staged,
                                      bool executable_code = false) -> bool {
            const auto access = executable_code && privileged_executable_thunks
                ? memory::Access::Execute : memory::Access::Write;
            if (address == 0 || bytes.empty() || bytes.size() > 16 ||
                guest_memory.check_access(address, bytes.size(), access) !=
                    memory::MemoryResult::Ok)
                return false;
            const auto end = address + bytes.size();
            for (const auto& prior : staged) {
                const auto prior_end = prior.address + prior.size;
                if (address < prior_end && prior.address < end) return false;
            }
            Patch patch{};
            patch.address = address;
            patch.size = bytes.size();
            patch.executable_code = executable_code && privileged_executable_thunks;
            std::copy(bytes.begin(), bytes.end(), patch.bytes.begin());
            staged.push_back(patch);
            return true;
        };
        const auto encode_be32 = [](std::uint32_t value) {
            return std::array<std::uint8_t, 4>{
                static_cast<std::uint8_t>(value >> 24U),
                static_cast<std::uint8_t>(value >> 16U),
                static_cast<std::uint8_t>(value >> 8U),
                static_cast<std::uint8_t>(value)};
        };

        // Stage both the import value slot and executable function thunk.
        // No guest bytes are changed unless every import in the batch validates.
        for (const auto& item : imports) {
            if (item.library.empty() ||
                (item.kind != ImportKind::Function && item.kind != ImportKind::Variable))
                return ImportResolveError::MissingExport;
            const auto found = exports_.find(make_key(item.library, item.ordinal));
            if (found == exports_.end()) return ImportResolveError::MissingExport;
            if (found->second.kind != item.kind) return ImportResolveError::KindMismatch;

            if (item.kind == ImportKind::Function) {
                if (item.thunk_address == 0 ||
                    guest_memory.check_access(item.thunk_address, 16, memory::Access::Write) !=
                        memory::MemoryResult::Ok)
                    return ImportResolveError::InvalidThunk;

                // Match Xenia's reverse-engineered kernel import thunk:
                // sc with LEV=2, blr, nop, nop. The runtime dispatches this
                // special call by the guest thunk PC, not by an invented
                // direct branch to a host address.
                const std::array<std::uint32_t, 4> code{
                    0x44000042U, // sc 2 (Onix360 kernel-import dispatch)
                    0x4E800020U, // blr
                    0x60000000U, // nop
                    0x60000000U  // nop
                };
                std::array<std::uint8_t, 16> thunk_code{};
                for (std::size_t word = 0; word < code.size(); ++word) {
                    const auto encoded = encode_be32(code[word]);
                    std::copy(encoded.begin(), encoded.end(),
                              thunk_code.begin() + static_cast<std::ptrdiff_t>(word * 4U));
                }
                if (!append_patch(item.thunk_address, thunk_code, patches, true))
                    return ImportResolveError::DuplicateThunk;
                // Type-0 function descriptor is metadata, not an IAT
                // pointer. The reverse-engineered XEX loader marks it with
                // 0xDEADC0DE; the type-1 record is the callable thunk.
                const auto descriptor = encode_be32(0xDEADC0DEU);
                if (item.value_address == 0 ||
                    guest_memory.check_access(item.value_address, descriptor.size(),
                        memory::Access::Write) != memory::MemoryResult::Ok)
                    return ImportResolveError::InvalidThunk;
                if (!append_patch(item.value_address, descriptor, patches))
                    return ImportResolveError::DuplicateThunk;
            } else {
                const auto slot = encode_be32(found->second.guest_address);
                if (item.value_address == 0 ||
                    guest_memory.check_access(item.value_address, slot.size(),
                        memory::Access::Write) != memory::MemoryResult::Ok)
                    return ImportResolveError::InvalidThunk;
                if (!append_patch(item.value_address, slot, patches))
                    return ImportResolveError::DuplicateThunk;
            }
        }

        for (const auto& patch : patches) {
            const auto bytes = std::span<const std::uint8_t>(
                patch.bytes.data(), patch.size);
            const auto result = patch.executable_code
                ? guest_memory.write_backing(patch.address, bytes)
                : guest_memory.write(patch.address, bytes);
            if (result != memory::MemoryResult::Ok)
                return ImportResolveError::MemoryWriteFailed;
        }
        return ImportResolveError::None;
        } catch (const std::bad_alloc&) {
            return ImportResolveError::ResourceExhausted;
        } catch (const std::length_error&) {
            return ImportResolveError::ResourceExhausted;
        }
    }

private:
    struct ExportTarget { std::uint32_t guest_address; ImportKind kind; };

    static std::string make_key(std::string_view library, std::uint16_t ordinal) {
        std::string key;
        key.reserve(library.size() + 8);
        for (const unsigned char ch : library)
            key.push_back(static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch));
        key.push_back('#');
        key.push_back(static_cast<char>(ordinal >> 8));
        key.push_back(static_cast<char>(ordinal));
        return key;
    }

    std::map<std::string, ExportTarget> exports_;
};

} // namespace onix360::kernel
