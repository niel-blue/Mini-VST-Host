#include "audio/audio_engine.h"

#include <utility>

namespace solo::audio {

AudioEngine::AudioEngine(AudioProcessor& processor)
    : processor_(processor), output_tap_(processor, external_output_),
      wasapi_(processor), asio_(output_tap_) {}

AudioEngine::~AudioEngine() { Stop(); }

auto AudioEngine::StartWasapi(const AudioEngineConfig& config)
    -> AudioEngineStartResult {
  Stop();
  last_error_.clear();
  const auto& wasapi_config = config.wasapi;
  if (wasapi_config.requested_sample_rate <= 0.0 ||
      wasapi_config.max_block_size <= 0) {
    last_error_ = "The audio engine configuration is invalid.";
    return {.error = last_error_};
  }

  // WASAPI is configured for the requested fixed processing rate. This lets
  // the VST3 setup happen before any endpoint is started, as required by the
  // lifecycle contract. The backend uses the same rate when it initializes
  // the shared-mode clients.
  if (!processor_.Prepare(wasapi_config.requested_sample_rate,
                          wasapi_config.max_block_size)) {
    const auto& processor_error = processor_.LastError();
    last_error_ = processor_error.empty()
                      ? "The audio processor rejected the WASAPI preparation."
                      : processor_error;
    return {.error = last_error_};
  }
  const auto backend_result = wasapi_.Start(wasapi_config);
  if (!backend_result.success) {
    processor_.StopProcessing();
    last_error_ = backend_result.error.empty()
                      ? "The WASAPI backend could not be started."
                      : backend_result.error;
    return {.error = last_error_};
  }
  if (!processor_.StartProcessing()) {
    const auto& processor_error = processor_.LastError();
    wasapi_.Stop();
    processor_.StopProcessing();
    last_error_ = processor_error.empty()
                      ? "The audio processor could not start processing."
                      : processor_error;
    return {.error = last_error_};
  }
  wasapi_.EnableProcessing();
  running_ = true;
  return {.success = true,
          .sample_rate = backend_result.sample_rate,
          .input_period_frames = backend_result.input_period_frames,
          .output_period_frames = backend_result.output_period_frames};
}

auto AudioEngine::StartAsio(const AudioEngineConfig& config)
    -> AudioEngineStartResult {
  Stop();
  last_error_.clear();
  const auto& asio_config = config.asio;
  if ((asio_config.driver_id.empty() && asio_config.driver_name.empty()) ||
      asio_config.requested_sample_rate <= 0.0 ||
      asio_config.max_block_size <= 0) {
    last_error_ = "The ASIO configuration is invalid.";
    return {.error = last_error_};
  }

  if (!processor_.Prepare(asio_config.requested_sample_rate,
                          asio_config.max_block_size)) {
    const auto& processor_error = processor_.LastError();
    last_error_ = processor_error.empty()
                      ? "The audio processor rejected the ASIO preparation."
                      : processor_error;
    return {.error = last_error_};
  }
  const auto backend_result = asio_.Start(asio_config);
  if (!backend_result.success) {
    processor_.StopProcessing();
    last_error_ = backend_result.error.empty()
                      ? "The ASIO backend could not be started."
                      : backend_result.error;
    return {.error = last_error_};
  }
  if (!processor_.StartProcessing()) {
    const auto& processor_error = processor_.LastError();
    asio_.Stop();
    processor_.StopProcessing();
    last_error_ = processor_error.empty()
                      ? "The audio processor could not start processing."
                      : processor_error;
    return {.error = last_error_};
  }
  std::string external_error;
  external_error_reported_ = !config.external_output_enabled;
  if (config.external_output_enabled) {
    external_error = external_output_.Start(config.external_output_device_id,
        backend_result.sample_rate, backend_result.buffer_frames);
    external_error_reported_ = !external_error.empty();
  }
  asio_.EnableProcessing();
  running_ = true;
  return {.success = true,
          .sample_rate = backend_result.sample_rate,
          .input_period_frames = backend_result.buffer_frames,
          .output_period_frames = backend_result.buffer_frames,
          .external_output_error = std::move(external_error)};
}

void AudioEngine::Stop() noexcept {
  wasapi_.Stop();
  asio_.Stop();
  external_output_.Stop();
  processor_.StopProcessing();
  running_ = false;
}

}  // namespace solo::audio
