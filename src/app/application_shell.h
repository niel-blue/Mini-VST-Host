#pragma once

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "audio/mode_processor.h"

#include "app/audio_settings_dialog.h"
#include "app/plugin_library.h"
#include "audio/audio_device_registry.h"
#include "audio/audio_engine.h"
#include "plugin/plugin_host.h"
#include "settings/config_store.h"

namespace solo::app {

class ApplicationShell final {
 public:
  ApplicationShell() = default;
  ~ApplicationShell();

  ApplicationShell(const ApplicationShell&) = delete;
  auto operator=(const ApplicationShell&) -> ApplicationShell& = delete;

  auto Run(HINSTANCE instance, int show_command) -> int;

 private:
  static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                     WPARAM wparam, LPARAM lparam);
  auto CreateMainWindow(HINSTANCE instance, int show_command) -> bool;
  auto OpenPlugin() -> bool;
  auto OpenMultiPlugin() -> bool;
  void SwitchMode();
  void SetLightTheme(bool light, bool persist = true);
  void RefreshChain();
  void SaveChain(bool persist = true);
  void LoadChain();
  void DrawChain(HDC dc, const RECT& client);
  void HandleChainClick(POINT point);
  void SetEditorGain(HWND editor, float db);
  void PersistEditorGain(HWND editor);
  void MoveChainPlugin(size_t from, size_t to);
  void RemoveChainPlugin(size_t index);
  void ClearPendingChainRemoval();
  static LRESULT CALLBACK EditorWindowProc(HWND, UINT, WPARAM, LPARAM);
  auto LoadSavedPlugin() -> bool;
  auto LoadStoredPluginState(
      const std::filesystem::path& plugin_path,
      const std::string& class_id) -> std::optional<solo::plugin::PluginState>;
  auto SaveCurrentPluginState(bool persist = true) -> bool;
  void ClosePlugin();
  auto StartAudio() -> bool;
  auto ConfigureAudio() -> bool;
  auto OpenAsioControlPanel() -> bool;
  void StopAudio();
  void PollAudioHealth();
  auto PersistConfig(std::string& error) -> bool;
  void RememberWindowGeometry();
  void ResetEmptyWindowSize();
  void SaveSettings();
  void SetStatus(const std::string& message) const;
  void UpdateWindowTitle();
  void ShowError(const std::string& message) const;
  void DestroyWindowResources() noexcept;
  void LayoutChildren();
  void ShowHeaderMenu(HMENU menu, HWND anchor);
  auto DrawHeaderButton(const DRAWITEMSTRUCT& draw_item) -> bool;
  void SetPluginWindowFixed(bool fixed);
  void ResizeWindowToPlugin();
  void ResizeWindowToClient(LONG width, LONG height);
  void ResizeWindowToVisibleWidth(LONG width, LONG height);

  HINSTANCE instance_ = nullptr;
  HWND window_ = nullptr;
  HWND menu_button_ = nullptr;
  HWND power_button_ = nullptr;
  HWND minimize_button_ = nullptr;
  HWND maximize_button_ = nullptr;
  HWND close_button_ = nullptr;
  HFONT header_font_ = nullptr;
  HFONT header_mode_font_ = nullptr;
  HFONT header_title_font_ = nullptr;
  HMENU main_menu_ = nullptr;
  HMENU theme_menu_ = nullptr; // Owned by main_menu_.
  std::unique_ptr<solo::plugin::PluginHost> plugin_host_;
  std::unique_ptr<solo::audio::AudioEngine> audio_engine_;
  solo::audio::ModeProcessor mode_processor_;
  struct ChainEntry {
    std::unique_ptr<solo::plugin::PluginHost> host;
    HWND editor = nullptr;
    bool bypass = false;
    bool mix = false;
    float output_gain_db = 0.0f;
    std::optional<std::size_t> settings_index;
  };
  std::vector<ChainEntry> chain_;
  bool multi_mode_ = false;
  int chain_scroll_ = 0;
  int drag_index_ = -1;
  int pending_chain_remove_index_ = -1;
  bool drag_audio_was_running_ = false;
  HWND mode_button_ = nullptr;
  solo::audio::AudioDeviceRegistry audio_devices_;
  PluginLibrary plugin_library_;
  solo::settings::ConfigStore config_store_;
  solo::settings::AppSettings settings_;
  bool has_saved_window_geometry_ = false;
  bool user_resized_window_ = false;
  std::atomic<Steinberg::int32> pending_restart_flags_ = 0;
  bool plugin_window_fixed_ = false;
  std::string config_warning_;
  friend struct ApplicationShellThemeTest;
};

}  // namespace solo::app
