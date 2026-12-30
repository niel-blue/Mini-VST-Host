#pragma once

#include <cstdint>
#include <string>

namespace solo::audio {

struct AudioProcessBlock {
  const float* input_left = nullptr;
  const float* input_right = nullptr;
  float* output_left = nullptr;
  float* output_right = nullptr;
  std::int32_t num_samples = 0;
  bool input_silent = false;
};

class AudioProcessor {
 public:
  virtual ~AudioProcessor() = default;

  // Read only on the control thread after a lifecycle operation fails.  An
  // audio callback must never request or format diagnostic text.
  [[nodiscard]] virtual auto LastError() const -> const std::string& {
    static const std::string kNoError;
    return kNoError;
  }

  virtual auto Prepare(double sample_rate, std::int32_t max_block_size) -> bool = 0;
  virtual auto StartProcessing() -> bool = 0;
  virtual void StopProcessing() noexcept = 0;
  virtual auto Process(const AudioProcessBlock& block) noexcept -> bool = 0;
};

}  // namespace solo::audio
