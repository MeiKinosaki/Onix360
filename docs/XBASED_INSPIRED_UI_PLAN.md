# Xbased-inspired Onix360 dashboard

## Goal
Build a console-like dashboard for Onix360, developed independently and in parallel with XEX/media loading. Xbased is the interaction and presentation reference, not a source-code dependency. The implementation remains original and Xbox 360-focused.

Reference project: https://github.com/crazyriddler/xbased

## Visual direction
- Full-screen, dark console dashboard with restrained green accent and high-contrast text.
- Large hero/featured-game area on Home.
- Cover-first game library with Large Covers, Compact Covers and List modes.
- Dedicated game detail page with Play, Favorite, Settings, Saves and Cover actions.
- Animated transitions and subtle navigation sounds, with reduced-motion and mute options.
- Controller-first focus navigation; keyboard and mouse remain fully supported.
- Button prompts reflect the active input device.
- Scalable layout for 16:9, ultrawide and high-DPI displays.

## Navigation map
Current first-pass navigation: Home, Games, Content, Save States, Favorites and Settings. Planned secondary pages: Recent, Controller, Video, Audio, Storage and About. The library should support search, sorting, format filters (XEX, ISO, GOD/SVOD and packages), background scanning and incremental display.

## Functional integration
The dashboard must call existing Onix360 services rather than duplicate them:
- GameLibrary and CoverLibrary for titles and artwork.
- FavoritesStore and GameProfileStore for per-title preferences.
- GameSession for launch, pause, stop and status.
- StateSlots for save/load state actions.
- SettingsStore and renderer factory for configuration.

An action is enabled only when its backend capability exists. Do not show a working save-state, renderer, compatibility or launch action merely because a button is drawn.

## Parallel work streams
1. Dashboard model and navigation contracts (this branch's first step).
2. Dashboard renderer and responsive layout, initially reusing the current Windows window host; keep rendering isolated from emulation.
3. Library cards, cover cache, favorites, recent games and game details.
4. Controller/keyboard/mouse focus handling and prompts.
5. Settings pages and capability-aware status labels.
6. In-game overlay and return-to-dashboard lifecycle.
7. Cross-platform frontend host after the existing core/platform abstractions permit it.

## Acceptance gates
- All dashboard navigation and focus movement have automated tests.
- Existing library, favorite, settings, game-session and save-state tests remain green.
- A Windows CI build compiles the actual GUI target.
- A manual run verifies keyboard, mouse and XInput navigation, scaling and launch flow.
- XEX support remains independently tracked: a dashboard card for a large XEX is not proof that the XEX loader can boot it.

## Status
- Architecture/model: initial code added, with unit tests registered in CTest.
- Visual dashboard: first Home-page hero panel is now drawn by the existing Windows GUI; it displays the first library entry, its cached cover when available, format, and library/device counts.
- Library page: cover tiles and selection highlighting remain available in the existing window host.
- This is an incremental visual implementation, not yet a full-screen console shell or a replacement renderer.
- Library UI now displays its active search text, format filter, sort order, favorite-only state, and keyboard shortcuts.
- Format filter cycles through All, XEX, ISO and XBE; XBE remains a detected legacy Xbox executable format and is not represented as an Xbox 360 game.
- Content discovery now scans the ROM root and all detected removable roots for GOD (`00007000`/`Data0000`), XBLA (`000D0000`), DLC, title updates and validated STFS packages; overlapping roots are deduplicated.
- The Content page is a discovery/listing view. Finding GOD/XBLA content does not mean every package/container is mounted or launchable; GOD/SVOD mounting and XBLA package execution retain separate capability gates.
- Remaining: dedicated game details, recent list, responsive scaling, complete controller focus model, capability-aware settings pages, and in-game overlay polish.
- Build/test status for the latest UI commit: pending; no GitHub Actions run has been reported for the commit yet.
- Manual Windows runtime screenshot: not yet captured.


## Full-screen dashboard update (2026-12-30)

- The Windows dashboard now opens with a larger 1360x820 client layout.
- F11 toggles a borderless full-screen mode on the active monitor and restores the previous window style and placement when pressed again.
- This is a window-host improvement, not yet a replacement for the current GDI dashboard renderer.
- Keyboard/controller navigation, library cards, favorites, content discovery, settings and save-state pages remain on the existing UI path.
- Build and manual visual verification are pending the Windows Actions run and a real Windows launch.
