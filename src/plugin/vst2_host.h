#pragma once
#include <Windows.h>
#include <atomic>
#include <array>
#include <functional>
#include <string>
#include <vector>
#include "audio/audio_processor.h"
#include "plugin/host_context.h"
#include "plugin/vst2_abi.h"
#include "plugin/plugin_host.h"
namespace solo::plugin {
class Vst2Host final : public solo::audio::AudioProcessor {
 public:
  ~Vst2Host() override;
  static auto List(const std::filesystem::path&, std::string&) -> std::vector<PluginClassInfo>;
  auto Load(const std::filesystem::path&, const std::optional<VST3::UID>&,
            const std::optional<PluginState>&) -> bool;
  auto AttachEditor(HWND parent) -> bool;
  void Close();
  auto CaptureState(PluginState&, std::string&) const -> bool;
  auto Prepare(double, std::int32_t) -> bool override;
  auto StartProcessing() -> bool override;
  void StopProcessing() noexcept override;
  auto Process(const solo::audio::AudioProcessBlock&) noexcept -> bool override;
  auto LastError() const -> const std::string& override { return error_; }
  auto StateWarning() const -> const std::string& { return warning_; }
  auto Name() const -> const std::string& { return name_; }
  auto ClassId() const -> VST3::UID { return class_id_; }
  auto Loaded() const -> bool { return effect_ != nullptr; }
  auto Window() const -> HWND { return window_; }
  auto PreferredSize() const -> SIZE { return size_; }
  auto Inputs() const -> int { return effect_ ? effect_->inputs : 0; }
  auto Outputs() const -> int { return effect_ ? effect_->outputs : 0; }
  auto LatencyChanged() const -> bool;
  void DrainPendingMessages();
  void SetRestartCallback(HostContext::RestartCallback callback) { restart_ = std::move(callback); }
 private:
  auto Open(const std::filesystem::path&, std::int32_t shell_id) -> bool;
  auto Fail(std::string) -> bool;
  auto Dispatch(int op, int index = 0, std::intptr_t value = 0,
                void* ptr = nullptr, float opt = 0) const -> std::intptr_t;
  auto Restore(const PluginState&, std::string&) -> bool;
  void UpdateParameterLabels();
  void LayoutParameters();
  static std::intptr_t __cdecl Callback(vst2::Effect*, std::int32_t, std::int32_t,
                                        std::intptr_t, void*, float);
  static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
  HMODULE module_ = nullptr;
  DLL_DIRECTORY_COOKIE directory_cookie_ = nullptr;
  vst2::Effect* effect_ = nullptr;
  HWND window_ = nullptr;
  SIZE size_{440, 260};
  std::filesystem::path path_;
  std::string directory_, name_, error_, warning_;
  VST3::UID class_id_;
  std::int32_t shell_id_ = 0;
  bool opened_ = false, editor_open_ = false, prepared_ = false, running_ = false;
  double sample_rate_ = 48000;
  int block_size_ = 512, latency_ = 0, scroll_ = 0;
  std::vector<std::vector<float>> input_buffers_, output_buffers_;
  std::vector<float*> inputs_, outputs_;
  vst2::TimeInfo time_{};
  std::atomic<double> time_rate_{48000};
  std::atomic<int> resize_width_{0}, resize_height_{0};
  std::atomic<bool> io_changed_{false};
  HostContext::RestartCallback restart_;
  std::vector<HWND> labels_, sliders_;
};
}
