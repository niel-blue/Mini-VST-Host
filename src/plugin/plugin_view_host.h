#pragma once

#include <memory>
#include <string>

#include <Windows.h>

#include "pluginterfaces/gui/iplugview.h"

namespace solo::plugin {

class PluginViewHost final {
 public:
  PluginViewHost() = default;
  ~PluginViewHost();

  PluginViewHost(const PluginViewHost&) = delete;
  auto operator=(const PluginViewHost&) -> PluginViewHost& = delete;

  auto Attach(Steinberg::IPlugView* view, HWND parent) -> bool;
  void Detach();
  // Notify an attached editor of the monitor's effective DPI.  The VST3
  // content-scale interface is optional; unsupported editors are left at
  // their native behavior and are never bitmap-scaled by the host.
  void OnDpiChanged(UINT dpi);

  [[nodiscard]] auto Window() const -> HWND { return window_; }
  // The editor's native size is the authority for the host window.  The
  // outer host window must not stretch the VSTGUI frame, otherwise controls
  // and their hit-test/tooltip rectangles no longer match the editor layout.
  [[nodiscard]] auto PreferredSize() const -> SIZE { return preferred_size_; }
  // This is the VST3 editor's explicit user-resize capability.  A host must
  // not infer resizability from the initial rectangle or from a later plugin
  // resize request, because fixed-size editors may still request a one-off
  // resize (for example after a DPI change).
  [[nodiscard]] auto CanResize() const noexcept -> bool { return can_resize_; }
  [[nodiscard]] auto LastError() const -> const std::string& {
    return last_error_;
  }

 private:
  class PlugFrame;

  static auto RegisterWindowClass() -> bool;
  static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                     WPARAM wparam, LPARAM lparam);
  auto ResizeView(Steinberg::IPlugView* view,
                  Steinberg::ViewRect* requested) -> Steinberg::tresult;
  void ResizeFromHost(SIZE requested);
  void SetError(std::string error);

  HWND window_ = nullptr;
  Steinberg::IPtr<Steinberg::IPlugView> view_;
  Steinberg::IPtr<Steinberg::IPlugFrame> frame_;
  bool view_attached_ = false;
  bool can_resize_ = false;
  bool applying_resize_ = false;
  SIZE preferred_size_{};
  std::string last_error_;
};

}  // namespace solo::plugin
