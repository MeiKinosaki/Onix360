#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <set>

namespace onix360::storage {

enum class GuestFileMode : std::uint8_t { ReadOnly, ReadWrite };
enum class GuestSeekOrigin : std::uint8_t { Begin, Current, End };

// Sandboxed guest-visible file table. Files are explicitly mounted by the
// frontend/content layer; guest paths never access arbitrary host paths.
class GuestFileSystem {
public:
    using ReadAt = std::function<bool(std::uint64_t, std::span<std::uint8_t>)>;
    static constexpr std::size_t maximum_file_size = 64U * 1024U * 1024U;

    static constexpr std::size_t maximum_mounted_files = 4096U;

    struct OpenFileSnapshot {
        std::uint32_t handle{};
        std::string path;
        std::uint64_t position{};
        GuestFileMode mode{GuestFileMode::ReadOnly};
        bool directory{};
    };
    struct Snapshot {
        std::uint32_t next_handle{1U};
        std::vector<OpenFileSnapshot> open_files;
    };

    [[nodiscard]] Snapshot capture_snapshot() const {
        Snapshot snapshot;
        snapshot.next_handle = next_handle_;
        snapshot.open_files.reserve(open_files_.size());
        for (const auto& [handle, file] : open_files_)
            snapshot.open_files.push_back(
                {handle, file.path, file.position, file.mode, file.directory});
        return snapshot;
    }

    // Restore only transient handles/cursors. Mounted files and reader
    // callbacks belong to the frontend and remain mounted across a state load.
    // Validate the complete handle table before replacing the live table.
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (snapshot.next_handle == 0U ||
            snapshot.open_files.size() > maximum_mounted_files * 16U)
            return false;
        std::map<std::uint32_t, OpenFile> restored;
        std::uint32_t largest_handle = 0U;
        try {
            for (const auto& source : snapshot.open_files) {
                const auto normalized = normalize(source.path);
                if (source.handle == 0U || !normalized ||
                    *normalized != source.path ||
                    (source.mode != GuestFileMode::ReadOnly &&
                     source.mode != GuestFileMode::ReadWrite))
                    return false;
                const bool is_dir = is_directory(source.path);
                const bool is_file = files_.contains(source.path) ||
                                     readers_.contains(source.path);
                if (source.directory != is_dir ||
                    (source.directory ? !is_dir : !is_file) ||
                    !restored.emplace(source.handle,
                        OpenFile{source.path, source.position,
                                 source.mode, source.directory}).second)
                    return false;
                largest_handle = (std::max)(largest_handle, source.handle);
            }
        } catch (...) {
            return false;
        }
        if (snapshot.next_handle <= largest_handle) return false;
        open_files_.swap(restored);
        next_handle_ = snapshot.next_handle;
        return true;
    }

    [[nodiscard]] bool create_directory(std::string_view path) {
        const auto normalized = normalize(path);
        if (!normalized || files_.contains(*normalized) || readers_.contains(*normalized))
            return false;
        directories_.insert(*normalized);
        return true;
    }

    [[nodiscard]] bool is_directory(std::string_view path) const {
        const auto normalized = normalize(path);
        if (!normalized) return false;
        if (normalized->empty()) return true;
        if (directories_.contains(*normalized)) return true;
        const auto prefix = *normalized + "/";
        const auto has_child = [&](const auto& mounted) {
            const auto it = mounted.lower_bound(prefix);
            return it != mounted.end() && it->first.starts_with(prefix);
        };
        return has_child(files_) || has_child(readers_);
    }

    [[nodiscard]] bool create_file(std::string_view path) {
        const auto normalized = normalize(path);
        if (!normalized || files_.contains(*normalized) || readers_.contains(*normalized) ||
            directories_.contains(*normalized) ||
            files_.size() + readers_.size() >= maximum_mounted_files) return false;
        files_.emplace(*normalized, std::vector<std::uint8_t>{});
        return true;
    }

    // Returns immediate file/directory names in stable lexical order. An empty
    // path or "/" denotes the guest filesystem root; invalid paths return nullopt.
    [[nodiscard]] std::optional<std::vector<std::string>> list_directory(
        std::string_view path) const {
        std::string normalized;
        if (!path.empty() && path != "/" && path != "\\") {
            const auto value = normalize(path);
            if (!value) return std::nullopt;
            normalized = *value;
        }
        const std::string prefix = normalized.empty() ? std::string{} : normalized + "/";
        std::map<std::string, bool> entries;
        const auto add_entries = [&](const auto& mounted) {
            for (const auto& [file_path, backing] : mounted) {
                (void)backing;
                if (!file_path.starts_with(prefix)) continue;
                const auto remainder = file_path.substr(prefix.size());
                if (remainder.empty()) continue;
                const auto separator = remainder.find('/');
                const auto name = remainder.substr(0, separator);
                entries.emplace(name, separator != std::string::npos);
            }
        };
        add_entries(files_);
        add_entries(readers_);
        std::vector<std::string> result;
        result.reserve(entries.size());
        for (const auto& [name, is_directory] : entries) {
            (void)is_directory;
            result.push_back(name);
        }
        return result;
    }

    [[nodiscard]] bool rename_file(std::string_view old_path,
                                    std::string_view new_path) {
        const auto old_name = normalize(old_path);
        const auto new_name = normalize(new_path);
        if (!old_name || !new_name || *old_name == *new_name ||
            !files_.contains(*old_name) || files_.contains(*new_name))
            return false;
        auto node = files_.extract(*old_name);
        node.key() = *new_name;
        const auto inserted = files_.insert(std::move(node));
        if (!inserted.inserted) return false;
        for (auto& [handle, open_file] : open_files_) {
            (void)handle;
            if (open_file.path == *old_name) open_file.path = *new_name;
        }
        return true;
    }

    [[nodiscard]] bool remove_file(std::string_view path) {
        const auto normalized = normalize(path);
        if (!normalized || !files_.contains(*normalized)) return false;
        for (const auto& [handle, open_file] : open_files_) {
            (void)handle;
            if (open_file.path == *normalized) return false;
        }
        return files_.erase(*normalized) == 1U;
    }

    [[nodiscard]] bool mount_file(std::string_view path,
                                  std::span<const std::uint8_t> bytes) {
        const auto normalized = normalize(path);
        if (!normalized || bytes.size() > maximum_file_size ||
            readers_.contains(*normalized)) return false;
        files_[*normalized] = std::vector<std::uint8_t>(bytes.begin(), bytes.end());
        return true;
    }

    // Read-only backing stream: guest reads fetch only the requested range.
    [[nodiscard]] bool mount_read_only_reader(
        std::string_view path, std::uint64_t size, ReadAt reader) {
        const auto normalized = normalize(path);
        if (!normalized || !reader || files_.contains(*normalized) || directories_.contains(*normalized) ||
            readers_.contains(*normalized) ||
            files_.size() + readers_.size() >= maximum_mounted_files) return false;
        readers_.emplace(*normalized, ReaderFile{size, std::move(reader)});
        return true;
    }

    [[nodiscard]] bool contains_path(std::string_view path) const {
        const auto normalized = normalize(path);
        return normalized && (files_.contains(*normalized) || readers_.contains(*normalized) || is_directory(*normalized));
    }

    [[nodiscard]] std::optional<std::uint32_t> open(
        std::string_view path, GuestFileMode mode = GuestFileMode::ReadOnly) {
        const auto normalized = normalize(path);
        if (!normalized || (!files_.contains(*normalized) && !readers_.contains(*normalized) && !is_directory(*normalized)) ||
            next_handle_ == std::numeric_limits<std::uint32_t>::max())
            return std::nullopt;
        const auto handle = next_handle_++;
        open_files_.emplace(handle, OpenFile{*normalized, 0, mode, is_directory(*normalized)});
        return handle;
    }

    [[nodiscard]] std::optional<std::uint64_t> read(
        std::uint32_t handle, std::span<std::uint8_t> output) {
        const auto it = open_files_.find(handle);
        if (it == open_files_.end()) return std::nullopt;
        if (it->second.directory) return std::nullopt;
        const auto file = files_.find(it->second.path);
        if (file != files_.end()) {
            const auto start = (std::min)(it->second.position, file->second.size());
            const auto count = (std::min)(file->second.size() - start, output.size());
            std::copy_n(file->second.begin() + static_cast<std::ptrdiff_t>(start), count, output.begin());
            it->second.position = start + count;
            return count;
        }
        const auto source = readers_.find(it->second.path);
        if (source == readers_.end()) return std::nullopt;
        const auto start = it->second.position;
        const auto count = static_cast<std::size_t>((std::min)(source->second.size -
            (std::min)(source->second.size, start), static_cast<std::uint64_t>(output.size())));
        if (count && !source->second.read_at(start, output.first(count))) return std::nullopt;
        it->second.position = start + count;
        return count;
    }

    [[nodiscard]] std::optional<std::uint64_t> write(
        std::uint32_t handle, std::span<const std::uint8_t> input) {
        const auto it = open_files_.find(handle);
        if (it == open_files_.end() || it->second.mode != GuestFileMode::ReadWrite)
            return std::nullopt;
        auto file = files_.find(it->second.path);
        if (readers_.contains(it->second.path) || file == files_.end() || input.size() > maximum_file_size -
            (std::min)(it->second.position, maximum_file_size))
            return std::nullopt;
        const auto end = it->second.position + input.size();
        if (end > maximum_file_size || end > (std::numeric_limits<std::size_t>::max)()) return std::nullopt;
        if (end > file->second.size()) file->second.resize(end);
        std::copy(input.begin(), input.end(),
                  file->second.begin() + static_cast<std::ptrdiff_t>(it->second.position));
        it->second.position = static_cast<std::uint64_t>(end);
        return input.size();
    }

    [[nodiscard]] bool seek(std::uint32_t handle, std::int64_t offset,
                            GuestSeekOrigin origin) noexcept {
        const auto it = open_files_.find(handle);
        if (it == open_files_.end()) return false;
        const auto size = size_of(it->second.path);
        if (!size) return false;
        std::uint64_t base = 0;
        if (origin == GuestSeekOrigin::Current) base = it->second.position;
        else if (origin == GuestSeekOrigin::End) base = *size;
        if (offset < 0) {
            const auto magnitude = static_cast<std::uint64_t>(-(offset + 1)) + 1U;
            if (magnitude > base) return false;
            it->second.position = base - magnitude;
        } else {
            const auto positive = static_cast<std::uint64_t>(offset);
            if (positive > (std::numeric_limits<std::uint64_t>::max)() - base) return false;
            it->second.position = base + positive;
        }
        return true;
    }

    [[nodiscard]] bool close(std::uint32_t handle) noexcept {
        return open_files_.erase(handle) == 1U;
    }
    [[nodiscard]] std::optional<std::uint64_t> file_size(std::uint32_t handle) const noexcept {
        const auto it = open_files_.find(handle);
        if (it == open_files_.end() || it->second.directory) return std::nullopt;
        return size_of(it->second.path);
    }
    [[nodiscard]] std::size_t mounted_file_count() const noexcept { return files_.size() + readers_.size(); }
    [[nodiscard]] std::size_t open_handle_count() const noexcept { return open_files_.size(); }

private:
    struct ReaderFile { std::uint64_t size{}; ReadAt read_at; };
    [[nodiscard]] std::optional<std::uint64_t> size_of(const std::string& path) const noexcept {
        if (const auto it = files_.find(path); it != files_.end()) return it->second.size();
        if (const auto it = readers_.find(path); it != readers_.end()) return it->second.size;
        return std::nullopt;
    }
    struct OpenFile {
        std::string path;
        std::uint64_t position{};
        GuestFileMode mode{GuestFileMode::ReadOnly};
        bool directory{};
    };

    [[nodiscard]] static std::optional<std::string> normalize(std::string_view path) {
        if (path.empty() || path.size() > 1024U) return std::nullopt;
        std::string result;
        result.reserve(path.size());
        std::string segment;
        const auto flush_segment = [&]() -> bool {
            if (segment.empty() || segment == ".") {
                segment.clear();
                return true;
            }
            if (segment == "..") return false;
            if (!result.empty()) result.push_back('/');
            result += segment;
            segment.clear();
            return true;
        };
        for (const unsigned char raw : path) {
            if (raw == 0 || raw < 0x20U || raw == ':' || raw == '\\') {
                if (raw == '\\') {
                    if (!flush_segment()) return std::nullopt;
                    continue;
                }
                return std::nullopt;
            }
            if (raw == '/') {
                if (!flush_segment()) return std::nullopt;
                continue;
            }
            segment.push_back(static_cast<char>(
                raw >= 'A' && raw <= 'Z' ? raw + ('a' - 'A') : raw));
        }
        if (!flush_segment() || result.empty()) return std::nullopt;
        return result;
    }

    std::uint32_t next_handle_{1};
    std::map<std::string, std::vector<std::uint8_t>> files_;
    std::map<std::string, ReaderFile> readers_;
    std::set<std::string> directories_;
    std::map<std::uint32_t, OpenFile> open_files_;
};

} // namespace onix360::storage
