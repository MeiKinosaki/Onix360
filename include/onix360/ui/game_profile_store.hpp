#pragma once

#include "onix360/ui/settings_store.hpp"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace onix360::ui {

// Stores independent settings for each game path. This is configuration only;
// applying these values to a running Xenon session is handled by the runtime.
class GameProfileStore {
public:
    using Profiles = std::map<std::filesystem::path, Settings>;

    explicit GameProfileStore(std::filesystem::path path) : path_(std::move(path)) {}

    [[nodiscard]] bool load(Profiles& profiles) const {
        std::ifstream input(path_);
        if (!input) {
            std::error_code ec;
            if (!std::filesystem::exists(path_, ec)) { profiles.clear(); return !ec; }
            return false;
        }
        Profiles candidate;
        std::string encoded_path;
        Settings settings;
        while (input >> std::quoted(encoded_path)
                     >> settings.compatibility_profile
                     >> settings.performance_preset
                     >> settings.renderer
                     >> settings.cpu_mode
                     >> settings.controller_deadzone
                     >> settings.audio_latency
                     >> settings.resolution_scale
                     >> settings.vsync
                     >> settings.logging_enabled) {
            if (encoded_path.empty() || !SettingsStore::valid(settings)) return false;
            candidate[std::filesystem::u8path(encoded_path)] = settings;
        }
        if (!input.eof()) return false;
        profiles = std::move(candidate);
        return true;
    }

    [[nodiscard]] bool save(const Profiles& profiles) const {
        std::error_code ec;
        if (!path_.parent_path().empty())
            std::filesystem::create_directories(path_.parent_path(), ec);
        if (ec) return false;
        auto temporary = path_;
        temporary += ".tmp";
        {
            std::ofstream output(temporary, std::ios::trunc);
            if (!output) return false;
            for (const auto& [game, s] : profiles) {
                if (game.empty() || !SettingsStore::valid(s)) return false;
                const auto encoded = game.u8string();
                output << std::quoted(std::string(encoded.begin(), encoded.end())) << ' '
                       << s.compatibility_profile << ' ' << s.performance_preset << ' '
                       << s.renderer << ' ' << s.cpu_mode << ' ' << s.controller_deadzone << ' '
                       << s.audio_latency << ' ' << s.resolution_scale << ' '
                       << s.vsync << ' ' << s.logging_enabled << '\n';
            }
            output.flush();
            if (!output) return false;
        }
#ifdef _WIN32
        // Replace atomically on Windows without deleting the previous profile
        // first. MOVEFILE_REPLACE_EXISTING preserves the old file on failure.
        if (!MoveFileExW(temporary.c_str(), path_.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return false;
        }
#else
        // POSIX rename replaces an existing destination atomically.
        std::filesystem::rename(temporary, path_, ec);
        if (ec) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return false;
        }
#endif
        return true;
    }

    [[nodiscard]] static bool set(Profiles& profiles, const std::filesystem::path& game,
                                  const Settings& settings) {
        if (game.empty() || !SettingsStore::valid(settings)) return false;
        profiles[game] = settings;
        return true;
    }

    [[nodiscard]] static Settings resolve(const Profiles& profiles,
                                          const std::filesystem::path& game,
                                          const Settings& global_settings) {
        const auto found = profiles.find(game);
        return found != profiles.end() && SettingsStore::valid(found->second)
            ? found->second : global_settings;
    }

private:
    std::filesystem::path path_;
};

} // namespace onix360::ui
