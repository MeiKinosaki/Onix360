#include "onix360/ui/game_profile_store.hpp"
#include <cstdlib>
#include <filesystem>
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
    Settings second;
    second.compatibility_profile = 2;
    second.vsync = false;
    if (!GameProfileStore::set(profiles, "D:/Games/Forza/default.xex", first)) return EXIT_FAILURE;
    if (!GameProfileStore::set(profiles, "E:/Games/Racing/game.iso", second)) return EXIT_FAILURE;
    if (!store.save(profiles)) return EXIT_FAILURE;

    // Saving again to an existing destination must replace it successfully.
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
    if (!(GameProfileStore::resolve(loaded, "D:/Games/Forza/default.xex", global) == first)) return EXIT_FAILURE;
    if (!(GameProfileStore::resolve(loaded, "Z:/Unknown/game.xex", global) == global)) return EXIT_FAILURE;
    Settings invalid;
    invalid.renderer = 99;
    if (GameProfileStore::set(loaded, "F:/bad.xex", invalid)) return EXIT_FAILURE;
    std::filesystem::remove_all(root, ec);
    std::cout << "GameProfileStore tests passed\n";
    return EXIT_SUCCESS;
}
