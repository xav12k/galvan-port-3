// hp_trace.h - which piece of work the graphics chip was in when the driver stopped (hp_trace.cpp).
#pragma once
#include "dxvk_device.h"

namespace dxvk {
  /// Before a pass or a dispatch, outside of render passes. Returns its number (0: this driver has no markers).
  uint32_t hpTraceBegin(DxvkDevice* dev, VkCommandBuffer cmd, char kind, uint32_t x, uint32_t y, uint32_t z);
  void hpTraceEnd(DxvkDevice* dev, VkCommandBuffer cmd, uint32_t id, const std::string& vs, const std::string& ps, uint32_t draws);
}
