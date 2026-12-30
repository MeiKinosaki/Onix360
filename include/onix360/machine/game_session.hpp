#pragma once

#include "onix360/kernel/kernel_runtime.hpp"
#include "onix360/machine/xenon_core.hpp"
#include "onix360/machine/performance_controller.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/xex/xex_image_loader.hpp"
#include "onix360/state/state_file.hpp"
#include "onix360/disc/iso_image.hpp"
#include "onix360/storage/content_loader.hpp"
#include "onix360/gpu/xenos_microcode.hpp"
#include "onix360/gpu/xenos_shader.hpp"

#include <cstddef>
#include <cstdint>
#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <limits>
#include <optional>
#include <span>
#include <vector>
#include <utility>

namespace onix360::machine {

// Owns the guest RAM and the Xenon execution context for one independently
// selected XEX. The retail console memory size is retained, while allocation
// is deferred until a user actually starts a title.
class GameSession {
public:
    static constexpr std::size_t kGuestRamSize = 512U * 1024U * 1024U;
    static constexpr std::uint64_t kPhysicalImageBase = 0x00100000U;
    static constexpr std::uint32_t kGuestImageBase = 0x82000000U;
    static constexpr std::size_t kDefaultInstructionBudget = 20000U;
    static constexpr std::uint32_t kBootstrapFramebufferWidth = 640U;
    static constexpr std::uint32_t kBootstrapFramebufferHeight = 480U;
    // Keep kernel allocations at the top of guest RAM, away from the normal
    // low-address XEX image load region. The loader's final page map is checked
    // before the guest is allowed to execute.
    static constexpr std::uint32_t kKernelHeapBase = 0x1F000000U;
    static constexpr std::uint32_t kKernelHeapSize = 0x01000000U;

    [[nodiscard]] static bool image_mappings_overlap_kernel_heap(
        std::span<const memory::AddressSpace::PageMapping> mappings) noexcept {
        constexpr std::uint64_t page_size = memory::AddressSpace::page_size;
        constexpr std::uint64_t heap_begin = kKernelHeapBase;
        constexpr std::uint64_t heap_end =
            static_cast<std::uint64_t>(kKernelHeapBase) + kKernelHeapSize;
        for (const auto& mapping : mappings) {
            if (mapping.physical_address >
                (std::numeric_limits<std::uint64_t>::max)() - page_size)
                return true;
            const auto page_end = mapping.physical_address + page_size;
            if (mapping.physical_address < heap_end && heap_begin < page_end)
                return true;
        }
        return false;
    }

    enum class Status : std::uint8_t {
        Stopped,
        Running,
        LoadFailed,
        LaunchFailed,
        GuestStopped,
    };

    struct StartResult {
        Status status{Status::LoadFailed};
        xex::LoadError load_error{xex::LoadError::None};
        xex::LoadDiagnostics diagnostics{};
        LaunchResult launch_result{LaunchResult::EntryPointNotExecutable};
        storage::StfsParseError package_error{storage::StfsParseError::None};
        // Identifies the exact bootstrap phase that rejected a launch.
        // Zero means no phase-specific failure was recorded.
        std::uint8_t failure_stage{};
        [[nodiscard]] explicit operator bool() const noexcept {
            return status == Status::Running;
        }
    };

    [[nodiscard]] StartResult start_xex(const std::filesystem::path& path) {
        xex::FullXexImage image{};
        StartResult result{};
        result.load_error = xex::XexImageLoader::read_complete_diagnostic(
            path, image, result.diagnostics);
        if (result.load_error != xex::LoadError::None) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            return result;
        }
        return start_loaded_image(image, path, result);
    }

    [[nodiscard]] StartResult start_xex_bytes(
        std::vector<std::uint8_t> bytes,
        const std::filesystem::path& source_label = {}) {
        xex::FullXexImage image{};
        StartResult result{};
        result.load_error = xex::XexImageLoader::read_complete_bytes(
            std::move(bytes), image, &result.diagnostics);
        if (result.load_error != xex::LoadError::None) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            return result;
        }
        return start_loaded_image(image, source_label, result);
    }

    // Extracts default.xex from a read-only STFS package (including XBLA
    // packages without a filename extension) and sends the resulting image
    // through the same validated XEX launch path as a loose executable.
    // The temporary extraction is removed after the image has been loaded.
    [[nodiscard]] StartResult start_stfs_package(const std::filesystem::path& package) {
        StartResult result{};
        std::error_code ec;
        const auto temp_root = std::filesystem::temp_directory_path(ec);
        if (ec) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.package_error = storage::StfsParseError::CannotOpen;
            return result;
        }

        static std::atomic<std::uint64_t> sequence{0};
        std::filesystem::path staging;
        bool created = false;
        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            staging = temp_root / ("onix360-stfs-launch-" +
                std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
            ec.clear();
            if (std::filesystem::create_directory(staging, ec)) {
                created = true;
                break;
            }
            if (ec && ec != std::errc::file_exists) break;
        }
        if (!created) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.package_error = storage::StfsParseError::CannotOpen;
            return result;
        }

        const auto extracted = staging / "default.xex";
        if (!storage::ContentLoader::extract_default_xex_from_stfs(
                package, extracted, result.package_error)) {
            std::filesystem::remove_all(staging, ec);
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            return result;
        }

        result = start_xex(extracted);
        if (result.status == Status::Running) {
            const auto parsed = storage::StfsPackageParser::parse(package);
            if (!parsed || parsed.header.volume_type != storage::StfsVolumeType::Stfs) {
                stop();
                status_ = Status::LoadFailed;
                result.status = status_;
                result.package_error = parsed ? storage::StfsParseError::UnsupportedVolumeType : parsed.error;
            } else {
                const auto table = storage::StfsPackageParser::read_file_table(package, parsed.header);
                if (!table) {
                    stop();
                    status_ = Status::LoadFailed;
                    result.status = status_;
                    result.package_error = table.error;
                } else {
                    const auto tree = storage::StfsDirectoryTree::build(table.entries);
                    if (!tree) {
                        stop();
                        status_ = Status::LoadFailed;
                        result.status = status_;
                        result.package_error = tree.error;
                    } else {
                        auto& guest_fs = kernel_runtime_.guest_file_system();
                        bool mounted = true;
                        for (const auto& node : tree.entries) {
                            const auto guest_path = std::string("game/") + node.relative_path.generic_string();
                            if (node.directory) {
                                mounted = guest_fs.create_directory(guest_path);
                                if (!mounted) break;
                                continue;
                            }
                            const auto& entry = table.entries[node.entry_index];
                            if (entry.file_size == 0) {
                                mounted = guest_fs.mount_file(guest_path, {});
                            } else {
                                const auto package_copy = package;
                                const auto header_copy = parsed.header;
                                const auto entry_copy = entry;
                                auto reader = [package_copy, header_copy, entry_copy](
                                    std::uint64_t offset, std::span<std::uint8_t> output) {
                                    storage::StfsParseError read_error{};
                                    return storage::StfsPackageParser::read_file_range(
                                        package_copy, header_copy, entry_copy, offset, output, read_error);
                                };
                                mounted = guest_fs.mount_read_only_reader(
                                    guest_path, entry.file_size, std::move(reader));
                            }
                            if (!mounted) break;
                        }
                        if (!mounted) {
                            stop();
                            status_ = Status::LoadFailed;
                            result.status = status_;
                            result.package_error = storage::StfsParseError::InvalidDirectoryEntry;
                        } else {
                            image_path_ = package;
                        }
                    }
                }
            }
        }
        std::filesystem::remove_all(staging, ec);
        return result;
    }

    // Boots the root default.xex directly from an Xbox XDVDFS ISO.
    // The disc image stays on disk; only the executable is read into memory.
    [[nodiscard]] StartResult start_iso(const std::filesystem::path& path) {
        disc::IsoImage iso;
        StartResult result{};
        if (!iso.open(path.string())) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.load_error = xex::LoadError::CannotOpen;
            return result;
        }
        disc::XdvdfsFileEntry executable{};
        bool found = iso.find_root_file("default.xex", executable);
        if (!found) found = iso.find_file("default.xex", executable);
        if (!found) found = iso.find_file("Content/default.xex", executable);
        if (!found || executable.is_directory || executable.size == 0 ||
            executable.size > xex::XexImageLoader::kMaximumImageSize) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.load_error = xex::LoadError::InvalidFileSize;
            return result;
        }
        std::vector<std::uint8_t> bytes(executable.size);
        if (!iso.read_file_range(executable, 0, bytes.data(), bytes.size())) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.load_error = xex::LoadError::HeaderReadFailure;
            return result;
        }
        return start_xex_bytes(std::move(bytes), path);
    }

    // Launch either an extracted GOD tree or the native Xbox 360 layout:
    // 00007000/<descriptor> plus Data0000, Data0001... fragments.
    [[nodiscard]] StartResult start_god_directory(const std::filesystem::path& root) {
        const auto executable = storage::ContentLoader::find_extracted_god_default_xex(root);
        if (executable) {
            auto result = start_xex(*executable);
            if (result) image_path_ = root;
            return result;
        }

        std::error_code ec;
        std::optional<std::filesystem::path> descriptor;
        for (std::filesystem::directory_iterator it(root, ec), end;
             it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec) || ec) { ec.clear(); continue; }
            const auto parsed = storage::StfsPackageParser::parse(it->path());
            if (!parsed || parsed.header.volume_type != storage::StfsVolumeType::Svod)
                continue;
            if (descriptor) {
                // More than one SVOD descriptor makes fragment ownership
                // ambiguous; never guess which title the DataNNNN files belong to.
                stop(); status_ = Status::LoadFailed;
                StartResult result{}; result.status = status_;
                result.package_error = storage::StfsParseError::UnsupportedSvodLayout;
                return result;
            }
            descriptor = it->path();
        }
        if (ec || !descriptor) {
            stop(); status_ = Status::LoadFailed;
            StartResult result{}; result.status = status_;
            result.package_error = storage::StfsParseError::InvalidDirectoryEntry;
            return result;
        }
        return start_god_package(*descriptor, root);
    }

    // A GOD package is an SVOD descriptor plus its ordered DataNNNN fragments.
    // Extract only through the existing bounded GDF path, then reuse the same
    // validated XEX launch pipeline as ISO, STFS/XBLA and loose XEX files.
    // Read only default.xex from the SVOD/GDF stream. The title's remaining
    // files stay in their GOD fragments; no whole-title extraction is performed.
    [[nodiscard]] StartResult start_god_package(
        const std::filesystem::path& package_header,
        const std::filesystem::path& fragment_directory = {}) {
        StartResult result{};
        std::vector<std::uint8_t> executable;
        if (!storage::SvodGdfReader::read_file_by_name(
                package_header, "default.xex", executable,
                result.package_error, fragment_directory)) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            return result;
        }
        result = start_xex_bytes(std::move(executable), package_header);
        if (!result) return result;

        // Mount the complete title tree before the frontend can dispatch the
        // first guest instruction batch. Every file is backed by its original
        // SVOD fragments and fetched by range; no title-wide extraction or
        // per-file RAM copy is performed.
        const auto tree = storage::SvodGdfReader::read(
            package_header, fragment_directory);
        if (!tree) {
            stop();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.package_error = tree.error;
            return result;
        }
        for (const auto& entry : tree.entries) {
            const auto guest_path = std::string("game/") +
                entry.relative_path.generic_string();
            if (entry.directory) {
                if (!kernel_runtime_.guest_file_system().create_directory(guest_path)) {
                    stop();
                    status_ = Status::LoadFailed;
                    result.status = status_;
                    result.package_error = storage::StfsParseError::InvalidDirectoryEntry;
                    return result;
                }
                continue;
            }
            if (entry.size == 0) {
                if (!kernel_runtime_.guest_file_system().mount_file(guest_path, {})) {
                    stop();
                    status_ = Status::LoadFailed;
                    result.status = status_;
                    result.package_error = storage::StfsParseError::InvalidDirectoryEntry;
                    return result;
                }
                continue;
            }
            auto reader = storage::SvodGdfReader::make_read_at(
                tree.inspection, entry);
            if (!kernel_runtime_.guest_file_system().mount_read_only_reader(
                    guest_path, entry.size, std::move(reader))) {
                stop();
                status_ = Status::LoadFailed;
                result.status = status_;
                result.package_error = storage::StfsParseError::InvalidDirectoryEntry;
                return result;
            }
        }
        image_path_ = package_header;
        return result;
    }

    // Unified library launch entry point. ISO and SVOD/GOD are resolved as
    // containers; STFS packages (including extensionless XBLA) are parsed by
    // their signatures rather than trusting their filenames.
    [[nodiscard]] StartResult start_content(
        const std::filesystem::path& source,
        const std::filesystem::path& god_fragment_directory = {}) {
        std::error_code ec;
        if (std::filesystem::is_directory(source, ec) && !ec)
            return start_god_directory(source);
        auto extension = source.extension().string();
        for (auto& ch : extension)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (extension == ".xex") return start_xex(source);
        if (extension == ".iso") return start_iso(source);

        const auto package = storage::StfsPackageParser::parse(source);
        if (!package) {
            stop(); status_ = Status::LoadFailed;
            StartResult result{}; result.status = status_;
            result.package_error = package.error;
            return result;
        }
        if (package.header.volume_type == storage::StfsVolumeType::Svod)
            return start_god_package(source, god_fragment_directory);
        // Title updates and DLC are add-on content, not boot executables. They
        // must be mounted against a matching base title before guest startup.
        if (package.header.content_type == 0x000B0000u ||
            package.header.content_type == 0x00000002u) {
            stop(); status_ = Status::LoadFailed;
            StartResult result{}; result.status = status_;
            result.package_error = storage::StfsParseError::UnsupportedWritableStfsLayout;
            return result;
        }
        return start_stfs_package(source);
    }

private:
    [[nodiscard]] StartResult start_loaded_image(
        xex::FullXexImage& image, const std::filesystem::path& source,
        StartResult result) {
        stop();
        try {
            ram_ = std::make_unique<memory::PhysicalMemory>(kGuestRamSize);
        } catch (...) {
            status_ = Status::LoadFailed;
            result.status = status_;
            return result;
        }

        core_ = XenonCore{};
        core_.attach_kernel_runtime(kernel_runtime_);
        // Bind guest physical RAM before any title code can touch Xenos MMIO;
        // scratch-register writeback must work for direct CPU register writes,
        // not only after the first command-ring submission.
        core_.bind_gpu_physical_writeback(*ram_);
        // GameSession reuses its KernelRuntime across title launches. Reset
        // per-image defaults before parsing the next XEX so a title without
        // DefaultStackSize cannot inherit the previous title's setting.
        constexpr std::uint32_t fallback_guest_stack_size = 64U * 1024U;
        if (!kernel_runtime_.set_default_guest_stack_size(fallback_guest_stack_size)) {
            ram_.reset();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }
        // Reserve a small, fixed kernel bootstrap area below the XEX image.
        // These are emulator-owned physical pages, not guessed title addresses:
        // 0x2000 hosts the ExCreateThread export stub and 0x3000 backs its
        // guest-visible exit thunk. The kernel heap occupies the final 16 MiB
        // of guest RAM (0x1F000000-0x1FFFFFFF), and XEX mappings are checked
        // against that physical interval before execution.
        constexpr std::uint32_t create_thread_stub_physical = 0x00002000U;
        constexpr std::uint32_t exit_thunk_physical = 0x00003000U;
        constexpr std::uint32_t xconfig_stub_physical = 0x00007000U;
        constexpr std::uint32_t event_stub_physical = 0x0000D000U;
        // Virtual-memory kernel exports share a dedicated guest-executable
        // trampoline page; each 16-byte slot is independently addressable.
        constexpr std::uint32_t virtual_memory_stub_physical = 0x0000F000U;
        // KeDelayExecutionThread receives its own executable trampoline page;
        // it must be mapped before the XEX import resolver can patch callers.
        constexpr std::uint32_t delay_execution_stub_physical = 0x0000E000U;
        constexpr std::uint32_t exit_thunk_guest = 0x6FFF0000U;
        try {
            kernel_heap_ = std::make_unique<kernel::KernelHeap>(
                *ram_, kKernelHeapBase, kKernelHeapSize);
        } catch (...) {
            ram_.reset();
            status_ = Status::LoadFailed;
            result.status = status_;
            return result;
        }
        // Keep bootstrap registration failures attributable. A single
        // short-circuit expression hid which kernel subsystem rejected boot.
        if (!kernel_heap_->valid()) {
            result.failure_stage = 1U;
        } else if (core_.address_space.map_page(exit_thunk_guest, exit_thunk_physical, 7U) != memory::MemoryResult::Ok) {
            result.failure_stage = 2U;
        } else if (!kernel_runtime_.register_kernel_heap_exports(
                       *kernel_heap_, 0x0062U, 0x0063U, 0x00004000U, 0x00005000U, *ram_)) {
            result.failure_stage = 3U;
        } else if (!kernel_runtime_.register_kernel_heap_tagged_export(
                       *kernel_heap_, 0x0064U, 0x00006000U, *ram_)) {
            result.failure_stage = 4U;
        } else if (!kernel_runtime_.register_kernel_thread_exports(
                       *kernel_heap_, 0x0060U, 0x0061U, create_thread_stub_physical,
                       exit_thunk_guest, *ram_, core_.address_space)) {
            result.failure_stage = 5U;
        } else if (core_.address_space.map_page(
                       delay_execution_stub_physical, delay_execution_stub_physical, 7U) != memory::MemoryResult::Ok) {
            result.failure_stage = 6U;
        } else if (!kernel_runtime_.register_guest_delay_execution_thread_export(
                       0x0068U, delay_execution_stub_physical, *ram_)) {
            result.failure_stage = 7U;
        } else if (core_.address_space.map_page(event_stub_physical, event_stub_physical, 7U) != memory::MemoryResult::Ok) {
            result.failure_stage = 8U;
        } else if (!kernel_runtime_.register_guest_event_exports(0x0069U, event_stub_physical, *ram_)) {
            result.failure_stage = 9U;
        } else if (!kernel_runtime_.register_guest_semaphore_exports(0x006DU, event_stub_physical + 0x40U, *ram_)) {
            result.failure_stage = 10U;
        } else if (!kernel_runtime_.register_xconfig_export(0x0065U, xconfig_stub_physical, *ram_)) {
            result.failure_stage = 11U;
        } else if (!kernel_runtime_.register_nt_allocate_virtual_memory_export(
                       0x0066U, 0x00008000U, *kernel_heap_, *ram_, core_.address_space)) {
            result.failure_stage = 12U;
        } else if (!kernel_runtime_.register_ke_get_current_process_type_export(0x0067U, 0x00009000U, *ram_)) {
            result.failure_stage = 13U;
        } else if (!kernel_runtime_.register_critical_section_exports(0x0070U, 0x0000A000U, *ram_)) {
            result.failure_stage = 14U;
        } else if (core_.address_space.map_page(0x0000C000U, 0x0000C000U, 7U) != memory::MemoryResult::Ok) {
            result.failure_stage = 15U;
        } else if (!kernel_runtime_.register_guest_file_exports(0x0075U, 0x0000C000U, *ram_)) {
            result.failure_stage = 16U;
        } else if (!core_.register_guest_xam_input_get_state(0x0000B000U, *ram_)) {
            result.failure_stage = 17U;
        } else if (!core_.register_guest_xam_input_get_capabilities(0x0000B100U, *ram_)) {
            result.failure_stage = 18U;
        } else if (!core_.register_guest_xam_input_set_state(0x0000B200U, *ram_)) {
            result.failure_stage = 19U;
        } else if (core_.address_space.map_page(
                       virtual_memory_stub_physical, virtual_memory_stub_physical, 7U) !=
                   memory::MemoryResult::Ok) {
            result.failure_stage = 20U;
        } else if (!kernel_runtime_.register_nt_free_virtual_memory_export(
                       0x00DCU, virtual_memory_stub_physical + 0x10U, *ram_,
                       core_.address_space)) {
            result.failure_stage = 21U;
        } else if (!kernel_runtime_.register_nt_protect_virtual_memory_export(
                       0x00E1U, virtual_memory_stub_physical + 0x20U, *ram_,
                       core_.address_space)) {
            result.failure_stage = 22U;
        } else if (!kernel_runtime_.register_nt_query_virtual_memory_export(
                       0x00EEU, virtual_memory_stub_physical + 0x30U, *ram_,
                       core_.address_space)) {
            result.failure_stage = 23U;
        }
        if (result.failure_stage != 0U) {
            kernel_runtime_ = kernel::KernelRuntime{};
            kernel_heap_.reset();
            ram_.reset();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }

        result.failure_stage = 24U;
        const bool has_import_libraries = image.header.has_import_libraries;
        const auto validated = xex::XexImageLoader::load_validated(
            image, *ram_, kPhysicalImageBase, kGuestImageBase,
            crypto::XexKeySet::Retail,
            has_import_libraries ? &kernel_runtime_ : nullptr,
            has_import_libraries ? &core_.address_space : nullptr,
            &result.diagnostics);
        if (!validated) {
            ram_.reset();
            status_ = Status::LoadFailed;
            result.status = status_;
            result.load_error = result.diagnostics.error;
            return result;
        }

        // XexPeMapper maps the complete PE virtual image, including zero-filled
        // sections. Its physical extent can therefore exceed the raw XEX
        // payload size. Reject any collision with the kernel heap before
        // allowing guest code or kernel allocations to run.
        if (image_mappings_overlap_kernel_heap(validated->page_mappings())) {
            result.failure_stage = 25U;
            stop();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }

        // XEX DefaultStackSize configures the default stack requested by
        // subsequent ExCreateThread calls (r4 == 0). Keep the runtime's
        // conservative 64 KiB fallback when the optional header is absent.
        result.failure_stage = 26U;
        if (validated->has_default_stack_size() &&
            !kernel_runtime_.set_default_guest_stack_size(
                validated->default_stack_size())) {
            ram_.reset();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }

        // Import-bearing images commit their staged address-space mappings
        // inside load_validated(); images without imports need the explicit
        // validated mapping step here.
        result.failure_stage = 27U;
        if (!has_import_libraries &&
            core_.map_validated_xex(*validated) != memory::MemoryResult::Ok) {
            ram_.reset();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }
        // Both paths now have a complete virtual image: the import-bearing
        // loader committed it transactionally; the no-import path mapped it
        // above. Guest instruction fetches must use that AddressSpace.
        core_.mmu_enabled = true;

        result.failure_stage = 28U;
        result.launch_result = core_.start_xex(*validated, *ram_);
        if (result.launch_result != LaunchResult::Started) {
            ram_.reset();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }

        // The PE stack reserve is the best per-image startup hint exposed
        // by the current validated loader. Map it fully for now; guard-page
        // and reserve-vs-commit semantics remain future kernel work.
        result.failure_stage = 29U;
        std::uint32_t boot_stack_size = validated->stack_reserve_size();
        if (boot_stack_size < 16U * 1024U ||
            boot_stack_size > 16U * 1024U * 1024U)
            boot_stack_size = validated->has_default_stack_size()
                ? validated->default_stack_size() : fallback_guest_stack_size;
        boot_stack_size = (boot_stack_size + 0xFFFU) & ~0xFFFU;
        // Reserve a free high virtual range for the boot stack. Do not assume
        // 0x70000000 is unused: retail XEX images may install additional
        // mappings/BAT windows there. Probe the complete stack span before
        // asking KernelRuntime to allocate physical backing.
        constexpr std::uint32_t stack_search_step = 0x10000U;
        std::optional<std::uint32_t> boot_stack_virtual_base;
        const auto find_stack_range = [&](std::uint32_t begin,
                                          std::uint32_t end) {
            if (end < boot_stack_size) return;
            const auto last = end - boot_stack_size;
            for (std::uint32_t candidate = begin; candidate <= last;) {
                bool available = true;
                for (std::uint32_t offset = 0; offset < boot_stack_size;
                     offset += static_cast<std::uint32_t>(
                         memory::PhysicalMemory::page_size)) {
                    if (core_.address_space.has_page_mapping(
                            static_cast<std::uint64_t>(candidate) + offset)) {
                        available = false;
                        break;
                    }
                }
                if (available) {
                    boot_stack_virtual_base = candidate;
                    return;
                }
                if (candidate > last - (std::min)(stack_search_step, last))
                    break;
                candidate += stack_search_step;
            }
        };
        // Prefer the conventional high stack window. Some titles establish
        // broad BAT windows before their entry point is adopted; if those
        // windows cover the entire preferred range, fall back to an unused
        // lower user virtual range instead of aborting the XEX launch.
        find_stack_range(0x70000000U, 0x7F000000U);
        if (!boot_stack_virtual_base)
            find_stack_range(0x10000000U, 0x6F000000U);
        // Register the XEX entry context as the initial guest thread with a
        // real mapped stack and a 16-byte aligned r1 before scheduling starts.
        result.failure_stage = 30U;
        if (!boot_stack_virtual_base ||
            !kernel_runtime_.adopt_current_guest_thread_with_stack(
                core_.state, boot_stack_size, *boot_stack_virtual_base,
                exit_thunk_guest)) {
            stop();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }
        core_.state = kernel_runtime_.thread_scheduler().find(
            *kernel_runtime_.thread_scheduler().current_id())->context;
        core_.guest_scheduler_enabled = true;

        // Allocate the bootstrap guest scanout before the title starts executing.
        // This is a bounded software presentation surface, not a claim that the
        // native Xenos display registers/shaders are fully emulated. Later guest
        // display programming will replace these dimensions with the title mode.
        result.failure_stage = 31U;
        if (!core_.gpu.configure_framebuffer(kBootstrapFramebufferWidth,
                                             kBootstrapFramebufferHeight)) {
            stop();
            status_ = Status::LaunchFailed;
            result.status = status_;
            return result;
        }

        image_path_ = source;
        status_ = Status::Running;
        result.status = status_;
        result.failure_stage = 0U;
        return result;
    }

public:
    [[nodiscard]] XenonCore::RunBatchResult run_batch(
        std::size_t instruction_budget = kDefaultInstructionBudget) noexcept {
        if (status_ != Status::Running || !ram_) {
            XenonCore::RunBatchResult result{};
            result.stop_reason = RunResult::Paused;
            return result;
        }
        // Never execute a stale CPU context after a wait blocks the last
        // runnable thread. Select a ready guest context first; if all guest
        // threads are sleeping, advance the deterministic virtual clock to
        // the nearest timer deadline and wake the expired waiters.
        if (core_.guest_scheduler_enabled &&
            !kernel_runtime_.thread_scheduler().current_id()) {
            if (!kernel_runtime_.schedule_guest_thread(core_.state)) {
                (void)kernel_runtime_.advance_idle_guest_time();
                if (!kernel_runtime_.schedule_guest_thread(core_.state)) {
                    XenonCore::RunBatchResult idle{};
                    idle.stop_reason = RunResult::Paused;
                    return idle;
                }
            }
        }
        auto result = core_.run(*ram_, performance_.scale_instruction_budget(instruction_budget));
        // Advance kernel time from guest execution, never host wall-clock time.
        // This keeps title behavior deterministic and lets expired waits enter
        // the same ready queue before the next guest CPU quantum is selected.
        if (core_.guest_scheduler_enabled && result.instructions_executed != 0U)
            kernel_runtime_.advance_guest_time(result.instructions_executed);
        // Consume guest submissions from the Xenos CP ring after each CPU
        // batch. The guest programs the ring through the emulated MMIO
        // registers; an empty/unconfigured ring is normal during early boot.
        const auto ring_base = core_.gpu.ring_buffer_base();
        const auto ring_read = core_.gpu.ring_buffer_read_pointer();
        const auto ring_write = core_.gpu.ring_buffer_write_pointer();
        if (ring_base != 0U && ring_read != ring_write) {
            result.gpu_command_fault = !core_.process_gpu_ring_buffer(*ram_);
            if (result.gpu_command_fault) {
                // A malformed or unreadable guest command stream cannot be
                // silently ignored: stop this title session and surface the
                // GPU fault to the frontend instead of presenting stale frames.
                status_ = Status::GuestStopped;
                return result;
            }
        }
        // A delivered guest exception transfers control to its vector;
        // it is not itself proof that the title has terminated. Keep the
        // session runnable so the next batch can execute the guest handler.
        if (result.stop_reason != RunResult::Executed &&
            result.stop_reason != RunResult::Paused &&
            result.stop_reason != RunResult::ExceptionTaken) {
            status_ = Status::GuestStopped;
            return result;
        }

        // Enforce a guest CPU quantum at every frontend batch boundary.
        // ExCreateThread places children in the ready queue; without this
        // boundary handoff, a CPU-bound boot thread could retain the Xenon
        // indefinitely unless it happened to call a blocking kernel API.
        // yield() saves the live architectural state, appends the outgoing
        // thread to the FIFO ready queue, and selects the highest-priority
        // runnable context. A blocked/terminated thread has no current ID and
        // is deliberately not re-enqueued here.
        if (core_.guest_scheduler_enabled && result.instructions_executed != 0U &&
            kernel_runtime_.thread_scheduler().current_id()) {
            if (!kernel_runtime_.yield_guest_thread(core_.state)) {
                status_ = Status::GuestStopped;
                result.stop_reason = RunResult::UnsupportedInstruction;
                return result;
            }
        }
        return result;
    }

    // Runs several bounded Xenon quanta as one frontend frame. Each quantum
    // passes through run_batch(), so guest thread scheduling, virtual timers,
    // Xenos ring consumption and fault propagation remain active between
    // slices. The hard batch cap prevents a frontend call from monopolizing
    // the host thread if a title never yields or reaches a wait.
    [[nodiscard]] XenonCore::RunBatchResult run_frame(
        std::size_t max_batches = 4U,
        std::size_t instruction_budget_per_batch = kDefaultInstructionBudget) noexcept {
        XenonCore::RunBatchResult frame{};
        if(status_!=Status::Running||!ram_||max_batches==0U||
           max_batches>256U||instruction_budget_per_batch==0U){
            frame.stop_reason=RunResult::Paused;
            return frame;
        }
        bool completed_all_batches=true;
        for(std::size_t batch_index=0;batch_index<max_batches;++batch_index){
            const auto batch=run_batch(instruction_budget_per_batch);
            frame.instructions_executed+=batch.instructions_executed;
            frame.stop_reason=batch.stop_reason;
            frame.instruction_limit_reached=batch.instruction_limit_reached;
            frame.guest_pc=batch.guest_pc;
            frame.instruction_pc=batch.instruction_pc;
            frame.fault_address=batch.fault_address;
            frame.instruction_word=batch.instruction_word;
            frame.exception_vector=batch.exception_vector;
            frame.gpu_command_fault=frame.gpu_command_fault||batch.gpu_command_fault;
            if(batch.gpu_command_fault||batch.stop_reason!=RunResult::Executed||
               batch.instructions_executed==0U){
                completed_all_batches=false;
                break;
            }
        }
        // Reaching the frame's batch cap is a normal bounded continuation,
        // not a guest halt. The frontend can request the next frame immediately.
        if(completed_all_batches){
            frame.stop_reason=RunResult::Executed;
            frame.instruction_limit_reached=true;
        }
        return frame;
    }

    // Loads Xenos BOOL constants directly from the live physical guest RAM.
    // physical_address is a physical RAM offset, not a guest virtual address;
    // callers must resolve guest virtual mappings before using this bridge.
    [[nodiscard]] bool load_shader_bool_constants_from_guest_ram(
        gpu::XenosShaderProgram::State& shader_state,
        std::uint64_t physical_address,
        std::uint32_t first_constant,
        std::uint32_t count) const noexcept {
        if (status_ != Status::Running || !ram_ || count == 0U ||
            first_constant >= shader_state.bool_constants.size() ||
            count > shader_state.bool_constants.size() - first_constant ||
            (physical_address & 3U) != 0U ||
            count > 256U ||
            physical_address > (std::numeric_limits<std::uint64_t>::max)() -
                static_cast<std::uint64_t>(count) * 4U)
            return false;
        std::array<std::uint8_t, 256U * 4U> bytes{};
        const auto byte_count = static_cast<std::size_t>(count) * 4U;
        if (ram_->read(physical_address,
                std::span<std::uint8_t>(bytes.data(), byte_count),
                memory::Access::Read) != memory::MemoryResult::Ok)
            return false;
        return gpu::XenosShaderProgram::load_bool_constants_from_guest_memory(
            shader_state,
            std::span<const std::uint8_t>(bytes.data(), byte_count),
            0U, 0U, first_constant, count);
    }

    // Resolves a guest virtual address through the session address space,
    // then loads BOOL constants from the resulting contiguous physical range.
    // This uses the current software page/BAT mappings; it is not a replacement
    // for the Xenon hardware MMU or hashed-page-table translation.
    [[nodiscard]] bool load_shader_bool_constants_from_guest_address(
        gpu::XenosShaderProgram::State& shader_state,
        std::uint64_t guest_virtual_address,
        std::uint32_t first_constant,
        std::uint32_t count) const noexcept {
        if (status_ != Status::Running || !ram_ || count == 0U ||
            first_constant >= shader_state.bool_constants.size() ||
            count > shader_state.bool_constants.size() - first_constant ||
            count > 256U ||
            (guest_virtual_address & 3U) != 0U)
            return false;
        const auto byte_count = static_cast<std::size_t>(count) * 4U;
        const auto translated = core_.address_space.translate_range(
            guest_virtual_address, byte_count, memory::Access::Read, *ram_);
        if (translated.result != memory::MemoryResult::Ok)
            return false;
        return load_shader_bool_constants_from_guest_ram(
            shader_state, translated.physical_address, first_constant, count);
    }

    // Loads guest BOOL constants and installs the translated vertex control-flow
    // program into the live Xenos command processor used by subsequent draws.
    // Flow/ALU are already translated IR; this does not decode native Xenos
    // control-flow microcode or infer the BOOL constant base automatically.
    [[nodiscard]] bool install_vertex_control_flow_from_guest_memory(
        std::span<const gpu::XenosShaderProgram::FlowInstruction> flow,
        std::span<const gpu::XenosShaderProgram::Instruction> alu,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || flow.empty() || alu.empty())
            return false;
        auto shader_state = initial_state;
        if (!load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;
        return core_.gpu.set_vertex_control_flow_program(
            flow, alu, shader_state, position_input, color_input,
            texcoord_input, position_output, color_output, texcoord_output);
    }

    // Decode the supported native vector-ALU and EXEC/COND_EXEC streams,
    // load the referenced BOOL window from guest virtual memory, and install
    // the resulting IR in the live Xenos vertex stage.
    [[nodiscard]] bool install_native_vertex_control_flow_from_guest_memory(
        std::span<const std::uint32_t> native_control_dwords,
        std::span<const std::uint32_t> native_alu_dwords,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || native_alu_dwords.empty() ||
            native_alu_dwords.size() % 3U != 0U ||
            native_alu_dwords.size() / 3U > 65536U)
            return false;
        std::vector<gpu::XenosShaderProgram::FlowInstruction> flow;
        std::vector<gpu::XenosShaderProgram::Instruction> alu;
        if (!gpu::XenosMicrocodeFetchDecoder::translate_control_flow_with_predicates(
                native_control_dwords, native_alu_dwords.size() / 3U, flow) ||
            !gpu::XenosMicrocodeFetchDecoder::translate_vector_alu_stream(
                native_alu_dwords, alu))
            return false;
        auto shader_state = initial_state;
        if (!load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;
        return core_.gpu.set_vertex_control_flow_program(
            flow, alu, shader_state, position_input, color_input,
            texcoord_input, position_output, color_output, texcoord_output);
    }

    // Read native Xenos shader microcode from the guest virtual address space
    // and install the supported vertex shader directly into the live GPU.
    // Xenos instruction words are fetched as big-endian guest DWORDs. This
    // removes the need for a frontend to copy/decode guest shader streams.
    // Unsupported control-flow/ALU forms still fail closed in the native
    // decoders; this is not a claim of complete Xenos ISA coverage.
    [[nodiscard]] bool install_native_vertex_shader_from_guest_memory(
        std::uint64_t control_guest_virtual_address,
        std::uint32_t control_dword_count,
        std::uint64_t alu_guest_virtual_address,
        std::uint32_t alu_dword_count,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || !ram_ ||
            (control_guest_virtual_address & 3U) != 0U ||
            (alu_guest_virtual_address & 3U) != 0U ||
            control_dword_count == 0U || control_dword_count % 3U != 0U ||
            control_dword_count > 32768U * 3U ||
            alu_dword_count == 0U || alu_dword_count % 3U != 0U ||
            alu_dword_count > 65536U * 3U ||
            bool_constant_count > 256U ||
            (bool_constant_count != 0U && (bool_guest_virtual_address & 3U) != 0U))
            return false;

        const auto read_native_dwords = [this](
            std::uint64_t guest_address, std::uint32_t dword_count,
            std::vector<std::uint32_t>& output) -> bool {
            const auto byte_count =
                static_cast<std::uint64_t>(dword_count) * sizeof(std::uint32_t);
            if (guest_address >
                (std::numeric_limits<std::uint64_t>::max)() - byte_count)
                return false;
            const auto translated = core_.address_space.translate_range(
                guest_address, static_cast<std::size_t>(byte_count),
                memory::Access::Read, *ram_);
            if (translated.result != memory::MemoryResult::Ok)
                return false;

            std::vector<std::uint8_t> bytes;
            try {
                bytes.resize(static_cast<std::size_t>(byte_count));
                output.resize(dword_count);
            } catch (...) {
                return false;
            }
            if (ram_->read(translated.physical_address, bytes,
                    memory::Access::Read) != memory::MemoryResult::Ok)
                return false;
            for (std::size_t i = 0; i < output.size(); ++i) {
                const auto offset = i * 4U;
                output[i] =
                    (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
                    (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
                    (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
                    static_cast<std::uint32_t>(bytes[offset + 3U]);
            }
            return true;
        };

        std::vector<std::uint32_t> native_control;
        std::vector<std::uint32_t> native_alu;
        if (!read_native_dwords(control_guest_virtual_address,
                control_dword_count, native_control) ||
            !read_native_dwords(alu_guest_virtual_address,
                alu_dword_count, native_alu))
            return false;

        auto shader_state = initial_state;
        if (bool_constant_count != 0U &&
            !load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;

        return core_.gpu.load_native_vertex_shader(
            native_control, native_alu, shader_state,
            position_input, color_input, texcoord_input,
            position_output, color_output, texcoord_output);
    }

    // Install a native EXEC/LOOP vertex program. Loop iteration counts
    // are resolved by the caller from the title's loop-constant state; this
    // method deliberately does not infer undocumented constant-bank layout.
    [[nodiscard]] bool install_native_vertex_control_flow_with_loops_from_guest_memory(
        std::span<const std::uint32_t> native_control_dwords,
        std::span<const std::uint32_t> native_alu_dwords,
        std::span<const std::uint16_t> resolved_loop_counts,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || !ram_ ||
            native_alu_dwords.empty() || native_alu_dwords.size() % 3U != 0U ||
            native_alu_dwords.size() / 3U > 65536U)
            return false;
        std::vector<gpu::XenosShaderProgram::FlowInstruction> flow;
        std::vector<gpu::XenosShaderProgram::Instruction> alu;
        if (!gpu::XenosMicrocodeFetchDecoder::translate_control_flow_with_loops(
                native_control_dwords, native_alu_dwords.size() / 3U,
                resolved_loop_counts, flow) ||
            !gpu::XenosMicrocodeFetchDecoder::translate_vector_alu_stream(
                native_alu_dwords, alu))
            return false;
        auto shader_state = initial_state;
        if (!load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;
        return core_.gpu.set_vertex_control_flow_program(
            flow, alu, shader_state, position_input, color_input,
            texcoord_input, position_output, color_output, texcoord_output);
    }

    // Install the supported native subroutine subset. The caller supplies
    // one resolved IR destination per decoded native control-flow record;
    // conditional/predicated calls and native address conversion are not guessed.
    [[nodiscard]] bool install_native_vertex_control_flow_with_subroutines_from_guest_memory(
        std::span<const std::uint32_t> native_control_dwords,
        std::span<const std::uint32_t> native_alu_dwords,
        std::span<const std::uint32_t> resolved_call_targets,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || !ram_ ||
            native_alu_dwords.empty() || native_alu_dwords.size() % 3U != 0U ||
            native_alu_dwords.size() / 3U > 65536U)
            return false;
        std::vector<gpu::XenosShaderProgram::FlowInstruction> flow;
        std::vector<gpu::XenosShaderProgram::Instruction> alu;
        if (!gpu::XenosMicrocodeFetchDecoder::translate_control_flow_with_subroutines(
                native_control_dwords, native_alu_dwords.size() / 3U,
                resolved_call_targets, flow) ||
            !gpu::XenosMicrocodeFetchDecoder::translate_vector_alu_stream(
                native_alu_dwords, alu))
            return false;
        auto shader_state = initial_state;
        if (!load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;
        return core_.gpu.set_vertex_control_flow_program(
            flow, alu, shader_state, position_input, color_input,
            texcoord_input, position_output, color_output, texcoord_output);
    }

    [[nodiscard]] bool install_native_vertex_control_flow_with_resolved_transfers_from_guest_memory(
        std::span<const std::uint32_t> native_control_dwords,
        std::span<const std::uint32_t> native_alu_dwords,
        std::span<const std::uint32_t> resolved_targets,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || !ram_ ||
            native_alu_dwords.empty() || native_alu_dwords.size() % 3U != 0U ||
            native_alu_dwords.size() / 3U > 65536U)
            return false;
        std::vector<gpu::XenosShaderProgram::FlowInstruction> flow;
        std::vector<gpu::XenosShaderProgram::Instruction> alu;
        if (!gpu::XenosMicrocodeFetchDecoder::translate_control_flow_with_resolved_transfers(
                native_control_dwords, native_alu_dwords.size() / 3U,
                resolved_targets, flow) ||
            !gpu::XenosMicrocodeFetchDecoder::translate_vector_alu_stream(
                native_alu_dwords, alu))
            return false;
        auto shader_state = initial_state;
        if (!load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;
        return core_.gpu.set_vertex_control_flow_program(
            flow, alu, shader_state, position_input, color_input,
            texcoord_input, position_output, color_output, texcoord_output);
    }

    [[nodiscard]] bool install_native_vertex_control_flow_with_predicated_transfers_from_guest_memory(
        std::span<const std::uint32_t> native_control_dwords,
        std::span<const std::uint32_t> native_alu_dwords,
        std::span<const std::uint32_t> resolved_targets,
        const gpu::XenosShaderProgram::State& initial_state,
        std::uint64_t bool_guest_virtual_address,
        std::uint32_t first_bool_constant,
        std::uint32_t bool_constant_count,
        std::uint8_t position_input = 0U,
        std::uint8_t color_input = 1U,
        std::uint8_t texcoord_input = 2U,
        std::uint8_t position_output = 0U,
        std::uint8_t color_output = 1U,
        std::uint8_t texcoord_output = 2U) {
        if (status_ != Status::Running || !ram_ ||
            native_alu_dwords.empty() || native_alu_dwords.size() % 3U != 0U ||
            native_alu_dwords.size() / 3U > 65536U)
            return false;
        std::vector<gpu::XenosShaderProgram::FlowInstruction> flow;
        std::vector<gpu::XenosShaderProgram::Instruction> alu;
        if (!gpu::XenosMicrocodeFetchDecoder::translate_control_flow_with_predicated_transfers(
                native_control_dwords, native_alu_dwords.size() / 3U,
                resolved_targets, flow) ||
            !gpu::XenosMicrocodeFetchDecoder::translate_vector_alu_stream(
                native_alu_dwords, alu))
            return false;
        auto shader_state = initial_state;
        if (!load_shader_bool_constants_from_guest_address(
                shader_state, bool_guest_virtual_address,
                first_bool_constant, bool_constant_count))
            return false;
        return core_.gpu.set_vertex_control_flow_program(
            flow, alu, shader_state, position_input, color_input,
            texcoord_input, position_output, color_output, texcoord_output);
    }

    [[nodiscard]] bool save_state(const std::filesystem::path& path,
                                  std::string* error = nullptr) const {
        if (status_ != Status::Running || !ram_) {
            if (error) *error = "no running game session";
            return false;
        }
        const auto machine = core_.capture_snapshot(*ram_);
        state::Snapshot snapshot;
        snapshot.cpu = machine.cpu;
        snapshot.ram = machine.physical_memory.bytes;
        snapshot.page_permissions = machine.physical_memory.page_permissions;
        snapshot.address_space = machine.address_space;
        snapshot.hashed_page_table = machine.hashed_page_table;
        snapshot.mmu_enabled = machine.mmu_enabled;
        snapshot.hashed_mmu_enabled = machine.hashed_mmu_enabled;
        snapshot.execution_paused = machine.execution_paused;
        snapshot.kernel = machine.kernel;
        return state::StateFile::save(path.string(), snapshot, error);
    }

    [[nodiscard]] bool load_state(const std::filesystem::path& path,
                                  std::string* error = nullptr) {
        if (status_ != Status::Running || !ram_) {
            if (error) *error = "no running game session";
            return false;
        }
        state::Snapshot snapshot;
        if (!state::StateFile::load(path.string(), snapshot, error)) return false;
        if (snapshot.ram.size() != ram_->size()) {
            if (error) *error = "save-state belongs to an incompatible RAM layout";
            return false;
        }
        XenonCore::Snapshot machine;
        machine.cpu = snapshot.cpu;
        machine.physical_memory.bytes = std::move(snapshot.ram);
        machine.physical_memory.page_permissions = std::move(snapshot.page_permissions);
        machine.address_space = std::move(snapshot.address_space);
        machine.hashed_page_table = std::move(snapshot.hashed_page_table);
        machine.mmu_enabled = snapshot.mmu_enabled;
        machine.hashed_mmu_enabled = snapshot.hashed_mmu_enabled;
        machine.execution_paused = snapshot.execution_paused;
        machine.kernel = std::move(snapshot.kernel);
        if (!core_.restore_snapshot(machine, *ram_)) {
            if (error) *error = "save-state machine snapshot failed validation";
            return false;
        }
        if (error) error->clear();
        return true;
    }

    void pause() noexcept {
        if (status_ == Status::Running) core_.pause();
    }
    void resume() noexcept {
        if (status_ == Status::Running) core_.resume();
    }

    // Frontend/kernel control surface for guest thread lifecycle. These
    // operations manipulate emulated Xenon contexts, never host OS threads.
    [[nodiscard]] bool suspend_guest_thread(std::uint32_t thread_id) noexcept {
        return status_ == Status::Running &&
            kernel_runtime_.suspend_guest_thread(thread_id, core_.state);
    }
    [[nodiscard]] bool resume_guest_thread(std::uint32_t thread_id) noexcept {
        return status_ == Status::Running &&
            kernel_runtime_.resume_guest_thread(thread_id);
    }
    [[nodiscard]] bool set_guest_thread_priority(
        std::uint32_t thread_id, std::uint8_t priority) noexcept {
        return status_ == Status::Running &&
            kernel_runtime_.set_guest_thread_priority(thread_id, priority);
    }
    [[nodiscard]] bool is_paused() const noexcept {
        return status_ == Status::Running && core_.is_paused();
    }

    void stop() noexcept {
        status_ = Status::Stopped;
        image_path_.clear();
        // Drop the core first: it holds a non-owning pointer to this runtime.
        // Then discard all per-title exports, import thunks, guest thread
        // contexts, heap bindings and synchronization objects before a new
        // XEX is launched. Otherwise a second game can dispatch stale thunks
        // into the previous game's RAM.
        core_ = XenonCore{};
        kernel_runtime_ = kernel::KernelRuntime{};
        kernel_heap_.reset();
        ram_.reset();
    }

    void set_cpu_clock_percent(unsigned percent) noexcept {
        performance_.set_cpu_clock_percent(percent);
    }
    void set_cpu_cycle_skip(unsigned level) noexcept {
        performance_.set_cpu_cycle_skip(level);
    }
    void configure_frame_pacing(bool limiter_enabled, unsigned target_fps,
                                unsigned frame_skip) noexcept {
        performance_.configure_frame_pacing(limiter_enabled, target_fps,
                                             frame_skip);
    }
    [[nodiscard]] bool should_present_frame() noexcept {
        return performance_.should_present();
    }
    void pace_frame() noexcept { performance_.pace_frame(); }
    [[nodiscard]] unsigned cpu_clock_percent() const noexcept {
        return performance_.cpu_clock_percent();
    }
    [[nodiscard]] PerformanceController& performance() noexcept { return performance_; }
    [[nodiscard]] const PerformanceController& performance() const noexcept { return performance_; }

    [[nodiscard]] Status status() const noexcept { return status_; }
    [[nodiscard]] const std::filesystem::path& image_path() const noexcept {
        return image_path_;
    }
    [[nodiscard]] XenonCore& core() noexcept { return core_; }
    [[nodiscard]] const XenonCore& core() const noexcept { return core_; }

    // Stable read-only scanout access for frontend renderer adapters. The
    // returned surface belongs to this session and is valid until the next
    // frame update, title restart, or stop(); callers must not retain it
    // across those operations. The front buffer is the last completed present.
    [[nodiscard]] const gpu::XenosFramebuffer& framebuffer() const noexcept {
        return core_.gpu.framebuffer();
    }

private:
    kernel::KernelRuntime kernel_runtime_{};
    std::unique_ptr<kernel::KernelHeap> kernel_heap_{};
    XenonCore core_{};
    PerformanceController performance_{};
    std::unique_ptr<memory::PhysicalMemory> ram_{};
    std::filesystem::path image_path_{};
    Status status_{Status::Stopped};
};

} // namespace onix360::machine
