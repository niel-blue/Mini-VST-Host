#include "app/application_shell.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <sstream>
#include <commctrl.h>
#include <windowsx.h>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <Windows.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "public.sdk/source/vst/utility/uid.h"
#include "audio/asio_driver_registry.h"
#include "app/plugin_class_dialog.h"
#include "app/plugin_library_dialog.h"
#include "app/resource.h"
#include "app/shell_ui_constants.h"

namespace solo::app {

namespace {
using namespace shell_ui::layout;
using namespace shell_ui::theme;
auto WideText(const std::string& utf8) -> std::wstring;
constexpr wchar_t kWindowClassName[] = L"MiniVstHostMainWindow";
constexpr UINT kOpenPluginCommand = 1001;
constexpr UINT kClosePluginCommand = 1002;
constexpr UINT kExitCommand = 1003;
constexpr UINT kAboutCommand = 1004;
constexpr UINT kStartAudioCommand = 1005;
constexpr UINT kStopAudioCommand = 1006;
constexpr UINT kConfigureAudioCommand = 1007;
constexpr UINT kAsioControlPanelCommand = 1008;
constexpr UINT kAutoStartAudioMessage = WM_APP + 1;
constexpr UINT kPluginMessageAvailable = WM_APP + 2;
constexpr UINT kPluginViewResized = WM_APP + 3;
constexpr UINT kHeaderPowerButton = 1100;
constexpr UINT kHeaderMenuButton = 1101;
constexpr UINT kHeaderModeButton = 1102;
constexpr UINT kHeaderMinimizeButton = 1111;
constexpr UINT kHeaderMaximizeButton = 1112;
constexpr UINT kHeaderCloseButton = 1113;
constexpr UINT_PTR kAudioHealthTimerId = 1;
constexpr UINT_PTR kChainRemoveConfirmTimerId = 2;
constexpr UINT kAudioHealthIntervalMs = 250;
constexpr UINT kChainRemoveConfirmTimeoutMs = 2500;
constexpr LONG kMinimumWindowWidth =
    solo::settings::AppSettings::kMinimumWindowWidth;
constexpr LONG kMinimumWindowHeight =
    solo::settings::AppSettings::kMinimumWindowHeight;
constexpr LONG kDefaultWindowWidth =
    solo::settings::AppSettings::kDefaultWindowWidth;
constexpr LONG kDefaultWindowHeight =
    solo::settings::AppSettings::kDefaultWindowHeight;

auto Utf8Path(const std::string& value) -> std::filesystem::path {
  const auto* bytes = reinterpret_cast<const char8_t*>(value.data());
  return std::filesystem::path(std::u8string(bytes, bytes + value.size()));
}

auto Utf8Text(const std::filesystem::path& path) -> std::string {
  const auto utf8 = path.u8string();
  return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

auto ExecutableDirectory(HINSTANCE instance) -> std::filesystem::path {
  std::array<wchar_t, 32768> buffer{};
  const auto length = GetModuleFileNameW(instance, buffer.data(),
                                         static_cast<DWORD>(buffer.size()));
  if (length == 0 || length >= buffer.size()) {
    return std::filesystem::current_path();
  }
  return std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
}

auto WindowVisibleWidth(HWND window) -> LONG {
  if (window == nullptr) return 0;
  RECT visible{};
  if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                      &visible, sizeof(visible))) &&
      visible.right > visible.left) {
    return visible.right - visible.left;
  }
  RECT outer{};
  return GetWindowRect(window, &outer) != 0
             ? std::max<LONG>(0, outer.right - outer.left)
             : 0;
}

auto WindowFrameWidthInset(HWND window) -> LONG {
  RECT outer{};
  if (window == nullptr || GetWindowRect(window, &outer) == 0) return 0;
  const auto visible_width = WindowVisibleWidth(window);
  return visible_width > 0
             ? std::max<LONG>(0, (outer.right - outer.left) - visible_width)
             : 0;
}
auto IsPluginModulePath(const std::filesystem::path& path) -> bool {
  auto extension = path.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](const wchar_t character) {
                   return static_cast<wchar_t>(std::towlower(character));
                 });
  return extension == L".vst3" || extension == L".dll";
}

auto EditorChromeScale(HWND editor, int value) -> LONG {
  const auto dpi = GetDpiForWindow(editor);
  return MulDiv(value, dpi ? dpi : USER_DEFAULT_SCREEN_DPI, USER_DEFAULT_SCREEN_DPI);
}

// The plugin keeps a normal client area at (0,0). Host controls live in this
// separate non-client header, so adding toolbar controls cannot overlap a VST.
auto EditorHeaderHeight(HWND editor) -> LONG {
  return EditorChromeScale(editor, shell_ui::plugin_editor::kHeaderHeight);
}
auto EditorBorderWidth(HWND editor) -> LONG {
  return EditorChromeScale(editor, shell_ui::plugin_editor::kBorderWidth);
}

auto EditorCloseRect(HWND editor, LONG width) -> RECT {
  const auto inset = EditorChromeScale(editor, shell_ui::plugin_editor::kCloseInset);
  const auto size = EditorChromeScale(editor, shell_ui::plugin_editor::kCloseSize);
  return {width - inset - size, inset, width - inset, inset + size};
}

auto EditorGainRect(HWND editor, LONG width) -> RECT {
  const auto close = EditorCloseRect(editor, width);
  const auto minimum_left =
      EditorChromeScale(editor, shell_ui::plugin_editor::kGainMinimumLeft);
  const auto available_width =
      EditorChromeScale(editor, shell_ui::plugin_editor::kGainRegionWidth);
  const auto top =
      EditorChromeScale(editor, shell_ui::plugin_editor::kGainTop);
  const auto close_gap =
      EditorChromeScale(editor, shell_ui::plugin_editor::kGainCloseGap);
  const auto bottom =
      EditorChromeScale(editor, shell_ui::plugin_editor::kGainBottom);
  return {std::max(minimum_left, close.left - available_width), top,
          close.left - close_gap, bottom};
}

auto EditorGainValue(HWND editor) -> float {
  const auto value = reinterpret_cast<INT_PTR>(GetPropW(editor, L"MiniEditorGain"));
  return value ? static_cast<float>(value - 101) / 10.0f : 0.0f;
}

void StoreEditorGainValue(HWND editor, float db) {
  SetPropW(editor, L"MiniEditorGain", reinterpret_cast<HANDLE>(
      static_cast<INT_PTR>(std::lround(std::clamp(db, -10.0f, 10.0f) * 10.0f)) + 101));
}

auto EditorGainTrack(HWND editor, const RECT& gain) -> RECT {
  const auto left_inset = EditorChromeScale(
      editor, shell_ui::plugin_editor::kGainTrackLeftInset);
  const auto right_inset = EditorChromeScale(
      editor, shell_ui::plugin_editor::kGainTrackRightInset);
  return {gain.left + left_inset, gain.top, gain.right - right_inset,
          gain.bottom};
}

auto FixedPluginEditorOuterSize(HWND editor, const SIZE client_size) -> SIZE {
  const auto border = EditorBorderWidth(editor);
  return {client_size.cx + border * 2,
          client_size.cy + EditorHeaderHeight(editor) + border};
}

void PaintEditorChrome(HWND editor, HFONT font, bool close_only = false) {
  RECT bounds{};
  GetWindowRect(editor, &bounds);
  const LONG width = bounds.right - bounds.left;
  const LONG height = bounds.bottom - bounds.top;
  const auto header = EditorHeaderHeight(editor);
  const auto border = EditorBorderWidth(editor);
  const auto target = GetWindowDC(editor);
  if (!target || width <= 0 || header <= 0) {
    if (target) ReleaseDC(editor, target);
    return;
  }
  // Buffer only the small host header, never the plugin's client area.
  const auto dc = CreateCompatibleDC(target);
  const auto bitmap = CreateCompatibleBitmap(target, width, header);
  if (!dc || !bitmap) {
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    ReleaseDC(editor, target);
    return;
  }
  const auto old_bitmap = SelectObject(dc, bitmap);
  RECT top{0, 0, width, header};
  auto outline = CreateSolidBrush(kBorder);
  FillRect(dc, &top, outline);
  if (!close_only) {
    const RECT left{0, header, border, height};
    const RECT right{width - border, header, width, height};
    const RECT bottom{0, height - border, width, height};
    FillRect(target, &left, outline);
    FillRect(target, &right, outline);
    FillRect(target, &bottom, outline);
  }
  DeleteObject(outline);
  RECT title{border, border, width - border, header - border};
  auto fill = CreateSolidBrush(kHeaderBackground);
  FillRect(dc, &title, fill);
  DeleteObject(fill);
  const auto close = EditorCloseRect(editor, width);
  if (GetPropW(editor, L"MiniEditorCloseHover")) {
    auto hover = CreateSolidBrush(kHeaderButtonHover);
    const auto old_brush = SelectObject(dc, hover);
    const auto old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    const auto close_radius = EditorChromeScale(
        editor, shell_ui::plugin_editor::kCloseHoverRadius);
    RoundRect(dc, close.left, close.top, close.right, close.bottom,
              close_radius, close_radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(hover);
  }
  auto glyph = CreatePen(PS_SOLID, 1, kHeaderText);
  const auto old_pen = SelectObject(dc, glyph);
  const auto center_x = (close.left + close.right) / 2;
  const auto center_y = (close.top + close.bottom) / 2;
  const auto arm = EditorChromeScale(editor, shell_ui::plugin_editor::kCloseGlyphArm);
  MoveToEx(dc, center_x - arm, center_y - arm, nullptr);
  LineTo(dc, center_x + arm + 1, center_y + arm + 1);
  MoveToEx(dc, center_x + arm, center_y - arm, nullptr);
  LineTo(dc, center_x - arm - 1, center_y + arm + 1);
  SelectObject(dc, old_pen);
  DeleteObject(glyph);
  wchar_t name[512]{};
  GetWindowTextW(editor, name, static_cast<int>(std::size(name)));
  title.left = EditorChromeScale(editor, shell_ui::plugin_editor::kTitleLeftInset);
  const auto gain_rect = EditorGainRect(editor, width);
  const auto track = EditorGainTrack(editor, gain_rect);
  const float gain = EditorGainValue(editor);
  title.right = gain_rect.left - EditorChromeScale(editor, shell_ui::plugin_editor::kTitleGainGap);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, kHeaderText);
  const auto old_font = font ? SelectObject(dc, font) : nullptr;
  DrawTextW(dc, name, -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  if (track.right > track.left) {
    const LONG cy = (track.top + track.bottom) / 2;
    const auto track_thickness = EditorChromeScale(
        editor, shell_ui::plugin_editor::kGainTrackThickness);
    auto track_pen = CreatePen(PS_SOLID, track_thickness, kBorder);
    auto old = SelectObject(dc, track_pen);
    MoveToEx(dc, track.left, cy, nullptr); LineTo(dc, track.right, cy);
    const LONG zero = (track.left + track.right) / 2;
    const auto zero_tick_top = shell_ui::plugin_editor::kGainZeroTickTop;
    const auto zero_tick_bottom = shell_ui::plugin_editor::kGainZeroTickBottom;
    MoveToEx(dc, zero, cy - zero_tick_top, nullptr);
    LineTo(dc, zero, cy + zero_tick_bottom);
    SelectObject(dc, old); DeleteObject(track_pen);
    const LONG x = track.left + static_cast<LONG>((gain + 10.0f) / 20.0f * (track.right - track.left));
    auto thumb = CreateSolidBrush(kAccent);
    auto old_brush = SelectObject(dc, thumb);
    old = SelectObject(dc, GetStockObject(NULL_PEN));
    const auto radius = EditorChromeScale(editor, shell_ui::plugin_editor::kGainThumbRadius);
    Ellipse(dc, x - radius, cy - radius, x + radius + 1, cy + radius + 1);
    SelectObject(dc, old); SelectObject(dc, old_brush); DeleteObject(thumb);
    wchar_t value[32]{};
    swprintf_s(value, L"%.1f dB", static_cast<double>(gain));
    const auto value_label_gap = EditorChromeScale(
        editor, shell_ui::plugin_editor::kGainValueLabelGap);
    RECT label{track.right + value_label_gap, gain_rect.top,
               gain_rect.right, gain_rect.bottom};
    SetTextColor(dc, kMuted);
    DrawTextW(dc, value, -1, &label, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
  }
  if (font) SelectObject(dc, old_font);
  const RECT copy = close_only ? close : top;
  BitBlt(target, copy.left, copy.top, copy.right - copy.left,
         copy.bottom - copy.top, dc, copy.left, copy.top, SRCCOPY);
  SelectObject(dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
  ReleaseDC(editor, target);
}

auto HitTestEditorChrome(HWND editor, LPARAM lparam) -> LRESULT {
  RECT bounds{};
  GetWindowRect(editor, &bounds);
  const POINT point{GET_X_LPARAM(lparam) - bounds.left,
                    GET_Y_LPARAM(lparam) - bounds.top};
  const auto width = bounds.right - bounds.left;
  const auto height = bounds.bottom - bounds.top;
  const auto gain = EditorGainRect(editor, width);
  if (PtInRect(&gain, point)) return HTBORDER;
  if (GetWindowLongPtrW(editor, GWL_STYLE) & WS_THICKFRAME) {
    const auto edge = EditorChromeScale(editor, shell_ui::plugin_editor::kResizeEdge);
    const bool left = point.x < edge;
    const bool right = point.x >= width - edge;
    const bool top = point.y < edge;
    const bool bottom = point.y >= height - edge;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
  }
  const auto close = EditorCloseRect(editor, width);
  if (PtInRect(&close, point)) return HTCLOSE;
  return point.y < EditorHeaderHeight(editor) ? HTCAPTION : HTCLIENT;
}

void SetPluginEditorFrameResizable(HWND editor, const bool resizable,
                                   const SIZE preferred_size) {
  if (!editor) return;
  auto style = GetWindowLongPtrW(editor, GWL_STYLE);
  if (resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
  else style &= ~(static_cast<LONG_PTR>(WS_THICKFRAME) | WS_MAXIMIZEBOX);
  SetWindowLongPtrW(editor, GWL_STYLE, style);
  SetWindowPos(editor, nullptr, 0, 0, 0, 0,
      SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  if (preferred_size.cx > 0 && preferred_size.cy > 0) {
    const auto outer = FixedPluginEditorOuterSize(editor, preferred_size);
    SetWindowPos(editor, nullptr, 0, 0, outer.cx, outer.cy,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
}

void DrawOpenVstButton(HDC dc, const RECT& rect, const wchar_t* label,
                       const HFONT font) {
  auto fill = CreateSolidBrush(kPanelRaised);
  auto border = CreatePen(PS_SOLID, 1, kBorder);
  const auto old_brush = SelectObject(dc, fill);
  const auto old_pen = SelectObject(dc, border);
  RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, kOpenButtonCornerRadius,
    kOpenButtonCornerRadius);
  SelectObject(dc, old_pen);
  SelectObject(dc, old_brush);
  DeleteObject(border);
  DeleteObject(fill);

  const auto old_color = SetTextColor(dc, kAccent);
  const auto old_mode = SetBkMode(dc, TRANSPARENT);
  const auto old_font = font != nullptr ? SelectObject(dc, font) : nullptr;
  auto text_rect = rect;
  DrawTextW(dc, label, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  if (font != nullptr) SelectObject(dc, old_font);
  SetBkMode(dc, old_mode);
  SetTextColor(dc, old_color);
}

}  // namespace

ApplicationShell::~ApplicationShell() {
  StopAudio();
  if (plugin_host_) plugin_host_->Close();
  for (auto& entry : chain_) {
    entry.host->Close();
    if (entry.editor) DestroyWindow(entry.editor);
  }
  DestroyWindowResources();
}

void ApplicationShell::DestroyWindowResources() noexcept {
  if (window_ != nullptr) {
    KillTimer(window_, kAudioHealthTimerId);
    if (IsWindow(window_) != FALSE) {
      DestroyWindow(window_);
    }
    window_ = nullptr;
  }
  if (main_menu_ != nullptr) {
    DestroyMenu(main_menu_);
    main_menu_ = nullptr;
    theme_menu_ = nullptr;
  }
  if (header_font_ != nullptr) {
    DeleteObject(header_font_);
    header_font_ = nullptr;
  }
  if (header_mode_font_) { DeleteObject(header_mode_font_); header_mode_font_ = nullptr; }
  if (header_title_font_ != nullptr) {
    DeleteObject(header_title_font_);
    header_title_font_ = nullptr;
  }
}

auto ApplicationShell::Run(HINSTANCE instance, const int show_command) -> int {
  instance_ = instance;
  const auto executable_directory = ExecutableDirectory(instance);
  config_store_.SetPath(executable_directory / "MiniVstHost.cfg");
  auto config_result = config_store_.Load(settings_);
  shell_ui::theme::Apply(settings_.light_theme);
  has_saved_window_geometry_ = config_result.loaded();
  if (config_result.invalid()) {
    config_warning_ = config_result.error.empty()
                          ? "設定ファイルが無効なため、既定値で起動します。"
                          : "設定ファイルが無効なため、既定値で起動します: " +
                                config_result.error;
  }
  std::vector<std::filesystem::path> folders;
  folders.reserve(settings_.plugin_folders.size());
  for (const auto& folder : settings_.plugin_folders) {
    folders.push_back(Utf8Path(folder));
  }
  plugin_library_.SetFolders(std::move(folders));
  if (!CreateMainWindow(instance, show_command)) {
    return 1;
  }
  if (config_result.loaded() && !config_result.error.empty()) {
    const auto warning = WideText("一部のVST設定を復元できませんでした。該当VSTは初期設定で読み込みます。\n\n" +
                                  config_result.error);
    MessageBoxW(window_, warning.c_str(), L"VST Settings", MB_OK | MB_ICONWARNING);
  }
  chain_.reserve(128);
  plugin_host_ = std::make_unique<solo::plugin::PluginHost>();
  mode_processor_.UseSolo(plugin_host_.get());
  audio_engine_ =
      std::make_unique<solo::audio::AudioEngine>(mode_processor_);
  plugin_host_->SetConnectionMessageCallback([this] {
    if (window_ != nullptr) {
      static_cast<void>(PostMessageW(window_, kPluginMessageAvailable, 0, 0));
    }
  });
  plugin_host_->SetRestartCallback([this](Steinberg::int32 flags) {
    pending_restart_flags_.fetch_or(flags, std::memory_order_release);
  });
  LoadChain();
  if (multi_mode_ && settings_.auto_load_last_plugin && !chain_.empty())
    PostMessageW(window_, kAutoStartAudioMessage, 0, 0);
  if (!config_warning_.empty()) {
    SetStatus(config_warning_);
  } else if (!multi_mode_ && settings_.auto_load_last_plugin && !settings_.plugin_path.empty()) {
    if (LoadSavedPlugin()) {
      // Restore the previous working session completely, but let the window
      // message loop become active before an ASIO callback can start.  This
      // also keeps startup errors on the normal UI message path.
      if (PostMessageW(window_, kAutoStartAudioMessage, 0, 0) == 0) {
        SetStatus("自動音声開始を予約できませんでした。音声処理を開始してください。");
      }
    } else {
      // A package can still exist while its module, class ID, or editor is
      // invalid.  Keep the saved window size when available; use the idle
      // canvas size only when this is a first launch without saved geometry.
      SetPluginWindowFixed(false);
      if (!has_saved_window_geometry_) {
        ResizeWindowToVisibleWidth(kDefaultWindowWidth, kDefaultWindowHeight);
        LayoutChildren();
      }
    }
  }
  ResetEmptyWindowSize();
  // CreateMainWindow shows the shell before the persisted mode and chain are
  // loaded.  Redraw once the startup state is complete so a restored MULTI
  // chain is visible without requiring the user to toggle modes.
  if (window_ != nullptr) {
    RedrawWindow(window_, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  }
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

auto ApplicationShell::CreateMainWindow(HINSTANCE instance,
                                        const int show_command) -> bool {
  WNDCLASSW klass{};
  klass.hInstance = instance;
  klass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_SOLO_VST_HOST));
  klass.lpfnWndProc = &ApplicationShell::WindowProc;
  klass.lpszClassName = kWindowClassName;
  klass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  klass.hbrBackground = nullptr;
  if (RegisterClassW(&klass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }
  WNDCLASSW editor_class{};
  editor_class.hInstance = instance;
  editor_class.lpfnWndProc = &ApplicationShell::EditorWindowProc;
  editor_class.lpszClassName = L"MiniVstHostPluginEditorFrame";
  editor_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  editor_class.hbrBackground = nullptr;
  if (RegisterClassW(&editor_class) == 0 &&
      GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }  // Use a borderless popup so the standard Windows caption/buttons do not
  // compete with the VST editor.  The menu, title, and window commands are
  // drawn in one compact header.
  const auto restore_saved_size = has_saved_window_geometry_;
  const auto initial_width = settings_.multi_mode
                                 ? settings_.multi_window_width
                                 : settings_.solo_window_width;
  const auto initial_height = settings_.multi_mode
                                  ? settings_.multi_window_height
                                  : settings_.solo_window_height;
  window_ = CreateWindowExW(WS_EX_APPWINDOW, kWindowClassName,
                           L"Mini VST Host",
                           WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX |
                               WS_MAXIMIZEBOX |
                               WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                           settings_.window_x >= 0 ? settings_.window_x
                                                   : CW_USEDEFAULT,
                           settings_.window_y >= 0 ? settings_.window_y
                                                   : CW_USEDEFAULT,
                           restore_saved_size
                               ? std::max<LONG>(kMinimumWindowWidth,
                                                initial_width)
                               : kDefaultWindowWidth,
                           restore_saved_size
                               ? std::max<LONG>(kMinimumWindowHeight,
                                                initial_height)
                               : kDefaultWindowHeight,
                           nullptr,
                           nullptr, instance, this);
  if (window_ == nullptr) {
    return false;
  }
  // Keep Windows-owned frame colors fixed when the custom-header window
  // becomes inactive. Retain the native resizing frame and rounded corners.
  const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
  static_cast<void>(DwmSetWindowAttribute(window_, DWMWA_WINDOW_CORNER_PREFERENCE,
      &corner, sizeof(corner)));
  const BOOL dark_frame = kLightTheme ? FALSE : TRUE;
  static_cast<void>(DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE,
      &dark_frame, sizeof(dark_frame)));
  const COLORREF frame_color = kHeaderOutline;
  const COLORREF caption_color = kHeaderBackground;
  static_cast<void>(DwmSetWindowAttribute(window_, DWMWA_BORDER_COLOR,
      &frame_color, sizeof(frame_color)));
  static_cast<void>(DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR,
      &caption_color, sizeof(caption_color)));
  ResizeWindowToVisibleWidth(
      restore_saved_size
          ? std::max<LONG>(kMinimumWindowWidth, initial_width)
          : kDefaultWindowWidth,
      restore_saved_size
          ? std::max<LONG>(kMinimumWindowHeight, initial_height)
          : kDefaultWindowHeight);
  main_menu_ = CreatePopupMenu();
  if (main_menu_ == nullptr) {
    DestroyWindowResources();
    return false;
  }
  const auto append_menu_item = [](HMENU menu, UINT flags, UINT_PTR id,
                                   const wchar_t* text) {
    return AppendMenuW(menu, flags, id, text) != FALSE;
  };
  if (!append_menu_item(main_menu_, MF_STRING, kOpenPluginCommand,
                        L"VST Library...") ||
      !append_menu_item(main_menu_, MF_STRING, kClosePluginCommand,
                        L"Close VST") ||
      !append_menu_item(main_menu_, MF_SEPARATOR, 0, nullptr) ||
      !append_menu_item(main_menu_, MF_STRING, kConfigureAudioCommand,
                        L"Audio Settings...") ||
      !append_menu_item(main_menu_, MF_STRING, kAsioControlPanelCommand,
                        L"ASIO Control Panel") ||
      !append_menu_item(main_menu_, MF_SEPARATOR, 0, nullptr) ||
      !append_menu_item(main_menu_, MF_STRING, kAboutCommand, L"About") ||
      !append_menu_item(main_menu_, MF_SEPARATOR, 0, nullptr) ||
      !append_menu_item(main_menu_, MF_STRING, kExitCommand, L"Exit")) {
    DestroyWindowResources();
    return false;
  }

  theme_menu_ = CreatePopupMenu();
  if (!theme_menu_ ||
      !AppendMenuW(theme_menu_,MF_STRING,shell_ui::commands::kThemeDark,L"Dark") ||
      !AppendMenuW(theme_menu_,MF_STRING,shell_ui::commands::kThemeLight,L"Light") ||
      !InsertMenuW(main_menu_,6,MF_BYPOSITION | MF_POPUP,
                   reinterpret_cast<UINT_PTR>(theme_menu_),L"Theme")) {
    if (theme_menu_) { DestroyMenu(theme_menu_); theme_menu_=nullptr; }
    DestroyWindowResources();
    return false;
  }
  CheckMenuRadioItem(theme_menu_,shell_ui::commands::kThemeDark,shell_ui::commands::kThemeLight,
      settings_.light_theme ? shell_ui::commands::kThemeLight : shell_ui::commands::kThemeDark,MF_BYCOMMAND);
  power_button_ = CreateWindowExW(0, L"BUTTON", L"Power",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      kHeaderPowerButtonLeft, kHeaderButtonTop,
      kHeaderPowerButtonWidth, kHeaderButtonHeight, window_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kHeaderPowerButton)), instance, nullptr);
  menu_button_ = CreateWindowExW(
      0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      kHeaderMenuLeft, kHeaderButtonTop, kHeaderMenuButtonWidth,
      kHeaderButtonHeight, window_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kHeaderMenuButton)),
      instance, nullptr);
  minimize_button_ = CreateWindowExW(
      0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      0, kHeaderButtonTop, kHeaderWindowButtonWidth, kHeaderButtonHeight,
      window_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kHeaderMinimizeButton)),
      instance, nullptr);
  maximize_button_ = CreateWindowExW(
      0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      0, kHeaderButtonTop, kHeaderWindowButtonWidth, kHeaderButtonHeight,
      window_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kHeaderMaximizeButton)),
      instance, nullptr);
  mode_button_ = CreateWindowExW(0, L"BUTTON", L"SOLO",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, kHeaderModeLeft, kHeaderModeTop,
        kHeaderModeWidth, kHeaderModeHeight,
      window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kHeaderModeButton)), instance, nullptr);
  close_button_ = CreateWindowExW(
      0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      0, kHeaderButtonTop, kHeaderWindowButtonWidth, kHeaderButtonHeight,
      window_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kHeaderCloseButton)),
      instance, nullptr);
  if (power_button_ == nullptr || mode_button_ == nullptr || menu_button_ == nullptr ||
      minimize_button_ == nullptr ||
      maximize_button_ == nullptr || close_button_ == nullptr) {
    DestroyWindowResources();
    return false;
  }
  header_mode_font_ = CreateFontW(kHeaderModeFontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
  header_font_ = CreateFontW(kHeaderFontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
  header_title_font_ = CreateFontW(
      -12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
      DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
  if (header_font_ != nullptr) {
    for (const auto button : {power_button_, menu_button_, mode_button_, minimize_button_,
                              maximize_button_, close_button_}) {
      SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(header_font_),
                   TRUE);
    }
  }
  // The parent can receive its first WM_SIZE before these child controls are
  // created.  Apply the initial geometry explicitly so the right-side window
  // commands cannot remain at their CreateWindowEx placeholder (0, 3).
  LayoutChildren();
  ShowWindow(window_, show_command);
  UpdateWindow(window_);
  // Backend callbacks/workers only publish atomic state.  The UI thread
  // periodically consumes that state and performs the lifecycle stop so a
  // device removal or ASIO reset cannot release VST objects from audio code.
  SetTimer(window_, kAudioHealthTimerId, kAudioHealthIntervalMs, nullptr);
  return true;
}

auto ApplicationShell::LoadSavedPlugin() -> bool {
  if (!plugin_host_ || settings_.plugin_path.empty()) {
    return false;
  }
  const auto path = Utf8Path(settings_.plugin_path);
  std::error_code path_error;
  if (!std::filesystem::exists(path, path_error) || path_error) {
    SetStatus("保存されたVSTが見つかりません: " + settings_.plugin_path);
    return false;
  }
  if (!IsPluginModulePath(path)) {
    SetStatus("保存されたパスはVSTパッケージではありません（.vst3.disabledは無効化済みです）。");
    return false;
  }
  std::optional<VST3::UID> selected_class;
  if (!settings_.plugin_class_id.empty()) {
    const auto parsed = VST3::UID::fromString(settings_.plugin_class_id);
    if (!parsed) {
      SetStatus("保存されたVSTクラスIDが無効です。プラグインを選択してください。");
      return false;
    }
    selected_class = *parsed;
  }
  const auto persisted_state =
      selected_class.has_value()
          ? LoadStoredPluginState(path, settings_.plugin_class_id)
          : std::optional<solo::plugin::PluginState>{};
  if (!plugin_host_->Load(path, selected_class, window_, persisted_state)) {
    SetStatus("保存されたVSTを読み込めません: " + plugin_host_->LastError());
    return false;
  }
  if (!plugin_host_->StateWarning().empty()) {
    SetStatus("保存済みVST状態を復元できません: " +
              plugin_host_->StateWarning());
  }
  UpdateWindowTitle();
  SetPluginWindowFixed(!plugin_host_->ViewCanResize());
  // Start a resizable editor at the size it requested during Attach.  The
  // subsequent WM_SIZE path will take over and keep it synchronized with the
  // outer window while the user drags the frame.
  if (!has_saved_window_geometry_) ResizeWindowToPlugin();
  LayoutChildren();
  SetStatus("保存されたVST準備済み（オーディオ停止中）");
  return true;
}

auto ApplicationShell::LoadStoredPluginState(
    const std::filesystem::path& plugin_path, const std::string& class_id)
    -> std::optional<solo::plugin::PluginState> {
  const auto path_text = Utf8Text(plugin_path);
  const auto stored = std::find_if(
      settings_.plugin_states.begin(), settings_.plugin_states.end(),
      [&](const solo::settings::StoredPluginState& entry) {
        return entry.path == path_text && entry.class_id == class_id;
      });
  if (stored != settings_.plugin_states.end()) {
    return solo::plugin::PluginState{.component = stored->component,
                                     .controller = stored->controller};
  }

  return std::nullopt;
}

auto ApplicationShell::SaveCurrentPluginState(const bool persist) -> bool {
  if (plugin_host_ == nullptr || !plugin_host_->IsLoaded()) {
    return true;
  }
  solo::plugin::PluginState state;
  std::string error;
  if (!plugin_host_->CaptureState(state, error)) {
    SetStatus("VST固有状態を保存できません: " +
              (error.empty() ? std::string("状態取得に失敗しました。") : error));
    return false;
  }
  const auto& plugin_path = plugin_host_->PluginPath();
  const auto class_id = plugin_host_->PluginClassId();
  const auto path_text = Utf8Text(plugin_path);
  const auto found = std::find_if(
      settings_.plugin_states.begin(), settings_.plugin_states.end(),
      [&](const solo::settings::StoredPluginState& entry) {
        return entry.path == path_text && entry.class_id == class_id;
      });
  solo::settings::StoredPluginState saved{
      .path = path_text,
      .class_id = class_id,
      .component = std::move(state.component),
      .controller = std::move(state.controller)};
  if (found == settings_.plugin_states.end()) {
    settings_.plugin_states.push_back(std::move(saved));
  } else {
    *found = std::move(saved);
  }
  if (persist && !PersistConfig(error)) {
    SetStatus("VST固有CFGの保存に失敗しました: " +
              (error.empty() ? std::string("設定を書き込めませんでした。") : error));
    return false;
  }
  return true;
}

auto ApplicationShell::OpenPlugin() -> bool {
  if (multi_mode_) return OpenMultiPlugin();
  const auto selected_path =
      ShowPluginLibraryDialog(window_, instance_, plugin_library_,
          [this](std::string& error) { return PersistConfig(error); });
  if (!selected_path) return false;
  const auto path = *selected_path;
  // Stop audio before inspecting a new package. This keeps module loading
  // away from the realtime processing callback.
  const auto was_audio_running =
      audio_engine_ != nullptr && audio_engine_->IsRunning();
  if (was_audio_running) {
    StopAudio();
  }
  const auto resume_previous_audio = [&]() {
    if (was_audio_running && !StartAudio()) {
      SetStatus("VST選択を取り消しましたが、以前の音声処理を再開できませんでした。");
    }
  };
  std::string error;
  const auto classes = plugin_host_->ListAudioPlugins(path, error);
  if (classes.empty()) {
    resume_previous_audio();
    ShowError(error.empty() ? "VSTパッケージに対応するクラスがありません。"
                            : error);
    return false;
  }
  const auto selected = SelectPluginClass(window_, instance_, classes);
  if (!selected.has_value()) {
    resume_previous_audio();
    return false;
  }
  // PluginHost::Load() closes the currently loaded component before it
  // creates the new one.  Stop the backend first so no WASAPI worker or ASIO
  // callback can enter the component while that reverse teardown runs.
  static_cast<void>(SaveCurrentPluginState(false));
  const auto selected_class_id = classes[*selected].class_id.toString();
  const auto persisted_state =
      LoadStoredPluginState(path, selected_class_id);
  if (!plugin_host_->Load(path, classes[*selected].class_id, window_,
                          persisted_state)) {
    const auto error = plugin_host_->LastError().empty()
                           ? std::string("VSTを読み込めません。")
                           : plugin_host_->LastError();
    SetStatus("VST読み込み失敗: " + error);
    if (!plugin_host_->IsLoaded()) {
      SetPluginWindowFixed(false);
      LayoutChildren();
    }
    ShowError(error);
    return false;
  }
  if (!plugin_host_->StateWarning().empty()) {
    SetStatus("保存済みVST状態を復元できません: " +
              plugin_host_->StateWarning());
  }
  const auto plugin_utf8 = path.u8string();
  settings_.plugin_path = std::string(
      reinterpret_cast<const char*>(plugin_utf8.data()), plugin_utf8.size());
  settings_.plugin_class_id = plugin_host_->PluginClassId();
  UpdateWindowTitle();
  SetPluginWindowFixed(!plugin_host_->ViewCanResize());
  if (!plugin_host_->ViewCanResize() ||
      (!has_saved_window_geometry_ && !user_resized_window_)) {
    ResizeWindowToPlugin();
  }
  LayoutChildren();
  SetStatus("VST準備済み（オーディオ停止中）");
  if (PostMessageW(window_, kAutoStartAudioMessage, 0, 0) == 0) {
    ShowError("VST読込後のASIO自動開始を予約できませんでした。");
  }
  return true;
}

void ApplicationShell::ClosePlugin() {
  StopAudio();
  static_cast<void>(SaveCurrentPluginState(false));
  if (plugin_host_) {
    plugin_host_->Close();
  }
  SetPluginWindowFixed(false);
  UpdateWindowTitle();
  settings_.plugin_path.clear();
  settings_.plugin_class_id.clear();
  ResetEmptyWindowSize();
  LayoutChildren();
  std::string error;
  if (!PersistConfig(error)) ShowError("VST削除後の設定を保存できませんでした: " + error);
  SetStatus("VSTを開いてください。");
}

auto ApplicationShell::StartAudio() -> bool {
  if (!mode_processor_.HasPlugin() || !audio_engine_ ||
      (!multi_mode_ && (!plugin_host_ || !plugin_host_->IsLoaded()))) {
    ShowError("先にVSTプラグインを読み込んでください。");
    return false;
  }

  if (settings_.backend == solo::settings::AudioBackend::kAsio) {
#if defined(_WIN32) && defined(MINI_ENABLE_ASIO)
    solo::audio::AsioDriverRegistry registry;
    std::string error;
    const auto drivers = registry.Enumerate(error);
    if (drivers.empty()) {
      ShowError(error.empty() ? "利用可能なASIOドライバーがありません。" : error);
      return false;
    }
    const solo::audio::AsioDriverInfo* selected = nullptr;
    for (const auto& driver : drivers) {
      if (!settings_.asio_driver_id.empty() &&
          driver.id == settings_.asio_driver_id) {
        selected = &driver;
        break;
      }
    }
    if (selected == nullptr && settings_.asio_driver_id.empty() &&
        !settings_.asio_driver_name.empty()) {
      for (const auto& driver : drivers) {
        if (driver.name == settings_.asio_driver_name) {
          selected = &driver;
          break;
        }
      }
    }
    if (selected == nullptr) {
      ShowError("保存されたASIOドライバーが見つかりません。オーディオ設定を確認してください。");
      return false;
    }
    if (!selected->available) {
      ShowError(selected->error.empty()
                    ? "選択されたASIOドライバーを利用できません。"
                    : selected->error);
      return false;
    }
    solo::audio::AudioEngineConfig config;
    config.asio.driver_id = selected->id;
    config.asio.driver_name = selected->name;
    config.asio.input_left = settings_.asio_input_left;
    config.asio.input_right = settings_.asio_input_right;
    config.asio.output_left = settings_.asio_output_left;
    config.asio.output_right = settings_.asio_output_right;
    config.asio.requested_sample_rate = settings_.sample_rate;
    config.asio.requested_buffer_size = settings_.buffer_size;
    config.asio.max_block_size = settings_.buffer_size;
    config.asio.system_window = window_;
    config.external_output_enabled = settings_.external_output_enabled;
    config.external_output_device_id = settings_.external_output_device_id;
    const auto result = audio_engine_->StartAsio(config);
    if (!result.success) {
      ShowError(result.error.empty() ? "ASIO音声処理を開始できません。"
                                     : result.error);
      return false;
    }
    settings_.backend = solo::settings::AudioBackend::kAsio;
    settings_.asio_driver_id = selected->id;
    settings_.asio_driver_name = selected->name;
    if (result.sample_rate > 0.0) {
      settings_.sample_rate = result.sample_rate;
    }
    if (result.output_period_frames > 0) {
      settings_.buffer_size = static_cast<std::int32_t>(
          std::min<std::uint32_t>(result.output_period_frames, 4096));
    }
    SetStatus("処理中: ASIO（" + selected->name + ")");
    if (!result.external_output_error.empty()) {
      ShowError("ASIOモニター出力は動作していますが、外部WASAPI出力を開始できませんでした。\n" +
                result.external_output_error);
    }
    return true;
#else
    ShowError("このビルドではASIOが無効です。MINI_ENABLE_ASIO=ONで再構成してください。");
    return false;
#endif
  }

  std::string error;
  auto input_id = settings_.wasapi_input_device_id;
  auto output_id = settings_.wasapi_output_device_id;
  if (!input_id.empty() || !output_id.empty()) {
    const auto devices = audio_devices_.Enumerate(error);
    if (devices.empty() && !error.empty()) {
      ShowError(error);
      return false;
    }
    const auto has_device = [&](const std::string& id, const bool input) {
      return std::any_of(devices.begin(), devices.end(),
                         [&](const auto& device) {
                           return device.id == id &&
                                  (input ? device.is_input : device.is_output);
                         });
    };
    if (!input_id.empty() && !has_device(input_id, true)) {
      ShowError("保存されたWASAPI入力デバイスが見つかりません。オーディオ設定を確認してください。");
      return false;
    }
    if (!output_id.empty() && !has_device(output_id, false)) {
      ShowError("保存されたWASAPI出力デバイスが見つかりません。オーディオ設定を確認してください。");
      return false;
    }
  }
  if (input_id.empty()) {
    input_id = audio_devices_.DefaultInputId(error);
  }
  if (input_id.empty()) {
    ShowError(error.empty() ? "既定のWASAPI入力を取得できません。" : error);
    return false;
  }
  if (output_id.empty()) {
    output_id = audio_devices_.DefaultOutputId(error);
  }
  if (output_id.empty()) {
    ShowError(error.empty() ? "既定のWASAPI出力を取得できません。" : error);
    return false;
  }
  solo::audio::AudioEngineConfig config;
  config.wasapi.input_device_id = input_id;
  config.wasapi.output_device_id = output_id;
  config.wasapi.requested_sample_rate = settings_.sample_rate;
  config.wasapi.max_block_size = settings_.buffer_size;
  const auto result = audio_engine_->StartWasapi(config);
  if (!result.success) {
    ShowError(result.error.empty() ? "音声処理を開始できません。" : result.error);
    return false;
  }
  settings_.backend = solo::settings::AudioBackend::kWasapi;
  settings_.wasapi_input_device_id = input_id;
  settings_.wasapi_output_device_id = output_id;
  if (result.sample_rate > 0.0) {
    settings_.sample_rate = result.sample_rate;
  }
  SetStatus("処理中: WASAPI共有モード");
  return true;
}

auto ApplicationShell::ConfigureAudio() -> bool {
  const auto was_running = audio_engine_ != nullptr && audio_engine_->IsRunning();
  if (was_running) {
    StopAudio();
  }
  AudioSettingsDialog dialog(window_, instance_, settings_);
  const auto accepted = dialog.Show();
  if (!accepted) {
    if (was_running) {
      StartAudio();
    }
    return false;
  }
  static_cast<void>(SaveCurrentPluginState(false));
  SaveChain(false);
  std::string error;
  if (!PersistConfig(error)) {
    ShowError("オーディオ設定を保存できませんでした: " + error);
  }
  if (mode_processor_.HasPlugin()) return StartAudio();
  SetStatus("オーディオ設定を更新しました。");
  return true;
}

auto ApplicationShell::OpenAsioControlPanel() -> bool {
#if defined(_WIN32) && defined(MINI_ENABLE_ASIO)
  if (settings_.backend != solo::settings::AudioBackend::kAsio) {
    ShowError("ASIOを選択してからコントロールパネルを開いてください。");
    return false;
  }
  if (settings_.asio_driver_id.empty() && settings_.asio_driver_name.empty()) {
    ShowError("先にASIOドライバーを選択してください。");
    return false;
  }
  if (audio_engine_ != nullptr && audio_engine_->IsRunning()) {
    StopAudio();
  }
  const auto result = solo::audio::ShowAsioControlPanel(
      settings_.asio_driver_id, settings_.asio_driver_name, window_);
  if (!result.success) {
    ShowError(result.error.empty() ? "ASIOコントロールパネルを開けません。"
                                   : result.error);
    return false;
  }
  SetStatus("ASIOコントロールパネルを閉じました。変更後は音声処理を再開してください。");
  return true;
#else
  ShowError("このビルドではASIOが無効です。MINI_ENABLE_ASIO=ONで再構成してください。");
  return false;
#endif
}

void ApplicationShell::StopAudio() {
  if (audio_engine_ != nullptr) {
    audio_engine_->Stop();
  }
  if (plugin_host_ != nullptr && plugin_host_->IsLoaded()) {
    SetStatus("VST準備済み（音声停止中）");
  }
}

void ApplicationShell::PollAudioHealth() {
  if (power_button_) InvalidateRect(power_button_, nullptr, FALSE);
  for (auto& entry : chain_) entry.host->DrainPendingMessages();
  if (plugin_host_ != nullptr) {
    // This periodic drain is a safety net if a posted notification was
    // coalesced or rejected while the UI queue was busy.
    plugin_host_->DrainPendingMessages();
  }
  const auto restart_flags =
      pending_restart_flags_.exchange(0, std::memory_order_acquire);
  if (restart_flags != 0) {
    SetStatus("VST restart flags=" + std::to_string(restart_flags));
    constexpr auto kRequiresProcessingRestart =
        Steinberg::Vst::kReloadComponent | Steinberg::Vst::kIoChanged |
        Steinberg::Vst::kPrefetchableSupportChanged;
    bool latency_changed = false;
    if ((restart_flags & Steinberg::Vst::kLatencyChanged) != 0) {
      if (multi_mode_) {
        latency_changed = std::any_of(chain_.begin(), chain_.end(),
            [](const ChainEntry& entry) { return entry.host->HasProcessingLatencyChange(); });
      } else if (plugin_host_) {
        latency_changed = plugin_host_->HasProcessingLatencyChange();
      }
    }
    if ((restart_flags & kRequiresProcessingRestart) != 0 || latency_changed) {
      const auto was_running =
          audio_engine_ != nullptr && audio_engine_->IsRunning();
      if (was_running) {
        StopAudio();
      }
      // Rebuild processing for bus/latency changes. A full component reload
      // requires replacing the instances, so leave that request stopped.
      if (was_running &&
          (restart_flags & Steinberg::Vst::kReloadComponent) == 0) {
        if (!StartAudio()) {
          SetStatus("VSTの構成変更後に音声処理を再開できませんでした。設定を確認してください。");
        }
      } else {
        SetStatus("VSTが再設定を要求したため音声処理を停止しました。設定を確認して再開してください。");
      }
    } else {
      SetStatus("VSTからパラメーター更新通知を受け取りました。");
    }
  }

  if (audio_engine_ == nullptr || !audio_engine_->IsRunning()) {
    return;
  }

  if (settings_.backend == solo::settings::AudioBackend::kAsio) {
    const auto statistics = audio_engine_->AsioStatistics();
    const auto external_error = audio_engine_->TakeExternalOutputError();
    if (!external_error.empty()) {
      ShowError("外部WASAPI出力が停止しました。ASIOモニター出力は継続します。\n" + external_error);
    }
    if (statistics.reconfigure_requested) {
      SetStatus("ASIO reconfiguration requested");
      audio_engine_->Stop();
      // The callback only signals the request. Reset the driver here on the
      // UI thread, after callbacks have stopped, then resume the same chain.
      if (!StartAudio()) {
        SetStatus("ASIOの再設定後に音声処理を再開できませんでした。音声設定を確認してください。");
      }
      return;
    }
    if (!audio_engine_->AsioRunning()) {
      const auto error = audio_engine_->AsioLastError();
      audio_engine_->Stop();
      SetStatus(error.empty()
                    ? "ASIO音声処理が停止しました。音声設定を確認して再開してください。"
                    : "ASIO音声処理が停止しました: " + error);
    }
    return;
  }

  if (!audio_engine_->WasapiRunning()) {
    const auto error = audio_engine_->WasapiLastError();
    audio_engine_->Stop();
    SetStatus(error.empty()
                  ? "WASAPI音声処理が停止しました。デバイスを確認して再開してください。"
                  : "WASAPI音声処理が停止しました: " + error);
  }
}

void ApplicationShell::ResetEmptyWindowSize() {
  const bool empty = multi_mode_ ? chain_.empty()
      : (!plugin_host_ || !plugin_host_->IsLoaded());
  if (!empty || !window_) return;
  SetPluginWindowFixed(false);
  if (IsZoomed(window_)) ShowWindow(window_, SW_RESTORE);
  if (multi_mode_) {
    settings_.multi_window_width = kDefaultWindowWidth;
    settings_.multi_window_height = kDefaultWindowHeight;
    chain_scroll_ = 0;
  } else {
    settings_.solo_window_width = kDefaultWindowWidth;
    settings_.solo_window_height = kDefaultWindowHeight;
  }
  user_resized_window_ = false;
  ResizeWindowToVisibleWidth(kDefaultWindowWidth, kDefaultWindowHeight);
  LayoutChildren();
}

void ApplicationShell::RememberWindowGeometry() {
  if (window_ == nullptr) return;
  RECT rect{};
  if (GetWindowRect(window_, &rect) == 0) return;
  settings_.window_x = rect.left;
  settings_.window_y = rect.top;
  const auto measured_width = WindowVisibleWidth(window_);
  const auto width = std::max<LONG>(
      kMinimumWindowWidth,
      measured_width > 0 ? measured_width : rect.right - rect.left);
  const auto height = std::max<LONG>(kMinimumWindowHeight,
                                     rect.bottom - rect.top);
  if (multi_mode_) {
    settings_.multi_window_width = width;
    settings_.multi_window_height = height;
  } else {
    settings_.solo_window_width = width;
    settings_.solo_window_height = height;
  }
}

void ApplicationShell::SaveSettings() {
  if (audio_engine_ != nullptr && audio_engine_->IsRunning()) {
    StopAudio();
  }
  static_cast<void>(SaveCurrentPluginState());
  SaveChain(false);
  RememberWindowGeometry();
  if (plugin_host_ != nullptr && plugin_host_->IsLoaded()) {
    const auto& path = plugin_host_->PluginPath();
    settings_.plugin_path = Utf8Text(path);
    settings_.plugin_class_id = plugin_host_->PluginClassId();
  }
  std::string error;
  if (!PersistConfig(error)) {
    config_warning_ = error.empty() ? "設定ファイルを保存できませんでした。" : error;
    SetStatus("設定保存失敗: " + config_warning_);
  }
}

auto ApplicationShell::PersistConfig(std::string& error) -> bool {
  settings_.config_version = solo::settings::AppSettings::kCurrentConfigVersion;
  settings_.multi_mode = multi_mode_;
  settings_.plugin_folders.clear();
  settings_.plugin_folders.reserve(plugin_library_.Folders().size());
  for (const auto& folder : plugin_library_.Folders()) {
    settings_.plugin_folders.push_back(Utf8Text(folder));
  }
  if (!config_store_.Save(settings_, error)) return false;
  return true;
}

void ApplicationShell::SetStatus(const std::string& message) const {
  const auto wide_size = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1,
                                             nullptr, 0);
  std::wstring wide(static_cast<std::size_t>(std::max(1, wide_size)), L'\0');
  if (wide_size > 0) {
    MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wide.data(),
                        wide_size);
  }
  // The compact shell deliberately has no status bar.  Keep lifecycle
  // diagnostics available to a debugger instead of silently discarding them.
  OutputDebugStringW(L"[MiniVstHost] ");
  OutputDebugStringW(wide.c_str());
  OutputDebugStringW(L"\n");
}

void ApplicationShell::UpdateWindowTitle() {
  if (window_ == nullptr) {
    return;
  }
  SetWindowTextW(window_, L"Mini VST Host");
}

void ApplicationShell::ShowError(const std::string& message) const {
  const auto wide_size = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1,
                                             nullptr, 0);
  std::wstring wide(static_cast<std::size_t>(std::max(1, wide_size)), L'\0');
  if (wide_size > 0) {
    MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wide.data(), wide_size);
  }
  MessageBoxW(window_, wide.c_str(), L"Mini VST Host", MB_OK | MB_ICONERROR);
}

void ApplicationShell::SetLightTheme(bool light, bool persist) {
  settings_.light_theme = light;
  shell_ui::theme::Apply(light);
  if(theme_menu_) CheckMenuRadioItem(theme_menu_,shell_ui::commands::kThemeDark,
      shell_ui::commands::kThemeLight,light ? shell_ui::commands::kThemeLight : shell_ui::commands::kThemeDark,MF_BYCOMMAND);
  const auto redraw=[](HWND window) {
    if(!window) return;
    const BOOL dark = kLightTheme ? FALSE : TRUE;
    DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&kHeaderOutline,sizeof(kHeaderOutline));
    DwmSetWindowAttribute(window,DWMWA_CAPTION_COLOR,&kHeaderBackground,sizeof(kHeaderBackground));
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
  };
  redraw(window_);
  for(const auto& entry : chain_) redraw(entry.editor);
  if(persist) {
    std::string error;
    if(!PersistConfig(error)) SetStatus(error);
  }
}
void ApplicationShell::ShowHeaderMenu(const HMENU menu, const HWND anchor) {
  if (menu == nullptr || anchor == nullptr || window_ == nullptr) {
    return;
  }
  RECT anchor_rect{};
  if (GetWindowRect(anchor, &anchor_rect) == 0) {
    return;
  }
  TrackPopupMenuEx(menu, TPM_LEFTALIGN | TPM_TOPALIGN, anchor_rect.left,
                  anchor_rect.bottom, window_, nullptr);
}

auto ApplicationShell::DrawHeaderButton(
    const DRAWITEMSTRUCT& draw_item) -> bool {
  if (draw_item.CtlType != ODT_BUTTON || draw_item.hwndItem == nullptr) {
    return false;
  }
  const auto control_id = static_cast<UINT>(GetDlgCtrlID(draw_item.hwndItem));
  const auto is_menu_control = control_id == kHeaderMenuButton || control_id == kHeaderPowerButton;
  const auto is_window_control =
      control_id == kHeaderMinimizeButton ||
      control_id == kHeaderMaximizeButton || control_id == kHeaderCloseButton;
  const auto is_close_control = control_id == kHeaderCloseButton;
  const auto pressed = (draw_item.itemState & ODS_SELECTED) != 0;
  const auto disabled = (draw_item.itemState & ODS_DISABLED) != 0;
  const auto focused = (draw_item.itemState & ODS_FOCUS) != 0;
  // rcItem is valid in the supplied DC, but querying the child client rect
  // here makes the geometry independent of any stale parent invalidation that
  // can occur while a borderless window is being resized.
  RECT item_rect{};
  if (GetClientRect(draw_item.hwndItem, &item_rect) == 0) {
    item_rect = draw_item.rcItem;
  }
  // Match Beatrice's compact dark controls.  The single menu command uses an
  // icon, while the three window commands remain quieter in the same strip.
  const auto menu_fill_color = is_menu_control ? kHeaderBackground : pressed ? kHeaderButtonPressed
                                       : (focused ? kHeaderButtonHover
                                                  : kHeaderButton);
  const auto fill_color =
      is_window_control
          ? ((is_close_control && (pressed || focused)) ? kHeaderCloseFill
                                                        : kHeaderBackground)
          : menu_fill_color;
  const auto text_color = kLightTheme && pressed && !is_menu_control && !is_window_control
      ? RGB(vst_base::kLight.onActionText.r,vst_base::kLight.onActionText.g,vst_base::kLight.onActionText.b)
      : disabled
                              ? kHeaderTextMuted
                              : (pressed || focused ? kHeaderTextActive
                                                     : kHeaderText);
  // BUTTON controls own their client background.  If only the rounded inner
  // shape is painted, the one-pixel remainder is left to the themed BUTTON
  // class and appears as a bright white frame.  Paint the whole item first so
  // no native frame can leak around the Beatrice-style surface.
  auto outer_background = CreateSolidBrush(kHeaderBackground);
  FillRect(draw_item.hDC, &item_rect, outer_background);
  DeleteObject(outer_background);
  auto fill = CreateSolidBrush(fill_color);
  const auto border_color = is_menu_control
      ? fill_color
      : (is_window_control
          ? ((is_close_control && (pressed || focused)) ? kHeaderCloseAccent
                                                        : kHeaderDivider)
          : (pressed || focused ? kHeaderAccent : kHeaderButtonBorder));
  auto border = CreatePen(PS_SOLID, 1, border_color);
  const auto old_brush = SelectObject(draw_item.hDC, fill);
  const auto old_pen = SelectObject(draw_item.hDC, border);
  RECT button_rect = item_rect;
  InflateRect(&button_rect, -1, -1);
  if (!is_menu_control) {
    RoundRect(draw_item.hDC, button_rect.left, button_rect.top,
              button_rect.right, button_rect.bottom,
              control_id == kHeaderModeButton ? kHeaderModeHeight : kHeaderCornerRadius,
              control_id == kHeaderModeButton ? kHeaderModeHeight : kHeaderCornerRadius);
  }
  SelectObject(draw_item.hDC, old_pen);
  SelectObject(draw_item.hDC, old_brush);
  DeleteObject(fill);
  DeleteObject(border);

  auto old_font = static_cast<HFONT>(SelectObject(draw_item.hDC,
    control_id == kHeaderModeButton && header_mode_font_ ? header_mode_font_ : header_font_));
  const auto old_text_color = SetTextColor(draw_item.hDC, text_color);
  const auto old_background_mode = SetBkMode(draw_item.hDC, TRANSPARENT);
  if (control_id == kHeaderModeButton) {
    DrawTextW(draw_item.hDC, multi_mode_ ? L"MULTI" : L"SOLO", -1, &item_rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  } else if (is_window_control) {
    const auto glyph_color =
        disabled ? kHeaderTextMuted
                 : (is_close_control && (pressed || focused)
                        ? kHeaderCloseAccent
                        : kHeaderWindowGlyph);
    const auto glyph_pen = CreatePen(PS_SOLID, 1, glyph_color);
    const auto previous_glyph_pen = SelectObject(draw_item.hDC, glyph_pen);
    const auto previous_glyph_brush =
        SelectObject(draw_item.hDC, GetStockObject(NULL_BRUSH));
    const auto center_x = (item_rect.left + item_rect.right) / 2;
    const auto center_y = (item_rect.top + item_rect.bottom) / 2;
    if (control_id == kHeaderMinimizeButton) {
      MoveToEx(draw_item.hDC, center_x - 4, center_y + 3, nullptr);
      LineTo(draw_item.hDC, center_x + 5, center_y + 3);
    } else if (control_id == kHeaderMaximizeButton) {
      if (window_ != nullptr && IsZoomed(window_) != FALSE) {
        Rectangle(draw_item.hDC, center_x - 4, center_y - 3, center_x + 6,
                  center_y + 5);
        MoveToEx(draw_item.hDC, center_x - 6, center_y - 1, nullptr);
        LineTo(draw_item.hDC, center_x + 4, center_y - 1);
      } else {
        Rectangle(draw_item.hDC, center_x - 4, center_y - 4, center_x + 5,
                  center_y + 5);
      }
    } else {
      MoveToEx(draw_item.hDC, center_x - 4, center_y - 4, nullptr);
      LineTo(draw_item.hDC, center_x + 4, center_y + 4);
      MoveToEx(draw_item.hDC, center_x + 4, center_y - 4, nullptr);
      LineTo(draw_item.hDC, center_x - 4, center_y + 4);
    }
    SelectObject(draw_item.hDC, previous_glyph_brush);
    SelectObject(draw_item.hDC, previous_glyph_pen);
    DeleteObject(glyph_pen);
  } else if (control_id == kHeaderPowerButton) {
    const bool running = audio_engine_ && audio_engine_->IsRunning() && mode_processor_.PowerEnabled();
    auto pen = CreatePen(PS_SOLID, 2, running ? kAccent : kHeaderTextMuted);
    const auto previous = SelectObject(draw_item.hDC, pen);
    const auto cx = (item_rect.left + item_rect.right) / 2;
    const auto cy = (item_rect.top + item_rect.bottom) / 2;
    Arc(draw_item.hDC, cx - 6, cy - 5, cx + 7, cy + 8,
        cx - 3, cy - 5, cx + 3, cy - 5);
    MoveToEx(draw_item.hDC, cx, cy - 7, nullptr);
    LineTo(draw_item.hDC, cx, cy + 1);
    SelectObject(draw_item.hDC, previous); DeleteObject(pen);
  } else if (is_menu_control) {
    const auto glyph_color = disabled ? kHeaderTextMuted
        : (pressed || focused ? kHeaderAccent : kHeaderWindowGlyph);
    const auto center_x = (item_rect.left + item_rect.right) / 2;
    const auto center_y = (item_rect.top + item_rect.bottom) / 2;
    constexpr std::array<int, 3> widths{12, 8, 12};
    constexpr std::array<int, 3> offsets{-4, 0, 4};
    auto glyph_brush = CreateSolidBrush(glyph_color);
    const auto old_glyph_brush = SelectObject(draw_item.hDC, glyph_brush);
    const auto old_glyph_pen = SelectObject(draw_item.hDC, GetStockObject(NULL_PEN));
    for (std::size_t index = 0; index < widths.size(); ++index) {
      const auto left = center_x - widths[index] / 2;
      const auto top = center_y + offsets[index] - 1;
      RoundRect(draw_item.hDC, left, top, left + widths[index], top + 3, 3, 3);
    }
    SelectObject(draw_item.hDC, old_glyph_pen);
    SelectObject(draw_item.hDC, old_glyph_brush);
    DeleteObject(glyph_brush);
  }
  SetBkMode(draw_item.hDC, old_background_mode);
  SetTextColor(draw_item.hDC, old_text_color);
  SelectObject(draw_item.hDC, old_font);
  return true;
}

void ApplicationShell::LayoutChildren() {
  if (window_ == nullptr) {
    return;
  }
  RECT client{};
  GetClientRect(window_, &client);
  const auto client_width = std::max<LONG>(0, client.right - client.left);
  const auto client_height = std::max<LONG>(0, client.bottom - client.top);
  if (power_button_) {
    SetWindowPos(power_button_, nullptr, kHeaderPowerButtonLeft,
                 kHeaderButtonTop, kHeaderPowerButtonWidth,
                 kHeaderButtonHeight, SWP_NOACTIVATE | SWP_NOZORDER);
  }
  if (mode_button_) {
    SetWindowPos(mode_button_, nullptr, kHeaderModeLeft, kHeaderModeTop,
                 kHeaderModeWidth, kHeaderModeHeight, SWP_NOZORDER);
  }
  if (menu_button_ != nullptr) {
    SetWindowPos(menu_button_, nullptr, kHeaderMenuLeft,
                 kHeaderButtonTop, kHeaderMenuButtonWidth,
                 kHeaderButtonHeight, SWP_NOACTIVATE | SWP_NOZORDER);
  }
  const auto window_button_y = kHeaderWindowButtonTop;
  const auto close_x = client_width - kHeaderWindowRightPadding -
                       kHeaderWindowButtonWidth;
  const auto maximize_x = close_x - kHeaderWindowButtonGap -
                          kHeaderWindowButtonWidth;
  const auto minimize_x = maximize_x - kHeaderWindowButtonGap -
                          kHeaderWindowButtonWidth;
  if (minimize_button_ != nullptr) {
    SetWindowPos(minimize_button_, nullptr, minimize_x, window_button_y,
                 kHeaderWindowButtonWidth, kHeaderWindowButtonHeight,
                 SWP_NOACTIVATE | SWP_NOZORDER);
  }
  if (maximize_button_ != nullptr) {
    SetWindowPos(maximize_button_, nullptr, maximize_x, window_button_y,
                 kHeaderWindowButtonWidth, kHeaderWindowButtonHeight,
                 SWP_NOACTIVATE | SWP_NOZORDER);
    EnableWindow(maximize_button_, plugin_window_fixed_ ? FALSE : TRUE);
  }
  if (close_button_ != nullptr) {
    SetWindowPos(close_button_, nullptr, close_x, window_button_y,
                 kHeaderWindowButtonWidth, kHeaderWindowButtonHeight,
                 SWP_NOACTIVATE | SWP_NOZORDER);
  }
  // Moving an owner-drawn child does not guarantee that every pixel of its
  // old/new invalid region is repainted during a borderless resize.  Force a
  // synchronous redraw so the maximize/close glyphs cannot leave stale or
  // clipped fragments behind after the window width changes.
  const auto redraw_header_button = [](const HWND button) {
    if (button != nullptr) {
      RedrawWindow(button, nullptr, nullptr,
                   RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_UPDATENOW);
    }
  };
  redraw_header_button(power_button_);
  redraw_header_button(menu_button_);
  redraw_header_button(mode_button_);
  redraw_header_button(minimize_button_);
  redraw_header_button(maximize_button_);
  redraw_header_button(close_button_);
  RedrawWindow(window_, nullptr, nullptr,
               RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  if (!multi_mode_ && plugin_host_ != nullptr && plugin_host_->IsLoaded() &&
      plugin_host_->ViewHostWindow() != nullptr) {
    const auto preferred = plugin_host_->ViewPreferredSize();
    const auto view_can_resize = plugin_host_->ViewCanResize();
    const auto view_width = view_can_resize
                                ? std::max<LONG>(1, client_width)
                                : std::max<LONG>(1, preferred.cx);
    const auto view_height = view_can_resize
                                 ? std::max<LONG>(1, client_height -
                                                       kHeaderHeight)
                                 : std::max<LONG>(1, preferred.cy);
    SetWindowPos(plugin_host_->ViewHostWindow(), nullptr, 0, kHeaderHeight,
                 view_width, view_height,
                 SWP_NOACTIVATE | SWP_NOZORDER);
  }
}

void ApplicationShell::SetPluginWindowFixed(const bool fixed) {
  if (window_ == nullptr || plugin_window_fixed_ == fixed) {
    return;
  }
  auto style = static_cast<LONG_PTR>(GetWindowLongPtrW(window_, GWL_STYLE));
  if (fixed) {
    style &= ~(static_cast<LONG_PTR>(WS_THICKFRAME) |
               static_cast<LONG_PTR>(WS_MAXIMIZEBOX));
  } else {
    style |= static_cast<LONG_PTR>(WS_THICKFRAME | WS_MAXIMIZEBOX);
  }
  SetWindowLongPtrW(window_, GWL_STYLE, style);
  plugin_window_fixed_ = fixed;
  SetWindowPos(window_, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                   SWP_FRAMECHANGED);
}

void ApplicationShell::ResizeWindowToPlugin() {
  if (window_ == nullptr || plugin_host_ == nullptr ||
      !plugin_host_->IsLoaded()) {
    return;
  }
  const auto preferred = plugin_host_->ViewPreferredSize();
  const auto expected_width = std::max<LONG>(1, preferred.cx);
  const auto expected_height = std::max<LONG>(1, preferred.cy) + kHeaderHeight;
  RECT current_client{};
  if (GetClientRect(window_, &current_client) == 0) {
    return;
  }
  const auto current_width = current_client.right - current_client.left;
  const auto current_height = current_client.bottom - current_client.top;
  if (current_width != expected_width || current_height != expected_height) {
    ResizeWindowToClient(expected_width, expected_height);
  }
}

void ApplicationShell::ResizeWindowToClient(const LONG width, const LONG height) {
  if (window_ == nullptr) {
    return;
  }
  RECT window_rect{};
  RECT client_rect{};
  if (GetWindowRect(window_, &window_rect) == 0 ||
      GetClientRect(window_, &client_rect) == 0) {
    return;
  }
  const auto frame_width = (window_rect.right - window_rect.left) -
                           (client_rect.right - client_rect.left);
  const auto frame_height = (window_rect.bottom - window_rect.top) -
                            (client_rect.bottom - client_rect.top);
  SetWindowPos(window_, nullptr, 0, 0,
               width + frame_width, height + frame_height,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void ApplicationShell::ResizeWindowToVisibleWidth(const LONG width,
                                                   const LONG height) {
  if (window_ == nullptr) {
    return;
  }
  const auto outer_width = width + WindowFrameWidthInset(window_);
  SetWindowPos(window_, nullptr, 0, 0, outer_width, height,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

LRESULT CALLBACK ApplicationShell::WindowProc(HWND window, UINT message,
                                               WPARAM wparam, LPARAM lparam) {
  auto* shell = reinterpret_cast<ApplicationShell*>(
      GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    shell = static_cast<ApplicationShell*>(create->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(shell));
  }
  if (shell == nullptr) {
    return DefWindowProcW(window, message, wparam, lparam);
  }
  switch (message) {
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      const auto dc = BeginPaint(window, &paint);
      RECT client{};
      GetClientRect(window, &client);
      auto shell_brush = CreateSolidBrush(kShellBackground);
      FillRect(dc, &client, shell_brush);
      DeleteObject(shell_brush);
      RECT header_rect = client;
      header_rect.bottom = std::min<LONG>(header_rect.bottom, kHeaderHeight);
      auto header_brush = CreateSolidBrush(kHeaderBackground);
      FillRect(dc, &header_rect, header_brush);
      DeleteObject(header_brush);
      RECT accent_rect = header_rect;
      accent_rect.top = std::max<LONG>(header_rect.top, header_rect.bottom - 1);
      auto accent_brush = CreateSolidBrush(kHeaderDivider);
      FillRect(dc, &accent_rect, accent_brush);
      DeleteObject(accent_brush);

      // Keep the application title immediately beside the header controls.
      // The right-side window commands reserve the remaining header space.
      const auto client_width = std::max<LONG>(0, client.right - client.left);
      const auto window_controls_width =
          kHeaderWindowButtonWidth * 3 + kHeaderWindowButtonGap * 2 +
          kHeaderWindowRightPadding;
      const auto window_controls_left =
          std::max<LONG>(0, client_width - window_controls_width);
      RECT title_rect{};
      title_rect.left = kHeaderModeLeft + kHeaderModeWidth + kHeaderTitleGap;
      title_rect.right = window_controls_left - kHeaderTitleGap;
      title_rect.top = 0;
      title_rect.bottom = kHeaderHeight;
      if ((shell->header_title_font_ != nullptr ||
           shell->header_font_ != nullptr) &&
          title_rect.right > title_rect.left) {
        wchar_t title[128]{};
        GetWindowTextW(window, title, static_cast<int>(std::size(title)));
        const auto title_font = shell->header_title_font_ != nullptr
                                    ? shell->header_title_font_
                                    : shell->header_font_;
        const auto old_font =
            SelectObject(dc, static_cast<HFONT>(title_font));
        const auto old_text_color = SetTextColor(dc, kHeaderText);
        const auto old_background_mode = SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, title, -1, &title_rect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SetBkMode(dc, old_background_mode);
        SetTextColor(dc, old_text_color);
        SelectObject(dc, old_font);
      }
      if (shell->multi_mode_) {
        shell->DrawChain(dc, client);
      } else if (shell->plugin_host_ == nullptr ||
                 !shell->plugin_host_->IsLoaded()) {
        const RECT open_button{kOpenButtonHorizontalInset, kSoloOpenButtonTop,
          client.right - kOpenButtonHorizontalInset, kSoloOpenButtonBottom};
        DrawOpenVstButton(dc, open_button, L"+  Open VST",
                          shell->header_font_);
      }
      EndPaint(window, &paint);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_DRAWITEM: {
      const auto* draw_item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
      if (draw_item != nullptr && shell->DrawHeaderButton(*draw_item)) {
        return TRUE;
      }
      break;
    }
    case WM_GETMINMAXINFO: {
      auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
      if (limits != nullptr) {
        // Keep the startup canvas usable even when the user drags a border or
        // restores from a maximized state.  A loaded editor may require an
        // even larger minimum, so preserve its preferred VST dimensions.
        LONG minimum_width = kMinimumWindowWidth;
        LONG minimum_height = kMinimumWindowHeight;
        if (shell->multi_mode_) {
          RECT outer{}, client{};
          GetWindowRect(window, &outer);
          GetClientRect(window, &client);
          const LONG frame_height =
              (outer.bottom - outer.top) - (client.bottom - client.top);
          minimum_height = kChainTop + kChainRowHeight +
                           kChainFooterHeight + frame_height;
        }
        if (!shell->multi_mode_ && shell->plugin_host_ != nullptr &&
            shell->plugin_host_->IsLoaded() &&
            !shell->plugin_host_->ViewCanResize()) {
          const auto preferred = shell->plugin_host_->ViewPreferredSize();
          minimum_width = std::max<LONG>(minimum_width, preferred.cx);
          minimum_height = std::max<LONG>(
              minimum_height, preferred.cy + kHeaderHeight);
        }
        limits->ptMinTrackSize.x =
            minimum_width + WindowFrameWidthInset(window);
        limits->ptMinTrackSize.y = minimum_height;
        return 0;
      }
      break;
    }
    case WM_NCHITTEST: {
      POINT point{static_cast<LONG>(static_cast<short>(LOWORD(lparam))),
                  static_cast<LONG>(static_cast<short>(HIWORD(lparam)))};
      ScreenToClient(window, &point);
      if (point.y >= 0 && point.y < kHeaderHeight) {
        const auto child = ChildWindowFromPointEx(
            window, point, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
        if (child == shell->mode_button_ ||
            child == shell->menu_button_ || child == shell->power_button_ ||
            child == shell->minimize_button_ ||
            child == shell->maximize_button_ ||
            child == shell->close_button_) {
          return HTCLIENT;
        }
        return HTCAPTION;
      }
      break;
    }
    case WM_COMMAND:
      switch (LOWORD(wparam)) {
        case shell_ui::commands::kThemeDark:
          shell->SetLightTheme(false);
          return 0;
        case shell_ui::commands::kThemeLight:
          shell->SetLightTheme(true);
          return 0;
        case kHeaderModeButton:
          shell->SwitchMode();
          return 0;
        case kHeaderPowerButton:
          if (shell->audio_engine_ && shell->audio_engine_->IsRunning()) {
            shell->mode_processor_.SetPower(!shell->mode_processor_.PowerEnabled());
          } else if (shell->mode_processor_.HasPlugin()) {
            shell->mode_processor_.SetPower(true);
            shell->StartAudio();
          }
          InvalidateRect(shell->power_button_, nullptr, FALSE);
          return 0;
        case kHeaderMenuButton:
          shell->ShowHeaderMenu(shell->main_menu_,
                                reinterpret_cast<HWND>(lparam));
          return 0;
        case kHeaderMinimizeButton:
          // Route through the same system-command path used by the native
          // caption button so Windows can apply its normal minimize animation.
          SendMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
          return 0;
        case kHeaderMaximizeButton:
          if (!shell->plugin_window_fixed_) {
            SendMessageW(window, WM_SYSCOMMAND,
                         IsZoomed(window) != FALSE ? SC_RESTORE : SC_MAXIMIZE,
                         0);
          }
          return 0;
        case kHeaderCloseButton:
          SendMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
          return 0;
        case kOpenPluginCommand:
          shell->OpenPlugin();
          return 0;
        case kClosePluginCommand:
          if (!shell->multi_mode_) shell->ClosePlugin();
          return 0;
        case kStartAudioCommand:
          shell->StartAudio();
          return 0;
        case kStopAudioCommand:
          shell->StopAudio();
          return 0;
        case kConfigureAudioCommand:
          shell->ConfigureAudio();
          return 0;
        case kAsioControlPanelCommand:
          shell->OpenAsioControlPanel();
          return 0;
        case kExitCommand:
          SendMessageW(window, WM_CLOSE, 0, 0);
          return 0;
        case kAboutCommand:
          MessageBoxW(window, L"Mini VST Host 0.1.0\nSerial VST2/VST3 host",
                      L"バージョン情報", MB_OK | MB_ICONINFORMATION);
          return 0;
        default:
          break;
      }
      break;
    case WM_LBUTTONDOWN:
      if (shell->multi_mode_) {
        shell->HandleChainClick({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
      }
      if ((shell->plugin_host_ == nullptr || !shell->plugin_host_->IsLoaded()) &&
          GET_Y_LPARAM(lparam) >= 42 && GET_Y_LPARAM(lparam) < 70) {
        shell->OpenPlugin();
        return 0;
      }
      break;
    case WM_MOUSEMOVE:
      if (shell->multi_mode_ && shell->drag_index_ >= 0 && (wparam & MK_LBUTTON)) {
        const int y = GET_Y_LPARAM(lparam);
        RECT client{};
        GetClientRect(window, &client);
        const int target = (y - kChainTop + shell->chain_scroll_) / kChainRowHeight;
        if (y >= kChainTop && y < client.bottom - kChainFooterHeight && target >= 0 &&
            target < static_cast<int>(shell->chain_.size()) && target != shell->drag_index_) {
          shell->MoveChainPlugin(shell->drag_index_, target);
          shell->drag_index_ = target;
        }
        return 0;
      }
      break;
    case WM_LBUTTONUP:
      if (shell->drag_index_ >= 0) shell->SaveChain();
      shell->drag_index_ = -1;
      if (GetCapture() == window) ReleaseCapture();
      if (shell->drag_audio_was_running_) {
        shell->drag_audio_was_running_ = false;
        shell->StartAudio();
      }
      return 0;
    case WM_MOUSEWHEEL:
      if (shell->multi_mode_) {
        shell->ClearPendingChainRemoval();
        RECT client{}; GetClientRect(window, &client);
        const int maximum = std::max<int>(0, static_cast<int>(shell->chain_.size()) *
            kChainRowHeight - static_cast<int>(client.bottom - kChainFooterHeight - kChainTop));
        shell->chain_scroll_ = std::clamp<int>(shell->chain_scroll_ -
            GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA * kChainRowHeight, 0, maximum);
        InvalidateRect(window, nullptr, TRUE);
        return 0;
      }
      break;
    case WM_SIZING:
      shell->user_resized_window_ = true;
      break;
    case WM_SIZE:
      shell->LayoutChildren();
      return 0;
    case WM_DPICHANGED: {
      const auto dpi = LOWORD(wparam);
      if (shell->plugin_host_ != nullptr &&
          shell->plugin_host_->IsLoaded()) {
        shell->plugin_host_->OnDpiChanged(dpi);
      }
      const auto* suggested = reinterpret_cast<const RECT*>(lparam);
      const bool fixed_editor = shell->plugin_host_ != nullptr &&
          shell->plugin_host_->IsLoaded() &&
          !shell->plugin_host_->ViewCanResize();
      if (!fixed_editor && suggested != nullptr) {
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
      } else if (fixed_editor) {
        shell->ResizeWindowToPlugin();
      }
      shell->LayoutChildren();
      return 0;
    }
    case WM_TIMER:
      if (wparam == kAudioHealthTimerId) {
        shell->PollAudioHealth();
        return 0;
      }
      if (wparam == kChainRemoveConfirmTimerId) {
        shell->ClearPendingChainRemoval();
        return 0;
      }
      break;
    case kAutoStartAudioMessage:
      shell->StartAudio();
      return 0;
    case kPluginMessageAvailable:
      if (shell->plugin_host_ != nullptr) shell->plugin_host_->DrainPendingMessages();
      for (auto& entry : shell->chain_) entry.host->DrainPendingMessages();
      return 0;
    case kPluginViewResized:
      shell->LayoutChildren();
      return 0;
    case WM_INITMENUPOPUP:
      if (reinterpret_cast<HMENU>(wparam) == shell->main_menu_) {
#if defined(_WIN32) && defined(MINI_ENABLE_ASIO)
        const auto enabled =
            shell->settings_.backend == solo::settings::AudioBackend::kAsio;
#else
        constexpr auto enabled = false;
#endif
        EnableMenuItem(shell->main_menu_, kAsioControlPanelCommand,
                       MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
        return 0;
      }
      break;
    case WM_CLOSE:
      shell->SaveSettings();
      // Complete plugin/audio teardown while the window is still valid.  The
      // destruction notification must only release the native window; doing
      // layout work from WM_DESTROY can re-enter SetWindowPos during teardown.
      shell->StopAudio();
      if (shell->plugin_host_) shell->plugin_host_->Close();
      for (auto& entry : shell->chain_) {
        entry.host->Close();
        if (entry.editor) DestroyWindow(entry.editor);
      }
      shell->chain_.clear();
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      KillTimer(window, kAudioHealthTimerId);
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace solo::app
namespace solo::app {
namespace {
auto WideText(const std::string& utf8) -> std::wstring {
  const int count = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
  if (count <= 0) return L"VST";
  std::wstring result(static_cast<size_t>(count), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, result.data(), count);
  result.pop_back();
  return result;
}
}

LRESULT CALLBACK ApplicationShell::EditorWindowProc(
    HWND editor, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* shell = reinterpret_cast<ApplicationShell*>(
      GetWindowLongPtrW(editor, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    shell = static_cast<ApplicationShell*>(create->lpCreateParams);
    SetWindowLongPtrW(editor, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(shell));
  }
  if (shell == nullptr) {
    return DefWindowProcW(editor, message, wparam, lparam);
  }
  const auto update_gain = [&](LONG screen_x) {
    RECT bounds{}; GetWindowRect(editor, &bounds);
    const auto area = EditorGainRect(editor, bounds.right - bounds.left);
    const auto track = EditorGainTrack(editor, area);
    if (track.right > track.left) shell->SetEditorGain(editor, -10.0f + 20.0f *
        static_cast<float>(screen_x - bounds.left - track.left) / (track.right - track.left));
  };
  if (message == WM_NCLBUTTONDOWN && wparam == HTBORDER) {
    SetPropW(editor, L"MiniEditorGainDragging", reinterpret_cast<HANDLE>(1));
    SetCapture(editor);
    update_gain(GET_X_LPARAM(lparam));
    return 0;
  }
  if (message == WM_MOUSEMOVE && GetPropW(editor, L"MiniEditorGainDragging")) {
    POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    ClientToScreen(editor, &point); update_gain(point.x); return 0;
  }
  if (message == WM_LBUTTONUP && GetPropW(editor, L"MiniEditorGainDragging")) {
    ReleaseCapture(); return 0;
  }
  if (message == WM_CAPTURECHANGED && RemovePropW(editor, L"MiniEditorGainDragging")) {
    shell->PersistEditorGain(editor); return 0;
  }
  if (message == WM_NCLBUTTONDBLCLK && wparam == HTBORDER) {
    shell->SetEditorGain(editor, 0.0f); shell->PersistEditorGain(editor); return 0;
  }
  // Replace the native caption while retaining Windows' move/resize behavior.
  switch (message) {
    case WM_CREATE: {
      const DWMNCRENDERINGPOLICY policy = DWMNCRP_DISABLED;
      DwmSetWindowAttribute(editor, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
      const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
      DwmSetWindowAttribute(editor, DWMWA_WINDOW_CORNER_PREFERENCE,
                            &corner, sizeof(corner));
      const BOOL dark_frame = kLightTheme ? FALSE : TRUE;
      DwmSetWindowAttribute(editor, DWMWA_USE_IMMERSIVE_DARK_MODE,
                            &dark_frame, sizeof(dark_frame));
      const COLORREF frame_color = kHeaderOutline;
      const COLORREF caption_color = kHeaderBackground;
      DwmSetWindowAttribute(editor, DWMWA_BORDER_COLOR,
                            &frame_color, sizeof(frame_color));
      DwmSetWindowAttribute(editor, DWMWA_CAPTION_COLOR,
                            &caption_color, sizeof(caption_color));
      return 0;
    }
    case WM_NCCALCSIZE: {
      auto* area = wparam
          ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0]
          : reinterpret_cast<RECT*>(lparam);
      const auto border = EditorBorderWidth(editor);
      area->left += border;
      area->right -= border;
      area->top += EditorHeaderHeight(editor);
      area->bottom -= border;
      return 0;
    }
    case WM_NCPAINT:
      PaintEditorChrome(editor, shell->header_title_font_);
      return 0;
    case WM_NCACTIVATE:
      // Active and inactive chrome have the same appearance.
      return TRUE;
    case WM_NCHITTEST:
      return HitTestEditorChrome(editor, lparam);
    case WM_NCMOUSEMOVE: {
      if (!GetPropW(editor, L"MiniEditorMouseTracked")) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT, editor, 0};
        if (TrackMouseEvent(&track))
          SetPropW(editor, L"MiniEditorMouseTracked", reinterpret_cast<HANDLE>(1));
      }
      const bool hover = wparam == HTCLOSE;
      if (hover != (GetPropW(editor, L"MiniEditorCloseHover") != nullptr)) {
        if (hover) SetPropW(editor, L"MiniEditorCloseHover", reinterpret_cast<HANDLE>(1));
        else RemovePropW(editor, L"MiniEditorCloseHover");
        PaintEditorChrome(editor, shell->header_title_font_, true);
      }
      return 0;
    }
    case WM_NCMOUSELEAVE:
      RemovePropW(editor, L"MiniEditorMouseTracked");
      RemovePropW(editor, L"MiniEditorClosePressed");
      if (RemovePropW(editor, L"MiniEditorCloseHover"))
        PaintEditorChrome(editor, shell->header_title_font_, true);
      return 0;
    case WM_NCLBUTTONDOWN:
      if (wparam == HTCLOSE) {
        SetPropW(editor, L"MiniEditorClosePressed", reinterpret_cast<HANDLE>(1));
        return 0;
      }
      break;
    case WM_NCLBUTTONUP:
      if (wparam == HTCLOSE) {
        if (RemovePropW(editor, L"MiniEditorClosePressed")) SendMessageW(editor, WM_CLOSE, 0, 0);
        return 0;
      }
      break;
    case WM_NCLBUTTONDBLCLK:
      if (wparam == HTCLOSE ||
          (wparam == HTCAPTION && !(GetWindowLongPtrW(editor, GWL_STYLE) & WS_THICKFRAME))) return 0;
      break;
    case WM_SETTEXT: {
      const auto result = DefWindowProcW(editor, message, wparam, lparam);
      PaintEditorChrome(editor, shell->header_title_font_);
      return result;
    }
  }
  if (message == WM_CLOSE) {
    ShowWindow(editor, SW_HIDE);
    if (shell->window_) SetForegroundWindow(shell->window_);
    return 0;
  }
  const auto found = std::find_if(shell->chain_.begin(), shell->chain_.end(),
      [editor](const ChainEntry& entry) { return entry.editor == editor; });
  auto* entry = found == shell->chain_.end() ? nullptr : &*found;
  if (entry && entry->host && entry->host->IsLoaded()) {
    if (message == WM_GETMINMAXINFO && !entry->host->ViewCanResize()) {
      auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
      const auto outer = FixedPluginEditorOuterSize(
          editor, entry->host->ViewPreferredSize());
      limits->ptMinTrackSize.x = outer.cx;
      limits->ptMinTrackSize.y = outer.cy;
      limits->ptMaxTrackSize.x = outer.cx;
      limits->ptMaxTrackSize.y = outer.cy;
      return 0;
    }
    if (message == WM_SIZE) {
      RECT client{};
      GetClientRect(editor, &client);
      const auto preferred = entry->host->ViewPreferredSize();
      const auto width = entry->host->ViewCanResize()
          ? std::max<LONG>(1, client.right) : preferred.cx;
      const auto height = entry->host->ViewCanResize()
          ? std::max<LONG>(1, client.bottom) : preferred.cy;
      const auto view = entry->host->ViewHostWindow();
      RECT current{};
      if (view) GetClientRect(view, &current);
      if (view && (current.right != width || current.bottom != height))
        SetWindowPos(view, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    } else if (message == WM_DPICHANGED) {
      entry->host->OnDpiChanged(LOWORD(wparam));
      if (entry->host->ViewCanResize()) {
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        if (suggested) SetWindowPos(editor, nullptr, suggested->left, suggested->top,
            suggested->right - suggested->left, suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
      } else {
        SetPluginEditorFrameResizable(editor, false,
                                      entry->host->ViewPreferredSize());
      }
      return 0;
    } else if (message == kPluginViewResized) {
      const auto preferred = entry->host->ViewPreferredSize();
      const auto outer = FixedPluginEditorOuterSize(editor, preferred);
      RECT current{};
      GetWindowRect(editor, &current);
      if (current.right - current.left != outer.cx || current.bottom - current.top != outer.cy)
        SetWindowPos(editor, nullptr, 0, 0, outer.cx, outer.cy,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
  }
  return DefWindowProcW(editor, message, wparam, lparam);
}

void ApplicationShell::SetEditorGain(HWND editor, float db) {
  const auto found = std::find_if(chain_.begin(), chain_.end(),
      [editor](const ChainEntry& entry) { return entry.editor == editor; });
  if (found == chain_.end()) return;
  found->output_gain_db = std::round(std::clamp(db, -10.0f, 10.0f) * 10.0f) / 10.0f;
  const auto index = static_cast<size_t>(found - chain_.begin());
  mode_processor_.SetGain(index, found->output_gain_db);
  StoreEditorGainValue(editor, found->output_gain_db);
  PaintEditorChrome(editor, header_title_font_);
}

void ApplicationShell::PersistEditorGain(HWND editor) {
  const auto found = std::find_if(chain_.begin(), chain_.end(),
      [editor](const ChainEntry& entry) { return entry.editor == editor; });
  if (found == chain_.end()) return;
  if (found->settings_index &&
      *found->settings_index < settings_.chain_plugins.size()) {
    settings_.chain_plugins[*found->settings_index].output_gain_db =
        found->output_gain_db;
  }
  std::string error;
  if (!PersistConfig(error)) SetStatus("Could not save output gain: " + error);
}

void ApplicationShell::RefreshChain() {
  if (!multi_mode_) {
    mode_processor_.UseSolo(plugin_host_.get());
    return;
  }
  std::vector<solo::audio::ModeProcessor::Slot> slots;
  slots.reserve(chain_.size());
  for (auto& entry : chain_) slots.push_back({entry.host.get(), entry.bypass, entry.mix, entry.output_gain_db});
  mode_processor_.UseMulti(std::move(slots));
}

void ApplicationShell::SwitchMode() {
  ClearPendingChainRemoval();
  StopAudio();
  RememberWindowGeometry();
  multi_mode_ = !multi_mode_;
  if (plugin_host_ && plugin_host_->ViewHostWindow())
    ShowWindow(plugin_host_->ViewHostWindow(), multi_mode_ ? SW_HIDE : SW_SHOW);
  RefreshChain();
  if (multi_mode_) {
    SetPluginWindowFixed(false);
    ResizeWindowToVisibleWidth(settings_.multi_window_width,
                            settings_.multi_window_height);
  } else {
    const bool fixed = plugin_host_ && plugin_host_->IsLoaded() &&
                       !plugin_host_->ViewCanResize();
    SetPluginWindowFixed(fixed);
    if (fixed) {
      ResizeWindowToPlugin();
    } else {
      ResizeWindowToVisibleWidth(settings_.solo_window_width,
                              settings_.solo_window_height);
    }
  }
  LayoutChildren();
  InvalidateRect(mode_button_, nullptr, TRUE);
  InvalidateRect(window_, nullptr, TRUE);
  ResetEmptyWindowSize();
  SaveChain();
}

void ApplicationShell::SaveChain(const bool persist) {
  settings_.multi_mode = multi_mode_;
  auto previous = std::move(settings_.chain_plugins);
  std::vector<solo::settings::StoredChainPlugin> updated;
  updated.reserve(chain_.size());
  for (auto& entry : chain_) {
    if (!entry.host || !entry.host->IsLoaded()) continue;
    const auto path = Utf8Text(entry.host->PluginPath());
    const auto class_id = entry.host->PluginClassId();
    solo::settings::StoredChainPlugin stored;
    if (entry.settings_index && *entry.settings_index < previous.size()) {
      auto& previous_entry = previous[*entry.settings_index];
      if (previous_entry.path == path && previous_entry.class_id == class_id) {
        stored = std::move(previous_entry);
      }
    }
    stored.path = path;
    stored.class_id = class_id;
    solo::plugin::PluginState captured;
    std::string capture_error;
    if (entry.host->CaptureState(captured, capture_error)) {
      stored.component = std::move(captured.component);
      stored.controller = std::move(captured.controller);
    }
    stored.bypass = entry.bypass;
    stored.mix = entry.mix;
    stored.output_gain_db = entry.output_gain_db;
    entry.settings_index = updated.size();
    updated.push_back(std::move(stored));
  }
  settings_.chain_plugins = std::move(updated);
  if (persist) {
    std::string error;
    if (!PersistConfig(error)) {
      SetStatus("MiniVstHost.cfgへのチェーン保存に失敗しました: " +
                (error.empty() ? std::string("設定を書き込めませんでした。") : error));
    }
  }
}

void ApplicationShell::LoadChain() {
  multi_mode_ = settings_.multi_mode;
  struct RestoreEntry {
    std::string path;
    std::string class_id;
    bool bypass = false;
    bool mix = false;
    float output_gain_db = 0.0f;
    std::optional<std::size_t> settings_index;
  };
  std::vector<RestoreEntry> restore_entries;
  restore_entries.reserve(settings_.chain_plugins.size());
  for (std::size_t index = 0; index < settings_.chain_plugins.size(); ++index) {
    const auto& stored = settings_.chain_plugins[index];
    restore_entries.push_back({
        .path = stored.path,
        .class_id = stored.class_id,
        .bypass = stored.bypass,
        .mix = stored.mix,
        .output_gain_db = stored.output_gain_db,
        .settings_index = index});
  }

  for (auto& saved : restore_entries) {
    const auto class_id = VST3::UID::fromString(saved.class_id);
    if (!class_id || chain_.size() >= 128) continue;
    const auto path = Utf8Path(saved.path);
    auto entry = ChainEntry{};
    entry.host = std::make_unique<solo::plugin::PluginHost>();
    entry.editor = CreateWindowExW(WS_EX_TOOLWINDOW,
        L"MiniVstHostPluginEditorFrame", L"VST Editor",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        480, 360, window_, nullptr, instance_, this);
    if (!entry.editor) continue;

    const auto& stored = settings_.chain_plugins[*saved.settings_index];
    const auto restored_state = solo::plugin::PluginState{
        .component = stored.component, .controller = stored.controller};
    if (!entry.host->Load(path, *class_id, entry.editor, restored_state, false)) {
      DestroyWindow(entry.editor);
      continue;
    }
    entry.host->SetConnectionMessageCallback([this] {
      if (window_) PostMessageW(window_, kPluginMessageAvailable, 0, 0);
    });
    entry.host->SetRestartCallback([this](Steinberg::int32 flags) {
      pending_restart_flags_.fetch_or(flags, std::memory_order_release);
    });
    entry.bypass = saved.bypass;
    entry.mix = saved.mix;
    entry.output_gain_db = saved.output_gain_db;
    entry.settings_index = saved.settings_index;
    StoreEditorGainValue(entry.editor, entry.output_gain_db);

    chain_.push_back(std::move(entry));
    auto& added = chain_.back();
    SetPluginEditorFrameResizable(added.editor, added.host->ViewCanResize(),
                                  added.host->ViewPreferredSize());
    SetWindowTextW(added.editor, WideText(added.host->PluginName()).c_str());
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  }
  if (multi_mode_) {
    if (plugin_host_ && plugin_host_->ViewHostWindow())
      ShowWindow(plugin_host_->ViewHostWindow(), SW_HIDE);
    if (!has_saved_window_geometry_)
      ResizeWindowToVisibleWidth(kDefaultWindowWidth, kDefaultWindowHeight);
  }
  RefreshChain();
}

auto ApplicationShell::OpenMultiPlugin() -> bool {
  if (chain_.size() >= 128) { ShowError("The chain limit is 128 plugins."); return false; }
  const auto selected_path =
      ShowPluginLibraryDialog(window_, instance_, plugin_library_,
          [this](std::string& error) { return PersistConfig(error); });
  if (!selected_path) return false;
  const auto path = *selected_path;
  const bool was_running = audio_engine_ && audio_engine_->IsRunning();
  if (was_running) StopAudio();
  auto entry = ChainEntry{};
  entry.host = std::make_unique<solo::plugin::PluginHost>();
  std::string error;
  const auto classes = entry.host->ListAudioPlugins(path, error);
  if (classes.empty()) {
    ShowError(error.empty() ? "No VST processor was found." : error);
    if (was_running) StartAudio();
    return false;
  }
  const auto selected = SelectPluginClass(window_, instance_, classes);
  if (!selected) {
    if (was_running) StartAudio();
    return false;
  }
  entry.editor = CreateWindowExW(WS_EX_TOOLWINDOW, L"MiniVstHostPluginEditorFrame", L"VST Editor",
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
      480, 360, window_, nullptr, instance_, this);
  if (!entry.editor) {
    if (was_running) StartAudio();
    return false;
  }
  const auto class_text = classes[*selected].class_id.toString();
  const auto state = LoadStoredPluginState(path, class_text);
  if (!entry.host->Load(path, classes[*selected].class_id, entry.editor, state)) {
    error = entry.host->LastError();
    DestroyWindow(entry.editor);
    ShowError(error);
    if (was_running) StartAudio();
    return false;
  }
  entry.host->SetConnectionMessageCallback([this] {
    if (window_) PostMessageW(window_, kPluginMessageAvailable, 0, 0);
  });
  entry.host->SetRestartCallback([this](Steinberg::int32 flags) {
    pending_restart_flags_.fetch_or(flags, std::memory_order_release);
  });
  if (state) {
    solo::settings::StoredChainPlugin stored;
    stored.path = Utf8Text(path);
    stored.class_id = class_text;
    stored.component = std::move(state->component);
    stored.controller = std::move(state->controller);
    settings_.chain_plugins.push_back(std::move(stored));
    entry.settings_index = settings_.chain_plugins.size() - 1U;
  }
  chain_.push_back(std::move(entry));
  auto& added = chain_.back();
  const auto preferred = added.host->ViewPreferredSize();
  SetPluginEditorFrameResizable(added.editor, added.host->ViewCanResize(), preferred);
  const auto outer = FixedPluginEditorOuterSize(added.editor, preferred);
  SetWindowTextW(added.editor, WideText(added.host->PluginName()).c_str());
  SetWindowPos(added.editor, nullptr, 0, 0, outer.cx, outer.cy,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  ShowWindow(added.editor, SW_SHOW);
  RefreshChain();
  SaveChain();
  RECT client{};
  GetClientRect(window_, &client);
  chain_scroll_ = std::max<int>(0, static_cast<int>(chain_.size()) *
      kChainRowHeight - (client.bottom - kChainFooterHeight - kChainTop));
  InvalidateRect(window_, nullptr, TRUE);
  if (was_running) StartAudio();
  return true;
}

void ApplicationShell::RemoveChainPlugin(size_t index) {
  if (index >= chain_.size()) return;
  ClearPendingChainRemoval();
  const bool was_running = audio_engine_ && audio_engine_->IsRunning();
  if (was_running) StopAudio();
  auto& entry = chain_[index];
  entry.host->Close();
  if (entry.editor) DestroyWindow(entry.editor);
  chain_.erase(chain_.begin() + static_cast<std::ptrdiff_t>(index));
  RefreshChain();
  ResetEmptyWindowSize();
  SaveChain(false);
  std::string error;
  if (!PersistConfig(error)) {
    ShowError("削除後のチェーンを保存できませんでした。\n" + error);
  }
  InvalidateRect(window_, nullptr, TRUE);
  if (was_running && !chain_.empty()) StartAudio();
}

void ApplicationShell::MoveChainPlugin(size_t from, size_t to) {
  if (from >= chain_.size() || to >= chain_.size() || from == to) return;
  ClearPendingChainRemoval();
  const bool was_running = audio_engine_ && audio_engine_->IsRunning();
  if (was_running) StopAudio();
  auto entry = std::move(chain_[from]);
  chain_.erase(chain_.begin() + static_cast<std::ptrdiff_t>(from));
  chain_.insert(chain_.begin() + static_cast<std::ptrdiff_t>(to), std::move(entry));
  RefreshChain();
  if (drag_index_ < 0) SaveChain();
  InvalidateRect(window_, nullptr, TRUE);
  if (was_running) StartAudio();
}

void ApplicationShell::ClearPendingChainRemoval() {
  if (pending_chain_remove_index_ < 0) return;
  if (window_ != nullptr) {
    KillTimer(window_, kChainRemoveConfirmTimerId);
    InvalidateRect(window_, nullptr, TRUE);
  }
  pending_chain_remove_index_ = -1;
}

void ApplicationShell::HandleChainClick(POINT point) {
  RECT client{};
  GetClientRect(window_, &client);
  const RECT add{kOpenButtonHorizontalInset,
                 client.bottom - kAddButtonTopInset,
                 client.right - kOpenButtonHorizontalInset,
                 client.bottom - kAddButtonBottomInset};
  if (PtInRect(&add, point)) {
    ClearPendingChainRemoval();
    OpenMultiPlugin();
    return;
  }
  if (point.y < kChainTop || point.y >= client.bottom - kChainFooterHeight) {
    ClearPendingChainRemoval();
    return;
  }
  const int index = (point.y - kChainTop + chain_scroll_) / kChainRowHeight;
  if (index < 0 || index >= static_cast<int>(chain_.size())) {
    ClearPendingChainRemoval();
    return;
  }
  const int row_y = kChainTop + index * kChainRowHeight - chain_scroll_;
  const RECT row{kChainCardHorizontalInset, row_y + kChainCardVerticalInset,
                 client.right - kChainCardHorizontalInset,
                 row_y + kChainRowHeight - kChainCardVerticalInset};
  const int remove_center_y = (row.top + row.bottom) / 2;
  const RECT remove{row.right - kChainRemoveRightInset - kChainRemoveWidth,
                    remove_center_y - kChainRemoveHeight / 2,
                    row.right - kChainRemoveRightInset,
                    remove_center_y + kChainRemoveHeight / 2};
  if (PtInRect(&remove, point)) {
    if (pending_chain_remove_index_ == index) {
      RemoveChainPlugin(static_cast<size_t>(index));
    } else {
      pending_chain_remove_index_ = index;
      SetTimer(window_, kChainRemoveConfirmTimerId,
               kChainRemoveConfirmTimeoutMs, nullptr);
      InvalidateRect(window_, nullptr, TRUE);
    }
    return;
  }
  ClearPendingChainRemoval();
  if (point.x >= client.right - 102) {
    auto& entry = chain_[index];
    if (entry.bypass) { entry.bypass = false; entry.mix = true; }
    else if (entry.mix) { entry.mix = false; }
    else { entry.bypass = true; }
    mode_processor_.SetMode(static_cast<size_t>(index), entry.bypass, entry.mix);
    if (entry.settings_index &&
        *entry.settings_index < settings_.chain_plugins.size()) {
      auto& stored = settings_.chain_plugins[*entry.settings_index];
      stored.bypass = entry.bypass;
      stored.mix = entry.mix;
    }
    std::string error;
    if (!PersistConfig(error)) SetStatus("Could not save processing mode: " + error);
    InvalidateRect(window_, nullptr, TRUE);
  } else if (point.x < 32) {
    drag_audio_was_running_ = audio_engine_ && audio_engine_->IsRunning();
    if (drag_audio_was_running_) StopAudio();
    drag_index_ = index;
    SetCapture(window_);
  } else {
    auto& entry = chain_[index];
    if (!entry.host->ViewHostWindow()) {
      if (!entry.host->AttachEditor(entry.editor)) {
        ShowError(entry.host->LastError());
        return;
      }
      const auto preferred = entry.host->ViewPreferredSize();
      SetPluginEditorFrameResizable(entry.editor, entry.host->ViewCanResize(), preferred);
    }
    ShowWindow(entry.editor, SW_SHOW);
    SetForegroundWindow(entry.editor);
  }
}

void ApplicationShell::DrawChain(HDC dc, const RECT& client) {
  const auto draw_rounded = [dc](const RECT& rect, const COLORREF fill_color,
                                 const COLORREF border_color, const int radius) {
    auto fill = CreateSolidBrush(fill_color);
    auto border = CreatePen(PS_SOLID, 1, border_color);
    const auto old_fill = SelectObject(dc, fill);
    const auto old_border = SelectObject(dc, border);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom,
              radius, radius);
    SelectObject(dc, old_border);
    SelectObject(dc, old_fill);
    DeleteObject(border);
    DeleteObject(fill);
  };
  const auto old_font = header_font_ != nullptr
      ? SelectObject(dc, header_font_) : nullptr;
  auto state_font = CreateFontW(kChainStateFontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
  auto chain_name_font = CreateFontW(kChainNameFontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

  auto background = CreateSolidBrush(kShellBackground);
  RECT area{0, kHeaderHeight, client.right, client.bottom};
  FillRect(dc, &area, background);
  DeleteObject(background);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, kText);

  const RECT add{kOpenButtonHorizontalInset,
                 client.bottom - kAddButtonTopInset,
                 client.right - kOpenButtonHorizontalInset,
                 client.bottom - kAddButtonBottomInset};
  DrawOpenVstButton(dc, add, L"+  Add VST", header_font_);

  const int list_bottom = client.bottom - kChainFooterHeight;
  const int visible = std::max<int>(1, list_bottom - kChainTop);
  const int total = static_cast<int>(chain_.size()) * kChainRowHeight;
  chain_scroll_ = std::clamp(chain_scroll_, 0, std::max(0, total - visible));
  const auto saved_dc = SaveDC(dc);
  IntersectClipRect(dc, 0, kChainTop, client.right, list_bottom);
  for (size_t i = 0; i < chain_.size(); ++i) {
    const int y = kChainTop + static_cast<int>(i) * kChainRowHeight - chain_scroll_;
    if (y + kChainRowHeight < kChainTop || y > list_bottom) continue;
    RECT row{kChainCardHorizontalInset, y + kChainCardVerticalInset,
              client.right - kChainCardHorizontalInset,
              y + kChainRowHeight - kChainCardVerticalInset};
    draw_rounded(row, kPanelRaised, kBorder, kChainCardCornerRadius);

    RECT handle{row.left + kChainHandleLeftInset, row.top,
                  row.left + kChainHandleLeftInset + kChainHandleWidth,
                  row.bottom};
    SetTextColor(dc, kMuted);
    DrawTextW(dc, L"≡", -1, &handle, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT title{row.left + kChainNameLeftInset, row.top,
                 row.right - kChainNameRightInset, row.bottom};
    const auto name = WideText(chain_[i].host->PluginName());
    SetTextColor(dc, kText);
    const auto old_name_font = chain_name_font != nullptr
        ? SelectObject(dc, chain_name_font) : nullptr;
    DrawTextW(dc, name.c_str(), -1, &title,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (chain_name_font != nullptr) SelectObject(dc, old_name_font);

    const bool bypassed = chain_[i].bypass;
    const bool mixed = !bypassed && chain_[i].mix;
    RECT bypass{row.right - kChainModeRightInset - kChainModeWidth,
                  row.top + kChainModeVerticalInset,
                  row.right - kChainModeRightInset,
                  row.bottom - kChainModeVerticalInset};
    const auto mode_fill = mixed ? kModeMixFill
                                 : bypassed ? kModeBypassFill : kModeOnFill;
    const auto mode_border = mixed ? kModeMixBorder
                                   : bypassed ? kModeBypassBorder : kModeOnBorder;
    draw_rounded(bypass, mode_fill, mode_border, kChainModeCornerRadius);
    RECT state_text{bypass.left + 1, bypass.top,
                    bypass.right - 1, bypass.bottom};
    SetTextColor(dc, bypassed ? kModeBypassText : kText);
    const auto old_state_font = state_font != nullptr
        ? SelectObject(dc, state_font) : nullptr;
    DrawTextW(dc, mixed ? L"MIX" : bypassed ? L"BYPASS" : L"ON", -1,
              &state_text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (state_font != nullptr) SelectObject(dc, old_state_font);

    const int remove_center_y = (row.top + row.bottom) / 2;
    RECT remove{row.right - kChainRemoveRightInset - kChainRemoveWidth,
                remove_center_y - kChainRemoveHeight / 2,
                row.right - kChainRemoveRightInset,
                remove_center_y + kChainRemoveHeight / 2};
    const bool remove_armed =
        pending_chain_remove_index_ == static_cast<int>(i);
    const auto remove_fill = remove_armed ? RGB(91, 35, 48) : kControlBackground;
    const auto remove_border = remove_armed ? RGB(235, 83, 106) : kBorder;
    const auto remove_glyph = remove_armed ? RGB(255, 157, 170) : kAccentDim;
    draw_rounded(remove, remove_fill, remove_border, kChainRemoveCornerRadius);
    auto glyph = CreatePen(PS_SOLID, kChainRemoveStrokeWidth, remove_glyph);
    const auto old_glyph = SelectObject(dc, glyph);
    const int remove_x = (remove.left + remove.right) / 2;
    const int remove_y = (remove.top + remove.bottom) / 2;
    MoveToEx(dc, remove_x - kChainRemoveGlyphInset,
             remove_y - kChainRemoveGlyphInset, nullptr);
    LineTo(dc, remove_x + kChainRemoveGlyphInset,
           remove_y + kChainRemoveGlyphInset);
    MoveToEx(dc, remove_x + kChainRemoveGlyphInset,
             remove_y - kChainRemoveGlyphInset, nullptr);
    LineTo(dc, remove_x - kChainRemoveGlyphInset,
           remove_y + kChainRemoveGlyphInset);
    SelectObject(dc, old_glyph);
    DeleteObject(glyph);
  }
  RestoreDC(dc, saved_dc);
  if (state_font != nullptr) DeleteObject(state_font);
  if (chain_name_font != nullptr) DeleteObject(chain_name_font);
  if (header_font_ != nullptr) SelectObject(dc, old_font);

  if (total > visible) {
    RECT track{client.right - kChainScrollbarLeftInset, kChainTop,
                client.right - kChainScrollbarRightInset, list_bottom};

    auto track_fill = CreateSolidBrush(kControlBackground);
    FillRect(dc, &track, track_fill);
    DeleteObject(track_fill);
    const int thumb_height = std::max(kChainScrollbarMinimumThumbHeight, visible * visible / total);
    const int thumb_top = kChainTop + chain_scroll_ *
        (visible - thumb_height) / (total - visible);
    RECT thumb{track.left, thumb_top, track.right, thumb_top + thumb_height};
    auto thumb_fill = CreateSolidBrush(kAccentDim);
    FillRect(dc, &thumb, thumb_fill);
    DeleteObject(thumb_fill);
  }
}
}
