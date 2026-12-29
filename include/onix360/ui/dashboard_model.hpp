#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace onix360::ui {
enum class DashboardPage : std::uint8_t { Home, Library, Content, Favorites, Recent, GameDetails, SaveStates, Settings, Controller, Video, Audio, Storage, About };
enum class LibraryView : std::uint8_t { LargeCovers, CompactCovers, List };
enum class DashboardAction : std::uint8_t { None, LaunchSelected, OpenLibrary, OpenContent, OpenFavorites, OpenRecent, OpenSettings, OpenSaveStates, ScanLibrary, OpenGameDetails };
struct DashboardNavigationItem { DashboardPage page; std::string_view label; std::string_view glyph; };
inline constexpr std::array<DashboardNavigationItem, 6> kDashboardNavigation{{
 {DashboardPage::Home, "Início", "home"}, {DashboardPage::Library, "Jogos", "library"},
 {DashboardPage::Content, "Content", "folder"}, {DashboardPage::SaveStates, "Estados", "save"},
 {DashboardPage::Favorites, "Favoritos", "star"}, {DashboardPage::Settings, "Configurações", "settings"}
}};
[[nodiscard]] constexpr DashboardAction action_for_page(DashboardPage page) noexcept {
 switch (page) {
 case DashboardPage::Home: return DashboardAction::None;
 case DashboardPage::Library: return DashboardAction::OpenLibrary;
 case DashboardPage::Content: return DashboardAction::OpenContent;
 case DashboardPage::Favorites: return DashboardAction::OpenFavorites;
 case DashboardPage::Recent: return DashboardAction::OpenRecent;
 case DashboardPage::SaveStates: return DashboardAction::OpenSaveStates;
 case DashboardPage::Settings: case DashboardPage::Controller: case DashboardPage::Video:
 case DashboardPage::Audio: case DashboardPage::Storage: return DashboardAction::OpenSettings;
 case DashboardPage::GameDetails: return DashboardAction::OpenGameDetails;
 case DashboardPage::About: return DashboardAction::None;
 }
 return DashboardAction::None;
}
[[nodiscard]] constexpr std::size_t move_dashboard_selection(std::size_t selected, std::size_t item_count, int horizontal, int vertical, std::size_t columns) noexcept {
 if (item_count == 0 || columns == 0) return 0;
 if (selected >= item_count) selected = item_count - 1;
 const std::size_t rows = (item_count + columns - 1) / columns;
 std::size_t row = selected / columns, column = selected % columns;
 if (horizontal < 0 && column > 0) --column;
 else if (horizontal > 0 && column + 1 < columns && row * columns + column + 1 < item_count) ++column;
 if (vertical < 0 && row > 0) --row;
 else if (vertical > 0 && row + 1 < rows) ++row;
 const std::size_t next = row * columns + column;
 return next < item_count ? next : item_count - 1;
}
} // namespace onix360::ui
