#include "plugin/plugin_view_host.h"

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>

#include <Windows.h>

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"

namespace solo::plugin {

namespace {
constexpr wchar_t kViewClassName[] = L"MiniVstHostPluginView";

auto ToClientSize(const Steinberg::ViewRect& view_rect) -> SIZE {
  return {.cx = std::max<LONG>(1, view_rect.right - view_rect.left),
          .cy = std::max<LONG>(1, view_rect.bottom - view_rect.top)};
}
}  // namespace

class PluginViewHost::PlugFrame final : public Steinberg::IPlugFrame {
 public:
  explicit PlugFrame(PluginViewHost& owner) : owner_(owner) {}
  ~PlugFrame() noexcept = default;

  Steinberg::tresult PLUGIN_API resizeView(
      Steinberg::IPlugView* view,
      Steinberg::ViewRect* new_size) override {
    return owner_.ResizeView(view, new_size);
  }

  Steinberg::tresult PLUGIN_API queryInterface(const char* iid,
                                                void** obj) override {
    if (obj == nullptr) {
      return Steinberg::kInvalidArgument;
    }
    *obj = nullptr;
    if (Steinberg::FUnknownPrivate::iidEqual(iid,
                                              Steinberg::FUnknown::iid) ||
        Steinberg::FUnknownPrivate::iidEqual(
          iid, Steinberg::IPlugFrame::iid)) {
      *obj = static_cast<Steinberg::IPlugFrame*>(this);
      addRef();
      return Steinberg::kResultTrue;
    }
    return Steinberg::kNoInterface;
  }

  Steinberg::uint32 PLUGIN_API addRef() override {
    return ++reference_count_;
  }
  Steinberg::uint32 PLUGIN_API release() override {
    const auto count = --reference_count_;
    if (count == 0) {
      delete this;
    }
    return count;
  }

 private:
  PluginViewHost& owner_;
  std::atomic<Steinberg::uint32> reference_count_ = 1;
};

PluginViewHost::~PluginViewHost() { Detach(); }

auto PluginViewHost::RegisterWindowClass() -> bool {
  static const auto registered = [] {
    WNDCLASSW klass{};
    klass.hInstance = GetModuleHandleW(nullptr);
    klass.lpfnWndProc = &PluginViewHost::WindowProc;
    klass.lpszClassName = kViewClassName;
    klass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    klass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    return RegisterClassW(&klass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
  }();
  return registered;
}

auto PluginViewHost::Attach(Steinberg::IPlugView* view, HWND parent)
    -> bool {
  Detach();
  last_error_.clear();
  if (view == nullptr || parent == nullptr) {
    SetError("The plugin editor or parent window is invalid.");
    return false;
  }
  auto candidate = Steinberg::owned(view);
  if (candidate->isPlatformTypeSupported(Steinberg::kPlatformTypeHWND) !=
      Steinberg::kResultTrue) {
    SetError("The VST3 editor does not support a Windows HWND.");
    return false;
  }
  if (!RegisterWindowClass()) {
    SetError("The plugin editor host window could not be registered.");
    return false;
  }

  Steinberg::ViewRect view_rect{};
  if (candidate->getSize(&view_rect) != Steinberg::kResultTrue ||
      view_rect.right <= view_rect.left || view_rect.bottom <= view_rect.top) {
    SetError("The VST3 editor did not provide a valid size.");
    return false;
  }
  const auto size = ToClientSize(view_rect);
  preferred_size_ = size;
  window_ = CreateWindowExW(0, kViewClassName, L"VST3 Editor",
                            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN |
                                WS_CLIPSIBLINGS,
                            0, 0, size.cx, size.cy, parent, nullptr,
                            GetModuleHandleW(nullptr), this);
  if (window_ == nullptr) {
    SetError("The plugin editor host window could not be created.");
    return false;
  }
  view_ = std::move(candidate);
  frame_ = Steinberg::owned(new PlugFrame(*this));
  if (view_->setFrame(frame_) != Steinberg::kResultTrue) {
    SetError("The VST3 editor rejected the host frame.");
    Detach();
    return false;
  }
  if (view_->attached(window_, Steinberg::kPlatformTypeHWND) !=
      Steinberg::kResultTrue) {
    SetError("The VST3 editor could not be attached to the host window.");
    Detach();
    return false;
  }
  view_attached_ = true;
  // Query this only after attached(): some editors initialize their sizing
  // policy from the native parent window and can report a false result before
  // that point.
  can_resize_ = view_->canResize() == Steinberg::kResultTrue;
  return true;
}

void PluginViewHost::Detach() {
  applying_resize_ = false;
  if (view_) {
    if (view_attached_) {
      view_->removed();
    }
    view_->setFrame(nullptr);
  }
  view_attached_ = false;
  can_resize_ = false;
  frame_ = nullptr;
  view_ = nullptr;
  preferred_size_ = {};
  if (window_ != nullptr) {
    DestroyWindow(window_);
    window_ = nullptr;
  }
}

void PluginViewHost::OnDpiChanged(const UINT dpi) {
  if (!view_ || dpi == 0) {
    return;
  }
  void* raw_support = nullptr;
  if (view_->queryInterface(Steinberg::IPlugViewContentScaleSupport::iid,
                             &raw_support) != Steinberg::kResultTrue ||
      raw_support == nullptr) {
    return;
  }
  auto support = Steinberg::IPtr<Steinberg::IPlugViewContentScaleSupport>::adopt(
      static_cast<Steinberg::IPlugViewContentScaleSupport*>(raw_support));
  const auto scale = static_cast<Steinberg::IPlugViewContentScaleSupport::ScaleFactor>(
      static_cast<float>(dpi) / static_cast<float>(USER_DEFAULT_SCREEN_DPI));
  if (support->setContentScaleFactor(scale) != Steinberg::kResultTrue) {
    return;
  }

  // A plug-in that accepts the scale is required to expose its new size via
  // getSize (or resizeView).  Query it after the notification and feed the
  // result through the same constraint/onSize path used by resizeView.
  Steinberg::ViewRect rect{};
  if (view_->getSize(&rect) == Steinberg::kResultTrue &&
      rect.right > rect.left && rect.bottom > rect.top) {
    static_cast<void>(ResizeView(view_.get(), &rect));
  }
}

auto PluginViewHost::ResizeView(Steinberg::IPlugView* view,
                                Steinberg::ViewRect* requested)
    -> Steinberg::tresult {
  if (view == nullptr || requested == nullptr || view != view_.get() ||
      window_ == nullptr) {
    return Steinberg::kInvalidArgument;
  }
  auto constrained = *requested;
  if (view->checkSizeConstraint(&constrained) != Steinberg::kResultTrue) {
    return Steinberg::kResultFalse;
  }
  const auto width = std::max<LONG>(1, constrained.right - constrained.left);
  const auto height = std::max<LONG>(1, constrained.bottom - constrained.top);
  preferred_size_ = {.cx = width, .cy = height};
  applying_resize_ = true;
  SetWindowPos(window_, nullptr, 0, 0, width, height,
               SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER);
  const auto result = view->onSize(&constrained);
  applying_resize_ = false;
  if (result != Steinberg::kResultTrue) {
    return Steinberg::kResultFalse;
  }
  // The VST3 editor owns its native size. Notify the shell so a fixed host
  // window follows a legitimate editor resize (for example after a DPI
  // change) instead of leaving the editor clipped inside the old rectangle.
  if (const auto parent = GetParent(window_); parent != nullptr) {
    RECT client{};
    GetClientRect(parent, &client);
    if (client.right != width || client.bottom != height)
      static_cast<void>(PostMessageW(parent, WM_APP + 3, 0, 0));
  }
  return Steinberg::kResultTrue;
}

void PluginViewHost::ResizeFromHost(const SIZE requested) {
  if (!can_resize_ || requested.cx <= 0 || requested.cy <= 0 ||
      view_ == nullptr || window_ == nullptr || applying_resize_) {
    return;
  }
  Steinberg::ViewRect rect{0, 0, static_cast<Steinberg::int32>(requested.cx),
                           static_cast<Steinberg::int32>(requested.cy)};
  static_cast<void>(ResizeView(view_.get(), &rect));
}

void PluginViewHost::SetError(std::string error) { last_error_ = std::move(error); }

LRESULT CALLBACK PluginViewHost::WindowProc(HWND window, UINT message,
                                             WPARAM wparam, LPARAM lparam) {
  auto* host = reinterpret_cast<PluginViewHost*>(
      GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    host = static_cast<PluginViewHost*>(create->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(host));
  }
  if (host != nullptr && message == WM_SIZE && host->view_ &&
      !host->applying_resize_) {
    const SIZE requested{static_cast<LONG>(LOWORD(lparam)),
                         static_cast<LONG>(HIWORD(lparam))};
    if (host->can_resize_) {
      host->ResizeFromHost(requested);
    } else {
      Steinberg::ViewRect rect{
          0, 0, static_cast<Steinberg::int32>(requested.cx),
          static_cast<Steinberg::int32>(requested.cy)};
      host->view_->onSize(&rect);
    }
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace solo::plugin
