#include "onix360/ui/game_profile_store.hpp"
#include "onix360/input/controller_mapping.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
    using namespace onix360::ui;
    const std::filesystem::path root = "onix360_game_profiles_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    GameProfileStore store(root / "profiles.ini");
    GameProfileStore::Profiles profiles;

    Settings first;
    first.renderer = 1;
    first.resolution_scale = 2;
    first.cpu_clock_percent = 135;
    first.target_fps = 120;
    first.frame_skip = 2;
    first.cpu_cycle_skip = 1;
    first.frame_limiter = false;
    first.logging_enabled = true;
    if (!first.controller_mapping.set(onix360::input::GameAction::Confirm,
                                      {onix360::input::X, false, 45})) return EXIT_FAILURE;

    Settings second;
    second.compatibility_profile = 2;
    second.vsync = false;
    second.osd_enabled = false;
    if (!GameProfileStore::set(profiles, "D:/Games/Forza/default.xex", first)) return EXIT_FAILURE;
    if (!GameProfileStore::set(profiles, "E:/Games/Racing/game.iso", second)) return EXIT_FAILURE;
    if (!store.save(profiles)) return EXIT_FAILURE;

    // Replacing an existing destination must preserve atomic file replacement.
    first.renderer = 2;
    first.resolution_scale = 3;
    if (!GameProfileStore::set(profiles, "D:/Games/Forza/default.xex", first))
        return EXIT_FAILURE;
    if (!store.save(profiles)) return EXIT_FAILURE;

    GameProfileStore::Profiles loaded;
    if (!store.load(loaded) || loaded.size() != 2) return EXIT_FAILURE;
    if (!(loaded.at("D:/Games/Forza/default.xex") == first)) return EXIT_FAILURE;
    if (!(loaded.at("E:/Games/Racing/game.iso") == second)) return EXIT_FAILURE;

    Settings global;
    global.performance_preset = 3;
    global.target_fps = 45;
    if (!(GameProfileStore::resolve(loaded, "D:/Games/Forza/default.xex", global) == first))
        return EXIT_FAILURE;
    if (!(GameProfileStore::resolve(loaded, "Z:/Unknown/game.xex", global) == global))
        return EXIT_FAILURE;

    // Removing an override restores inheritance from the global settings.
    if (!GameProfileStore::erase(loaded, "D:/Games/Forza/default.xex") ||
        GameProfileStore::erase(loaded, "D:/Games/Forza/default.xex") ||
        !(GameProfileStore::resolve(loaded, "D:/Games/Forza/default.xex", global) == global))
        return EXIT_FAILURE;

    // Existing v1 profiles remain readable; new fields inherit safe defaults.
    const auto legacy_path = root / "legacy.ini";
    {
        std::ofstream legacy(legacy_path);
        legacy << "\"D:/Games/Legacy/game.xex\" 2 1 0 0 2 1 1 1 0\n";
    }
    GameProfileStore legacy_store(legacy_path);
    GameProfileStore::Profiles legacy_profiles;
    if (!legacy_store.load(legacy_profiles) || legacy_profiles.size() != 1)
        return EXIT_FAILURE;
    const auto& legacy = legacy_profiles.begin()->second;
    if (legacy.compatibility_profile != 2 || legacy.cpu_clock_percent != 100 ||
        legacy.target_fps != 60 || !legacy.frame_limiter ||
        legacy.controller_mapping != onix360::input::ControllerMapping{}) return EXIT_FAILURE;

    Settings invalid;
    invalid.renderer = 99;
    if (GameProfileStore::set(loaded, "F:/bad.xex", invalid)) return EXIT_FAILURE;
    std::filesystem::remove_all(root, ec);
    std::cout << "GameProfileStore tests passed\n";
    return EXIT_SUCCESS;
}
