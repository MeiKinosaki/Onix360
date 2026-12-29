#pragma once

#include <algorithm>
#include <cctype>
#include <array>
#include <fstream>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include <utility>
#include "onix360/storage/stfs_package.hpp"

namespace onix360::storage {

enum class ContentKind { GamesOnDemand, XboxLiveArcade, DownloadableContent, TitleUpdate, StfsPackage };

struct ContentEntry {
    std::filesystem::path path;
    ContentKind kind{};
    std::string format;
    bool stfs_header_valid{};
    std::uint32_t title_id{};
    std::uint32_t content_type{};
    std::string title_name;
    bool stfs_file_table_valid{};
    std::size_t stfs_file_count{};
    bool contains_default_xex{};
};

class ContentLibrary {
public:
    [[nodiscard]] static std::vector<ContentEntry> scan(const std::filesystem::path& rom_root) {
        return scan_roots({rom_root});
    }

    [[nodiscard]] static std::vector<ContentEntry> scan_roots(
        const std::vector<std::filesystem::path>& roots) {
        std::vector<ContentEntry> entries;
        std::vector<std::filesystem::path> visited_roots;
        std::vector<std::filesystem::path> visited_entries;
        const auto already_added = [&](const std::filesystem::path& path) {
            std::error_code path_error;
            auto identity = std::filesystem::weakly_canonical(path, path_error);
            if (path_error) { path_error.clear(); identity = path.lexically_normal(); }
            if (std::find(visited_entries.begin(), visited_entries.end(), identity) != visited_entries.end())
                return true;
            visited_entries.push_back(std::move(identity));
            return false;
        };
        for (const auto& rom_root : roots) {
        std::error_code ec;
        if (!std::filesystem::is_directory(rom_root, ec) || ec) continue;
        auto root_identity = std::filesystem::weakly_canonical(rom_root, ec);
        if (ec) { ec.clear(); root_identity = rom_root.lexically_normal(); }
        if (std::find(visited_roots.begin(), visited_roots.end(), root_identity) != visited_roots.end()) continue;
        visited_roots.push_back(std::move(root_identity));

        const auto add_directory = [&](const std::filesystem::path& directory,
                                       ContentKind kind, const char* format) {
            if (!already_added(directory)) entries.push_back({directory, kind, format});
        };

        std::filesystem::recursive_directory_iterator it(
            rom_root, std::filesystem::directory_options::skip_permission_denied, ec);
        const std::filesystem::recursive_directory_iterator end;
        while (it != end) {
            if (ec) {
                ec.clear();
                it.increment(ec);
                continue;
            }

            const auto path = it->path();
            std::error_code type_error;
            if (it->is_directory(type_error) && !type_error) {
                const auto folder = path.filename().string();
                if (folder == "00007000") {
                    std::error_code data_error;
                    const bool has_data = std::filesystem::exists(path / "Data0000", data_error) && !data_error;
                    if (has_data) {
                        add_directory(path, ContentKind::GamesOnDemand, "GOD");
                        // GOD Data000x chunks are not ordinary filesystems; do not
                        // mistake their contents for extracted XEX files.
                        it.disable_recursion_pending();
                    }
                } else if (folder == "000D0000") {
                    add_directory(path, ContentKind::XboxLiveArcade, "XBLA");
                } else if (folder == "00000002") {
                    add_directory(path, ContentKind::DownloadableContent, "DLC");
                } else if (folder == "000B0000") {
                    add_directory(path, ContentKind::TitleUpdate, "Title Update");
                }
            } else {
                // Do not follow file symlinks while scanning user-controlled media.
                const auto status = it->symlink_status(type_error);
                if (type_error || !std::filesystem::is_regular_file(status)) {
                    it.increment(ec);
                    continue;
                }

                auto extension = path.extension().string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                const bool named_stfs = extension == ".con" || extension == ".live" || extension == ".pirs";
                const bool in_xbla_content_folder = path.parent_path().filename() == "000D0000";
                const bool extensionless_xbla = in_xbla_content_folder && extension.empty();
                if (named_stfs || extensionless_xbla) {
                    // Extensionless candidates are considered only in the canonical
                    // XBLA content directory and only retained after STFS validation.
                    const auto parsed = StfsPackageParser::parse(path);
                    if (parsed) {
                        ContentEntry entry{path,
                            extensionless_xbla ? ContentKind::XboxLiveArcade : ContentKind::StfsPackage,
                            extensionless_xbla ? "XBLA STFS Package" : "STFS Package"};
                        entry.stfs_header_valid = true;
                        entry.title_id = parsed.header.title_id;
                        entry.content_type = parsed.header.content_type;
                        entry.title_name = parsed.header.title_name;
                        const auto table = StfsPackageParser::read_file_table(path, parsed.header);
                        if (table) {
                            entry.stfs_file_table_valid = true;
                            entry.stfs_file_count = table.entries.size();
                            for (const auto& file : table.entries) {
                                std::string name = file.name;
                                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                                if (!file.directory && name == "default.xex") {
                                    entry.contains_default_xex = true;
                                    break;
                                }
                            }
                        }
                        if (!already_added(path)) entries.push_back(std::move(entry));
                    }
                }
            }
            it.increment(ec);
        }

        }
        std::sort(entries.begin(), entries.end(), [](const ContentEntry& a, const ContentEntry& b) {
            return a.path.generic_string() < b.path.generic_string();
        });
        return entries;
    }
};

} // namespace onix360::storage
