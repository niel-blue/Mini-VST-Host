#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "audio/audio_processor.h"

namespace solo::audio {

struct WasapiConfig {
  // IMMDevice::GetId values, not display names.
  std::string input_device_id;
  std::string output_device_id;
  double requested_sample_rate = 48000.0;
  std::int32_t max_block_size = 2048;
  std::size_t queue_capacity_frames = 8192;
};

struct WasapiStartResult {
  bool success = false;
  std::string error;
  double sample_rate = 0.0;
  std::uint32_t input_period_frames = 0;
  std::uint32_t output_period_frames = 0;
};

struct WasapiStatistics {
  std::uint64_t input_overflow_frames = 0;
  std::uint64_t output_underrun_frames = 0;
};

// Event-driven shared-mode WASAPI endpoint pair. The caller owns the
// AudioProcessor and must call Prepare before Start and StartProcessing only
// after Start has succeeded. EnableProcessing publishes the processing state
// to the worker after both endpoints are running.
class WasapiBackend final {
 public:
  explicit WasapiBackend(AudioProcessor& processor);
  ~WasapiBackend();

  WasapiBackend(const WasapiBackend&) = delete;
  auto operator=(const WasapiBackend&) -> WasapiBackend& = delete;

  auto Start(const WasapiConfig& config) -> WasapiStartResult;
  void EnableProcessing() noexcept;
  void Stop() noexcept;

  [[nodiscard]] auto IsRunning() const noexcept -> bool;
  [[nodiscard]] auto IsProcessingEnabled() const noexcept -> bool;
  [[nodiscard]] auto LastError() const -> std::string;
  [[nodiscard]] auto Statistics() const noexcept -> WasapiStatistics;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace solo::audio
