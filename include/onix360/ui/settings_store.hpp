#pragma once

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace onix360::ui {

struct Settings {
    int compatibility_profile = 0;
    int performance_preset = 1;
    int renderer = 0;
    int cpu_mode = 0;
    int controller_deadzone = 2;
    int audio_latency = 1;
    int resolution_scale = 1;
    bool vsync = true;
    bool logging_enabled = false;

    friend bool operator==(const Settings&, const Settings&) = default;
};

class SettingsStore {
public:
    [[nodiscard]] static bool load(const std::filesystem::path& path, Settings& value) {
        std::ifstream input(path);
        if (!input) return false;
        Settings candidate{};
        std::string line;
        while (std::getline(input, line)) {
            const auto split = line.find('=');
            if (split == std::string::npos) continue;
            const auto key = line.substr(0, split);
            const auto raw = line.substr(split + 1);
            int number = 0;
            if (key == "compatibility_profile" && parse_int(raw, number) && number >= 0 && number < 4)
                candidate.compatibility_profile = number;
            else if (key == "performance_preset" && parse_int(raw, number) && number >= 0 && number < 4)
                candidate.performance_preset = number;
            else if (key == "renderer" && parse_int(raw, number) && number >= 0 && number < 3)
                candidate.renderer = number;
            else if (key == "cpu_mode" && parse_int(raw, number) && number >= 0 && number < 3)
                candidate.cpu_mode = number;
            else if (key == "controller_deadzone" && parse_int(raw, number) && number >= 0 && number < 5)
                candidate.controller_deadzone = number;
            else if (key == "audio_latency" && parse_int(raw, number) && number >= 0 && number < 4)
                candidate.audio_latency = number;
            else if (key == "resolution_scale" && parse_int(raw, number) && number >= 0 && number < 5)
                candidate.resolution_scale = number;
            else if (key == "vsync") candidate.vsync = raw == "1";
            else if (key == "logging_enabled") candidate.logging_enabled = raw == "1";
        }
        if (input.bad()) return false;
        value = candidate;
        return true;
    }

    [[nodiscard]] static bool save(const std::filesystem::path& path, const Settings& value) {
        if (!valid(value)) return false;
        std::error_code ec;
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
        auto temporary = path;
        temporary += ".tmp";
        {
            std::ofstream output(temporary, std::ios::trunc);
            if (!output) return false;
            output << "format=1\n"
                   << "compatibility_profile=" << value.compatibility_profile << '\n'
                   << "performance_preset=" << value.performance_preset << '\n'
                   << "renderer=" << value.renderer << '\n'
                   << "cpu_mode=" << value.cpu_mode << '\n'
                   << "controller_deadzone=" << value.controller_deadzone << '\n'
                   << "audio_latency=" << value.audio_latency << '\n'
                   << "resolution_scale=" << value.resolution_scale << '\n'
                   << "vsync=" << (value.vsync ? 1 : 0) << '\n'
                   << "logging_enabled=" << (value.logging_enabled ? 1 : 0) << '\n';
            output.flush();
            if (!output) {
                output.close();
                std::filesystem::remove(temporary, ec);
                return false;
            }
        }
        std::filesystem::rename(temporary, path, ec);
        if (ec) {
            std::error_code remove_error;
            std::filesystem::remove(path, remove_error);
            ec.clear();
            std::filesystem::rename(temporary, path, ec);
        }
        if (ec) {
            std::error_code remove_error;
            std::filesystem::remove(temporary, remove_error);
            return false;
        }
        return true;
    }

    [[nodiscard]] static constexpr bool valid(const Settings& value) noexcept {
        return value.compatibility_profile >= 0 && value.compatibility_profile < 4 &&
               value.performance_preset >= 0 && value.performance_preset < 4 &&
               value.renderer >= 0 && value.renderer < 3 &&
               value.cpu_mode >= 0 && value.cpu_mode < 3 &&
               value.controller_deadzone >= 0 && value.controller_deadzone < 5 &&
               value.audio_latency >= 0 && value.audio_latency < 4 &&
               value.resolution_scale >= 0 && value.resolution_scale < 5;
    }

private:
    static bool parse_int(const std::string& raw, int& value) {
        if (raw.empty()) return false;
        try {
            std::size_t used = 0;
            const int parsed = std::stoi(raw, &used);
            if (used != raw.size()) return false;
            value = parsed;
            return true;
        } catch (...) {
            return false;
        }
    }
};

} // namespace onix360::ui
