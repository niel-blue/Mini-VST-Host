// Copyright (c) 2024-2026 Project Beatrice and Contributors (adapted portions)
// The ASIO probing boundary follows the driver enumeration and initialization
// order used by Beatrice Forge Standalone's AsioAudioStream.

#include "audio/asio_driver_probe.h"

#if defined(_WIN32) && defined(MINI_ENABLE_ASIO)

#undef UNICODE
#undef _UNICODE
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <unknwn.h>

#ifndef interface
#define interface struct
#endif
#include "asiolist.h"
#include "iasiodrv.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>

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

auto FindDriver(AsioDriverList& drivers, const std::string& id,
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

auto ErrorText(IASIO* driver, const char* operation) -> std::string {
  std::string result(operation);
  if (driver != nullptr) {
    char message[256] = {};
    driver->getErrorMessage(message);
    if (message[0] != '\0') {
      result += ": ";
      result += AnsiToUtf8(message);
    }
  }
  return result;
}

auto AsioErrorText(IASIO* driver, const char* operation, ASIOError error)
    -> std::string {
  if (error == ASE_OK) {
    return {};
  }
  return ErrorText(driver, operation) + " (ASIO error " +
         std::to_string(static_cast<long>(error)) + ").";
}

}  // namespace

auto ProbeAsioDriver(const std::string& driver_id,
                     const std::string& driver_name, void* system_window)
    -> AsioDriverCapabilities {
  AsioDriverCapabilities result;
  AsioDriverList drivers;
  const auto driver_index = FindDriver(drivers, driver_id, driver_name);
  if (driver_index < 0) {
    result.error = "The selected ASIO driver was not found.";
    return result;
  }
  void* raw_driver = nullptr;
  if (drivers.asioOpenDriver(driver_index, &raw_driver) != 0 ||
      raw_driver == nullptr) {
    result.error = "The selected ASIO driver could not be opened.";
    return result;
  }
  auto* driver = static_cast<IASIO*>(raw_driver);
  const auto close_driver = [&]() {
    static_cast<void>(drivers.asioCloseDriver(driver_index));
  };
  auto* window = system_window != nullptr
                     ? system_window
                     : static_cast<void*>(GetForegroundWindow());
  if (driver->init(window) == ASIOFalse) {
    result.error = ErrorText(driver, "Initializing ASIO");
    close_driver();
    return result;
  }

  long input_count = 0;
  long output_count = 0;
  auto asio_result = driver->getChannels(&input_count, &output_count);
  if (asio_result != ASE_OK || input_count < 0 || output_count < 0) {
    result.error = AsioErrorText(driver, "Reading ASIO channels", asio_result);
    close_driver();
    return result;
  }
  const auto read_channels = [&](long count, ASIOBool input,
                                 std::vector<AsioChannelCapability>& target) {
    for (long index = 0; index < count; ++index) {
      ASIOChannelInfo info{};
      info.channel = index;
      info.isInput = input;
      const auto read_result = driver->getChannelInfo(&info);
      if (read_result != ASE_OK) {
        result.error = AsioErrorText(driver, "Reading ASIO channel information",
                                     read_result);
        return false;
      }
      info.name[sizeof(info.name) - 1] = '\0';
      auto name = AnsiToUtf8(info.name);
      if (name.empty()) {
        name = std::string(input == ASIOTrue ? "Input " : "Output ") +
               std::to_string(index);
      }
      target.push_back({.index = static_cast<std::int32_t>(index),
                        .name = std::move(name)});
    }
    return true;
  };
  if (!read_channels(input_count, ASIOTrue, result.input_channels) ||
      !read_channels(output_count, ASIOFalse, result.output_channels)) {
    close_driver();
    return result;
  }

  long minimum_size = 0;
  long maximum_size = 0;
  long preferred_size = 0;
  long granularity = 0;
  asio_result = driver->getBufferSize(&minimum_size, &maximum_size,
                                      &preferred_size, &granularity);
  if (asio_result != ASE_OK || minimum_size < 1 || maximum_size < minimum_size) {
    result.error = AsioErrorText(driver, "Reading ASIO buffer size", asio_result);
    close_driver();
    return result;
  }
  result.minimum_buffer_size = static_cast<std::int32_t>(minimum_size);
  result.maximum_buffer_size = static_cast<std::int32_t>(maximum_size);
  result.preferred_buffer_size = static_cast<std::int32_t>(preferred_size);
  result.buffer_granularity = static_cast<std::int32_t>(granularity);

  ASIOSampleRate current_rate = 0.0;
  if (driver->getSampleRate(&current_rate) == ASE_OK && current_rate > 0.0) {
    result.sample_rates.push_back(static_cast<double>(current_rate));
  }
  constexpr std::array<double, 5> common_rates = {44100.0, 48000.0, 88200.0,
                                                   96000.0, 192000.0};
  for (const auto rate : common_rates) {
    if (driver->canSampleRate(static_cast<ASIOSampleRate>(rate)) == ASE_OK &&
        std::none_of(result.sample_rates.begin(), result.sample_rates.end(),
                     [rate](const double existing) {
                       return std::abs(existing - rate) < 0.5;
                     })) {
      result.sample_rates.push_back(rate);
    }
  }
  std::sort(result.sample_rates.begin(), result.sample_rates.end());
  result.success = true;
  close_driver();
  return result;
}

auto ShowAsioControlPanel(const std::string& driver_id,
                          const std::string& driver_name, void* system_window)
    -> AsioControlPanelResult {
  AsioControlPanelResult result;
  AsioDriverList drivers;
  const auto driver_index = FindDriver(drivers, driver_id, driver_name);
  if (driver_index < 0) {
    result.error = "The selected ASIO driver was not found.";
    return result;
  }
  void* raw_driver = nullptr;
  if (drivers.asioOpenDriver(driver_index, &raw_driver) != 0 ||
      raw_driver == nullptr) {
    result.error = "The selected ASIO driver could not be opened.";
    return result;
  }
  auto* driver = static_cast<IASIO*>(raw_driver);
  const auto close_driver = [&]() {
    static_cast<void>(drivers.asioCloseDriver(driver_index));
  };
  auto* window = system_window != nullptr
                     ? system_window
                     : static_cast<void*>(GetForegroundWindow());
  if (driver->init(window) == ASIOFalse) {
    result.error = ErrorText(driver, "Initializing ASIO");
    close_driver();
    return result;
  }
  const auto control_result = driver->controlPanel();
  if (control_result != ASE_OK) {
    result.error = AsioErrorText(driver, "Opening the ASIO control panel",
                                 control_result);
    close_driver();
    return result;
  }
  result.success = true;
  close_driver();
  return result;
}

}  // namespace solo::audio

#else

namespace solo::audio {

auto ProbeAsioDriver(const std::string&, const std::string&, void*)
    -> AsioDriverCapabilities {
  return {.error = "ASIO support is disabled or unavailable."};
}

auto ShowAsioControlPanel(const std::string&, const std::string&, void*)
    -> AsioControlPanelResult {
  return {.error = "ASIO support is disabled or unavailable."};
}

}  // namespace solo::audio

#endif
