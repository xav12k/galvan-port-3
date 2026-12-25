// PC textures (BC1..BC7) on GPUs without them: every Mali, PowerVR and older Exynos.
//
// Why: Unreal's textures are BC1/3/4/5/7. A phone GPU without VkPhysicalDeviceFeatures::textureCompressionBC cannot make
// them: Direct3D 11 is then not offered at all and the game does not start.
// What it does: DXVK's format table hands the GPU ETC2 / EAC formats instead (every Vulkan phone has them), and the data
// is converted when the game uploads it: decoded (bcdec) and encoded again (etcpak), a 4x4 block for a 4x4 block of the
// same size, so memory, pitches and copies between textures stay as they are:
//   BC1 -> ETC2 RGB   BC2, BC3, BC7 -> ETC2 RGBA   BC4 -> EAC R11   BC5 -> EAC RG11
//   BC6H (HDR) -> ETC2 RGBA, cut at 1.0
// Large levels are shared by up to 4 threads.
// What it does not do: BC1's one-bit alpha (Unreal uses BC3 for masks); reading such a texture back.
// etcpak (BSD-3-Clause, Bartosz Taudul), bcdec (MIT / public domain, Sergii Kudlai): third_party/etcpak.
#include "hp_bcemu.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#define BCDEC_IMPLEMENTATION
#define BCDEC_STATIC
#include "bcdec.h"
#include "ProcessRGB.hpp"

namespace dxvk::bcemu {
  static bool s_on = false;
  bool on() { return s_on; }
  void init(bool gpuHasBc) {
    const char* e = std::getenv("HP_BC_EMU");
    s_on = e && *e ? std::atoi(e) != 0 : !gpuHasBc;
  }

  static bool small(VkFormat f) {
    return (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK) || f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK;
  }
  VkFormat map(VkFormat f) {
    if (!s_on) return f;
    switch (f) {
      case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: return VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
      case VK_FORMAT_BC1_RGB_SRGB_BLOCK:  case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:  return VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK;
      case VK_FORMAT_BC2_UNORM_BLOCK: case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC7_UNORM_BLOCK:
      case VK_FORMAT_BC6H_UFLOAT_BLOCK: case VK_FORMAT_BC6H_SFLOAT_BLOCK:      return VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
      case VK_FORMAT_BC2_SRGB_BLOCK: case VK_FORMAT_BC3_SRGB_BLOCK: case VK_FORMAT_BC7_SRGB_BLOCK: return VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
      case VK_FORMAT_BC4_UNORM_BLOCK: return VK_FORMAT_EAC_R11_UNORM_BLOCK;
      case VK_FORMAT_BC4_SNORM_BLOCK: return VK_FORMAT_EAC_R11_SNORM_BLOCK;
      case VK_FORMAT_BC5_UNORM_BLOCK: return VK_FORMAT_EAC_R11G11_UNORM_BLOCK;
      case VK_FORMAT_BC5_SNORM_BLOCK: return VK_FORMAT_EAC_R11G11_SNORM_BLOCK;
      default: return f;
    }
  }
  uint64_t size(VkFormat bc, VkExtent3D e) {
    return uint64_t(small(bc) ? 8 : 16) * ((e.width + 3) / 4) * ((e.height + 3) / 4) * e.depth;
  }

  // one row of blocks
  static void line(VkFormat f, uint8_t* dst, const uint8_t* src, uint32_t blocks, std::vector<uint32_t>& px) {
    const uint32_t w = blocks * 4;
    px.resize(size_t(w) * 4);                                  // 4 rows of pixels, bytes B G R A
    const bool sn = f == VK_FORMAT_BC4_SNORM_BLOCK || f == VK_FORMAT_BC5_SNORM_BLOCK;
    const uint32_t bs = small(f) ? 8 : 16;
    for (uint32_t b = 0; b < blocks; b++, src += bs) {
      uint32_t* o = px.data() + b * 4;
      switch (f) {
        case VK_FORMAT_BC4_UNORM_BLOCK: case VK_FORMAT_BC4_SNORM_BLOCK: case VK_FORMAT_BC5_UNORM_BLOCK: case VK_FORMAT_BC5_SNORM_BLOCK: {
          uint8_t in[16], v[2][16];
          std::memcpy(in, src, bs);
          for (uint32_t c = 0; c < bs / 8; c++) {              // signed: moved to 0..255 here, back after encoding
            if (sn) { in[8 * c] ^= 0x80; in[8 * c + 1] ^= 0x80; }
            bcdec_bc4(in + 8 * c, v[c], 4);
          }
          for (uint32_t i = 0; i < 16; i++) o[(i >> 2) * w + (i & 3)] = 0xFF000000u | uint32_t(v[0][i]) << 16 | (bs == 16 ? uint32_t(v[1][i]) << 8 : 0);
          break;
        }
        case VK_FORMAT_BC6H_UFLOAT_BLOCK: case VK_FORMAT_BC6H_SFLOAT_BLOCK: {
          float v[48];
          bcdec_bc6h_float(src, v, 12, f == VK_FORMAT_BC6H_SFLOAT_BLOCK);
          for (uint32_t i = 0; i < 16; i++) {
            uint32_t p = 0xFF000000u;
            for (uint32_t c = 0; c < 3; c++) p |= uint32_t(std::min(std::max(v[3 * i + c], 0.0f), 1.0f) * 255.0f + 0.5f) << (16 - 8 * c);
            o[(i >> 2) * w + (i & 3)] = p;
          }
          break;
        }
        default: {
          uint32_t v[16];
          if (f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK) bcdec_bc1(src, v, 16);
          else if (f <= VK_FORMAT_BC2_SRGB_BLOCK) bcdec_bc2(src, v, 16);
          else if (f <= VK_FORMAT_BC3_SRGB_BLOCK) bcdec_bc3(src, v, 16);
          else bcdec_bc7(src, v, 16);
          for (uint32_t i = 0; i < 16; i++) { uint32_t p = v[i]; o[(i >> 2) * w + (i & 3)] = (p & 0xFF00FF00u) | (p & 0xFFu) << 16 | (p >> 16 & 0xFFu); }
        }
      }
    }
    uint64_t* d = reinterpret_cast<uint64_t*>(dst);
    if (bs == 8 && f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK) CompressEtc2Rgb(px.data(), d, blocks, w, true);
    else if (bs == 8) CompressEacR(px.data(), d, blocks, w);
    else if (f == VK_FORMAT_BC5_UNORM_BLOCK || f == VK_FORMAT_BC5_SNORM_BLOCK) CompressEacRg(px.data(), d, blocks, w);
    else CompressEtc2Rgba(px.data(), d, blocks, w, true);
    if (sn) for (uint32_t i = 0; i < blocks * bs; i += 8) dst[i] ^= 0x80;       // the block's base value, signed
  }

  void convert(VkFormat bc, void* dst, const void* src, uint32_t row, uint32_t slice, VkExtent3D e) {
    const uint32_t bw = (e.width + 3) / 4, bh = (e.height + 3) / 4, bs = small(bc) ? 8 : 16, rows = bh * e.depth;
    auto part = [&] (uint32_t a, uint32_t b) {
      std::vector<uint32_t> px;
      for (uint32_t i = a; i < b; i++)
        line(bc, static_cast<uint8_t*>(dst) + size_t(i) * bw * bs,
             static_cast<const uint8_t*>(src) + size_t(i / bh) * slice + size_t(i % bh) * row, bw, px);
    };
    uint32_t n = uint64_t(rows) * bw >= 8192 ? 4 : 1;          // from 512 x 256 on
    if (n > rows) n = 1;
    std::vector<std::thread> t;
    for (uint32_t i = 1; i < n; i++) t.emplace_back(part, rows * i / n, rows * (i + 1) / n);
    part(0, rows / n);
    for (auto& x : t) x.join();
  }
}
