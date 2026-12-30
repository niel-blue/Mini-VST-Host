#include "audio/wasapi_output.h"
#include "audio/external_output_buffer.h"
#include <Windows.h>
#include <Audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <atomic>
#include <future>
#include <mutex>
#include <sstream>
#include <thread>

namespace solo::audio {
using Microsoft::WRL::ComPtr;

class WasapiOutput::Impl final {
 public:
  auto Start(const std::string& id, double rate, std::size_t block) -> std::string {
    Stop();
    SetError({});
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_) return "Cannot create the external output stop event.";
    std::promise<std::string> started;
    auto future = started.get_future();
    worker_ = std::thread([this, id, rate, block, promise = std::move(started)]() mutable {
      Run(id, rate, block, promise);
    });
    auto error = future.get();
    if (!error.empty()) Stop();
    return error;
  }
  void Stop() noexcept {
    enabled_.store(false, std::memory_order_release);
    if (stop_) SetEvent(stop_);
    if (worker_.joinable()) worker_.join();
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
  }
  void Push(const float* l, const float* r, std::size_t n) noexcept {
    if (enabled_.load(std::memory_order_acquire)) buffer_.Push(l, r, n);
  }
  auto LastError() const -> std::string {
    std::lock_guard lock(mutex_);
    return error_;
  }
 private:
  void SetError(std::string error) { std::lock_guard lock(mutex_); error_ = std::move(error); }
  void Run(const std::string& id, double rate, std::size_t block,
           std::promise<std::string>& promise) {
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool delivered = false;
    std::string error;
    HANDLE event = nullptr;
    HANDLE priority = nullptr;
    ComPtr<IAudioClient> client;
    const auto check = [](HRESULT result, const char* operation) {
      if (FAILED(result)) {
        std::ostringstream text;
        text << operation << " failed (0x" << std::hex << static_cast<unsigned long>(result) << ").";
        throw std::runtime_error(text.str());
      }
    };
    try {
      check(com, "External output COM initialization");
      ComPtr<IMMDeviceEnumerator> registry;
      ComPtr<IMMDevice> device;
      check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                             IID_PPV_ARGS(&registry)), "External output device registry");
      if (id.empty()) {
        check(registry->GetDefaultAudioEndpoint(eRender, eMultimedia, &device), "Default external output");
      } else {
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                               id.data(), static_cast<int>(id.size()), nullptr, 0);
        if (length <= 0) throw std::runtime_error("Invalid external output device ID.");
        std::wstring wide(length, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, id.data(),
                            static_cast<int>(id.size()), wide.data(), length);
        check(registry->GetDevice(wide.c_str(), &device), "Selected external output");
      }
      check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(client.GetAddressOf())), "External output activation");
      WAVEFORMATEX format{};
      format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
      format.nChannels = 2;
      format.nSamplesPerSec = static_cast<DWORD>(std::llround(rate));
      format.wBitsPerSample = 32;
      format.nBlockAlign = 8;
      format.nAvgBytesPerSec = format.nSamplesPerSec * 8;
      check(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
          AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
          AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 0, 0, &format, nullptr), "External WASAPI output initialization");
      event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      if (!event) throw std::runtime_error("Cannot create external output event.");
      check(client->SetEventHandle(event), "External output event");
      UINT32 capacity = 0;
      check(client->GetBufferSize(&capacity), "External output buffer size");
      const auto target = std::max<std::size_t>(capacity * 2U, block * 4U);
      buffer_.Reset(std::max<std::size_t>(32768, target * 8), target);
      ComPtr<IAudioRenderClient> render;
      check(client->GetService(IID_PPV_ARGS(&render)), "External output render service");
      BYTE* initial = nullptr;
      check(render->GetBuffer(capacity, &initial), "External output initial buffer");
      check(render->ReleaseBuffer(capacity, AUDCLNT_BUFFERFLAGS_SILENT), "External output initial silence");
      DWORD task = 0;
      priority = AvSetMmThreadCharacteristicsW(L"Audio", &task);
      check(client->Start(), "External output start");
      enabled_.store(true, std::memory_order_release);
      promise.set_value({});
      delivered = true;
      const HANDLE events[] = {stop_, event};
      while (true) {
        const auto wait = WaitForMultipleObjects(2, events, FALSE, 2000);
        if (wait == WAIT_OBJECT_0) break;
        if (wait != WAIT_OBJECT_0 + 1) throw std::runtime_error("External WASAPI output stopped responding.");
        UINT32 padding = 0;
        check(client->GetCurrentPadding(&padding), "External output padding");
        const UINT32 frames = capacity - std::min(capacity, padding);
        if (!frames) continue;
        BYTE* samples = nullptr;
        check(render->GetBuffer(frames, &samples), "External output buffer");
        buffer_.Render(reinterpret_cast<float*>(samples), frames);
        check(render->ReleaseBuffer(frames, 0), "External output release");
      }
    } catch (const std::exception& exception) {
      error = exception.what();
      SetError(error);
    }
    enabled_.store(false, std::memory_order_release);
    if (client) client->Stop();
    client.Reset();
    if (priority) AvRevertMmThreadCharacteristics(priority);
    if (event) CloseHandle(event);
    if (SUCCEEDED(com)) CoUninitialize();
    if (!delivered) promise.set_value(error);
  }
  ExternalOutputBuffer buffer_;
  std::atomic<bool> enabled_{false};
  HANDLE stop_ = nullptr;
  std::thread worker_;
  mutable std::mutex mutex_;
  std::string error_;
};

WasapiOutput::WasapiOutput() : impl_(std::make_unique<Impl>()) {}
WasapiOutput::~WasapiOutput() { impl_->Stop(); }
auto WasapiOutput::Start(const std::string& id, double rate, std::size_t block) -> std::string {
  return impl_->Start(id, rate, block);
}
void WasapiOutput::Stop() noexcept { impl_->Stop(); }
void WasapiOutput::Push(const float* l, const float* r, std::size_t n) noexcept { impl_->Push(l, r, n); }
auto WasapiOutput::LastError() const -> std::string { return impl_->LastError(); }
}  // namespace solo::audio
