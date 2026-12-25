// PC textures (BC1..BC7) on GPUs without them: every Mali, PowerVR and older Exynos. See hp_bcemu.cpp.
#pragma once
#include <cstdint>
#include <vulkan/vulkan.h>
namespace dxvk::bcemu {
  void init(bool gpuHasBc);                     // HP_BC_EMU=1 / 0: always / never
  bool on();
  inline bool isBc(VkFormat f) { return f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK; }
  VkFormat map(VkFormat f);                     // the format the GPU gets (the same block size)
  uint64_t size(VkFormat bc, VkExtent3D e);     // bytes of a region, blocks tightly packed
  // the blocks of a region from src (rows of blocks `row` bytes apart, layers `slice`) to dst, tightly packed
  void convert(VkFormat bc, void* dst, const void* src, uint32_t row, uint32_t slice, VkExtent3D e);
}
