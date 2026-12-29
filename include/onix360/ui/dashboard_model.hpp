#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace onix360::ui {

enum class DashboardPage : std::uint8_t {
    Home, Library, Content, Favorites, Recent, GameDetails, SaveStates,
    Settings, Controller, Video, Audio, Storage, About
};

enum class LibraryView : std::uint8_t { LargeCovers, CompactCovers, List };

enum class DashboardAction : std::uint8_t {
    None, LaunchSelected, OpenLibrary, OpenContent, OpenFavorites,
    OpenRecent, OpenSettings, OpenSaveStates, ScanLibrary, OpenGameDetails
};

struct DashboardNavigationItem {
    DashboardPage page;
    std::string_view label;
    std::string_view glyph;
};

inline constexpr std::array<DashboardNavigationItem, 6> kDashboardNavigation{{
    {DashboardPage::Home, "Início", "home"},
    {DashboardPage::Library, "Jogos", "library"},
    {DashboardPage::Content, "Content", "folder"},
    {DashboardPage::SaveStates, "Estados", "save"},
    {DashboardPage::Favorites, "Favoritos", "star"},
    {DashboardPage::Settings, "Configurações", "settings"}
}};

enum class DashboardSettingsCategory : std::uint8_t {
    Compatibility, Performance, Graphics, Cpu, Controls,
    Audio, Display, Synchronization, Diagnostics, InputMapping
};

struct DashboardSettingsItem {
    DashboardSettingsCategory category;
    std::string_view label;
    std::string_view glyph;
};

// Keep the dashboard's settings taxonomy aligned with the ten existing
// settings pages in Onix360Window. This is presentation metadata only:
// each option remains enabled only when its runtime backend supports it.
inline constexpr std::array<DashboardSettingsItem, 10> kDashboardSettings{{
    {DashboardSettingsCategory::Compatibility, "Compatibilidade", "shield-check"},
    {DashboardSettingsCategory::Performance, "Desempenho", "gauge"},
    {DashboardSettingsCategory::Graphics, "Gráficos e renderer", "monitor"},
    {DashboardSettingsCategory::Cpu, "CPU e emulação", "cpu"},
    {DashboardSettingsCategory::Controls, "Controles", "gamepad-2"},
    {DashboardSettingsCategory::Audio, "Áudio", "volume-2"},
    {DashboardSettingsCategory::Display, "Tela e resolução", "scan"},
    {DashboardSettingsCategory::Synchronization, "Sincronização", "refresh-cw"},
    {DashboardSettingsCategory::Diagnostics, "Diagnóstico e logs", "file-text"},
    {DashboardSettingsCategory::InputMapping, "Mapeamento de botões", "sliders-horizontal"}
}};

[[nodiscard]] constexpr DashboardAction action_for_page(DashboardPage page) noexcept {
    switch (page) {
    case DashboardPage::Home: return DashboardAction::None;
    case DashboardPage::Library: return DashboardAction::OpenLibrary;
    case DashboardPage::Content: return DashboardAction::OpenContent;
    case DashboardPage::Favorites: return DashboardAction::OpenFavorites;
    case DashboardPage::Recent: return DashboardAction::OpenRecent;
    case DashboardPage::SaveStates: return DashboardAction::OpenSaveStates;
    case DashboardPage::Settings:
    case DashboardPage::Controller:
    case DashboardPage::Video:
    case DashboardPage::Audio:
    case DashboardPage::Storage: return DashboardAction::OpenSettings;
    case DashboardPage::GameDetails: return DashboardAction::OpenGameDetails;
    case DashboardPage::About: return DashboardAction::None;
    }
    return DashboardAction::None;
}

[[nodiscard]] constexpr std::size_t move_dashboard_selection(
    std::size_t selected, std::size_t item_count, int horizontal,
    int vertical, std::size_t columns) noexcept {
    if (item_count == 0 || columns == 0) return 0;
    if (selected >= item_count) selected = item_count - 1;
    const std::size_t rows = (item_count + columns - 1) / columns;
    std::size_t row = selected / columns;
    std::size_t column = selected % columns;
    if (horizontal < 0 && column > 0) --column;
    else if (horizontal > 0 && column + 1 < columns &&
             row * columns + column + 1 < item_count) ++column;
    if (vertical < 0 && row > 0) --row;
    else if (vertical > 0 && row + 1 < rows) ++row;
    const std::size_t next = row * columns + column;
    return next < item_count ? next : item_count - 1;
}

[[nodiscard]] constexpr std::size_t move_dashboard_tab(
    std::size_t selected, std::size_t item_count, int direction) noexcept {
    if (item_count == 0) return 0;
    selected %= item_count;
    if (direction < 0) return selected == 0 ? item_count - 1 : selected - 1;
    if (direction > 0) return (selected + 1) % item_count;
    return selected;
}

} // namespace onix360::ui
