#include "onix360/ui/favorites_store.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>

int main() {
    using namespace onix360::ui;
    const std::filesystem::path root = "onix360_favorites_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    FavoritesStore store(root / "favorites.txt");
    std::vector<std::filesystem::path> favorites;
    if (!store.load(favorites) || !favorites.empty()) return EXIT_FAILURE;
    const std::filesystem::path first = "D:/Games/Forza/default.xex";
    const std::filesystem::path second = "E:/Games/Other/game.iso";
    if (!FavoritesStore::toggle(favorites, first)) return EXIT_FAILURE;
    if (!FavoritesStore::toggle(favorites, second)) return EXIT_FAILURE;
    if (!store.save(favorites)) return EXIT_FAILURE;
    std::vector<std::filesystem::path> loaded;
    if (!store.load(loaded) || loaded.size() != 2) return EXIT_FAILURE;
    if (!FavoritesStore::toggle(loaded, first) || loaded.size() != 1 || loaded.front() != second)
        return EXIT_FAILURE;
    if (!FavoritesStore::toggle(loaded, second) || !loaded.empty()) return EXIT_FAILURE;
    if (FavoritesStore::toggle(loaded, {})) return EXIT_FAILURE;
    std::filesystem::remove_all(root, ec);
    std::cout << "FavoritesStore tests passed\\n";
    return EXIT_SUCCESS;
}
