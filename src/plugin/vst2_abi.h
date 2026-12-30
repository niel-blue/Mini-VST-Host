#pragma once
// Minimal VST2 interoperability declarations. Layout/opcodes checked against
// the GPL-2.0-or-later VeSTige interface by Javier Serrano Polo (2006):
// https://github.com/falkTX/Carla/blob/main/source/includes/vestige/vestige.h
// Adapted declarations are distributed under GPL-3.0-only with this host.
// No Steinberg VST2 SDK is required or included.
#include <cstddef>
#include <cstdint>
namespace solo::plugin::vst2 {
struct Effect;
using Callback = std::intptr_t (__cdecl*)(Effect*, std::int32_t, std::int32_t,
                                        std::intptr_t, void*, float);
using Process = void (__cdecl*)(Effect*, float**, float**, std::int32_t);
#pragma pack(push, 8)
struct Effect {
  std::int32_t magic;
  Callback dispatcher;
  Process process;
  void (__cdecl* setParameter)(Effect*, std::int32_t, float);
  float (__cdecl* getParameter)(Effect*, std::int32_t);
  std::int32_t programs, parameters, inputs, outputs, flags;
  std::intptr_t reserved1, reserved2;
  std::int32_t initialDelay, realQualities, offlineQualities;
  float ioRatio;
  void* object;
  void* user;
  std::int32_t uniqueID, version;
  Process processReplacing;
  void (__cdecl* processDoubleReplacing)(Effect*, double**, double**, std::int32_t);
  char future[56];
};
struct EditorRect { std::int16_t top, left, bottom, right; };
struct TimeInfo {
  double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos;
  double cycleStartPos, cycleEndPos;
  std::int32_t numerator, denominator, smpteOffset, smpteRate, nextClock, flags;
};
#pragma pack(pop)
using Entry = Effect* (__cdecl*)(Callback);
constexpr std::int32_t kMagic = 0x56737450;
static_assert(sizeof(void*) == 8, "VST2 hosting is x64-only");
static_assert(sizeof(Effect) == 192 && offsetof(Effect, processReplacing) == 120);
static_assert(sizeof(TimeInfo) == 88);
}
