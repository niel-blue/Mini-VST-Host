#pragma once

#include <Windows.h>

#include <optional>
#include <vector>

#include "plugin/plugin_host.h"

namespace solo::app {

auto SelectPluginClass(HWND owner, HINSTANCE instance,
                       const std::vector<solo::plugin::PluginClassInfo>& classes)
    -> std::optional<std::size_t>;

}  // namespace solo::app
