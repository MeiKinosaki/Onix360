#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include "onix360/xex/xex_image_loader.hpp"

namespace onix360::storage {

struct GameFile {
    std::filesystem::path path;
    std::string format;
    std::uintmax_t size_bytes = 0;
    bool size_known = false;
};

class GameLibrary {
public:
    // Opens a library entry through the full metadata reader. This is inspection
    // only: it never maps guest memory or starts a Xenon execution session.
    [[nodiscard]] static xex::LoadError open_xex(
        const GameFile& game, xex::FullXexImage& output) {
        auto extension = game.path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (game.format != "XEX" || extension != ".xex")
            return xex::LoadError::InvalidHeader;
        return xex::XexImageLoader::read_complete(game.path, output);
    }

    [[nodiscard]] static std::vector<GameFile> scan(
        const std::filesystem::path& root) {
        return scan_roots({root});
    }

    // Scans the portable ROM directory and any additional mounted game roots.
    // Canonical paths are used to avoid duplicate entries when roots overlap.
    [[nodiscard]] static std::vector<GameFile> scan_roots(
        const std::vector<std::filesystem::path>& roots) {
        std::vector<GameFile> games;
        std::vector<std::filesystem::path> visited;
        for (const auto& root : roots) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec) || ec) continue;

        std::filesystem::recursive_directory_iterator it(
            root, std::filesystem::directory_options::skip_permission_denied, ec);
        const std::filesystem::recursive_directory_iterator end;
        while (it != end) {
            if (ec) {
                ec.clear();
                it.increment(ec);
                continue;
            }
            std::error_code type_error;
            if (it->is_regular_file(type_error) && !type_error) {
                auto extension = it->path().extension().string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                if (extension == ".iso" || extension == ".xex" || extension == ".xbe") {
                    std::error_code canonical_error;
                    auto identity = std::filesystem::weakly_canonical(it->path(), canonical_error);
                    if (canonical_error) identity = it->path().lexically_normal();
                    if (std::find(visited.begin(), visited.end(), identity) == visited.end()) {
                        visited.push_back(std::move(identity));
                        std::error_code size_error;
                        const auto size = std::filesystem::file_size(it->path(), size_error);
                        games.push_back({it->path(),
                            extension == ".iso" ? "ISO" : (extension == ".xbe" ? "XBE" : "XEX"),
                            size_error ? 0U : size, !size_error});
                    }
                }
            }
            it.increment(ec);
        }
        }
        std::sort(games.begin(), games.end(),
            [](const GameFile& a, const GameFile& b) {
                return a.path.filename().string() < b.path.filename().string();
            });
        return games;
    }
};

} // namespace onix360::storage
