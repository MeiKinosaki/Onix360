#pragma once

#include "onix360/xex/xex_header.hpp"
#include "onix360/xex/xex_security_info.hpp"
#include "onix360/xex/xex_import_table.hpp"
#include "onix360/crypto/aes128.hpp"
#include "onix360/xex/xex_pe_mapper.hpp"
#include "onix360/kernel/xex_import_resolver.hpp"
#include "onix360/kernel/kernel_runtime.hpp"
#include "onix360/compression/lzx_decoder.hpp"
#include <bit>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <new>
#include <limits>
#include <stdexcept>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace onix360::xex {

enum class LoadError : std::uint8_t {
    None,
    CannotOpen,
    InvalidFileSize,
    HeaderReadFailure,
    InvalidHeader,
    ImageNotMapped,
    TransformIncomplete,
    PeMappingFailed,
    SecurityInfoInvalid,
    FileFormatInfoInvalid,
    ImportTableInvalid,
    ImportResolutionFailed,
    ResourceExhausted,
};

struct LaunchPlan {
    Header header{};
    std::filesystem::path source;
    std::uint64_t file_size{};
    std::uint32_t entry_point{}; // XEX virtual entry point; inspection only
};

// Per-load resource policy. The default preserves the historical 2 GiB
// ceiling; callers with a larger, explicitly budgeted host-memory allowance
// may raise it. Representability checks remain mandatory on every platform.
struct LoadLimits {
    std::uint64_t max_file_size_bytes{2ull * 1024ull * 1024ull * 1024ull};
};

struct FullXexImage {
    std::vector<std::uint8_t> bytes;
    Header header{};
    SecurityInfo security{};
    FileFormatInfo format{};
    ImportTable imports{};
};

class XexImageLoader;

// Constructible only by the production loader after metadata, page hashes,
// transforms, PE mapping and required import resolution have succeeded.
class ValidatedXexImage {
public:
    [[nodiscard]] std::uint64_t entry_point() const noexcept { return mapped_entry_point_; }
    [[nodiscard]] std::uint64_t guest_entry_point() const noexcept { return guest_entry_point_; }
    [[nodiscard]] std::uint64_t physical_image_base() const noexcept { return physical_image_base_; }
    [[nodiscard]] std::uint32_t mapped_image_size() const noexcept { return mapped_image_size_; }
    [[nodiscard]] std::uint32_t stack_reserve_size() const noexcept { return stack_reserve_size_; }
    [[nodiscard]] std::uint32_t stack_commit_size() const noexcept { return stack_commit_size_; }
    [[nodiscard]] std::uint32_t default_stack_size() const noexcept { return default_stack_size_; }
    [[nodiscard]] bool has_default_stack_size() const noexcept { return has_default_stack_size_; }
    [[nodiscard]] std::span<const memory::AddressSpace::PageMapping> page_mappings() const noexcept {
        return page_mappings_;
    }
private:
    explicit ValidatedXexImage(std::uint64_t entry, std::uint64_t guest_entry,
        std::uint32_t stack_reserve, std::uint32_t stack_commit,
        std::uint32_t default_stack_size, bool has_default_stack_size,
        std::uint64_t physical_image_base, std::uint32_t mapped_image_size,
        std::vector<memory::AddressSpace::PageMapping> mappings)
        : mapped_entry_point_(entry), guest_entry_point_(guest_entry),
          stack_reserve_size_(stack_reserve), stack_commit_size_(stack_commit),
          default_stack_size_(default_stack_size), has_default_stack_size_(has_default_stack_size),
          physical_image_base_(physical_image_base), mapped_image_size_(mapped_image_size),
          page_mappings_(std::move(mappings)) {}
    std::uint64_t mapped_entry_point_{};
    std::uint64_t guest_entry_point_{};
    std::uint32_t stack_reserve_size_{};
    std::uint32_t stack_commit_size_{};
    std::uint32_t default_stack_size_{};
    bool has_default_stack_size_{};
    std::uint64_t physical_image_base_{};
    std::uint32_t mapped_image_size_{};
    std::vector<memory::AddressSpace::PageMapping> page_mappings_{};
    friend class XexImageLoader;
};

struct LoadResult {
    LoadError error{LoadError::None};
    LaunchPlan plan{};
    [[nodiscard]] explicit operator bool() const noexcept {
        return error == LoadError::None;
    }
};

// Retains the precise parser stage behind the legacy LoadError value. This is
// diagnostic metadata only; it never relaxes validation or authorizes launch.
enum class LoadStage : std::uint8_t { Metadata, Transform, PageHashes, PeMapping, ImportDecode, ImportResolve, Commit, Complete };

struct LoadDiagnostics {
    LoadStage stage{LoadStage::Metadata};
    kernel::ImportResolveError import_error{kernel::ImportResolveError::None};
    std::string failed_import_library{};
    std::uint32_t failed_import_ordinal{};
    std::uint64_t failed_translation_address{};
    memory::MemoryResult failed_translation_result{memory::MemoryResult::Ok};
    std::uint8_t decrypt_error_code{};
    std::uint8_t transform_error_code{};
    std::uint8_t page_hash_error_code{};
    std::uint8_t pe_map_error_code{};
    LoadError error{LoadError::None};
    ParseResult header_result{ParseResult::TooSmall};
    SecurityParseError security_result{SecurityParseError::Truncated};
    FormatParseResult format_result{FormatParseResult::MissingInfo};
    ImportTableError import_result{ImportTableError::Ok};
    std::uint64_t file_size{};
    std::uint32_t format_info_offset{};
    std::uint32_t format_info_size{};
    std::uint32_t image_size{};
    XexEncryption encryption{XexEncryption::None};
    XexCompression compression{XexCompression::None};
};

enum class NormalDecompressError : std::uint8_t {
    Ok, WrongCompression, InvalidWindow, InvalidBlockStream, LzxFailure
};

enum class NormalTransformError : std::uint8_t {
    Ok, WrongCompression, InvalidImageSize, KeyUnavailable, DecryptionFailed, DecompressionFailed, PageHashFailed
};

class XexImageLoader {
public:
    // Publish a previously staged PE image. All bounds, source permissions,
    // and destination page ranges are checked before the first destination
    // byte is changed. The final permission updates are then non-allocating.
    [[nodiscard]] static memory::MemoryResult commit_staged_image(
        const memory::PhysicalMemory& staged_memory,
        memory::PhysicalMemory& guest_memory,
        std::uint64_t physical_base,
        std::uint32_t image_size) {
        const auto source = staged_memory.raw_bytes();
        const auto destination = std::as_const(guest_memory).raw_bytes();
        if (image_size == 0 || physical_base > source.size() ||
            image_size > source.size() - static_cast<std::size_t>(physical_base) ||
            physical_base > destination.size() ||
            image_size > destination.size() - static_cast<std::size_t>(physical_base))
            return memory::MemoryResult::OutOfRange;

        const auto first_page = physical_base / memory::PhysicalMemory::page_size;
        const auto last_page = (physical_base + image_size - 1U) /
                               memory::PhysicalMemory::page_size;
        std::vector<memory::PhysicalMemory::PagePermissionRange> pages;
        try {
            pages.reserve(static_cast<std::size_t>(last_page - first_page + 1U));
            for (auto page = first_page; page <= last_page; ++page) {
                const auto address = page * memory::PhysicalMemory::page_size;
                if (address >= destination.size())
                    return memory::MemoryResult::OutOfRange;
                const auto permissions = staged_memory.page_permissions(address);
                if (!permissions) return memory::MemoryResult::OutOfRange;
                const auto length = std::min<std::size_t>(
                    memory::PhysicalMemory::page_size,
                    destination.size() - static_cast<std::size_t>(address));
                pages.push_back({address, length, *permissions});
            }
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::length_error&) {
            throw;
        } catch (...) {
            return memory::MemoryResult::OutOfRange;
        }

        const auto bytes = source.subspan(
            static_cast<std::size_t>(physical_base), image_size);
        // Validate and publish the image bytes and every affected page's
        // permissions through one PhysicalMemory operation. Once its
        // preflight succeeds, no later per-page permission update can fail
        // after the guest bytes have already changed.
        return guest_memory.publish_backing_with_permissions(
            physical_base, bytes, pages);
    }

    // Commit a non-import XEX image together with its virtual page map.
    // The candidate AddressSpace is fully prepared before physical publication;
    // its final move assignment cannot throw after the bytes are committed.
    [[nodiscard]] static memory::MemoryResult commit_staged_image_with_mappings(
        const memory::PhysicalMemory& staged_memory,
        memory::PhysicalMemory& guest_memory,
        std::uint64_t physical_base,
        std::uint32_t image_size,
        std::span<const memory::AddressSpace::PageMapping> mappings,
        memory::AddressSpace& guest_address_space) {
        // XEX mappings must resolve to complete physical RAM pages. The
        // generic AddressSpace can describe wider architectural address
        // spaces, but this concrete image commit must not publish a page
        // outside the backing PhysicalMemory supplied by the caller.
        const auto physical_size = guest_memory.raw_bytes().size();
        for (const auto& mapping : mappings) {
            if (mapping.physical_address > physical_size ||
                memory::AddressSpace::page_size >
                    physical_size - static_cast<std::size_t>(mapping.physical_address))
                return memory::MemoryResult::OutOfRange;
        }
        memory::AddressSpace staged_address_space;
        try {
            const auto snapshot = guest_address_space.capture_snapshot();
            // BAT windows take precedence over 4 KiB page-table entries in
            // AddressSpace::translate_range. Reject an XEX page hidden by an
            // existing BAT instead of reporting a successful but unreachable
            // virtual mapping.
            for (const auto& mapping : mappings) {
                for (const auto& bat : snapshot.bats) {
                    if (!bat.valid) continue;
                    const bool overlaps =
                        (mapping.virtual_address >= bat.virtual_base &&
                         mapping.virtual_address - bat.virtual_base < bat.size) ||
                        (bat.virtual_base >= mapping.virtual_address &&
                         bat.virtual_base - mapping.virtual_address <
                             memory::AddressSpace::page_size);
                    if (overlaps) return memory::MemoryResult::PermissionDenied;
                }
            }
            if (!staged_address_space.restore_snapshot_checked(snapshot))
                return memory::MemoryResult::OutOfRange;
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::length_error&) {
            throw;
        } catch (...) {
            return memory::MemoryResult::OutOfRange;
        }
        const auto mapped = staged_address_space.map_pages_checked(mappings);
        if (mapped != memory::MemoryResult::Ok) return mapped;
        const auto committed = commit_staged_image(
            staged_memory, guest_memory, physical_base, image_size);
        if (committed != memory::MemoryResult::Ok) return committed;
        static_assert(std::is_nothrow_move_assignable_v<memory::AddressSpace>);
        guest_address_space = std::move(staged_address_space);
        return memory::MemoryResult::Ok;
    }

    static constexpr std::size_t kHeaderWindow = 0x10000;
    static constexpr std::uint64_t kMaximumImageSize = 2ull * 1024ull * 1024ull * 1024ull;

    // Read one bounded interval from an XEX/media-backed host file. Offsets
    // remain 64-bit; the requested span is the only allocation owned by the
    // caller. This primitive is the basis for the later streaming transform
    // path and deliberately does not impose the whole-image 2 GiB budget.
    [[nodiscard]] static bool read_range(
        const std::filesystem::path& path, std::uint64_t offset,
        std::span<std::uint8_t> output) {
        if (offset > static_cast<std::uint64_t>(
                (std::numeric_limits<std::streamoff>::max)()) ||
            output.size() > static_cast<std::uint64_t>(
                (std::numeric_limits<std::streamsize>::max)()))
            return false;
        try {
            std::ifstream file(path, std::ios::binary);
            if (!file) return false;
            file.seekg(0, std::ios::end);
            const auto end = file.tellg();
            if (end < 0) return false;
            const auto file_size = static_cast<std::uint64_t>(end);
            if (offset > file_size || output.size() > file_size - offset)
                return false;
            if (output.empty()) return true;
            file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
            if (!file) return false;
            constexpr std::size_t kChunkSize = 1024u * 1024u;
            std::size_t completed = 0;
            while (completed < output.size()) {
                const auto amount = std::min(kChunkSize, output.size() - completed);
                file.read(reinterpret_cast<char*>(output.data() + completed),
                          static_cast<std::streamsize>(amount));
                if (static_cast<std::size_t>(file.gcount()) != amount) return false;
                completed += amount;
            }
            return true;
        } catch (...) {
            return false;
        }
    }

    // Inspect the fixed header and optional-header directory without
    // buffering the executable payload. This is suitable for library scans
    // and launch planning; it does not authenticate SecurityInfo, transform
    // the image, map PE sections, or authorize execution.
    [[nodiscard]] static LoadResult inspect_launch_plan(
        const std::filesystem::path& path, LoadLimits limits = {}) {
        LoadResult result{};
        std::error_code size_error;
        const auto file_size = std::filesystem::file_size(path, size_error);
        if (size_error) {
            result.error = LoadError::CannotOpen;
            return result;
        }
        if (file_size < 24u || file_size > limits.max_file_size_bytes) {
            result.error = LoadError::InvalidFileSize;
            return result;
        }

        std::array<std::uint8_t, 24> fixed_header{};
        if (!read_range(path, 0, fixed_header)) {
            result.error = LoadError::HeaderReadFailure;
            return result;
        }
        const auto optional_count = read_be32(fixed_header, 20u);
        constexpr std::uint64_t fixed_size = 24u;
        constexpr std::uint64_t entry_size = 8u;
        const auto directory_size = static_cast<std::uint64_t>(optional_count) * entry_size;
        if (directory_size > kHeaderWindow - fixed_size ||
            fixed_size + directory_size > file_size) {
            result.error = LoadError::InvalidHeader;
            return result;
        }

        try {
            std::vector<std::uint8_t> header_bytes(
                static_cast<std::size_t>(fixed_size + directory_size));
            if (!read_range(path, 0, header_bytes)) {
                result.error = LoadError::HeaderReadFailure;
                return result;
            }
            Header parsed{};
            if (parse_header(header_bytes, parsed, file_size) != ParseResult::Ok) {
                result.error = LoadError::InvalidHeader;
                return result;
            }
            result.plan.header = parsed;
            result.plan.source = path;
            result.plan.file_size = file_size;
            result.plan.entry_point = parsed.entry_point;
            result.error = LoadError::None;
            return result;
        } catch (const std::bad_alloc&) {
            result.error = LoadError::ResourceExhausted;
            return result;
        } catch (const std::length_error&) {
            result.error = LoadError::ResourceExhausted;
            return result;
        } catch (...) {
            result.error = LoadError::HeaderReadFailure;
            return result;
        }
    }

    // Input must already be decrypted. XEX Normal consists of linked
    // SHA-1-authenticated blocks; each block contains u16-length-prefixed
    // LZX chunks. Strip and authenticate that framing before LZX decoding.
    [[nodiscard]] static NormalDecompressError decompress_normal_lzx(
        std::span<const std::uint8_t> decrypted_payload,
        const FileFormatInfo& format,
        std::vector<std::uint8_t>& output) {
        if (format.compression != XexCompression::Normal)
            return NormalDecompressError::WrongCompression;
        const auto window = format.normal_window_size;
        if (window < 0x8000u || window > 0x200000u ||
            (window & (window - 1u)) != 0)
            return NormalDecompressError::InvalidWindow;

        std::vector<std::uint8_t> compressed;
        const auto framing = unpack_normal_chunks(
            decrypted_payload, format.first_normal_block,
            decrypted_payload.size(), compressed, false);
        if (framing != NormalBlockError::Ok)
            return NormalDecompressError::InvalidBlockStream;

        std::vector<std::uint8_t> decoded;
        const auto result = compression::decode_lzx(
            compressed, std::countr_zero(window), 0, format.image_size, decoded);
        if (result != compression::LzxError::None)
            return NormalDecompressError::LzxFailure;
        output = std::move(decoded);
        return NormalDecompressError::Ok;
    }

    [[nodiscard]] static kernel::ImportResolveError resolve_kernel_imports(
        std::span<const kernel::XexImport> imports,
        const kernel::XexImportResolver& resolver,
        memory::PhysicalMemory& guest_memory) {
        return resolver.resolve(imports, guest_memory);
    }

    // Single production launch API. The loader selects the transform from
    // parsed XEX metadata, verifies the page-hash chain, maps PE sections and
    // returns an opaque token only after every required stage succeeds.
    // RSA signature verification and import-library resolution remain separate
    // trust/loader stages and are not implied by this token.
    [[nodiscard]] static std::optional<ValidatedXexImage> load_validated(
        const FullXexImage& image,
        memory::PhysicalMemory& guest_memory,
        std::uint64_t physical_base,
        std::uint32_t guest_image_base,
        crypto::XexKeySet key_set = crypto::XexKeySet::Retail,
        kernel::KernelRuntime* kernel_runtime = nullptr,
        memory::AddressSpace* guest_address_space = nullptr,
        LoadDiagnostics* load_diagnostics = nullptr) {
        const auto mark_stage = [&](LoadStage stage) {
            if (load_diagnostics) load_diagnostics->stage = stage;
        };
        if (load_diagnostics) *load_diagnostics = {};
        const auto fail = [&]() -> std::optional<ValidatedXexImage> {
            if (load_diagnostics) {
                switch (load_diagnostics->stage) {
                case LoadStage::Metadata:
                    load_diagnostics->error = LoadError::InvalidHeader;
                    break;
                case LoadStage::Transform:
                case LoadStage::PageHashes:
                    load_diagnostics->error = LoadError::TransformIncomplete;
                    break;
                case LoadStage::PeMapping:
                    load_diagnostics->error = LoadError::PeMappingFailed;
                    break;
                case LoadStage::ImportDecode:
                    load_diagnostics->error = LoadError::ImportTableInvalid;
                    break;
                case LoadStage::ImportResolve:
                    load_diagnostics->error = LoadError::ImportResolutionFailed;
                    break;
                case LoadStage::Commit:
                    load_diagnostics->error = LoadError::ImageNotMapped;
                    break;
                case LoadStage::Complete:
                    load_diagnostics->error = LoadError::None;
                    break;
                }
            }
            return std::nullopt;
        };
        try {
        mark_stage(LoadStage::Metadata);
        if ((image.header.has_import_libraries &&
             (!kernel_runtime || !guest_address_space)) ||
            image.security.image_size != image.format.image_size ||
            image.header.entry_point == 0)
            return fail();

        mark_stage(LoadStage::Transform);
        std::vector<std::uint8_t> transformed;
        if (image.format.compression == XexCompression::None &&
            image.format.encryption == XexEncryption::None) {
            const auto offset = static_cast<std::size_t>(image.header.pe_data_offset);
            const auto length = static_cast<std::size_t>(image.format.image_size);
            if (offset > image.bytes.size() || length > image.bytes.size() - offset)
                return fail();
            const auto pe = std::span<const std::uint8_t>(image.bytes).subspan(offset, length);
            mark_stage(LoadStage::PageHashes);
            const auto hash_result = verify_page_hashes(pe, image.security);
            if (hash_result != PageHashResult::Ok) {
                if (load_diagnostics) load_diagnostics->page_hash_error_code = static_cast<std::uint8_t>(hash_result);
                return fail();
            }
            transformed.assign(pe.begin(), pe.end());
        } else if (image.format.compression == XexCompression::Basic) {
            const auto offset = static_cast<std::size_t>(image.header.pe_data_offset);
            if (offset > image.bytes.size()) return fail();
            const auto payload = std::span<const std::uint8_t>(image.bytes).subspan(offset);
            std::vector<std::uint8_t> decrypted;
            if (image.format.encryption == XexEncryption::Normal) {
                const auto decrypt_result = decrypt_xex_normal_payload(
                    image.security, key_set, payload, decrypted);
                if (decrypt_result != crypto::AesResult::Ok) {
                    if (load_diagnostics) load_diagnostics->decrypt_error_code =
                        static_cast<std::uint8_t>(decrypt_result);
                    return fail();
                }
            } else if (image.format.encryption == XexEncryption::None) {
                decrypted.assign(payload.begin(), payload.end());
            } else {
                return fail();
            }
            const auto basic_result = decompress_basic_payload(decrypted, image.format, transformed);
            if (basic_result != BasicDecompressResult::Ok) {
                if (load_diagnostics) load_diagnostics->transform_error_code = static_cast<std::uint8_t>(basic_result);
                return fail();
            }
            mark_stage(LoadStage::PageHashes);
            const auto hash_result = verify_page_hashes(transformed, image.security);
            if (hash_result != PageHashResult::Ok) {
                if (load_diagnostics) load_diagnostics->page_hash_error_code = static_cast<std::uint8_t>(hash_result);
                return fail();
            }
        } else if (image.format.compression == XexCompression::Normal) {
            const auto offset = static_cast<std::size_t>(image.header.pe_data_offset);
            if (offset > image.bytes.size()) return fail();
            const auto payload = std::span<const std::uint8_t>(image.bytes).subspan(offset);
            PageHashResult normal_hash_result{PageHashResult::Ok};
            const auto normal_result = transform_normal_lzx_verified(
                image.security, key_set, image.format, payload, transformed,
                &normal_hash_result);
            if (normal_result != NormalTransformError::Ok) {
                if (load_diagnostics) {
                    if (normal_result == NormalTransformError::PageHashFailed) {
                        mark_stage(LoadStage::PageHashes);
                        load_diagnostics->page_hash_error_code =
                            static_cast<std::uint8_t>(normal_hash_result);
                    } else {
                        load_diagnostics->transform_error_code =
                            static_cast<std::uint8_t>(normal_result);
                    }
                }
                return fail();
            }
        } else {
            return fail();
        }

        mark_stage(LoadStage::PeMapping);
        if (transformed.size() != image.format.image_size)
            return fail();
        // When a caller supplies an AddressSpace, publish physical bytes
        // and virtual mappings as one staged image transaction, including
        // images without imports. Import-bearing images always require both
        // the kernel runtime and AddressSpace (checked above). The staging
        // RAM is limited to the physical prefix through this image rather than
        // copying the complete guest RAM.
        std::optional<memory::PhysicalMemory> staged_guest_memory;
        if (guest_address_space != nullptr) {
            const auto mapped_image_size = XexPeMapper::image_size(transformed);
            if (!mapped_image_size ||
                physical_base > std::numeric_limits<std::size_t>::max() ||
                *mapped_image_size > std::numeric_limits<std::size_t>::max() -
                    static_cast<std::size_t>(physical_base))
                return fail();
            const auto staging_size =
                static_cast<std::size_t>(physical_base) + *mapped_image_size;
            // Let allocation failures reach the outer handler so callers
            // receive ResourceExhausted instead of a misleading PE-stage error.
            staged_guest_memory.emplace(staging_size);
        }
        auto& load_memory = staged_guest_memory ? *staged_guest_memory : guest_memory;
        const auto mapped = XexPeMapper::map(
            transformed, load_memory, physical_base, guest_image_base,
            image.header.entry_point, PeImageLayout::Auto);
        if (!mapped) {
            if (load_diagnostics) load_diagnostics->pe_map_error_code = static_cast<std::uint8_t>(mapped.error);
            return fail();
        }

        // Stage the image's virtual mappings in a private AddressSpace copy.
        // The caller-visible MMU is committed only after imports resolve.
        if (image.header.has_import_libraries) {
            memory::AddressSpace staged_address_space;
            try {
                const auto address_space_snapshot =
                    guest_address_space->capture_snapshot();
                if (!staged_address_space.restore_snapshot_checked(address_space_snapshot))
                    return fail();
            } catch (const std::bad_alloc&) {
                throw;
            } catch (const std::length_error&) {
                throw;
            } catch (...) {
                return fail();
            }
            // From this point, allocation failures belong to import decoding
            // and must be reflected in the stage-specific diagnostics.
            mark_stage(LoadStage::ImportDecode);
            // Import descriptors and callable thunks live in PE image pages,
            // which are commonly mapped read/execute. Temporarily grant write
            // permission in the private staged page table as well as physical
            // RAM; changing only PhysicalMemory permissions is insufficient
            // because AddressSpace checks its own per-page access flags.
            auto writable_mappings = mapped.page_mappings;
            for (auto& mapping : writable_mappings)
                mapping.permissions |= static_cast<std::uint8_t>(memory::Access::Write);
            if (staged_address_space.map_pages_checked(writable_mappings) !=
                memory::MemoryResult::Ok)
                return fail();

            std::vector<kernel::XexImport> decoded_imports;
            const auto decode_result = decode_import_records_virtual(
                image.imports, staged_address_space, load_memory, decoded_imports);
            if (decode_result != ImportTableError::Ok) {
                if (load_diagnostics) load_diagnostics->import_result = decode_result;
                return fail();
            }

            // Keep PE permissions intact except while the import transaction
            // writes its descriptor and function-thunk patches.
            std::vector<std::pair<std::uint64_t, std::uint8_t>> restore;
            const auto grant_write = [&](std::uint64_t va, std::size_t length) -> bool {
                const auto translated = staged_address_space.translate_range(
                    va, length, memory::Access::Read, load_memory);
                if (translated.result != memory::MemoryResult::Ok) {
                    if (load_diagnostics) {
                        load_diagnostics->failed_translation_address = va;
                        load_diagnostics->failed_translation_result = translated.result;
                    }
                    return false;
                }
                const auto first = translated.physical_address / memory::PhysicalMemory::page_size;
                const auto last = (translated.physical_address + length - 1U) /
                                  memory::PhysicalMemory::page_size;
                for (auto page = first; page <= last; ++page) {
                    const auto pa = page * memory::PhysicalMemory::page_size;
                    const auto prior = load_memory.page_permissions(pa);
                    if (!prior) {
                        if (load_diagnostics) {
                            load_diagnostics->failed_translation_address = va;
                            load_diagnostics->failed_translation_result = memory::MemoryResult::Unmapped;
                        }
                        return false;
                    }
                    if (std::none_of(restore.begin(), restore.end(),
                        [&](const auto& entry) { return entry.first == pa; }))
                        restore.emplace_back(pa, *prior);
                    if ((*prior & static_cast<std::uint8_t>(memory::Access::Write)) == 0 &&
                        load_memory.set_page_permissions(pa, memory::PhysicalMemory::page_size,
                            static_cast<std::uint8_t>(*prior |
                                static_cast<std::uint8_t>(memory::Access::Write))) !=
                            memory::MemoryResult::Ok) {
                        if (load_diagnostics) {
                            load_diagnostics->failed_translation_address = va;
                            load_diagnostics->failed_translation_result = memory::MemoryResult::PermissionDenied;
                        }
                        return false;
                    }
                }
                return true;
            };
            bool ready = true;
            for (const auto& item : decoded_imports) {
                if (item.kind == kernel::ImportKind::Function &&
                    !grant_write(item.thunk_address, 16)) { ready = false; break; }
                if (!grant_write(item.value_address, 4)) { ready = false; break; }
            }
            mark_stage(LoadStage::ImportResolve);
            const auto resolved = ready
                ? kernel_runtime->resolve_imports_virtual(decoded_imports,
                    staged_address_space, load_memory,
                    load_diagnostics ? &load_diagnostics->failed_import_library : nullptr,
                    load_diagnostics ? &load_diagnostics->failed_import_ordinal : nullptr,
                    load_diagnostics ? &load_diagnostics->failed_translation_address : nullptr,
                    load_diagnostics ? &load_diagnostics->failed_translation_result : nullptr)
                : kernel::ImportResolveError::TranslationFailed;
            if (load_diagnostics) load_diagnostics->import_error = resolved;
            bool restored = true;
            for (auto it = restore.rbegin(); it != restore.rend(); ++it)
                if (load_memory.set_page_permissions(it->first,
                    memory::PhysicalMemory::page_size, it->second) != memory::MemoryResult::Ok)
                    restored = false;
            // Restore the original PE page-table permissions before the
            // staged address space can become guest-visible.
            bool address_permissions_restored = true;
            for (const auto& mapping : mapped.page_mappings)
                if (staged_address_space.map_page(mapping.virtual_address,
                        mapping.physical_address, mapping.permissions) !=
                    memory::MemoryResult::Ok)
                    address_permissions_restored = false;
            if (resolved != kernel::ImportResolveError::None || !restored ||
                !address_permissions_restored)
                return fail();
            mark_stage(LoadStage::Commit);
            // Commit physical image bytes and permissions only after
            // import resolution. The destination range was preflighted by
            // XexPeMapper before any guest-visible mutation.
            const auto committed = commit_staged_image(
                load_memory, guest_memory, physical_base, mapped.image_size);
            if (committed != memory::MemoryResult::Ok) return fail();

            // The physical image is now published. Keep the final software
            // page-table publication allocation-free and non-throwing: the
            // AddressSpace move assignment is explicitly noexcept, and this
            // assertion prevents a future member/allocator change from
            // silently breaking the cross-object commit ordering.
            static_assert(std::is_nothrow_move_assignable_v<memory::AddressSpace>);
            *guest_address_space = std::move(staged_address_space);
        } else if (guest_address_space != nullptr) {
            // Non-import images still need their PE virtual mappings published
            // when the caller requested an AddressSpace-backed launch. Keep
            // the caller's page table untouched until both the mapping batch
            // and physical image commit have succeeded.
            mark_stage(LoadStage::Commit);
            const auto committed = commit_staged_image_with_mappings(
                load_memory, guest_memory, physical_base, mapped.image_size,
                mapped.page_mappings, *guest_address_space);
            if (committed != memory::MemoryResult::Ok) return fail();
        }
        mark_stage(LoadStage::Complete);
        return ValidatedXexImage(mapped.mapped_entry,
                                 static_cast<std::uint64_t>(mapped.image_base) + mapped.entry_rva,
                                 mapped.stack_reserve_size, mapped.stack_commit_size,
                                 image.header.default_stack_size, image.header.has_default_stack_size,
                                 physical_base, mapped.image_size, mapped.page_mappings);
        } catch (const std::bad_alloc&) {
            // Preserve the specific import-stage diagnostic as well as the
            // top-level resource exhaustion result.
            if (load_diagnostics) {
                load_diagnostics->error = LoadError::ResourceExhausted;
                if (load_diagnostics->stage == LoadStage::ImportDecode)
                    load_diagnostics->import_result = ImportTableError::ResourceExhausted;
                else if (load_diagnostics->stage == LoadStage::ImportResolve)
                    load_diagnostics->import_error = kernel::ImportResolveError::ResourceExhausted;
            }
            return std::nullopt;
        } catch (const std::length_error&) {
            if (load_diagnostics) {
                load_diagnostics->error = LoadError::ResourceExhausted;
                if (load_diagnostics->stage == LoadStage::ImportDecode)
                    load_diagnostics->import_result = ImportTableError::ResourceExhausted;
                else if (load_diagnostics->stage == LoadStage::ImportResolve)
                    load_diagnostics->import_error = kernel::ImportResolveError::ResourceExhausted;
            }
            return std::nullopt;
        }
    }

    [[nodiscard]] static crypto::AesResult decrypt_normal_payload(
        const SecurityInfo& security, crypto::XexKeySet key_set,
        const crypto::Aes128Key& cbc_iv,
        std::span<const std::uint8_t> encrypted_payload,
        std::vector<std::uint8_t>& decrypted_payload) {
        if (!crypto::xex_master_key_available(key_set))
            return crypto::AesResult::KeyUnavailable;
        const auto session_key = crypto::unwrap_xex_session_key(
            key_set, security.encrypted_image_key);
        return crypto::aes128_cbc_decrypt(
            session_key, cbc_iv, encrypted_payload, decrypted_payload);
    }

    [[nodiscard]] static crypto::AesResult decrypt_xex_normal_payload(
        const SecurityInfo& security, crypto::XexKeySet key_set,
        std::span<const std::uint8_t> encrypted_payload,
        std::vector<std::uint8_t>& decrypted_payload) {
        if (!crypto::xex_master_key_available(key_set))
            return crypto::AesResult::KeyUnavailable;
        const auto session_key = crypto::unwrap_xex_session_key(
            key_set, security.encrypted_image_key);
        return crypto::aes128_xex_cbc_decrypt(
            session_key, encrypted_payload, decrypted_payload);
    }

    // End-to-end Normal path: unwrap the per-image key, decrypt the complete
    // payload when encryption is NORMAL, authenticate/deblock, then LZX decode.
    // Output is committed only after every stage succeeds.
    [[nodiscard]] static NormalTransformError transform_normal_lzx_payload(
        const SecurityInfo& security, crypto::XexKeySet key_set,
        const FileFormatInfo& format,
        std::span<const std::uint8_t> payload,
        std::vector<std::uint8_t>& output) {
        if (format.compression != XexCompression::Normal)
            return NormalTransformError::WrongCompression;
        if (security.image_size != 0 && security.image_size != format.image_size)
            return NormalTransformError::InvalidImageSize;

        std::vector<std::uint8_t> decoded;
        if (format.encryption == XexEncryption::Normal) {
            // Encrypted images need an owned plaintext buffer, but unencrypted
            // payloads can be passed directly to the authenticated block/LZX
            // decoder. Avoid duplicating the complete payload in that case.
            std::vector<std::uint8_t> decrypted;
            const auto decrypt_result = decrypt_xex_normal_payload(
                security, key_set, payload, decrypted);
            if (decrypt_result == crypto::AesResult::KeyUnavailable)
                return NormalTransformError::KeyUnavailable;
            if (decrypt_result != crypto::AesResult::Ok)
                return NormalTransformError::DecryptionFailed;
            if (decompress_normal_lzx(decrypted, format, decoded) !=
                NormalDecompressError::Ok)
                return NormalTransformError::DecompressionFailed;
        } else if (format.encryption == XexEncryption::None) {
            if (decompress_normal_lzx(payload, format, decoded) !=
                NormalDecompressError::Ok)
                return NormalTransformError::DecompressionFailed;
        } else {
            return NormalTransformError::DecryptionFailed;
        }

        output = std::move(decoded);
        return NormalTransformError::Ok;
    }

    // Reads the complete bounded XEX2 file and parses both SecurityInfo
    // and FileFormatInfo. This is metadata acquisition only: it does not
    // claim RSA signature verification or payload decryption.
    [[nodiscard]] static LoadError read_complete_diagnostic(
        const std::filesystem::path& path, FullXexImage& output,
        LoadDiagnostics& diagnostics, LoadLimits limits = {}) {
        diagnostics = {};
        const auto fail = [&](LoadError error) {
            diagnostics.error = error;
            return error;
        };
        try {
        std::ifstream file(path, std::ios::binary);
        if (!file) return fail(LoadError::CannotOpen);
        file.seekg(0, std::ios::end);
        const auto end = file.tellg();
        if (end < 24) return fail(LoadError::InvalidFileSize);
        const auto file_size = static_cast<std::uint64_t>(end);
        if (file_size > limits.max_file_size_bytes ||
            file_size > std::numeric_limits<std::size_t>::max())
            return fail(LoadError::InvalidFileSize);
        diagnostics.file_size = file_size;
        FullXexImage parsed{};
        parsed.bytes.resize(static_cast<std::size_t>(end));
        file.seekg(0, std::ios::beg);
        // Keep each stream operation bounded independently of the total XEX
        // size. This avoids narrowing a potentially large vector length to
        // std::streamsize in a single read call.
        constexpr std::size_t kReadChunkSize = 1024u * 1024u;
        std::size_t offset = 0;
        while (offset < parsed.bytes.size()) {
            const auto amount = std::min(
                kReadChunkSize, parsed.bytes.size() - offset);
            file.read(reinterpret_cast<char*>(parsed.bytes.data() + offset),
                      static_cast<std::streamsize>(amount));
            if (static_cast<std::size_t>(file.gcount()) != amount)
                return fail(LoadError::HeaderReadFailure);
            offset += amount;
        }
        diagnostics.header_result = parse_header(
            parsed.bytes, parsed.header, parsed.bytes.size());
        if (diagnostics.header_result != ParseResult::Ok)
            return fail(LoadError::InvalidHeader);
        diagnostics.security_result = parse_security_info(
            parsed.bytes, parsed.header.security_info_offset, parsed.security);
        if (diagnostics.security_result != SecurityParseError::Ok)
            return fail(LoadError::SecurityInfoInvalid);
        diagnostics.format_info_offset = parsed.header.file_format_info_offset;
        diagnostics.format_result = parse_file_format_info(
            parsed.bytes, parsed.header, parsed.format);
        if (diagnostics.format_result != FormatParseResult::Ok)
            return fail(LoadError::FileFormatInfoInvalid);
        diagnostics.format_info_size = parsed.format.info_size;
        diagnostics.image_size = parsed.format.image_size;
        diagnostics.encryption = parsed.format.encryption;
        diagnostics.compression = parsed.format.compression;
        if (parsed.security.image_size != parsed.format.image_size)
            return fail(LoadError::SecurityInfoInvalid);
        if (parsed.header.has_import_libraries) {
            diagnostics.import_result = parse_import_table(
                parsed.bytes, parsed.header, parsed.imports);
            if (diagnostics.import_result != ImportTableError::Ok)
                return fail(LoadError::ImportTableInvalid);
        }
        output = std::move(parsed);
        return fail(LoadError::None);
        } catch (const std::bad_alloc&) {
            return fail(LoadError::ResourceExhausted);
        } catch (const std::length_error&) {
            return fail(LoadError::ResourceExhausted);
        }
    }

    [[nodiscard]] static LoadError read_complete(
        const std::filesystem::path& path, FullXexImage& output,
        LoadLimits limits = {}) {
        LoadDiagnostics diagnostics{};
        return read_complete_diagnostic(path, output, diagnostics, limits);
    }

    // Parses an XEX already extracted from a mounted game-disc image.
    // The caller owns the bounded byte buffer; no temporary host file is needed.
    [[nodiscard]] static LoadError read_complete_bytes(
        std::vector<std::uint8_t> bytes, FullXexImage& output,
        LoadDiagnostics* diagnostics_out = nullptr, LoadLimits limits = {}) {
        LoadDiagnostics local{};
        auto& diagnostics = diagnostics_out ? *diagnostics_out : local;
        diagnostics = {};
        const auto fail = [&](LoadError error) {
            diagnostics.error = error;
            return error;
        };
        try {
        if (bytes.size() < 24 || bytes.size() > limits.max_file_size_bytes)
            return fail(LoadError::InvalidFileSize);
        diagnostics.file_size = bytes.size();
        FullXexImage parsed{};
        parsed.bytes = std::move(bytes);
        diagnostics.header_result = parse_header(
            parsed.bytes, parsed.header, parsed.bytes.size());
        if (diagnostics.header_result != ParseResult::Ok)
            return fail(LoadError::InvalidHeader);
        diagnostics.security_result = parse_security_info(
            parsed.bytes, parsed.header.security_info_offset, parsed.security);
        if (diagnostics.security_result != SecurityParseError::Ok)
            return fail(LoadError::SecurityInfoInvalid);
        diagnostics.format_info_offset = parsed.header.file_format_info_offset;
        diagnostics.format_result = parse_file_format_info(
            parsed.bytes, parsed.header, parsed.format);
        if (diagnostics.format_result != FormatParseResult::Ok)
            return fail(LoadError::FileFormatInfoInvalid);
        diagnostics.format_info_size = parsed.format.info_size;
        diagnostics.image_size = parsed.format.image_size;
        diagnostics.encryption = parsed.format.encryption;
        diagnostics.compression = parsed.format.compression;
        if (parsed.security.image_size != parsed.format.image_size)
            return fail(LoadError::SecurityInfoInvalid);
        if (parsed.header.has_import_libraries) {
            diagnostics.import_result = parse_import_table(
                parsed.bytes, parsed.header, parsed.imports);
            if (diagnostics.import_result != ImportTableError::Ok)
                return fail(LoadError::ImportTableInvalid);
        }
        output = std::move(parsed);
        return fail(LoadError::None);
        } catch (const std::bad_alloc&) {
            return fail(LoadError::ResourceExhausted);
        } catch (const std::length_error&) {
            return fail(LoadError::ResourceExhausted);
        }
    }

    // Normal/LZX transformation followed by mandatory page-hash verification.
    // No output is exposed unless both the block chain and image page digests pass.
    [[nodiscard]] static NormalTransformError transform_normal_lzx_verified(
        const SecurityInfo& security, crypto::XexKeySet key_set,
        const FileFormatInfo& format,
        std::span<const std::uint8_t> payload,
        std::vector<std::uint8_t>& output,
        PageHashResult* page_hash_result = nullptr) {
        if (page_hash_result) *page_hash_result = PageHashResult::Ok;
        std::vector<std::uint8_t> transformed;
        const auto status = transform_normal_lzx_payload(
            security, key_set, format, payload, transformed);
        if (status != NormalTransformError::Ok) return status;
        const auto hash_result = verify_page_hashes(transformed, security);
        if (hash_result != PageHashResult::Ok) {
            if (page_hash_result) *page_hash_result = hash_result;
            return NormalTransformError::PageHashFailed;
        }
        output = std::move(transformed);
        return NormalTransformError::Ok;
    }

    // Inspects XEX2 metadata and prepares a launch plan. It deliberately does
    // not claim to decrypt, decompress, map PE sections or resolve imports.
    [[nodiscard]] static LoadResult inspect(const std::filesystem::path& path) {
        try {
        std::ifstream file(path, std::ios::binary);
        if (!file) return {LoadError::CannotOpen, {}};
        file.seekg(0, std::ios::end);
        const auto end = file.tellg();
        if (end < 24) return {LoadError::InvalidFileSize, {}};
        const auto size = static_cast<std::uint64_t>(end);
        // Inspection reads only the fixed header window; it does not allocate
        // or load the full container. Do not apply the full-load allocation
        // ceiling here: large disc/container files can still be inspected.
        const auto window_size = static_cast<std::size_t>(
            std::min<std::uint64_t>(size, kHeaderWindow));
        std::array<std::uint8_t, kHeaderWindow> window{};
        if (!read_range(path, 0,
                std::span<std::uint8_t>(window).first(window_size)))
            return {LoadError::HeaderReadFailure, {}};
        Header header{};
        if (parse_header(std::span<const std::uint8_t>(window.data(), window_size),
                         header, size) != ParseResult::Ok)
            return {LoadError::InvalidHeader, {}};
        LaunchPlan plan{};
        plan.header = header;
        plan.source = path;
        plan.file_size = size;
        plan.entry_point = header.entry_point;
        return {LoadError::None, std::move(plan)};
        } catch (const std::bad_alloc&) {
            return {LoadError::ResourceExhausted, {}};
        } catch (const std::length_error&) {
            return {LoadError::ResourceExhausted, {}};
        }
    }
};

} // namespace onix360::xex
