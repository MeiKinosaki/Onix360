#pragma once
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <objidl.h>
#include <gdiplus.h>
#include <commdlg.h>
#include <dbt.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <string>
#include <sstream>
#include <iomanip>
#include <utility>
#include <vector>
#include "onix360/input/xinput_backend.hpp"
#include "onix360/storage/data_directories.hpp"
#include "onix360/storage/game_library.hpp"
#include "onix360/storage/removable_storage.hpp"
#include "onix360/storage/content_library.hpp"
#include "onix360/storage/content_loader.hpp"
#include "onix360/storage/stfs_package.hpp"
#include "onix360/state/state_slots.hpp"
#include "onix360/ui/slot_visual_state.hpp"
#include "onix360/ui/slot_navigation.hpp"
#include "onix360/ui/settings_store.hpp"
#include "onix360/ui/game_profile_store.hpp"
#include "onix360/ui/favorites_store.hpp"
#include "onix360/library/cover_library.hpp"
#include "onix360/ui/clock_display.hpp"
#include "onix360/ui/dashboard_model.hpp"
#include "onix360/version.hpp"
#include "onix360/xex/xex_image_loader.hpp"
#include "onix360/xex/xex_pe_mapper.hpp"
#include "onix360/disc/iso_image.hpp"
#include "onix360/machine/game_session.hpp"
#include "onix360/gpu/renderer_interface.hpp"
#include "onix360/gpu/renderer_d3d11.hpp"
#include "onix360/gpu/renderer_d3d12.hpp"

namespace onix360::ui {
class XBasedWindow {
public:
 int run(HINSTANCE instance, int show, std::filesystem::path rom_root = {}) {
  rom_root_ = std::move(rom_root);
  if (rom_root_.empty()) rom_root_ = storage::DataDirectories::default_root() / "roms";
  cover_library_ = covers::CoverLibrary(rom_root_.parent_path() / "covers");
  Gdiplus::GdiplusStartupInput gdiplus_input;
  const bool gdiplus_ready = Gdiplus::GdiplusStartup(&gdiplus_token_, &gdiplus_input, nullptr) == Gdiplus::Ok;
  load_settings();
  favorites_store_ = FavoritesStore(rom_root_.parent_path() / "configs" / "favorites.txt");
  (void)favorites_store_.load(favorites_);
  refresh_library();
  content_entries_ = storage::ContentLibrary::scan(content_root_.empty() ? rom_root_ : content_root_);
  state_slots_ = state::StateSlots(rom_root_.parent_path() / "saves" / "states");
  refresh_slots();

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = window_proc;
  wc.hInstance = instance;
  wc.lpszClassName = L"Onix360XBasedWindow";
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  constexpr WORD kOnix360ApplicationIcon = 101;
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(kOnix360ApplicationIcon));
  wc.hIconSm = wc.hIcon;
  wc.hbrBackground = nullptr;
  RegisterClassExW(&wc);
  instance_ = instance;
  std::wstring window_title = L"Onix360 ";
  window_title += version::display;
  window_title += L" | Xbox 360 Dashboard";
  HWND window = CreateWindowExW(0, wc.lpszClassName, window_title.c_str(),
      WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1180, 760,
      nullptr, build_menu_bar(), instance, this);
  if (!window) { if (gdiplus_ready) Gdiplus::GdiplusShutdown(gdiplus_token_); gdiplus_token_ = 0; return 1; }
  ShowWindow(window, show);
  UpdateWindow(window);
  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
   TranslateMessage(&msg);
   DispatchMessageW(&msg);
  }
  const int exit_code = static_cast<int>(msg.wParam);
  if (gdiplus_ready) { Gdiplus::GdiplusShutdown(gdiplus_token_); gdiplus_token_ = 0; }
  return exit_code;
 }

private:

 enum MenuCommand : UINT {
  CmdOpenIso = 41001, CmdOpenXex, CmdOpenContent, CmdOpenContentFolder, CmdRefresh, CmdExit,
  CmdBoot = 41010, CmdStop, CmdPause, CmdSaveState, CmdLoadState,
  CmdHome = 41019, CmdGameList = 41020, CmdContent, CmdStates, CmdFavorites, CmdSettings,
  CmdCompatibility = 41030, CmdPerformance, CmdGraphics, CmdEmulation,
  CmdController, CmdAudio, CmdLibraryPaths, CmdAdvanced, CmdAbout,
  CmdLibrarySort = 41040, CmdLibraryFormat, CmdFavoritesOnly, CmdImportCover, CmdToggleFavorite,
  CmdCompatSafe = 41100, CmdCompatDefault, CmdCompatExperimental, CmdCompatCustom,
  CmdPerfEco = 41110, CmdPerfBalanced, CmdPerfFast, CmdPerfUnlimited,
  CmdRendererAuto = 41120, CmdRendererD3D11, CmdRendererSoftware, CmdRendererD3D12,
  CmdCpuInterpreter = 41130, CmdCpuInstrumented, CmdCpuExperimental,
  CmdDeadzone0 = 41140, CmdDeadzone10, CmdDeadzone20, CmdDeadzone30, CmdDeadzone40,
  CmdAudioVeryLow = 41150, CmdAudioLow, CmdAudioNormal, CmdAudioHigh,
  CmdScale50 = 41160, CmdScale75, CmdScale100, CmdScale125, CmdScale150,
  CmdToggleVsync = 41170, CmdToggleLogging,
  CmdControllerNextAction = 41180, CmdControllerPreviousBinding, CmdControllerNextBinding,
  CmdToggleOsd = 41190, CmdOpenGodFolder = 41007,
  CmdClearSearch = 41191, CmdShowAllGames = 41192
 };

 static HMENU build_menu_bar() {
  HMENU bar = CreateMenu();
  HMENU file = CreatePopupMenu();
  AppendMenuW(file, MF_STRING, CmdOpenIso, L"Abrir imagem ISO...\tCtrl+O");
  AppendMenuW(file, MF_STRING, CmdOpenXex, L"Abrir executavel XEX...\tCtrl+Shift+O");
  AppendMenuW(file, MF_STRING, CmdOpenContent, L"Abrir pacote Content (CON / LIVE / PIRS)...");
  AppendMenuW(file, MF_STRING, CmdOpenContentFolder, L"Selecionar pasta Content instalada...");
  AppendMenuW(file, MF_STRING, CmdOpenGodFolder, L"Abrir pasta GOD extraida...");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, CmdRefresh, L"Atualizar lista de jogos\tF5");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, CmdExit, L"Sair\tAlt+F4");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"Arquivo");

  HMENU system = CreatePopupMenu();
  AppendMenuW(system, MF_STRING, CmdBoot, L"Iniciar jogo selecionado");
  AppendMenuW(system, MF_STRING, CmdStop, L"Encerrar emulacao\tF6");
  AppendMenuW(system, MF_STRING, CmdPause, L"Pausar / continuar");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(system), L"Sistema");

  HMENU emulation_menu = CreatePopupMenu();
  AppendMenuW(emulation_menu, MF_STRING, CmdBoot, L"Iniciar jogo selecionado\tEnter");
  AppendMenuW(emulation_menu, MF_STRING, CmdPause, L"Pausar / continuar");
  AppendMenuW(emulation_menu, MF_STRING, CmdStop, L"Encerrar emulacao\tF6");
  AppendMenuW(emulation_menu, MF_SEPARATOR, 0, nullptr);
  HMENU save_state = CreatePopupMenu();
  AppendMenuW(save_state, MF_STRING, CmdSaveState, L"Salvar estado no slot selecionado");
  AppendMenuW(save_state, MF_STRING, CmdLoadState, L"Carregar estado do slot selecionado");
  AppendMenuW(save_state, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(save_state, MF_STRING, CmdStates, L"Gerenciar estados deste jogo...");
  AppendMenuW(emulation_menu, MF_POPUP, reinterpret_cast<UINT_PTR>(save_state), L"Estados");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(emulation_menu), L"Emulação");

  HMENU settings = CreatePopupMenu();
  HMENU compatibility = CreatePopupMenu();
  AppendMenuW(compatibility, MF_STRING, CmdCompatSafe, L"Seguro");
  AppendMenuW(compatibility, MF_STRING, CmdCompatDefault, L"Padrao");
  AppendMenuW(compatibility, MF_STRING, CmdCompatExperimental, L"Experimental");
  AppendMenuW(compatibility, MF_STRING, CmdCompatCustom, L"Personalizado");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(compatibility), L"Perfil de compatibilidade");
  HMENU performance = CreatePopupMenu();
  AppendMenuW(performance, MF_STRING, CmdPerfEco, L"Economia");
  AppendMenuW(performance, MF_STRING, CmdPerfBalanced, L"Equilibrado");
  AppendMenuW(performance, MF_STRING, CmdPerfFast, L"Rapido");
  AppendMenuW(performance, MF_STRING, CmdPerfUnlimited, L"Sem limite");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(performance), L"Perfil de desempenho");
  HMENU graphics = CreatePopupMenu();
  HMENU renderers = CreatePopupMenu();
  AppendMenuW(renderers, MF_STRING, CmdRendererAuto, L"Automatico");
  AppendMenuW(renderers, MF_STRING, CmdRendererD3D11, L"Direct3D 11 (experimental; viewport DXGI nativo)");
  AppendMenuW(renderers, MF_STRING, CmdRendererSoftware, L"Software");
  AppendMenuW(renderers, MF_STRING, CmdRendererD3D12, L"Direct3D 12 (experimental; viewport DXGI nativo)");
  AppendMenuW(graphics, MF_POPUP, reinterpret_cast<UINT_PTR>(renderers), L"Renderer");
  AppendMenuW(graphics, MF_STRING, CmdScale50, L"Escala 50%");
  AppendMenuW(graphics, MF_STRING, CmdScale75, L"Escala 75%");
  AppendMenuW(graphics, MF_STRING, CmdScale100, L"Escala 100%");
  AppendMenuW(graphics, MF_STRING, CmdScale125, L"Escala 125%");
  AppendMenuW(graphics, MF_STRING, CmdScale150, L"Escala 150%");
  AppendMenuW(graphics, MF_STRING, CmdToggleVsync, L"Alternar VSync");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(graphics), L"Graficos e video");
  HMENU cpu = CreatePopupMenu();
  AppendMenuW(cpu, MF_STRING, CmdCpuInterpreter, L"Interpretador");
  AppendMenuW(cpu, MF_STRING, CmdCpuInstrumented, L"Instrumentado");
  AppendMenuW(cpu, MF_STRING, CmdCpuExperimental, L"Experimental");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(cpu), L"CPU");
  HMENU audio = CreatePopupMenu();
  AppendMenuW(audio, MF_STRING, CmdAudioVeryLow, L"Latencia muito baixa");
  AppendMenuW(audio, MF_STRING, CmdAudioLow, L"Latencia baixa");
  AppendMenuW(audio, MF_STRING, CmdAudioNormal, L"Latencia normal");
  AppendMenuW(audio, MF_STRING, CmdAudioHigh, L"Latencia alta");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(audio), L"Audio");
  HMENU controls = CreatePopupMenu();
  AppendMenuW(controls, MF_STRING, CmdDeadzone0, L"Zona morta 0%");
  AppendMenuW(controls, MF_STRING, CmdDeadzone10, L"Zona morta 10%");
  AppendMenuW(controls, MF_STRING, CmdDeadzone20, L"Zona morta 20%");
  AppendMenuW(controls, MF_STRING, CmdDeadzone30, L"Zona morta 30%");
  AppendMenuW(controls, MF_STRING, CmdDeadzone40, L"Zona morta 40%");
  AppendMenuW(controls, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(controls, MF_STRING, CmdControllerNextAction, L"Selecionar proxima acao");
  AppendMenuW(controls, MF_STRING, CmdControllerPreviousBinding, L"Mapeamento anterior");
  AppendMenuW(controls, MF_STRING, CmdControllerNextBinding, L"Proximo mapeamento");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(controls), L"Controles");
  HMENU advanced = CreatePopupMenu();
  AppendMenuW(advanced, MF_STRING, CmdToggleLogging, L"Alternar registro detalhado");
  AppendMenuW(advanced, MF_STRING, CmdAdvanced, L"Painel avancado (informativo)");
  AppendMenuW(advanced, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(advanced, MF_STRING, CmdToggleOsd, L"Mostrar / ocultar OSD durante o jogo");
  AppendMenuW(settings, MF_POPUP, reinterpret_cast<UINT_PTR>(advanced), L"Avancado");
  AppendMenuW(settings, MF_STRING, CmdLibraryPaths, L"Biblioteca e pastas...");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(settings), L"Configuracoes");

  HMENU view = CreatePopupMenu();
  AppendMenuW(view, MF_STRING, CmdHome, L"Pagina inicial");
  AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(view, MF_STRING, CmdGameList, L"Biblioteca de jogos");
  AppendMenuW(view, MF_STRING, CmdContent, L"Conteudo instalado");
  AppendMenuW(view, MF_STRING, CmdFavorites, L"Favoritos");
  AppendMenuW(view, MF_STRING, CmdSettings, L"Visao geral das configuracoes");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"Navegacao");

  HMENU library = CreatePopupMenu();
  AppendMenuW(library, MF_STRING, CmdLibrarySort, L"Alternar ordenacao A-Z / Z-A / formato");
  AppendMenuW(library, MF_STRING, CmdLibraryFormat, L"Alternar filtro XEX / ISO / todos");
  AppendMenuW(library, MF_STRING, CmdFavoritesOnly, L"Mostrar / ocultar somente favoritos");
  AppendMenuW(library, MF_STRING, CmdImportCover, L"Importar capa do jogo selecionado...");
  AppendMenuW(library, MF_STRING, CmdToggleFavorite, L"Adicionar / remover jogo selecionado dos favoritos");
  AppendMenuW(library, MF_STRING, CmdClearSearch, L"Limpar busca");
  AppendMenuW(library, MF_STRING, CmdShowAllGames, L"Mostrar todos os jogos");
  AppendMenuW(library, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(library, MF_STRING, CmdLibraryPaths, L"Selecionar pasta de jogos...");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(library), L"Biblioteca de jogos");

  HMENU tools = CreatePopupMenu();
  AppendMenuW(tools, MF_STRING, CmdRefresh, L"Atualizar biblioteca");
  AppendMenuW(tools, MF_STRING, CmdLibraryPaths, L"Gerenciar caminhos");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(tools), L"Ferramentas");

  HMENU help = CreatePopupMenu();
  AppendMenuW(help, MF_STRING, CmdAbout, L"Sobre o Onix360");
  AppendMenuW(help, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(help, MF_STRING, CmdOpenIso, L"Abrir ISO - Ctrl+O");
  AppendMenuW(help, MF_STRING, CmdOpenXex, L"Abrir XEX - Ctrl+Shift+O");
  AppendMenuW(help, MF_STRING, CmdRefresh, L"Atualizar biblioteca - F5");
  AppendMenuW(help, MF_STRING, CmdStop, L"Encerrar sessao - F6");
  AppendMenuW(help, MF_STRING, CmdSaveState, L"Salvar estado - F7");
  AppendMenuW(help, MF_STRING, CmdLoadState, L"Carregar estado - F8");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"Ajuda");
  return bar;
 }

 static HMENU find_command_menu(HMENU root, UINT command) {
  if (!root) return nullptr;
  const int count = GetMenuItemCount(root);
  for (int i = 0; i < count; ++i) {
   if (GetMenuItemID(root, i) == command) return root;
   HMENU child = GetSubMenu(root, i);
   if (child) {
    HMENU found = find_command_menu(child, command);
    if (found) return found;
   }
  }
  return nullptr;
 }
 void check_radio_command(HWND h, UINT first, UINT last, UINT selected) {
  HMENU owner = find_command_menu(GetMenu(h), first);
  if (owner) CheckMenuRadioItem(owner, first, last, selected, MF_BYCOMMAND);
 }
 void check_toggle_command(HWND h, UINT command, bool enabled) {
  HMENU owner = find_command_menu(GetMenu(h), command);
  if (owner) CheckMenuItem(owner, command, MF_BYCOMMAND | (enabled ? MF_CHECKED : MF_UNCHECKED));
 }
 void update_menu_checks(HWND h) {
  check_radio_command(h, CmdCompatSafe, CmdCompatCustom, CmdCompatSafe + static_cast<UINT>(compatibility_profile_));
  check_radio_command(h, CmdPerfEco, CmdPerfUnlimited, CmdPerfEco + static_cast<UINT>(performance_preset_));
  check_radio_command(h, CmdRendererAuto, CmdRendererD3D12, CmdRendererAuto + static_cast<UINT>(renderer_));
  check_radio_command(h, CmdCpuInterpreter, CmdCpuExperimental, CmdCpuInterpreter + static_cast<UINT>(cpu_mode_));
  check_radio_command(h, CmdDeadzone0, CmdDeadzone40, CmdDeadzone0 + static_cast<UINT>(controller_deadzone_));
  check_radio_command(h, CmdAudioVeryLow, CmdAudioHigh, CmdAudioVeryLow + static_cast<UINT>(audio_latency_));
  check_radio_command(h, CmdScale50, CmdScale150, CmdScale50 + static_cast<UINT>(resolution_scale_));
  check_toggle_command(h, CmdToggleVsync, vsync_ != 0);
  check_toggle_command(h, CmdToggleLogging, logging_enabled_);
  check_toggle_command(h, CmdToggleOsd, osd_enabled_);
  check_toggle_command(h, CmdFavoritesOnly, favorites_only_);
 }

 void handle_menu_command(HWND h, UINT command) {
  switch (command) {
   case CmdOpenIso: open_iso_dialog(h); break;
   case CmdOpenXex: open_xex_dialog(h); break;
   case CmdOpenContent: open_content_dialog(h); break;
   case CmdOpenContentFolder: open_content_folder_dialog(h); break;
   case CmdOpenGodFolder: open_god_folder_dialog(h); break;
   case CmdRefresh: refresh_library(); library_page_ = 0; break;
   case CmdExit: DestroyWindow(h); return;
   case CmdBoot:
    if (selected_game_path_.empty()) {
     xex_message_ = L"Selecione primeiro um jogo na biblioteca.";
    } else {
     auto extension = selected_game_path_.extension().wstring();
     std::transform(extension.begin(), extension.end(), extension.begin(),
         [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
     if (extension == L".xex") {
      const auto result = game_session_.start_xex(selected_game_path_);
      if (result) { active_game_path_ = selected_game_path_; apply_active_game_profile(); select_game_state_directory(active_game_path_); }
      xex_message_ = result ? L"Sessao Xenon iniciada pelo XEX." : L"Falha ao iniciar o XEX selecionado.";
     } else if (extension == L".iso") {
      const auto result = game_session_.start_iso(selected_game_path_);
      if (result) { active_game_path_ = selected_game_path_; apply_active_game_profile(); select_game_state_directory(active_game_path_); }
      xex_message_ = result ? L"Sessao Xenon iniciada pela ISO." :
        L"Falha ao iniciar ISO: default.xex ausente, invalido ou formato nao suportado.";
     } else {
      // Route installed packages, XBLA/STFS, GOD folders and extensionless
      // STFS containers through GameSession's signature-based content loader.
      // This keeps the frontend from rejecting formats the backend can boot.
      const auto result = game_session_.start_content(selected_game_path_);
      if (result) {
       active_game_path_ = selected_game_path_;
       apply_active_game_profile();
       select_game_state_directory(active_game_path_);
       xex_message_ = L"Sessao Xenon iniciada pelo pacote selecionado.";
      } else {
       std::wostringstream diagnostic;
       diagnostic << L"Falha ao iniciar pacote (etapa "
                  << static_cast<unsigned>(result.failure_stage)
                  << L", erro XEX "
                  << static_cast<unsigned>(result.load_error)
                  << L", erro Content "
                  << static_cast<unsigned>(result.package_error) << L").";
       xex_message_ = diagnostic.str();
      }
     }
    }
    break;
   case CmdStop: stop_emulation(); break;
   case CmdPause:
    if (game_session_.status() == machine::GameSession::Status::Running) {
     if (game_session_.is_paused()) { game_session_.resume(); xex_message_ = L"Emulacao retomada."; }
     else { game_session_.pause(); xex_message_ = L"Emulacao pausada."; }
    } else xex_message_ = L"Nenhuma sessao ativa para pausar.";
    break;
   case CmdSaveState:
    state_manager_open_ = true; selected_nav_ = 3;
    if (selected_slot_ < 0) selected_slot_ = 0;
    save_selected_state(); refresh_slots(); break;
   case CmdLoadState:
    state_manager_open_ = true; selected_nav_ = 3;
    if (selected_slot_ < 0) selected_slot_ = 0;
    load_selected_state(); refresh_slots(); break;
   case CmdHome: selected_nav_ = 0; state_manager_open_ = false; break;
   case CmdGameList: selected_nav_ = 1; state_manager_open_ = false; break;
   case CmdContent: selected_nav_ = 2; state_manager_open_ = false; break;
   case CmdStates: selected_nav_ = 3; state_manager_open_ = true; refresh_slots(); break;
   case CmdFavorites: selected_nav_ = 4; state_manager_open_ = false; break;
   case CmdSettings: selected_nav_ = 5; state_manager_open_ = false; break;
   case CmdCompatibility: case CmdPerformance: case CmdGraphics:
   case CmdEmulation: case CmdController: case CmdAudio: selected_nav_ = 0; break;
   case CmdLibraryPaths: open_library_path_dialog(h); break;
   case CmdAdvanced: selected_nav_ = 0; break;
   case CmdCompatSafe: compatibility_profile_ = 0; save_settings(); break;
   case CmdCompatDefault: compatibility_profile_ = 1; save_settings(); break;
   case CmdCompatExperimental: compatibility_profile_ = 2; save_settings(); break;
   case CmdCompatCustom: compatibility_profile_ = 3; save_settings(); break;
   case CmdPerfEco: performance_preset_ = 0; save_settings(); break;
   case CmdPerfBalanced: performance_preset_ = 1; save_settings(); break;
   case CmdPerfFast: performance_preset_ = 2; save_settings(); break;
   case CmdPerfUnlimited: performance_preset_ = 3; save_settings(); break;
   case CmdRendererAuto: renderer_ = 0; release_d3d11_viewport(); release_d3d12_viewport(); save_settings(); break;
   case CmdRendererD3D11: renderer_ = 1; release_d3d12_viewport(); save_settings(); break;
   case CmdRendererSoftware: renderer_ = 2; release_d3d11_viewport(); release_d3d12_viewport(); save_settings(); break;
   case CmdRendererD3D12: renderer_ = 3; release_d3d11_viewport(); save_settings(); break;
   case CmdCpuInterpreter: cpu_mode_ = 0; save_settings(); break;
   case CmdCpuInstrumented: cpu_mode_ = 1; save_settings(); break;
   case CmdCpuExperimental: cpu_mode_ = 2; save_settings(); break;
   case CmdDeadzone0: controller_deadzone_ = 0; save_settings(); break;
   case CmdDeadzone10: controller_deadzone_ = 1; save_settings(); break;
   case CmdDeadzone20: controller_deadzone_ = 2; save_settings(); break;
   case CmdDeadzone30: controller_deadzone_ = 3; save_settings(); break;
   case CmdDeadzone40: controller_deadzone_ = 4; save_settings(); break;
   case CmdAudioVeryLow: audio_latency_ = 0; save_settings(); break;
   case CmdAudioLow: audio_latency_ = 1; save_settings(); break;
   case CmdAudioNormal: audio_latency_ = 2; save_settings(); break;
   case CmdAudioHigh: audio_latency_ = 3; save_settings(); break;
   case CmdScale50: resolution_scale_ = 0; save_settings(); break;
   case CmdScale75: resolution_scale_ = 1; save_settings(); break;
   case CmdScale100: resolution_scale_ = 2; save_settings(); break;
   case CmdScale125: resolution_scale_ = 3; save_settings(); break;
   case CmdScale150: resolution_scale_ = 4; save_settings(); break;
   case CmdToggleVsync: vsync_ = !vsync_; save_settings(); break;
   case CmdToggleLogging: logging_enabled_ = !logging_enabled_; save_settings(); break;
   case CmdToggleOsd: osd_enabled_ = !osd_enabled_; save_settings(); InvalidateRect(h, nullptr, FALSE); break;
   case CmdControllerNextAction:
    selected_controller_action_ = (selected_controller_action_ + 1) % static_cast<int>(input::ControllerMapping::action_count);
    break;
   case CmdControllerPreviousBinding: cycle_controller_binding(-1); save_settings(); break;
   case CmdControllerNextBinding: cycle_controller_binding(1); save_settings(); break;
   case CmdClearSearch: library_filter_.clear(); library_page_ = 0; selected_nav_ = 1; xex_message_ = L"Busca da biblioteca limpa."; break;
   case CmdShowAllGames: library_filter_.clear(); library_format_filter_ = 0; favorites_only_ = false; library_page_ = 0; selected_nav_ = 1; xex_message_ = L"Todos os jogos da biblioteca estao visiveis."; break;
   case CmdLibrarySort: library_sort_ = (library_sort_ + 1) % 3; library_page_ = 0; selected_nav_ = 1; break;
   case CmdLibraryFormat: library_format_filter_ = (library_format_filter_ + 1) % 4; library_page_ = 0; selected_nav_ = 1; break;
   case CmdFavoritesOnly: favorites_only_ = !favorites_only_; library_page_ = 0; selected_nav_ = 1; break;
   case CmdImportCover: selected_nav_ = 1; import_selected_cover(h); break;
   case CmdToggleFavorite:
    selected_nav_ = 1;
    if (!selected_game_path_.empty()) {
     (void)FavoritesStore::toggle(favorites_, selected_game_path_);
     (void)favorites_store_.save(favorites_);
     xex_message_ = L"Lista de favoritos atualizada.";
    } else xex_message_ = L"Selecione um jogo antes de alterar os favoritos.";
    break;
   case CmdAbout:
    MessageBoxW(h, L"Onix360 - Emulador Xbox 360 para Windows\nInterface desktop inspirada no PCSX2.\nA compatibilidade de jogos ainda esta em desenvolvimento.", L"Sobre o Onix360", MB_OK | MB_ICONINFORMATION);
    break;
   default: return;
  }
  InvalidateRect(h, nullptr, TRUE);
 }

 static constexpr UINT_PTR kClockTimerId = 0x3601;
 static constexpr UINT_PTR kControllerTimerId = 0x3602;
 static constexpr UINT_PTR kGameTimerId = 0x3603;
 static constexpr int kNavCount = 7;
 static constexpr int kSettingsPageCount = 10;
 static LRESULT CALLBACK window_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  XBasedWindow* self = reinterpret_cast<XBasedWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (m == WM_NCCREATE) {
   auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
   self = static_cast<XBasedWindow*>(cs->lpCreateParams);
   SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(h, m, w, l);
  switch (m) {
   case WM_CREATE:
    self->update_clock();
    SetTimer(h, kClockTimerId, 1000, nullptr);
    SetTimer(h, kControllerTimerId, 50, nullptr);
    SetTimer(h, kGameTimerId, 10, nullptr);
    return 0;
   case WM_DEVICECHANGE:
    if (w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) {
     self->refresh_library();
     InvalidateRect(h, nullptr, FALSE);
    }
    return 0;
   case WM_TIMER:
    if (w == kControllerTimerId) { self->poll_controller(h); return 0; }
    if (w == kGameTimerId) { self->game_session_.core().set_keyboard_mouse_window(h); self->game_session_.core().controller_mapping = self->controller_mapping_; self->run_game_frame(h); return 0; }
    if (w == kClockTimerId) {
     self->update_clock();
     InvalidateRect(h, nullptr, FALSE);
     return 0;
    }
    break;
   case WM_INITMENUPOPUP:
    self->update_menu_checks(h);
    return 0;
   case WM_COMMAND: self->handle_menu_command(h, LOWORD(w)); return 0;
   case WM_MOUSEWHEEL:
    if (self->selected_nav_ == 1) {
     self->change_library_page(GET_WHEEL_DELTA_WPARAM(w) < 0 ? 1 : -1);
     InvalidateRect(h, nullptr, FALSE); return 0;
    }
    break;
   case WM_SIZE:
    InvalidateRect(h, nullptr, FALSE);
    return 0;
   case WM_PAINT: self->paint(h); return 0;
   case WM_ERASEBKGND: return 1;
   case WM_DESTROY:
    // Release both native viewport backends before the parent HWND is destroyed.
    // Their DXGI swap chains are bound to child HWNDs owned by this window.
    self->release_d3d11_viewport();
    self->release_d3d12_viewport(true);
    KillTimer(h, kClockTimerId);
    KillTimer(h, kControllerTimerId);
    KillTimer(h, kGameTimerId);
    self->game_session_.stop();
    PostQuitMessage(0);
    return 0;
   case WM_CHAR:
    if (self->selected_nav_ == 1 && !self->session_menu_open_) {
     if (w == 8) { if (!self->library_filter_.empty()) self->library_filter_.pop_back(); self->library_page_ = 0; }
     else if (w >= 32 && w < 127 && self->library_filter_.size() < 64) { self->library_filter_.push_back(static_cast<char>(w)); self->library_page_ = 0; }
     InvalidateRect(h, nullptr, FALSE); return 0;
    }
    break;
   case WM_KEYDOWN:
    if (w == VK_TAB && !self->session_menu_open_) {
     const int delta = (GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
     self->selected_nav_ = (self->selected_nav_ + delta + 6) % 6;
     self->state_manager_open_ = (self->selected_nav_ == 3);
     if (self->state_manager_open_) self->refresh_slots();
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (!self->session_menu_open_ &&
             (GetKeyState(VK_CONTROL) & 0x8000) &&
             (w == VK_LEFT || w == VK_RIGHT)) {
     // Ctrl+Left/Right switches XBased tabs without stealing arrows from
     // library grids, save slots or settings controls.
     const int delta = w == VK_RIGHT ? 1 : -1;
     self->selected_nav_ = (self->selected_nav_ + delta + 6) % 6;
     self->state_manager_open_ = (self->selected_nav_ == 3);
     if (self->state_manager_open_) self->refresh_slots();
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (!self->session_menu_open_ && w == VK_F7) { self->save_selected_state(); InvalidateRect(h, nullptr, FALSE); }
    else if (!self->session_menu_open_ && w == VK_F8) { self->load_selected_state(); InvalidateRect(h, nullptr, FALSE); }
    else if (!self->session_menu_open_ && self->selected_nav_ == 1 &&
             (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN)) {
    self->move_library_selection(w == VK_LEFT ? -1 : (w == VK_RIGHT ? 1 : 0),
                                 w == VK_UP ? -1 : (w == VK_DOWN ? 1 : 0));
    InvalidateRect(h, nullptr, FALSE);
   }
   else if (!self->session_menu_open_ && self->selected_nav_ == 3 && self->state_manager_open_ &&
             (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN)) {
     const auto direction = w == VK_LEFT ? SlotMove::Left :
         w == VK_RIGHT ? SlotMove::Right :
         w == VK_UP ? SlotMove::Up : SlotMove::Down;
     self->selected_slot_ = move_slot(self->selected_slot_, direction);
     self->inspect_slot(static_cast<unsigned>(self->selected_slot_));
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (!self->session_menu_open_ && self->selected_nav_ == 3 && self->state_manager_open_ && (w == 'R' || w == 'r')) {
     self->recover_selected_state();
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (!self->session_menu_open_ && self->selected_nav_ == 3 && self->state_manager_open_ && w == VK_RETURN) {
     if (self->selected_slot_ < 0) self->selected_slot_ = 0;
     self->inspect_slot(static_cast<unsigned>(self->selected_slot_));
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (w == VK_ESCAPE) {
     self->set_session_menu_open(!self->session_menu_open_);
     InvalidateRect(h, nullptr, FALSE);
    } else if (self->session_menu_open_ && (w == VK_UP || w == VK_DOWN)) {
     self->session_menu_index_ = (self->session_menu_index_ + (w == VK_DOWN ? 1 : 10)) % 11;
     InvalidateRect(h, nullptr, FALSE);
    } else if (self->session_menu_open_ && w == VK_RETURN) {
     self->activate_session_menu(h);
    }
    else if ((GetKeyState(VK_CONTROL) & 0x8000) && (w == 'I' || w == 'i') && self->selected_nav_ == 1) {
     self->import_selected_cover(h); InvalidateRect(h, nullptr, FALSE);
    }
    else if ((GetKeyState(VK_CONTROL) & 0x8000) && w == 'O') {
     if (GetKeyState(VK_SHIFT) & 0x8000) self->open_xex_dialog(h);
     else self->open_iso_dialog(h);
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (w == VK_F6) { self->stop_emulation(); InvalidateRect(h, nullptr, FALSE); }
    else if (w == VK_RETURN && self->selected_nav_ == 1) {
     self->handle_menu_command(h, CmdBoot);
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (w == VK_RETURN && self->selected_nav_ == 6) DestroyWindow(h);
    else if (w == 'F' && !self->selected_game_path_.empty()) {
     (void)FavoritesStore::toggle(self->favorites_, self->selected_game_path_);
     (void)self->favorites_store_.save(self->favorites_);
     self->xex_message_ = L"Lista de favoritos atualizada.";
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (w == VK_F2 && self->selected_nav_ == 1) { self->library_sort_ = (self->library_sort_ + 1) % 3; InvalidateRect(h, nullptr, FALSE); }
    else if (w == VK_F3 && self->selected_nav_ == 1) { self->library_format_filter_ = (self->library_format_filter_ + 1) % 4; InvalidateRect(h, nullptr, FALSE); }
    else if (w == VK_F4 && self->selected_nav_ == 1) { self->favorites_only_ = !self->favorites_only_; InvalidateRect(h, nullptr, FALSE); }
    else if (w == VK_PRIOR && self->selected_nav_ == 1) {
     self->change_library_page(-1); InvalidateRect(h, nullptr, FALSE);
    } else if (w == VK_NEXT && self->selected_nav_ == 1) {
     self->change_library_page(1); InvalidateRect(h, nullptr, FALSE);
    } else if (w == VK_F5) {
     self->refresh_library(); self->library_page_ = 0;
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (!self->session_menu_open_ && self->selected_nav_ == 5 && (w == VK_LEFT || w == VK_RIGHT)) {
     self->selected_settings_page_ = (self->selected_settings_page_ +
         (w == VK_RIGHT ? 1 : kSettingsPageCount - 1)) % kSettingsPageCount;
     InvalidateRect(h, nullptr, FALSE);
    } else if (!self->session_menu_open_ && self->selected_nav_ == 5 && self->selected_settings_page_ == 9 &&
               (w == VK_UP || w == VK_DOWN)) {
     self->selected_controller_action_ = (self->selected_controller_action_ +
         (w == VK_DOWN ? 1 : static_cast<int>(input::ControllerMapping::action_count) - 1)) %
         static_cast<int>(input::ControllerMapping::action_count);
     InvalidateRect(h, nullptr, FALSE);
    } else if (!self->session_menu_open_ && self->selected_nav_ == 5 && (w == VK_ADD || w == VK_OEM_PLUS || w == VK_SUBTRACT || w == VK_OEM_MINUS || w == VK_SPACE)) {
     self->adjust_setting(w == VK_SUBTRACT || w == VK_OEM_MINUS ? -1 : 1);
     self->save_settings();
     InvalidateRect(h, nullptr, FALSE);
    } else if (w == VK_DELETE && self->selected_nav_ == 3 && self->state_manager_open_) {
     self->delete_selected_state(h);
     InvalidateRect(h, nullptr, FALSE);
    }
    return 0;
   case WM_LBUTTONDOWN: {
    const int x = static_cast<short>(LOWORD(l)) + 210;
    const int y = static_cast<short>(HIWORD(l));
    if (y >= 108 && y < 148 && x >= 250 && x < 250 + 6 * 128) {
     const int index = (x - 250) / 128;
     if (index >= 0 && index < 6) {
      self->selected_nav_ = index;
      self->state_manager_open_ = (index == 3);
      if (index == 3) self->refresh_slots();
      InvalidateRect(h, nullptr, FALSE);
     }
    }
    else if (self->selected_nav_ == 0 && !self->games_.empty() &&
             y >= 225 && y < 510 && x >= 270 && x < 1030) {
     // The XBased-style featured tile is a real shortcut into the library.
     // Select the same featured entry shown on the home screen so ENTER can
     // launch it from the library without requiring a second manual search.
     self->selected_game_path_ = self->games_.front().path;
     self->select_game_state_directory(self->selected_game_path_);
     self->library_page_ = 0;
     self->selected_nav_ = 1;
     const auto& featured = self->games_.front();
     if (featured.format == "XEX")
      self->xex_message_ = xex_diagnostic_message(featured.path);
     else
      self->xex_message_ = L"Jogo em destaque selecionado; pressione ENTER na biblioteca para iniciar.";
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (false && self->selected_nav_ == 0 && y >= 270 && y < 540 && x >= 245 && x < 925) {
     const int col = (x - 245) / 220;
     const int row = (y - 270) / 95;
     const int tile = row * 3 + col;
     static constexpr int destinations[] = {1, 2, 3, 4, 5, 5, 5, 5, 5};
     if (tile >= 0 && tile < 9) {
      self->selected_nav_ = destinations[tile];
      self->state_manager_open_ = (self->selected_nav_ == 3);
      if (self->state_manager_open_) self->refresh_slots();
      if (tile == 4) self->selected_settings_page_ = 0;
      else if (tile == 5) self->selected_settings_page_ = 1;
      else if (tile == 6) self->selected_settings_page_ = 2;
      else if (tile == 7) self->selected_settings_page_ = 4;
      else if (tile == 8) self->selected_settings_page_ = 5;
     }
     InvalidateRect(h, nullptr, FALSE);
    }
    else if (false && x < 210 && y >= 105 && y < 105 + kNavCount * 48) {
     const int index = (y - 105) / 48;
     if (index >= 0 && index < kNavCount) {
      self->selected_nav_ = index;
      self->state_manager_open_ = (index == 3);
      if (index == 3) self->refresh_slots();
      InvalidateRect(h, nullptr, FALSE);
     }
    } else if (self->selected_nav_ == 1) {
     if (x >= 250 && y >= 300) {
      const int col = (x - 250) / 158;
      const int row = (y - 300) / 180;
      const int card_x = 250 + col * 158;
      const int card_y = 300 + row * 180;
      const auto visible_games = self->visible_games();
      const std::size_t index = self->library_page_ * 8U + static_cast<std::size_t>(row * 4 + col);
      if (col >= 0 && col < 4 && row >= 0 && row < 2 &&
          x < card_x + 146 && y < card_y + 170 && index < visible_games.size()) {
       const auto& game = visible_games[index];
       self->selected_game_path_ = game.path;
       self->select_game_state_directory(game.path);
       if (game.format == "XEX") self->xex_message_ = xex_diagnostic_message(game.path);
       else self->xex_message_ = L"ISO selecionada; use Sistema > Iniciar jogo selecionado.";
       InvalidateRect(h, nullptr, FALSE);
      }
     }
    } else if (self->selected_nav_ == 2) {
     if (y >= 280 && y < 280 + 7 * 34) {
      const std::size_t index = static_cast<std::size_t>((y - 280) / 34);
      if (index < self->content_entries_.size()) {
       const auto& entry = self->content_entries_[index];
       self->selected_game_path_ = entry.path;
       self->select_game_state_directory(entry.path);
       if (entry.kind == storage::ContentKind::StfsPackage ||
           (entry.kind == storage::ContentKind::XboxLiveArcade && entry.stfs_header_valid)) {
        self->launch_content_package(entry.path);
       } else {
        self->xex_message_ = L"Item " + std::wstring(entry.format.begin(), entry.format.end()) +
          L" selecionado. Montagem/execucao deste formato ainda nao implementada.";
       }
       InvalidateRect(h, nullptr, FALSE);
      }
     }
    } else if (self->selected_nav_ == 4) {
     if (y >= 230 && y < 266) {
      if (x >= 800 && x < 930 && self->selected_favorite_ >= 0 &&
          static_cast<std::size_t>(self->selected_favorite_) < self->favorites_.size()) {
       const auto path = self->favorites_[static_cast<std::size_t>(self->selected_favorite_)];
       (void)FavoritesStore::toggle(self->favorites_, path);
       (void)self->favorites_store_.save(self->favorites_);
       self->selected_favorite_ = -1;
       self->xex_message_ = L"Favorito removido da lista.";
      } else if (x >= 945 && x < 1055) self->selected_nav_ = 1;
     } else if (x >= 250 && x < 1055 && y >= 280) {
      const int index = (y - 280) / 38;
      if (index >= 0 && index < 10 && static_cast<std::size_t>(index) < self->favorites_.size()) {
       self->selected_favorite_ = index;
       self->selected_game_path_ = self->favorites_[static_cast<std::size_t>(index)];
       self->select_game_state_directory(self->selected_game_path_);
      }
     }
     InvalidateRect(h, nullptr, FALSE);
    } else if (self->selected_nav_ == 3 && self->state_manager_open_) {
     for (int i = 0; i < 10; ++i) {
      const int col = i % 4, row = i / 4;
      const int sx = 250 + col * 170, sy = 300 + row * 105;
      if (x >= sx && x < sx + 150 && y >= sy && y < sy + 78) {
       self->selected_slot_ = i;
       self->inspect_slot(static_cast<unsigned>(i));
       InvalidateRect(h, nullptr, FALSE);
       break;
      }
     }
    }
    return 0;
   }
  }
  return DefWindowProcW(h, m, w, l);
 }

 void poll_controller(HWND h) {
  input::XInputBackend::ActionStates current{};
  input::ControllerState raw{};
  if (!controller_backend_.poll_mapped(controller_mapping_, current, &raw, 0)) {
   previous_controller_actions_.fill(false);
   previous_analog_left_ = previous_analog_right_ = false;
   previous_analog_up_ = previous_analog_down_ = false;
   return;
  }
  const auto pressed = [&](input::GameAction action) {
   const auto index = static_cast<std::size_t>(action);
   return current[index] && !previous_controller_actions_[index];
  };
  const int analog_x = input::ControllerState::navigation_direction(
      raw.left_x, controller_deadzone_);
  const int analog_y = input::ControllerState::navigation_direction(
      raw.left_y, controller_deadzone_);
  const bool analog_left = analog_x < 0;
  const bool analog_right = analog_x > 0;
  const bool analog_up = analog_y > 0;
  const bool analog_down = analog_y < 0;
  const bool move_left = pressed(input::GameAction::MoveLeft) ||
                         (analog_left && !previous_analog_left_);
  const bool move_right = pressed(input::GameAction::MoveRight) ||
                          (analog_right && !previous_analog_right_);
  const bool move_up = pressed(input::GameAction::MoveUp) ||
                       (analog_up && !previous_analog_up_);
  const bool move_down = pressed(input::GameAction::MoveDown) ||
                         (analog_down && !previous_analog_down_);
  if (pressed(input::GameAction::Cancel) && session_menu_open_)
   set_session_menu_open(false);
  if (pressed(input::GameAction::Menu) || pressed(input::GameAction::Pause)) {
   set_session_menu_open(!session_menu_open_);
   InvalidateRect(h, nullptr, FALSE);
  }
  if (move_up) {
   if (session_menu_open_) session_menu_index_ = (session_menu_index_ + 10) % 11;
   else if (selected_nav_ == 1) move_library_selection(0, -1);
   else if (selected_nav_ == 5 && selected_settings_page_ == 9)
    selected_controller_action_ = (selected_controller_action_ +
        static_cast<int>(input::ControllerMapping::action_count) - 1) %
        static_cast<int>(input::ControllerMapping::action_count);
   else { /* Page navigation is handled by the top menu bar. */ }
   InvalidateRect(h, nullptr, FALSE);
  }
  if (move_down) {
   if (session_menu_open_) session_menu_index_ = (session_menu_index_ + 1) % 11;
   else if (selected_nav_ == 1) move_library_selection(0, 1);
   else if (selected_nav_ == 5 && selected_settings_page_ == 9)
    selected_controller_action_ = (selected_controller_action_ + 1) %
        static_cast<int>(input::ControllerMapping::action_count);
   else { /* Page navigation is handled by the top menu bar. */ }
   InvalidateRect(h, nullptr, FALSE);
  }
  if (!session_menu_open_ && selected_nav_ == 1 &&
      (move_left || move_right)) {
   move_library_selection(move_left ? -1 : 1, 0);
   InvalidateRect(h, nullptr, FALSE);
  } else if (!session_menu_open_ && selected_nav_ == 5 &&
      (move_left || move_right)) {
   const int delta = move_right ? 1 : kSettingsPageCount - 1;
   selected_settings_page_ = (selected_settings_page_ + delta) % kSettingsPageCount;
   InvalidateRect(h, nullptr, FALSE);
  } else if (!session_menu_open_ && selected_nav_ != 5 &&
             (move_left || move_right)) {
   selected_nav_ = (selected_nav_ + (move_right ? 1 : 5)) % 6;
   state_manager_open_ = (selected_nav_ == 3);
   if (state_manager_open_) refresh_slots();
   InvalidateRect(h, nullptr, FALSE);
  }
  if (pressed(input::GameAction::Confirm)) {
   if (session_menu_open_) activate_session_menu(h);
   else if (selected_nav_ == 6) DestroyWindow(h);
   else if (selected_nav_ == 1) handle_menu_command(h, CmdBoot);
   InvalidateRect(h, nullptr, FALSE);
  }
  previous_controller_actions_ = current;
  previous_analog_left_ = analog_left;
  previous_analog_right_ = analog_right;
  previous_analog_up_ = analog_up;
  previous_analog_down_ = analog_down;
 }

 void set_session_menu_open(bool open) {
  if (open == session_menu_open_) return;
  if (open) {
   session_menu_open_ = true;
   session_menu_index_ = 0;
   session_menu_paused_game_ = false;
   if (game_session_.status() == machine::GameSession::Status::Running &&
       !game_session_.is_paused()) {
    game_session_.pause();
    session_menu_paused_game_ = true;
   }
  } else {
   session_menu_open_ = false;
   if (session_menu_paused_game_ &&
       game_session_.status() == machine::GameSession::Status::Running &&
       game_session_.is_paused())
    game_session_.resume();
   session_menu_paused_game_ = false;
  }
 }

 void activate_session_menu(HWND h) {
  switch (session_menu_index_) {
   case 0:
    set_session_menu_open(false);
    break;
   case 1:
    selected_nav_ = 3;
    if (selected_slot_ < 0) selected_slot_ = 0;
    refresh_slots();
    save_selected_state();
    set_session_menu_open(false);
    break;
   case 2:
    selected_nav_ = 3;
    if (selected_slot_ < 0) selected_slot_ = 0;
    refresh_slots();
    load_selected_state();
    set_session_menu_open(false);
    break;
   case 3: selected_settings_page_ = 4; selected_nav_ = 5; set_session_menu_open(false); break;
   case 4: selected_settings_page_ = 2; selected_nav_ = 5; set_session_menu_open(false); break;
   case 5: selected_settings_page_ = 1; selected_nav_ = 5; set_session_menu_open(false); break;
   case 6: selected_settings_page_ = 0; selected_nav_ = 5; set_session_menu_open(false); break;
   case 7: selected_settings_page_ = 5; selected_nav_ = 5; set_session_menu_open(false); break;
   case 8: selected_settings_page_ = 3; selected_nav_ = 5; set_session_menu_open(false); break;
   case 9:
    stop_emulation();
    set_session_menu_open(false);
    break;
   case 10:
    DestroyWindow(h);
    return;
  }
  InvalidateRect(h, nullptr, FALSE);
 }

 void open_library_path_dialog(HWND owner) {
  BROWSEINFOW browse{};
  browse.hwndOwner = owner;
  browse.lpszTitle = L"Selecione a pasta que contem seus jogos ISO/XEX";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
  PIDLIST_ABSOLUTE selected = SHBrowseForFolderW(&browse);
  if (!selected) return;
  std::array<wchar_t, 32768> folder{};
  const bool resolved = SHGetPathFromIDListW(selected, folder.data()) != FALSE;
  CoTaskMemFree(selected);
  if (!resolved) {
   xex_message_ = L"Nao foi possivel obter o caminho da biblioteca.";
   return;
  }
  const std::filesystem::path next_root(folder.data());
  std::error_code ec;
  if (!std::filesystem::is_directory(next_root, ec) || ec) {
   xex_message_ = L"A pasta selecionada nao existe ou nao pode ser acessada.";
   return;
  }
  rom_root_ = next_root;
  cover_library_ = covers::CoverLibrary(rom_root_.parent_path() / "covers");
  favorites_store_ = FavoritesStore(rom_root_.parent_path() / "configs" / "favorites.txt");
  favorites_.clear();
  (void)favorites_store_.load(favorites_);
  selected_game_path_.clear();
  selected_slot_ = -1;
  slot_message_.clear();
  state_slots_ = state::StateSlots(rom_root_.parent_path() / "saves" / "states");
  refresh_slots();
  settings_path_ = rom_root_.parent_path() / "configs" / "settings.ini";
  game_profiles_store_ = GameProfileStore(rom_root_.parent_path() / "configs" / "game_profiles.ini");
  game_profiles_.clear();
  (void)game_profiles_store_.load(game_profiles_);
  save_settings();
  refresh_library();
  selected_nav_ = 1;
  xex_message_ = L"Biblioteca alterada para: " + rom_root_.wstring();
 }

 void open_iso_dialog(HWND owner) {
  std::array<wchar_t, 32768> filename{};
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = owner;
  dialog.lpstrFilter = L"Imagens de disco Xbox 360 (*.iso)\0*.iso\0Todos os arquivos (*.*)\0*.*\0";
  dialog.lpstrFile = filename.data();
  dialog.nMaxFile = static_cast<DWORD>(filename.size());
  dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
  dialog.lpstrTitle = L"Abrir imagem ISO - Onix360";
  if (!GetOpenFileNameW(&dialog)) return;
  const std::filesystem::path selected(filename.data());
  selected_game_path_ = selected;
  select_game_state_directory(selected);
  selected_nav_ = 1;
  disc::IsoImage image;
  if (image.open(selected.string())) {
   disc::XdvdfsFileEntry boot{};
   bool found = image.find_root_file("default.xex", boot);
   if (!found) found = image.find_file("default.xex", boot);
   if (!found) found = image.find_file("Content/default.xex", boot);
   if (!found || boot.is_directory || boot.size == 0 ||
       boot.size > xex::XexImageLoader::kMaximumImageSize) {
    xex_message_ = L"ISO XDVDFS montada, mas default.xex nao foi localizado na raiz nem em Content.";
   } else {
    std::vector<std::uint8_t> bytes(boot.size);
    if (!image.read_file_range(boot, 0, bytes.data(), bytes.size())) {
     xex_message_ = L"ISO montada, mas nao foi possivel ler o default.xex.";
    } else {
     const auto result = game_session_.start_xex_bytes(
         bytes, selected / std::filesystem::path(boot.name));
     if (result) {
      active_game_path_ = selected;
      apply_active_game_profile();
      select_game_state_directory(active_game_path_);
      emulation_status_ = L"ISO: default.xex carregado; sessao Xenon iniciada.";
      xex_message_ = emulation_status_;
     } else {
      emulation_status_ = L"ISO localizada, mas falhou a validacao/inicializacao do default.xex.";
      xex_message_ = emulation_status_ + L" Erro: " +
          std::to_wstring(static_cast<unsigned>(result.load_error));
      xex_message_ += import_resolution_description(result.diagnostics);
     }
    }
   }
  } else {
   const auto reason = image.error();
   xex_message_ = L"Falha ao abrir ISO: " + std::wstring(reason.begin(), reason.end());
  }
 }
 void open_xex_dialog(HWND owner) {
  std::array<wchar_t, 32768> filename{};
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = owner;
  dialog.lpstrFilter = L"Executaveis Xbox 360 (*.xex)\0*.xex\0Todos os arquivos (*.*)\0*.*\0";
  dialog.lpstrFile = filename.data();
  dialog.nMaxFile = static_cast<DWORD>(filename.size());
  dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
  dialog.lpstrTitle = L"Abrir executavel XEX - Onix360";
  if (!GetOpenFileNameW(&dialog)) return;
  const std::filesystem::path selected(filename.data());
  selected_game_path_ = selected;
  select_game_state_directory(selected);
  selected_nav_ = 1;
  const auto result = game_session_.start_xex(selected);
  if (result) {
   active_game_path_ = selected;
   apply_active_game_profile();
   select_game_state_directory(active_game_path_);
   emulation_status_ = L"Sessao Xenon iniciada; executando lotes limitados.";
   xex_message_ = emulation_status_;
  } else {
   emulation_status_ = L"Falha ao iniciar XEX validado.";
   xex_message_ = result.load_error == xex::LoadError::None
       ? emulation_status_ : emulation_status_ + L" " + load_error_description(result.load_error);
    if (result.load_error == xex::LoadError::PeMappingFailed)
     xex_message_ += L" Subcausa: " + pe_map_error_description(
         static_cast<xex::PeMapError>(result.diagnostics.pe_map_error_code));
    xex_message_ += import_resolution_description(result.diagnostics);
  }
 }
 void import_selected_cover(HWND owner) {
  if (selected_game_path_.empty()) { xex_message_ = L"Selecione um jogo antes de importar uma capa."; return; }
  std::array<wchar_t, 32768> filename{};
  OPENFILENAMEW dialog{}; dialog.lStructSize = sizeof(dialog); dialog.hwndOwner = owner;
  dialog.lpstrFilter = L"Imagens JPEG (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0Todos os arquivos (*.*)\0*.*\0";
  dialog.lpstrFile = filename.data(); dialog.nMaxFile = static_cast<DWORD>(filename.size());
  dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
  dialog.lpstrTitle = L"Importar capa do jogo selecionado - Onix360";
  if (!GetOpenFileNameW(&dialog)) return;
  const auto id = selected_game_path_.stem().string();
  if (cover_library_.import_cover(id, std::filesystem::path(filename.data())))
   xex_message_ = L"Capa JPEG importada para a biblioteca deste jogo.";
  else if (cover_library_.has_cover(id))
   xex_message_ = L"Este jogo ja possui uma capa; a importacao nao substitui arquivos existentes.";
  else xex_message_ = L"Falha ao importar: use JPEG valido de ate 8 MB.";
 }
 void open_content_folder_dialog(HWND owner) {
  BROWSEINFOW browse{};
  browse.hwndOwner = owner;
  browse.lpszTitle = L"Selecione a pasta raiz que contem Content\\00007000, 000D0000 e pacotes STFS";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
  PIDLIST_ABSOLUTE selected = SHBrowseForFolderW(&browse);
  if (!selected) return;
  std::array<wchar_t, 32768> folder{};
  const bool resolved = SHGetPathFromIDListW(selected, folder.data()) != FALSE;
  CoTaskMemFree(selected);
  if (!resolved) {
   xex_message_ = L"Nao foi possivel obter o caminho da pasta Content.";
   return;
  }
  content_root_ = std::filesystem::path(folder.data());
  content_entries_ = storage::ContentLibrary::scan(content_root_);
  selected_nav_ = 2;
  xex_message_ = L"Biblioteca Content examinada: " +
      std::to_wstring(content_entries_.size()) + L" itens identificados em " +
      content_root_.wstring() +
      L". GOD/SVOD ainda precisa de montagem e inicializacao proprias.";
 }
 void open_god_folder_dialog(HWND owner) {
  BROWSEINFOW browse{};
  browse.hwndOwner = owner;
  browse.lpszTitle = L"Selecione a pasta GOD extraida que contem default.xex";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
  PIDLIST_ABSOLUTE selected = SHBrowseForFolderW(&browse);
  if (!selected) return;
  std::array<wchar_t, 32768> folder{};
  const bool resolved = SHGetPathFromIDListW(selected, folder.data()) != FALSE;
  CoTaskMemFree(selected);
  if (!resolved) {
   xex_message_ = L"Nao foi possivel obter o caminho da pasta GOD.";
   return;
  }
  const std::filesystem::path root(folder.data());
  const auto result = game_session_.start_god_directory(root);
  selected_game_path_ = root;
  selected_nav_ = 1;
  if (result) {
   active_game_path_ = root;
   apply_active_game_profile();
   select_game_state_directory(root);
   emulation_status_ = L"GOD extraido: default.xex localizado e sessao Xenon iniciada.";
   xex_message_ = emulation_status_;
  } else {
   emulation_status_ = L"Nao foi possivel iniciar a pasta GOD: default.xex ausente ou XEX invalido.";
   xex_message_ = emulation_status_;
  }
 }
 void open_content_dialog(HWND owner) {
  std::array<wchar_t, 32768> filename{};
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = owner;
  dialog.lpstrFilter = L"Pacotes Xbox 360 Content (*.con;*.live;*.pirs)\0*.con;*.live;*.pirs\0Todos os arquivos (*.*)\0*.*\0";
  dialog.lpstrFile = filename.data();
  dialog.nMaxFile = static_cast<DWORD>(filename.size());
  dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
  dialog.lpstrTitle = L"Abrir jogo Content Xbox 360 - Onix360";
  if (!GetOpenFileNameW(&dialog)) return;

  const std::filesystem::path selected(filename.data());
  selected_game_path_ = selected;
  select_game_state_directory(selected);
  selected_nav_ = 2;
  launch_content_package(selected);
 }
 void launch_content_package(const std::filesystem::path& path) {
  // GOD/SVOD packages use a descriptor plus ordered Data fragments.
  const auto svod = storage::SvodContainer::inspect(path);
  if (svod) {
   std::error_code ec;
   auto cache_root = std::filesystem::temp_directory_path(ec);
   if (ec) {
    xex_message_ = L"SVOD reconhecido, mas a pasta temporaria nao esta disponivel.";
    return;
   }
   cache_root /= "Onix360";
   cache_root /= "ContentCache";
   cache_root /= path.stem();
   std::filesystem::remove_all(cache_root, ec);
   ec.clear();
   storage::StfsParseError extraction_error{};
   const auto extracted_xex = storage::ContentLoader::extract_god_default_xex(
       path, cache_root, extraction_error);
   if (!extracted_xex) {
    xex_message_ = L"SVOD/GOD detectado, mas a extracao do executavel falhou. Codigo: " +
        std::to_wstring(static_cast<unsigned>(extraction_error));
    return;
   }
   const auto result = game_session_.start_xex(*extracted_xex);
   if (result) {
    active_game_path_ = path;
    apply_active_game_profile();
    select_game_state_directory(active_game_path_);
    emulation_status_ = L"GOD/SVOD: default.xex extraido e sessao Xenon iniciada.";
    xex_message_ = emulation_status_;
   } else {
    emulation_status_ = L"GOD/SVOD extraido, mas o XEX falhou na validacao/inicializacao.";
    xex_message_ = emulation_status_ + L" Erro: " +
        std::to_wstring(static_cast<unsigned>(result.load_error));
   }
   return;
  }

  const auto result = game_session_.start_stfs_package(path);
  if (result) {
   active_game_path_ = path;
   apply_active_game_profile();
   select_game_state_directory(active_game_path_);
   emulation_status_ = L"STFS: default.xex passou pelo carregador e a sessao Xenon foi criada.";
   xex_message_ = emulation_status_;
  } else {
   emulation_status_ = L"STFS reconhecido, mas a extracao/carregamento/inicializacao do XEX falhou.";
   xex_message_ = emulation_status_ + L" Erro XEX: " +
       std::to_wstring(static_cast<unsigned>(result.load_error)) +
       L" | erro STFS: " +
       std::to_wstring(static_cast<unsigned>(result.package_error));
  }
 }
 void run_game_frame(HWND owner) {
  if (game_session_.status() != machine::GameSession::Status::Running ||
      game_session_.is_paused()) return;
  const auto batch = game_session_.run_frame(4U, 20000U);
  // The frontend timer is nominally 10 ms; the session pacer enforces the
  // selected frame limit without changing deterministic guest virtual time.
  game_session_.pace_frame();
  const auto telemetry_now = std::chrono::steady_clock::now();
  bool telemetry_updated = false;
  if (telemetry_window_start_.time_since_epoch().count() == 0) telemetry_window_start_ = telemetry_now;
  telemetry_instruction_count_ += batch.instructions_executed;
  const auto telemetry_elapsed = std::chrono::duration<double>(telemetry_now - telemetry_window_start_).count();
  if (telemetry_elapsed >= 1.0) {
   guest_instructions_per_second_ = static_cast<std::uint64_t>(telemetry_instruction_count_ / telemetry_elapsed);
   telemetry_instruction_count_ = 0;
   telemetry_window_start_ = telemetry_now;
   telemetry_updated = true;
  }
  const auto& guest_frame = game_session_.core().gpu.framebuffer();
  if (guest_frame.present_count() != last_guest_present_count_) {
   last_guest_present_count_ = guest_frame.present_count();
   if (game_session_.should_present_frame())
    InvalidateRect(owner, nullptr, FALSE);
  }
  if (osd_enabled_ && telemetry_updated) InvalidateRect(owner, nullptr, FALSE);
  if (batch.gpu_command_fault) {
   emulation_status_ = L"GPU Xenos interrompida: falha ao ler ou executar comandos PM4 do jogo. A sessao foi parada para evitar imagem antiga.";
   xex_message_ = emulation_status_;
   InvalidateRect(owner, nullptr, FALSE);
   return;
  }
  if (batch.stop_reason == machine::RunResult::ExceptionTaken) {
   // Preserve the exact faulting guest PC/opcode so unsupported retail
   // instructions and missing kernel paths can be reproduced from reports.
   std::wostringstream detail;
   detail << L"Excecao Xenon | vetor=0x" << std::hex << std::uppercase
          << batch.exception_vector << L" | PC=0x" << batch.guest_pc
          << L" | instrucao PC=0x" << batch.instruction_pc
          << L" | opcode=0x" << batch.instruction_word;
   if (batch.fault_address != 0) detail << L" | endereco=0x" << batch.fault_address;
   emulation_status_ = detail.str();
   xex_message_ = emulation_status_;
   InvalidateRect(owner, nullptr, FALSE);
  } else if (batch.stop_reason != machine::RunResult::Executed &&
             batch.stop_reason != machine::RunResult::Paused) {
   std::wostringstream detail;
   detail << L"Execucao convidada interrompida | codigo="
          << static_cast<unsigned>(batch.stop_reason)
          << L" | PC=0x" << std::hex << std::uppercase << batch.guest_pc
          << L" | instrucao PC=0x" << batch.instruction_pc
          << L" | opcode=0x" << batch.instruction_word;
   if (batch.fault_address != 0) detail << L" | endereco=0x" << batch.fault_address;
   emulation_status_ = detail.str();
   xex_message_ = emulation_status_;
   InvalidateRect(owner, nullptr, FALSE);
  }
 }
 void stop_emulation() {
  // Stop the guest first so no further timer tick can execute against its RAM.
  game_session_.stop();
  active_game_path_.clear();
  apply_settings(global_settings_);
  last_guest_present_count_ = 0;
  telemetry_instruction_count_ = 0;
  guest_instructions_per_second_ = 0;
  telemetry_window_start_ = {};
  emulation_status_ = L"Emulacao encerrada. A memoria e os recursos da sessao foram liberados.";
  xex_message_ = emulation_status_;
 }

 Settings current_settings() const {
  Settings saved;
  saved.compatibility_profile = compatibility_profile_;
  saved.performance_preset = performance_preset_;
  saved.renderer = renderer_;
  saved.cpu_mode = cpu_mode_;
  saved.controller_deadzone = controller_deadzone_;
  saved.audio_latency = audio_latency_;
  saved.resolution_scale = resolution_scale_;
  saved.cpu_clock_percent = cpu_clock_percent_;
  saved.target_fps = target_fps_;
  saved.frame_skip = frame_skip_;
  saved.cpu_cycle_skip = cpu_cycle_skip_;
  saved.frame_limiter = frame_limiter_;
  saved.vsync = vsync_ != 0;
  saved.logging_enabled = logging_enabled_;
  saved.osd_enabled = osd_enabled_;
  saved.controller_mapping = controller_mapping_;
  return saved;
 }
 void apply_settings(const Settings& saved) {
  if (!SettingsStore::valid(saved)) return;
  compatibility_profile_ = saved.compatibility_profile;
  performance_preset_ = saved.performance_preset;
  renderer_ = saved.renderer;
  cpu_mode_ = saved.cpu_mode;
  controller_deadzone_ = saved.controller_deadzone;
  audio_latency_ = saved.audio_latency;
  resolution_scale_ = saved.resolution_scale;
  cpu_clock_percent_ = saved.cpu_clock_percent;
  target_fps_ = saved.target_fps;
  frame_skip_ = saved.frame_skip;
  cpu_cycle_skip_ = saved.cpu_cycle_skip;
  frame_limiter_ = saved.frame_limiter;
  vsync_ = saved.vsync ? 1 : 0;
  logging_enabled_ = saved.logging_enabled;
  osd_enabled_ = saved.osd_enabled;
  controller_mapping_ = saved.controller_mapping;
  // Apply settings that already have concrete runtime consumers. These
  // values are profile-scoped and take effect immediately while a title runs.
  game_session_.set_cpu_clock_percent(static_cast<unsigned>(cpu_clock_percent_));
  game_session_.set_cpu_cycle_skip(static_cast<unsigned>(cpu_cycle_skip_));
  game_session_.configure_frame_pacing(frame_limiter_,
      static_cast<unsigned>(target_fps_), static_cast<unsigned>(frame_skip_));
  if (game_session_.status() == machine::GameSession::Status::Running)
   game_session_.core().controller_mapping = controller_mapping_;
 }
 void load_settings() {
  settings_path_ = rom_root_.parent_path() / "configs" / "settings.ini";
  game_profiles_store_ = GameProfileStore(rom_root_.parent_path() / "configs" / "game_profiles.ini");
  Settings saved;
  if (SettingsStore::load(settings_path_, saved)) apply_settings(saved);
  global_settings_ = current_settings();
  (void)game_profiles_store_.load(game_profiles_);
 }
 void save_settings() {
  const auto saved = current_settings();
  if (!active_game_path_.empty()) {
   (void)GameProfileStore::set(game_profiles_, active_game_path_, saved);
   (void)game_profiles_store_.save(game_profiles_);
   return;
  }
  if (SettingsStore::save(settings_path_, saved)) global_settings_ = saved;
 }
 void apply_active_game_profile() {
  if (active_game_path_.empty()) return;
  apply_settings(GameProfileStore::resolve(game_profiles_, active_game_path_, global_settings_));
 }

 void adjust_setting(int direction) {
  auto cycle = [direction](int& value, int count) { value = (value + direction + count) % count; };
  switch (selected_settings_page_) {
   case 0: cycle(compatibility_profile_, 4); break;
   case 1: cycle(performance_preset_, 4); break;
   case 2: cycle(renderer_, 4); break;
   case 3: cycle(cpu_mode_, 3); break;
   case 4: cycle(controller_deadzone_, 5); break;
   case 5: cycle(audio_latency_, 4); break;
   case 6: cycle(resolution_scale_, 5); break;
   case 7: vsync_ = !vsync_; break;
   case 8: logging_enabled_ = !logging_enabled_; break;
   case 9: cycle_controller_binding(direction); break;
  }
 }
 std::wstring setting_category_name() const {
  const auto index = static_cast<std::size_t>((std::max)(0, (std::min)(selected_settings_page_, kSettingsPageCount - 1)));
  const auto label = kDashboardSettings[index].label;
  if (label.empty()) return {};
  const int required = MultiByteToWideChar(CP_UTF8, 0, label.data(), static_cast<int>(label.size()), nullptr, 0);
  if (required <= 0) return L"Configuracao";
  std::wstring result(static_cast<std::size_t>(required), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, label.data(), static_cast<int>(label.size()), result.data(), required);
  return result;
 }
 std::wstring setting_description() const {
  static const wchar_t* descriptions[] = {
   L"Perfil por jogo: seguro / padrao / experimental / personalizado",
   L"Perfil de desempenho: economia / equilibrado / rapido / ilimitado",
   L"Renderer: automatico / Direct3D 11 / software",
   L"CPU: interpretador / interpretador instrumentado / experimental",
   L"Zona morta do controle: 0% a 40%",
   L"Latencia de audio: muito baixa / baixa / normal / alta",
   L"Escala de resolucao: 50% / 75% / 100% / 125% / 150%",
   L"Sincronizacao vertical (VSync)",
   L"Registro detalhado (logs)",
   L"Mapeamento dos botoes do controle"
  };
  return descriptions[selected_settings_page_];
 }
 std::wstring setting_value() const {
  switch (selected_settings_page_) {
   case 0: { const wchar_t* v[]={L"Seguro",L"Padrao",L"Experimental",L"Personalizado"}; return v[compatibility_profile_]; }
   case 1: { const wchar_t* v[]={L"Economia",L"Equilibrado",L"Rapido",L"Sem limite"}; return v[performance_preset_]; }
   case 2: { const wchar_t* v[]={L"Automatico",L"Direct3D 11",L"Software",L"Direct3D 12"}; return v[renderer_]; }
   case 3: { const wchar_t* v[]={L"Interpretador",L"Instrumentado",L"Experimental"}; return v[cpu_mode_]; }
   case 4: return std::to_wstring(controller_deadzone_ * 10) + L"%";
   case 5: { const wchar_t* v[]={L"Muito baixa",L"Baixa",L"Normal",L"Alta"}; return v[audio_latency_]; }
   case 6: { const wchar_t* v[]={L"50%",L"75%",L"100%",L"125%",L"150%"}; return v[resolution_scale_]; }
   case 7: return vsync_ ? L"Ativado" : L"Desativado";
   case 8: return logging_enabled_ ? L"Ativado" : L"Desativado";
   default: return controller_action_name() + L": " + controller_binding_name();
  }
 }

 std::wstring controller_action_name() const {
  static const wchar_t* names[] = {L"Confirmar", L"Cancelar", L"Menu", L"Pausa",
   L"Cima", L"Baixo", L"Esquerda", L"Direita", L"Acao 1", L"Acao 2", L"Acao 3", L"Acao 4"};
  return names[selected_controller_action_];
 }
 std::wstring controller_binding_name() const {
  static constexpr std::array<std::uint16_t, 14> buttons = {
   input::A, input::B, input::X, input::Y, input::Start, input::Back,
   input::LeftShoulder, input::RightShoulder, input::LeftStick, input::RightStick,
   input::DpadUp, input::DpadDown, input::DpadLeft, input::DpadRight
  };
  static const wchar_t* names[] = {L"A", L"B", L"X", L"Y", L"START", L"BACK",
   L"LB", L"RB", L"L3", L"R3", L"DPAD UP", L"DPAD DOWN", L"DPAD LEFT", L"DPAD RIGHT"};
  const auto& binding = controller_mapping_.bindings()[static_cast<std::size_t>(selected_controller_action_)];
  if (binding.use_left_trigger && binding.button == 0) return L"LT";
  for (std::size_t i = 0; i < buttons.size(); ++i)
   if (binding.button == buttons[i] && !binding.use_left_trigger) return names[i];
  return L"Personalizado";
 }
 void cycle_controller_binding(int direction) {
  static constexpr std::array<input::ActionBinding, 15> choices = {{
   {input::A, false, 30}, {input::B, false, 30}, {input::X, false, 30},
   {input::Y, false, 30}, {input::Start, false, 30}, {input::Back, false, 30},
   {input::LeftShoulder, false, 30}, {input::RightShoulder, false, 30},
   {input::LeftStick, false, 30}, {input::RightStick, false, 30},
   {input::DpadUp, false, 30}, {input::DpadDown, false, 30},
   {input::DpadLeft, false, 30}, {input::DpadRight, false, 30}, {0, true, 30}
  }};
  const auto index = static_cast<std::size_t>(selected_controller_action_);
  const auto& current = controller_mapping_.bindings()[index];
  int choice = 0;
  for (std::size_t i = 0; i < choices.size(); ++i)
   if (choices[i] == current) { choice = static_cast<int>(i); break; }
  choice = (choice + direction + static_cast<int>(choices.size())) %
           static_cast<int>(choices.size());
  (void)controller_mapping_.set(static_cast<input::GameAction>(index),
                                choices[static_cast<std::size_t>(choice)]);
  previous_controller_actions_.fill(false);
 }
 void change_library_page(int direction) {
  const auto entries = visible_games();
  const std::size_t pages = std::max<std::size_t>(1, (entries.size() + 7U) / 8U);
  if (direction < 0) { if (library_page_ > 0) --library_page_; }
  else if (library_page_ + 1U < pages) ++library_page_;
  if (entries.empty()) return;
  const std::size_t first = library_page_ * 8U;
  const std::size_t index = std::min(first, entries.size() - 1U);
  selected_game_path_ = entries[index].path;
  select_game_state_directory(selected_game_path_);
  const auto& selected = entries[index];
  xex_message_ = selected.format == "XEX" ? xex_diagnostic_message(selected.path) :
      L"Jogo selecionado; pressione ENTER para iniciar.";
 }
 void move_library_selection(int dx, int dy) {
  const auto entries = visible_games();
  if (entries.empty()) return;
  constexpr std::size_t columns = 4;
  constexpr std::size_t page_size = 8;
  const auto current = std::find_if(entries.begin(), entries.end(), [&](const auto& game) {
   return game.path == selected_game_path_;
  });
  std::size_t index = current == entries.end() ? library_page_ * page_size :
      static_cast<std::size_t>(std::distance(entries.begin(), current));
  if (dx < 0 && index % columns > 0) --index;
  else if (dx > 0 && index % columns + 1 < columns && index + 1 < entries.size()) ++index;
  else if (dy < 0 && index >= columns) index -= columns;
  else if (dy > 0 && index + columns < entries.size()) index += columns;
  library_page_ = index / page_size;
  selected_game_path_ = entries[index].path;
  select_game_state_directory(selected_game_path_);
  const auto& selected = entries[index];
  xex_message_ = selected.format == "XEX" ? xex_diagnostic_message(selected.path) :
      L"Jogo selecionado; pressione A/ENTER para iniciar.";
 }
 std::vector<storage::GameFile> visible_games() const {
  auto result = games_;
  const auto lower = [](std::string value) {
   std::transform(value.begin(), value.end(), value.begin(),
       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
   return value;
  };
  if (!library_filter_.empty()) {
   const auto needle = lower(library_filter_);
   result.erase(std::remove_if(result.begin(), result.end(), [&](const auto& game) {
    return lower(game.path.filename().string()).find(needle) == std::string::npos;
   }), result.end());
  }
  if (library_format_filter_ != 0) {
   const std::string wanted = library_format_filter_ == 1 ? "XEX" :
        (library_format_filter_ == 2 ? "ISO" : "XBE");
   result.erase(std::remove_if(result.begin(), result.end(), [&](const auto& game) {
    return game.format != wanted;
   }), result.end());
  }
  if (favorites_only_) {
   result.erase(std::remove_if(result.begin(), result.end(), [&](const auto& game) {
    return std::find(favorites_.begin(), favorites_.end(), game.path) == favorites_.end();
   }), result.end());
  }
  std::sort(result.begin(), result.end(), [&](const auto& a, const auto& b) {
   const auto an = lower(a.path.filename().string()), bn = lower(b.path.filename().string());
   if (library_sort_ == 2 && a.format != b.format) return a.format < b.format;
   return library_sort_ == 1 ? an > bn : an < bn;
  });
  return result;
 }

 void refresh_library() {
  std::vector<std::filesystem::path> roots{rom_root_};
  usb_roots_ = storage::RemovableStorage::mounted_roots();
  roots.insert(roots.end(), usb_roots_.begin(), usb_roots_.end());
  if (!content_root_.empty()) roots.push_back(content_root_);
  games_ = storage::GameLibrary::scan_roots(roots);
  content_entries_ = storage::ContentLibrary::scan_roots(roots);
 }

 void update_clock() {
  SYSTEMTIME now{};
  GetLocalTime(&now);
  const auto formatted = format_clock({now.wYear, now.wMonth, now.wDay,
      now.wHour, now.wMinute, now.wSecond});
  clock_time_ = formatted.time;
  clock_date_ = formatted.date;
 }

 static std::wstring format_parse_description(xex::FormatParseResult result) {
  switch (result) {
   case xex::FormatParseResult::Ok: return L"OK";
   case xex::FormatParseResult::MissingInfo: return L"campo ausente";
   case xex::FormatParseResult::Truncated: return L"estrutura truncada ou offset fora do arquivo";
   case xex::FormatParseResult::UnsupportedType: return L"tipo de criptografia/compressao nao suportado";
   case xex::FormatParseResult::InvalidSizes: return L"tamanho da estrutura, imagem ou blocos inconsistente";
  }
  return L"resultado desconhecido";
 }
 static std::wstring xex_diagnostic_message(const std::filesystem::path& path) {
  xex::FullXexImage image;
  xex::LoadDiagnostics details{};
  const auto status = xex::XexImageLoader::read_complete_diagnostic(path, image, details);
  if (status == xex::LoadError::None)
   return L"XEX validado; execucao ainda nao conectada. Entry point: 0x" + hex_value(image.header.entry_point);
  std::wstring message = L"Falha ao validar XEX. " + load_error_description(status);
  if (status == xex::LoadError::FileFormatInfoInvalid) {
   message += L" Detalhe: " + format_parse_description(details.format_result);
   message += L" | offset=0x" + hex_value(details.format_info_offset);
   message += L" | tamanho=" + std::to_wstring(details.format_info_size);
   message += L" | imagem=" + std::to_wstring(details.image_size);
   message += L" | compressao=" + std::to_wstring(static_cast<unsigned>(details.compression));
   message += L" | criptografia=" + std::to_wstring(static_cast<unsigned>(details.encryption));
  }
  return message;
 }
 static std::wstring import_resolution_description(const xex::LoadDiagnostics& details) {
  if (details.stage != xex::LoadStage::ImportResolve &&
      details.error != xex::LoadError::ImportResolutionFailed) return {};
  std::wstring message = L" | import ausente/incompativel: ";
  if (!details.failed_import_library.empty()) {
   message += std::wstring(details.failed_import_library.begin(),
                           details.failed_import_library.end());
   message += L" ordinal=0x" + hex_value(details.failed_import_ordinal);
  } else {
   message += L"falha de resolucao sem ordinal identificado";
  }
  message += L" | codigo=" +
      std::to_wstring(static_cast<unsigned>(details.import_error));
  return message;
 }
 static std::wstring load_error_description(xex::LoadError error) {
  switch (error) {
   case xex::LoadError::None: return L"OK";
   case xex::LoadError::CannotOpen: return L"Nao foi possivel abrir o arquivo.";
   case xex::LoadError::InvalidFileSize: return L"Tamanho do arquivo invalido ou acima do limite.";
   case xex::LoadError::HeaderReadFailure: return L"Falha ao ler o cabecalho do arquivo.";
   case xex::LoadError::InvalidHeader: return L"Cabecalho XEX2 invalido ou incompleto.";
   case xex::LoadError::ImageNotMapped: return L"Imagem ainda nao foi mapeada.";
   case xex::LoadError::TransformIncomplete: return L"Descriptografia/descompressao ainda nao concluida.";
   case xex::LoadError::PeMappingFailed: return L"Falha ao mapear as secoes PE.";
   case xex::LoadError::SecurityInfoInvalid: return L"Metadados SecurityInfo invalidos.";
   case xex::LoadError::FileFormatInfoInvalid: return L"Codigo 9: metadados FileFormatInfo invalidos, ausentes ou nao suportados (compressao/tamanho).";
   case xex::LoadError::ImportTableInvalid: return L"Tabela de imports do XEX invalida.";
  }
  return L"Erro XEX desconhecido.";
 }
 static std::wstring pe_map_error_description(xex::PeMapError error) {
  switch (error) {
   case xex::PeMapError::None: return L"sem suberro reportado pelo mapeador.";
   case xex::PeMapError::TooSmall: return L"imagem PE pequena demais.";
   case xex::PeMapError::BadDosSignature: return L"assinatura DOS MZ ausente ou invalida.";
   case xex::PeMapError::BadPeSignature: return L"assinatura PE invalida ou truncada.";
   case xex::PeMapError::WrongMachine: return L"arquitetura PE diferente de PowerPC big-endian esperado pelo loader.";
   case xex::PeMapError::InvalidOptionalHeader: return L"cabecalho opcional PE32 ou subsistema Xbox invalido.";
   case xex::PeMapError::InvalidSectionTable: return L"tabela ou intervalo de secoes PE invalido.";
   case xex::PeMapError::InvalidImageRange: return L"intervalo, tamanho ou entry point da imagem invalido.";
   case xex::PeMapError::InvalidRelocations: return L"diretorio ou bloco de relocacoes invalido.";
   case xex::PeMapError::UnsupportedRelocation: return L"tipo de relocacao ainda nao suportado.";
   case xex::PeMapError::MemoryFailure: return L"falha ao reservar, escrever ou proteger memoria convidada.";
   case xex::PeMapError::MissingRelocations: return L"imagem deslocada sem diretorio de relocacoes.";
  }
  return L"subcausa PE desconhecida.";
 }
 static std::wstring hex_value(std::uint32_t value) {
  static constexpr wchar_t digits[] = L"0123456789ABCDEF";
  std::wstring result(8, L'0');
  for (int i = 7; i >= 0; --i) {
   result[static_cast<std::size_t>(i)] = digits[value & 0x0Fu];
   value >>= 4;
  }
  return result;
 }

 bool state_manager_open_ = false;

 std::filesystem::path cover_library_directory() const {
  return rom_root_.parent_path() / "covers";
 }

 bool same_game_path(const std::filesystem::path& left, const std::filesystem::path& right) const {
  std::error_code ec;
  const bool equivalent = std::filesystem::equivalent(left, right, ec);
  if (!ec) return equivalent;
  return left.lexically_normal() == right.lexically_normal();
 }

 void select_game_state_directory(const std::filesystem::path& game_path) {
  if (game_path.empty()) return;
  state_slots_ = state::StateSlots::for_game(
      rom_root_.parent_path() / "saves" / "states", game_path);
  selected_slot_ = -1;
  slot_message_.clear();
  refresh_slots();
 }

 void refresh_slots() {
  if (selected_game_path_.empty()) { slot_labels_.fill(L"SEM JOGO"); return; }
  for (unsigned i = 0; i < state::StateSlots::kSlotCount; ++i) {
   const auto status = slot_visual_state(state_slots_, i);
   slot_labels_[i] = status == SlotVisualState::Empty ? L"VAZIO" :
       status == SlotVisualState::Valid ? L"VALIDO" :
       status == SlotVisualState::Recoverable ? L"RECUPERAVEL" : L"INVALIDO";
  }
 }

 void recover_selected_state() {
  if (selected_game_path_.empty()) {
   slot_message_ = L"Selecione um jogo antes de recuperar um estado.";
   return;
  }
  if (selected_slot_ < 0 ||
      selected_slot_ >= static_cast<int>(state::StateSlots::kSlotCount)) {
   slot_message_ = L"Selecione um slot antes de recuperar.";
   return;
  }
  std::string error;
  if (state_slots_.recover(static_cast<unsigned>(selected_slot_), &error)) {
   slot_message_ = L"Backup valido recuperado no slot selecionado.";
   refresh_slots();
   inspect_slot(static_cast<unsigned>(selected_slot_));
  } else {
   slot_message_ = L"Nao foi possivel recuperar: " + std::wstring(error.begin(), error.end());
   refresh_slots();
  }
 }

 void save_selected_state() {
  if (selected_game_path_.empty()) { slot_message_ = L"Selecione um jogo antes de salvar."; return; }
  if (active_game_path_.empty() || !same_game_path(selected_game_path_, active_game_path_)) {
   slot_message_ = L"Abra este jogo primeiro. O estado ativo pertence a outro jogo."; return;
  }
  if (selected_slot_ < 0 || selected_slot_ >= static_cast<int>(state::StateSlots::kSlotCount)) {
   slot_message_ = L"Selecione um slot antes de salvar."; return;
  }
  std::string error;
  if (game_session_.save_state(state_slots_.path_for(static_cast<unsigned>(selected_slot_)), &error)) {
   slot_message_ = L"Estado salvo no slot " + std::to_wstring(selected_slot_ + 1) + L"."; refresh_slots();
  } else slot_message_ = L"Nao foi possivel salvar: " + std::wstring(error.begin(), error.end());
 }
 void load_selected_state() {
  if (selected_game_path_.empty()) { slot_message_ = L"Selecione um jogo antes de carregar."; return; }
  if (active_game_path_.empty() || !same_game_path(selected_game_path_, active_game_path_)) {
   slot_message_ = L"Inicie este jogo antes de carregar um dos seus estados."; return;
  }
  if (selected_slot_ < 0 || selected_slot_ >= static_cast<int>(state::StateSlots::kSlotCount)) {
   slot_message_ = L"Selecione um slot antes de carregar."; return;
  }
  std::string error;
  if (game_session_.load_state(state_slots_.path_for(static_cast<unsigned>(selected_slot_)), &error)) {
   slot_message_ = L"Estado restaurado no jogo ativo."; refresh_slots();
  } else slot_message_ = L"Nao foi possivel carregar: " + std::wstring(error.begin(), error.end());
 }
 void inspect_slot(unsigned slot) {
  state::Snapshot snapshot;
  std::string error;
  if (state_slots_.load(slot, snapshot, &error)) {
   slot_message_ = L"Snapshot valido | PC: 0x" +
       hex_value(static_cast<std::uint32_t>(snapshot.cpu.pc)) +
       L" | RAM: " + std::to_wstring(snapshot.ram.size()) + L" bytes.";
  } else {
   slot_message_ = L"Slot nao carregavel: " + std::wstring(error.begin(), error.end());
  }
 }

 void delete_selected_state(HWND owner) {
  if (selected_game_path_.empty()) {
   slot_message_ = L"Selecione um jogo antes de apagar um estado.";
   return;
  }
  if (selected_slot_ < 0 ||
      selected_slot_ >= static_cast<int>(state::StateSlots::kSlotCount)) {
   slot_message_ = L"Selecione um slot antes de apagar.";
   return;
  }
  if (!state_slots_.exists(static_cast<unsigned>(selected_slot_))) {
   slot_message_ = L"O slot selecionado ja esta vazio.";
   refresh_slots();
   return;
  }
  const std::wstring prompt = L"Apagar permanentemente o slot " +
      std::to_wstring(selected_slot_ + 1) + L" de " +
      selected_game_path_.stem().wstring() + L"?";
  if (MessageBoxW(owner, prompt.c_str(), L"Confirmar exclusao de Save State",
                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
   slot_message_ = L"Exclusao cancelada.";
   return;
  }
  std::string error;
  if (state_slots_.erase(static_cast<unsigned>(selected_slot_), &error)) {
   slot_message_ = L"Slot apagado.";
   refresh_slots();
  } else {
   slot_message_ = L"Nao foi possivel apagar: " + std::wstring(error.begin(), error.end());
  }
 }

 void draw_text(HDC dc, int x, int y, const wchar_t* value, COLORREF color) {
  SetTextColor(dc, color);
  TextOutW(dc, x, y, value, lstrlenW(value));
 }

 void panel(HDC dc, int x, int y, int width, int height, COLORREF color) {
  RECT box{x, y, x + width, y + height};
  HBRUSH brush = CreateSolidBrush(color);
  FillRect(dc, &box, brush);
  DeleteObject(brush);
 }

 void release_d3d11_viewport() {
  // Release DXGI references before destroying the HWND used by the swap chain.
  d3d11_upload_renderer_ = gpu::Direct3D11RendererBackend{};
  if (d3d11_viewport_window_ && IsWindow(d3d11_viewport_window_))
   DestroyWindow(d3d11_viewport_window_);
  d3d11_viewport_window_ = nullptr;
  d3d11_upload_width_ = d3d11_upload_height_ = 0;
  d3d11_upload_ready_ = false;
 }

 bool present_d3d11_viewport(HWND parent, int x, int y, int width, int height,
                             std::uint32_t frame_width, std::uint32_t frame_height,
                             const std::vector<std::uint32_t>& pixels) {
  if (!parent || !IsWindow(parent) || width <= 0 || height <= 0 ||
      frame_width == 0 || frame_height == 0)
   return false;

  // A child HWND and its DXGI swap chain are bound to one parent/window
  // lifetime. Recreate both together if the host window was replaced.
  if (d3d11_viewport_window_ &&
      (!IsWindow(d3d11_viewport_window_) ||
       GetParent(d3d11_viewport_window_) != parent))
   release_d3d11_viewport();

  if (!d3d11_viewport_window_) {
   d3d11_viewport_window_ = CreateWindowExW(0, L"STATIC", L"",
       WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
       x, y, width, height, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
   if (!d3d11_viewport_window_) return false;
  }
  if (!SetWindowPos(d3d11_viewport_window_, HWND_TOP, x, y, width, height,
      SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
   release_d3d11_viewport();
   return false;
  }

  if (!d3d11_upload_ready_) {
   d3d11_upload_ready_ = d3d11_upload_renderer_.initialize_for_window(
       d3d11_viewport_window_, frame_width, frame_height);
  } else if (d3d11_upload_width_ != frame_width ||
             d3d11_upload_height_ != frame_height) {
   // Preserve the device/context on guest resolution changes; the backend
   // handles ResizeBuffers and falls back to swap-chain recreation if needed.
   d3d11_upload_ready_ = d3d11_upload_renderer_.resize_for_window(
       d3d11_viewport_window_, frame_width, frame_height);
  }

  d3d11_upload_width_ = d3d11_upload_ready_ ? frame_width : 0;
  d3d11_upload_height_ = d3d11_upload_ready_ ? frame_height : 0;
  if (!d3d11_upload_ready_ ||
      !d3d11_upload_renderer_.has_window_presentation() ||
      !d3d11_upload_renderer_.present({frame_width, frame_height,
          std::span<const std::uint32_t>(pixels.data(), pixels.size())})) {
   release_d3d11_viewport();
   return false;
  }
  return true;
 }

  void release_d3d12_viewport(bool parent_destroying = false) {
   if (d3d12_viewport_window_ && IsWindow(d3d12_viewport_window_))
    ShowWindow(d3d12_viewport_window_, SW_HIDE);
   const bool renderer_reset = d3d12_upload_renderer_.reset();
   // During WM_DESTROY the OS owns child-window teardown. Even if GPU
   // synchronization fails and backend resources must be retained, do not
   // keep a child HWND that is about to become invalid in the window state.
   if (!renderer_reset && !parent_destroying) return;
   if (!parent_destroying && d3d12_viewport_window_ &&
       IsWindow(d3d12_viewport_window_))
    DestroyWindow(d3d12_viewport_window_);
   d3d12_viewport_window_ = nullptr;
   d3d12_upload_width_ = d3d12_upload_height_ = 0;
   d3d12_upload_ready_ = false;
  }

  bool present_d3d12_viewport(HWND parent, int x, int y, int width, int height,
                              std::uint32_t frame_width, std::uint32_t frame_height,
                              const std::vector<std::uint32_t>& pixels) {
   if (!parent || !IsWindow(parent) || width <= 0 || height <= 0 ||
       frame_width == 0 || frame_height == 0)
    return false;
   if (d3d12_viewport_window_ &&
       (!IsWindow(d3d12_viewport_window_) ||
        GetParent(d3d12_viewport_window_) != parent)) {
    release_d3d12_viewport();
    if (d3d12_viewport_window_) return false;
   }
   if (!d3d12_viewport_window_) {
    d3d12_viewport_window_ = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        x, y, width, height, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!d3d12_viewport_window_) return false;
   }
   if (!SetWindowPos(d3d12_viewport_window_, HWND_TOP, x, y, width, height,
       SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
    release_d3d12_viewport();
    return false;
   }
   if (!d3d12_upload_ready_) {
    d3d12_upload_ready_ = d3d12_upload_renderer_.initialize_for_window(
        d3d12_viewport_window_, frame_width, frame_height);
   } else if (d3d12_upload_width_ != frame_width ||
              d3d12_upload_height_ != frame_height) {
    d3d12_upload_ready_ = d3d12_upload_renderer_.resize_for_window(
        d3d12_viewport_window_, frame_width, frame_height);
   }
   d3d12_upload_width_ = d3d12_upload_ready_ ? frame_width : 0;
   d3d12_upload_height_ = d3d12_upload_ready_ ? frame_height : 0;
   if (!d3d12_upload_ready_ ||
       !d3d12_upload_renderer_.has_window_presentation() ||
       !d3d12_upload_renderer_.present({frame_width, frame_height,
           std::span<const std::uint32_t>(pixels.data(), pixels.size())})) {
    release_d3d12_viewport();
    return false;
   }
   return true;
  }

void paint(HWND h) {
  PAINTSTRUCT ps{};
  HDC dc = BeginPaint(h, &ps);
  RECT r{};
  GetClientRect(h, &r);
  panel(dc, 0, 0, r.right, r.bottom, RGB(13, 17, 16));
  // The former left navigation rail is removed; all page navigation is in the top menu bar.
  SetViewportOrgEx(dc, -210, 0, nullptr);
  SetBkMode(dc, TRANSPARENT);
  HFONT title = CreateFontW(30, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  HFONT normal = CreateFontW(18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  HFONT small_font = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  HGDIOBJ old = SelectObject(dc, title);
  draw_text(dc, 250, 28, L"Onix360", RGB(235, 244, 255));
  SelectObject(dc, normal);
  const wchar_t* headings[] = {L"INICIO", L"BIBLIOTECA DE JOGOS", L"ARQUIVOS DE JOGOS", L"SAVE STATES", L"JOGOS FAVORITOS", L"CONFIGURACOES", L"SAIR DO ONIX360"};
  draw_text(dc, 250, 62, headings[selected_nav_], RGB(255, 255, 255));
  SelectObject(dc, small_font);
  draw_text(dc, (std::max)(260, static_cast<int>(r.right) - 190), 20, clock_time_.c_str(), RGB(105, 225, 245));
  draw_text(dc, (std::max)(260, static_cast<int>(r.right) - 190), 43, clock_date_.c_str(), RGB(170, 195, 215));
  const bool session_running = game_session_.status() == machine::GameSession::Status::Running;
  const wchar_t* session_label = session_running
      ? (game_session_.is_paused() ? L"SESSAO PAUSADA" : L"JOGO EM EXECUCAO")
      : L"NENHUM JOGO ATIVO";
  const COLORREF session_color = session_running
      ? (game_session_.is_paused() ? RGB(245, 190, 90) : RGB(105, 225, 145))
      : RGB(150, 170, 160);
  SelectObject(dc, small_font);
  draw_text(dc, (std::max)(260, static_cast<int>(r.right) - 360), 66,
      session_label, session_color);
  SelectObject(dc, normal);

  panel(dc, 250, 82, r.right - 280, 92, RGB(25, 34, 30));
  // Xbased-inspired dashboard navigation: persistent, controller-friendly page tabs.
  static constexpr const wchar_t* nav_labels[] = {
   L"INICIO", L"JOGOS", L"CONTENT", L"ESTADOS", L"FAVORITOS", L"CONFIG"
  };
  for (int i = 0; i < 6; ++i) {
   const int nav_x = 250 + i * 128;
   const bool active = selected_nav_ == i;
   panel(dc, nav_x, 108, 118, 38, active ? RGB(28, 126, 78) : RGB(34, 47, 40));
   SelectObject(dc, small_font);
   draw_text(dc, nav_x + 13, 120, nav_labels[i],
       active ? RGB(255, 255, 255) : RGB(165, 190, 174));
  }
  SelectObject(dc, normal);

  if (selected_nav_ == 6) {
   draw_text(dc, 278, 155, L"SAIR DO ONIX360", RGB(255,255,255));
   draw_text(dc, 280, 205, L"Pressione ENTER ou clique em SAIR para fechar o emulador.", RGB(174,197,215));
  } else if (selected_nav_ == 0) {
   draw_text(dc, 278, 155, L"ONIX360  |  XBOX 360 EMULATOR", RGB(255, 255, 255));
   draw_text(dc, 280, 190, L"SEU HUB DE JOGOS", RGB(105, 225, 145));
   panel(dc, 270, 225, 760, 285, RGB(17, 29, 24));
   panel(dc, 270, 225, 5, 285, RGB(35, 210, 90));
   if (!games_.empty()) {
    const auto& featured = games_.front();
    const auto featured_name = featured.path.stem().wstring();
    const auto featured_id = featured.path.stem().string();
    bool drew_featured_cover = false;
    if (cover_library_.has_cover(featured_id)) {
     const auto featured_cover_path = cover_library_.cover_path(featured_id);
     Gdiplus::Image featured_cover(featured_cover_path.c_str());
     if (featured_cover.GetLastStatus() == Gdiplus::Ok) {
      Gdiplus::Graphics graphics(dc);
      graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
      graphics.DrawImage(&featured_cover, 292, 245, 150, 220);
      drew_featured_cover = true;
     }
    }
    if (!drew_featured_cover) {
     panel(dc, 292, 245, 150, 220, RGB(9, 17, 13));
     draw_text(dc, 325, 340, L"ONIX360", RGB(105, 225, 145));
     draw_text(dc, 318, 375, L"SEM CAPA", RGB(140, 165, 150));
    }
    draw_text(dc, 470, 265, L"CONTINUAR EXPLORANDO", RGB(105, 225, 145));
    auto featured_label = featured_name.size() > 34 ? featured_name.substr(0, 31) + L"..." : featured_name;
    draw_text(dc, 470, 310, featured_label.c_str(), RGB(250, 250, 250));
    const auto featured_format = std::wstring(featured.format.begin(), featured.format.end());
    draw_text(dc, 470, 350, (L"FORMATO: " + featured_format).c_str(), RGB(185, 205, 192));
    draw_text(dc, 470, 390, L"Selecione JOGOS para abrir a biblioteca completa.", RGB(210, 225, 215));
    draw_text(dc, 470, 430, L"Use ENTER para iniciar o jogo selecionado na biblioteca.", RGB(145, 175, 155));
   } else {
    draw_text(dc, 310, 280, L"BEM-VINDO AO ONIX360", RGB(250, 250, 250));
    draw_text(dc, 310, 325, L"Adicione jogos XEX, ISO ou pastas GOD a sua biblioteca.", RGB(190, 210, 195));
    draw_text(dc, 310, 370, L"Use Arquivo > Abrir para selecionar seu primeiro jogo.", RGB(145, 175, 155));
   }
   panel(dc, 270, 535, 235, 72, RGB(22, 39, 29));
   panel(dc, 520, 535, 235, 72, RGB(22, 39, 29));
   panel(dc, 770, 535, 260, 72, RGB(22, 39, 29));
   draw_text(dc, 290, 550, L"JOGOS NA BIBLIOTECA", RGB(145, 175, 155));
   draw_text(dc, 290, 575, std::to_wstring(games_.size()).c_str(), RGB(105, 225, 145));
   draw_text(dc, 540, 550, L"DISPOSITIVOS USB", RGB(145, 175, 155));
   draw_text(dc, 540, 575, std::to_wstring(usb_roots_.size()).c_str(), RGB(105, 225, 145));
   draw_text(dc, 790, 550, L"ATALHOS", RGB(145, 175, 155));
   draw_text(dc, 790, 575, L"Ctrl+O ISO  |  Ctrl+Shift+O XEX", RGB(210, 225, 215));
   draw_text(dc, 252, 635, L"F5 atualizar biblioteca  |  F6 encerrar emulacao  |  ENTER iniciar jogo selecionado", RGB(140, 165, 150));
  } else if (selected_nav_ == 1) {
   draw_text(dc, 278, 155, L"BIBLIOTECA DE JOGOS", RGB(255, 255, 255));
   const wchar_t* format_filter_labels[] = {L"Todos", L"XEX", L"ISO", L"XBE"};
   const auto filter_label = format_filter_labels[(std::min)(library_format_filter_, 3)];
   const auto search_label = library_filter_.empty() ? std::wstring(L"digite para pesquisar") :
       std::wstring(library_filter_.begin(), library_filter_.end());
   draw_text(dc, 280, 190, (L"BUSCA: " + search_label).c_str(), RGB(105, 225, 145));
   draw_text(dc, 280, 218, (L"FORMATO: " + std::wstring(filter_label) +
       L"  |  ORDEM: " + std::wstring(library_sort_ == 1 ? L"Z-A" : (library_sort_ == 2 ? L"Formato" : L"A-Z")) +
       L"  |  SOMENTE FAVORITOS: " + std::wstring(favorites_only_ ? L"SIM" : L"NAO")).c_str(), RGB(165, 190, 174));
   draw_text(dc, 280, 246, L"F2 ordenar  |  F3 formato  |  F4 favoritos  |  F5 atualizar  |  Ctrl+I importar capa", RGB(140, 165, 150));
   panel(dc, 890, 145, 190, 465, RGB(17, 29, 40));
   draw_text(dc, 902, 158, L"DETALHES DO JOGO", RGB(105, 225, 245));
   if (!selected_game_path_.empty()) {
    const auto selected_name = selected_game_path_.stem().wstring();
    const auto clipped_name = selected_name.size() > 23 ? selected_name.substr(0, 20) + L"..." : selected_name;
    std::error_code size_error;
    const auto bytes = std::filesystem::file_size(selected_game_path_, size_error);
    std::wstring size_label = size_error ? L"Indisponivel" :
        (bytes >= 1024ull * 1024ull * 1024ull
          ? std::to_wstring(bytes / (1024ull * 1024ull * 1024ull)) + L" GB"
          : (bytes >= 1024ull * 1024ull
             ? std::to_wstring(bytes / (1024ull * 1024ull)) + L" MB"
             : std::to_wstring(bytes / 1024ull) + L" KB"));
    const auto format_label = selected_game_path_.extension().wstring();
    const auto game_id = selected_game_path_.stem().string();
    const bool cached_cover = cover_library_.has_cover(game_id);
    const bool is_favorite = std::find(favorites_.begin(), favorites_.end(), selected_game_path_) != favorites_.end();
    draw_text(dc, 902, 190, clipped_name.c_str(), RGB(245, 248, 255));
    draw_text(dc, 902, 220, (L"FORMATO: " + format_label).c_str(), RGB(174, 197, 215));
    draw_text(dc, 902, 248, (L"TAMANHO: " + size_label).c_str(), RGB(174, 197, 215));
    draw_text(dc, 902, 276, is_favorite ? L"FAVORITO: SIM" : L"FAVORITO: NAO", is_favorite ? RGB(255, 205, 90) : RGB(174, 197, 215));
    draw_text(dc, 902, 304, cached_cover ? L"CAPA: ARQUIVADA" : L"CAPA: AUSENTE", cached_cover ? RGB(120, 220, 190) : RGB(190, 165, 135));
    if (cached_cover) {
     const auto cover_path = cover_library_.cover_path(game_id);
     Gdiplus::Image cover(cover_path.c_str());
     if (cover.GetLastStatus() == Gdiplus::Ok) {
      Gdiplus::Graphics graphics(dc);
      graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
      graphics.DrawImage(&cover, 902, 340, 150, 170);
     }
    } else {
     panel(dc, 902, 340, 150, 170, RGB(9, 17, 24));
     draw_text(dc, 946, 414, L"SEM CAPA", RGB(140, 165, 188));
    }
    draw_text(dc, 902, 535, L"ENTER: iniciar jogo", RGB(105, 225, 145));
    draw_text(dc, 902, 562, L"F: alternar favorito", RGB(174, 197, 215));
    draw_text(dc, 902, 589, L"Ctrl+I: importar capa", RGB(174, 197, 215));
   } else {
    draw_text(dc, 902, 205, L"Selecione um jogo", RGB(140, 165, 188));
    draw_text(dc, 902, 233, L"na grade para ver", RGB(140, 165, 188));
    draw_text(dc, 902, 261, L"formato, tamanho e", RGB(140, 165, 188));
    draw_text(dc, 902, 289, L"capa.", RGB(140, 165, 188));
   }
   if (games_.empty()) {
    draw_text(dc, 252, 325, L"Nenhum jogo encontrado. Use Arquivo > Abrir imagem ISO ou Abrir executavel XEX.", RGB(190, 205, 220));
   } else {
    const auto filtered_games = visible_games();

    const std::size_t page_count = std::max<std::size_t>(1, (filtered_games.size() + 7U) / 8U);

    if (library_page_ >= page_count) library_page_ = page_count - 1U;

    const std::size_t page_begin = library_page_ * 8U;

    const int visible = static_cast<int>(std::min<std::size_t>(filtered_games.size() - std::min(page_begin, filtered_games.size()), 8U));

    for (int i = 0; i < visible; ++i) {

     const auto& game_entry = filtered_games[page_begin + static_cast<std::size_t>(i)];
     const int col = i % 4, row = i / 4;
     const int x = 250 + col * 158, y = 300 + row * 180;
     const bool selected = !selected_game_path_.empty() && game_entry.path == selected_game_path_;
     panel(dc, x, y, 146, 170, selected ? RGB(24, 105, 66) : RGB(28, 39, 35));
     const auto game_id = game_entry.path.stem().string();
     bool drew_cover = false;
     if (cover_library_.has_cover(game_id)) {
      const auto cover_path = cover_library_.cover_path(game_id);
      Gdiplus::Image cover(cover_path.c_str());
      if (cover.GetLastStatus() == Gdiplus::Ok) {
       Gdiplus::Graphics graphics(dc);
       graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
       graphics.DrawImage(&cover, x + 12, y + 9, 122, 112);
       drew_cover = true;
      }
     }
     if (!drew_cover) {
      panel(dc, x + 12, y + 9, 122, 112, RGB(18, 27, 23));
      const auto initial = game_entry.path.stem().wstring();
      const std::wstring mark = initial.empty() ? L"?" : initial.substr(0, 1);
      draw_text(dc, x + 62, y + 48, mark.c_str(), RGB(105, 225, 245));
      draw_text(dc, x + 23, y + 91, L"SEM CAPA", RGB(140, 165, 188));
     }
     auto label = game_entry.path.stem().wstring();
     if (label.size() > 19) label = label.substr(0, 16) + L"...";
     draw_text(dc, x + 8, y + 128, label.c_str(), RGB(245, 248, 255));
     const auto format = std::wstring(game_entry.format.begin(), game_entry.format.end());
     std::wstring size_label = L"tamanho indisponivel";
     if (game_entry.size_known) {
      const double bytes = static_cast<double>(game_entry.size_bytes);
      std::wostringstream size_text;
      size_text << std::fixed << std::setprecision(1);
      if (bytes >= 1024.0 * 1024.0 * 1024.0)
       size_text << (bytes / (1024.0 * 1024.0 * 1024.0)) << L" GB";
      else if (bytes >= 1024.0 * 1024.0)
       size_text << (bytes / (1024.0 * 1024.0)) << L" MB";
      else if (bytes >= 1024.0)
       size_text << (bytes / 1024.0) << L" KB";
      else
       size_text << game_entry.size_bytes << L" B";
      size_label = size_text.str();
     }
     draw_text(dc, x + 8, y + 148,
         (format + L" | " + size_label).c_str(), RGB(105, 225, 245));
     if (std::find(favorites_.begin(), favorites_.end(), game_entry.path) != favorites_.end())
      draw_text(dc, x + 112, y + 148, L"*", RGB(255, 205, 90));
    }
    if (filtered_games.size() > 8) {
     const auto page_label = L"Pagina " + std::to_wstring(library_page_ + 1U) +
         L" de " + std::to_wstring(page_count) + L" | PgUp/PgDn ou roda do mouse";
     draw_text(dc, 252, 666, page_label.c_str(), RGB(140, 165, 188));
    }
   }
   if (!xex_message_.empty()) draw_text(dc, 252, 640, xex_message_.c_str(), RGB(120, 220, 190));
   draw_text(dc, 252, r.bottom - 68, (L"ROMs: " + rom_root_.wstring() + L" | USB removiveis: " + std::to_wstring(usb_roots_.size())).c_str(), RGB(110, 135, 158));
   draw_text(dc, 252, r.bottom - 48, (L"Capas em cache: " + std::to_wstring(cover_library_.cached_covers().size()) + L" | Pasta: " + cover_library_directory().wstring()).c_str(), RGB(110, 135, 158));
  } else if (selected_nav_ == 2) {
   draw_text(dc, 278, 155, L"FORMATOS CONTENT DETECTADOS", RGB(255, 255, 255));
   draw_text(dc, 280, 205, L"Pastas GOD/XBLA/DLC/TU e candidatos STFS identificados:", RGB(174, 197, 215));
   if (content_entries_.empty()) {
    draw_text(dc, 252, 300, L"Nenhum item Content/GOD encontrado na pasta selecionada ou na biblioteca padrao.", RGB(190, 205, 220));
   } else {
    const int visible = std::min<int>(static_cast<int>(content_entries_.size()), 6);
    for (int i = 0; i < visible; ++i) {
     const auto& entry = content_entries_[static_cast<std::size_t>(i)];
     const int y = 274 + i * 54;
     panel(dc, 250, y, 790, 48, RGB(25, 36, 48));
     auto label = std::wstring(entry.format.begin(), entry.format.end()) + L" | " + entry.path.filename().wstring();
     if (label.size() > 76) label = label.substr(0, 73) + L"...";
     draw_text(dc, 262, y + 5, label.c_str(), RGB(235, 242, 250));
     std::wstring details = L"Estado: identificado";
     if (entry.stfs_header_valid) {
      details += L" | Title ID: " + std::to_wstring(entry.title_id);
      details += L" | Content type: 0x";
      std::wostringstream type_value;
      type_value << std::hex << std::uppercase << entry.content_type;
      details += type_value.str();
      if (entry.stfs_file_table_valid)
       details += L" | Arquivos: " + std::to_wstring(entry.stfs_file_count);
      details += entry.contains_default_xex ? L" | default.xex presente" : L" | default.xex nao confirmado";
      if (!entry.title_name.empty())
       details += L" | " + std::wstring(entry.title_name.begin(), entry.title_name.end());
     } else if (entry.kind == storage::ContentKind::GamesOnDemand) {
      details += L" | Pacote GOD: montagem ainda nao validada";
     } else if (entry.kind == storage::ContentKind::DownloadableContent) {
      details += L" | DLC: montagem ainda nao validada";
     } else if (entry.kind == storage::ContentKind::TitleUpdate) {
      details += L" | Title Update: aplicacao ainda nao validada";
     }
     if (details.size() > 112) details = details.substr(0, 109) + L"...";
     draw_text(dc, 262, y + 27, details.c_str(), RGB(145, 190, 215));
    }
   }
   draw_text(dc, 252, r.bottom - 68, L"Identificacao nao significa montagem ou inicializacao. GOD/SVOD, DLC e Title Updates ainda exigem suporte proprio.", RGB(140, 165, 188));
  } else if (selected_nav_ == 3 && state_manager_open_) {
   draw_text(dc, 278, 155, L"SAVE STATE — SLOTS DESTE JOGO", RGB(255, 255, 255));
   const auto active_title = selected_game_path_.empty() ? std::wstring(L"NENHUM JOGO SELECIONADO") : selected_game_path_.stem().wstring();
   draw_text(dc, 280, 205, active_title.c_str(), RGB(174, 197, 215));
   draw_text(dc, 280, 235, L"Os dez slots abaixo pertencem somente a este jogo.", RGB(174, 197, 215));
   for (int i = 0; i < 10; ++i) {
    const int col = i % 5, row = i / 5, x = 250 + col * 170, y = 300 + row * 105;
    panel(dc, x, y, 150, 78, i == selected_slot_ ? RGB(0, 92, 125) : RGB(27, 39, 56));
    draw_text(dc, x + 14, y + 18, (std::wstring(L"SLOT ") + std::to_wstring(i + 1)).c_str(), RGB(240, 247, 255));
    const auto& status = slot_labels_[static_cast<std::size_t>(i)];
    const COLORREF status_color = status == L"VALIDO" ? RGB(105, 220, 155) :
        status == L"RECUPERAVEL" ? RGB(245, 190, 95) :
        status == L"INVALIDO" ? RGB(245, 115, 115) : RGB(140, 165, 188);
    draw_text(dc, x + 14, y + 46, status.c_str(), status_color);
   }
   int valid_count = 0, recoverable_count = 0, invalid_count = 0, empty_count = 0;
   for (const auto& status : slot_labels_) {
    if (status == L"VALIDO") ++valid_count;
    else if (status == L"RECUPERAVEL") ++recoverable_count;
    else if (status == L"INVALIDO") ++invalid_count;
    else ++empty_count;
   }
   draw_text(dc, 252, 525, (L"Validos: " + std::to_wstring(valid_count) +
       L" | Recuperaveis: " + std::to_wstring(recoverable_count) +
       L" | Invalidos: " + std::to_wstring(invalid_count) +
       L" | Vazios: " + std::to_wstring(empty_count)).c_str(), RGB(174, 197, 215));
   if (!slot_message_.empty()) draw_text(dc, 252, 550, slot_message_.c_str(), RGB(120, 220, 190));
   draw_text(dc, 252, 580, L"Setas: selecionar | R: recuperar backup | Delete: apagar | F7/F8: salvar/carregar.", RGB(140, 165, 188));
  } else if (selected_nav_ == 4) {
   draw_text(dc, 278, 155, L"FAVORITOS", RGB(255, 255, 255));
   draw_text(dc, 280, 205, L"Selecione um jogo e use as acoes; a lista e salva automaticamente.", RGB(174, 197, 215));
   panel(dc, 800, 230, 130, 34, RGB(115, 75, 35));
   draw_text(dc, 808, 239, L"REMOVER", RGB(255, 255, 255));
   panel(dc, 945, 230, 110, 34, RGB(0, 92, 125));
   draw_text(dc, 953, 239, L"BIBLIOTECA", RGB(245, 250, 255));
   if (favorites_.empty()) draw_text(dc, 252, 300, L"Nenhum favorito salvo. Adicione jogos pela biblioteca.", RGB(190, 205, 220));
   for (std::size_t i = 0; i < favorites_.size() && i < 10; ++i) {
    const int y = 280 + static_cast<int>(i) * 38;
    panel(dc, 250, y - 4, 805, 32, static_cast<int>(i) == selected_favorite_ ? RGB(0, 105, 145) : RGB(27, 39, 56));
    const auto label = favorites_[i].stem().wstring();
    const auto favorite_id = favorites_[i].stem().string();
    if (cover_library_.has_cover(favorite_id)) {
     const auto favorite_cover_path = cover_library_.cover_path(favorite_id);
     Gdiplus::Image favorite_cover(favorite_cover_path.c_str());
     if (favorite_cover.GetLastStatus() == Gdiplus::Ok) {
      Gdiplus::Graphics graphics(dc);
      graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
      graphics.DrawImage(&favorite_cover, 265, y - 2, 26, 28);
     }
    }
    draw_text(dc, 302, y + 3, label.c_str(), RGB(220, 232, 245));
   }
   if (!xex_message_.empty()) draw_text(dc, 252, 650, xex_message_.c_str(), RGB(120, 220, 190));
  } else {
   draw_text(dc, 278, 155, L"CONFIGURACOES DO ONIX360", RGB(255, 255, 255));
   draw_text(dc, 280, 198, L"CATEGORIAS", RGB(105, 225, 245));
   for (int i = 0; i < kSettingsPageCount; ++i) {
    const int column = i / 5;
    const int row = i % 5;
    const int x = 280 + column * 375;
    const int y = 225 + row * 43;
    const bool active = i == selected_settings_page_;
    panel(dc, x, y, 350, 36, active ? RGB(0, 105, 145) : RGB(27, 39, 56));
    const auto label = kDashboardSettings[static_cast<std::size_t>(i)].label;
    const int required = MultiByteToWideChar(CP_UTF8, 0, label.data(), static_cast<int>(label.size()), nullptr, 0);
    std::wstring wide_label(required > 0 ? static_cast<std::size_t>(required) : 0, L'\0');
    if (required > 0) MultiByteToWideChar(CP_UTF8, 0, label.data(), static_cast<int>(label.size()), wide_label.data(), required);
    draw_text(dc, x + 12, y + 9, wide_label.c_str(), active ? RGB(255, 255, 255) : RGB(185, 205, 220));
   }
   panel(dc, 280, 455, 725, 145, RGB(17, 29, 40));
   draw_text(dc, 298, 470, (L"SELECIONADO: " + setting_category_name()).c_str(), RGB(105, 225, 245));
   draw_text(dc, 298, 505, setting_description().c_str(), RGB(220, 232, 245));
   draw_text(dc, 298, 540, (L"Valor atual: " + setting_value()).c_str(), RGB(120, 220, 190));
   draw_text(dc, 280, 620, L"Esquerda/direita: trocar categoria | + / - / espaco: alterar valor", RGB(190, 205, 220));
   draw_text(dc, 280, 650, L"Configuracoes sao salvas automaticamente. Recursos dependem do backend implementado.", RGB(245, 190, 125));
  }
  draw_text(dc, 252, r.bottom - 38, L"Onix360 | Ctrl+O abrir ISO | Ctrl+Shift+O abrir XEX | F6 encerrar emulacao", RGB(110, 135, 158));
  if (game_session_.status() == machine::GameSession::Status::Running) {
   const auto& guest_frame = game_session_.core().gpu.framebuffer();
   const auto& source_pixels = guest_frame.front_buffer();
   if (!source_pixels.empty() && guest_frame.width() != 0 && guest_frame.height() != 0) {
    // A dedicated child HWND owns the DXGI swap chain. GDI remains responsible
    // for the dashboard, but never paints over the native game viewport.
    bool native_viewport_presented = false;
    const int reserved_width = osd_enabled_ ? 540 : 250;
    const int available_width = (std::max)(1, static_cast<int>(r.right) - reserved_width);
    const int target_width = (std::min)(static_cast<int>(guest_frame.width()), available_width);
    const int target_height = static_cast<int>(
        static_cast<std::uint64_t>(guest_frame.height()) * target_width /
        guest_frame.width());
    if (!session_menu_open_ && renderer_ == 1) {
     release_d3d12_viewport();
     native_viewport_presented = present_d3d11_viewport(
         h, 230, 125, target_width, target_height, guest_frame.width(),
         guest_frame.height(), source_pixels);
    } else if (!session_menu_open_ && renderer_ == 3) {
     release_d3d11_viewport();
     native_viewport_presented = present_d3d12_viewport(
         h, 230, 125, target_width, target_height, guest_frame.width(),
         guest_frame.height(), source_pixels);
    } else {
     release_d3d11_viewport();
     release_d3d12_viewport();
    }
    if (software_preview_width_ != guest_frame.width() ||
        software_preview_height_ != guest_frame.height()) {
     software_preview_ready_ = software_preview_renderer_.initialize(
         guest_frame.width(), guest_frame.height());
     software_preview_width_ = software_preview_ready_ ? guest_frame.width() : 0;
     software_preview_height_ = software_preview_ready_ ? guest_frame.height() : 0;
    }
    std::span<const std::uint32_t> presented_pixels(
        source_pixels.data(), source_pixels.size());
    if (software_preview_ready_ &&
        software_preview_renderer_.present({guest_frame.width(), guest_frame.height(),
                                            presented_pixels})) {
     presented_pixels = software_preview_renderer_.front_buffer();
    } else {
     software_preview_ready_ = false;
     software_preview_width_ = 0;
     software_preview_height_ = 0;
    }
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = static_cast<LONG>(guest_frame.width());
    bitmap.bmiHeader.biHeight = -static_cast<LONG>(guest_frame.height());
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    SetViewportOrgEx(dc, 0, 0, nullptr);
    if (!native_viewport_presented) {
     if (d3d11_viewport_window_) ShowWindow(d3d11_viewport_window_, SW_HIDE);
     if (d3d12_viewport_window_) ShowWindow(d3d12_viewport_window_, SW_HIDE);
     StretchDIBits(dc, 230, 125, target_width, target_height,
         0, 0, static_cast<int>(guest_frame.width()),
         static_cast<int>(guest_frame.height()), presented_pixels.data(), &bitmap,
         DIB_RGB_COLORS, SRCCOPY);
    }
   }
  }
  if ((renderer_ != 1 || session_menu_open_ ||
       game_session_.status() != machine::GameSession::Status::Running) &&
      d3d11_viewport_window_) {
   release_d3d11_viewport();
  }
  if ((renderer_ != 3 || session_menu_open_ ||
       game_session_.status() != machine::GameSession::Status::Running) &&
      d3d12_viewport_window_) {
   release_d3d12_viewport();
  }
  if (osd_enabled_ && game_session_.status() == machine::GameSession::Status::Running) {
   const int saved_dc = SaveDC(dc);
   SetViewportOrgEx(dc, 0, 0, nullptr);
   panel(dc, (std::max)(12, static_cast<int>(r.right) - 292), 12, 280, 166, RGB(12, 20, 30));
   panel(dc, (std::max)(12, static_cast<int>(r.right) - 292), 12, 4, 166, RGB(0, 166, 204));
   const int ox = (std::max)(22, static_cast<int>(r.right) - 278);
   draw_text(dc, ox, 24, L"ONIX360 | DESEMPENHO", RGB(105, 225, 245));
   draw_text(dc, ox, 49, L"FPS: N/D  |  Velocidade: N/D", RGB(238, 245, 255));
   const wchar_t* renderer_names[] = {
    L"Automatico (preview GDI; backend N/D)",
    d3d11_upload_ready_
        ? L"Direct3D 11 (DXGI nativo na XBasedWindow)"
        : L"Direct3D 11 (DXGI indisponivel; fallback GDI)",
    L"Software (preview GDI)",
    d3d12_upload_ready_
        ? L"Direct3D 12 (DXGI nativo na XBasedWindow)"
        : L"Direct3D 12 (DXGI indisponivel; fallback GDI)"
   };
   const int safe_renderer = (renderer_ >= 0 && renderer_ < 4) ? renderer_ : 0;
   draw_text(dc, ox, 74, (std::wstring(L"Renderer: ") + renderer_names[safe_renderer]).c_str(), RGB(190, 205, 220));
   draw_text(dc, ox, 99, (L"Instr/s convidadas: " + (guest_instructions_per_second_ == 0 ? std::wstring(L"N/D") : std::to_wstring(guest_instructions_per_second_))).c_str(), RGB(190, 205, 220));
   draw_text(dc, ox, 124, L"CPU host: N/D  |  GPU: N/D", RGB(190, 205, 220));
   draw_text(dc, ox, 149, L"FPS / velocidade / frame time: N/D", RGB(245, 190, 125));
   RestoreDC(dc, saved_dc);
  }
  if (session_menu_open_) {
   panel(dc, 0, 0, r.right, r.bottom, RGB(5, 9, 16));
   panel(dc, 260, 70, 620, r.bottom - 140, RGB(19, 31, 47));
   panel(dc, 260, 70, 620, 6, RGB(0, 166, 204));
   draw_text(dc, 300, 105, L"MENU DA SESSAO | ONIX360", RGB(245, 250, 255));
   draw_text(dc, 300, 145, L"ESC: voltar | SETAS: navegar | ENTER: selecionar", RGB(135, 190, 215));
   const wchar_t* session_items[] = {L"CONTINUAR", L"SALVAR ESTADO", L"CARREGAR ESTADO", L"CONTROLES", L"GRAFICOS", L"DESEMPENHO", L"COMPATIBILIDADE", L"AUDIO", L"CONFIGURACOES DE EMULACAO", L"ENCERRAR JOGO", L"SAIR DO EMULADOR"};
   for (int i = 0; i < 11; ++i) {
    const int y = 190 + i * 37;
    if (i == session_menu_index_) panel(dc, 290, y - 5, 555, 31, RGB(0, 105, 145));
    draw_text(dc, 315, y, session_items[i], RGB(238, 245, 255));
   }
   std::wstring session_state = L"SEM JOGO ATIVO";
   if (game_session_.status() == machine::GameSession::Status::Running) {
    session_state = game_session_.is_paused() ? L"SESSAO PAUSADA" : L"JOGO EM EXECUCAO";
    if (!active_game_path_.empty())
     session_state += L" | " + active_game_path_.stem().wstring();
   }
   draw_text(dc, 300, r.bottom - 105, session_state.c_str(),
       game_session_.status() != machine::GameSession::Status::Running
           ? RGB(245, 190, 125)
           : (game_session_.is_paused() ? RGB(245, 190, 95) : RGB(105, 220, 155)));
   draw_text(dc, 300, r.bottom - 78,
       L"Salvar/carregar estado e encerrar jogo dependem de uma sessao ativa.",
       RGB(175, 195, 215));
  }
  SelectObject(dc, old);
  DeleteObject(title);
  DeleteObject(normal);
  DeleteObject(small_font);
  EndPaint(h, &ps);
 }

 machine::GameSession game_session_{};
 gpu::SoftwareRendererBackend software_preview_renderer_{};
 gpu::Direct3D11RendererBackend d3d11_upload_renderer_{};
  gpu::Direct3D12RendererBackend d3d12_upload_renderer_{};
 HWND d3d11_viewport_window_{nullptr};
  HWND d3d12_viewport_window_{nullptr};
 std::uint32_t d3d11_upload_width_{0};
 std::uint32_t d3d11_upload_height_{0};
 bool d3d11_upload_ready_{false};
  std::uint32_t d3d12_upload_width_{0};
  std::uint32_t d3d12_upload_height_{0};
  bool d3d12_upload_ready_{false};
 std::uint32_t software_preview_width_{0};
 std::uint32_t software_preview_height_{0};
 bool software_preview_ready_{false};
 std::uint64_t last_guest_present_count_{0};
  input::XInputBackend controller_backend_{};
 input::ControllerMapping controller_mapping_{};
 input::XInputBackend::ActionStates previous_controller_actions_{};
 bool previous_analog_left_ = false;
 bool previous_analog_right_ = false;
 bool previous_analog_up_ = false;
 bool previous_analog_down_ = false;
 bool session_menu_open_ = false;
 bool session_menu_paused_game_ = false;
 int session_menu_index_ = 0;
 int selected_nav_ = 0;
 int selected_settings_page_ = 0;
 int selected_controller_action_ = 0;
 int performance_preset_ = 1;
 int resolution_scale_ = 1;
 int vsync_ = 1;
 int renderer_ = 0;
 int cpu_mode_ = 0;
 int audio_latency_ = 1;
 int compatibility_profile_ = 0;
 int controller_deadzone_ = 2;
 bool logging_enabled_ = false;
 bool osd_enabled_ = true;
 std::chrono::steady_clock::time_point telemetry_window_start_{};
 std::uint64_t telemetry_instruction_count_ = 0;
 std::uint64_t guest_instructions_per_second_ = 0;
 int selected_slot_ = -1;
 std::array<std::wstring, state::StateSlots::kSlotCount> slot_labels_{};
 std::wstring slot_message_;
 std::wstring xex_message_;
 std::wstring emulation_status_;
 std::filesystem::path selected_game_path_;
 std::filesystem::path active_game_path_;
 FavoritesStore favorites_store_{std::filesystem::path{}};
 covers::CoverLibrary cover_library_{std::filesystem::path{}};
 std::vector<std::filesystem::path> favorites_;
 int selected_favorite_ = -1;
 std::string library_filter_;
 std::size_t library_page_ = 0;
 int library_sort_ = 0;
 int library_format_filter_ = 0;
 bool favorites_only_ = false;
 std::wstring clock_time_;
 std::wstring clock_date_;
 std::filesystem::path rom_root_;
 std::filesystem::path content_root_;
 std::filesystem::path settings_path_;
 GameProfileStore game_profiles_store_{std::filesystem::path{}};
 GameProfileStore::Profiles game_profiles_{};
 Settings global_settings_{};
 int cpu_clock_percent_ = 100;
 int target_fps_ = 60;
 int frame_skip_ = 0;
 int cpu_cycle_skip_ = 0;
 bool frame_limiter_ = true;
 std::vector<storage::GameFile> games_;
 std::vector<std::filesystem::path> usb_roots_;
 std::vector<storage::ContentEntry> content_entries_;
 state::StateSlots state_slots_{std::filesystem::path{}};
 ULONG_PTR gdiplus_token_ = 0;
 HINSTANCE instance_{};
};
}
#endif
