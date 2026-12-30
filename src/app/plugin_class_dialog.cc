#include "app/plugin_class_dialog.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace solo::app {
namespace {

constexpr int kClassListId = 3001;

auto Utf8ToWide(const std::string& value) -> std::wstring {
  if (value.empty()) {
    return {};
  }
  const auto length = MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
      static_cast<int>(value.size()), nullptr, 0);
  if (length <= 0) {
    return L"?";
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                          static_cast<int>(value.size()), result.data(),
                          length) != length) {
    return L"?";
  }
  return result;
}

class Dialog final {
 public:
  Dialog(HWND owner, HINSTANCE instance,
         const std::vector<solo::plugin::PluginClassInfo>& classes)
      : owner_(owner), instance_(instance), classes_(classes) {}

  auto Show() -> std::optional<std::size_t> {
    std::vector<std::uint8_t> storage(512, 0);
    auto* dialog_template = reinterpret_cast<DLGTEMPLATE*>(storage.data());
    dialog_template->style = WS_POPUP | WS_BORDER | WS_CAPTION | WS_SYSMENU |
                             DS_MODALFRAME | DS_SETFONT | DS_CENTER;
    dialog_template->dwExtendedStyle = 0;
    dialog_template->cdit = 0;
    dialog_template->x = 0;
    dialog_template->y = 0;
    dialog_template->cx = 480;
    dialog_template->cy = 240;
    auto* cursor = reinterpret_cast<WORD*>(storage.data() +
                                           sizeof(DLGTEMPLATE));
    *cursor++ = 0;
    *cursor++ = 0;
    *cursor++ = 0;
    *cursor++ = 9;
    const wchar_t face[] = L"MS Shell Dlg";
    std::memcpy(cursor, face, sizeof(face));

    const auto result = DialogBoxIndirectParamW(
        instance_, dialog_template, owner_, &Dialog::DialogProc,
        reinterpret_cast<LPARAM>(this));
    if (result != TRUE || !accepted_) {
      return std::nullopt;
    }
    return selected_;
  }

 private:
  static INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wparam,
                                     LPARAM lparam) {
    auto* self = reinterpret_cast<Dialog*>(
        GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
      self = reinterpret_cast<Dialog*>(lparam);
      SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
      if (self == nullptr || !self->Initialize(dialog)) {
        EndDialog(dialog, IDCANCEL);
        return FALSE;
      }
      return TRUE;
    }
    if (self == nullptr) {
      return FALSE;
    }
    if (message == WM_COMMAND) {
      if (LOWORD(wparam) == IDOK ||
          (LOWORD(wparam) == kClassListId && HIWORD(wparam) == LBN_DBLCLK)) {
        if (self->Accept(dialog)) {
          self->accepted_ = true;
          EndDialog(dialog, TRUE);
        }
        return TRUE;
      }
      if (LOWORD(wparam) == IDCANCEL) {
        EndDialog(dialog, FALSE);
        return TRUE;
      }
    }
    if (message == WM_CLOSE) {
      EndDialog(dialog, FALSE);
      return TRUE;
    }
    return FALSE;
  }

  auto Initialize(HWND dialog) -> bool {
    SetWindowTextW(dialog, L"VSTプラグインを選択");
    auto* label = CreateWindowExW(
        0, L"STATIC", L"読み込むVST3プラグインを選択してください。",
        WS_CHILD | WS_VISIBLE, 12, 10, 450, 22, dialog, nullptr, instance_,
        nullptr);
    list_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY |
            LBS_NOINTEGRALHEIGHT,
        12, 34, 450, 150, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kClassListId)), instance_,
        nullptr);
    auto* ok = CreateWindowExW(
        0, L"BUTTON", L"読み込む",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 292, 195, 80,
        26, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
        instance_, nullptr);
    auto* cancel = CreateWindowExW(
        0, L"BUTTON", L"キャンセル", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        378, 195, 84, 26, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance_,
        nullptr);
    const auto font = reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT));
    for (auto* control : {label, list_, ok, cancel}) {
      if (control != nullptr) {
        SendMessageW(control, WM_SETFONT, font, TRUE);
      }
    }
    if (list_ == nullptr || ok == nullptr || cancel == nullptr) {
      return false;
    }
    for (const auto& plugin : classes_) {
      auto text = Utf8ToWide(plugin.name);
      if (!plugin.category.empty()) {
        text += L" [" + Utf8ToWide(plugin.category) + L"]";
      }
      if (!plugin.vendor.empty()) {
        text += L" — " + Utf8ToWide(plugin.vendor);
      }
      if (!plugin.version.empty()) {
        text += L" (" + Utf8ToWide(plugin.version) + L")";
      }
      SendMessageW(list_, LB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(text.c_str()));
    }
    if (!classes_.empty()) {
      SendMessageW(list_, LB_SETCURSEL, 0, 0);
    }
    SetFocus(list_);
    return true;
  }

  auto Accept(HWND dialog) -> bool {
    const auto row = SendMessageW(list_, LB_GETCURSEL, 0, 0);
    if (row == LB_ERR || static_cast<std::size_t>(row) >= classes_.size()) {
      MessageBoxW(dialog, L"VSTクラスを選択してください。", L"VSTクラス選択",
                  MB_OK | MB_ICONERROR);
      return false;
    }
    selected_ = static_cast<std::size_t>(row);
    return true;
  }

  HWND owner_ = nullptr;
  HINSTANCE instance_ = nullptr;
  const std::vector<solo::plugin::PluginClassInfo>& classes_;
  HWND list_ = nullptr;
  std::size_t selected_ = 0;
  bool accepted_ = false;
};

}  // namespace

auto SelectPluginClass(
    HWND owner, HINSTANCE instance,
    const std::vector<solo::plugin::PluginClassInfo>& classes)
    -> std::optional<std::size_t> {
  if (classes.empty()) {
    return std::nullopt;
  }
  if (classes.size() == 1) {
    return 0;
  }
  return Dialog(owner, instance, classes).Show();
}

}  // namespace solo::app
