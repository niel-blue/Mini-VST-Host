// Copyright (c) 2024-2026 Project Beatrice and Contributors (adapted portions)
// The registry boundary is based on Beatrice Forge Standalone's
// asio_driver_registry. It deliberately enumerates registrations without
// opening third-party drivers; the selected driver is opened only by
// AsioBackend after the user has chosen it.

#include "audio/asio_driver_registry.h"

#if defined(_WIN32) && defined(MINI_ENABLE_ASIO)

// The Steinberg helper is an ANSI translation unit. Keep its preprocessor
// environment local so the rest of the Unicode Win32 application is not
// affected.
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

#include <array>
#include <string>
#include <utility>

namespace solo::audio {
namespace {

auto ToUtf8(const char* text) -> std::string {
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

auto DriverPathExists(AsioDriverList& drivers, const long index) -> bool {
  std::array<char, MAXPATHLEN> path = {};
  if (drivers.asioGetDriverPath(index, path.data(), MAXPATHLEN) != 0 ||
      path[0] == '\0') {
    // A number of drivers do not expose their DLL path through the helper;
    // retain them as selectable registry candidates and validate on open.
    return true;
  }
  const auto attributes = GetFileAttributesA(path.data());
  return attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

}  // namespace

auto AsioDriverRegistry::Enumerate(std::string& error) const
    -> std::vector<AsioDriverInfo> {
  error.clear();
  std::vector<AsioDriverInfo> result;
  AsioDriverList drivers;
  for (auto index = 0L; index < drivers.asioGetNumDev(); ++index) {
    char driver_name[MAXDRVNAMELEN] = {};
    CLSID driver_clsid = {};
    if (drivers.asioGetDriverName(index, driver_name, MAXDRVNAMELEN) != 0 ||
        driver_name[0] == '\0') {
      continue;
    }
    const auto name = ToUtf8(driver_name);
    auto id = drivers.asioGetDriverCLSID(index, &driver_clsid) == 0
                  ? GuidText(driver_clsid)
                  : std::string{};
    if (id.empty()) {
      id = name;
    }
    const auto available = DriverPathExists(drivers, index);
    result.push_back({.id = std::move(id),
                      .name = name,
                      .available = available,
                      .error = available ? std::string{}
                                         : "The ASIO driver file was not found."});
  }
  return result;
}

}  // namespace solo::audio

#else

namespace solo::audio {

auto AsioDriverRegistry::Enumerate(std::string& error) const
    -> std::vector<AsioDriverInfo> {
  error = "ASIO driver enumeration is disabled or unavailable.";
  return {};
}

}  // namespace solo::audio

#endif
