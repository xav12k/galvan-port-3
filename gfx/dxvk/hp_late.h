// hp_late.h - adds the time of a scope to the causes of a late picture (runtime/src/hitch.c).
#pragma once
#include <cstdint>
extern "C" __attribute__((weak)) void hitch_add(int kind, uint64_t t0);
extern "C" __attribute__((weak)) uint64_t w64_now_ns(void);
struct HpLate {
  enum { Shader = 2, Memory = 5, Data = 6, Chip = 7, Measure = 8, Hidden = 10 };
  int kind; uint64_t t0;
  explicit HpLate(int k) : kind(k), t0(hitch_add ? w64_now_ns() : 0) { }
  ~HpLate() { if (hitch_add) hitch_add(kind, t0); }
};
