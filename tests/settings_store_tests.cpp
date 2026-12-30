#include "onix360/ui/settings_store.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>

int main() {
    using namespace onix360::ui;
    const auto root = std::filesystem::temp_directory_path() / "onix360-settings-store-tests";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const auto file = root / "configs" / "settings.ini";

    Settings expected;
    expected.compatibility_profile = 2;
    expected.performance_preset = 3;
    expected.renderer = 3;
    expected.cpu_mode = 2;
    expected.controller_deadzone = 4;
    expected.audio_latency = 3;
    expected.resolution_scale = 4;
    expected.vsync = false;
    expected.logging_enabled = true;
    if (!expected.controller_mapping.set(onix360::input::GameAction::Action1, {0, true, 47})) return EXIT_FAILURE;
    if (!expected.controller_mapping.set(onix360::input::GameAction::Action4, {onix360::input::RightShoulder, false, 30})) return EXIT_FAILURE;
    if (!SettingsStore::save(file, expected)) return EXIT_FAILURE;

    Settings loaded;
    if (!SettingsStore::load(file, loaded) || !(loaded == expected)) return EXIT_FAILURE;

    // All UI renderer choices must survive settings persistence.
    for (int renderer = 0; renderer < 6; ++renderer) {
        Settings choice;
        choice.renderer = renderer;
        Settings restored;
        if (!SettingsStore::save(file, choice) ||
            !SettingsStore::load(file, restored) ||
            restored.renderer != renderer) return EXIT_FAILURE;
    }

    {
        std::ofstream invalid(file, std::ios::trunc);
        invalid << "compatibility_profile=99\nrenderer=-1\nvsync=1\n";
    }
    Settings defaults;
    if (!SettingsStore::load(file, defaults)) return EXIT_FAILURE;
    if (defaults.compatibility_profile != 0 || defaults.renderer != 0 || !defaults.vsync)
        return EXIT_FAILURE;
    if (!(defaults.controller_mapping == onix360::input::ControllerMapping{}))
        return EXIT_FAILURE;

    Settings out_of_range;
    out_of_range.renderer = 6;
    if (SettingsStore::save(file, out_of_range)) return EXIT_FAILURE;

    std::filesystem::remove_all(root, ec);
    return EXIT_SUCCESS;
}
