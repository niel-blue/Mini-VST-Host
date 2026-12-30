#include "settings/config_store.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <locale>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <Windows.h>

namespace solo::settings {
namespace {

using KeyValues = std::unordered_map<std::string, std::string>;
using Sections = std::unordered_map<std::string, KeyValues>;
constexpr std::size_t kMaximumStoredStateBytes = 64U * 1024U * 1024U;
constexpr std::uint64_t kMaximumCombinedStateBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::uintmax_t kMaximumConfigBytes =
    static_cast<std::uintmax_t>(kMaximumCombinedStateBytes) * 2U +
    4U * 1024U * 1024U;

auto IsValidUtf8(const std::string& text) -> bool {
  const auto continuation = [](const unsigned char byte) {
    return (byte & 0xC0U) == 0x80U;
  };
  for (std::size_t index = 0; index < text.size();) {
    const auto first = static_cast<unsigned char>(text[index]);
    if (first <= 0x7FU) {
      ++index;
      continue;
    }
    if (first >= 0xC2U && first <= 0xDFU) {
      if (index + 1 >= text.size() ||
          !continuation(static_cast<unsigned char>(text[index + 1]))) {
        return false;
      }
      index += 2;
      continue;
    }
    if (first == 0xE0U) {
      if (index + 2 >= text.size()) {
        return false;
      }
      const auto second = static_cast<unsigned char>(text[index + 1]);
      if (second < 0xA0U || second > 0xBFU ||
          !continuation(static_cast<unsigned char>(text[index + 2]))) {
        return false;
      }
      index += 3;
      continue;
    }
    if ((first >= 0xE1U && first <= 0xECU) ||
        (first >= 0xEEU && first <= 0xEFU)) {
      if (index + 2 >= text.size() ||
          !continuation(static_cast<unsigned char>(text[index + 1])) ||
          !continuation(static_cast<unsigned char>(text[index + 2]))) {
        return false;
      }
      index += 3;
      continue;
    }
    if (first == 0xEDU) {
      if (index + 2 >= text.size()) {
        return false;
      }
      const auto second = static_cast<unsigned char>(text[index + 1]);
      if (second < 0x80U || second > 0x9FU ||
          !continuation(static_cast<unsigned char>(text[index + 2]))) {
        return false;
      }
      index += 3;
      continue;
    }
    if (first == 0xF0U) {
      if (index + 3 >= text.size()) {
        return false;
      }
      const auto second = static_cast<unsigned char>(text[index + 1]);
      if (second < 0x90U || second > 0xBFU ||
          !continuation(static_cast<unsigned char>(text[index + 2])) ||
          !continuation(static_cast<unsigned char>(text[index + 3]))) {
        return false;
      }
      index += 4;
      continue;
    }
    if (first >= 0xF1U && first <= 0xF3U) {
      if (index + 3 >= text.size() ||
          !continuation(static_cast<unsigned char>(text[index + 1])) ||
          !continuation(static_cast<unsigned char>(text[index + 2])) ||
          !continuation(static_cast<unsigned char>(text[index + 3]))) {
        return false;
      }
      index += 4;
      continue;
    }
    if (first == 0xF4U) {
      if (index + 3 >= text.size()) {
        return false;
      }
      const auto second = static_cast<unsigned char>(text[index + 1]);
      if (second < 0x80U || second > 0x8FU ||
          !continuation(static_cast<unsigned char>(text[index + 2])) ||
          !continuation(static_cast<unsigned char>(text[index + 3]))) {
        return false;
      }
      index += 4;
      continue;
    }
    return false;
  }
  return true;
}

auto IsSafeIniValue(const std::string& value) -> bool {
  return IsValidUtf8(value) && value.find('\0') == std::string::npos &&
         value.find_first_of("\r\n") == std::string::npos;
}

auto Trim(std::string value) -> std::string {
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string::npos) {
    return {};
  }
  const auto last = value.find_last_not_of(" \t");
  return value.substr(first, last - first + 1);
}

auto PathText(const std::filesystem::path& path) -> std::string {
  const auto utf8 = path.u8string();
  return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

auto Base64Value(const char character) -> int {
  if (character >= 'A' && character <= 'Z') return character - 'A';
  if (character >= 'a' && character <= 'z') return character - 'a' + 26;
  if (character >= '0' && character <= '9') return character - '0' + 52;
  if (character == '+') return 62;
  if (character == '/') return 63;
  return -1;
}

auto DecodeBase64(const std::string& text, std::vector<std::uint8_t>& data,
                  std::uint64_t& combined_size, std::string& error) -> bool {
  if (text.size() % 4U != 0U) {
    error = "The saved VST state is not valid Base64 data.";
    return false;
  }
  const std::size_t padding = text.ends_with("==") ? 2U
      : (!text.empty() && text.back() == '=' ? 1U : 0U);
  const std::size_t decoded_size = (text.size() / 4U) * 3U - padding;
  if (decoded_size > kMaximumStoredStateBytes ||
      combined_size > kMaximumCombinedStateBytes - decoded_size) {
    error = "The saved VST state exceeds the supported size limit.";
    return false;
  }

  data.clear();
  data.reserve(decoded_size);
  for (std::size_t offset = 0; offset < text.size(); offset += 4U) {
    const bool final_group = offset + 4U == text.size();
    const char c0 = text[offset];
    const char c1 = text[offset + 1U];
    const char c2 = text[offset + 2U];
    const char c3 = text[offset + 3U];
    const int v0 = Base64Value(c0);
    const int v1 = Base64Value(c1);
    const int v2 = c2 == '=' ? 0 : Base64Value(c2);
    const int v3 = c3 == '=' ? 0 : Base64Value(c3);
    if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0 ||
        (!final_group && (c2 == '=' || c3 == '=')) ||
        (c2 == '=' && c3 != '=') ||
        (c2 == '=' && (v1 & 0x0F) != 0) ||
        (c3 == '=' && c2 != '=' && (v2 & 0x03) != 0)) {
      error = "The saved VST state is not valid Base64 data.";
      data.clear();
      return false;
    }
    data.push_back(static_cast<std::uint8_t>((v0 << 2) | (v1 >> 4)));
    if (c2 != '=') {
      data.push_back(static_cast<std::uint8_t>((v1 << 4) | (v2 >> 2)));
    }
    if (c3 != '=') {
      data.push_back(static_cast<std::uint8_t>((v2 << 6) | v3));
    }
  }
  combined_size += decoded_size;
  return data.size() == decoded_size;
}

void WriteBase64(std::ostream& output, const std::vector<std::uint8_t>& data) {
  constexpr char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  constexpr std::size_t kOutputBufferSize = 64U * 1024U;
  constexpr std::size_t kInputChunkSize = (kOutputBufferSize / 4U) * 3U;
  std::array<char, kOutputBufferSize> encoded{};
  for (std::size_t offset = 0; offset < data.size();) {
    const auto count = (std::min)(kInputChunkSize, data.size() - offset);
    const auto end = offset + count;
    std::size_t written = 0;
    for (std::size_t index = offset; index < end; index += 3U) {
      const auto remaining = end - index;
      const std::uint32_t a = data[index];
      const std::uint32_t b = remaining > 1U ? data[index + 1U] : 0U;
      const std::uint32_t c = remaining > 2U ? data[index + 2U] : 0U;
      encoded[written++] = alphabet[a >> 2U];
      encoded[written++] = alphabet[((a & 0x03U) << 4U) | (b >> 4U)];
      encoded[written++] = remaining > 1U
          ? alphabet[((b & 0x0FU) << 2U) | (c >> 6U)] : '=';
      encoded[written++] = remaining > 2U ? alphabet[c & 0x3FU] : '=';
    }
    output.write(encoded.data(), static_cast<std::streamsize>(written));
    offset = end;
  }
}


auto IsIndexedKey(const std::string& key, const std::string& prefix,
                  const std::string& suffix, std::size_t maximum_count)
    -> bool {
  if (!key.starts_with(prefix) || !key.ends_with(suffix) ||
      key.size() <= prefix.size() + suffix.size()) return false;
  const auto digits = std::string_view(key).substr(
      prefix.size(), key.size() - prefix.size() - suffix.size());
  std::size_t index = 0;
  const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(),
                                      index, 10);
  return parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size() &&
         index < maximum_count;
}

auto IsStorageKey(const std::string& key) -> bool {
  if (key == "MultiMode" || key == "PluginFolderCount" ||
      key == "ChainCount" || key == "PluginStateCount") return true;
  if (IsIndexedKey(key, "PluginFolder", "", 64)) return true;
  for (const auto* suffix : {"Path", "ClassId", "Bypass", "Mix",
                             "OutputGainDb", "ComponentState", "ControllerState"}) {
    if (IsIndexedKey(key, "Chain", suffix, 128)) return true;
  }
  for (const auto* suffix : {"Path", "ClassId", "ComponentState",
                             "ControllerState"}) {
    if (IsIndexedKey(key, "PluginState", suffix, 256)) return true;
  }
  return false;
}

auto ParseIni(const std::filesystem::path& path, Sections& sections,
              std::string& error) -> bool {
  std::error_code size_error;
  const auto file_size = std::filesystem::file_size(path, size_error);
  if (size_error || file_size > kMaximumConfigBytes) {
    error = size_error ? "The configuration file size could not be checked: " +
                             PathText(path)
                       : "The configuration file exceeds the supported size limit.";
    return false;
  }
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "The configuration file could not be opened: " + PathText(path);
    return false;
  }
  std::string line;
  std::string current_section;
  std::size_t line_number = 0;
  std::uintmax_t bytes_read = 0;
  while (std::getline(input, line)) {
    ++line_number;
    bytes_read += line.size() + 1U;
    if (bytes_read > kMaximumConfigBytes) {
      error = "The configuration file exceeds the supported size limit.";
      return false;
    }
    if (line_number == 1 && line.size() >= 3 &&
        static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) {
      line.erase(0, 3);
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.find('\0') != std::string::npos || !IsValidUtf8(line)) {
      error = "The configuration file is not valid UTF-8 text.";
      return false;
    }
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos) continue;
    if (first != 0) line.erase(0, first);
    const auto last = line.find_last_not_of(" \t");
    line.resize(last + 1U);
    if (line.front() == ';' || line.front() == '#') continue;
    if (line.front() == '[' && line.back() == ']') {
      current_section = Trim(line.substr(1, line.size() - 2U));
      if (current_section.empty() || sections.contains(current_section)) {
        error = "The configuration contains a duplicate or empty section at line " +
                std::to_string(line_number) + ".";
        return false;
      }
      sections.emplace(current_section, KeyValues{});
      continue;
    }
    if (current_section.empty()) {
      error = "The configuration contains a key before a section at line " +
              std::to_string(line_number) + ".";
      return false;
    }
    const auto separator = line.find('=');
    if (separator == std::string::npos) {
      error = "The configuration contains a malformed entry at line " +
              std::to_string(line_number) + ".";
      return false;
    }
    auto key = Trim(line.substr(0, separator));
    line.erase(0, separator + 1U);
    const auto value_first = line.find_first_not_of(" \t");
    if (value_first == std::string::npos) {
      line.clear();
    } else {
      if (value_first != 0) line.erase(0, value_first);
      line.resize(line.find_last_not_of(" \t") + 1U);
    }
    if (key.empty()) {
      error = "The configuration contains an empty key at line " +
              std::to_string(line_number) + ".";
      return false;
    }
    auto& values = sections.at(current_section);
    if (!values.emplace(std::move(key), std::move(line)).second) {
      error = "The configuration contains a duplicate key at line " +
              std::to_string(line_number) + ".";
      return false;
    }
  }
  if (input.bad()) {
    error = "The configuration file could not be read: " + PathText(path);
    return false;
  }
  return true;
}

auto GetRequired(const Sections& sections, const char* section,
                 const char* key, std::string& error)
    -> const std::string* {
  const auto section_it = sections.find(section);
  if (section_it == sections.end()) {
    error = std::string("The configuration is missing section [") + section +
            "].";
    return nullptr;
  }
  const auto value_it = section_it->second.find(key);
  if (value_it == section_it->second.end()) {
    error = std::string("The configuration is missing ") + section + "." +
            key + ".";
    return nullptr;
  }
  return &value_it->second;
}

auto ParseBool(const std::string& value, bool& result) -> bool {
  if (value == "true") {
    result = true;
    return true;
  }
  if (value == "false") {
    result = false;
    return true;
  }
  return false;
}

auto ParseInt(const std::string& value, std::int32_t& result) -> bool {
  if (value.empty()) {
    return false;
  }
  std::int32_t parsed = 0;
  const auto* begin = value.data();
  const auto* end = begin + value.size();
  const auto conversion = std::from_chars(begin, end, parsed, 10);
  if (conversion.ec != std::errc{} || conversion.ptr != end) {
    return false;
  }
  result = parsed;
  return true;
}

auto ParseDouble(const std::string& value, double& result) -> bool {
  if (value.empty()) {
    return false;
  }
  char* end = nullptr;
  const auto parsed = std::strtod(value.c_str(), &end);
  if (end != value.c_str() + value.size() || !std::isfinite(parsed)) {
    return false;
  }
  result = parsed;
  return true;
}

auto IsClassId(const std::string& value) -> bool {
  if (value.empty()) {
    return true;
  }
  if (value.size() != 32) {
    return false;
  }
  for (const auto character : value) {
    if (!((character >= '0' && character <= '9') ||
          (character >= 'a' && character <= 'f') ||
          (character >= 'A' && character <= 'F'))) {
      return false;
    }
  }
  return true;
}

auto RequireRange(std::int32_t value, std::int32_t minimum,
                  std::int32_t maximum, const char* name,
                  std::string& error) -> bool {
  if (value < minimum || value > maximum) {
    error = std::string("The configuration value is outside the range: ") +
            name + ".";
    return false;
  }
  return true;
}

auto ParseSettings(const Sections& sections, AppSettings& settings,
                   std::string& error) -> bool {
  constexpr const char* required_sections[] = {
      "Application", "Plugin", "Audio", "WASAPI", "ASIO", "Window"};
  for (const auto* section : required_sections) {
    if (!sections.contains(section)) {
      error = std::string("The configuration is missing section [") + section +
              "].";
      return false;
    }
  }
  constexpr std::pair<const char*, const char*> allowed[] = {
      {"Application", "ConfigVersion"},
      {"Application", "AutoLoadLastPlugin"},
      {"Application", "Theme"},
      {"Plugin", "Path"},
      {"Plugin", "ClassId"},
      {"Audio", "Backend"},
      {"Audio", "SampleRate"},
      {"Audio", "BufferSize"},
      {"WASAPI", "InputDeviceId"},
      {"WASAPI", "OutputDeviceId"},
      {"WASAPI", "ExternalOutputEnabled"},
      {"WASAPI", "ExternalOutputDeviceId"},
      {"WASAPI", "InputChannels"},
      {"WASAPI", "StereoToMono"},
      {"ASIO", "DriverId"},
      {"ASIO", "DriverName"},
      {"ASIO", "InputMode"},
      {"ASIO", "InputLeft"},
      {"ASIO", "InputRight"},
      {"ASIO", "OutputMode"},
      {"ASIO", "OutputLeft"},
      {"ASIO", "OutputRight"},
      {"Window", "X"},
      {"Window", "Y"},
      {"Window", "Width"},
      {"Window", "Height"},
      {"Window", "SoloWidth"},
      {"Window", "SoloHeight"},
      {"Window", "MultiWidth"},
      {"Window", "MultiHeight"},
  };
  for (const auto& [section, key] : allowed) {
    if (std::string_view(section) == "Application" && std::string_view(key) == "Theme") continue;
    if (std::string_view(key) == "ExternalOutputEnabled" ||
        std::string_view(key) == "ExternalOutputDeviceId") continue;
    if (std::string_view(section) == "Window" &&
        (std::string_view(key) == "Width" ||
         std::string_view(key) == "Height" ||
         std::string_view(key) == "SoloWidth" ||
         std::string_view(key) == "SoloHeight" ||
         std::string_view(key) == "MultiWidth" ||
         std::string_view(key) == "MultiHeight")) {
      continue;
    }
    if (GetRequired(sections, section, key, error) == nullptr) {
      return false;
    }
  }
  for (const auto& [section, values] : sections) {
    if (section != "Application" && section != "Plugin" &&
        section != "Audio" && section != "WASAPI" && section != "ASIO" &&
        section != "Window" && section != "Storage") {
      error = "The configuration contains an unknown section: [" + section +
              "].";
      return false;
    }
    for (const auto& [key, unused] : values) {
      if (!IsSafeIniValue(unused)) {
        error = "The configuration contains invalid UTF-8 or line breaks in " +
                section + "." + key + ".";
        return false;
      }
      if (section == "Storage") {
        if (!IsStorageKey(key)) {
          error = "The configuration contains an unknown storage key: " + key +
                  ".";
          return false;
        }
        continue;
      }
      const auto known = std::find_if(
          std::begin(allowed), std::end(allowed),
          [&](const auto& entry) { return entry.first == section && entry.second == key; });
      if (known == std::end(allowed)) {
        error = "The configuration contains an unknown key: " + section +
                "." + key + ".";
        return false;
      }
    }
  }

  std::int32_t version = 0;
  if (!ParseInt(*GetRequired(sections, "Application", "ConfigVersion", error),
                version) || version != AppSettings::kCurrentConfigVersion) {
    error = "The configuration version is unsupported.";
    return false;
  }
  bool auto_load = false;
  if (!ParseBool(*GetRequired(sections, "Application", "AutoLoadLastPlugin", error),
                 auto_load)) {
    error = "Application.AutoLoadLastPlugin is invalid.";
    return false;
  }
  const auto& plugin_path =
      *GetRequired(sections, "Plugin", "Path", error);
  const auto& class_id = *GetRequired(sections, "Plugin", "ClassId", error);
  if ((plugin_path.empty() && !class_id.empty()) ||
      (!plugin_path.empty() && !IsClassId(class_id))) {
    error = "Plugin.ClassId is invalid.";
    return false;
  }
  const auto backend = *GetRequired(sections, "Audio", "Backend", error);
  AudioBackend backend_value{};
  if (backend == "WASAPI") {
    backend_value = AudioBackend::kWasapi;
  } else if (backend == "ASIO") {
    backend_value = AudioBackend::kAsio;
  } else {
    error = "Audio.Backend is invalid.";
    return false;
  }
  double sample_rate = 0.0;
  if (!ParseDouble(*GetRequired(sections, "Audio", "SampleRate", error),
                   sample_rate) || sample_rate < 8000.0 ||
      sample_rate > 384000.0) {
    error = "Audio.SampleRate is outside the supported range.";
    return false;
  }
  std::int32_t buffer_size = 0;
  if (!ParseInt(*GetRequired(sections, "Audio", "BufferSize", error),
                buffer_size) ||
      !RequireRange(buffer_size, 1, 4096, "Audio.BufferSize", error)) {
    if (error.empty()) {
      error = "Audio.BufferSize is invalid.";
    }
    return false;
  }
  const auto& input_channels =
      *GetRequired(sections, "WASAPI", "InputChannels", error);
  const auto& stereo_to_mono =
      *GetRequired(sections, "WASAPI", "StereoToMono", error);
  if (input_channels != "Stereo" || stereo_to_mono != "Mix") {
    error = "The saved WASAPI channel mapping is unsupported.";
    return false;
  }
  const auto& input_mode = *GetRequired(sections, "ASIO", "InputMode", error);
  const auto& output_mode = *GetRequired(sections, "ASIO", "OutputMode", error);
  if (input_mode != "Stereo" || output_mode != "Stereo") {
    error = "The saved ASIO channel mapping is unsupported.";
    return false;
  }
  std::int32_t asio_input_left = 0;
  std::int32_t asio_input_right = 0;
  std::int32_t asio_output_left = 0;
  std::int32_t asio_output_right = 0;
  const auto parse_channel = [&](const char* key, std::int32_t& value) {
    return ParseInt(*GetRequired(sections, "ASIO", key, error), value) &&
           RequireRange(value, 0, 128, key, error);
  };
  if (!parse_channel("InputLeft", asio_input_left) ||
      !parse_channel("InputRight", asio_input_right) ||
      !parse_channel("OutputLeft", asio_output_left) ||
      !parse_channel("OutputRight", asio_output_right) ||
      asio_input_left == asio_input_right ||
      asio_output_left == asio_output_right) {
    if (error.empty()) {
      error = "The saved ASIO channels are invalid.";
    }
    return false;
  }
  std::int32_t window_x = 0;
  std::int32_t window_y = 0;
  std::int32_t legacy_window_width = 0;
  std::int32_t legacy_window_height = 0;
  if (!ParseInt(*GetRequired(sections, "Window", "X", error), window_x) ||
      !ParseInt(*GetRequired(sections, "Window", "Y", error), window_y) ||
      !RequireRange(window_x, -1, 100000, "Window.X", error) ||
      !RequireRange(window_y, -1, 100000, "Window.Y", error)) {
    if (error.empty()) {
      error = "The saved window geometry is invalid.";
    }
    return false;
  }

  const auto& window_values = sections.at("Window");
  const bool has_legacy_size = window_values.contains("Width") ||
                               window_values.contains("Height");
  if (has_legacy_size) {
    error = "Configuration must use mode-specific window sizes.";
    return false;
  }
  const auto parse_window_size = [&](const char* key, std::int32_t& value,
                                     const std::int32_t minimum) {
    const auto* value_text = GetRequired(sections, "Window", key, error);
    return value_text != nullptr && ParseInt(*value_text, value) &&
           RequireRange(value, minimum, 10000, key, error);
  };
  if (!parse_window_size("SoloWidth", settings.solo_window_width,
                         AppSettings::kMinimumWindowWidth) ||
      !parse_window_size("SoloHeight", settings.solo_window_height,
                         AppSettings::kMinimumWindowHeight) ||
      !parse_window_size("MultiWidth", settings.multi_window_width,
                         AppSettings::kMinimumWindowWidth) ||
      !parse_window_size("MultiHeight", settings.multi_window_height,
                         AppSettings::kMinimumWindowHeight)) {
    if (error.empty()) error = "The saved mode-specific window size is invalid.";
    return false;
  }

  settings.config_version = version;
  settings.auto_load_last_plugin = auto_load;
  settings.light_theme = false;
  const auto& application = sections.at("Application");
  if (const auto theme = application.find("Theme"); theme != application.end()) {
    if (theme->second != "Dark" && theme->second != "Light") {
      error = "Application.Theme must be Dark or Light.";
      return false;
    }
    settings.light_theme = theme->second == "Light";
  }
  settings.plugin_path = plugin_path;
  settings.plugin_class_id = class_id;
  settings.backend = backend_value;
  settings.sample_rate = sample_rate;
  settings.buffer_size = buffer_size;
  settings.wasapi_input_device_id =
      *GetRequired(sections, "WASAPI", "InputDeviceId", error);
  settings.wasapi_output_device_id =
      *GetRequired(sections, "WASAPI", "OutputDeviceId", error);
  settings.external_output_enabled = false;
  settings.external_output_device_id.clear();
  const auto& wasapi_values = sections.at("WASAPI");
  if (const auto it = wasapi_values.find("ExternalOutputEnabled"); it != wasapi_values.end()) {
    if (!ParseBool(it->second, settings.external_output_enabled)) {
      error = "Invalid external output enable flag.";
      return false;
    }
  }
  if (const auto it = wasapi_values.find("ExternalOutputDeviceId"); it != wasapi_values.end()) {
    settings.external_output_device_id = it->second;
  }
  settings.asio_driver_id = *GetRequired(sections, "ASIO", "DriverId", error);
  settings.asio_driver_name =
      *GetRequired(sections, "ASIO", "DriverName", error);
  settings.asio_input_left = asio_input_left;
  settings.asio_input_right = asio_input_right;
  settings.asio_output_left = asio_output_left;
  settings.asio_output_right = asio_output_right;
  settings.window_x = window_x;
  settings.window_y = window_y;
  settings.plugin_folders.clear();
  settings.chain_plugins.clear();
  settings.plugin_states.clear();
  settings.multi_mode = false;

  if (!sections.contains("Storage")) {
    error = "The configuration is missing section [Storage].";
    return false;
  }
  const auto required_storage = [&](const std::string& key) {
    const auto* value = GetRequired(sections, "Storage", key.c_str(), error);
    if (value == nullptr) error = "The configuration is missing Storage." + key + ".";
    return value;
  };
  std::unordered_set<std::string> expected_storage_keys = {
      "MultiMode", "PluginFolderCount", "ChainCount", "PluginStateCount"};
  bool multi_mode = false;
  const auto* multi_mode_text = required_storage("MultiMode");
  if (multi_mode_text == nullptr || !ParseBool(*multi_mode_text, multi_mode)) {
    error = "Storage.MultiMode is invalid.";
    return false;
  }
  settings.multi_mode = multi_mode;
  const auto parse_count = [&](const char* name, std::int32_t maximum,
                               std::int32_t& count) {
    const auto* value = required_storage(name);
    if (value == nullptr || !ParseInt(*value, count) || count < 0 ||
        count > maximum) {
      error = std::string("Storage.") + name + " is outside the supported range.";
      return false;
    }
    return true;
  };
  std::int32_t folder_count = 0;
  std::int32_t chain_count = 0;
  std::int32_t plugin_state_count = 0;
  if (!parse_count("PluginFolderCount", 64, folder_count) ||
      !parse_count("ChainCount", 128, chain_count) ||
      !parse_count("PluginStateCount", 256, plugin_state_count)) return false;

  const auto add_expected = [&](const std::string& key) {
    expected_storage_keys.insert(key);
    return required_storage(key);
  };
  for (std::int32_t i = 0; i < folder_count; ++i) {
    const auto key = "PluginFolder" + std::to_string(i);
    const auto* value = add_expected(key);
    if (value == nullptr || value->empty() || !IsSafeIniValue(*value)) {
      error = "Storage." + key + " is invalid.";
      return false;
    }
    settings.plugin_folders.push_back(*value);
  }

  std::uint64_t total_state_bytes = 0;
  const auto parse_state = [&](const std::string& prefix,
                               StoredPluginState& state,
                               bool chain_entry) {
    const auto* path = add_expected(prefix + "Path");
    const auto* class_id = add_expected(prefix + "ClassId");
    if (path == nullptr || class_id == nullptr || path->empty() || class_id->empty() ||
        !IsClassId(*class_id)) {
      error = "A saved VST3 identity in Storage is invalid.";
      return false;
    }
    state.path = *path;
    state.class_id = *class_id;
    const auto* component = add_expected(prefix + "ComponentState");
    const auto* controller = add_expected(prefix + "ControllerState");
    if (component == nullptr || controller == nullptr ||
        !DecodeBase64(*component, state.component, total_state_bytes, error) ||
        !DecodeBase64(*controller, state.controller, total_state_bytes, error)) {
      return false;
    }
    if (chain_entry) {
      const auto* bypass = add_expected(prefix + "Bypass");
      bool parsed_bypass = false;
      if (bypass == nullptr || !ParseBool(*bypass, parsed_bypass)) {
        error = "A saved chain bypass value in Storage is invalid.";
        return false;
      }
      auto& entry = static_cast<StoredChainPlugin&>(state);
      entry.bypass = parsed_bypass;
      double gain = 0.0;
      const auto* gain_text = add_expected(prefix + "OutputGainDb");
      if (gain_text == nullptr || !ParseDouble(*gain_text, gain) ||
          gain < -10.0 || gain > 10.0) {
        error = "A saved chain output gain is invalid.";
        return false;
      }
      entry.output_gain_db = static_cast<float>(gain);
      bool parsed_mix = false;
      const auto* mix_text = add_expected(prefix + "Mix");
      if (mix_text == nullptr || !ParseBool(*mix_text, parsed_mix)) {
        error = "Invalid saved chain mix mode.";
        return false;
      }
      entry.mix = parsed_mix;
    }
    return true;
  };
  for (std::int32_t i = 0; i < chain_count; ++i) {
    StoredChainPlugin entry;
    if (!parse_state("Chain" + std::to_string(i), entry, true)) return false;
    settings.chain_plugins.push_back(std::move(entry));
  }
  for (std::int32_t i = 0; i < plugin_state_count; ++i) {
    StoredPluginState state;
    if (!parse_state("PluginState" + std::to_string(i), state, false)) return false;
    settings.plugin_states.push_back(std::move(state));
  }
  const auto& storage_values = sections.at("Storage");
  if (storage_values.size() != expected_storage_keys.size() ||
      std::any_of(storage_values.begin(), storage_values.end(),
                  [&](const auto& entry) {
                    return !expected_storage_keys.contains(entry.first);
                  })) {
    error = "The Storage section contains keys outside its declared item counts.";
    return false;
  }
  return true;
}

auto BackendText(AudioBackend backend) -> const char* {
  return backend == AudioBackend::kAsio ? "ASIO" : "WASAPI";
}

}  // namespace

ConfigStore::ConfigStore(std::filesystem::path path)
    : path_() {
  SetPath(std::move(path));
}

void ConfigStore::SetPath(std::filesystem::path path) {
  path_ = path.empty() ? std::filesystem::current_path() / "MiniVstHost.cfg"
                       : std::move(path);
}

auto ConfigStore::Load(AppSettings& settings) const -> ConfigLoadResult {
  std::error_code status_error;
  if (!std::filesystem::exists(path_, status_error)) {
    if (status_error) {
      return {.status = ConfigLoadStatus::kInvalid,
              .error = "The configuration path could not be checked: " +
                       PathText(path_)};
    }
    return {.status = ConfigLoadStatus::kMissing};
  }
  Sections sections;
  std::string error;
  if (!ParseIni(path_, sections, error)) {
    return {.status = ConfigLoadStatus::kInvalid, .error = std::move(error)};
  }
  AppSettings parsed;
  if (!ParseSettings(sections, parsed, error)) {
    return {.status = ConfigLoadStatus::kInvalid, .error = std::move(error)};
  }
  sections.clear();
  settings = std::move(parsed);
  return {.status = ConfigLoadStatus::kLoaded};
}

auto ConfigStore::Save(AppSettings& settings, std::string& error) const
    -> bool {
  error.clear();
  const bool plugin_identity_valid = settings.plugin_path.empty()
      ? settings.plugin_class_id.empty() : IsClassId(settings.plugin_class_id);
  if (settings.config_version != AppSettings::kCurrentConfigVersion ||
      !std::isfinite(settings.sample_rate) || settings.sample_rate < 8000.0 ||
      settings.sample_rate > 384000.0 || settings.buffer_size < 1 ||
      settings.buffer_size > 4096 || settings.plugin_class_id.size() > 32 ||
      !plugin_identity_valid || settings.asio_input_left < 0 ||
      settings.asio_input_right < 0 || settings.asio_output_left < 0 ||
      settings.asio_output_right < 0 ||
      settings.asio_input_left > 128 || settings.asio_input_right > 128 ||
      settings.asio_output_left > 128 || settings.asio_output_right > 128 ||
      settings.asio_input_left == settings.asio_input_right ||
      settings.asio_output_left == settings.asio_output_right ||
      settings.window_x < -1 || settings.window_x > 100000 ||
      settings.window_y < -1 || settings.window_y > 100000 ||
      settings.solo_window_width < AppSettings::kMinimumWindowWidth ||
      settings.solo_window_width > 10000 ||
      settings.solo_window_height < AppSettings::kMinimumWindowHeight ||
      settings.solo_window_height > 10000 ||
      settings.multi_window_width < AppSettings::kMinimumWindowWidth ||
      settings.multi_window_width > 10000 ||
      settings.multi_window_height < AppSettings::kMinimumWindowHeight ||
      settings.multi_window_height > 10000) {
    error = "The application settings are invalid and were not saved.";
    return false;
  }
  if (settings.plugin_folders.size() > 64 ||
      settings.chain_plugins.size() > 128 || settings.plugin_states.size() > 256) {
    error = "The saved plugin folders or plugin count exceeds the supported limit.";
    return false;
  }

  std::uint64_t total_state_bytes = 0;
  const auto valid_state = [&](const StoredPluginState& state) {
    if (state.path.empty() || !IsSafeIniValue(state.path) ||
        state.class_id.empty() || !IsClassId(state.class_id) ||
        !std::isfinite(state.output_gain_db) || state.output_gain_db < -10.0f ||
        state.output_gain_db > 10.0f ||
        state.component.size() > kMaximumStoredStateBytes ||
        state.controller.size() > kMaximumStoredStateBytes) return false;
    const auto state_bytes = static_cast<std::uint64_t>(state.component.size()) +
                             static_cast<std::uint64_t>(state.controller.size());
    if (state_bytes > kMaximumCombinedStateBytes ||
        total_state_bytes > kMaximumCombinedStateBytes - state_bytes) return false;
    total_state_bytes += state_bytes;
    return true;
  };
  for (const auto& folder : settings.plugin_folders) {
    if (folder.empty() || !IsSafeIniValue(folder)) {
      error = "A saved plugin folder path is invalid.";
      return false;
    }
  }
  for (const auto& entry : settings.chain_plugins) {
    if (!valid_state(entry)) {
      error = "A saved chain plugin identity or state is invalid or too large.";
      return false;
    }
  }
  for (const auto& state : settings.plugin_states) {
    if (!valid_state(state)) {
      error = "A saved plugin identity or state is invalid or too large.";
      return false;
    }
  }
  if (!IsSafeIniValue(settings.plugin_path) ||
      !IsSafeIniValue(settings.plugin_class_id) ||
      !IsSafeIniValue(settings.wasapi_input_device_id) ||
      !IsSafeIniValue(settings.wasapi_output_device_id) ||
      !IsSafeIniValue(settings.external_output_device_id) ||
      !IsSafeIniValue(settings.asio_driver_id) ||
      !IsSafeIniValue(settings.asio_driver_name)) {
    error = "The application settings contain invalid UTF-8 or line breaks.";
    return false;
  }

  auto temporary_path = path_;
  temporary_path += L".tmp.";
  temporary_path += std::to_wstring(GetCurrentProcessId());
  temporary_path += L".";
  temporary_path += std::to_wstring(GetTickCount64());
  std::ofstream output(temporary_path, std::ios::binary | std::ios::trunc);
  if (!output) {
    error = "The temporary configuration file could not be opened: " +
            PathText(temporary_path);
    return false;
  }
  output.imbue(std::locale::classic());
  output << "[Application]\n"
         << "ConfigVersion=" << settings.config_version << "\n"
         << "Theme=" << (settings.light_theme ? "Light" : "Dark") << "\n"
         << "AutoLoadLastPlugin="
         << (settings.auto_load_last_plugin ? "true" : "false") << "\n\n"
         << "[Plugin]\n"
         << "Path=" << settings.plugin_path << "\n"
         << "ClassId=" << settings.plugin_class_id << "\n\n"
         << "[Audio]\n"
         << "Backend=" << BackendText(settings.backend) << "\n"
         << "SampleRate=" << settings.sample_rate << "\n"
         << "BufferSize=" << settings.buffer_size << "\n\n"
         << "[WASAPI]\n"
         << "InputDeviceId=" << settings.wasapi_input_device_id << "\n"
         << "OutputDeviceId=" << settings.wasapi_output_device_id << "\n"
         << "ExternalOutputEnabled=" << (settings.external_output_enabled ? "true" : "false") << "\n"
         << "ExternalOutputDeviceId=" << settings.external_output_device_id << "\n"
         << "InputChannels=Stereo\n"
         << "StereoToMono=Mix\n\n"
         << "[ASIO]\n"
         << "DriverId=" << settings.asio_driver_id << "\n"
         << "DriverName=" << settings.asio_driver_name << "\n"
         << "InputMode=Stereo\n"
         << "InputLeft=" << settings.asio_input_left << "\n"
         << "InputRight=" << settings.asio_input_right << "\n"
         << "OutputMode=Stereo\n"
         << "OutputLeft=" << settings.asio_output_left << "\n"
         << "OutputRight=" << settings.asio_output_right << "\n\n"
         << "[Window]\n"
         << "X=" << settings.window_x << "\n"
         << "Y=" << settings.window_y << "\n"
         << "SoloWidth=" << settings.solo_window_width << "\n"
         << "SoloHeight=" << settings.solo_window_height << "\n"
         << "MultiWidth=" << settings.multi_window_width << "\n"
         << "MultiHeight=" << settings.multi_window_height << "\n\n"
         << "[Storage]\n"
         << "MultiMode=" << (settings.multi_mode ? "true" : "false") << "\n"
         << "PluginFolderCount=" << settings.plugin_folders.size() << "\n";
  for (std::size_t i = 0; i < settings.plugin_folders.size(); ++i) {
    output << "PluginFolder" << i << '=' << settings.plugin_folders[i] << "\n";
  }
  output << "ChainCount=" << settings.chain_plugins.size() << "\n";
  for (std::size_t i = 0; i < settings.chain_plugins.size(); ++i) {
    const auto& entry = settings.chain_plugins[i];
    const auto prefix = "Chain" + std::to_string(i);
    output << prefix << "Path=" << entry.path << "\n"
           << prefix << "ClassId=" << entry.class_id << "\n"
           << prefix << "Bypass=" << (entry.bypass ? "true" : "false") << "\n"
           << prefix << "Mix=" << (entry.mix ? "true" : "false") << "\n"
           << prefix << "OutputGainDb=" << entry.output_gain_db << "\n"
           << prefix << "ComponentState=";
    WriteBase64(output, entry.component);
    output << "\n" << prefix << "ControllerState=";
    WriteBase64(output, entry.controller);
    output << "\n";
  }
  output << "PluginStateCount=" << settings.plugin_states.size() << "\n";
  for (std::size_t i = 0; i < settings.plugin_states.size(); ++i) {
    const auto& state = settings.plugin_states[i];
    const auto prefix = "PluginState" + std::to_string(i);
    output << prefix << "Path=" << state.path << "\n"
           << prefix << "ClassId=" << state.class_id << "\n"
           << prefix << "ComponentState=";
    WriteBase64(output, state.component);
    output << "\n" << prefix << "ControllerState=";
    WriteBase64(output, state.controller);
    output << "\n";
  }
  output.flush();
  if (!output) {
    output.close();
    std::error_code ignored;
    std::filesystem::remove(temporary_path, ignored);
    error = "The temporary configuration file could not be written: " +
            PathText(temporary_path);
    return false;
  }
  output.close();
  if (!output) {
    std::error_code ignored;
    std::filesystem::remove(temporary_path, ignored);
    error = "The temporary configuration file could not be closed: " +
            PathText(temporary_path);
    return false;
  }
  if (MoveFileExW(temporary_path.c_str(), path_.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
    const auto win_error = GetLastError();
    std::error_code ignored;
    std::filesystem::remove(temporary_path, ignored);
    error = "The configuration file could not be replaced (Windows error " +
            std::to_string(win_error) + "): " + PathText(path_);
    return false;
  }

  return true;
}

}  // namespace solo::settings
