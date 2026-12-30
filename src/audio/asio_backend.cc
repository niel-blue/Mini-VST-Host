// Copyright (c) 2024-2026 Project Beatrice and Contributors (adapted portions)
// ASIO-specific portions follow the lifecycle and sample conversion rules
// used by Beatrice Forge Standalone's AsioAudioStream. The Steinberg ASIO SDK
// remains an optional, separately licensed build dependency; see Doc/設計仕様書.md.

#include "audio/asio_backend.h"

#if defined(_WIN32) && defined(MINI_ENABLE_ASIO)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <unknwn.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef interface
#define interface struct
#endif
#include "asiolist.h"
#include "iasiodrv.h"

namespace solo::audio {
namespace {

auto AnsiToUtf8(const char* text) -> std::string {
  if (text == nullptr || text[0] == '\0') {
    return {};
  }
  const auto wide_size = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
  if (wide_size <= 1) {
    return text;
  }
  std::wstring wide(static_cast<std::size_t>(wide_size), L'\0');
  if (MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), wide_size) <= 0) {
    return {};
  }
  const auto utf8_size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), -1,
                                             nullptr, 0, nullptr, nullptr);
  if (utf8_size <= 1) {
    return text;
  }
  std::string result(static_cast<std::size_t>(utf8_size), '\0');
  if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), -1, result.data(),
                          utf8_size, nullptr, nullptr) <= 0) {
    return {};
  }
  result.pop_back();
  return result;
}

auto GuidText(const CLSID& guid) -> std::string {
  std::array<wchar_t, 40> wide = {};
  if (StringFromGUID2(guid, wide.data(), static_cast<int>(wide.size())) <= 0) {
    return {};
  }
  const auto utf8_size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), -1,
                                             nullptr, 0, nullptr, nullptr);
  if (utf8_size <= 1) {
    return {};
  }
  std::string result(static_cast<std::size_t>(utf8_size), '\0');
  if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), -1, result.data(),
                          utf8_size, nullptr, nullptr) <= 0) {
    return {};
  }
  result.pop_back();
  return result;
}

auto AsioErrorText(const char* operation, ASIOError error) -> std::string {
  return error == ASE_OK
             ? std::string{}
             : std::string(operation) + " failed (ASIO error " +
                   std::to_string(static_cast<long>(error)) + ").";
}

auto DriverErrorText(IASIO* driver, const char* operation) -> std::string {
  std::string result(operation);
  if (driver != nullptr) {
    char message[256] = {};
    driver->getErrorMessage(message);
    if (message[0] != '\0') {
      result += ": ";
      result += AnsiToUtf8(message);
    }
  }
  result += ".";
  return result;
}

auto IsPowerOfTwo(const long value) noexcept -> bool {
  return value > 0 && (value & (value - 1)) == 0;
}

auto ReadInt24(const unsigned char* bytes) noexcept -> std::int32_t {
  auto value = static_cast<std::int32_t>(bytes[0]) |
               (static_cast<std::int32_t>(bytes[1]) << 8) |
               (static_cast<std::int32_t>(bytes[2]) << 16);
  if ((value & 0x00800000) != 0) {
    value |= static_cast<std::int32_t>(0xFF000000);
  }
  return value;
}

auto ReadSample(const void* buffer, ASIOSampleType type, std::size_t frame)
    noexcept -> float {
  if (buffer == nullptr) {
    return 0.0F;
  }
  switch (type) {
    case ASIOSTFloat32LSB:
      return static_cast<const float*>(buffer)[frame];
    case ASIOSTFloat64LSB:
      return static_cast<float>(static_cast<const double*>(buffer)[frame]);
    case ASIOSTInt32LSB:
      return static_cast<float>(static_cast<const std::int32_t*>(buffer)[frame]) /
             2147483648.0F;
    case ASIOSTInt24LSB:
      return static_cast<float>(ReadInt24(
                 static_cast<const unsigned char*>(buffer) + frame * 3)) /
             8388608.0F;
    case ASIOSTInt16LSB:
      return static_cast<float>(static_cast<const std::int16_t*>(buffer)[frame]) /
             32768.0F;
    default:
      return 0.0F;
  }
}

void WriteInt24(unsigned char* bytes, float sample) noexcept {
  const auto value = static_cast<std::int32_t>(
      std::clamp(sample, -1.0F, 1.0F) * 8388607.0F);
  bytes[0] = static_cast<unsigned char>(value & 0xFF);
  bytes[1] = static_cast<unsigned char>((value >> 8) & 0xFF);
  bytes[2] = static_cast<unsigned char>((value >> 16) & 0xFF);
}

void WriteSample(void* buffer, ASIOSampleType type, std::size_t frame,
                 float sample) noexcept {
  if (buffer == nullptr) {
    return;
  }
  const auto clipped = std::clamp(sample, -1.0F, 1.0F);
  switch (type) {
    case ASIOSTFloat32LSB:
      static_cast<float*>(buffer)[frame] = clipped;
      break;
    case ASIOSTFloat64LSB:
      static_cast<double*>(buffer)[frame] = clipped;
      break;
    case ASIOSTInt32LSB:
      static_cast<std::int32_t*>(buffer)[frame] =
          static_cast<std::int32_t>(clipped * 2147483647.0F);
      break;
    case ASIOSTInt24LSB:
      WriteInt24(static_cast<unsigned char*>(buffer) + frame * 3, clipped);
      break;
    case ASIOSTInt16LSB:
      static_cast<std::int16_t*>(buffer)[frame] =
          static_cast<std::int16_t>(clipped * 32767.0F);
      break;
    default:
      break;
  }
}

}  // namespace

class AsioBackend::Impl final {
 public:
  explicit Impl(AudioProcessor& processor) : processor_(processor) {}
  ~Impl() { Stop(); }

  auto Start(const AsioConfig& config) -> AsioStartResult {
    Stop();
    SetLastError({});
    reconfigure_requested_.store(false, std::memory_order_relaxed);
    process_failures_.store(0, std::memory_order_relaxed);
    const auto fail = [this](std::string error) -> AsioStartResult {
      SetLastError(error);
      return {.error = std::move(error)};
    };
    if (config.driver_id.empty() && config.driver_name.empty()) {
      return fail("An ASIO driver must be selected.");
    }
    if (config.requested_sample_rate <= 0.0 ||
        config.requested_buffer_size < 0 || config.max_block_size <= 0) {
      return fail("The ASIO format configuration is invalid.");
    }
    if (config.input_left < 0 || config.output_left < 0 ||
        config.input_right < -1 || config.output_right < -1 ||
        (config.input_right >= 0 && config.input_left == config.input_right) ||
        (config.output_right >= 0 &&
         config.output_left == config.output_right)) {
      return fail("ASIO left and right channels must be distinct.");
    }

    drivers_ = std::make_unique<AsioDriverList>();
    driver_index_ =
        FindDriver(*drivers_, config.driver_id, config.driver_name);
    if (driver_index_ < 0) {
      CloseDriver();
      return fail("The selected ASIO driver was not found.");
    }
    void* raw_driver = nullptr;
    if (drivers_->asioOpenDriver(driver_index_, &raw_driver) != 0 ||
        raw_driver == nullptr) {
      CloseDriver();
      return fail("The selected ASIO driver could not be opened.");
    }
    driver_ = static_cast<IASIO*>(raw_driver);
    auto* system_window = config.system_window != nullptr
                              ? config.system_window
                              : static_cast<void*>(GetForegroundWindow());
    if (driver_->init(system_window) == ASIOFalse) {
      const auto error = DriverErrorText(driver_, "Initializing ASIO");
      CloseDriver();
      return fail(error);
    }

    long input_channels = 0;
    long output_channels = 0;
    auto result = driver_->getChannels(&input_channels, &output_channels);
    if (result != ASE_OK) {
      const auto error = AsioErrorText("Reading ASIO channels", result);
      CloseDriver();
      return fail(error);
    }
    input_buffers_ = config.input_right >= 0 ? 2 : 1;
    output_buffers_ = config.output_right >= 0 ? 2 : 1;
    input_channel_numbers_[0] = config.input_left;
    input_channel_numbers_[1] = config.input_right;
    output_channel_numbers_[0] = config.output_left;
    output_channel_numbers_[1] = config.output_right;
    if (input_channel_numbers_[0] >= input_channels ||
        (input_buffers_ > 1 && input_channel_numbers_[1] >= input_channels) ||
        output_channel_numbers_[0] >= output_channels ||
        (output_buffers_ > 1 &&
         output_channel_numbers_[1] >= output_channels)) {
      CloseDriver();
      return fail("The selected ASIO channel is not available.");
    }

    long minimum_size = 0;
    long maximum_size = 0;
    long preferred_size = 0;
    long granularity = 0;
    result = driver_->getBufferSize(&minimum_size, &maximum_size,
                                    &preferred_size, &granularity);
    if (result != ASE_OK) {
      const auto error = AsioErrorText("Reading ASIO buffer size", result);
      CloseDriver();
      return fail(error);
    }
    buffer_size_ = config.requested_buffer_size > 0
                       ? config.requested_buffer_size
                       : (preferred_size > 0 ? preferred_size : minimum_size);
    if (buffer_size_ < minimum_size || buffer_size_ > maximum_size ||
        (granularity > 0 &&
         (buffer_size_ - minimum_size) % granularity != 0) ||
        (granularity == -1 && !IsPowerOfTwo(buffer_size_)) ||
        buffer_size_ > config.max_block_size) {
      CloseDriver();
      return fail("The requested ASIO buffer size is not supported by the driver or host limit.");
    }

    ASIOSampleRate current_rate = 0.0;
    if (driver_->getSampleRate(&current_rate) != ASE_OK || current_rate <= 0.0) {
      current_rate = 0.0;
    }
    if (std::abs(current_rate - config.requested_sample_rate) > 0.5) {
      const auto requested = static_cast<ASIOSampleRate>(
          config.requested_sample_rate);
      if (driver_->canSampleRate(requested) != ASE_OK ||
          driver_->setSampleRate(requested) != ASE_OK) {
        CloseDriver();
        return fail("The ASIO driver does not support the requested sample rate.");
      }
      current_rate = requested;
    }
    sample_rate_ = static_cast<double>(current_rate);
    input_left_.assign(static_cast<std::size_t>(buffer_size_), 0.0F);
    input_right_.assign(static_cast<std::size_t>(buffer_size_), 0.0F);
    output_left_.assign(static_cast<std::size_t>(buffer_size_), 0.0F);
    output_right_.assign(static_cast<std::size_t>(buffer_size_), 0.0F);

    buffer_infos_.assign(static_cast<std::size_t>(input_buffers_ + output_buffers_),
                         {});
    auto info = buffer_infos_.begin();
    for (long channel = 0; channel < input_buffers_; ++channel, ++info) {
      info->isInput = ASIOTrue;
      info->channelNum = input_channel_numbers_[channel];
    }
    for (long channel = 0; channel < output_buffers_; ++channel, ++info) {
      info->isInput = ASIOFalse;
      info->channelNum = output_channel_numbers_[channel];
    }
    callbacks_ = {.bufferSwitch = &Impl::BufferSwitch,
                   .sampleRateDidChange = &Impl::SampleRateDidChange,
                   .asioMessage = &Impl::AsioMessage,
                   .bufferSwitchTimeInfo = &Impl::BufferSwitchTimeInfo};
    result = driver_->createBuffers(
        buffer_infos_.data(), static_cast<long>(buffer_infos_.size()),
        buffer_size_, &callbacks_);
    if (result != ASE_OK) {
      const auto error = AsioErrorText("Creating ASIO buffers", result);
      CloseDriver();
      return fail(error);
    }
    buffers_created_ = true;
    channel_infos_.assign(buffer_infos_.size(), {});
    for (std::size_t index = 0; index < buffer_infos_.size(); ++index) {
      channel_infos_[index].channel = buffer_infos_[index].channelNum;
      channel_infos_[index].isInput = buffer_infos_[index].isInput;
      result = driver_->getChannelInfo(&channel_infos_[index]);
      if (result != ASE_OK) {
        const auto error = AsioErrorText("Reading ASIO channel format", result);
        CloseDriver();
        return fail(error);
      }
    }

    running_.store(true, std::memory_order_release);
    active_.store(this, std::memory_order_release);
    result = driver_->start();
    if (result != ASE_OK) {
      active_.store(nullptr, std::memory_order_release);
      running_.store(false, std::memory_order_release);
      const auto error = AsioErrorText("Starting ASIO", result);
      CloseDriver();
      return fail(error);
    }
    driver_started_ = true;
    return {.success = true,
            .sample_rate = sample_rate_,
            .buffer_frames = static_cast<std::uint32_t>(buffer_size_)};
  }

  void EnableProcessing() noexcept {
    processing_enabled_.store(true, std::memory_order_release);
  }

  void Stop() noexcept {
    processing_enabled_.store(false, std::memory_order_release);
    auto* expected = this;
    active_.compare_exchange_strong(expected, nullptr,
                                    std::memory_order_acq_rel);
    running_.store(false, std::memory_order_release);
    if (driver_ != nullptr && driver_started_) {
      static_cast<void>(driver_->stop());
      driver_started_ = false;
    }
    // A driver normally guarantees that stop() has quiesced callbacks, but
    // the active pointer can already have been loaded by a callback that was
    // entering at the same time.  Do not dispose the ASIO buffers or clear
    // their backing vectors until that callback has left ProcessBuffer.
    while (callback_count_.load(std::memory_order_acquire) != 0) {
      std::this_thread::yield();
    }
    if (driver_ != nullptr && buffers_created_) {
      static_cast<void>(driver_->disposeBuffers());
      buffers_created_ = false;
    }
    CloseDriver();
    input_left_.clear();
    input_right_.clear();
    output_left_.clear();
    output_right_.clear();
    buffer_infos_.clear();
    channel_infos_.clear();
  }

  [[nodiscard]] auto IsRunning() const noexcept -> bool {
    return running_.load(std::memory_order_acquire);
  }

  [[nodiscard]] auto IsProcessingEnabled() const noexcept -> bool {
    return processing_enabled_.load(std::memory_order_acquire);
  }

  [[nodiscard]] auto LastError() const -> std::string {
    const auto lock = std::lock_guard(error_mutex_);
    return last_error_;
  }

  [[nodiscard]] auto Statistics() const noexcept -> AsioStatistics {
    return {.process_failures = process_failures_.load(
                std::memory_order_relaxed),
            .reconfigure_requested = reconfigure_requested_.load(
                std::memory_order_relaxed)};
  }

 private:
  static auto FindDriver(AsioDriverList& drivers, const std::string& id,
                         const std::string& name) -> int {
    if (!id.empty()) {
      for (auto index = 0L; index < drivers.asioGetNumDev(); ++index) {
        CLSID clsid = {};
        if (drivers.asioGetDriverCLSID(index, &clsid) == 0 &&
            GuidText(clsid) == id) {
          return static_cast<int>(index);
        }
      }
    }
    for (auto index = 0L; index < drivers.asioGetNumDev(); ++index) {
      char driver_name[MAXDRVNAMELEN] = {};
      if (drivers.asioGetDriverName(index, driver_name, MAXDRVNAMELEN) == 0 &&
          name == AnsiToUtf8(driver_name)) {
        return static_cast<int>(index);
      }
    }
    return -1;
  }

  void CloseDriver() noexcept {
    // Some failure paths reach cleanup after createBuffers() but before the
    // normal Stop() sequence.  Dispose buffers before closing the driver so
    // the ASIO host contract is respected even during partial startup.
    if (driver_ != nullptr && driver_started_) {
      static_cast<void>(driver_->stop());
      driver_started_ = false;
    }
    if (driver_ != nullptr && buffers_created_) {
      static_cast<void>(driver_->disposeBuffers());
      buffers_created_ = false;
    }
    if (drivers_ != nullptr && driver_index_ >= 0) {
      static_cast<void>(drivers_->asioCloseDriver(driver_index_));
    }
    driver_ = nullptr;
    driver_index_ = -1;
    drivers_.reset();
  }

  void SetLastError(std::string error) {
    const auto lock = std::lock_guard(error_mutex_);
    last_error_ = std::move(error);
  }

  static void BufferSwitch(long index, ASIOBool /*process_now*/) {
    if (auto* active = active_.load(std::memory_order_acquire);
        active != nullptr) {
      active->ProcessBuffer(index);
    }
  }

  static ASIOTime* BufferSwitchTimeInfo(ASIOTime* /*time_info*/, long index,
                                        ASIOBool /*process_now*/) {
    BufferSwitch(index, ASIOTrue);
    return nullptr;
  }

  static void SampleRateDidChange(ASIOSampleRate /*sample_rate*/) {
    if (auto* active = active_.load(std::memory_order_acquire);
        active != nullptr) {
      active->reconfigure_requested_.store(true, std::memory_order_release);
    }
  }

  static long AsioMessage(long selector, long value, void* /*message*/,
                          double* /*opt*/) {
    auto* active = active_.load(std::memory_order_acquire);
    if (selector == kAsioSelectorSupported) {
      return value == kAsioEngineVersion || value == kAsioResetRequest ||
                     value == kAsioResyncRequest || value == kAsioLatenciesChanged
                 ? 1L : 0L;
    }
    if (active != nullptr &&
        (selector == kAsioResetRequest || selector == kAsioResyncRequest)) {
      active->reconfigure_requested_.store(true, std::memory_order_release);
      return 1L;
    }
    // Latency changes do not change buffers. This serial host has no parallel
    // routes or latency compensation to update, so processing can continue.
    if (selector == kAsioLatenciesChanged) return 1L;
    return selector == kAsioEngineVersion ? 2L : 0L;
  }

  void ProcessBuffer(long double_buffer_index) noexcept {
    callback_count_.fetch_add(1, std::memory_order_acq_rel);
    if (!running_.load(std::memory_order_acquire) || buffer_size_ <= 0 ||
        buffer_infos_.empty()) {
      callback_count_.fetch_sub(1, std::memory_order_release);
      return;
    }
    const auto buffer_index = static_cast<std::size_t>(
        std::clamp<long>(double_buffer_index, 0, 1));
    const auto frames = static_cast<std::size_t>(buffer_size_);
    const auto& input_info = channel_infos_[0];
    const auto input_buffer = buffer_infos_[0].buffers[buffer_index];
    auto input_silent = true;
    for (std::size_t frame = 0; frame < frames; ++frame) {
      input_left_[frame] = ReadSample(input_buffer, input_info.type, frame);
      if (input_buffers_ > 1) {
        const auto& right_info = channel_infos_[1];
        const auto right_buffer = buffer_infos_[1].buffers[buffer_index];
        input_right_[frame] = ReadSample(right_buffer, right_info.type, frame);
      } else {
        input_right_[frame] = input_left_[frame];
      }
      input_silent = input_silent && input_left_[frame] == 0.0F &&
                     input_right_[frame] == 0.0F;
    }
    std::fill_n(output_left_.data(), frames, 0.0F);
    std::fill_n(output_right_.data(), frames, 0.0F);
    if (processing_enabled_.load(std::memory_order_acquire)) {
      const auto processed = processor_.Process({
          .input_left = input_left_.data(),
          .input_right = input_buffers_ > 1 ? input_right_.data() : nullptr,
          .output_left = output_left_.data(),
          .output_right = output_right_.data(),
          .num_samples = static_cast<std::int32_t>(frames),
          .input_silent = input_silent});
      if (!processed) {
        process_failures_.fetch_add(1, std::memory_order_relaxed);
        std::fill_n(output_left_.data(), frames, 0.0F);
        std::fill_n(output_right_.data(), frames, 0.0F);
      }
    }
    for (long channel = 0; channel < output_buffers_; ++channel) {
      const auto buffer_offset = static_cast<std::size_t>(input_buffers_ + channel);
      const auto& output_info = channel_infos_[buffer_offset];
      auto* output_buffer = buffer_infos_[buffer_offset].buffers[buffer_index];
      for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto value = output_buffers_ > 1
                               ? (channel == 0 ? output_left_[frame]
                                               : output_right_[frame])
                               : (output_left_[frame] + output_right_[frame]) *
                                     0.5F;
        WriteSample(output_buffer, output_info.type, frame, value);
      }
    }
    static_cast<void>(driver_->outputReady());
    callback_count_.fetch_sub(1, std::memory_order_release);
  }

  AudioProcessor& processor_;
  std::unique_ptr<AsioDriverList> drivers_;
  IASIO* driver_ = nullptr;
  int driver_index_ = -1;
  long input_buffers_ = 0;
  long output_buffers_ = 0;
  long input_channel_numbers_[2] = {};
  long output_channel_numbers_[2] = {};
  long buffer_size_ = 0;
  double sample_rate_ = 0.0;
  bool driver_started_ = false;
  bool buffers_created_ = false;
  ASIOCallbacks callbacks_{};
  std::vector<ASIOBufferInfo> buffer_infos_;
  std::vector<ASIOChannelInfo> channel_infos_;
  std::vector<float> input_left_;
  std::vector<float> input_right_;
  std::vector<float> output_left_;
  std::vector<float> output_right_;
  std::atomic<bool> running_ = false;
  std::atomic<bool> processing_enabled_ = false;
  std::atomic<std::uint32_t> callback_count_ = 0;
  std::atomic<bool> reconfigure_requested_ = false;
  std::atomic<std::uint64_t> process_failures_ = 0;
  mutable std::mutex error_mutex_;
  std::string last_error_;
  inline static std::atomic<Impl*> active_ = nullptr;
};

}  // namespace solo::audio

#else

namespace solo::audio {

class AsioBackend::Impl final {
 public:
  explicit Impl(AudioProcessor&) {}
  auto Start(const AsioConfig&) -> AsioStartResult {
    return {.error = "ASIO support is disabled or unavailable."};
  }
  void EnableProcessing() noexcept {}
  void Stop() noexcept {}
  [[nodiscard]] auto IsRunning() const noexcept -> bool { return false; }
  [[nodiscard]] auto IsProcessingEnabled() const noexcept -> bool {
    return false;
  }
  [[nodiscard]] auto LastError() const -> std::string {
    return "ASIO support is disabled or unavailable.";
  }
  [[nodiscard]] auto Statistics() const noexcept -> AsioStatistics {
    return {};
  }
};

}  // namespace solo::audio

#endif

namespace solo::audio {

AsioBackend::AsioBackend(AudioProcessor& processor)
    : impl_(std::make_unique<Impl>(processor)) {}

AsioBackend::~AsioBackend() = default;

auto AsioBackend::Start(const AsioConfig& config) -> AsioStartResult {
  return impl_->Start(config);
}

void AsioBackend::EnableProcessing() noexcept { impl_->EnableProcessing(); }

void AsioBackend::Stop() noexcept { impl_->Stop(); }

auto AsioBackend::IsRunning() const noexcept -> bool {
  return impl_->IsRunning();
}

auto AsioBackend::IsProcessingEnabled() const noexcept -> bool {
  return impl_->IsProcessingEnabled();
}

auto AsioBackend::LastError() const -> std::string {
  return impl_->LastError();
}

auto AsioBackend::Statistics() const noexcept -> AsioStatistics {
  return impl_->Statistics();
}

}  // namespace solo::audio
