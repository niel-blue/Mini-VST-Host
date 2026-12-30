#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <Windows.h>

namespace solo::app {
class PluginLibrary;

auto ShowPluginLibraryDialog(HWND owner, HINSTANCE instance,
                             PluginLibrary& library,
                             std::function<bool(std::string&)> persist)
    -> std::optional<std::filesystem::path>;

}  // namespace solo::app
