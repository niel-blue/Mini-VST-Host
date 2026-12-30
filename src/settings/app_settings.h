#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace solo::settings {

enum class AudioBackend {
  kWasapi,
  kAsio,
};

struct StoredPluginState {
  std::string path;
  std::string class_id;
  std::vector<std::uint8_t> component;
  std::vector<std::uint8_t> controller;
  float output_gain_db = 0.0f;
};

struct StoredChainPlugin : StoredPluginState {
  bool bypass = false;
  bool mix = false;
};

struct AppSettings {
  static constexpr std::int32_t kCurrentConfigVersion = 5;
  static constexpr std::int32_t kMinimumWindowWidth = 300;
  static constexpr std::int32_t kMinimumWindowHeight = 120;
  static constexpr std::int32_t kDefaultWindowWidth = 300;
  static constexpr std::int32_t kDefaultWindowHeight = 190;

  std::int32_t config_version = kCurrentConfigVersion;
  bool auto_load_last_plugin = true;
  bool light_theme = false;

  std::string plugin_path;
  std::string plugin_class_id;

  AudioBackend backend = AudioBackend::kWasapi;
  double sample_rate = 48000.0;
  std::int32_t buffer_size = 256;

  std::string wasapi_input_device_id;
  std::string wasapi_output_device_id;
  bool external_output_enabled = false;
  std::string external_output_device_id;

  std::string asio_driver_id;
  std::string asio_driver_name;
  std::int32_t asio_input_left = 0;
  std::int32_t asio_input_right = 1;
  std::int32_t asio_output_left = 0;
  std::int32_t asio_output_right = 1;

  std::int32_t window_x = -1;
  std::int32_t window_y = -1;
  std::int32_t solo_window_width = kDefaultWindowWidth;
  std::int32_t solo_window_height = kDefaultWindowHeight;
  std::int32_t multi_window_width = kDefaultWindowWidth;
  std::int32_t multi_window_height = kDefaultWindowHeight;

  bool multi_mode = true;
  std::vector<std::string> plugin_folders;
  std::vector<StoredChainPlugin> chain_plugins;
  std::vector<StoredPluginState> plugin_states;
};

}  // namespace solo::settings
