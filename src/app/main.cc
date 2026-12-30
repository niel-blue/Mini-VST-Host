#include "app/application_shell.h"

#include <Windows.h>
#include <commctrl.h>
#include <objbase.h>

#if defined(_MSC_VER)
// VSTGUI's Win32 tooltip implementation uses TTM_POPUP, which is provided by
// the version-6 common-controls activation context.  Without this manifest
// dependency the process can create a tooltip class but the popup message is
// handled by the legacy control and remains invisible.
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

auto WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command)
    -> int {
  // Use per-monitor awareness so Windows sends WM_DPICHANGED with the actual
  // monitor scale.  Older systems may reject the V2 context; the V1 context
  // still gives the host a usable WM_DPICHANGED path.
  if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    static_cast<void>(SetProcessDpiAwarenessContext(
        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE));
  }
  const auto com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(com_result)) {
    MessageBoxW(nullptr, L"Windows COMを初期化できません。", L"Mini VST Host",
                MB_OK | MB_ICONERROR);
    return 1;
  }

  // VSTGUI's Win32 frame implements CTooltipSupport with the native
  // TOOLTIPS_CLASS control.  A plug-in editor is hosted in-process, so the
  // host must register the common-control classes before the editor can
  // create its tooltip window.  Ordinary DAWs do this during process setup;
  // relying on the plug-in or on the DLL merely being loaded leaves
  // CreateWindow(TOOLTIPS_CLASS, ...) without a registered class.
  INITCOMMONCONTROLSEX common_controls{};
  common_controls.dwSize = sizeof(common_controls);
  common_controls.dwICC = ICC_WIN95_CLASSES;
  if (!InitCommonControlsEx(&common_controls)) {
    MessageBoxW(nullptr, L"Windows共通コントロールを初期化できません。",
                L"Mini VST Host", MB_OK | MB_ICONERROR);
    CoUninitialize();
    return 1;
  }
  solo::app::ApplicationShell shell;
  const auto result = shell.Run(instance, show_command);
  CoUninitialize();
  return result;
}
