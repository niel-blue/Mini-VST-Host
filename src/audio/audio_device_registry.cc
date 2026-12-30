#include "audio/audio_device_registry.h"

#ifdef _WIN32

#include <Windows.h>

#include <propidl.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <string>
#include <utility>

namespace solo::audio {
namespace {

using Microsoft::WRL::ComPtr;

auto WideToUtf8(const wchar_t* value) -> std::string {
  if (value == nullptr || *value == L'\0') {
    return {};
  }
  const auto length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value,
                                          -1, nullptr, 0, nullptr, nullptr);
  if (length <= 1) {
    return {};
  }
  std::string result(static_cast<std::size_t>(length), '\0');
  if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
                          result.data(), length, nullptr, nullptr) <= 0) {
    return {};
  }
  result.pop_back();
  return result;
}

auto CreateEnumerator(std::string& error) -> ComPtr<IMMDeviceEnumerator> {
  ComPtr<IMMDeviceEnumerator> enumerator;
  const auto result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                       CLSCTX_ALL,
                                       IID_PPV_ARGS(&enumerator));
  if (FAILED(result)) {
    error = "WASAPI device enumeration could not be initialized.";
    return {};
  }
  return enumerator;
}

auto DeviceInfoFromItem(IMMDevice* device, bool is_input, bool is_output,
                        std::string& error) -> AudioDeviceInfo {
  AudioDeviceInfo info;
  LPWSTR raw_id = nullptr;
  if (FAILED(device->GetId(&raw_id)) || raw_id == nullptr) {
    error = "A WASAPI device ID could not be read.";
    return info;
  }
  info.id = WideToUtf8(raw_id);
  CoTaskMemFree(raw_id);
  if (info.id.empty()) {
    error = "A WASAPI device ID could not be converted to UTF-8.";
    return info;
  }

  ComPtr<IPropertyStore> properties;
  if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value))) {
      if (value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
        info.name = WideToUtf8(value.pwszVal);
      }
    }
    PropVariantClear(&value);
  }
  if (info.name.empty()) {
    info.name = info.id;
  }
  info.is_input = is_input;
  info.is_output = is_output;
  return info;
}

auto DefaultId(EDataFlow flow, std::string& error) -> std::string {
  auto enumerator = CreateEnumerator(error);
  if (enumerator == nullptr) {
    return {};
  }
  ComPtr<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device)) ||
      device == nullptr) {
    error = flow == eCapture ? "A default WASAPI input was not found."
                             : "A default WASAPI output was not found.";
    return {};
  }
  LPWSTR raw_id = nullptr;
  if (FAILED(device->GetId(&raw_id)) || raw_id == nullptr) {
    error = "The default WASAPI device ID could not be read.";
    return {};
  }
  const auto result = WideToUtf8(raw_id);
  CoTaskMemFree(raw_id);
  if (result.empty()) {
    error = "The default WASAPI device ID could not be converted to UTF-8.";
  }
  return result;
}

}  // namespace

auto AudioDeviceRegistry::Enumerate(std::string& error) const
    -> std::vector<AudioDeviceInfo> {
  error.clear();
  auto enumerator = CreateEnumerator(error);
  if (enumerator == nullptr) {
    return {};
  }
  std::vector<AudioDeviceInfo> result;
  for (const auto flow : {eCapture, eRender}) {
    ComPtr<IMMDeviceCollection> collection;
    const auto hr = enumerator->EnumAudioEndpoints(
        flow, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr) || collection == nullptr) {
      error = flow == eCapture ? "WASAPI input devices could not be listed."
                               : "WASAPI output devices could not be listed.";
      return {};
    }
    UINT count = 0;
    collection->GetCount(&count);
    for (UINT index = 0; index < count; ++index) {
      ComPtr<IMMDevice> device;
      if (FAILED(collection->Item(index, &device)) || device == nullptr) {
        continue;
      }
      auto info = DeviceInfoFromItem(device.Get(), flow == eCapture,
                                     flow == eRender, error);
      if (info.id.empty()) {
        return {};
      }
      result.push_back(std::move(info));
    }
  }
  return result;
}

auto AudioDeviceRegistry::DefaultInputId(std::string& error) const
    -> std::string {
  return DefaultId(eCapture, error);
}

auto AudioDeviceRegistry::DefaultOutputId(std::string& error) const
    -> std::string {
  return DefaultId(eRender, error);
}

}  // namespace solo::audio

#else

namespace solo::audio {

auto AudioDeviceRegistry::Enumerate(std::string& error) const
    -> std::vector<AudioDeviceInfo> {
  error = "WASAPI device enumeration is available only on Windows.";
  return {};
}

auto AudioDeviceRegistry::DefaultInputId(std::string& error) const
    -> std::string {
  error = "WASAPI device enumeration is available only on Windows.";
  return {};
}

auto AudioDeviceRegistry::DefaultOutputId(std::string& error) const
    -> std::string {
  error = "WASAPI device enumeration is available only on Windows.";
  return {};
}

}  // namespace solo::audio

#endif
