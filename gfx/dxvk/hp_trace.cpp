// hp_trace.cpp - a "device lost" says nothing about its cause. So the chip itself writes the number of each pass into memory when it
// begins it and when it is through with it (VK_AMD_buffer_marker, cheap: one packet each), and when the driver stops, the log says
// which pass began and never ended, with its shaders. W64_GPU_TRACE=0 turns it off.
#include <atomic>
#include <cstdlib>
#include <mutex>
#include "src/dxvk/hp_trace.h"
#include "src/dxvk/dxvk_adapter.h"

extern "C" void w64_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

namespace dxvk {
  struct Piece { uint32_t id = 0, x = 0, y = 0, z = 0, draws = 0; char kind = 0; std::string vs, ps; };
  static constexpr uint32_t N = 2048;
  static Piece g_pieces[N];
  static std::atomic<uint32_t> g_next{1};
  static std::mutex g_mu;
  static std::atomic<VkDevice> g_dev{VK_NULL_HANDLE};
  static PFN_vkCmdWriteBufferMarkerAMD g_write = nullptr;
  static VkBuffer g_buf = VK_NULL_HANDLE;
  static volatile uint32_t* g_seen = nullptr;            // [0] begun last, [1] ended last

  static void start(DxvkDevice* dev) {
    std::lock_guard<std::mutex> l(g_mu);
    auto vk = dev->vkd();
    if (g_dev.load() == vk->device()) return;
    g_write = nullptr;
    const char* off = getenv("W64_GPU_TRACE");
    auto fn = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(vk->sym("vkCmdWriteBufferMarkerAMD"));
    if (fn && !(off && *off == '0')) {
      VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
      bi.size = 256;
      bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      VkMemoryRequirements rq = { };
      VkDeviceMemory mem = VK_NULL_HANDLE;
      void* at = nullptr;
      if (vk->vkCreateBuffer(vk->device(), &bi, nullptr, &g_buf) == VK_SUCCESS) {
        vk->vkGetBufferMemoryRequirements(vk->device(), g_buf, &rq);
        auto mp = dev->adapter()->memoryProperties();
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < mp.memoryTypeCount && !mem; i++) {
          if (!(rq.memoryTypeBits & (1u << i)) || (mp.memoryTypes[i].propertyFlags & want) != want) continue;
          VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, rq.size, i };
          vk->vkAllocateMemory(vk->device(), &ai, nullptr, &mem);
        }
        if (mem && vk->vkBindBufferMemory(vk->device(), g_buf, mem, 0) == VK_SUCCESS
         && vk->vkMapMemory(vk->device(), mem, 0, VK_WHOLE_SIZE, 0, &at) == VK_SUCCESS) {
          g_seen = static_cast<volatile uint32_t*>(at);
          g_seen[0] = g_seen[1] = 0;
          g_write = fn;
        }
      }
    }
    w64_log("[gpu] %s", g_write ? "each pass leaves a mark: the log will say where the driver stopped" : "this driver has no marks for passes");
    g_dev.store(vk->device());
  }

  uint32_t hpTraceBegin(DxvkDevice* dev, VkCommandBuffer cmd, char kind, uint32_t x, uint32_t y, uint32_t z) {
    if (g_dev.load(std::memory_order_acquire) != dev->vkd()->device()) start(dev);
    if (!g_write) return 0;
    uint32_t id = g_next.fetch_add(1);
    if (!id) id = g_next.fetch_add(1);
    Piece& p = g_pieces[id % N];
    p.id = id; p.kind = kind; p.x = x; p.y = y; p.z = z; p.draws = 0;
    p.vs.clear(); p.ps.clear();
    g_write(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_buf, 0, id);
    return id;
  }

  void hpTraceEnd(DxvkDevice* dev, VkCommandBuffer cmd, uint32_t id, const std::string& vs, const std::string& ps, uint32_t draws) {
    if (!id || !g_write) return;
    Piece& p = g_pieces[id % N];
    p.vs = vs; p.ps = ps; p.draws = draws;
    g_write(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_buf, 4, id);
  }

  extern "C" void hp_trace_report(void) {
    if (!g_write || !g_seen) return;
    const uint32_t begun = g_seen[0], ended = g_seen[1];
    w64_log("[gpu] stopped: pass %u was begun last, %u ended last, %u recorded", begun, ended, g_next.load() - 1);
    uint32_t from = ended > 4 ? ended - 4 : 1, to = begun + 2;
    if (to > from + 24) from = to - 24;
    for (uint32_t i = from; i <= to; i++) {
      const Piece& p = g_pieces[i % N];
      if (p.id != i) continue;
      w64_log("[gpu]  %s %u %s %ux%ux%u, %u draws, %s %s", i <= ended ? "done   " : i <= begun ? "STOPPED" : "next   ", i,
        p.kind == 'G' ? "picture" : p.kind == 'I' ? "compute (indirect)" : "compute", p.x, p.y, p.z, p.draws, p.vs.c_str(), p.ps.c_str());
    }
  }
}
