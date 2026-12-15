#pragma once

#include "onix360/ui/settings_store.hpp"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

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

// Persists complete per-title overrides. A missing title entry inherits the
// global Settings object; profiles never silently create a partial Settings.
class GameProfileStore {
public:
    using Profiles = std::map<std::filesystem::path, Settings>;

    explicit GameProfileStore(std::filesystem::path path) : path_(std::move(path)) {}

    [[nodiscard]] bool load(Profiles& profiles) const {
        std::ifstream input(path_);
        if (!input) {
            std::error_code ec;
            if (!std::filesystem::exists(path_, ec)) {
                profiles.clear();
                return !ec;
            }
            return false;
        }

        std::string first_line;
        if (!std::getline(input, first_line)) {
            if (input.eof()) { profiles.clear(); return true; }
            return false;
        }

        Profiles candidate;
        if (first_line == "format=2") {
            std::string line;
            while (std::getline(input, line)) {
                if (line.empty()) continue;
                std::istringstream row(line);
                std::string encoded_path;
                Settings settings;
                if (!(row >> std::quoted(encoded_path)
                         >> settings.compatibility_profile
                         >> settings.performance_preset
                         >> settings.renderer
                         >> settings.cpu_mode
                         >> settings.controller_deadzone
                         >> settings.audio_latency
                         >> settings.resolution_scale
                         >> settings.cpu_clock_percent
                         >> settings.target_fps
                         >> settings.frame_skip
                         >> settings.cpu_cycle_skip
                         >> settings.frame_limiter
                         >> settings.vsync
                         >> settings.logging_enabled
                         >> settings.osd_enabled)) return false;
                for (std::size_t i = 0; i < input::ControllerMapping::action_count; ++i) {
                    int button = -1, trigger = -1, threshold = -1;
                    if (!(row >> button >> trigger >> threshold) ||
                        button < 0 || button > 0xffff ||
                        (trigger != 0 && trigger != 1) ||
                        threshold < 0 || threshold > 255 ||
                        !settings.controller_mapping.set(
                            static_cast<input::GameAction>(i),
                            {static_cast<std::uint16_t>(button), trigger != 0,
                             static_cast<std::uint8_t>(threshold)})) return false;
                }
                row >> std::ws;
                if (!row.eof() || encoded_path.empty() || !SettingsStore::valid(settings))
                    return false;
                candidate[std::filesystem::u8path(encoded_path)] = settings;
            }
        } else {
            // Backward compatibility with the original unversioned profile
            // format. Fields absent from v1 inherit Settings defaults.
            std::istringstream row(first_line);
            if (!read_legacy_row(row, candidate)) return false;
            std::string line;
            while (std::getline(input, line)) {
                if (line.empty()) continue;
                std::istringstream next(line);
                if (!read_legacy_row(next, candidate)) return false;
            }
        }
        if (input.bad()) return false;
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
            output << "format=2\n";
            for (const auto& [game, settings] : profiles) {
                if (game.empty() || !SettingsStore::valid(settings)) return false;
                const auto encoded = game.u8string();
                output << std::quoted(std::string(encoded.begin(), encoded.end())) << ' '
                       << settings.compatibility_profile << ' '
                       << settings.performance_preset << ' '
                       << settings.renderer << ' ' << settings.cpu_mode << ' '
                       << settings.controller_deadzone << ' ' << settings.audio_latency << ' '
                       << settings.resolution_scale << ' ' << settings.cpu_clock_percent << ' '
                       << settings.target_fps << ' ' << settings.frame_skip << ' '
                       << settings.cpu_cycle_skip << ' ' << settings.frame_limiter << ' '
                       << settings.vsync << ' ' << settings.logging_enabled << ' '
                       << settings.osd_enabled;
                const auto& bindings = settings.controller_mapping.bindings();
                for (const auto& binding : bindings)
                    output << ' ' << binding.button << ' '
                           << (binding.use_left_trigger ? 1 : 0) << ' '
                           << static_cast<unsigned>(binding.trigger_threshold);
                output << '\n';
            }
            output.flush();
            if (!output) {
                output.close();
                std::filesystem::remove(temporary, ec);
                return false;
            }
        }
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), path_.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(temporary, ec);
            return false;
        }
#else
        std::filesystem::rename(temporary, path_, ec);
        if (ec) {
            std::filesystem::remove(temporary, ec);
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

    [[nodiscard]] static bool erase(Profiles& profiles,
                                    const std::filesystem::path& game) {
        return profiles.erase(game) != 0U;
    }

    [[nodiscard]] static Settings resolve(const Profiles& profiles,
                                          const std::filesystem::path& game,
                                          const Settings& global_settings) {
        const auto found = profiles.find(game);
        return found != profiles.end() && SettingsStore::valid(found->second)
            ? found->second : global_settings;
    }

private:
    static bool read_legacy_row(std::istream& row, Profiles& profiles) {
        std::string encoded_path;
        Settings settings;
        if (!(row >> std::quoted(encoded_path)
                  >> settings.compatibility_profile
                  >> settings.performance_preset
                  >> settings.renderer
                  >> settings.cpu_mode
                  >> settings.controller_deadzone
                  >> settings.audio_latency
                  >> settings.resolution_scale
                  >> settings.vsync
                  >> settings.logging_enabled)) return false;
        row >> std::ws;
        if (!row.eof() || encoded_path.empty() || !SettingsStore::valid(settings))
            return false;
        profiles[std::filesystem::u8path(encoded_path)] = settings;
        return true;
    }

    std::filesystem::path path_;
};

} // namespace onix360::ui
