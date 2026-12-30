#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "audio/asio_backend.h"
#include "audio/audio_processor.h"
#include "audio/wasapi_backend.h"
#include "audio/wasapi_output.h"

namespace solo::audio {

struct AudioEngineConfig {
  WasapiConfig wasapi;
  AsioConfig asio;
  bool external_output_enabled = false;
  std::string external_output_device_id;
};

struct AudioEngineStartResult {
  bool success = false;
  std::string error;
  double sample_rate = 0.0;
  std::uint32_t input_period_frames = 0;
  std::uint32_t output_period_frames = 0;
  std::string external_output_error;
};

// Owns the start/stop ordering shared by every backend. A backend is allowed
// to run its worker before processing is enabled, but it must never call the
// processor until EnableProcessing has been issued.
class AudioEngine final {
 public:
  explicit AudioEngine(AudioProcessor& processor);
  ~AudioEngine();

  AudioEngine(const AudioEngine&) = delete;
  auto operator=(const AudioEngine&) -> AudioEngine& = delete;

  auto StartWasapi(const AudioEngineConfig& config) -> AudioEngineStartResult;
  auto StartAsio(const AudioEngineConfig& config) -> AudioEngineStartResult;
  void Stop() noexcept;

  [[nodiscard]] auto IsRunning() const noexcept -> bool { return running_; }
  // The engine's running flag represents the application lifecycle state.
  // These backend flags expose an unexpected worker/driver stop so the UI
  // thread can perform the orderly Stop() sequence instead of touching
  // plugin lifetime from an audio callback.
  [[nodiscard]] auto WasapiRunning() const noexcept -> bool {
    return wasapi_.IsRunning();
  }
  [[nodiscard]] auto AsioRunning() const noexcept -> bool {
    return asio_.IsRunning();
  }
  [[nodiscard]] auto WasapiLastError() const -> std::string {
    return wasapi_.LastError();
  }
  [[nodiscard]] auto AsioLastError() const -> std::string {
    return asio_.LastError();
  }
  [[nodiscard]] auto LastError() const -> const std::string& {
    return last_error_;
  }
  auto TakeExternalOutputError() -> std::string {
    if (external_error_reported_) return {};
    auto error = external_output_.LastError();
    if (!error.empty()) external_error_reported_ = true;
    return error;
  }
  [[nodiscard]] auto WasapiStatistics() const noexcept
      -> solo::audio::WasapiStatistics {
    return wasapi_.Statistics();
  }
  [[nodiscard]] auto AsioStatistics() const noexcept
      -> solo::audio::AsioStatistics {
    return asio_.Statistics();
  }

 private:
  class OutputTap final : public AudioProcessor {
   public:
    OutputTap(AudioProcessor& processor, WasapiOutput& output)
        : processor_(processor), output_(output) {}
    auto Prepare(double rate, std::int32_t frames) -> bool override { return processor_.Prepare(rate, frames); }
    auto StartProcessing() -> bool override { return processor_.StartProcessing(); }
    void StopProcessing() noexcept override { processor_.StopProcessing(); }
    auto LastError() const -> const std::string& override { return processor_.LastError(); }
    auto Process(const AudioProcessBlock& block) noexcept -> bool override {
      if (!processor_.Process(block)) return false;
      output_.Push(block.output_left, block.output_right, block.num_samples);
      return true;
    }
   private:
    AudioProcessor& processor_;
    WasapiOutput& output_;
  };
  AudioProcessor& processor_;
  WasapiOutput external_output_;
  OutputTap output_tap_;
  WasapiBackend wasapi_;
  AsioBackend asio_;
  bool running_ = false;
  bool external_error_reported_ = false;
  std::string last_error_;
};

}  // namespace solo::audio
