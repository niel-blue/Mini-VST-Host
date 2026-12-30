#pragma once

#include <filesystem>
#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include <string>
#include <vector>

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/hosting/connectionproxy.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/processdata.h"

#include "audio/audio_processor.h"
#include "plugin/host_context.h"
#include "plugin/plugin_view_host.h"

namespace solo::plugin {

struct PluginClassInfo {
  VST3::UID class_id;
  std::string name;
  std::string category;
  std::string vendor;
  std::string version;
};

struct PluginState {
  std::vector<std::uint8_t> component;
  std::vector<std::uint8_t> controller;

  [[nodiscard]] auto empty() const noexcept -> bool {
    return component.empty() && controller.empty();
  }
};

class Vst2Host;

class PluginHost final : public solo::audio::AudioProcessor {
 public:
  PluginHost();
  ~PluginHost();

  PluginHost(const PluginHost&) = delete;
  auto operator=(const PluginHost&) -> PluginHost& = delete;

  // Enumerate loadable VST2/VST3 processor classes in a module.  The name is
  // intentionally generic: a VST3 package may expose an effect, an
  // instrument, or another processor category through the same factory.
  auto ListAudioPlugins(const std::filesystem::path& path,
                        std::string& error)
      -> std::vector<PluginClassInfo>;
  auto Load(const std::filesystem::path& path,
            const std::optional<VST3::UID>& selected_class,
            HWND editor_parent,
            const std::optional<PluginState>& persisted_state = std::nullopt,
            bool attach_editor = true)
      -> bool;
  auto AttachEditor(HWND parent) -> bool;
  void Close();

  auto CaptureState(PluginState& state, std::string& error) const -> bool;
  [[nodiscard]] auto StateWarning() const -> const std::string& {
    return state_warning_;
  }

  auto Prepare(double sample_rate, Steinberg::int32 max_block_size)
      -> bool override;
  auto StartProcessing() -> bool override;
  void StopProcessing() noexcept override;
  auto Process(const solo::audio::AudioProcessBlock& block) noexcept
      -> bool override;
  [[nodiscard]] auto LastError() const -> const std::string& override {
    return last_error_;
  }

  [[nodiscard]] auto IsLoaded() const -> bool { return component_ != nullptr || vst2_ != nullptr; }
  [[nodiscard]] auto PluginName() const -> const std::string& {
    return plugin_name_;
  }
  [[nodiscard]] auto PluginPath() const -> const std::filesystem::path& {
    return plugin_path_;
  }
  [[nodiscard]] auto PluginClassId() const -> std::string {
    return IsLoaded() ? class_id_.toString() : std::string{};
  }
  [[nodiscard]] auto ViewHostWindow() const -> HWND;
  [[nodiscard]] auto ViewPreferredSize() const -> SIZE;
  [[nodiscard]] auto ViewCanResize() const noexcept -> bool;
  void OnDpiChanged(UINT dpi) { if (!vst2_) view_host_.OnDpiChanged(dpi); }
  [[nodiscard]] auto InputChannels() const -> Steinberg::int32 {
    return input_channels_;
  }
  [[nodiscard]] auto OutputChannels() const -> Steinberg::int32 {
    return output_channels_;
  }

  void SetEditCallback(HostContext::EditCallback callback);
  void SetRestartCallback(HostContext::RestartCallback callback);
  void SetConnectionMessageCallback(std::function<void()> callback);
  void DrainPendingMessages();
  [[nodiscard]] auto HasProcessingLatencyChange() const -> bool;

 private:
  static auto IsSupportedClass(const VST3::Hosting::ClassInfo& info) -> bool;
  auto Fail(std::string message) -> bool;
  // VST3 bundles may carry private dependencies next to their module.  Keep
  // that directory in the Windows DLL search path for the complete module
  // lifetime, including delayed dependency loads.
  auto SetPluginDllDirectory(const std::filesystem::path& plugin_path) -> bool;
  void RestorePluginDllDirectory() noexcept;
  auto ConnectComponents() -> bool;
  void DisconnectComponents();
  auto InspectAudioBuses() -> bool;
  auto RestoreState(const PluginState& state, std::string& error) -> bool;
  void TerminateInstances();

  std::unique_ptr<Vst2Host> vst2_;
  HostContext::RestartCallback restart_callback_;
  HostContext context_;
  VST3::Hosting::Module::Ptr module_;
  Steinberg::IPtr<Steinberg::Vst::IComponent> component_;
  Steinberg::IPtr<Steinberg::Vst::IAudioProcessor> processor_;
  Steinberg::IPtr<Steinberg::Vst::IEditController> controller_;
  Steinberg::IPtr<Steinberg::Vst::ConnectionProxy> component_proxy_;
  Steinberg::IPtr<Steinberg::Vst::ConnectionProxy> controller_proxy_;
  PluginViewHost view_host_;
  std::filesystem::path plugin_path_;
  std::string plugin_name_;
  VST3::UID class_id_;
  std::string last_error_;
  std::string state_warning_;
  Steinberg::int32 input_channels_ = 0;
  Steinberg::int32 output_channels_ = 0;
  bool controller_is_component_ = false;
  std::function<void()> connection_message_callback_;
  bool prepared_ = false;
  bool processing_ = false;
  Steinberg::uint32 processing_latency_samples_ = 0;
  DLL_DIRECTORY_COOKIE plugin_dll_directory_cookie_ = nullptr;
  double sample_rate_ = 0.0;
  Steinberg::int32 max_block_size_ = 0;
  Steinberg::Vst::HostProcessData process_data_;
  // Unrouted auxiliary buses still need valid channel pointers: some plug-ins
  // inspect sidechain samples even when that bus is deactivated.
  std::vector<std::vector<float>> auxiliary_input_buffers_;
  std::vector<std::vector<float>> auxiliary_output_buffers_;
  Steinberg::Vst::ParameterChanges parameter_changes_;
  Steinberg::Vst::ParameterChangeTransfer parameter_transfer_;
};

}  // namespace solo::plugin
