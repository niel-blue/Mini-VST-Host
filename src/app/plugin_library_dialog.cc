#include "app/plugin_library_dialog.h"

#include <algorithm>
#include <cwctype>
#include <cwchar>
#include <iterator>
#include <utility>
#include <string>
#include <vector>
#include <shobjidl.h>
#include <wrl/client.h>

#include "app/plugin_library.h"

namespace solo::app {
namespace {
constexpr wchar_t kDialogClass[] = L"MiniVstHostPluginLibrary";
constexpr int kRootList = 2001;
constexpr int kAddRoot = 2002;
constexpr int kRemoveRoot = 2003;
constexpr int kSearch = 2004;
constexpr int kPackageList = 2005;
constexpr int kOpen = 2006;
constexpr int kBrowse = 2007;
constexpr int kBrowseFolder = 2012;
constexpr int kRefresh = 2008;
constexpr int kCancel = 2009;
constexpr int kRootsLabel = 2010;
constexpr int kPackagesLabel = 2011;
namespace plugin_library_layout {
constexpr int kInitialWidth = 650;
constexpr int kInitialHeight = 520;
constexpr int kMinimumWidth = 580;
constexpr int kMinimumHeight = 460;
constexpr int kOuterMargin = 12;
constexpr int kRootsLabelTop = 10;
constexpr int kLabelHeight = 20;
constexpr int kRootsTop = 32;
constexpr int kRootsHeight = 91;
constexpr int kRootListRightReservation = 190;
constexpr int kRootActionRightInset = 165;
constexpr int kRootActionWidth = 153;
constexpr int kRootActionTop = 32;
constexpr int kRootActionHeight = 28;
constexpr int kRemoveRootTop = 68;
constexpr int kPackagesLabelTop = 140;
constexpr int kSearchTop = 163;
constexpr int kSearchHeight = 27;
constexpr int kPackagesTop = 198;
constexpr int kPackagesBottomInset = 250;
constexpr int kActionBottomInset = 42;
constexpr int kActionHeight = 30;
constexpr int kOpenLeft = 12;
constexpr int kOpenWidth = 108;
constexpr int kBrowseLeft = 126;
constexpr int kBrowseWidth = 100;
constexpr int kBrowseFolderLeft = 232;
constexpr int kBrowseFolderWidth = 122;
constexpr int kRefreshLeft = 360;
constexpr int kRefreshWidth = 80;
constexpr int kCancelRightInset = 108;
constexpr int kCancelWidth = 96;
}  // namespace plugin_library_layout


auto Lower(std::wstring value) -> std::wstring {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return value;
}
auto Wide(const std::string& value) -> std::wstring {
  const int count = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
  if (count <= 0) return L"Operation failed.";
  std::wstring result(static_cast<size_t>(count), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, result.data(), count);
  result.pop_back();
  return result;
}
auto ChooseFolder(HWND owner, const wchar_t* title)
    -> std::optional<std::filesystem::path> {
  Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&dialog)))) return std::nullopt;
  FILEOPENDIALOGOPTIONS options = 0;
  if (FAILED(dialog->GetOptions(&options)) ||
      FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                FOS_DONTADDTORECENT)) ||
      FAILED(dialog->SetTitle(title)) ||
      FAILED(dialog->Show(owner))) return std::nullopt;
  Microsoft::WRL::ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(&item))) return std::nullopt;
  PWSTR raw = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) || !raw)
    return std::nullopt;
  std::filesystem::path path(raw);
  CoTaskMemFree(raw);
  return path;
}

auto ChoosePluginFile(HWND owner) -> std::optional<std::filesystem::path> {
  Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&dialog)))) return std::nullopt;
  FILEOPENDIALOGOPTIONS options = 0;
  const COMDLG_FILTERSPEC filters[] = {
      {L"VST plug-ins (*.dll; *.vst3)", L"*.dll;*.vst3"},
      {L"VST2 DLL (*.dll)", L"*.dll"}, {L"VST3 module (*.vst3)", L"*.vst3"}};
  if (FAILED(dialog->GetOptions(&options)) ||
      FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_DONTADDTORECENT)) ||
      FAILED(dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters)) ||
      FAILED(dialog->SetTitle(L"Open a 64-bit VST2 DLL or VST3 module")) ||
      FAILED(dialog->Show(owner))) return std::nullopt;
  Microsoft::WRL::ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(&item))) return std::nullopt;
  PWSTR raw = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) || !raw) return std::nullopt;
  std::filesystem::path path(raw); CoTaskMemFree(raw); return path;
}

class Picker final {
 public:
  Picker(HWND owner, HINSTANCE instance, PluginLibrary& library,
         std::function<bool(std::string&)> persist)
      : owner_(owner), instance_(instance), library_(library),
        persist_(std::move(persist)) {}
  auto Run() -> std::optional<std::filesystem::path> {
    WNDCLASSW klass{};
    klass.hInstance = instance_;
    klass.lpfnWndProc = &Picker::WindowProc;
    klass.lpszClassName = kDialogClass;
    klass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    klass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      return std::nullopt;
    RECT parent{};
    GetWindowRect(owner_, &parent);
    const int x = parent.left + std::max(
        0L, (parent.right - parent.left -
             plugin_library_layout::kInitialWidth) / 2);
    const int y = parent.top + std::max(
        0L, (parent.bottom - parent.top -
             plugin_library_layout::kInitialHeight) / 2);
    window_ = CreateWindowExW(WS_EX_DLGMODALFRAME, kDialogClass, L"VST Library",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
        x, y, plugin_library_layout::kInitialWidth,
        plugin_library_layout::kInitialHeight, owner_, nullptr, instance_, this);

    if (!window_) return std::nullopt;
    EnableWindow(owner_, FALSE);
    ShowWindow(window_, SW_SHOW);
    UpdateWindow(window_);
    RefreshRoots();
    RefreshPackages();
    SetFocus(search_);
    MSG message{};
    while (IsWindow(window_)) {
      const int result = GetMessageW(&message, nullptr, 0, 0);
      if (result <= 0) {
        if (window_ && IsWindow(window_)) DestroyWindow(window_);
        if (result == 0) PostQuitMessage(static_cast<int>(message.wParam));
        break;
      }
      if (!IsDialogMessageW(window_, &message)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
    }
    EnableWindow(owner_, TRUE);
    SetForegroundWindow(owner_);
    return selected_;
  }
 private:
  auto Control(int id, const wchar_t* class_name, const wchar_t* text,
               DWORD style) -> HWND {
    const DWORD edge = (std::wcscmp(class_name, L"EDIT") == 0 ||
                        std::wcscmp(class_name, L"LISTBOX") == 0)
                           ? WS_EX_CLIENTEDGE : 0;
    auto control = CreateWindowExW(edge, class_name, text,
        WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    SendMessageW(control, WM_SETFONT,
                 reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return control;
  }
  void CreateControls() {
    roots_label_ = Control(kRootsLabel, L"STATIC", L"Registered folders",
                           SS_LEFT);
    roots_ = Control(kRootList, L"LISTBOX", L"",
                     LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL);
    add_root_ = Control(kAddRoot, L"BUTTON", L"Add folder...", BS_PUSHBUTTON);
    remove_root_ = Control(kRemoveRoot, L"BUTTON", L"Remove", BS_PUSHBUTTON);
    packages_label_ = Control(kPackagesLabel, L"STATIC",
                               L"VST2 (64-bit) / VST3 plug-ins in registered folders", SS_LEFT);
    search_ = Control(kSearch, L"EDIT", L"",
                       ES_AUTOHSCROLL | WS_TABSTOP);
    packages_list_ = Control(kPackageList, L"LISTBOX", L"",
                              LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP);
    open_ = Control(kOpen, L"BUTTON", L"Open selected", BS_DEFPUSHBUTTON);
    browse_ = Control(kBrowse, L"BUTTON", L"Browse file...", BS_PUSHBUTTON);
    browse_folder_ = Control(kBrowseFolder, L"BUTTON", L"VST3 folder...", BS_PUSHBUTTON);
    refresh_ = Control(kRefresh, L"BUTTON", L"Refresh", BS_PUSHBUTTON);
    cancel_ = Control(kCancel, L"BUTTON", L"Cancel", BS_PUSHBUTTON);
    Layout();
  }
  void Layout() {
    if (!roots_) return;
    RECT rect{};
    GetClientRect(window_, &rect);
    const int width = rect.right;
    const int height = rect.bottom;
    const auto move = [](HWND control, int x, int y, int w, int h) {
      SetWindowPos(control, nullptr, x, y, std::max(1, w), std::max(1, h),
                   SWP_NOACTIVATE | SWP_NOZORDER);
    };
    using namespace plugin_library_layout;
    move(roots_label_, kOuterMargin, kRootsLabelTop,
         width - kOuterMargin * 2, kLabelHeight);
    move(roots_, kOuterMargin, kRootsTop, width - kRootListRightReservation, kRootsHeight);
    move(add_root_, width - kRootActionRightInset, kRootActionTop,
         kRootActionWidth, kRootActionHeight);
    move(remove_root_, width - kRootActionRightInset, kRemoveRootTop,
         kRootActionWidth, kRootActionHeight);
    move(packages_label_, kOuterMargin, kPackagesLabelTop,
         width - kOuterMargin * 2, kLabelHeight);
    move(search_, kOuterMargin, kSearchTop,
         width - kOuterMargin * 2, kSearchHeight);
    move(packages_list_, kOuterMargin, kPackagesTop,
         width - kOuterMargin * 2, height - kPackagesBottomInset);
    move(open_, kOpenLeft, height - kActionBottomInset, kOpenWidth, kActionHeight);
    move(browse_, kBrowseLeft, height - kActionBottomInset, kBrowseWidth, kActionHeight);
    move(browse_folder_, kBrowseFolderLeft, height - kActionBottomInset, kBrowseFolderWidth, kActionHeight);
    move(refresh_, kRefreshLeft, height - kActionBottomInset, kRefreshWidth, kActionHeight);
    move(cancel_, width - kCancelRightInset, height - kActionBottomInset,
         kCancelWidth, kActionHeight);
  }
  void RefreshRoots() {
    SendMessageW(roots_, LB_RESETCONTENT, 0, 0);
    for (const auto& folder : library_.Folders()) {
      const auto value = folder.wstring();
      SendMessageW(roots_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value.c_str()));
    }
    UpdateRemoveButton();
  }
  void UpdateRemoveButton() {
    const auto index = SendMessageW(roots_, LB_GETCURSEL, 0, 0);
    EnableWindow(remove_root_, index != LB_ERR &&
        library_.CanRemoveFolder(static_cast<size_t>(index)));
  }
  void RefreshPackages() {
    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    packages_ = library_.Scan();
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    FilterPackages();
  }
  void FilterPackages() {
    if (!search_ || !packages_list_) return;
    wchar_t query[512]{};
    GetWindowTextW(search_, query, static_cast<int>(std::size(query)));
    const auto lower_query = Lower(query);
    filtered_.clear();
    SendMessageW(packages_list_, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < packages_.size(); ++i) {
      const auto filename = packages_[i].filename().wstring();
      const auto full = packages_[i].wstring();
      if (!lower_query.empty() && Lower(full).find(lower_query) == std::wstring::npos)
        continue;
      filtered_.push_back(i);
      const auto label = filename + L"  —  " + full;
      SendMessageW(packages_list_, LB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(label.c_str()));
    }
    if (filtered_.empty()) {
      const wchar_t* hint = packages_.empty()
          ? L"No 64-bit VST2 or VST3 plug-ins found."
          : L"No matches. Change the search text.";
      SendMessageW(packages_list_, LB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(hint));
    }
    EnableWindow(open_, !filtered_.empty());
  }
  void Message(const std::string& error) {
    const auto wide = Wide(error);
    MessageBoxW(window_, wide.c_str(), L"VST Library", MB_OK | MB_ICONERROR);
  }
  void RegisterFolder() {
    const auto path = ChooseFolder(window_, L"Register a folder containing VST2 / VST3 plug-ins");
    if (!path) return;
    std::string error;
    if (!library_.AddFolder(*path, error)) { Message(error); return; }
    if (!persist_ || !persist_(error)) {
      library_.RemoveFolder(library_.Folders().size() - 1);
      Message(error.empty() ? "The configuration file could not be saved." : error);
      return;
    }
    RefreshRoots();
    RefreshPackages();
  }
  void RemoveFolder() {
    const int index = static_cast<int>(SendMessageW(roots_, LB_GETCURSEL, 0, 0));
    if (index == LB_ERR || !library_.CanRemoveFolder(static_cast<size_t>(index))) return;
    auto previous = library_;
    library_.RemoveFolder(static_cast<size_t>(index));
    std::string error;
    if (!persist_ || !persist_(error)) {
      library_ = std::move(previous);
      Message(error.empty() ? "The configuration file could not be saved." : error);
      return;
    }
    RefreshRoots();
    RefreshPackages();
  }
  void BrowseOnce() {
    const auto path = ChoosePluginFile(window_);
    if (!path) return;
    selected_ = *path; DestroyWindow(window_);
  }
  void BrowseFolderOnce() {
    const auto path = ChooseFolder(window_, L"Open one VST3 package without registering it");
    if (!path) return;
    if (!PluginLibrary::IsVst3Package(*path)) {
      Message("Select a .vst3 package folder.");
      return;
    }
    selected_ = *path;
    DestroyWindow(window_);
  }
  void OpenSelected() {
    const int index = static_cast<int>(SendMessageW(packages_list_, LB_GETCURSEL, 0, 0));
    if (index == LB_ERR || static_cast<size_t>(index) >= filtered_.size()) return;
    selected_ = packages_[filtered_[static_cast<size_t>(index)]];
    DestroyWindow(window_);
  }
  static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                     WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<Picker*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
      self = static_cast<Picker*>(create->lpCreateParams);
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
      self->window_ = window;
    }
    if (!self) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
      case WM_CREATE: self->CreateControls(); return 0;
      case WM_SIZE: self->Layout(); return 0;
      case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize = {plugin_library_layout::kMinimumWidth,
          plugin_library_layout::kMinimumHeight};
        return 0;
      }
      case WM_COMMAND:
        switch (LOWORD(wparam)) {
          case kRootList:
            if (HIWORD(wparam) == LBN_SELCHANGE) self->UpdateRemoveButton();
            return 0;
          case kAddRoot: self->RegisterFolder(); return 0;
          case kRemoveRoot: self->RemoveFolder(); return 0;
          case kBrowse: self->BrowseOnce(); return 0;
          case kBrowseFolder: self->BrowseFolderOnce(); return 0;
          case kRefresh: self->RefreshPackages(); return 0;
          case kOpen: self->OpenSelected(); return 0;
          case kCancel: DestroyWindow(window); return 0;
          case kSearch:
            if (HIWORD(wparam) == EN_CHANGE) self->FilterPackages();
            return 0;
          case kPackageList:
            if (HIWORD(wparam) == LBN_DBLCLK) self->OpenSelected();
            return 0;
          default: break;
        }
        break;
      case WM_CLOSE: DestroyWindow(window); return 0;
      case WM_DESTROY: self->window_ = nullptr; return 0;
      default: break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
  }
  HWND owner_ = nullptr;
  HINSTANCE instance_ = nullptr;
  PluginLibrary& library_;
  std::function<bool(std::string&)> persist_;
  HWND window_ = nullptr;
  HWND roots_label_ = nullptr;
  HWND roots_ = nullptr;
  HWND add_root_ = nullptr;
  HWND remove_root_ = nullptr;
  HWND packages_label_ = nullptr;
  HWND search_ = nullptr;
  HWND packages_list_ = nullptr;
  HWND open_ = nullptr;
  HWND browse_ = nullptr;
  HWND browse_folder_ = nullptr;
  HWND refresh_ = nullptr;
  HWND cancel_ = nullptr;
  std::vector<std::filesystem::path> packages_;
  std::vector<size_t> filtered_;
  std::optional<std::filesystem::path> selected_;
};
}

auto ShowPluginLibraryDialog(HWND owner, HINSTANCE instance,
                             PluginLibrary& library,
                             std::function<bool(std::string&)> persist)
    -> std::optional<std::filesystem::path> {
  Picker picker(owner, instance, library, std::move(persist));
  return picker.Run();
}

}  // namespace solo::app
