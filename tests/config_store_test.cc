#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <Windows.h>

#include "settings/config_store.h"

namespace {

auto ReadText(const std::filesystem::path& path) -> std::string {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

auto WriteText(const std::filesystem::path& path, const std::string& text) -> bool {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
  output.close();
  return static_cast<bool>(output);
}

auto ReplaceLine(std::string& text, const std::string_view prefix,
                 const std::string& replacement) -> bool {
  std::size_t position = 0;
  while (position < text.size()) {
    const auto end = text.find('\n', position);
    const auto line_end = end == std::string::npos ? text.size() : end;
    const std::string_view line(text.data() + position, line_end - position);
    if (line.starts_with(prefix)) {
      const auto value = replacement.empty() ? std::string{} : replacement + "\n";
      text.replace(position, line_end - position + (end == std::string::npos ? 0U : 1U),
                   value);
      return true;
    }
    if (end == std::string::npos) break;
    position = end + 1U;
  }
  return false;
}

auto InsertAfterLine(std::string& text, const std::string_view prefix,
                     const std::string& added) -> bool {
  std::size_t position = 0;
  while (position < text.size()) {
    const auto end = text.find('\n', position);
    const auto line_end = end == std::string::npos ? text.size() : end;
    const std::string_view line(text.data() + position, line_end - position);
    if (line.starts_with(prefix)) {
      const auto insert_at = end == std::string::npos ? text.size() : end + 1U;
      text.insert(insert_at, added + "\n");
      return true;
    }
    if (end == std::string::npos) break;
    position = end + 1U;
  }
  return false;
}

auto FileCount(const std::filesystem::path& path) -> std::size_t {
  return static_cast<std::size_t>(std::distance(
      std::filesystem::directory_iterator(path), std::filesystem::directory_iterator{}));
}

}  // namespace

int main() {
  namespace fs = std::filesystem;
  const auto temp = fs::temp_directory_path();
  const auto workspace = temp / ("MiniVstHostConfigTest-" +
      std::to_string(GetCurrentProcessId()) + "-" +
      std::to_string(GetTickCount64()));
  std::error_code ec;
  if (!fs::equivalent(workspace.parent_path(), temp, ec) || ec ||
      workspace.filename().wstring().find(L"MiniVstHostConfigTest-") != 0)
    return 1;
  fs::create_directories(workspace / "unified", ec);
  fs::create_directories(workspace / "empty-session", ec);
  fs::create_directories(workspace / "unsupported-v4", ec);
  fs::create_directories(workspace / "unsupported-v3", ec);
  if (ec) return 2;
  const auto fail = [&](int code) {
    std::error_code ignored;
    fs::remove_all(workspace, ignored);
    return code;
  };

  const auto empty_config_path =
      workspace / "empty-session" / "MiniVstHost.cfg";
  solo::settings::ConfigStore empty_store(empty_config_path);
  solo::settings::AppSettings empty_settings;
  std::string error;
  if (!empty_store.Save(empty_settings, error)) return fail(27);
  solo::settings::AppSettings empty_restored;
  if (!empty_store.Load(empty_restored).loaded() ||
      !empty_restored.plugin_path.empty() ||
      !empty_restored.plugin_class_id.empty() ||
      !empty_restored.multi_mode ||
      FileCount(empty_config_path.parent_path()) != 1) return fail(28);

  const auto config_path = workspace / "unified" / "MiniVstHost.cfg";
  solo::settings::ConfigStore store(config_path);
  solo::settings::AppSettings original;
  original.light_theme = true;
  original.config_version = solo::settings::AppSettings::kCurrentConfigVersion;
  original.multi_mode = true;
  original.external_output_enabled = true;
  original.external_output_device_id = "{external-test-endpoint}";
  original.plugin_path = R"(C:\Audio\Denoiser.vst3)";
  original.plugin_class_id = "0123456789abcdef0123456789abcdef";
  original.solo_window_width = 420;
  original.solo_window_height = 275;
  original.multi_window_width = 910;
  original.multi_window_height = 680;
  original.plugin_folders = {R"(C:\Audio\VST3)", R"(D:\Portable Plugins)"};
  solo::settings::StoredChainPlugin chain;
  chain.path = R"(C:\Audio\Denoiser.vst3)";
  chain.class_id = "0123456789abcdef0123456789abcdef";
  chain.component = {0, 1, 127, 255};
  chain.controller = {8, 0, 4};
  chain.bypass = true;
  chain.mix = true;
  chain.output_gain_db = -7.5f;
  original.chain_plugins.push_back(std::move(chain));
  original.plugin_states.push_back({
      .path = R"(D:\Portable Plugins\Room.vst3)",
      .class_id = "fedcba9876543210fedcba9876543210",
      .component = {9, 8, 7, 6, 5},
      .controller = {0, 255}});

  if (!store.Save(original, error)) return fail(3);
  const auto saved_text = ReadText(config_path);
  if (FileCount(config_path.parent_path()) != 1 ||
      saved_text.find("ConfigVersion=5") == std::string::npos ||
      saved_text.find("StateFile=") != std::string::npos ||
      saved_text.find("Chain0OutputGainDb=-7.5") == std::string::npos) return fail(4);

  auto no_theme_text = saved_text;
  if (!ReplaceLine(no_theme_text,"Theme=","") || !WriteText(config_path,no_theme_text)) return fail(40);
  solo::settings::AppSettings legacy_theme;
  if (!store.Load(legacy_theme).loaded() || legacy_theme.light_theme) return fail(41);
  auto bad_theme_text = saved_text;
  if (!ReplaceLine(bad_theme_text,"Theme=","Theme=Unknown") || !WriteText(config_path,bad_theme_text)) return fail(42);
  solo::settings::AppSettings bad_theme;
  if (!store.Load(bad_theme).invalid() || ReadText(config_path)!=bad_theme_text) return fail(43);
  if (!store.Save(original,error)) return fail(44);
  const auto unsupported_v3_path =
      workspace / "unsupported-v3" / "MiniVstHost.cfg";
  auto unsupported_v3_text = saved_text;
  if (!ReplaceLine(unsupported_v3_text, "ConfigVersion=", "ConfigVersion=3") ||
      !WriteText(unsupported_v3_path, unsupported_v3_text)) return fail(23);
  solo::settings::ConfigStore unsupported_v3_store(unsupported_v3_path);
  solo::settings::AppSettings unsupported_v3;
  if (unsupported_v3_store.Load(unsupported_v3).status !=
      solo::settings::ConfigLoadStatus::kInvalid) return fail(24);
  const auto unsupported_v4_path =
      workspace / "unsupported-v4" / "MiniVstHost.cfg";
  auto unsupported_v4_text = saved_text;
  if (!ReplaceLine(unsupported_v4_text, "ConfigVersion=", "ConfigVersion=4") ||
      !WriteText(unsupported_v4_path, unsupported_v4_text)) return fail(25);
  solo::settings::ConfigStore unsupported_v4_store(unsupported_v4_path);
  solo::settings::AppSettings unsupported_v4;
  if (unsupported_v4_store.Load(unsupported_v4).status !=
      solo::settings::ConfigLoadStatus::kInvalid) return fail(26);

  solo::settings::AppSettings restored;
  const auto loaded = store.Load(restored);
  if (!loaded.loaded() ||
      restored.config_version != original.config_version ||
      !restored.light_theme ||
      restored.multi_mode != original.multi_mode ||
      restored.external_output_enabled != original.external_output_enabled ||
      restored.external_output_device_id != original.external_output_device_id ||
      restored.solo_window_width != original.solo_window_width ||
      restored.solo_window_height != original.solo_window_height ||
      restored.multi_window_width != original.multi_window_width ||
      restored.multi_window_height != original.multi_window_height ||
      restored.plugin_path != original.plugin_path ||
      restored.plugin_class_id != original.plugin_class_id ||
      restored.plugin_folders != original.plugin_folders ||
      restored.chain_plugins.size() != 1 ||
      restored.chain_plugins.front().path != original.chain_plugins.front().path ||
      restored.chain_plugins.front().class_id != original.chain_plugins.front().class_id ||
      restored.chain_plugins.front().component != original.chain_plugins.front().component ||
      restored.chain_plugins.front().controller != original.chain_plugins.front().controller ||
      restored.chain_plugins.front().bypass != original.chain_plugins.front().bypass ||
      restored.chain_plugins.front().mix != original.chain_plugins.front().mix ||
      restored.chain_plugins.front().output_gain_db != -7.5f ||
      restored.plugin_states.size() != 1 ||
      restored.plugin_states.front().path != original.plugin_states.front().path ||
      restored.plugin_states.front().class_id != original.plugin_states.front().class_id ||
      restored.plugin_states.front().component != original.plugin_states.front().component ||
      restored.plugin_states.front().controller != original.plugin_states.front().controller) {
    return fail(5);
  }

  auto duplicate = original.chain_plugins.front();
  duplicate.component = {42, 99};
  original.chain_plugins.push_back(std::move(duplicate));
  if (!store.Save(original, error) || FileCount(config_path.parent_path()) != 1)
    return fail(16);
  const auto count_before = FileCount(config_path.parent_path());
  std::swap(original.chain_plugins[0], original.chain_plugins[1]);
  if (!store.Save(original, error) || !store.Load(restored).loaded() ||
      restored.chain_plugins[0].component != original.chain_plugins[0].component ||
      restored.chain_plugins[1].component != original.chain_plugins[1].component ||
      count_before != FileCount(config_path.parent_path())) return fail(17);
  original.chain_plugins.erase(original.chain_plugins.begin());
  if (!store.Save(original, error) || !store.Load(restored).loaded() ||
      restored.chain_plugins.size() != 1 ||
      FileCount(config_path.parent_path()) != 1) return fail(18);

  auto trial_text = saved_text;
  if (!ReplaceLine(trial_text, "Chain0Bypass=", "Chain0Bypass=false") ||
      !InsertAfterLine(trial_text, "Chain0Bypass=false",
                       "Chain0MixPercent=37") ||
      !WriteText(config_path, trial_text)) return fail(19);
  solo::settings::AppSettings trial_restored;
  if (store.Load(trial_restored).status !=
          solo::settings::ConfigLoadStatus::kInvalid ||
      ReadText(config_path) != trial_text ||
      !store.Save(original, error)) return fail(20);
  const auto cleaned_text = ReadText(config_path);
  if (cleaned_text.find("Chain0MixPercent") != std::string::npos ||
      cleaned_text.find("Chain0Mix=true") == std::string::npos ||
      cleaned_text.find("StateFile=") != std::string::npos) return fail(21);

  fs::remove_all(workspace, ec);
  return ec ? 22 : 0;
}
