#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include "onix360/xex/xex_image_loader.hpp"
#include "onix360/disc/game_disc_loader.hpp"

namespace onix360::storage {

struct GameFile {
    std::filesystem::path path;
    std::string format;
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

    // Unified executable acquisition: standalone XEX or default.xex from XDVDFS ISO.
    // This validates metadata only; Xenon execution is a separate launch stage.
    [[nodiscard]] static xex::LoadError open_game_xex(
        const GameFile& game, xex::FullXexImage& output,
        disc::DiscLoadDiagnostics* disc_diagnostics = nullptr) {
        if (game.format == "XEX") return open_xex(game, output);
        if (game.format == "ISO") {
            const auto result = disc::GameDiscLoader::load_default_xex(
                game.path.string(), output, disc_diagnostics);
            if (result == disc::DiscLoadError::None) return xex::LoadError::None;
            if (result == disc::DiscLoadError::XexMetadataInvalid && disc_diagnostics)
                return disc_diagnostics->xex.error;
            return result == disc::DiscLoadError::InvalidDisc ||
                   result == disc::DiscLoadError::DefaultXexNotFound
                ? xex::LoadError::CannotOpen : xex::LoadError::InvalidFileSize;
        }
        return xex::LoadError::InvalidHeader;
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
                if (extension == ".iso" || extension == ".xex") {
                    std::error_code canonical_error;
                    auto identity = std::filesystem::weakly_canonical(it->path(), canonical_error);
                    if (canonical_error) identity = it->path().lexically_normal();
                    if (std::find(visited.begin(), visited.end(), identity) == visited.end()) {
                        visited.push_back(std::move(identity));
                        games.push_back({it->path(), extension == ".iso" ? "ISO" : "XEX"});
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
