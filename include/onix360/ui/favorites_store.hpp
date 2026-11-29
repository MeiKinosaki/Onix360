#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace onix360::ui {

class FavoritesStore {
public:
    explicit FavoritesStore(std::filesystem::path path) : path_(std::move(path)) {}

    [[nodiscard]] bool load(std::vector<std::filesystem::path>& favorites) const {
        std::ifstream input(path_, std::ios::binary);
        if (!input) {
            std::error_code ec;
            if (!std::filesystem::exists(path_, ec)) { favorites.clear(); return !ec; }
            return false;
        }
        std::vector<std::filesystem::path> candidate;
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty()) continue;
            std::filesystem::path value = std::filesystem::u8path(line);
            if (std::find(candidate.begin(), candidate.end(), value) == candidate.end())
                candidate.push_back(std::move(value));
        }
        if (input.bad()) return false;
        favorites = std::move(candidate);
        return true;
    }

    [[nodiscard]] bool save(const std::vector<std::filesystem::path>& favorites) const {
        std::error_code ec;
        if (!path_.parent_path().empty()) std::filesystem::create_directories(path_.parent_path(), ec);
        if (ec) return false;
        auto temporary = path_;
        temporary += ".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) return false;
            for (const auto& item : favorites) {
                const auto encoded = item.u8string();
                output.write(reinterpret_cast<const char*>(encoded.data()),
                             static_cast<std::streamsize>(encoded.size()));
                output.put('\n');
            }
            output.flush();
            if (!output) { output.close(); std::filesystem::remove(temporary, ec); return false; }
        }
        std::filesystem::rename(temporary, path_, ec);
        if (ec) {
            std::error_code remove_ec;
            std::filesystem::remove(path_, remove_ec);
            ec.clear();
            std::filesystem::rename(temporary, path_, ec);
        }
        if (ec) { std::filesystem::remove(temporary, ec); return false; }
        return true;
    }

    [[nodiscard]] static bool toggle(std::vector<std::filesystem::path>& favorites,
                                     const std::filesystem::path& game) {
        if (game.empty()) return false;
        const auto found = std::find(favorites.begin(), favorites.end(), game);
        if (found == favorites.end()) favorites.push_back(game);
        else favorites.erase(found);
        return true;
    }

private:
    std::filesystem::path path_;
};

} // namespace onix360::ui
