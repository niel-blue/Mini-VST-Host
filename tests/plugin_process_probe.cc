#include <Windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <cmath>
#include <chrono>
#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>
#include <thread>
#include <atomic>
#include "audio/mode_processor.h"
#include "plugin/plugin_host.h"
#include "settings/config_store.h"

#if defined(_MSC_VER)
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

int wmain(int argc, wchar_t** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  auto default_path = (std::filesystem::path(argv[0]).parent_path() / L"MiniVstHost.cfg").wstring();
  wchar_t default_mode[] = L"all";
  wchar_t* default_arguments[] = {argv[0], default_path.data(), default_mode};
  if (argc == 1) { argc = 3; argv = default_arguments; }
  if (argc != 3 && argc != 4) return 1;
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_WIN95_CLASSES};
  InitCommonControlsEx(&controls);
  solo::settings::AppSettings settings;
  const bool realtime = std::wstring_view(argv[2]) == L"realtime" ||
                        std::wstring_view(argv[2]) == L"realtime-ui";
  const bool with_editor = std::wstring_view(argv[2]) == L"plugin-ui" ||
                           std::wstring_view(argv[2]) == L"realtime-ui";
  const bool process_only = realtime || std::wstring_view(argv[2]) == L"process-only";
  const bool mixed = argc == 4 && std::wstring_view(argv[2]) == L"mixed";
  const bool standalone = mixed || with_editor || process_only || std::wstring_view(argv[2]) == L"plugin";
  if (standalone) {
    solo::plugin::PluginHost scanner;
    std::string error;
    for (const int arg : (mixed ? std::vector<int>{1,3} : std::vector<int>{1})) {
    const std::filesystem::path path(argv[arg]);
    const auto classes = scanner.ListAudioPlugins(path, error);
    if (classes.empty()) { std::cerr << error << std::endl; return 3; }
    solo::settings::StoredChainPlugin saved;
    const auto utf8 = path.u8string();
    saved.path.assign(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    saved.class_id = classes.front().class_id.toString();
    settings.chain_plugins.push_back(std::move(saved));
    }
  } else {
    solo::settings::ConfigStore store(argv[1]);
    if (!store.Load(settings).loaded()) return 3;
  }
  const auto mode = std::wstring_view(argv[2]);
  const bool prefix = mode.starts_with(L"prefix");
  const int limit = prefix ? _wtoi(argv[2] + 6) : 128;
  const bool all = standalone || mode == L"all" || prefix;
  const int selected = all ? -1 : _wtoi(argv[2]);
  std::vector<std::unique_ptr<solo::plugin::PluginHost>> hosts;
  std::vector<HWND> windows;
  std::vector<solo::audio::ModeProcessor::Slot> slots;
  for (size_t index = 0; index < settings.chain_plugins.size(); ++index) {
    if (prefix && index >= static_cast<size_t>(limit)) break;
    if (!all && index != static_cast<size_t>(selected)) continue;
    const auto& saved = settings.chain_plugins[index];
    const auto* bytes = reinterpret_cast<const char8_t*>(saved.path.data());
    const auto path = std::filesystem::path(
        std::u8string(bytes, bytes + saved.path.size()));
    auto host = std::make_unique<solo::plugin::PluginHost>();
    HWND window = CreateWindowExW(0, L"STATIC", L"VST Diagnostic Probe",
        WS_OVERLAPPEDWINDOW | (process_only ? 0 : WS_VISIBLE),
        CW_USEDEFAULT, CW_USEDEFAULT, 1200, 900, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    std::cout << "Load " << index << ": " << saved.path << std::endl;
    const auto class_id = VST3::UID::fromString(saved.class_id);
    if (!class_id || !host->Load(path, *class_id, window,
        solo::plugin::PluginState{saved.component, saved.controller}, with_editor)) {
      std::cerr << host->LastError() << std::endl;
      return 4;
    }
    if (with_editor) {
      const auto size = host->ViewPreferredSize();
      RECT frame{0,0,size.cx,size.cy}; AdjustWindowRectEx(&frame,WS_OVERLAPPEDWINDOW,FALSE,0);
      SetWindowPos(window,nullptr,80,80,frame.right-frame.left,frame.bottom-frame.top,SWP_NOZORDER);
      ShowWindow(window,SW_SHOW);
      const auto until = GetTickCount64()+800;
      MSG message{};
      while(GetTickCount64()<until) {
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        Sleep(10);
      }
      RECT before{},after{}; GetWindowRect(window,&before);
      SetWindowPos(window,nullptr,before.left+30,before.top+20,0,0,SWP_NOSIZE|SWP_NOZORDER);
      GetWindowRect(window,&after);
      if(after.left!=before.left+30 || !IsWindow(host->ViewHostWindow())) return 9;
      ShowWindow(window,SW_HIDE); ShowWindow(window,SW_SHOW);
      std::cout << "Editor opened/moved/hidden/reopened: " << size.cx << "x" << size.cy << std::endl;
    }
    slots.push_back({host.get(), all && saved.bypass});
    if (standalone && !process_only) {
      solo::plugin::PluginState state;
      std::string state_error;
      if (!host->CaptureState(state,state_error) || state.empty()) { std::cerr << state_error << std::endl; return 10; }
      const auto name = host->PluginName();
      host->Close();
      if (!host->Load(path,*class_id,window,state,with_editor) || !host->StateWarning().empty()) return 11;
      solo::plugin::PluginState restored;
      if (!host->CaptureState(restored,state_error) || restored.component!=state.component) return 12;
      std::cout << "State capture/reload matches: " << name << std::endl;
    }
    hosts.push_back(std::move(host));
    windows.push_back(window);
  }
  if (hosts.empty()) return 5;
  {
    solo::audio::ModeProcessor processor;
    processor.UseMulti(std::move(slots));
    for (const int frames : (realtime ? std::vector<int>{192} : std::vector<int>{192,64,256})) {
    std::cout << "Prepare / start" << std::endl;
    if (!processor.Prepare(48000, frames) || !processor.StartProcessing()) {
      std::cerr << processor.LastError() << std::endl;
      return 6;
    }
    std::vector<float> left(frames, 0.01F), right(frames, -0.01F);
    std::vector<float> out_left(frames), out_right(frames);
    const auto run_process = [&]() -> int {
    std::cout << "Process" << std::endl;
    double total_ms = 0, worst_ms = 0, energy = 0;
    int silent_blocks = 0, late_blocks = 0;
    const int block_count = realtime ? 45 * 48000 / frames : 2000;
    const auto realtime_start = std::chrono::steady_clock::now();
    double window_energy = 0, window_sin = 0, window_cos = 0, window_peak = 0;
    int window_samples = 0;
    for (int block = 0; block < block_count; ++block) {
      for (int sample = 0; sample < frames; ++sample) {
        const auto position = static_cast<double>(block) * frames + sample;
        left[sample] = static_cast<float>(0.2 * std::sin(position * (realtime ? 6.283185307179586 * 440.0 / 48000.0 : 0.057595865)));
        right[sample] = left[sample];
      }
      const auto start = std::chrono::steady_clock::now();
      if (!processor.Process({left.data(), right.data(), out_left.data(),
                              out_right.data(), frames, false})) return 7;
      const double ms = std::chrono::duration<double,std::milli>(
          std::chrono::steady_clock::now() - start).count();
      total_ms += ms;
      worst_ms = std::max(worst_ms, ms);
      if (ms > frames / 48.0) ++late_blocks;
      double block_energy = 0;
      for (int sample = 0; sample < frames; ++sample) {
        if (!std::isfinite(out_left[sample]) ||
            !std::isfinite(out_right[sample])) return 8;
        block_energy += out_left[sample] * out_left[sample];
        if (realtime) {
          const double phase = (static_cast<double>(block) * frames + sample) *
                               6.283185307179586 * 440.0 / 48000.0;
          window_energy += out_left[sample] * out_left[sample];
          window_sin += out_left[sample] * std::sin(phase);
          window_cos += out_left[sample] * std::cos(phase);
          window_peak = std::max(window_peak, std::abs(static_cast<double>(out_left[sample])));
          ++window_samples;
        }
      }
      energy += block_energy;
      if (block_energy < 1e-12 && block > 100) ++silent_blocks;
      if (realtime && window_samples >= 48000) {
        const double tone = 2.0 * (window_sin * window_sin + window_cos * window_cos) /
                            (static_cast<double>(window_samples) * window_samples);
        const double mean = window_energy / window_samples;
        std::cout << "second=" << (block + 1) * frames / 48000
                  << " rms=" << std::sqrt(mean) << " tone_fraction="
                  << (mean > 0 ? tone / mean : 0) << " peak=" << window_peak << std::endl;
        window_energy = window_sin = window_cos = window_peak = 0;
        window_samples = 0;
      }
      if (realtime) {
        std::this_thread::sleep_until(realtime_start +
            std::chrono::nanoseconds(static_cast<long long>(
                (block + 1) * static_cast<double>(frames) * 1000000000.0 / 48000.0)));
      }
      if (!realtime && block % 16 == 0) {
        for (auto& host : hosts) host->DrainPendingMessages();
      }
    }
    std::cout << frames << " frames: avg_ms=" << total_ms / block_count
              << " worst_ms=" << worst_ms << " late_blocks=" << late_blocks
              << " silent_blocks=" << silent_blocks << " energy=" << energy << std::endl;
    return 0;
    };
    if (realtime) {
      std::atomic<bool> finished{false};
      int process_result = 0;
      std::thread worker([&] {
        process_result = run_process();
        finished.store(true, std::memory_order_release);
      });
      while (!finished.load(std::memory_order_acquire)) {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
          TranslateMessage(&message); DispatchMessageW(&message);
        }
        for (auto& host : hosts) host->DrainPendingMessages();
        Sleep(1);
      }
      worker.join();
      if (process_result) return process_result;
    } else {
      const auto result = run_process();
      if (result) return result;
    }
    processor.StopProcessing();
    }
  }
  for (auto& host : hosts) host->Close();
  for (auto window : windows) DestroyWindow(window);
  hosts.clear();
  CoUninitialize();
  std::cout << (realtime ? "MEASUREMENT COMPLETED: 45 seconds, " : "PASS: 6000 blocks at 192/64/256 frames, finite output, ")
            << "stop/restart and clean shutdown" << std::endl;
  return 0;
}
