#include <Windows.h>
#include <objbase.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include "plugin/plugin_host.h"
#include "plugin/vst2_module.h"
#include "audio/mode_processor.h"
#include "app/plugin_library.h"
#include "settings/config_store.h"
#define CHECK(c) do { if(!(c)) { std::cerr<<"FAIL line "<<__LINE__<<": "<<#c<<std::endl; return 1; } } while(0)
int wmain(int argc,wchar_t** argv) {
  CHECK(argc==2);
  CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES}; InitCommonControlsEx(&controls);
  namespace fs=std::filesystem; const fs::path dll(argv[1]);
  using namespace solo::plugin;
  CHECK(InspectVst2Module(dll)==Vst2ModuleStatus::kSupported);
  const auto folder=fs::temp_directory_path()/(L"MiniVstHostVst2Test-"+std::to_wstring(GetCurrentProcessId()));
  CHECK(fs::equivalent(folder.parent_path(),fs::temp_directory_path()));
  fs::create_directories(folder/L"nested");
  const auto copied=folder/L"nested"/L"fixture.dll";
  fs::copy_file(dll,copied,fs::copy_options::overwrite_existing);
  const auto wrong=folder/L"32bit.dll";
  fs::copy_file(dll,wrong,fs::copy_options::overwrite_existing);
  {
    std::fstream file(wrong,std::ios::binary|std::ios::in|std::ios::out);
    std::uint32_t pe=0; file.seekg(60); file.read(reinterpret_cast<char*>(&pe),4);
    const std::uint16_t x86=0x14c; file.seekp(pe+4); file.write(reinterpret_cast<const char*>(&x86),2);
  }
  { std::ofstream file(folder/L"not-a-plugin.dll"); file<<"not a PE module"; }
  CHECK(InspectVst2Module(wrong)==Vst2ModuleStatus::kWrongArchitecture);
  solo::app::PluginLibrary library; library.SetFolders({folder});
  const auto scanned=library.Scan();
  CHECK(std::count(scanned.begin(),scanned.end(),copied)==1);
  CHECK(std::find(scanned.begin(),scanned.end(),wrong)==scanned.end());
  std::string error; PluginHost scanner;
  CHECK(scanner.ListAudioPlugins(wrong,error).empty() && error.find("32-bit")!=std::string::npos);
  const auto classes=scanner.ListAudioPlugins(dll,error);
  CHECK(classes.size()==3 && error.empty());
  HWND parent=CreateWindowExW(0,L"STATIC",L"VST2 Test",WS_OVERLAPPEDWINDOW,
      0,0,500,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
  CHECK(parent);
  std::vector<std::unique_ptr<PluginHost>> hosts;
  for(const auto& info:classes) {
    auto host=std::make_unique<PluginHost>();
    CHECK(host->Load(dll,info.class_id,parent,std::nullopt,false));
    CHECK(host->IsLoaded() && host->PluginClassId()==info.class_id.toString());
    CHECK(host->AttachEditor(parent) && IsWindow(host->ViewHostWindow()));
    MSG message{}; while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&message);
    CHECK(host->ViewPreferredSize().cx>0);
    PluginState saved; CHECK(host->CaptureState(saved,error) && saved.component.size()==28);
    const float value=.25f; std::memcpy(saved.component.data()+24,&value,4);
    host->Close(); CHECK(!host->IsLoaded() && !host->ViewHostWindow());
    CHECK(host->Load(dll,info.class_id,parent,saved,false)); CHECK(host->StateWarning().empty());
    PluginState roundtrip; CHECK(host->CaptureState(roundtrip,error));
    CHECK(roundtrip.component==saved.component);
    CHECK(host->Prepare(48000,64) && host->StartProcessing());
    std::vector<float> inL(64,.8f),inR(64,-.4f),outL(64),outR(64);
    CHECK(host->Process({inL.data(),inR.data(),outL.data(),outR.data(),64,false}));
    CHECK(std::abs(outL[0]-.2f)<1e-6 && std::abs(outR[0]+.1f)<1e-6);
    CHECK(inL[0]==.8f);
    host->StopProcessing(); CHECK(host->Prepare(48000,192) && host->StartProcessing());
    CHECK(host->Process({inL.data(),inR.data(),outL.data(),outR.data(),64,false}));
    CHECK(std::abs(outL[0]-.2f)<1e-6); host->StopProcessing();
    hosts.push_back(std::move(host));
  }
  solo::audio::ModeProcessor chain;
  chain.UseMulti({{hosts[0].get(),false},{hosts[1].get(),false},{hosts[2].get(),false}});
  CHECK(chain.Prepare(48000,64) && chain.StartProcessing());
  std::vector<float> input(64,1),left(64),right(64);
  CHECK(chain.Process({input.data(),input.data(),left.data(),right.data(),64,false}));
  CHECK(std::abs(left[0]-.015625f)<1e-6);
  chain.SetBypass(1,true);
  for(int i=0;i<8;++i) CHECK(chain.Process({input.data(),input.data(),left.data(),right.data(),64,false}));
  CHECK(std::abs(left[0]-.0625f)<1e-6); chain.StopProcessing();
  solo::settings::AppSettings session;
  session.multi_mode=true;
  for(std::size_t i=0;i<hosts.size();++i) {
    PluginState state; CHECK(hosts[i]->CaptureState(state,error));
    solo::settings::StoredChainPlugin slot;
    const auto utf8=dll.u8string(); slot.path.assign(reinterpret_cast<const char*>(utf8.data()),utf8.size());
    slot.class_id=hosts[i]->PluginClassId(); slot.component=state.component; slot.controller=state.controller;
    session.chain_plugins.push_back(std::move(slot));
  }
  solo::settings::ConfigStore store(folder/L"MiniVstHost.cfg");
  CHECK(store.Save(session,error));
  solo::settings::AppSettings loaded; CHECK(store.Load(loaded).loaded());
  CHECK(loaded.chain_plugins.size()==hosts.size());
  CHECK(loaded.chain_plugins[1].class_id==hosts[1]->PluginClassId());
  PluginState disk{loaded.chain_plugins[1].component,loaded.chain_plugins[1].controller};
  CHECK(hosts[1]->Load(dll,classes[1].class_id,parent,disk,false));
  CHECK(hosts[1]->StateWarning().empty());
  CHECK(hosts[1]->Prepare(48000,64) && hosts[1]->StartProcessing());
  CHECK(hosts[1]->Process({input.data(),input.data(),left.data(),right.data(),64,false}));
  CHECK(std::abs(left[0]-.25f)<1e-6); hosts[1]->StopProcessing();
  PluginState invalid; CHECK(hosts[0]->CaptureState(invalid,error)); invalid.component[0]=0;
  CHECK(hosts[0]->Load(dll,classes[0].class_id,parent,invalid,false));
  CHECK(!hosts[0]->StateWarning().empty());
  for(auto& host:hosts) host->Close();
  DestroyWindow(parent); hosts.clear(); fs::remove_all(folder); CoUninitialize();
  std::cout<<"PASS: x64 gate, recursive scan, shell IDs, parameter/chunk state, editors, auxiliary/legacy audio, restart and serial bypass"<<std::endl;
}
