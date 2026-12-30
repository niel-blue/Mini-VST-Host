// Manual endpoint test. Sends a quiet tone only to the explicitly selected
// WASAPI endpoint and verifies its loopback signal; never writes settings.
#include <Windows.h>
#include <Audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>
#include "audio/wasapi_output.h"

int wmain(int argc, wchar_t** argv) {
  if (argc != 2 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
  using Microsoft::WRL::ComPtr;
  ComPtr<IMMDeviceEnumerator> registry;
  ComPtr<IMMDevice> device;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
      IID_PPV_ARGS(&registry))) || FAILED(registry->GetDevice(argv[1], &device))) return 2;
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, nullptr, 0, nullptr, nullptr);
  std::string id(bytes, '\0');
  WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, id.data(), bytes, nullptr, nullptr);
  id.pop_back();
  solo::audio::WasapiOutput output;
  for (const double rate : {48000.0, 44100.0}) {
    ComPtr<IAudioClient> client;
    if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(client.GetAddressOf())))) return 3;
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 2;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = 32;
    format.nBlockAlign = 8;
    format.nAvgBytesPerSec = 48000 * 8;
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 1000000, 0, &format, nullptr))) return 4;
    ComPtr<IAudioCaptureClient> capture;
    if (FAILED(client->GetService(IID_PPV_ARGS(&capture))) || FAILED(client->Start())) return 5;
    const auto error = output.Start(id, rate, 192);
    if (!error.empty()) { std::cerr << error << '\n'; return 6; }
    std::array<float,192> left, right;
    std::uint64_t position = 0, received = 0, active = 0;
    const auto begin = std::chrono::steady_clock::now();
    auto next = begin;
    for (int block = 0; block < static_cast<int>(rate * 3 / 192); ++block) {
      for (int i = 0; i < 192; ++i) {
        left[i] = static_cast<float>(0.02 * std::sin(2 * 3.141592653589793 * 440 * position++ / rate));
        right[i] = -left[i];
      }
      output.Push(left.data(), right.data(), left.size());
      UINT32 packet = 0;
      if (FAILED(capture->GetNextPacketSize(&packet))) return 7;
      while (packet) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) return 8;
        if (block > static_cast<int>(rate / 192)) {
          received += frames;
          if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
            const auto* samples = reinterpret_cast<const float*>(data);
            for (UINT32 i = 0; i < frames; ++i) {
              if (std::abs(samples[i*2]) > 0.0001F) ++active;
              if (!std::isfinite(samples[i*2])) return 9;
            }
          }
        }
        if (FAILED(capture->ReleaseBuffer(frames)) || FAILED(capture->GetNextPacketSize(&packet))) return 10;
      }
      next = begin + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>((block + 1) * 192.0 / rate));
      std::this_thread::sleep_until(next);
    }
    output.Stop();
    client->Stop();
    if (!output.LastError().empty() || received < 48000 || active < received * 0.9) return 11;
    std::cout << "PASS: " << rate << " Hz output, loopback " << active << '/' << received << " active frames\n";
  }
  device.Reset(); registry.Reset();
  CoUninitialize();
}
