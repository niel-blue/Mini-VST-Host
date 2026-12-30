#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "audio/audio_processor.h"

namespace solo::audio {

struct AsioConfig {
  std::string driver_id;
  std::string driver_name;
  std::int32_t input_left = 0;
  std::int32_t input_right = -1;
  std::int32_t output_left = 0;
  std::int32_t output_right = -1;
  double requested_sample_rate = 48000.0;
  // Zero selects the driver's preferred size. A positive value is validated
  // against the driver's min/max/granularity before buffers are created.
  std::int32_t requested_buffer_size = 0;
  std::int32_t max_block_size = 4096;
  void* system_window = nullptr;
};

struct AsioStartResult {
  bool success = false;
  std::string error;
  double sample_rate = 0.0;
  std::uint32_t buffer_frames = 0;
};

struct AsioStatistics {
  std::uint64_t process_failures = 0;
  bool reconfigure_requested = false;
};

// Full-duplex ASIO backend. The implementation is compiled only when the
// caller explicitly enables MINI_ENABLE_ASIO and supplies a licensed ASIO
// SDK. Prepare/StartProcessing are owned by AudioEngine; the ASIO callback
// does not perform any VST3 lifecycle operation.
class AsioBackend final {
 public:
  explicit AsioBackend(AudioProcessor& processor);
  ~AsioBackend();

  AsioBackend(const AsioBackend&) = delete;
  auto operator=(const AsioBackend&) -> AsioBackend& = delete;

  auto Start(const AsioConfig& config) -> AsioStartResult;
  void EnableProcessing() noexcept;
  void Stop() noexcept;

  [[nodiscard]] auto IsRunning() const noexcept -> bool;
  [[nodiscard]] auto IsProcessingEnabled() const noexcept -> bool;
  [[nodiscard]] auto LastError() const -> std::string;
  [[nodiscard]] auto Statistics() const noexcept -> AsioStatistics;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace solo::audio
