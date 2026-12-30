// VST2 contract fixture: shell, chunk/parameter state, native/generic editor,
// auxiliary channels, replacing/legacy processing and host lifecycle.
#include <Windows.h>
#include <cstring>
#include "plugin/vst2_abi.h"
using namespace solo::plugin::vst2;
namespace {
constexpr int kParameter = 0x50476e31, kChunk = 0x43476e31, kLegacy = 0x41476e31;
struct Instance {
  Effect effect{}; Callback host = nullptr; float gain = .5f;
  bool active = false, started = false; int enumeration = 0, program = 1;
  HWND editor = nullptr; EditorRect rect{0, 0, 90, 280};
};
Instance& Self(Effect* e) { return *static_cast<Instance*>(e->object); }
float __cdecl Get(Effect* e, int) { return Self(e).gain; }
void __cdecl Set(Effect* e, int, float value) { Self(e).gain = value; }
void __cdecl Audio(Effect* e, float** in, float** out, int frames) {
  auto& self = Self(e);
  const auto* time = reinterpret_cast<TimeInfo*>(self.host(e,7,0,0,nullptr,0));
  const bool valid = self.active && self.started && time && time->sampleRate == 48000 &&
      self.host(e,23,0,0,nullptr,0) == 2;
  for (int i=0;i<frames;++i) {
    for (int c=0;c<e->outputs;++c) {
      const float value = valid ? in[c][i]*self.gain : -1000;
      if(e->uniqueID==kLegacy) out[c][i]+=value; else out[c][i]=value;
    }
    in[0][i]=999; // caller's input must remain intact
  }
}
std::intptr_t __cdecl Dispatch(Effect* e,int op,int index,std::intptr_t value,void* ptr,float) {
  auto& self=Self(e);
  switch(op) {
    case 0: return 1;
    case 1: delete &self; return 0;
    case 2: self.program=static_cast<int>(value); return 1;
    case 3: return self.program;
    case 8: if(ptr) std::strcpy(static_cast<char*>(ptr),"Gain"); return 1;
    case 12: self.active=value!=0; return 1;
    case 13: *static_cast<EditorRect**>(ptr)=&self.rect; return 1;
    case 14:
      self.editor=CreateWindowExW(0,L"STATIC",L"VST2 native fixture",WS_CHILD|WS_VISIBLE,
        0,0,280,90,static_cast<HWND>(ptr),nullptr,GetModuleHandleW(nullptr),nullptr);
      self.host(e,15,280,90,nullptr,0); return 1;
    case 15: if(self.editor) DestroyWindow(self.editor); self.editor=nullptr; return 1;
    case 23: if(e->uniqueID!=kChunk) return 0; *static_cast<void**>(ptr)=&self.gain; return 4;
    case 24: if(!self.host(e,7,0,0,nullptr,0)) { self.gain=-1000; return 0; } if(value==4) std::memcpy(&self.gain,ptr,4); self.program=0; return 0;
    case 35: return e->uniqueID==0 ? 10 : 1;
    case 45: if(ptr) std::strcpy(static_cast<char*>(ptr),"VST2 fixture"); return 1;
    case 47: if(ptr) std::strcpy(static_cast<char*>(ptr),"MiniVstHost tests"); return 1;
    case 49: return 1;
    case 70: {
      const int ids[]={kParameter,kChunk,kLegacy};
      const char* names[]={"Parameter gain","Chunk gain","Legacy gain"};
      if(self.enumeration>=3) return 0;
      std::strcpy(static_cast<char*>(ptr),names[self.enumeration]); return ids[self.enumeration++];
    }
    case 71: self.started=true; return 1;
    case 72: self.started=false; return 1;
    default: return 0;
  }
}
}
extern "C" __declspec(dllexport) Effect* __cdecl VSTPluginMain(Callback host) {
  if(!host || host(nullptr,1,0,0,nullptr,0)!=2400) return nullptr;
  const auto* time=reinterpret_cast<TimeInfo*>(host(nullptr,7,0,0,nullptr,0));
  if(!time || time->sampleRate!=48000 || time->tempo<=0 || time->flags!=0) return nullptr;
  auto* self=new Instance; auto& e=self->effect; self->host=host;
  e.magic=kMagic; e.dispatcher=&Dispatch; e.process=&Audio;
  e.setParameter=&Set; e.getParameter=&Get;
  e.programs=2; e.parameters=1; e.inputs=e.outputs=4;
  e.uniqueID=static_cast<int>(host(nullptr,2,0,0,nullptr,0));
  e.flags=e.uniqueID==kLegacy ? 0 : 1<<4;
  if(e.uniqueID==kChunk) e.flags |= 1 | (1<<5);
  e.object=self; e.version=1; e.processReplacing=&Audio;
  return &e;
}
