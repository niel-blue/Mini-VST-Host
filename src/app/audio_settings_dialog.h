#pragma once

#include <Windows.h>

#include <filesystem>
#include <string>
#include <vector>

#include "audio/asio_driver_registry.h"
#include "audio/asio_driver_probe.h"
#include "audio/audio_device_registry.h"
#include "settings/app_settings.h"

namespace solo::app {

// Modal, resource-free Win32 dialog for selecting the persisted audio route.
// Device enumeration is performed before the dialog is shown; no audio
// backend is opened by this class. ASIO channel capabilities remain a start
// time concern because querying them requires opening the selected driver.
class AudioSettingsDialog final {
 public:
  AudioSettingsDialog(HWND owner, HINSTANCE instance,
                      solo::settings::AppSettings& settings);

  AudioSettingsDialog(const AudioSettingsDialog&) = delete;
  auto operator=(const AudioSettingsDialog&) -> AudioSettingsDialog& = delete;

  auto Show() -> bool;

 private:
  static INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wparam,
                                     LPARAM lparam);

  auto Initialize(HWND dialog) -> bool;
  void PopulateDevices();
  void PopulateDrivers();
  void PopulateFormats();
  void PopulateWasapiFormats();
  void RefreshAsioCapabilities(HWND dialog);
  void PopulateAsioChannels();
  void PopulateAsioFormats();
  void UpdateEnabledState();
  auto Accept() -> bool;
  void SetControlFont(HWND control) const;
  auto AddLabel(HWND dialog, const wchar_t* text, int x, int y, int width,
                int height) -> HWND;
  auto AddCombo(HWND dialog, int id, int x, int y, int width, int height)
      -> HWND;

  HWND owner_ = nullptr;
  HINSTANCE instance_ = nullptr;
  solo::settings::AppSettings& settings_;
  solo::audio::AudioDeviceRegistry device_registry_;
  solo::audio::AsioDriverRegistry asio_registry_;
  std::vector<solo::audio::AudioDeviceInfo> input_devices_;
  std::vector<solo::audio::AudioDeviceInfo> output_devices_;
  std::vector<solo::audio::AsioDriverInfo> asio_drivers_;
  solo::audio::AsioDriverCapabilities asio_capabilities_;
  std::string device_enumeration_error_;
  std::string asio_enumeration_error_;

  HWND backend_combo_ = nullptr;
  HWND input_combo_ = nullptr;
  HWND output_combo_ = nullptr;
  HWND external_output_combo_ = nullptr;
  HWND asio_driver_combo_ = nullptr;
  HWND input_left_combo_ = nullptr;
  HWND input_right_combo_ = nullptr;
  HWND output_left_combo_ = nullptr;
  HWND output_right_combo_ = nullptr;
  HWND sample_rate_combo_ = nullptr;
  HWND buffer_size_combo_ = nullptr;
  HWND asio_hint_ = nullptr;
  bool accepted_ = false;
};

}  // namespace solo::app
