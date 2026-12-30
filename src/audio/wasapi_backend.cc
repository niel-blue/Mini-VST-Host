#include "audio/wasapi_backend.h"

#ifdef _WIN32

#include <Windows.h>

#include <Audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <future>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "audio/stereo_ring_buffer.h"

namespace solo::audio {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kStreamFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                               AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                               AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

struct CoTaskMemDeleter {
  void operator()(WAVEFORMATEX* value) const noexcept { CoTaskMemFree(value); }
};
using WaveFormatPtr = std::unique_ptr<WAVEFORMATEX, CoTaskMemDeleter>;

auto HResultText(const char* operation, HRESULT result) -> std::string {
  std::ostringstream stream;
  stream << operation << " failed (0x" << std::uppercase << std::hex
         << static_cast<unsigned long>(result) << ").";
  return stream.str();
}

auto Utf8ToWide(const std::string& value) -> std::wstring {
  if (value.empty()) {
    return {};
  }
  const auto length = MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
      static_cast<int>(value.size()), nullptr, 0);
  if (length <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                          static_cast<int>(value.size()), result.data(),
                          length) != length) {
    return {};
  }
  return result;
}

auto CloneFormatAtRate(const WAVEFORMATEX& source, DWORD sample_rate)
    -> WaveFormatPtr {
  const auto bytes = sizeof(WAVEFORMATEX) + source.cbSize;
  auto* copy = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(bytes));
  if (copy == nullptr) {
    return {};
  }
  std::memcpy(copy, &source, bytes);
  copy->nSamplesPerSec = sample_rate;
  copy->nAvgBytesPerSec = sample_rate * copy->nBlockAlign;
  return WaveFormatPtr(copy);
}

auto IsFloatFormat(const WAVEFORMATEX& format) -> bool {
  if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
    return format.wBitsPerSample == 32;
  }
  if (format.wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
      format.cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
    return false;
  }
  const auto& extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
  return extensible.SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT &&
         format.wBitsPerSample == 32;
}

auto IsPcm16Format(const WAVEFORMATEX& format) -> bool {
  if (format.wFormatTag == WAVE_FORMAT_PCM) {
    return format.wBitsPerSample == 16;
  }
  if (format.wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
      format.cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
    return false;
  }
  const auto& extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
  return extensible.SubFormat == KSDATAFORMAT_SUBTYPE_PCM &&
         format.wBitsPerSample == 16;
}

auto SupportsSharedFormat(IAudioClient* client, const WAVEFORMATEX& format)
    -> bool {
  WAVEFORMATEX* closest = nullptr;
  const auto result = client->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED,
                                                &format, &closest);
  CoTaskMemFree(closest);
  return result == S_OK;
}

auto InitializeSharedClient(IAudioClient* client, WaveFormatPtr& format,
                             UINT32& period_frames) -> HRESULT {
  const auto result = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                         kStreamFlags, 0, 0, format.get(),
                                         nullptr);
  if (FAILED(result)) {
    return result;
  }
  REFERENCE_TIME device_period = 0;
  if (SUCCEEDED(client->GetDevicePeriod(&device_period, nullptr)) &&
      format->nSamplesPerSec != 0) {
    period_frames = static_cast<UINT32>(std::max<REFERENCE_TIME>(
        1, (device_period * format->nSamplesPerSec + 9999999) / 10000000));
  }
  return result;
}

void ReadStereoSample(const BYTE* data, UINT32 frame,
                      const WAVEFORMATEX& format, float& left,
                      float& right) noexcept {
  if (data == nullptr || format.nChannels == 0) {
    left = 0.0F;
    right = 0.0F;
    return;
  }
  const auto offset = static_cast<std::size_t>(frame) * format.nChannels;
  if (IsFloatFormat(format)) {
    const auto* samples = reinterpret_cast<const float*>(data);
    left = samples[offset];
    right = format.nChannels > 1 ? samples[offset + 1] : left;
    return;
  }
  const auto* samples = reinterpret_cast<const std::int16_t*>(data);
  left = static_cast<float>(samples[offset]) / 32768.0F;
  right = format.nChannels > 1
              ? static_cast<float>(samples[offset + 1]) / 32768.0F
              : left;
}

void WriteStereoSample(BYTE* data, UINT32 frame, const WAVEFORMATEX& format,
                       float left, float right) noexcept {
  if (data == nullptr || format.nChannels == 0) {
    return;
  }
  const auto offset = static_cast<std::size_t>(frame) * format.nChannels;
  if (IsFloatFormat(format)) {
    auto* samples = reinterpret_cast<float*>(data);
    if (format.nChannels == 1) {
      samples[offset] = (left + right) * 0.5F;
    } else {
      samples[offset] = left;
      samples[offset + 1] = right;
    }
    return;
  }
  auto* samples = reinterpret_cast<std::int16_t*>(data);
  const auto write = [](float value) {
    return static_cast<std::int16_t>(std::lrint(
        std::clamp(value, -1.0F, 1.0F) * 32767.0F));
  };
  if (format.nChannels == 1) {
    samples[offset] = write((left + right) * 0.5F);
  } else {
    samples[offset] = write(left);
    samples[offset + 1] = write(right);
  }
}

}  // namespace

class WasapiBackend::Impl final {
 public:
  explicit Impl(AudioProcessor& processor) : processor_(processor) {}
  ~Impl() { Stop(); }

  auto Start(const WasapiConfig& config) -> WasapiStartResult {
    Stop();
    SetLastError({});
    input_overflow_frames_.store(0, std::memory_order_relaxed);
    output_underrun_frames_.store(0, std::memory_order_relaxed);
    const auto fail = [this](std::string error) -> WasapiStartResult {
      SetLastError(error);
      return {.error = std::move(error)};
    };
    if (config.input_device_id.empty() || config.output_device_id.empty()) {
      return fail("WASAPI input and output device IDs are required.");
    }
    if (config.requested_sample_rate <= 0.0 || config.max_block_size <= 0 ||
        config.queue_capacity_frames < 2) {
      return fail("The WASAPI format configuration is invalid.");
    }
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_event_ == nullptr) {
      return fail("The WASAPI stop event could not be created.");
    }
    processing_enabled_.store(false, std::memory_order_release);

    std::promise<WasapiStartResult> started;
    auto result = started.get_future();
    worker_ = std::thread(&Impl::Run, this, config, std::move(started));
    auto start_result = result.get();
    if (!start_result.success && worker_.joinable()) {
      worker_.join();
    }
    if (!start_result.success && stop_event_ != nullptr) {
      CloseHandle(stop_event_);
      stop_event_ = nullptr;
    }
    return start_result;
  }

  void EnableProcessing() noexcept {
    processing_enabled_.store(true, std::memory_order_release);
  }

  void Stop() noexcept {
    processing_enabled_.store(false, std::memory_order_release);
    if (stop_event_ != nullptr) {
      SetEvent(stop_event_);
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    running_.store(false, std::memory_order_release);
    if (stop_event_ != nullptr) {
      CloseHandle(stop_event_);
      stop_event_ = nullptr;
    }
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

  [[nodiscard]] auto Statistics() const noexcept -> WasapiStatistics {
    return {.input_overflow_frames = input_overflow_frames_.load(
                std::memory_order_relaxed),
            .output_underrun_frames = output_underrun_frames_.load(
                std::memory_order_relaxed)};
  }

 private:
  struct StreamObjects {
    ComPtr<IAudioClient> input_client;
    ComPtr<IAudioClient> output_client;
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    WaveFormatPtr input_format;
    WaveFormatPtr output_format;
    HANDLE input_event = nullptr;
    HANDLE output_event = nullptr;
    UINT32 input_buffer_frames = 0;
    UINT32 output_buffer_frames = 0;
    UINT32 input_period_frames = 0;
    UINT32 output_period_frames = 0;

    ~StreamObjects() {
      if (input_client != nullptr) {
        input_client->Stop();
      }
      if (output_client != nullptr) {
        output_client->Stop();
      }
      capture.Reset();
      render.Reset();
      input_client.Reset();
      output_client.Reset();
      if (input_event != nullptr) {
        CloseHandle(input_event);
      }
      if (output_event != nullptr) {
        CloseHandle(output_event);
      }
    }
  };

  void SetLastError(std::string error) {
    const auto lock = std::lock_guard(error_mutex_);
    last_error_ = std::move(error);
  }

  auto OpenEndpoint(IMMDeviceEnumerator* enumerator, const std::string& id,
                    ComPtr<IAudioClient>& client, WaveFormatPtr& format)
      -> std::string {
    const auto wide_id = Utf8ToWide(id);
    if (wide_id.empty()) {
      return "A WASAPI device ID is not valid UTF-8.";
    }
    ComPtr<IMMDevice> device;
    auto result = enumerator->GetDevice(wide_id.c_str(), &device);
    if (FAILED(result)) {
      return HResultText("Opening a WASAPI endpoint", result);
    }
    result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(
                                  client.ReleaseAndGetAddressOf()));
    if (FAILED(result)) {
      return HResultText("Creating a WASAPI audio client", result);
    }
    WAVEFORMATEX* raw_format = nullptr;
    result = client->GetMixFormat(&raw_format);
    if (FAILED(result) || raw_format == nullptr) {
      return HResultText("Reading the WASAPI mix format", result);
    }
    format.reset(raw_format);
    if (format->nChannels < 1 || format->nChannels > 2) {
      return "The selected WASAPI endpoint must be mono or stereo.";
    }
    if (!IsFloatFormat(*format) && !IsPcm16Format(*format)) {
      return "The selected WASAPI endpoint uses an unsupported sample format.";
    }
    return {};
  }

  auto OpenStreams(const WasapiConfig& config, StreamObjects& objects)
      -> std::string {
    ComPtr<IMMDeviceEnumerator> enumerator;
    auto result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                   CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(result)) {
      return HResultText("Creating the WASAPI device registry", result);
    }
    if (auto error = OpenEndpoint(enumerator.Get(), config.input_device_id,
                                  objects.input_client, objects.input_format);
        !error.empty()) {
      return "Input: " + error;
    }
    if (auto error = OpenEndpoint(enumerator.Get(), config.output_device_id,
                                  objects.output_client, objects.output_format);
        !error.empty()) {
      return "Output: " + error;
    }

    const auto requested_rate = static_cast<DWORD>(std::llround(
        std::clamp(config.requested_sample_rate, 8000.0, 384000.0)));
    const std::array<DWORD, 1> candidate_rates = {requested_rate};
    WaveFormatPtr selected_input;
    WaveFormatPtr selected_output;
    for (const auto rate : candidate_rates) {
      if (rate == 0 || (selected_input != nullptr &&
                        selected_input->nSamplesPerSec == rate)) {
        continue;
      }
      auto input = CloneFormatAtRate(*objects.input_format, rate);
      auto output = CloneFormatAtRate(*objects.output_format, rate);
      if (input == nullptr || output == nullptr ||
          !SupportsSharedFormat(objects.input_client.Get(), *input) ||
          !SupportsSharedFormat(objects.output_client.Get(), *output)) {
        continue;
      }
      selected_input = std::move(input);
      selected_output = std::move(output);
      break;
    }
    if (selected_input == nullptr || selected_output == nullptr) {
      return "The selected WASAPI endpoints have no common supported sample rate.";
    }
    objects.input_format = std::move(selected_input);
    objects.output_format = std::move(selected_output);

    objects.input_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    objects.output_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (objects.input_event == nullptr || objects.output_event == nullptr) {
      return "The WASAPI audio events could not be created.";
    }
    result = InitializeSharedClient(objects.input_client.Get(),
                                    objects.input_format,
                                    objects.input_period_frames);
    if (FAILED(result)) {
      return HResultText("Initializing the WASAPI input", result);
    }
    result = InitializeSharedClient(objects.output_client.Get(),
                                    objects.output_format,
                                    objects.output_period_frames);
    if (FAILED(result)) {
      return HResultText("Initializing the WASAPI output", result);
    }
    if (FAILED(result = objects.input_client->SetEventHandle(
                   objects.input_event))) {
      return HResultText("Attaching the WASAPI input event", result);
    }
    if (FAILED(result = objects.output_client->SetEventHandle(
                   objects.output_event))) {
      return HResultText("Attaching the WASAPI output event", result);
    }
    if (FAILED(result = objects.input_client->GetBufferSize(
                   &objects.input_buffer_frames))) {
      return HResultText("Reading the WASAPI input buffer size", result);
    }
    if (FAILED(result = objects.output_client->GetBufferSize(
                   &objects.output_buffer_frames))) {
      return HResultText("Reading the WASAPI output buffer size", result);
    }
    if (FAILED(result = objects.input_client->GetService(
                   __uuidof(IAudioCaptureClient),
                   reinterpret_cast<void**>(objects.capture.GetAddressOf())))) {
      return HResultText("Creating the WASAPI capture service", result);
    }
    if (FAILED(result = objects.output_client->GetService(
                   __uuidof(IAudioRenderClient),
                   reinterpret_cast<void**>(objects.render.GetAddressOf())))) {
      return HResultText("Creating the WASAPI render service", result);
    }
    return {};
  }

  auto CapturePackets(StreamObjects& objects, StereoRingBuffer& queue)
      -> std::string {
    UINT32 packet_frames = 0;
    auto result = objects.capture->GetNextPacketSize(&packet_frames);
    while (SUCCEEDED(result) && packet_frames != 0) {
      BYTE* data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      result = objects.capture->GetBuffer(&data, &frames, &flags, nullptr,
                                          nullptr);
      if (FAILED(result)) {
        return HResultText("Reading WASAPI input", result);
      }
      if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0) {
        EnsureScratchCapacity(frames);
        std::fill_n(input_silence_left_.data(), frames, 0.0F);
        std::fill_n(input_silence_right_.data(), frames, 0.0F);
        queue.PushBlock(input_silence_left_.data(), input_silence_right_.data(),
                        frames);
      } else {
        EnsureScratchCapacity(frames);
        for (UINT32 frame = 0; frame < frames; ++frame) {
          ReadStereoSample(data, frame, *objects.input_format,
                           input_scratch_left_[frame],
                           input_scratch_right_[frame]);
        }
        queue.PushBlock(input_scratch_left_.data(), input_scratch_right_.data(),
                        frames);
      }
      result = objects.capture->ReleaseBuffer(frames);
      if (FAILED(result)) {
        return HResultText("Releasing WASAPI input", result);
      }
      result = objects.capture->GetNextPacketSize(&packet_frames);
    }
    return FAILED(result) ? HResultText("Polling WASAPI input", result)
                          : std::string{};
  }

  auto RenderAvailable(const WasapiConfig& config, StreamObjects& objects,
                       StereoRingBuffer& queue) -> std::string {
    UINT32 padding = 0;
    auto result = objects.output_client->GetCurrentPadding(&padding);
    if (FAILED(result)) {
      return HResultText("Reading WASAPI output padding", result);
    }
    if (padding > objects.output_buffer_frames) {
      return "WASAPI returned an invalid output padding value.";
    }
    const auto frames = objects.output_buffer_frames - padding;
    if (frames == 0) {
      return {};
    }
    BYTE* data = nullptr;
    result = objects.render->GetBuffer(frames, &data);
    if (FAILED(result)) {
      return HResultText("Opening WASAPI output", result);
    }
    const auto max_block = static_cast<UINT32>(config.max_block_size);
    for (UINT32 offset = 0; offset < frames; offset += max_block) {
      const auto block_frames = std::min(max_block, frames - offset);
      EnsureScratchCapacity(block_frames);
      const auto copied = queue.PopBlock(input_scratch_left_.data(),
                                         input_scratch_right_.data(),
                                         block_frames);
      static_cast<void>(copied);
      auto input_silent = true;
      for (UINT32 frame = 0; frame < block_frames; ++frame) {
        input_silent = input_silent && input_scratch_left_[frame] == 0.0F &&
                       input_scratch_right_[frame] == 0.0F;
      }
      std::fill_n(output_scratch_left_.data(), block_frames, 0.0F);
      std::fill_n(output_scratch_right_.data(), block_frames, 0.0F);
      const auto enabled = processing_enabled_.load(std::memory_order_acquire);
      if (enabled) {
        const auto processed = processor_.Process({
            .input_left = input_scratch_left_.data(),
            .input_right = input_scratch_right_.data(),
            .output_left = output_scratch_left_.data(),
            .output_right = output_scratch_right_.data(),
            .num_samples = static_cast<std::int32_t>(block_frames),
            .input_silent = input_silent});
        if (!processed) {
          std::fill_n(output_scratch_left_.data(), block_frames, 0.0F);
          std::fill_n(output_scratch_right_.data(), block_frames, 0.0F);
        }
      }
      const auto byte_offset = static_cast<std::size_t>(offset) *
                               objects.output_format->nBlockAlign;
      for (UINT32 frame = 0; frame < block_frames; ++frame) {
        WriteStereoSample(data + byte_offset, frame, *objects.output_format,
                          output_scratch_left_[frame],
                          output_scratch_right_[frame]);
      }
    }
    result = objects.render->ReleaseBuffer(frames, 0);
    return FAILED(result) ? HResultText("Releasing WASAPI output", result)
                          : std::string{};
  }

  void EnsureScratchCapacity(std::size_t count) {
    if (input_scratch_left_.size() >= count) {
      return;
    }
    input_scratch_left_.resize(count);
    input_scratch_right_.resize(count);
    output_scratch_left_.resize(count);
    output_scratch_right_.resize(count);
    input_silence_left_.resize(count);
    input_silence_right_.resize(count);
  }

  void Run(const WasapiConfig config, std::promise<WasapiStartResult> started) {
    auto promise = std::move(started);
    const auto com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com_result)) {
      const auto error = HResultText("Initializing WASAPI COM", com_result);
      SetLastError(error);
      promise.set_value({.error = error});
      return;
    }
    auto objects = StreamObjects{};
    auto promise_delivered = false;
    try {
      if (auto error = OpenStreams(config, objects); !error.empty()) {
        SetLastError(error);
        promise.set_value({.error = error});
        promise_delivered = true;
      } else {
        const auto capacity = std::max<std::size_t>(
            config.queue_capacity_frames,
            static_cast<std::size_t>(objects.input_buffer_frames) * 2U);
        auto queue = StereoRingBuffer(capacity);
        EnsureScratchCapacity(static_cast<std::size_t>(std::max(
            objects.input_buffer_frames, objects.output_buffer_frames)));

        BYTE* initial = nullptr;
        auto result = objects.render->GetBuffer(objects.output_buffer_frames,
                                                &initial);
        if (SUCCEEDED(result)) {
          result = objects.render->ReleaseBuffer(
              objects.output_buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
        }
        if (FAILED(result) ||
            FAILED(result = objects.output_client->Start()) ||
            FAILED(result = objects.input_client->Start())) {
          // Output may already have started when input startup fails. Stop
          // both clients explicitly before the worker leaves COM scope.
          static_cast<void>(objects.input_client->Stop());
          static_cast<void>(objects.output_client->Stop());
          const auto error = HResultText("Starting WASAPI streaming", result);
          SetLastError(error);
          promise.set_value({.error = error});
          promise_delivered = true;
        } else {
          running_.store(true, std::memory_order_release);
          promise.set_value({
              .success = true,
              .sample_rate = static_cast<double>(
                  objects.output_format->nSamplesPerSec),
              .input_period_frames = objects.input_period_frames,
              .output_period_frames = objects.output_period_frames});
          promise_delivered = true;
          DWORD task_index = 0;
          const auto avrt_task =
              AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
          const std::array<HANDLE, 3> events = {
              stop_event_, objects.input_event, objects.output_event};
          while (true) {
            const auto wait = WaitForMultipleObjects(
                static_cast<DWORD>(events.size()), events.data(), FALSE,
                INFINITE);
            if (wait == WAIT_OBJECT_0) {
              break;
            }
            if (wait == WAIT_FAILED) {
              SetLastError(HResultText("Waiting for WASAPI events",
                                       GetLastError()));
              break;
            }
            std::string error;
            if (wait == WAIT_OBJECT_0 + 1) {
              error = CapturePackets(objects, queue);
            } else if (wait == WAIT_OBJECT_0 + 2) {
              error = RenderAvailable(config, objects, queue);
            }
            if (!error.empty()) {
              SetLastError(error);
              break;
            }
          }
          if (avrt_task != nullptr) {
            AvRevertMmThreadCharacteristics(avrt_task);
          }
          input_overflow_frames_.store(queue.OverflowFrames(),
                                       std::memory_order_relaxed);
          output_underrun_frames_.fetch_add(queue.UnderrunFrames(),
                                            std::memory_order_relaxed);
        }
      }
    } catch (const std::exception& exception) {
      const auto error = std::string("WASAPI worker failed: ") + exception.what();
      SetLastError(error);
      if (!promise_delivered) {
        promise.set_value({.error = error});
        promise_delivered = true;
      }
    } catch (...) {
      const auto error = std::string("WASAPI worker failed unexpectedly.");
      SetLastError(error);
      if (!promise_delivered) {
        promise.set_value({.error = error});
        promise_delivered = true;
      }
    }
    processing_enabled_.store(false, std::memory_order_release);
    running_.store(false, std::memory_order_release);
    CoUninitialize();
  }

  AudioProcessor& processor_;
  HANDLE stop_event_ = nullptr;
  std::thread worker_;
  std::atomic<bool> running_ = false;
  std::atomic<bool> processing_enabled_ = false;
  std::atomic<std::uint64_t> input_overflow_frames_ = 0;
  std::atomic<std::uint64_t> output_underrun_frames_ = 0;
  mutable std::mutex error_mutex_;
  std::string last_error_;
  std::vector<float> input_scratch_left_;
  std::vector<float> input_scratch_right_;
  std::vector<float> output_scratch_left_;
  std::vector<float> output_scratch_right_;
  std::vector<float> input_silence_left_;
  std::vector<float> input_silence_right_;
};

}  // namespace solo::audio

#else

namespace solo::audio {

class WasapiBackend::Impl final {
 public:
  explicit Impl(AudioProcessor&) {}
  auto Start(const WasapiConfig&) -> WasapiStartResult {
    return {.error = "WASAPI is available only on Windows."};
  }
  void EnableProcessing() noexcept {}
  void Stop() noexcept {}
  [[nodiscard]] auto IsRunning() const noexcept -> bool { return false; }
  [[nodiscard]] auto IsProcessingEnabled() const noexcept -> bool {
    return false;
  }
  [[nodiscard]] auto LastError() const -> std::string {
    return "WASAPI is available only on Windows.";
  }
  [[nodiscard]] auto Statistics() const noexcept -> WasapiStatistics {
    return {};
  }
};

}  // namespace solo::audio

#endif

namespace solo::audio {

WasapiBackend::WasapiBackend(AudioProcessor& processor)
    : impl_(std::make_unique<Impl>(processor)) {}

WasapiBackend::~WasapiBackend() = default;

auto WasapiBackend::Start(const WasapiConfig& config) -> WasapiStartResult {
  return impl_->Start(config);
}

void WasapiBackend::EnableProcessing() noexcept { impl_->EnableProcessing(); }

void WasapiBackend::Stop() noexcept { impl_->Stop(); }

auto WasapiBackend::IsRunning() const noexcept -> bool {
  return impl_->IsRunning();
}

auto WasapiBackend::IsProcessingEnabled() const noexcept -> bool {
  return impl_->IsProcessingEnabled();
}

auto WasapiBackend::LastError() const -> std::string {
  return impl_->LastError();
}

auto WasapiBackend::Statistics() const noexcept -> WasapiStatistics {
  return impl_->Statistics();
}

}  // namespace solo::audio
