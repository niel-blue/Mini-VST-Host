#include "app/application_shell.h"
#include "app/shell_ui_constants.h"
#include <Windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace solo::app {
struct ApplicationShellThemeTest {
  static void Check(bool condition, const char* text) {
    if(!condition) throw std::runtime_error(text);
  }
  static void Snapshot(HWND window, const std::filesystem::path& file) {
    SetWindowPos(window,HWND_TOP,0,0,0,0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    UpdateWindow(window);
    static_cast<void>(DwmFlush());
    Sleep(60);
    RECT rect{};GetWindowRect(window,&rect);
    const int width=rect.right-rect.left,height=rect.bottom-rect.top;
    const auto screen=GetDC(nullptr), dc=CreateCompatibleDC(screen);
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    void* pixels=nullptr;
    const auto bitmap=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    const auto old=SelectObject(dc,bitmap);
    const auto rendered=BitBlt(dc,0,0,width,height,screen,rect.left,rect.top,SRCCOPY | CAPTUREBLT);
    GdiFlush();
    BITMAPFILEHEADER header{};header.bfType=0x4d42;
    header.bfOffBits=sizeof(header)+sizeof(BITMAPINFOHEADER);
    header.bfSize=header.bfOffBits+width*height*4;
    std::ofstream out(file,std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    out.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(info.bmiHeader));
    out.write(static_cast<const char*>(pixels),static_cast<std::streamsize>(width)*height*4);
    const bool saved=out.good();
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);ReleaseDC(nullptr,screen);
    Check(rendered && saved,"save real shell rendering");
  }
  static int Run(const std::filesystem::path& fixture, const std::filesystem::path& output) {
    std::filesystem::create_directories(output);
    ApplicationShell shell;
    shell.instance_=GetModuleHandleW(nullptr);
    shell.config_store_.SetPath(output / "theme-test.cfg");
    shell.settings_.auto_load_last_plugin=false;
    shell.multi_mode_=true;
    shell_ui::theme::Apply(false);
    Check(shell.CreateMainWindow(shell.instance_,SW_SHOWNOACTIVATE),"create production shell");
    Check(GetMenuItemCount(shell.theme_menu_)==2,"Theme menu contains two choices");
    wchar_t title[64]{};
    bool found=false;
    for(int i=0;i<GetMenuItemCount(shell.main_menu_);++i) {
      GetMenuStringW(shell.main_menu_,i,title,64,MF_BYPOSITION);
      if(std::wstring(title)==L"Theme") found=true;
    }
    Check(found,"Theme is present in the existing main menu");
    std::string plugin_error;
    solo::plugin::PluginHost scanner;
    const auto classes=scanner.ListAudioPlugins(fixture,plugin_error);
    Check(classes.size()==3 && plugin_error.empty(),"enumerate VST2 fixture classes");
    for(int i=0;i<3;++i) {
      ApplicationShell::ChainEntry entry;
      entry.host=std::make_unique<solo::plugin::PluginHost>();
      Check(entry.host->Load(fixture,classes[static_cast<std::size_t>(i)].class_id,
          shell.window_,std::nullopt,false),"load selected fixture class without audio or editor");
      entry.bypass=i==1;entry.mix=i==2;
      shell.chain_.push_back(std::move(entry));
    }
    auto* first=shell.chain_.front().host.get();
    SendMessageW(shell.window_,WM_COMMAND,shell_ui::commands::kThemeLight,0);
    Check(shell.settings_.light_theme && shell_ui::theme::kLightTheme,"menu selects Light");
    Check((GetMenuState(shell.theme_menu_,shell_ui::commands::kThemeLight,MF_BYCOMMAND)&MF_CHECKED)!=0,"Light menu radio check");
    Check((GetMenuState(shell.theme_menu_,shell_ui::commands::kThemeDark,MF_BYCOMMAND)&MF_CHECKED)==0,"Dark menu is unchecked");
    Check(shell_ui::theme::kShellBackground==RGB(243,247,250) && shell_ui::theme::kText==RGB(23,50,71),"canonical Light colors");
    Check(shell.chain_.front().host.get()==first && shell.chain_[1].bypass && shell.chain_[2].mix,
        "theme preserves chain identity and modes");
    solo::settings::AppSettings restored;
    Check(shell.config_store_.Load(restored).loaded() && restored.light_theme,"Light saved for restart");
    Snapshot(shell.window_,output / "mini-vst-host-light.bmp");
    SendMessageW(shell.window_,WM_COMMAND,shell_ui::commands::kThemeDark,0);
    Check(!shell.settings_.light_theme && !shell_ui::theme::kLightTheme,"menu returns to Dark");
    Check((GetMenuState(shell.theme_menu_,shell_ui::commands::kThemeDark,MF_BYCOMMAND)&MF_CHECKED)!=0,"Dark menu radio check");
    Check(shell.config_store_.Load(restored).loaded() && !restored.light_theme,"Dark saved for restart");
    Check(shell_ui::theme::kShellBackground==RGB(12,22,35),"original Dark colors restored");
    Snapshot(shell.window_,output / "mini-vst-host-dark.bmp");
    // Do not send WM_CLOSE: no user chain, audio device, or config is involved.
    return 0;
  }
};
}
int main(int argc, char** argv) {
  if(argc!=3) return 2;
  CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  INITCOMMONCONTROLSEX init{sizeof(init),ICC_WIN95_CLASSES};InitCommonControlsEx(&init);
  int result=0;
  try { result=solo::app::ApplicationShellThemeTest::Run(argv[1],argv[2]); }
  catch(const std::exception& e) { std::cerr<<e.what()<<'\n';result=1; }
  CoUninitialize();return result;
}
