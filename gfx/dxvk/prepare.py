"""Prepare the pinned zlib-licensed DXVK native 1.9.2b (d3d11 + dxgi) for
ARM64 Android and a headless Linux host.

  prepare.py <dxvk-native checkout> <output dir>

Generic ARM64/Android adaptations follow nfsu2-recompiled's
ports/dxvk_android/prepare.py (MIT); the Direct3D 11 parts are this project's.
Every patch asserts its anchor text, so a different DXVK revision fails loudly.
"""
import argparse, hashlib, pathlib, shutil, subprocess

PIN = "c8dc91fabd00cac11d697ccf07426e798393cd40"
ap = argparse.ArgumentParser()
ap.add_argument("source", type=pathlib.Path)
ap.add_argument("output", type=pathlib.Path)
args = ap.parse_args()
rev = subprocess.check_output(["git", "-C", str(args.source), "rev-parse", "HEAD"], text=True).strip()
if rev != PIN:
    raise SystemExit("Unexpected DXVK revision: " + rev)
if args.output.exists():
    shutil.rmtree(args.output)
args.output.mkdir(parents=True)
for d in ("src", "include"):
    shutil.copytree(args.source / d, args.output / d)
shutil.copy2(args.source / "LICENSE", args.output / "LICENSE")
here = pathlib.Path(__file__).parent
nfs = here / "include"
if not (nfs / "vulkan_android.h").is_file():
    nfs = here / ".." / ".." / "third_party" / "dxvk_android_include"
for h in ("vulkan_android.h", "vulkan_xlib.h"):
    shutil.copy2(nfs / h, args.output / "include/vulkan" / h)


def replace(path, old, new, count=1):
    f = args.output / path
    t = f.read_text()
    if t.count(old) < 1:
        raise SystemExit(f"Patch mismatch: {path}: {old[:60]!r}")
    f.write_text(t.replace(old, new, count) if count else t.replace(old, new))


# ---- ARM64: no x86 intrinsics -------------------------------------------
replace("src/util/util_bit.h", "#pragma once", "#pragma once\n#include <cstdint>")
replace("src/util/util_bit.h", "#ifndef _MSC_VER", "#if defined(__i386__) || defined(__x86_64__)\n#ifndef _MSC_VER")
replace("src/util/util_bit.h", '#include "util_likely.h"', '#endif // x86 intrinsics\n#include "util_likely.h"')
replace("src/util/util_bit.h", "#elif defined(__GNUC__) || defined(__clang__)\n    uint32_t res;",
        "#elif defined(__aarch64__) || defined(__arm__)\n    return n ? __builtin_ctz(n) : 32;\n    #elif defined(__GNUC__) || defined(__clang__)\n    uint32_t res;")
replace("src/util/util_bit.h", "#if defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)", "#if defined(__i386__) || defined(__x86_64__)")
replace("src/util/sync/sync_spinlock.h", "_mm_pause();",
        '#if defined(__aarch64__) || defined(__arm__)\n        asm volatile("yield");\n#else\n        _mm_pause();\n#endif')
replace("src/util/util_vector.h", "    __m128 value = _mm_load_ps(a.data);",
        "#if defined(__aarch64__) || defined(__arm__)\n    for (unsigned i = 0; i < 4; ++i) result.data[i] = a.data[i] == a.data[i] ? a.data[i] : 0.0f;\n#else\n    __m128 value = _mm_load_ps(a.data);")
replace("src/util/util_vector.h", "    _mm_store_ps(result.data, value);", "    _mm_store_ps(result.data, value);\n#endif")

# ---- logging: everything through one host hook (logcat / runtime log) ----
replace("src/util/log/log.cpp", '#include "log.h"\n',
        '#include "log.h"\nextern "C" __attribute__((weak)) void hp_dxvk_log(int level, const char* line);\n')
replace("src/util/log/log.cpp", "        std::cerr << prefix << line << std::endl;\n",
        "        std::cerr << prefix << line << std::endl;\n        if (hp_dxvk_log) hp_dxvk_log(int(level), line.c_str());\n")

# ---- Android presents landscape images as SUBOPTIMAL every frame ----------
replace("src/d3d11/d3d11_swapchain.cpp",
        "    if (status != VK_SUCCESS)\n      RecreateSwapChain(m_vsync);",
        "    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR)\n      RecreateSwapChain(m_vsync);")

# ---- d3d11 and dxgi live in one library here: one logger instance ---------
replace("src/dxgi/dxgi_main.cpp", '  Logger Logger::s_instance("dxgi.log");\n', '  // logger instance: see d3d11_main.cpp (single library)\n')

# DXVK caps allocations at 80% of the reported heap on unified-memory devices.
# That presumes a real heap size; lavapipe (host tests) reports a fixed 2 GB,
# less than the game uses for one track. HP_DXVK_NO_HEAP_BUDGET=1 lifts the cap.
replace("src/dxvk/dxvk_memory.cpp",
        "        m_memHeaps[i].budget = (8 * m_memProps.memoryHeaps[i].size) / 10;",
        "        m_memHeaps[i].budget = env::getEnvVar(\"HP_DXVK_NO_HEAP_BUDGET\").empty() ? (8 * m_memProps.memoryHeaps[i].size) / 10 : 0;")

# Qualcomm's proprietary driver (seen on Adreno 830, driver 512.800.72): a fragment
# shader that declares the SignedZeroInfNanPreserve execution mode
# (VK_KHR_shader_float_controls) reads gl_FragCoord as (0,0). Every full-screen
# pass of the engine derives its texture coordinates from SV_Position, so the
# whole post-processing chain collapsed to one texel. d3d11.floatControls
# therefore defaults to off on that driver (a dxvk.conf entry still overrides).
replace("src/d3d11/d3d11_options.cpp",
        "    this->floatControls         = config.getOption<bool>(\"d3d11.floatControls\", true);",
        "    this->floatControls         = config.getOption<bool>(\"d3d11.floatControls\",\n"
        "      devInfo.khrDeviceDriverProperties.driverID != VK_DRIVER_ID_QUALCOMM_PROPRIETARY_KHR);")
# ---- implicit flush at render-target changes under the bridge's control ----------
replace("src/d3d11/d3d11_context_imm.cpp", '          ID3D11DepthStencilView*           pDepthStencilView) {\n    FlushImplicit(TRUE);\n    \n    D3D11DeviceContext::OMSetRenderTargets(', '          ID3D11DepthStencilView*           pDepthStencilView) {\n    if (int m = hp_rp_mode()) { if (m == 2) Flush(); else TmBarrier(); } else if (hp_rt_change_flush()) FlushImplicit(TRUE);\n    \n    D3D11DeviceContext::OMSetRenderTargets(')
replace("src/d3d11/d3d11_context_imm.cpp", '    const UINT*                             pUAVInitialCounts) {\n    FlushImplicit(TRUE);\n\n    D3D11DeviceContext::OMSetRenderTargetsAndUnorderedAccessViews(', '    const UINT*                             pUAVInitialCounts) {\n    if (int m = hp_rp_mode()) { if (m == 2) Flush(); else TmBarrier(); } else if (hp_rt_change_flush()) FlushImplicit(TRUE);\n\n    D3D11DeviceContext::OMSetRenderTargetsAndUnorderedAccessViews(')
replace("src/d3d11/d3d11_context_imm.cpp", 'namespace dxvk {\n  \n  D3D11ImmediateContext::D3D11ImmediateContext(', '// tm: the bridge places the submission boundaries between render passes itself (rp_split\n// in gfx/d3d11_bridge.cpp), because on Adreno a boundary between certain passes decides\n// whether a frame comes out right. DXVK\'s timer-driven flush at a render-target change\n// would add one wherever 750 us happen to have passed. g_hp_dxvk_implicit_flush = 0 turns\n// that one off (the other implicit flushes -- query polls, busy resources -- stay);\n// HP_DXVK_IMPLICIT_FLUSH sets it, the bridge chooses the default.\nextern "C" { int g_hp_dxvk_implicit_flush = -1; int hp_rp_mode(void); }\nstatic inline bool hp_rt_change_flush() {\n  if (g_hp_dxvk_implicit_flush < 0) {\n    const char* e = getenv("HP_DXVK_IMPLICIT_FLUSH");\n    g_hp_dxvk_implicit_flush = e && *e ? atoi(e) : 1;\n  }\n  return g_hp_dxvk_implicit_flush != 0;\n}\n\nnamespace dxvk {\n  \n  D3D11ImmediateContext::D3D11ImmediateContext(')
replace("src/d3d11/d3d11_context_imm.cpp", '#include "d3d11_cmdlist.h"', '#include <cstdlib>\n#include "d3d11_cmdlist.h"')

# ---- Command buffers in flight ---------------------------------------------
# The bridge splits render passes with a Flush (one submission each) where Adreno needs it
# (gfx/d3d11_bridge.cpp, rp_split): ~40 submissions per frame in a race. DXVK 1.9 lets only
# 18 command buffers be submitted-but-unfinished; beyond that the CS thread waits for the
# GPU, so the next frame could not be recorded while the GPU drew this one and CPU and GPU
# ran one after the other (frame time = CPU + GPU, "in Present" ~ GPU time). 96 covers
# about two frames; the frame latency limit (3 frames) still bounds how far ahead the CPU runs.
replace("src/dxvk/dxvk_limits.h", "    MaxNumQueuedCommandBuffers  =    18,", "    MaxNumQueuedCommandBuffers  =    96,")

# ---- Render-pass split without a submission (TM_RP_BARRIER) --------------------
# The bridge's Adreno render-pass splits (rp_split) were Flushes: ~40 submissions per frame,
# costing CPU time and about a third of the GPU time. hp_dxvk_barrier() ends the render
# pass and records a full memory barrier instead, in the same command buffer.
replace("src/dxvk/dxvk_context.h", "    void flushCommandList();\n",
        "    void flushCommandList();\n\n    /** tm: end the render pass, full memory barrier (render-pass split without a submission) */\n    void tmFullBarrier();\n")
replace("src/dxvk/dxvk_context.cpp", "  void DxvkContext::beginQuery(const Rc<DxvkGpuQuery>& query) {",
        "  void DxvkContext::tmFullBarrier() {\n"
        "    this->spillRenderPass(true);\n"
        "    m_execBarriers.recordCommands(m_cmd);\n"
        "    this->emitMemoryBarrier(0,\n"
        "      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,\n"
        "      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);\n"
        "  }\n\n\n"
        "  void DxvkContext::beginQuery(const Rc<DxvkGpuQuery>& query) {")
replace("src/d3d11/d3d11_context_imm.h", "    void STDMETHODCALLTYPE Flush();\n",
        "    void STDMETHODCALLTYPE Flush();\n\n    void TmBarrier();\n")
replace("src/d3d11/d3d11_context_imm.cpp", "  void STDMETHODCALLTYPE D3D11ImmediateContext::Flush() {",
        "  void D3D11ImmediateContext::TmBarrier() {\n"
        "    D3D10DeviceLock lock = LockContext();\n"
        "    EmitCs([] (DxvkContext* ctx) { ctx->tmFullBarrier(); });\n"
        "  }\n\n\n"
        "  void STDMETHODCALLTYPE D3D11ImmediateContext::Flush() {")
f = args.output / "src/d3d11/d3d11_context_imm.cpp"
f.write_text(f.read_text() + '\n// tm: called by the bridge (gfx/d3d11_bridge.cpp, rp_split)\n'
             'extern "C" void hp_dxvk_barrier(ID3D11DeviceContext* c) {\n'
             '  if (c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE) static_cast<dxvk::D3D11ImmediateContext*>(c)->TmBarrier();\n'
             '  else c->Flush();\n'
             '}\n')

# ---- Feature levels on smaller Adreno GPUs --------------------------------
# DXVK 1.9 asks for a set of Vulkan features per D3D feature level and offers the highest
# level whose set the GPU has. The Adreno 710 driver of the iPlay60 mini Turbo (driver
# 0615.84) lacks some of the 9_3..11_0 ones, so the game got level 9_2, took its low-end
# render path and crashed in it (0x007D1F40). Trackmania does not use stream output,
# multiple viewports or the other "nice to have" features below, so they are enabled when
# present and no longer decide the level. GPUs that have them all (Odin3, Adreno 830)
# behave exactly as before. The ones a GPU lacks are logged once.
D = "src/d3d11/d3d11_device.cpp"
import re
for feat in ("independentBlend", "multiViewport", "shaderImageGatherExtended", "dualSrcBlend", "imageCubeArray",
             "drawIndirectFirstInstance", "fragmentStoresAndAtomics", "multiDrawIndirect", "tessellationShader"):
    m = re.search(r"\n( +enabled\.core\.features\.%s +)= VK_TRUE;" % feat, (args.output / D).read_text())
    if not m:
        raise SystemExit("Patch mismatch: %s: %s" % (D, feat))
    replace(D, m.group(1) + "= VK_TRUE;", m.group(1) + "= supported.core.features.%s;" % feat)
replace(D, "      enabled.extTransformFeedback.transformFeedback              = VK_TRUE;\n      enabled.extTransformFeedback.geometryStreams                = VK_TRUE;",
        "      enabled.extTransformFeedback.transformFeedback              = supported.extTransformFeedback.transformFeedback;\n"
        "      enabled.extTransformFeedback.geometryStreams                = supported.extTransformFeedback.geometryStreams;")
replace(D, "      enabled.core.features.vertexPipelineStoresAndAtomics        = VK_TRUE;\n    }\n    \n    return enabled;",
        "      enabled.core.features.vertexPipelineStoresAndAtomics        = VK_TRUE;\n    }\n    \n"
        "    static bool tmLogged = false;\n"
        "    if (!tmLogged && featureLevel >= D3D_FEATURE_LEVEL_11_0) {\n"
        "      tmLogged = true;\n"
        "      std::string m;\n"
        "      const auto& f = supported.core.features;\n"
        "      if (!f.independentBlend) m += \" independentBlend\";\n"
        "      if (!f.multiViewport) m += \" multiViewport\";\n"
        "      if (!f.shaderImageGatherExtended) m += \" shaderImageGatherExtended\";\n"
        "      if (!f.dualSrcBlend) m += \" dualSrcBlend\";\n"
        "      if (!f.imageCubeArray) m += \" imageCubeArray\";\n"
        "      if (!f.drawIndirectFirstInstance) m += \" drawIndirectFirstInstance\";\n"
        "      if (!f.fragmentStoresAndAtomics) m += \" fragmentStoresAndAtomics\";\n"
        "      if (!f.multiDrawIndirect) m += \" multiDrawIndirect\";\n"
        "      if (!f.tessellationShader) m += \" tessellationShader\";\n"
        "      if (!supported.extTransformFeedback.transformFeedback) m += \" transformFeedback\";\n"
        "      if (!m.empty()) Logger::warn(str::format(\"tm: GPU lacks optional features:\", m));\n"
        "    }\n"
        "    return enabled;")

# ---- House Party: Win32 waitable objects through the recompiled runtime ---------------------
# DXVK native has no Win32 events, so the frame latency waitable object (Unity's flip-model
# swap chain asks for one) threw, and ID3D11DeviceContext3::Flush1 never signalled its event.
# The runtime provides them as guest handles (runtime/src/k32_sync.c, hp_dxvk_* hooks).
HOOKS = ('#include <cstdint>\n'
         'extern "C" void* hp_dxvk_sem_create(uint32_t initial, uint32_t max);\n'
         'extern "C" void hp_dxvk_sem_release(void* h);\n'
         'extern "C" void hp_dxvk_event_set(void* h);\n'
         'extern "C" void hp_dxvk_handle_close(void* h);\n')
SW = "src/d3d11/d3d11_swapchain.cpp"
replace(SW, '#include "d3d11_swapchain.h"\n', '#include "d3d11_swapchain.h"\n' + HOOKS, 1)
replace(SW, '      throw DxvkError("DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT not supported on this platform.");',
        '      if (const char* hpMin = getenv("HP_FRAME_LATENCY")) m_frameLatency = std::max<uint32_t>(m_frameLatency, uint32_t(std::atoi(hpMin)));\n'
        '      m_frameLatencyEvent = hp_dxvk_sem_create(m_frameLatency ? m_frameLatency : 1, 16);')
replace(SW, '  void D3D11SwapChain::DestroyFrameLatencyEvent() {\n#ifndef DXVK_NATIVE\n    CloseHandle(m_frameLatencyEvent);\n#endif',
        '  void D3D11SwapChain::DestroyFrameLatencyEvent() {\n#ifndef DXVK_NATIVE\n    CloseHandle(m_frameLatencyEvent);\n#else\n'
        '    if (m_frameLatencyEvent) hp_dxvk_handle_close(m_frameLatencyEvent);\n#endif')
replace(SW, '        ReleaseSemaphore(cFrameLatencyEvent, 1, nullptr);\n      });\n    }\n#endif',
        '        ReleaseSemaphore(cFrameLatencyEvent, 1, nullptr);\n      });\n    }\n#else\n'
        '    if (m_frameLatencyEvent) {\n'
        '      m_frameLatencySignal->setCallback(m_frameId, [cFrameLatencyEvent = m_frameLatencyEvent] () {\n'
        '        hp_dxvk_sem_release(cFrameLatencyEvent);\n'
        '      });\n'
        '    }\n#endif')
CI = "src/d3d11/d3d11_context_imm.cpp"
replace(CI, '#include <cstdlib>\n', '#include <cstdlib>\n' + HOOKS, 1)
replace(CI, '  void D3D11ImmediateContext::SignalEvent(HANDLE hEvent) {\n#ifndef DXVK_NATIVE',
        '  void D3D11ImmediateContext::SignalEvent(HANDLE hEvent) {\n#ifdef DXVK_NATIVE\n#define SetEvent(h) hp_dxvk_event_set(h)\n#endif\n#if 1')

# ---- HP_DXVK_ADRENO_SIM=1: a desktop GPU reports what the Adreno 730 lacks ----------------
# Host test aid (lavapipe): without these the game takes other paths than on the device.
AD = "src/dxvk/dxvk_adapter.cpp"
replace(AD, "    m_deviceExtensions = DxvkNameSet::enumDeviceExtensions(m_vki, m_handle);",
        "    m_deviceExtensions = DxvkNameSet::enumDeviceExtensions(m_vki, m_handle);\n"
        "    if (!env::getEnvVar(\"HP_DXVK_ADRENO_SIM\").empty()) {\n"
        "      DxvkExt a = { VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME, DxvkExtMode::Optional };\n"
        "      DxvkExt b = { VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME, DxvkExtMode::Optional };\n"
        "      DxvkExt c = { VK_EXT_4444_FORMATS_EXTENSION_NAME, DxvkExtMode::Optional };\n"
        "      m_deviceExtensions.disableExtension(a); m_deviceExtensions.disableExtension(b); m_deviceExtensions.disableExtension(c);\n"
        "    }")
replace(AD, "    this->queryDeviceFeatures();\n    this->queryDeviceQueues();",
        "    this->queryDeviceFeatures();\n"
        "    if (!env::getEnvVar(\"HP_DXVK_ADRENO_SIM\").empty()) {\n"
        "      auto& f = m_deviceFeatures.core.features;\n"
        "      f.multiViewport = VK_FALSE; f.shaderFloat64 = VK_FALSE; f.shaderInt64 = VK_FALSE;\n"
        "      Logger::warn(\"HP_DXVK_ADRENO_SIM: no multiViewport, float64/int64, viewport index layer, depth clip enable, 4444\");\n"
        "    }\n"
        "    this->queryDeviceQueues();")

# ---- HP_DXVK_EDS=0: without VK_EXT_extended_dynamic_state (dynamic vertex strides) -----------
# A debugging switch: some Qualcomm drivers are reported to fetch vertices with wrong dynamic
# strides. It was not the cause of the Tab S8 mosaic (odd swap chain height, HouseActivity).
replace(AD, "    this->queryDeviceFeatures();\n    if (!env::getEnvVar(\"HP_DXVK_ADRENO_SIM\").empty()) {",
        "    {\n"
        "      std::string eds = env::getEnvVar(\"HP_DXVK_EDS\");\n"
                "      if (eds == \"0\") {\n"
        "        DxvkExt e = { VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, DxvkExtMode::Optional };\n"
        "        m_deviceExtensions.disableExtension(e);\n"
        "        Logger::info(\"VK_EXT_extended_dynamic_state disabled (HP_DXVK_EDS=0)\");\n"
        "      }\n"
        "    }\n"
        "    this->queryDeviceFeatures();\n    if (!env::getEnvVar(\"HP_DXVK_ADRENO_SIM\").empty()) {")

# ---- free empty memory chunks ----------------------------------------------------------------
# DXVK 1.9 never returns a 128 MB chunk to the driver once allocated, so loading peaks (staging
# buffers for texture uploads) stay resident: House Party's menu held 2.8 GB of GPU memory for
# 1.25 GB in use, and Android killed the game while it loaded the house on an 8 GB tablet.
# Empty chunks are freed now, keeping one spare per memory type.
MH = "src/dxvk/dxvk_memory.h"
replace(MH, "    void free(\n            VkDeviceSize  offset,\n            VkDeviceSize  length);\n    \n  private:\n    \n    struct FreeSlice {",
        "    void free(\n            VkDeviceSize  offset,\n            VkDeviceSize  length);\n\n"
        "    /** hp: true when nothing in the chunk is allocated */\n"
        "    bool isEmpty() const {\n"
        "      return m_freeList.size() == 1 && m_freeList[0].offset == 0 && m_freeList[0].length == m_memory.memSize;\n"
        "    }\n    \n  private:\n    \n    struct FreeSlice {")
MC = "src/dxvk/dxvk_memory.cpp"
replace(MC, "          VkDeviceSize          length) {\n    chunk->free(offset, length);\n  }",
        "          VkDeviceSize          length) {\n    chunk->free(offset, length);\n\n"
        "    if (chunk->isEmpty()) {\n"
        "      uint32_t empty = 0;\n"
        "      for (const auto& c : type->chunks)\n"
        "        empty += c->isEmpty() ? 1 : 0;\n"
        "      if (empty > 1) {\n"
        "        for (auto i = type->chunks.begin(); i != type->chunks.end(); i++) {\n"
        "          if (i->ptr() == chunk) { type->chunks.erase(i); break; }   // the destructor frees the device memory\n"
        "        }\n"
        "      }\n"
        "    }\n  }")

# ---- HP_MEMLOG: device memory allocations (sizes, memory type, heap totals) ---------------------
replace(MC, "namespace dxvk {\n", "namespace dxvk {\n\n"
        "  // hp: HP_MEMLOG=1 logs device memory allocations of 8 MB and more and every 64 MB step of a heap\n"
        "  static void hpMemLog(const char* op, uint32_t typeId, VkDeviceSize size, bool dedicated, VkDeviceSize heapTotal) {\n"
        "    static int on = -1;\n"
        "    if (on < 0) on = env::getEnvVar(\"HP_MEMLOG\").empty() ? 0 : 1;\n"
        "    static VkDeviceSize lastStep = 0;\n"
        "    VkDeviceSize step = heapTotal >> 26;\n"
        "    if (!on || (size < (8u << 20) && step == lastStep)) return;\n"
        "    lastStep = step;\n"
        "    Logger::warn(str::format(\"hp mem \", op, \" type \", typeId, dedicated ? \" dedicated \" : \" \", size >> 10, \" KB, heap now \", heapTotal >> 20, \" MB\"));\n"
        "  }\n", 1)
replace(MC, "    type->heap->stats.memoryAllocated += size;\n    m_device->adapter()->notifyHeapMemoryAlloc(type->heapId, size);\n",
        "    type->heap->stats.memoryAllocated += size;\n    m_device->adapter()->notifyHeapMemoryAlloc(type->heapId, size);\n"
        "    hpMemLog(\"alloc\", type->memTypeId, size, dedAllocInfo != nullptr, type->heap->stats.memoryAllocated);\n")
replace(MC, "    type->heap->stats.memoryAllocated -= memory.memSize;\n    m_device->adapter()->notifyHeapMemoryFree(type->heapId, memory.memSize);\n",
        "    type->heap->stats.memoryAllocated -= memory.memSize;\n    m_device->adapter()->notifyHeapMemoryFree(type->heapId, memory.memSize);\n"
        "    hpMemLog(\"free\", type->memTypeId, memory.memSize, false, type->heap->stats.memoryAllocated);\n")

# ---- smaller memory chunks ----------------------------------------------------------------------
# 128 MB chunks per memory type (and per priority) cost hundreds of MB on a phone where GPU memory
# is system memory: a D3D11 device that Unity only creates to probe the GPU held 768 MB. Chunks
# are 32 MB now (HP_DXVK_CHUNK_MB overrides); bigger allocations get their own device memory.
replace(MC, "#include \"dxvk_device.h\"\n", "#include <cstdlib>\n\n#include \"dxvk_device.h\"\n", 1)
replace(MC, "    // Default to a chunk size of 128 MiB\n    VkDeviceSize chunkSize = 128 << 20;\n",
        "    // hp: 32 MiB chunks (HP_DXVK_CHUNK_MB)\n    VkDeviceSize chunkSize = 32 << 20;\n"
        "    std::string hpChunk = env::getEnvVar(\"HP_DXVK_CHUNK_MB\");\n"
        "    if (!hpChunk.empty() && std::atoi(hpChunk.c_str()) > 0)\n"
        "      chunkSize = VkDeviceSize(std::atoi(hpChunk.c_str())) << 20;\n")
replace(MC, "  DxvkMemoryAllocator::~DxvkMemoryAllocator() {\n    \n  }",
        "  DxvkMemoryAllocator::~DxvkMemoryAllocator() {\n"
        "    if (!env::getEnvVar(\"HP_MEMLOG\").empty())\n"
        "      Logger::warn(\"hp mem allocator destroyed\");\n  }")

# Device-local resources of a quarter chunk and more get their own device memory: freed render
# targets and shadow maps would otherwise leave holes in the chunks that smaller allocations rarely
# fill. Host-visible memory (staging, dynamic buffers - short-lived, every frame) stays in chunks:
# a vkAllocateMemory per upload cost ~5 % of the main thread on Adreno (kgsl ioctls).
replace(MC, "    if (size >= type->chunkSize || dedAllocInfo) {\n      DxvkDeviceMemory devMem = this->tryAllocDeviceMemory(",
        "    if (size >= (isDeviceLocal && !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? type->chunkSize / 4 : type->chunkSize) || dedAllocInfo) {\n      DxvkDeviceMemory devMem = this->tryAllocDeviceMemory(")

# ---- GetFrameStatistics: a real SyncQPCTime ------------------------------------------------------
# DXVK native fills SyncQPCTime only on Windows. Unity derives its unscaled clock from it: with the
# caller's uninitialised stack value Time.unscaledTime froze (43080.6 s) and unscaledDeltaTime sat at
# its 1e-5 minimum, so every UI pop-in animation (settings, dialogue, game menu) stayed at ~0 scale.
# The guest's QueryPerformanceCounter clock (runtime) is used now; the refresh counts follow the
# present count (one refresh per present).
DS = "src/dxgi/dxgi_swapchain.cpp"
replace(DS, '#include "dxgi_swapchain.h"\n', '#include "dxgi_swapchain.h"\n\nextern "C" uint64_t w64_qpc(void);\n', 1)
replace(DS, "    pStats->PresentRefreshCount = 0;\n    pStats->SyncRefreshCount = 0;\n#ifdef _WIN32\n    QueryPerformanceCounter(&pStats->SyncQPCTime);\n#endif\n",
        "    pStats->PresentRefreshCount = m_presentCount;\n    pStats->SyncRefreshCount = m_presentCount;\n#ifdef _WIN32\n    QueryPerformanceCounter(&pStats->SyncQPCTime);\n#else\n"
        "    pStats->SyncQPCTime.QuadPart = int64_t(w64_qpc());\n#endif\n")

# ---- SetMaximumFrameLatency on the waitable object --------------------------------------------
# DXVK native raised the waitable semaphore only on Windows: when Unity asked for 2 queued frames
# after creating the swap chain the guest still waited for every frame to be presented before
# starting the next (CPU and GPU each ~30 % busy on the Odin 3). The runtime semaphore is raised
# now; HP_FRAME_LATENCY sets a minimum.
replace(SW, "#ifdef _WIN32\n    if (m_frameLatencyEvent) {\n      // Windows DXGI does not seem to handle the case where the new maximum\n",
        "    if (const char* hpMin = getenv(\"HP_FRAME_LATENCY\"))\n      MaxLatency = std::max<UINT>(MaxLatency, UINT(std::atoi(hpMin)));\n"
        "    Logger::warn(str::format(\"hp: SetMaximumFrameLatency \", MaxLatency, \" (was \", m_frameLatency, \")\"));\n"
        "#ifndef _WIN32\n    if (m_frameLatencyEvent && MaxLatency > m_frameLatency) {\n"
        "      for (UINT i = m_frameLatency; i < MaxLatency; i++)\n        hp_dxvk_sem_release(m_frameLatencyEvent);\n    }\n#endif\n"
        "#ifdef _WIN32\n    if (m_frameLatencyEvent) {\n      // Windows DXGI does not seem to handle the case where the new maximum\n")

# ---- Android background/resume: recreate VkSurfaceKHR when ANativeWindow changes ----------------
# On Android, leaving the app destroys the ANativeWindow and returning provides a new one. DXVK 1.9
# only recreates m_surface when vkGetPhysicalDeviceSurfaceCapabilitiesKHR returns SURFACE_LOST,
# which Adreno does not reliably return before vkCreateSwapchainKHR fails (killing Unity on resume).
PH = "src/vulkan/vulkan_presenter.h"
PC = "src/vulkan/vulkan_presenter.cpp"
replace(PH, "    bool hasSwapChain() const {\n      return m_swapchain;\n    }\n",
        "    bool hasSwapChain() const {\n      return m_swapchain;\n    }\n\n"
        "    bool surfaceStale() const;\n")
replace(PH, "    uint32_t m_imageIndex = 0;\n",
        "    uint64_t m_surfaceGen = 0;\n    uint32_t m_imageIndex = 0;\n")
replace(PC, '#include "../wsi/wsi_presenter.h"\n',
        '#include "../wsi/wsi_presenter.h"\n\n'
        'extern "C" __attribute__((weak)) uint64_t hp_wsi_surface_gen(void);\n')
replace(PC, "  PresenterInfo Presenter::info() const {\n",
        "  bool Presenter::surfaceStale() const {\n"
        "    return hp_wsi_surface_gen && m_surfaceGen != hp_wsi_surface_gen();\n"
        "  }\n\n"
        "  PresenterInfo Presenter::info() const {\n")
replace(PC, "    if (m_swapchain)\n      destroySwapchain();\n",
        "    if (m_swapchain)\n      destroySwapchain();\n\n"
        "#ifdef __ANDROID__\n"
        "    if (m_surface)\n"
        "      destroySurface();\n"
        "    {\n"
        "      VkResult sr = createSurface();\n"
        "      if (sr != VK_SUCCESS) {\n"
        "        m_info.imageCount = 0;\n"
        "        m_info.format     = { VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };\n"
        "        return sr == VK_ERROR_SURFACE_LOST_KHR ? VK_SUCCESS : sr;\n"
        "      }\n"
        "      if (hp_wsi_surface_gen)\n"
        "        m_surfaceGen = hp_wsi_surface_gen();\n"
        "    }\n"
        "#endif\n")
replace(PC, "    if ((status = m_vkd->vkCreateSwapchainKHR(m_vkd->device(),\n        &swapInfo, nullptr, &m_swapchain)) != VK_SUCCESS)\n      return status;\n",
        "    if ((status = m_vkd->vkCreateSwapchainKHR(m_vkd->device(),\n        &swapInfo, nullptr, &m_swapchain)) != VK_SUCCESS) {\n"
        "#ifdef __ANDROID__\n"
        "      if (status == VK_ERROR_SURFACE_LOST_KHR || status == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) {\n"
        "        m_info.imageCount = 0;\n"
        "        m_info.format     = { VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };\n"
        "        return VK_SUCCESS;\n"
        "      }\n"
        "#endif\n"
        "      return status;\n"
        "    }\n")
replace(SW, "    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR)\n      RecreateSwapChain(m_vsync);",
        "    if ((status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR) || !m_presenter->hasSwapChain() || m_presenter->surfaceStale())\n      RecreateSwapChain(m_vsync);")

CH = "src/d3d11/d3d11_context_imm.h"
replace(CH, '#ifndef DXVK_NATIVE\n#include "../util/sync/sync_signal.h"\n#endif', '#include "../util/sync/sync_signal.h"')
replace(CH, '#ifndef DXVK_NATIVE\n    Rc<sync::CallbackFence> m_eventSignal;\n#endif', '    Rc<sync::CallbackFence> m_eventSignal;')

# ---- HP_STUTTER: lightweight pipeline compile timing hook (no-op when HP_STUTTER unset) --------
for _pf, _is_c in (("src/dxvk/dxvk_graphics.cpp", "0"), ("src/dxvk/dxvk_compute.cpp", "1")):
    replace(_pf, "namespace dxvk {\n", 'extern "C" __attribute__((weak)) void hp_stutter_add_pipe(int is_compute, uint64_t us);\n\nnamespace dxvk {\n', 1)
    replace(_pf,
            "    // Time pipeline compilation for debugging purposes\n"
            "    dxvk::high_resolution_clock::time_point t0, t1;\n\n"
            "    if (Logger::logLevel() <= LogLevel::Debug)\n"
            "      t0 = dxvk::high_resolution_clock::now();\n",
            "    // Time pipeline compilation for debugging purposes\n"
            "    dxvk::high_resolution_clock::time_point t0 = dxvk::high_resolution_clock::now(), t1;\n", 1)
    replace(_pf,
            "    if (Logger::logLevel() <= LogLevel::Debug) {\n"
            "      t1 = dxvk::high_resolution_clock::now();\n",
            "    t1 = dxvk::high_resolution_clock::now();\n"
            "    if (hp_stutter_add_pipe) {\n"
            "      auto us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();\n"
            f"      hp_stutter_add_pipe({_is_c}, uint64_t(us > 0 ? us : 0));\n"
            "    }\n"
            "    if (Logger::logLevel() <= LogLevel::Debug) {\n", 1)

# ---- Persistent Vulkan pipeline cache (VkPipelineCache -> vk_pipeline.cache) --------------------
# DXVK 1.9 creates an empty VkPipelineCache every launch and never persists Adreno's compiled
# binary shaders to disk, so every launch recompiles all SPIR-V pipelines from scratch.
PCH = "src/dxvk/dxvk_pipecache.h"
PCC = "src/dxvk/dxvk_pipecache.cpp"
replace(PCH,
        "#include <fstream>\n",
        "#include <fstream>\n#include <mutex>\n")
replace(PCH,
        "    VkPipelineCache handle() const {\n      return m_handle;\n    }\n",
        "    VkPipelineCache handle() const {\n      return m_handle;\n    }\n\n"
        "    void noteCompiled();\n"
        "    void saveToDisk();\n")
replace(PCH,
        "    Rc<vk::DeviceFn>        m_vkd;\n    VkPipelineCache         m_handle;\n",
        "    Rc<vk::DeviceFn>        m_vkd;\n    VkPipelineCache         m_handle;\n"
        "    std::string             m_path;\n"
        "    std::mutex              m_saveMu;\n"
        "    std::atomic<uint32_t>   m_dirty{0};\n"
        "    std::atomic<bool>       m_anyCompiled{false};\n"
        "    std::atomic<int64_t>    m_lastSaveMs{0};\n"
        "    std::atomic<bool>       m_saving{false};\n")
replace(PCC,
        '#include "dxvk_pipecache.h"\n\nnamespace dxvk {',
        '#include "dxvk_pipecache.h"\n'
        '#include <cstdio>\n#include <cstdlib>\n#include <mutex>\n#include <thread>\n#include <vector>\n\n'
        'namespace dxvk {\n'
        '  static std::mutex g_hpPipeCacheMu;\n'
        '  static DxvkPipelineCache* g_hpPipeCache = nullptr;\n'
        '}\n'
        'extern "C" void hp_dxvk_save_pipeline_cache(void) {\n'
        '  std::lock_guard<std::mutex> l(dxvk::g_hpPipeCacheMu);\n'
        '  if (dxvk::g_hpPipeCache) dxvk::g_hpPipeCache->saveToDisk();\n'
        '}\n\n'
        'namespace dxvk {')
replace(PCC,
        "    info.initialDataSize  = 0;\n    info.pInitialData     = nullptr;\n    \n"
        "    if (m_vkd->vkCreatePipelineCache(m_vkd->device(),\n        &info, nullptr, &m_handle) != VK_SUCCESS)\n"
        "      throw DxvkError(\"DxvkPipelineCache: Failed to create cache\");\n  }",
        "    std::vector<char> blob;\n"
        "    std::string dir = env::getEnvVar(\"DXVK_STATE_CACHE_PATH\");\n"
        "    if (!dir.empty()) {\n"
        "      m_path = dir + (*dir.rbegin() == '/' ? \"\" : \"/\") + (std::getenv(\"IR3_SHADER_DEBUG\") ? \"vk_pipeline_nep.cache\" : \"vk_pipeline.cache\");\n"   # (Turnip does not see that a file was made with other compiler settings)
        "      std::ifstream in(m_path, std::ios::binary | std::ios::ate);\n"
        "      if (in) {\n"
        "        auto sz = in.tellg();\n"
        "        if (sz > 0 && sz <= (64 << 20)) {\n"
        "          blob.resize(size_t(sz));\n"
        "          in.seekg(0);\n"
        "          if (!in.read(blob.data(), sz)) blob.clear();\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "    info.initialDataSize  = blob.size();\n"
        "    info.pInitialData     = blob.empty() ? nullptr : blob.data();\n"
        "    if (m_vkd->vkCreatePipelineCache(m_vkd->device(),\n        &info, nullptr, &m_handle) != VK_SUCCESS) {\n"
        "      info.initialDataSize = 0; info.pInitialData = nullptr;\n"
        "      if (m_vkd->vkCreatePipelineCache(m_vkd->device(),\n          &info, nullptr, &m_handle) != VK_SUCCESS)\n"
        "        throw DxvkError(\"DxvkPipelineCache: Failed to create cache\");\n"
        "    } else if (!blob.empty()) {\n"
        "      Logger::warn(str::format(\"hp: loaded VkPipelineCache (\", blob.size() >> 10, \" KB)\"));\n"
        "    }\n"
        "    std::lock_guard<std::mutex> l(g_hpPipeCacheMu);\n"
        "    g_hpPipeCache = this;\n"
        "  }\n\n"
        "  void DxvkPipelineCache::noteCompiled() {\n"
        "    if (m_path.empty()) return;\n"
        "    m_anyCompiled.store(true, std::memory_order_relaxed);\n"
        "    uint32_t d = m_dirty.fetch_add(1, std::memory_order_relaxed) + 1;\n"
        "    if (d < 32) return;\n"
        "    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(\n"
        "      dxvk::high_resolution_clock::now().time_since_epoch()).count();\n"
        "    int64_t prev = m_lastSaveMs.load(std::memory_order_relaxed);\n"
        "    if (nowMs - prev < 15000) return;\n"
        "    if (!m_lastSaveMs.compare_exchange_strong(prev, nowMs)) return;\n"
        "    m_dirty.store(0, std::memory_order_relaxed);\n"
        "    if (m_saving.exchange(true)) return;\n"
        "    Rc<DxvkPipelineCache> self(this);\n"
        "    std::thread([self] () {\n"
        "      self->saveToDisk();\n"
        "      self->m_saving.store(false);\n"
        "    }).detach();\n"
        "  }\n\n"
        "  void DxvkPipelineCache::saveToDisk() {\n"
        "    if (m_path.empty() || !m_handle || !m_anyCompiled.load(std::memory_order_relaxed)) return;\n"
        "    std::lock_guard<std::mutex> sl(m_saveMu);\n"
        "    size_t sz = 0;\n"
        "    if (m_vkd->vkGetPipelineCacheData(m_vkd->device(), m_handle, &sz, nullptr) != VK_SUCCESS || sz == 0)\n"
        "      return;\n"
        "    std::vector<char> buf(sz);\n"
        "    if (m_vkd->vkGetPipelineCacheData(m_vkd->device(), m_handle, &sz, buf.data()) != VK_SUCCESS || sz == 0)\n"
        "      return;\n"
        "    std::string tmp = m_path + \".tmp\";\n"
        "    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);\n"
        "    if (out && out.write(buf.data(), std::streamsize(sz))) {\n"
        "      out.close();\n"
        "      std::rename(tmp.c_str(), m_path.c_str());\n"
        "      Logger::warn(str::format(\"hp: saved VkPipelineCache (\", sz >> 10, \" KB)\"));\n"
        "    }\n"
        "  }")
replace(PCC,
        "  DxvkPipelineCache::~DxvkPipelineCache() {\n"
        "    m_vkd->vkDestroyPipelineCache(\n      m_vkd->device(), m_handle, nullptr);\n  }",
        "  DxvkPipelineCache::~DxvkPipelineCache() {\n"
        "    { std::lock_guard<std::mutex> l(g_hpPipeCacheMu);\n"
        "      if (g_hpPipeCache == this) g_hpPipeCache = nullptr; }\n"
        "    saveToDisk();\n"
        "    m_vkd->vkDestroyPipelineCache(\n      m_vkd->device(), m_handle, nullptr);\n  }")

# ---- Lock-free pipeline compile + Async graphics pipeline compilation (dxvk-async) --------------
# 1) Never hold sync::Spinlock m_mutex across vkCreateGraphicsPipelines / vkCreateComputePipelines
#    (previously a background state-cache compile stalled the render thread on a 100%-CPU spinlock).
# 2) Compile new graphics pipelines asynchronously on low-priority worker threads (default on
#    Android; DXVK_ASYNC=0 disables) so camera turns / new NPCs don't hitch for 30-150 ms.
GH = "src/dxvk/dxvk_graphics.h"
GC = "src/dxvk/dxvk_graphics.cpp"
CC = "src/dxvk/dxvk_compute.cpp"
PMH = "src/dxvk/dxvk_pipemanager.h"
PMC = "src/dxvk/dxvk_pipemanager.cpp"
SCC = "src/dxvk/dxvk_state_cache.cpp"

replace(GH,
        "    VkPipeline pipeline() const {\n      return m_pipeline;\n    }\n",
        "    VkPipeline pipeline() const {\n      return m_pipeline;\n    }\n\n"
        "    void setPipeline(VkPipeline pipe) {\n      m_pipeline = pipe;\n    }\n")
replace(GH,
        "    void compilePipeline(\n      const DxvkGraphicsPipelineStateInfo&    state,\n      const DxvkRenderPass*                   renderPass);\n",
        "    void compilePipeline(\n      const DxvkGraphicsPipelineStateInfo&    state,\n      const DxvkRenderPass*                   renderPass);\n\n"
        "    void compilePipelineAsync(\n      const DxvkGraphicsPipelineStateInfo&    state,\n      const DxvkRenderPass*                   renderPass);\n")

replace(PMH,
        "#include <mutex>\n#include <unordered_map>\n",
        "#include <atomic>\n#include <condition_variable>\n#include <mutex>\n#include <queue>\n#include <unordered_map>\n#include <vector>\n")
replace(PMH,
        "    void stopWorkerThreads() const;\n",
        "    void stopWorkerThreads();\n\n"
        "    bool asyncEnabled() const { return m_asyncEnabled; }\n\n"
        "    void queueAsyncCompile(\n"
        "            DxvkGraphicsPipeline*           pipe,\n"
        "      const DxvkGraphicsPipelineStateInfo&  state,\n"
        "      const DxvkRenderPass*                 renderPass);\n")
replace(PMH,
        "    std::unordered_map<\n"
        "      DxvkGraphicsPipelineShaders,\n"
        "      DxvkGraphicsPipeline,\n"
        "      DxvkHash, DxvkEq> m_graphicsPipelines;\n",
        "    std::unordered_map<\n"
        "      DxvkGraphicsPipelineShaders,\n"
        "      DxvkGraphicsPipeline,\n"
        "      DxvkHash, DxvkEq> m_graphicsPipelines;\n\n"
        "    struct AsyncJob {\n"
        "      DxvkGraphicsPipeline*         pipe;\n"
        "      DxvkGraphicsPipelineStateInfo state;\n"
        "      const DxvkRenderPass*         renderPass;\n"
        "    };\n"
        "    bool                            m_asyncEnabled = false;\n"
        "    std::atomic<bool>               m_asyncStop{false};\n"
        "    dxvk::mutex                     m_asyncMu;\n"
        "    dxvk::condition_variable        m_asyncCv;\n"
        "    std::queue<AsyncJob>            m_asyncQueue;\n"
        "    std::vector<dxvk::thread>       m_asyncThreads;\n"
        "    void asyncWorkerFunc();\n")

replace(PMC,
        '#include "dxvk_state_cache.h"\n',
        '#include "dxvk_state_cache.h"\n#include <sys/resource.h>\n')
replace(PMC,
        "    if (useStateCache != \"0\" && device->config().enableStateCache)\n      m_stateCache = new DxvkStateCache(device, this, passManager);\n  }",
        "    if (useStateCache != \"0\" && device->config().enableStateCache)\n      m_stateCache = new DxvkStateCache(device, this, passManager);\n\n"
        "    std::string asyncEnv = env::getEnvVar(\"DXVK_ASYNC\");\n"
        "#ifdef __ANDROID__\n"
        "    m_asyncEnabled = asyncEnv.empty() || asyncEnv != \"0\";\n"
        "#else\n"
        "    m_asyncEnabled = !asyncEnv.empty() && asyncEnv != \"0\";\n"
        "#endif\n"
        "    if (m_asyncEnabled) {\n"
        "      uint32_t n = 2;\n"
        "      Logger::warn(str::format(\"hp: DXVK async pipeline compiler enabled (\", n, \" threads)\"));\n"
        "      for (uint32_t i = 0; i < n; i++)\n"
        "        m_asyncThreads.emplace_back([this] () { asyncWorkerFunc(); });\n"
        "    }\n  }")
replace(PMC,
        "  DxvkPipelineManager::~DxvkPipelineManager() {\n    \n  }",
        "  DxvkPipelineManager::~DxvkPipelineManager() {\n    stopWorkerThreads();\n  }\n\n"
        "  void DxvkPipelineManager::queueAsyncCompile(\n"
        "          DxvkGraphicsPipeline*           pipe,\n"
        "    const DxvkGraphicsPipelineStateInfo&  state,\n"
        "    const DxvkRenderPass*                 renderPass) {\n"
        "    { std::lock_guard<dxvk::mutex> lock(m_asyncMu);\n"
        "      if (m_asyncStop.load()) return;\n"
        "      m_asyncQueue.push({ pipe, state, renderPass });\n"
        "    }\n"
        "    m_asyncCv.notify_one();\n"
        "  }\n\n"
        "  void DxvkPipelineManager::asyncWorkerFunc() {\n"
        "    env::setThreadName(\"dxvk-async\");\n"
        "    setpriority(PRIO_PROCESS, 0, 10);\n"
        "    for (;;) {\n"
        "      AsyncJob job;\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_asyncMu);\n"
        "        m_asyncCv.wait(lock, [this] () { return !m_asyncQueue.empty() || m_asyncStop.load(); });\n"
        "        if (m_asyncQueue.empty()) break;\n"
        "        job = std::move(m_asyncQueue.front());\n"
        "        m_asyncQueue.pop();\n"
        "      }\n"
        "      job.pipe->compilePipelineAsync(job.state, job.renderPass);\n"
        "    }\n"
        "  }")
replace(PMC,
        "  void DxvkPipelineManager::stopWorkerThreads() const {\n"
        "    if (m_stateCache != nullptr)\n"
        "      m_stateCache->stopWorkerThreads();\n  }",
        "  void DxvkPipelineManager::stopWorkerThreads() {\n"
        "    if (m_stateCache != nullptr)\n"
        "      m_stateCache->stopWorkerThreads();\n"
        "    { std::lock_guard<dxvk::mutex> lock(m_asyncMu);\n"
        "      m_asyncStop.store(true);\n"
        "    }\n"
        "    m_asyncCv.notify_all();\n"
        "    for (auto& t : m_asyncThreads)\n"
        "      if (t.joinable()) t.join();\n"
        "    m_asyncThreads.clear();\n  }")

replace(GC,
        "  DxvkGraphicsPipeline::~DxvkGraphicsPipeline() {\n"
        "    for (const auto& instance : m_pipelines)\n"
        "      this->destroyPipeline(instance.pipeline());\n  }",
        "  DxvkGraphicsPipeline::~DxvkGraphicsPipeline() {\n"
        "    for (const auto& instance : m_pipelines)\n"
        "      if (instance.pipeline())\n"
        "        this->destroyPipeline(instance.pipeline());\n  }")
replace(GC,
        "  VkPipeline DxvkGraphicsPipeline::getPipelineHandle(\n"
        "    const DxvkGraphicsPipelineStateInfo& state,\n"
        "    const DxvkRenderPass*                renderPass) {\n"
        "    DxvkGraphicsPipelineInstance* instance = nullptr;\n\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "    \n"
        "      instance = this->findInstance(state, renderPass);\n"
        "      \n"
        "      if (instance)\n"
        "        return instance->pipeline();\n"
        "      \n"
        "      instance = this->createInstance(state, renderPass);\n"
        "    }\n"
        "    \n"
        "    if (!instance)\n"
        "      return VK_NULL_HANDLE;\n\n"
        "    this->writePipelineStateToCache(state, renderPass->format());\n"
        "    return instance->pipeline();\n"
        "  }\n\n\n"
        "  void DxvkGraphicsPipeline::compilePipeline(\n"
        "    const DxvkGraphicsPipelineStateInfo& state,\n"
        "    const DxvkRenderPass*                renderPass) {\n"
        "    std::lock_guard<sync::Spinlock> lock(m_mutex);\n\n"
        "    if (!this->findInstance(state, renderPass))\n"
        "      this->createInstance(state, renderPass);\n"
        "  }",
        "  VkPipeline DxvkGraphicsPipeline::getPipelineHandle(\n"
        "    const DxvkGraphicsPipelineStateInfo& state,\n"
        "    const DxvkRenderPass*                renderPass) {\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      DxvkGraphicsPipelineInstance* instance = this->findInstance(state, renderPass);\n"
        "      if (instance)\n"
        "        return instance->pipeline();\n"
        "      if (m_pipeMgr->asyncEnabled()\n"
        "       && !m_flags.test(DxvkGraphicsPipelineFlag::HasTransformFeedback)\n"
        "       && this->validatePipelineState(state)) {\n"
        "        m_pipelines.emplace_back(state, renderPass, VK_NULL_HANDLE);\n"
        "        m_pipeMgr->queueAsyncCompile(this, state, renderPass);\n"
        "        return VK_NULL_HANDLE;\n"
        "      }\n"
        "    }\n"
        "    if (!this->validatePipelineState(state))\n"
        "      return VK_NULL_HANDLE;\n"
        "    VkPipeline handle = this->createPipeline(state, renderPass);\n"
        "    if (!handle)\n"
        "      return VK_NULL_HANDLE;\n"
        "    bool inserted = false;\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      DxvkGraphicsPipelineInstance* instance = this->findInstance(state, renderPass);\n"
        "      if (instance) {\n"
        "        if (!instance->pipeline()) { instance->setPipeline(handle); inserted = true; }\n"
        "        else { this->destroyPipeline(handle); handle = instance->pipeline(); }\n"
        "      } else {\n"
        "        m_pipelines.emplace_back(state, renderPass, handle);\n"
        "        inserted = true;\n"
        "      }\n"
        "    }\n"
        "    if (inserted) {\n"
        "      m_pipeMgr->m_numGraphicsPipelines += 1;\n"
        "      this->writePipelineStateToCache(state, renderPass->format());\n"
        "      m_pipeMgr->m_cache->noteCompiled();\n"
        "    }\n"
        "    return handle;\n"
        "  }\n\n\n"
        "  void DxvkGraphicsPipeline::compilePipeline(\n"
        "    const DxvkGraphicsPipelineStateInfo& state,\n"
        "    const DxvkRenderPass*                renderPass) {\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      DxvkGraphicsPipelineInstance* instance = this->findInstance(state, renderPass);\n"
        "      if (instance && instance->pipeline())\n"
        "        return;\n"
        "    }\n"
        "    if (!this->validatePipelineState(state))\n"
        "      return;\n"
        "    VkPipeline handle = this->createPipeline(state, renderPass);\n"
        "    if (!handle)\n"
        "      return;\n"
        "    bool inserted = false;\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      DxvkGraphicsPipelineInstance* instance = this->findInstance(state, renderPass);\n"
        "      if (instance) {\n"
        "        if (!instance->pipeline()) { instance->setPipeline(handle); inserted = true; }\n"
        "        else { this->destroyPipeline(handle); }\n"
        "      } else {\n"
        "        m_pipelines.emplace_back(state, renderPass, handle);\n"
        "        inserted = true;\n"
        "      }\n"
        "    }\n"
        "    if (inserted) {\n"
        "      m_pipeMgr->m_numGraphicsPipelines += 1;\n"
        "      m_pipeMgr->m_cache->noteCompiled();\n"
        "    }\n"
        "  }\n\n\n"
        "  void DxvkGraphicsPipeline::compilePipelineAsync(\n"
        "    const DxvkGraphicsPipelineStateInfo& state,\n"
        "    const DxvkRenderPass*                renderPass) {\n"
        "    this->compilePipeline(state, renderPass);\n"
        "    this->writePipelineStateToCache(state, renderPass->format());\n"
        "  }")

# Also release spinlock during compute pipeline creation & mark cache dirty
replace(CC,
        "  VkPipeline DxvkComputePipeline::getPipelineHandle(\n"
        "    const DxvkComputePipelineStateInfo& state) {\n"
        "    DxvkComputePipelineInstance* instance = nullptr;\n\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n\n"
        "      instance = this->findInstance(state);\n\n"
        "      if (instance)\n"
        "        return instance->pipeline();\n"
        "    \n"
        "      // If no pipeline instance exists with the given state\n"
        "      // vector, create a new one and add it to the list.\n"
        "      instance = this->createInstance(state);\n"
        "    }\n"
        "    \n"
        "    if (!instance)\n"
        "      return VK_NULL_HANDLE;\n\n"
        "    this->writePipelineStateToCache(state);\n"
        "    return instance->pipeline();\n"
        "  }\n\n\n"
        "  void DxvkComputePipeline::compilePipeline(\n"
        "    const DxvkComputePipelineStateInfo& state) {\n"
        "    std::lock_guard<sync::Spinlock> lock(m_mutex);\n\n"
        "    if (!this->findInstance(state))\n"
        "      this->createInstance(state);\n"
        "  }",
        "  VkPipeline DxvkComputePipeline::getPipelineHandle(\n"
        "    const DxvkComputePipelineStateInfo& state) {\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      DxvkComputePipelineInstance* instance = this->findInstance(state);\n"
        "      if (instance)\n"
        "        return instance->pipeline();\n"
        "    }\n"
        "    VkPipeline handle = this->createPipeline(state);\n"
        "    if (!handle)\n"
        "      return VK_NULL_HANDLE;\n"
        "    bool inserted = false;\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      DxvkComputePipelineInstance* instance = this->findInstance(state);\n"
        "      if (instance) { this->destroyPipeline(handle); handle = instance->pipeline(); }\n"
        "      else { m_pipelines.emplace_back(state, handle); inserted = true; }\n"
        "    }\n"
        "    if (inserted) {\n"
        "      m_pipeMgr->m_numComputePipelines += 1;\n"
        "      this->writePipelineStateToCache(state);\n"
        "      m_pipeMgr->m_cache->noteCompiled();\n"
        "    }\n"
        "    return handle;\n"
        "  }\n\n\n"
        "  void DxvkComputePipeline::compilePipeline(\n"
        "    const DxvkComputePipelineStateInfo& state) {\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      if (this->findInstance(state)) return;\n"
        "    }\n"
        "    VkPipeline handle = this->createPipeline(state);\n"
        "    if (!handle) return;\n"
        "    bool inserted = false;\n"
        "    { std::lock_guard<sync::Spinlock> lock(m_mutex);\n"
        "      if (this->findInstance(state)) this->destroyPipeline(handle);\n"
        "      else { m_pipelines.emplace_back(state, handle); inserted = true; }\n"
        "    }\n"
        "    if (inserted) {\n"
        "      m_pipeMgr->m_numComputePipelines += 1;\n"
        "      m_pipeMgr->m_cache->noteCompiled();\n"
        "    }\n"
        "  }")

# runtime/src/hitch.c: a second with a fifth of its pictures missing; the next picture's graphics work is measured (gpuprof below)
replace("src/dxvk/dxvk_context.cpp", '#include "dxvk_device.h"\n#include "dxvk_context.h"\n',
        '#include "dxvk_device.h"\n#include "dxvk_context.h"\n\nextern "C" __attribute__((weak)) int hitch_drop(void);\n\n')

# ---- Compute programs ahead of their first use ----
# A dispatch cannot be left out while its program is compiled (its counts and buffers would be missing), so the first use waited: the
# particle programs of the aliens' powers are 240 KB each, 13 of them stopped the picture for 2 s in 0.3.4's log, one for half a
# second. Unreal makes the shader on a thread of its own before it is used: from then on four threads compile, with everything bound,
# which is how nearly every dispatch comes. A dispatch that comes earlier waits for the rest only, never for a second compile.
CH = "src/dxvk/dxvk_compute.h"
replace(CH, "    sync::Spinlock                           m_mutex;\n",
        "    sync::Spinlock                           m_mutex;\n"
        "    dxvk::mutex                              m_busyMu;\n"
        "    dxvk::condition_variable                 m_busyCv;\n"
        "    std::vector<DxvkComputePipelineStateInfo> m_busy;     // being compiled by another thread; under m_busyMu\n")
replace(CH, "    VkPipeline createPipeline(\n",
        "    VkPipeline createOnce(\n"
        "      const DxvkComputePipelineStateInfo& state,\n"
        "            bool                          used);\n\n"
        "    VkPipeline createPipeline(\n")
replace(CH, "    void compilePipeline(\n",
        "    void compileAhead();\n\n"
        "    void compilePipeline(\n")
t_ = (args.output / CC).read_text()
a_ = t_.index("    VkPipeline handle = this->createPipeline(state);\n    if (!handle)\n      return VK_NULL_HANDLE;\n")
b_ = t_.index("  DxvkComputePipelineInstance* DxvkComputePipeline::createInstance(")
t_ = t_[:a_] + """    return this->createOnce(state, true);
  }


  void DxvkComputePipeline::compilePipeline(
    const DxvkComputePipelineStateInfo& state) {
    this->createOnce(state, false);
  }


  void DxvkComputePipeline::compileAhead() {
    DxvkComputePipelineStateInfo state;
    state.bsBindingMask.setFirst(m_layout->bindingCount());
    this->createOnce(state, false);
  }


  VkPipeline DxvkComputePipeline::createOnce(
    const DxvkComputePipelineStateInfo& state,
          bool                          used) {
    { std::unique_lock<dxvk::mutex> lock(m_busyMu);
      auto t0 = dxvk::high_resolution_clock::now();
      bool waited = false;
      auto busy = [this, &state] () {
        for (const auto& s : m_busy)
          if (s == state) return true;
        return false;
      };
      while (busy()) { waited = true; m_busyCv.wait(lock); }
      if (waited && used && hp_stutter_add_pipe)
        hp_stutter_add_pipe(1, uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dxvk::high_resolution_clock::now() - t0).count()));
      { std::lock_guard<sync::Spinlock> l(m_mutex);
        DxvkComputePipelineInstance* instance = this->findInstance(state);
        if (instance) return instance->pipeline();
      }
      m_busy.push_back(state);
    }
    VkPipeline handle = this->createPipeline(state);
    if (handle) {
      { std::lock_guard<sync::Spinlock> l(m_mutex);
        m_pipelines.emplace_back(state, handle);
      }
      m_pipeMgr->m_numComputePipelines += 1;
      m_pipeMgr->m_cache->noteCompiled();
      if (used) this->writePipelineStateToCache(state);
    }
    { std::lock_guard<dxvk::mutex> lock(m_busyMu);
      for (auto i = m_busy.begin(); i != m_busy.end(); ++i)
        if (*i == state) { m_busy.erase(i); break; }
    }
    m_busyCv.notify_all();
    return handle;
  }
  
  
""" + t_[b_:]
(args.output / CC).write_text(t_)
replace(PMH, "    void asyncWorkerFunc();\n",
        "    void asyncWorkerFunc();\n"
        "    dxvk::condition_variable        m_aheadCv;\n"
        "    std::queue<Rc<DxvkShader>>      m_aheadQueue;         // under m_asyncMu\n"
        "    void aheadWorkerFunc();\n")
replace(PMC, "        m_asyncThreads.emplace_back([this] () { asyncWorkerFunc(); });\n",
        "        m_asyncThreads.emplace_back([this] () { asyncWorkerFunc(); });\n"
        "      for (uint32_t i = 0; i < 4; i++)\n"
        "        m_asyncThreads.emplace_back([this] () { aheadWorkerFunc(); });\n")
replace(PMC, "  void DxvkPipelineManager::asyncWorkerFunc() {\n",
        "  void DxvkPipelineManager::aheadWorkerFunc() {\n"
        "    env::setThreadName(\"dxvk-ahead\");\n"
        "    setpriority(PRIO_PROCESS, 0, 4);\n"
        "    for (;;) {\n"
        "      DxvkComputePipelineShaders shaders;\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_asyncMu);\n"
        "        m_aheadCv.wait(lock, [this] () { return !m_aheadQueue.empty() || m_asyncStop.load(); });\n"
        "        if (m_asyncStop.load()) break;\n"
        "        shaders.cs = std::move(m_aheadQueue.front());\n"
        "        m_aheadQueue.pop();\n"
        "      }\n"
        "      this->createComputePipeline(shaders)->compileAhead();\n"
        "    }\n"
        "  }\n\n"
        "  void DxvkPipelineManager::asyncWorkerFunc() {\n")
replace(PMC, "    m_asyncCv.notify_all();\n    for (auto& t : m_asyncThreads)\n",
        "    m_asyncCv.notify_all();\n    m_aheadCv.notify_all();\n    for (auto& t : m_asyncThreads)\n")
replace(PMC, "      m_stateCache->registerShader(shader);\n  }",
        "      m_stateCache->registerShader(shader);\n"
        "    if (m_asyncEnabled && shader->stage() == VK_SHADER_STAGE_COMPUTE_BIT) {\n"
        "      { std::lock_guard<dxvk::mutex> lock(m_asyncMu);\n"
        "        if (m_asyncStop.load()) return;\n"
        "        m_aheadQueue.push(shader);\n"
        "      }\n"
        "      m_aheadCv.notify_one();\n"
        "    }\n  }")

# Lower state-cache compiler thread count (2 on Android) & priority (nice +10) so pre-warming
# does not starve Unity's main thread or job workers.
replace(SCC,
        '#include "dxvk_state_cache.h"\n',
        '#include "dxvk_state_cache.h"\n#include <sys/resource.h>\n')
replace(SCC,
        "    if (numWorkers <  1) numWorkers =  1;\n    if (numWorkers > 32) numWorkers = 32;\n",
        "    if (numWorkers <  1) numWorkers =  1;\n"
        "#ifdef __ANDROID__\n"
        "    if (numWorkers >  2) numWorkers =  2;\n"
        "#else\n"
        "    if (numWorkers > 32) numWorkers = 32;\n"
        "#endif\n")
replace(SCC,
        '    env::setThreadName("dxvk-shader");\n',
        '    env::setThreadName("dxvk-shader");\n    setpriority(PRIO_PROCESS, 0, 10);\n')

# ---- Android/Adreno: fence-backed DxvkGpuEvent (avoid broken host vkGetEventStatus) -------------
# Qualcomm Adreno Vulkan drivers fail to observe GPU vkCmdSetEvent via host vkGetEventStatus
# (returns VK_EVENT_RESET forever), causing UE5's D3D11_QUERY_EVENT sync loop to stall ~1.2 s/frame.
# Track the event with DxvkAccess::Write on the command list so isInUse(Write) clears as soon as
# the command list's VkFence completes on the GPU.
replace("src/dxvk/dxvk_context.cpp",
        "    m_cmd->trackResource<DxvkAccess::None>(event);\n",
        "#ifdef __ANDROID__\n"
        "    m_cmd->trackResource<DxvkAccess::Write>(event);\n"
        "#else\n"
        "    m_cmd->trackResource<DxvkAccess::None>(event);\n"
        "#endif\n")
replace("src/dxvk/dxvk_gpu_event.cpp",
        "    VkResult status = m_vkd->vkGetEventStatus(\n"
        "      m_vkd->device(), m_handle.event);\n",
        "#ifdef __ANDROID__\n"
        "    return this->isInUse(DxvkAccess::Write)\n"
        "      ? DxvkGpuEventStatus::Pending\n"
        "      : DxvkGpuEventStatus::Signaled;\n"
        "#endif\n"
        "    VkResult status = m_vkd->vkGetEventStatus(\n"
        "      m_vkd->device(), m_handle.event);\n")

# ---- Android SurfaceFlinger: force opaque alpha = 1.0 on swapchain present ---------------------
# UE5's PostProcessTonemap writes alpha=0 into DXGI_FORMAT_R10G10B10A2_UNORM backbuffers while
# 2D UMG UI writes alpha=1. Android SurfaceFlinger / screencap composites SurfaceView RGBA_8888
# alpha over the black window background, making the entire 3D scene invisible unless present
# forces o_color.a = 1.0f.
for _pf in (
    "src/dxvk/shaders/dxvk_present_frag.frag",
    "src/dxvk/shaders/dxvk_present_frag_blit.frag",
    "src/dxvk/shaders/dxvk_present_frag_ms.frag",
    "src/dxvk/shaders/dxvk_present_frag_ms_amd.frag",
):
    replace(_pf,
            "      o_color.a);\n"
            "  }\n"
            "}",
            "      1.0f);\n"
            "  }\n"
            "  o_color.a = 1.0f;\n"
            "}")

# ---- Qualcomm Adreno proprietary driver: guard mega compute uber-shaders -----------------------
# Adreno 830 proprietary compiler (E031.47.18.49 / driver 0800.72) hangs the GPU watchdog
# (Adreno-GSL log_gpu_snapshot -> VK_ERROR_DEVICE_LOST) on >200 KB single-workgroup compute
# uber-shaders with dozens of nested loops and OpControlBarriers (e.g. RE Engine 310 KB
# GPU cloth/chain solver). Record uncompressed SPIR-V size once at shader creation and skip
# dispatching mega compute shaders on Qualcomm proprietary drivers (HP_ADRENO_SAFE_CS=0 opts out).
replace("src/dxvk/dxvk_shader.h",
        "    std::string debugName() const {\n      return m_key.toString();\n    }\n",
        "    std::string debugName() const {\n      return m_key.toString();\n    }\n\n"
        "    size_t spirvBytes() const {\n      return m_spirvBytes;\n    }\n")
replace("src/dxvk/dxvk_shader.h",
        "    VkShaderStageFlagBits m_stage;\n    SpirvCompressedBuffer m_code;\n",
        "    VkShaderStageFlagBits m_stage;\n    SpirvCompressedBuffer m_code;\n    size_t                m_spirvBytes = 0;\n")
replace("src/dxvk/dxvk_shader.cpp",
        "  : m_stage(stage), m_code(code), m_interface(iface),\n    m_options(options), m_constData(std::move(constData)) {",
        "  : m_stage(stage), m_code(code), m_spirvBytes(code.size()), m_interface(iface),\n    m_options(options), m_constData(std::move(constData)) {")
replace("src/dxvk/dxvk_context.cpp",
        '#include "dxvk_context.h"\n',
        '#include "dxvk_context.h"\n#include <algorithm>\n#include <atomic>\n#include <cstdio>\n#include <cstdlib>\n#include <cstring>\n#include <mutex>\n#include <unordered_set>\n')
# GALVAN: a skipped shader leaves its picture as it was (old frames, black blocks), so they run here. In case a driver
# does hang on one: a mark is put on the disk before the first one and taken away 10 s later (hpFrameStats); a start that
# finds the mark skips them that one time. HP_ADRENO_SAFE_CS=1 always skips, 0 never does and leaves no mark.
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::dispatch(\n          uint32_t x,\n          uint32_t y,\n          uint32_t z) {\n",
        "  std::string hpBigCsMark() { const char* e = getenv(\"DXVK_LOG_PATH\"); return std::string(e && *e ? e : \".\") + \"/big_shader.trying\"; }\n"
        "  std::atomic<int> g_hpBigCs = { 0 };    // 0: none yet, 1: running with the mark, 2: fine, 3: skipped\n\n"
        "  static bool hpAdrenoSkipMegaCs(const Rc<DxvkDevice>& dev, const Rc<DxvkShader>& cs) {\n"
        "    if (cs == nullptr) return false;\n"
        "    if (const char* sk = getenv(\"HP_SKIP_SHADERS\")) {\n"
        "      if (*sk && cs->debugName().find(sk) != std::string::npos) return true;\n"
        "    }\n"
        "    if (cs->spirvBytes() < 200000u) return false;\n"
        "    const auto& drv = dev->adapter()->devicePropertiesExt().khrDeviceDriverProperties;\n"
        "    if (drv.driverID != VK_DRIVER_ID_QUALCOMM_PROPRIETARY_KHR) return false;\n"
        "    static std::mutex mu;\n"
        "    static std::unordered_set<size_t> logged;\n"
        "    std::lock_guard<std::mutex> lk(mu);\n"
        "    if (!g_hpBigCs) {\n"
        "      const char* e = getenv(\"HP_ADRENO_SAFE_CS\");\n"
        "      if (e && *e) g_hpBigCs = atoi(e) ? 3 : 2;\n"
        "      else if (FILE* f = fopen(hpBigCsMark().c_str(), \"r\")) { fclose(f); remove(hpBigCsMark().c_str()); g_hpBigCs = 3; }\n"
        "      else { if (FILE* n = fopen(hpBigCsMark().c_str(), \"w\")) fclose(n); g_hpBigCs = 1; }\n"
        "    }\n"
        "    bool skip = g_hpBigCs == 3;\n"
        "    if (logged.insert(cs->getHash()).second)\n"
        "      Logger::warn(str::format(\"hp: big compute shader \", cs->debugName(), \" (\", cs->spirvBytes(), \" B) \", skip ? \"skipped\" : \"runs\"));\n"
        "    return skip;\n"
        "  }\n\n"
        "  void DxvkContext::dispatch(\n          uint32_t x,\n          uint32_t y,\n          uint32_t z) {\n"
        "    if (hpAdrenoSkipMegaCs(m_device, m_state.cp.shaders.cs)) return;\n")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::dispatchIndirect(\n          VkDeviceSize      offset) {\n",
        "  void DxvkContext::dispatchIndirect(\n          VkDeviceSize      offset) {\n"
        "    if (hpAdrenoSkipMegaCs(m_device, m_state.cp.shaders.cs)) return;\n")

# ---- Qualcomm Adreno VK_EXT_memory_budget quirk & UMA Android VRAM cap ---------
# Adreno proprietary Vulkan drivers advertise VK_EXT_memory_budget but can report
# heapBudget[i] == 0, causing DXGI QueryVideoMemoryInfo() to return 0.00 GB Budget
# and forcing RE Engine into Low-VRAM eviction mode with a red "0.00 GB" warning.
# Fall back to 60% of the physical heap size whenever heapBudget is 0, and cap
# reported local VRAM on Android UMA devices at 8 GiB so high-RAM handhelds stay
# safely inside Android LMK headroom while unlocking High textures cleanly.
replace("src/dxvk/dxvk_adapter.cpp",
        "      if (m_hasMemoryBudget) {\n"
        "        info.heaps[i].memoryBudget    = memBudget.heapBudget[i];\n"
        "        info.heaps[i].memoryAllocated = memBudget.heapUsage[i];\n"
        "      } else {\n"
        "        info.heaps[i].memoryBudget    = memProps.memoryProperties.memoryHeaps[i].size;\n"
        "        info.heaps[i].memoryAllocated = m_heapAlloc[i].load();\n"
        "      }",
        "      VkDeviceSize heapSize = memProps.memoryProperties.memoryHeaps[i].size;\n"
        "      if (m_hasMemoryBudget && memBudget.heapBudget[i] > 0) {\n"
        "        info.heaps[i].memoryBudget    = memBudget.heapBudget[i];\n"
        "        info.heaps[i].memoryAllocated = memBudget.heapUsage[i];\n"
        "      } else {\n"
        "        info.heaps[i].memoryBudget    = (heapSize * 6) / 10;\n"
        "        info.heaps[i].memoryAllocated = m_heapAlloc[i].load();\n"
        "      }")
replace("src/dxgi/dxgi_adapter.cpp",
        "    pVideoMemoryInfo->AvailableForReservation = pVideoMemoryInfo->Budget / 2;\n"
        "    pVideoMemoryInfo->CurrentReservation      = m_memReservation[segmentId];\n"
        "    return S_OK;",
        "#ifdef __ANDROID__\n"
        "    if (MemorySegmentGroup == DXGI_MEMORY_SEGMENT_GROUP_LOCAL) {\n"
        "      const UINT64 kUmaMax = 8ull << 30;\n"
        "      if (pVideoMemoryInfo->Budget > kUmaMax)\n"
        "        pVideoMemoryInfo->Budget = kUmaMax;\n"
        "    }\n"
        "#endif\n"
        "    static bool s_loggedVmem = false;\n"
        "    if (!s_loggedVmem && MemorySegmentGroup == DXGI_MEMORY_SEGMENT_GROUP_LOCAL) {\n"
        "      s_loggedVmem = true;\n"
        "      Logger::info(str::format(\"DXGI: QueryVideoMemoryInfo(LOCAL) budget=\",\n"
        "        (pVideoMemoryInfo->Budget >> 20), \" MiB usage=\",\n"
        "        (pVideoMemoryInfo->CurrentUsage >> 20), \" MiB\"));\n"
        "    }\n"
        "    pVideoMemoryInfo->AvailableForReservation = pVideoMemoryInfo->Budget / 2;\n"
        "    pVideoMemoryInfo->CurrentReservation      = m_memReservation[segmentId];\n"
        "    return S_OK;")
replace("src/dxgi/dxgi_adapter.cpp",
        "    pDesc->DedicatedVideoMemory           = deviceMemory;",
        "#ifdef __ANDROID__\n"
        "    if (deviceMemory > (8ull << 30))\n"
        "      deviceMemory = (8ull << 30);\n"
        "#endif\n"
        "    pDesc->DedicatedVideoMemory           = deviceMemory;")

# ---- Custom Vulkan driver hook (libadrenotools / Turnip / user custom .zip/.so) ----------------
replace("src/vulkan/vulkan_loader.cpp",
        "  static const PFN_vkGetInstanceProcAddr GetInstanceProcAddr = vkGetInstanceProcAddr;\n",
        "  static PFN_vkGetInstanceProcAddr GetInstanceProcAddr = vkGetInstanceProcAddr;\n"
        "  extern \"C\" void dxvkAndroidSetInstanceProcAddr(void* entry) {\n"
        "    if (entry) GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(entry);\n"
        "  }\n"
        "  extern \"C\" void* hp_vk_entry(void) { return reinterpret_cast<void*>(GetInstanceProcAddr); }\n")

# ---- Frame generation (hp_fg.cpp): the game's picture goes there instead of into the swap chain ---
shutil.copy2(here / "hp_fg.h", args.output / "src/d3d11/hp_fg.h")
replace(PH, "    VkResult presentImage();\n",
        "    VkResult presentImage();\n"
        "    class HpFrameGen* hpFrames = nullptr;       ///< set for each picture: takes it in place of the swap chain\n")
replace(PH, "namespace dxvk::vk {\n", "namespace dxvk { class HpFrameGen; }\nnamespace dxvk::vk {\n")
replace(PH, "    class HpFrameGen* hpFrames", "    dxvk::HpFrameGen* hpFrames")
replace(PC, '#include "../wsi/wsi_presenter.h"\n', '#include "../wsi/wsi_presenter.h"\n#include "../d3d11/hp_fg.h"\n')
replace(PC, "  VkResult Presenter::presentImage() {\n",
        "  VkResult Presenter::presentImage() {\n"
        "    if (hpFrames) return hpFrames->present();\n")
replace(SW, '#include "d3d11_swapchain.h"\n', '#include "d3d11_swapchain.h"\n#include "hp_fg.h"\n')
replace(SW, "      // Presentation semaphores and WSI swap chain image\n"
            "      vk::PresenterInfo info = m_presenter->info();\n",
        "      // Presentation semaphores and WSI swap chain image\n"
        "      vk::PresenterInfo info = m_presenter->info();\n\n"
        "      m_presenter->hpFrames = hpFrameGen(m_device, info.imageExtent);\n"
        "      if (m_presenter->hpFrames) {\n"
        "        m_context->beginRecording(m_device->createCommandList());\n"
        "        m_presenter->hpFrames->record(m_context.ptr(), m_blitter.ptr(), m_swapImageView);\n"
        "        m_context->signal(m_frameLatencySignal, m_frameId);\n"
        "        vk::PresenterSync sync = { m_presenter->hpFrames->waitFor(), m_presenter->hpFrames->done() };\n"
        "        SubmitPresent(immediateContext, sync, i);\n"
        "        break;\n"
        "      }\n")
replace("src/dxvk/dxvk_adapter.cpp",
        "    extensionsEnabled.merge(m_extraExtensions);\n",
        "    extensionsEnabled.merge(m_extraExtensions);\n"
        "#ifdef __ANDROID__\n"
        "    if (const char* fg = getenv(\"W64_FG\"); fg && *fg == '1')\n"
        "      for (const char* e : { \"VK_ANDROID_external_memory_android_hardware_buffer\", \"VK_KHR_external_semaphore_fd\", \"VK_EXT_queue_family_foreign\" })\n"
        "        if (m_deviceExtensions.supports(e)) extensionsEnabled.add(e);\n"
        "    if (m_deviceExtensions.supports(\"VK_AMD_buffer_marker\")) extensionsEnabled.add(\"VK_AMD_buffer_marker\");\n"
        "#endif\n")


# ---- Adreno TBDR & GPU optimization A/B switches + HP_GPU_PROF hardware timestamp profiler ----
# 1) Full implicit-flush control for ExecuteCommandList / UpdateSubresource* (HP_DXVK_FULL_NO_IFLUSH=1)
replace("src/d3d11/d3d11_context_imm.cpp",
        "    // As an optimization, flush everything if the\n"
        "    // number of pending draw calls is high enough.\n"
        "    FlushImplicit(FALSE);",
        "    static int fullNoIflush = -1;\n"
        "    if (fullNoIflush < 0) { const char* e = getenv(\"HP_DXVK_FULL_NO_IFLUSH\"); fullNoIflush = (e && atoi(e) != 0) ? 1 : 0; }\n"
        "    if (!fullNoIflush) FlushImplicit(FALSE);")
replace("src/d3d11/d3d11_context_imm.cpp",
        "    FlushImplicit(FALSE);\n\n"
        "    D3D11DeviceContext::UpdateSubresource(",
        "    { static int f = -1; if (f < 0) { const char* e = getenv(\"HP_DXVK_FULL_NO_IFLUSH\"); f = (e && atoi(e) != 0) ? 1 : 0; }\n"
        "      if (!f) FlushImplicit(FALSE); }\n\n"
        "    D3D11DeviceContext::UpdateSubresource(")
replace("src/d3d11/d3d11_context_imm.cpp",
        "    FlushImplicit(FALSE);\n\n"
        "    D3D11DeviceContext::UpdateSubresource1(",
        "    { static int f = -1; if (f < 0) { const char* e = getenv(\"HP_DXVK_FULL_NO_IFLUSH\"); f = (e && atoi(e) != 0) ? 1 : 0; }\n"
        "      if (!f) FlushImplicit(FALSE); }\n\n"
        "    D3D11DeviceContext::UpdateSubresource1(")

# 1b) Optional FlushImplicit interval override (HP_DXVK_FLUSH_US; default stays MinFlushIntervalUs=750
# because larger intervals lower KGSL gpu_busy below msm-adreno-tz ramp thresholds on Adreno 730 Turnip)
# + Render-Pass-Aware Implicit Flush (HP_DXVK_RP_SAFE_FLUSH, default 1 on Android with TBDR_OPT):
# never splits an active render pass (e.g. 527-draw 4-MRT G-buffer or 270-draw shadow map) on a
# 750 us timer heuristic; defers the submit until the natural end of the active render pass (next
# RT switch or compute dispatch), eliminating mid-G-buffer GMEM spills while keeping GPU 99% fed.
replace("src/d3d11/d3d11_context_imm.cpp",
        "      uint32_t delay = MinFlushIntervalUs\n"
        "                     + IncFlushIntervalUs * pending;\n",
        "      static int hpFlushUs = -1;\n"
        "      if (hpFlushUs < 0) {\n"
        "        const char* e = getenv(\"HP_DXVK_FLUSH_US\");\n"
        "        hpFlushUs = (e && *e) ? atoi(e) : int(MinFlushIntervalUs);\n"
        "      }\n"
        "      uint32_t baseUs = uint32_t(hpFlushUs > 0 ? hpFlushUs : int(MinFlushIntervalUs));\n"
        "      uint32_t incUs  = baseUs > MinFlushIntervalUs ? (baseUs / 3) : uint32_t(IncFlushIntervalUs);\n"
        "      uint32_t delay  = baseUs + incUs * pending;\n")
replace("src/d3d11/d3d11_context_imm.cpp",
        "      // Prevent flushing too often in short intervals.\n"
        "      if (now - m_lastFlush >= std::chrono::microseconds(delay))\n"
        "        Flush();\n",
        "      // Prevent flushing too often in short intervals.\n"
        "      if (now - m_lastFlush >= std::chrono::microseconds(delay)) {\n"
        "        static int rpSafe = -1;\n"
        "        if (rpSafe < 0) {\n"
        "          const char* e = getenv(\"HP_DXVK_RP_SAFE_FLUSH\");\n"
        "          const char* t = getenv(\"HP_DXVK_TBDR_OPT\");\n"
        "#ifdef __ANDROID__\n"
        "          int tbdr = (t && *t) ? atoi(t) : 1;\n"
        "          rpSafe = (e && *e) ? atoi(e) : tbdr;\n"
        "#else\n"
        "          rpSafe = (e && *e) ? atoi(e) : 0;\n"
        "#endif\n"
        "        }\n"
        "        if (rpSafe > 0)\n"
        "          HpFlushImplicit();\n"
        "        else\n"
        "          Flush();\n"
        "      }\n")

# 2) Disable robustBufferAccess / robustBufferAccess2 / robustImageAccess2 on Android by default
# (keeps nullDescriptor = VK_TRUE for D3D11 safety; HP_DXVK_NO_ROBUST=0 re-enables bounds checks).
replace("src/d3d11/d3d11_device.cpp",
        "    enabled.core.features.robustBufferAccess                      = VK_TRUE;\n",
        "    const std::string hpNoRobEnv = env::getEnvVar(\"HP_DXVK_NO_ROBUST\");\n"
        "#ifdef __ANDROID__\n"
        "    const bool hpNoRobust = hpNoRobEnv.empty() || hpNoRobEnv != \"0\";\n"
        "#else\n"
        "    const bool hpNoRobust = !hpNoRobEnv.empty() && hpNoRobEnv != \"0\";\n"
        "#endif\n"
        "    enabled.core.features.robustBufferAccess                      = hpNoRobust ? VK_FALSE : VK_TRUE;\n")
replace("src/d3d11/d3d11_device.cpp",
        "    enabled.extRobustness2.robustBufferAccess2                    = supported.extRobustness2.robustBufferAccess2;\n"
        "    enabled.extRobustness2.robustImageAccess2                     = supported.extRobustness2.robustImageAccess2;\n",
        "    enabled.extRobustness2.robustBufferAccess2                    = hpNoRobust ? VK_FALSE : supported.extRobustness2.robustBufferAccess2;\n"
        "    enabled.extRobustness2.robustImageAccess2                     = hpNoRobust ? VK_FALSE : supported.extRobustness2.robustImageAccess2;\n"
        "    if (hpNoRobust) Logger::info(\"hp: robustBuffer/ImageAccess disabled on Android (nullDescriptor kept)\");\n")

# 3) Env overrides for ignoreGraphicsBarriers, invariantPosition (default false on Android), useRawSsbo
replace("src/d3d11/d3d11_options.cpp",
        "#include <unordered_map>\n",
        "#include <cstdlib>\n#include <cstring>\n#include <unordered_map>\n")
replace("src/d3d11/d3d11_options.cpp",
        "    this->ignoreGraphicsBarriers = config.getOption<bool>(\"d3d11.ignoreGraphicsBarriers\", false);\n",
        "    this->ignoreGraphicsBarriers = config.getOption<bool>(\"d3d11.ignoreGraphicsBarriers\", false);\n"
        "    if (const char* e = getenv(\"HP_DXVK_IGB\")) if (!strcmp(e, \"1\")) this->ignoreGraphicsBarriers = true;\n")
replace("src/d3d11/d3d11_options.cpp",
        "    this->invariantPosition     = config.getOption<bool>(\"d3d11.invariantPosition\", true);\n",
        "#ifdef __ANDROID__\n"
        "    this->invariantPosition     = config.getOption<bool>(\"d3d11.invariantPosition\", false);\n"
        "#else\n"
        "    this->invariantPosition     = config.getOption<bool>(\"d3d11.invariantPosition\", true);\n"
        "#endif\n"
        "    if (const char* e = getenv(\"HP_DXVK_NO_INVPOS\")) this->invariantPosition = (!strcmp(e, \"0\"));\n")
replace("src/dxvk/dxvk_options.cpp",
        "#include \"dxvk_options.h\"\n",
        "#include \"dxvk_options.h\"\n#include <cstdlib>\n#include <cstring>\n")
replace("src/dxvk/dxvk_options.cpp",
        "    useRawSsbo            = config.getOption<Tristate>(\"dxvk.useRawSsbo\",             Tristate::Auto);\n",
        "    useRawSsbo            = config.getOption<Tristate>(\"dxvk.useRawSsbo\",             Tristate::Auto);\n"
        "    if (const char* r = getenv(\"HP_DXVK_RAW_SSBO\")) {\n"
        "      if (!strcmp(r, \"1\")) useRawSsbo = Tristate::True; else if (!strcmp(r, \"0\")) useRawSsbo = Tristate::False;\n"
        "    }\n")

# 4) Render-pass subpass-dependency & TBDR storeOp optimization
#    - HP_DXVK_RP_OPT (default 2 on Android): omits unconditional 0->0 self-subpass dependency
#      (RE2 emits 0 RT readback barriers) and narrows 0->EXTERNAL stages so VS of Pass N+1 overlaps FS of Pass N.
#    - VK_QCOM_render_pass_store_ops / VK_EXT_load_store_op_none (HP_DXVK_TBDR_OPT, default 1 on Android):
#      uses VK_ATTACHMENT_STORE_OP_NONE_QCOM (1000301000) for read-only depth/stencil attachments so Adreno/Mali
#      TBDR GPUs never flush unmodified depth/stencil tiles from GMEM back to LPDDR5X RAM.
replace("src/dxvk/dxvk_extensions.h",
        "    DxvkExt khrCreateRenderPass2              = { VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME,                DxvkExtMode::Optional };\n",
        "    DxvkExt khrCreateRenderPass2              = { VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME,                DxvkExtMode::Optional };\n"
        "    DxvkExt extLoadStoreOpNone                = { \"VK_EXT_load_store_op_none\",                              DxvkExtMode::Optional };\n"
        "    DxvkExt qcomRenderPassStoreOps            = { VK_QCOM_RENDER_PASS_STORE_OPS_EXTENSION_NAME,             DxvkExtMode::Optional };\n")
replace("src/dxvk/dxvk_adapter.cpp",
        "    std::array<DxvkExt*, 28> devExtensionList = {{\n",
        "    std::array<DxvkExt*, 30> devExtensionList = {{\n")
replace("src/dxvk/dxvk_adapter.cpp",
        "      &devExtensions.khrCreateRenderPass2,\n",
        "      &devExtensions.khrCreateRenderPass2,\n"
        "      &devExtensions.extLoadStoreOpNone,\n"
        "      &devExtensions.qcomRenderPassStoreOps,\n")
replace("src/dxvk/dxvk_renderpass.h",
        "    DxvkRenderPass(\n"
        "      const Rc<vk::DeviceFn>&       vkd,\n"
        "      const DxvkRenderPassFormat&   fmt);\n",
        "    DxvkRenderPass(\n"
        "      const Rc<vk::DeviceFn>&       vkd,\n"
        "      const DxvkRenderPassFormat&   fmt,\n"
        "            bool                    hasStoreOpNone = false);\n")
replace("src/dxvk/dxvk_renderpass.h",
        "    Rc<vk::DeviceFn>        m_vkd;\n"
        "    DxvkRenderPassFormat    m_format;\n"
        "    VkRenderPass            m_default;\n",
        "    Rc<vk::DeviceFn>        m_vkd;\n"
        "    DxvkRenderPassFormat    m_format;\n"
        "    bool                    m_hasStoreOpNone;\n"
        "    VkRenderPass            m_default;\n")
replace("src/dxvk/dxvk_renderpass.h",
        "    const Rc<vk::DeviceFn> m_vkd;\n",
        "    const Rc<vk::DeviceFn> m_vkd;\n"
        "    bool                   m_hasStoreOpNone = false;\n")
replace("src/dxvk/dxvk_renderpass.cpp",
        "#include \"dxvk_renderpass.h\"\n",
        "#include \"dxvk_renderpass.h\"\n#include <cstdlib>\n")
replace("src/dxvk/dxvk_renderpass.cpp",
        "  DxvkRenderPass::DxvkRenderPass(\n"
        "    const Rc<vk::DeviceFn>&       vkd,\n"
        "    const DxvkRenderPassFormat&   fmt)\n"
        "  : m_vkd(vkd), m_format(fmt),\n"
        "    m_default(createRenderPass(DxvkRenderPassOps())) {",
        "  DxvkRenderPass::DxvkRenderPass(\n"
        "    const Rc<vk::DeviceFn>&       vkd,\n"
        "    const DxvkRenderPassFormat&   fmt,\n"
        "          bool                    hasStoreOpNone)\n"
        "  : m_vkd(vkd), m_format(fmt),\n"
        "    m_hasStoreOpNone(hasStoreOpNone),\n"
        "    m_default(createRenderPass(DxvkRenderPassOps())) {")
replace("src/dxvk/dxvk_renderpass.cpp",
        "      desc.loadOp         = ops.depthOps.loadOpD;\n"
        "      desc.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;\n"
        "      desc.stencilLoadOp  = ops.depthOps.loadOpS;\n"
        "      desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;\n",
        "      bool roD = m_hasStoreOpNone && ops.depthOps.loadOpD == VK_ATTACHMENT_LOAD_OP_LOAD\n"
        "              && (m_format.depth.layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL\n"
        "               || m_format.depth.layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL);\n"
        "      bool roS = m_hasStoreOpNone && ops.depthOps.loadOpS == VK_ATTACHMENT_LOAD_OP_LOAD\n"
        "              && (m_format.depth.layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL\n"
        "               || m_format.depth.layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL);\n"
        "      desc.loadOp         = ops.depthOps.loadOpD;\n"
        "      desc.storeOp        = roD ? VK_ATTACHMENT_STORE_OP_NONE_QCOM : VK_ATTACHMENT_STORE_OP_STORE;\n"
        "      desc.stencilLoadOp  = ops.depthOps.loadOpS;\n"
        "      desc.stencilStoreOp = roS ? VK_ATTACHMENT_STORE_OP_NONE_QCOM : VK_ATTACHMENT_STORE_OP_STORE;\n")
replace("src/dxvk/dxvk_renderpass.cpp",
        "  DxvkRenderPassPool::DxvkRenderPassPool(const DxvkDevice* device)\n"
        "  : m_vkd(device->vkd()) {\n"
        "    \n"
        "  }",
        "  DxvkRenderPassPool::DxvkRenderPassPool(const DxvkDevice* device)\n"
        "  : m_vkd(device->vkd()) {\n"
        "    m_hasStoreOpNone = device->extensions().qcomRenderPassStoreOps\n"
        "                    || device->extensions().extLoadStoreOpNone;\n"
        "    // (0.1.2 to 0.2.8 had it on Mali alone, never seen working there: a black screen on a Mali-G720. Our Fire Pro app, which\n"
        "    // has a picture on that very phone, leaves out every such shortcut on the phone's own driver.)\n"
        "    const char* e = getenv(\"HP_DXVK_TBDR_OPT\");\n"
        "    if ((e && *e && !atoi(e)) || device->adapter()->deviceProperties().vendorID == 0x13B5)\n"
        "      m_hasStoreOpNone = false;\n"
        "    if (m_hasStoreOpNone)\n"
        "      Logger::info(\"hp: TBDR read-only depth VK_ATTACHMENT_STORE_OP_NONE enabled\");\n"
        "  }")
replace("src/dxvk/dxvk_renderpass.cpp",
        "      std::tuple(m_vkd, fmt));",
        "      std::tuple(m_vkd, fmt, m_hasStoreOpNone));")
replace("src/dxvk/dxvk_renderpass.cpp",
        "    if (ops.barrier.srcStages & (\n"
        "          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |\n"
        "          VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT |\n"
        "          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT)) {\n"
        "      subpassDeps[subpassDepCount++] = { 0, 0,\n"
        "        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,\n"
        "        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,\n"
        "        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,\n"
        "        VK_ACCESS_SHADER_READ_BIT,\n"
        "        VK_DEPENDENCY_BY_REGION_BIT };\n"
        "    }\n\n"
        "    if (ops.barrier.srcStages && ops.barrier.dstStages) {\n"
        "      subpassDeps[subpassDepCount++] = {\n"
        "        0, VK_SUBPASS_EXTERNAL,\n"
        "        ops.barrier.srcStages,\n"
        "        ops.barrier.dstStages,\n"
        "        ops.barrier.srcAccess,\n"
        "        ops.barrier.dstAccess, 0 };\n"
        "    }",
        "    static int rpOpt = -1;\n"
        "    if (rpOpt < 0) {\n"
        "      const char* e = getenv(\"HP_DXVK_RP_OPT\");\n"
        "#ifdef __ANDROID__\n"
        "      rpOpt = (e && *e) ? atoi(e) : 2;\n"
        "#else\n"
        "      rpOpt = (e && *e) ? atoi(e) : 0;\n"
        "#endif\n"
        "    }\n"
        "    if (rpOpt < 1 && (ops.barrier.srcStages & (\n"
        "          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |\n"
        "          VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT |\n"
        "          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT))) {\n"
        "      subpassDeps[subpassDepCount++] = { 0, 0,\n"
        "        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,\n"
        "        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,\n"
        "        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,\n"
        "        VK_ACCESS_SHADER_READ_BIT,\n"
        "        VK_DEPENDENCY_BY_REGION_BIT };\n"
        "    }\n\n"
        "    if (ops.barrier.srcStages && ops.barrier.dstStages) {\n"
        "      VkPipelineStageFlags srcS = ops.barrier.srcStages;\n"
        "      VkPipelineStageFlags dstS = ops.barrier.dstStages;\n"
        "      if (rpOpt >= 2 && renderStages) {\n"
        "        if (srcS == VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT) srcS = renderStages;\n"
        "        if (dstS == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT)\n"
        "          dstS = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT\n"
        "               | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT\n"
        "               | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT\n"
        "               | VK_PIPELINE_STAGE_TRANSFER_BIT;\n"
        "      }\n"
        "      subpassDeps[subpassDepCount++] = {\n"
        "        0, VK_SUBPASS_EXTERNAL,\n"
        "        srcS, dstS,\n"
        "        ops.barrier.srcAccess,\n"
        "        ops.barrier.dstAccess, 0 };\n"
        "    }")

# 5) TBDR Full-Screen Opaque Overwrite LOAD_OP_DONT_CARE + Selective Deferred Clear Flushing
#    (HP_DXVK_TBDR_OPT, default 1 on Android):
#    (a) Fullscreen overwrite: checks fresh framebuffer BEFORE updateFramebuffer() runs (fixes
#        the earlier bug where GpRenderPassBound of pass N blocked pass N+1!), supports both
#        Draw(3/4/6) and DrawIndexed(3/4/6) with 0 vertex bindings, triangle list/strip, allows
#        depthTest=ALWAYS, and matches colorWriteMask against each VkFormat's actual channel mask
#        (R=0x1, RG=0x3, RGB/B10G11R11=0x7, RGBA=0xF).
#    (b) Selective m_deferredClears: compute dispatches (commitComputeState), unrelated SRV binds
#        (prepareImage), and depth prepasses (flushClears(true)) no longer flush unrelated pending
#        RT clears (like G-buffer MRTs) into standalone 0-draw RAM-write passes; those clears stay
#        deferred until their own render pass opens with hardware GMEM LOAD_OP_CLEAR.
#    (c) Silence per-frame D3D11 CopyImage texel-size FUSE logging storm (log once per format pair).
replace("src/d3d11/d3d11_context.cpp",
        "    if (dstFormatInfo->elementSize != srcFormatInfo->elementSize) {\n"
        "      Logger::err(\"D3D11: CopyImage: Incompatible texel size\");\n"
        "      return;\n"
        "    }\n",
        "    if (dstFormatInfo->elementSize != srcFormatInfo->elementSize) {\n"
        "      static std::atomic<uint32_t> s_copyLogCount{0};\n"
        "      if (s_copyLogCount.fetch_add(1, std::memory_order_relaxed) < 8)\n"
        "        Logger::warn(str::format(\"D3D11: CopyImage: Incompatible texel size (src fmt=\",\n"
        "          int(pSrcTexture->GetPackedFormat()), \" sz=\", srcFormatInfo->elementSize,\n"
        "          \" -> dst fmt=\", int(pDstTexture->GetPackedFormat()), \" sz=\", dstFormatInfo->elementSize, \")\"));\n"
        "      return;\n"
        "    }\n")
replace("src/dxvk/dxvk_shader.h",
        "    ExportsViewportIndexLayerFromVertexStage,\n  };",
        "    ExportsViewportIndexLayerFromVertexStage,\n    HasDiscard,\n  };")
replace("src/dxvk/dxvk_shader.cpp",
        "      if (ins.opCode() == spv::OpCapability) {\n",
        "      if (ins.opCode() == spv::OpKill || ins.opCode() == spv::OpDemoteToHelperInvocationEXT)\n"
        "        m_flags.set(DxvkShaderFlag::HasDiscard);\n\n"
        "      if (ins.opCode() == spv::OpCapability) {\n")
replace("src/dxvk/dxvk_context.h",
        "    void flushClears(\n"
        "            bool                      useRenderPass);\n",
        "    void flushClears(\n"
        "            bool                      useRenderPass);\n\n"
        "    void hpFlushDeferredClearsForImage(\n"
        "      const Rc<DxvkImage>&            image,\n"
        "      const VkImageSubresourceRange&  subresources);\n")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::draw(\n"
        "          uint32_t vertexCount,\n"
        "          uint32_t instanceCount,\n"
        "          uint32_t firstVertex,\n"
        "          uint32_t firstInstance) {\n"
        "    if (this->commitGraphicsState<false, false>()) {\n",
        "  static bool hpTbdrOptEnabled() {\n"
        "    static int on = -1;\n"
        "    if (on < 0) {\n"
        "      const char* e = getenv(\"HP_DXVK_TBDR_OPT\");\n"
        "#ifdef __ANDROID__\n"
        "      on = (e && *e) ? atoi(e) : 1;\n"
        "#else\n"
        "      on = (e && *e) ? atoi(e) : 0;\n"
        "#endif\n"
        "    }\n"
        "    return on > 0;\n"
        "  }\n\n"
        "  static uint32_t hpFormatChannelMask(VkFormat fmt) {\n"
        "    switch (fmt) {\n"
        "      case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8_UINT: case VK_FORMAT_R8_SINT: case VK_FORMAT_R8_SRGB:\n"
        "      case VK_FORMAT_R16_UNORM: case VK_FORMAT_R16_SNORM: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16_SFLOAT:\n"
        "      case VK_FORMAT_R32_UINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32_SFLOAT:\n"
        "        return 0x1u;\n"
        "      case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8_SINT:\n"
        "      case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R16G16_SNORM: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16_SFLOAT:\n"
        "      case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32_SFLOAT:\n"
        "        return 0x3u;\n"
        "      case VK_FORMAT_B10G11R11_UFLOAT_PACK32: case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32:\n"
        "      case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_B5G6R5_UNORM_PACK16:\n"
        "      case VK_FORMAT_R8G8B8_UNORM: case VK_FORMAT_R16G16B16_SFLOAT: case VK_FORMAT_R32G32B32_SFLOAT:\n"
        "        return 0x7u;\n"
        "      default:\n"
        "        return 0xFu;\n"
        "    }\n"
        "  }\n\n"
        "  void DxvkContext::draw(\n"
        "          uint32_t vertexCount,\n"
        "          uint32_t instanceCount,\n"
        "          uint32_t firstVertex,\n"
        "          uint32_t firstInstance) {\n"
        "    m_hpFsOpaqueHint = instanceCount == 1 && (vertexCount == 3 || vertexCount == 4 || vertexCount == 6);\n"
        "    bool hpOk = this->commitGraphicsState<false, false>();\n"
        "    m_hpFsOpaqueHint = false;\n"
        "    if (hpOk) {\n")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::drawIndexed(\n"
        "          uint32_t indexCount,\n"
        "          uint32_t instanceCount,\n"
        "          uint32_t firstIndex,\n"
        "          uint32_t vertexOffset,\n"
        "          uint32_t firstInstance) {\n"
        "    if (this->commitGraphicsState<true, false>()) {\n",
        "  void DxvkContext::drawIndexed(\n"
        "          uint32_t indexCount,\n"
        "          uint32_t instanceCount,\n"
        "          uint32_t firstIndex,\n"
        "          uint32_t vertexOffset,\n"
        "          uint32_t firstInstance) {\n"
        "    m_hpFsOpaqueHint = instanceCount == 1 && (indexCount == 3 || indexCount == 4 || indexCount == 6);\n"
        "    bool hpOk = this->commitGraphicsState<true, false>();\n"
        "    m_hpFsOpaqueHint = false;\n"
        "    if (hpOk) {\n")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::flushClears(\n"
        "          bool                      useRenderPass) {\n"
        "    for (const auto& clear : m_deferredClears) {\n"
        "      int32_t attachmentIndex = -1;\n\n"
        "      if (useRenderPass && m_state.om.framebuffer->isFullSize(clear.imageView))\n"
        "        attachmentIndex = m_state.om.framebuffer->findAttachment(clear.imageView);\n\n"
        "      this->performClear(clear.imageView, attachmentIndex,\n"
        "        clear.discardAspects, clear.clearAspects, clear.clearValue);\n"
        "    }\n\n"
        "    m_deferredClears.clear();\n"
        "  }\n",
        "  void DxvkContext::hpFlushDeferredClearsForImage(\n"
        "    const Rc<DxvkImage>&            image,\n"
        "    const VkImageSubresourceRange&  subresources) {\n"
        "    if (m_deferredClears.empty() || image == nullptr)\n"
        "      return;\n"
        "    bool is3D = image->info().type == VK_IMAGE_TYPE_3D;\n"
        "    std::vector<DxvkDeferredClear> todo;\n"
        "    for (auto it = m_deferredClears.begin(); it != m_deferredClears.end(); ) {\n"
        "      if (it->imageView->image() == image\n"
        "       && (is3D || vk::checkSubresourceRangeOverlap(it->imageView->subresources(), subresources))) {\n"
        "        todo.push_back(*it);\n"
        "        it = m_deferredClears.erase(it);\n"
        "      } else {\n"
        "        ++it;\n"
        "      }\n"
        "    }\n"
        "    if (todo.empty())\n"
        "      return;\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassBound))\n"
        "      this->spillRenderPass(true);\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassSuspended) && m_state.om.framebuffer != nullptr) {\n"
        "      if (image->info().usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) {\n"
        "        for (uint32_t i = 0; i < MaxNumRenderTargets; i++) {\n"
        "          const DxvkAttachment& att = m_state.om.framebuffer->getColorTarget(i);\n"
        "          if (att.view != nullptr && att.view->image() == image\n"
        "           && (is3D || vk::checkSubresourceRangeOverlap(att.view->subresources(), subresources))) {\n"
        "            this->transitionColorAttachment(m_execBarriers, att, m_rtLayouts.color[i]);\n"
        "            m_rtLayouts.color[i] = image->info().layout;\n"
        "          }\n"
        "        }\n"
        "      } else if (image->info().usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) {\n"
        "        const DxvkAttachment& att = m_state.om.framebuffer->getDepthTarget();\n"
        "        if (att.view != nullptr && att.view->image() == image\n"
        "         && (is3D || vk::checkSubresourceRangeOverlap(att.view->subresources(), subresources))) {\n"
        "          this->transitionDepthAttachment(m_execBarriers, att, m_rtLayouts.depth);\n"
        "          m_rtLayouts.depth = image->info().layout;\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "    for (const auto& c : todo) {\n"
        "      this->performClear(c.imageView, -1, c.discardAspects, c.clearAspects, c.clearValue);\n"
        "      if (m_profFrame) m_profClrSplit++;\n"
        "    }\n"
        "  }\n\n\n"
        "  void DxvkContext::flushClears(\n"
        "          bool                      useRenderPass) {\n"
        "    if (m_deferredClears.empty())\n"
        "      return;\n"
        "    if (useRenderPass && hpTbdrOptEnabled() && m_state.om.framebuffer != nullptr) {\n"
        "      if (m_state.gp.pipeline != nullptr) {\n"
        "        auto layout = m_state.gp.pipeline->layout();\n"
        "        for (uint32_t i = 0; i < layout->bindingCount() && !m_deferredClears.empty(); i++) {\n"
        "          const DxvkDescriptorSlot binding = layout->binding(i);\n"
        "          if (binding.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE\n"
        "           || binding.type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE\n"
        "           || binding.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {\n"
        "            const auto& iv = m_rc[binding.slot].imageView;\n"
        "            if (iv != nullptr)\n"
        "              this->hpFlushDeferredClearsForImage(iv->image(), iv->imageSubresources());\n"
        "          }\n"
        "        }\n"
        "      }\n"
        "      std::vector<DxvkDeferredClear> keep;\n"
        "      keep.reserve(m_deferredClears.size());\n"
        "      for (const auto& clear : m_deferredClears) {\n"
        "        int32_t attachmentIndex = -1;\n"
        "        if (m_state.om.framebuffer->isFullSize(clear.imageView))\n"
        "          attachmentIndex = m_state.om.framebuffer->findAttachment(clear.imageView);\n"
        "        if (attachmentIndex >= 0) {\n"
        "          this->performClear(clear.imageView, attachmentIndex,\n"
        "            clear.discardAspects, clear.clearAspects, clear.clearValue);\n"
        "          if (m_profFrame) m_profClrMerged++;\n"
        "        } else {\n"
        "          bool overlapsFb = false;\n"
        "          for (uint32_t ai = 0; ai < m_state.om.framebuffer->numAttachments(); ai++) {\n"
        "            const auto& att = m_state.om.framebuffer->getAttachment(ai);\n"
        "            if (att.view != nullptr && att.view->checkSubresourceOverlap(clear.imageView)) {\n"
        "              overlapsFb = true; break;\n"
        "            }\n"
        "          }\n"
        "          if (overlapsFb) {\n"
        "            this->performClear(clear.imageView, -1,\n"
        "              clear.discardAspects, clear.clearAspects, clear.clearValue);\n"
        "            if (m_profFrame) m_profClrSplit++;\n"
        "          } else {\n"
        "            keep.push_back(clear);\n"
        "          }\n"
        "        }\n"
        "      }\n"
        "      m_deferredClears = std::move(keep);\n"
        "      return;\n"
        "    }\n"
        "    auto clears = std::move(m_deferredClears);\n"
        "    m_deferredClears.clear();\n"
        "    for (const auto& clear : clears) {\n"
        "      int32_t attachmentIndex = -1;\n\n"
        "      if (useRenderPass && m_state.om.framebuffer->isFullSize(clear.imageView))\n"
        "        attachmentIndex = m_state.om.framebuffer->findAttachment(clear.imageView);\n\n"
        "      this->performClear(clear.imageView, attachmentIndex,\n"
        "        clear.discardAspects, clear.clearAspects, clear.clearValue);\n"
        "      if (m_profFrame) { if (attachmentIndex >= 0) m_profClrMerged++; else m_profClrSplit++; }\n"
        "    }\n"
        "  }\n")
replace("src/dxvk/dxvk_context.cpp",
        "    // Flush clears if there are any since they may affect the image\n"
        "    if (!m_deferredClears.empty() && flushClears)\n"
        "      this->spillRenderPass(false);\n",
        "    // Flush only deferred clears that actually overlap this image\n"
        "    if (!m_deferredClears.empty() && flushClears) {\n"
        "      if (hpTbdrOptEnabled())\n"
        "        this->hpFlushDeferredClearsForImage(image, subresources);\n"
        "      else\n"
        "        this->spillRenderPass(false);\n"
        "    }\n")
replace("src/dxvk/dxvk_context.cpp",
        "  bool DxvkContext::commitComputeState() {\n"
        "    this->spillRenderPass(false);\n\n"
        "    if (m_flags.test(DxvkContextFlag::CpDirtyPipeline)) {\n"
        "      if (unlikely(!this->updateComputePipeline()))\n"
        "        return false;\n"
        "    }\n"
        "    \n"
        "    if (m_flags.any(\n"
        "          DxvkContextFlag::CpDirtyResources,\n"
        "          DxvkContextFlag::CpDirtyDescriptorBinding))\n"
        "      this->updateComputeShaderResources();\n",
        "  bool DxvkContext::commitComputeState() {\n"
        "    if (m_hpDeferredFlush)\n"
        "      this->flushCommandList();\n\n"
        "    if (hpTbdrOptEnabled()) {\n"
        "      if (m_flags.test(DxvkContextFlag::GpRenderPassBound))\n"
        "        this->spillRenderPass(true);\n"
        "      if (m_flags.test(DxvkContextFlag::GpRenderPassSuspended)) {\n"
        "        m_flags.clr(DxvkContextFlag::GpRenderPassSuspended);\n"
        "        this->transitionRenderTargetLayouts(m_gfxBarriers, false);\n"
        "        m_gfxBarriers.recordCommands(m_cmd);\n"
        "      }\n"
        "    } else {\n"
        "      this->spillRenderPass(false);\n"
        "    }\n\n"
        "    if (m_flags.test(DxvkContextFlag::CpDirtyPipeline)) {\n"
        "      if (unlikely(!this->updateComputePipeline()))\n"
        "        return false;\n"
        "    }\n"
        "    \n"
        "    if (m_flags.any(\n"
        "          DxvkContextFlag::CpDirtyResources,\n"
        "          DxvkContextFlag::CpDirtyDescriptorBinding))\n"
        "      this->updateComputeShaderResources();\n"
        "    if (hpTbdrOptEnabled() && !m_deferredClears.empty() && m_state.cp.pipeline != nullptr) {\n"
        "      auto layout = m_state.cp.pipeline->layout();\n"
        "      for (uint32_t i = 0; i < layout->bindingCount() && !m_deferredClears.empty(); i++) {\n"
        "        const DxvkDescriptorSlot binding = layout->binding(i);\n"
        "        if (binding.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE\n"
        "         || binding.type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE\n"
        "         || binding.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {\n"
        "          const auto& iv = m_rc[binding.slot].imageView;\n"
        "          if (iv != nullptr)\n"
        "            this->hpFlushDeferredClearsForImage(iv->image(), iv->imageSubresources());\n"
        "        }\n"
        "      }\n"
        "    }\n")
replace("src/dxvk/dxvk_context.cpp",
        "  template<bool Indexed, bool Indirect>\n"
        "  bool DxvkContext::commitGraphicsState() {\n"
        "    if (m_flags.test(DxvkContextFlag::GpDirtyPipeline)) {\n",
        "  template<bool Indexed, bool Indirect>\n"
        "  bool DxvkContext::commitGraphicsState() {\n"
        "    if (m_hpDeferredFlush && m_flags.test(DxvkContextFlag::GpDirtyFramebuffer))\n"
        "      this->flushCommandList();\n\n"
        "    if (m_flags.test(DxvkContextFlag::GpDirtyPipeline)) {\n")
replace("src/dxvk/dxvk_context.cpp",
        "    if (m_flags.test(DxvkContextFlag::GpDirtyFramebuffer))\n"
        "      this->updateFramebuffer();\n\n"
        "    if (!m_flags.test(DxvkContextFlag::GpRenderPassBound))\n"
        "      this->startRenderPass();\n",
        "    const bool hpSameSuspendedFb = m_flags.test(DxvkContextFlag::GpRenderPassSuspended)\n"
        "                                && m_state.om.framebuffer != nullptr\n"
        "                                && m_state.om.framebuffer->hasTargets(m_state.om.renderTargets);\n"
        "    const bool hpFreshFb = !hpSameSuspendedFb\n"
        "                        && (m_flags.test(DxvkContextFlag::GpDirtyFramebuffer)\n"
        "                         || !m_flags.test(DxvkContextFlag::GpRenderPassBound));\n"
        "    if (m_flags.test(DxvkContextFlag::GpDirtyFramebuffer))\n"
        "      this->updateFramebuffer();\n\n"
        "    if (!m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n"
        "      if (m_hpFsOpaqueHint && hpFreshFb && m_state.om.framebuffer != nullptr && hpTbdrOptEnabled()) {\n"
        "        VkPrimitiveTopology topo = m_state.gp.state.ia.primitiveTopology();\n"
        "        bool triTopo = (topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST || topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);\n"
        "        bool depthNoClip = !m_state.gp.state.ds.enableDepthTest()\n"
        "                        || m_state.gp.state.ds.depthCompareOp() == VK_COMPARE_OP_ALWAYS;\n"
        "        if (triTopo\n"
        "         && m_state.gp.state.il.bindingCount() == 0\n"
        "         && m_state.gp.shaders.fs != nullptr\n"
        "         && !m_state.gp.shaders.fs->flags().test(DxvkShaderFlag::HasDiscard)\n"
        "         && depthNoClip\n"
        "         && !m_state.gp.state.ds.enableStencilTest()\n"
        "         && m_state.gp.state.rs.viewportCount() >= 1) {\n"
        "          const DxvkFramebufferSize fbSz = m_state.om.framebuffer->size();\n"
        "          const VkViewport& vp = m_state.vp.viewports[0];\n"
        "          const VkRect2D& sc = m_state.vp.scissorRects[0];\n"
        "          float vpH = vp.height < 0.0f ? -vp.height : vp.height;\n"
        "          float vpY = vp.height < 0.0f ? (vp.y + vp.height) : vp.y;\n"
        "          bool fullVp = vp.x <= 0.5f && vpY <= 0.5f\n"
        "                     && (vp.x + vp.width) >= float(fbSz.width) - 0.5f\n"
        "                     && (vpY + vpH) >= float(fbSz.height) - 0.5f\n"
        "                     && sc.offset.x <= 0 && sc.offset.y <= 0\n"
        "                     && (sc.offset.x + int32_t(sc.extent.width)) >= int32_t(fbSz.width)\n"
        "                     && (sc.offset.y + int32_t(sc.extent.height)) >= int32_t(fbSz.height);\n"
        "          if (fullVp) {\n"
        "            uint32_t outSlots = m_state.gp.shaders.fs->interfaceSlots().outputSlots;\n"
        "            for (uint32_t ci = 0; ci < MaxNumRenderTargets; ci++) {\n"
        "              const DxvkAttachment& att = m_state.om.framebuffer->getColorTarget(ci);\n"
        "              if (att.view == nullptr) continue;\n"
        "              if (m_state.om.renderPassOps.colorOps[ci].loadOp != VK_ATTACHMENT_LOAD_OP_LOAD) continue;\n"
        "              if (att.view->imageInfo().type == VK_IMAGE_TYPE_3D || att.view->info().numLayers != 1) continue;\n"
        "              if (m_state.gp.state.omBlend[ci].blendEnable()) continue;\n"
        "              if (!(outSlots & (1u << ci))) continue;\n"
        "              uint32_t needMask = hpFormatChannelMask(att.view->info().format);\n"
        "              if ((m_state.gp.state.omBlend[ci].colorWriteMask() & needMask) != needMask) continue;\n"
        "              m_state.om.renderPassOps.colorOps[ci].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;\n"
        "              m_rtLayouts.color[ci] = VK_IMAGE_LAYOUT_UNDEFINED;\n"
        "              if (m_profFrame) m_profOptLc++;\n"
        "            }\n"
        "          }\n"
        "        }\n"
        "      }\n"
        "      this->startRenderPass();\n"
        "    }\n")

# 6) HP_GPU_PROF=1 hardware Vulkan vkCmdWriteTimestamp + per-frame DXVK counter profiler
replace("src/dxvk/dxvk_context.h",
        "    /** tm: end the render pass, full memory barrier (render-pass split without a submission) */\n"
        "    void tmFullBarrier();\n",
        "    /** tm: end the render pass, full memory barrier (render-pass split without a submission) */\n"
        "    void tmFullBarrier();\n\n"
        "    void hpProfEndFrame(bool doProf = true);\n"
        "    void hpFlushCommandListSafe();\n")
replace("src/dxvk/dxvk_context.h",
        "    std::array<DxvkComputePipeline*,   256> m_cpLookupCache = { };\n",
        "    std::array<DxvkComputePipeline*,   256> m_cpLookupCache = { };\n\n"
        "    struct HpProfEntry {\n"
        "      char kind; uint32_t qStart, qEnd, w, h, aux, draws; uint8_t loadC, loadD;\n"
        "      std::string shader;\n"
        "      int32_t stat = -1;\n"
        "    };\n"
        "    VkQueryPool m_profPool = VK_NULL_HANDLE;\n"
        "    VkQueryPool m_profStats = VK_NULL_HANDLE;     // vertices, triangles, pixels of a pass\n"
        "    uint32_t m_profNextS = 0;\n"
        "    uint64_t m_profFrame = 0;\n"
        "    bool m_profSnap = false;\n"
        "    bool m_profResetDone = false;\n"
        "    uint32_t m_profNextQ = 0;\n"
        "    uint32_t m_profSubmits = 0, m_profRps = 0, m_profLoadC = 0, m_profLoadD = 0, m_profOptLc = 0, m_profClrMerged = 0, m_profClrSplit = 0, m_profSpills = 0, m_profDraws = 0, m_profCs = 0, m_profReadback = 0;\n"
        "    bool m_hpFsOpaqueHint = false;\n"
        "    bool m_hpDeferredFlush = false;\n"
        "    int32_t m_profOpenRp = -1;\n"
        "    uint64_t m_profRpStartDraws = 0;\n"
        "    std::vector<HpProfEntry> m_profEntries;\n")
replace("src/d3d11/d3d11_context_imm.h",
        "    void TmBarrier();\n",
        "    void TmBarrier();\n"
        "    void HpProfEndFrame();\n"
        "    void HpFlushImplicit();\n")
replace("src/d3d11/d3d11_context_imm.cpp",
        "  void D3D11ImmediateContext::TmBarrier() {\n"
        "    D3D10DeviceLock lock = LockContext();\n"
        "    EmitCs([] (DxvkContext* ctx) { ctx->tmFullBarrier(); });\n"
        "  }\n",
        "  void D3D11ImmediateContext::TmBarrier() {\n"
        "    D3D10DeviceLock lock = LockContext();\n"
        "    EmitCs([] (DxvkContext* ctx) { ctx->tmFullBarrier(); });\n"
        "  }\n\n"
        "  void D3D11ImmediateContext::HpProfEndFrame() {\n"
        "    static int on = -1;\n"
        "    if (on < 0) { const char* e = getenv(\"HP_GPU_PROF\"); on = (e && atoi(e) != 0) ? 1 : 0; }\n"
        "    D3D10DeviceLock lock = LockContext();\n"
        "    EmitCs([cProf = (on != 0)] (DxvkContext* ctx) { ctx->hpProfEndFrame(cProf); });\n"
        "  }\n\n"
        "  void D3D11ImmediateContext::HpFlushImplicit() {\n"
        "    m_parent->FlushInitContext();\n"
        "    D3D10DeviceLock lock = LockContext();\n"
        "    if (m_csIsBusy || !m_csChunk->empty()) {\n"
        "      EmitCs([] (DxvkContext* ctx) {\n"
        "        ctx->hpFlushCommandListSafe();\n"
        "      });\n"
        "      FlushCsChunk();\n"
        "      m_lastFlush = dxvk::high_resolution_clock::now();\n"
        "      m_csIsBusy  = false;\n"
        "    }\n"
        "  }\n")
replace("src/d3d11/d3d11_swapchain.cpp",
        "    // Flush pending rendering commands before\n"
        "    auto immediateContext = static_cast<D3D11ImmediateContext*>(deviceContext.ptr());\n"
        "    immediateContext->Flush();\n",
        "    // Flush pending rendering commands before\n"
        "    auto immediateContext = static_cast<D3D11ImmediateContext*>(deviceContext.ptr());\n"
        "    immediateContext->HpProfEndFrame();\n"
        "    immediateContext->Flush();\n")
replace("src/dxvk/dxvk_context.cpp",
        "  DxvkContext::~DxvkContext() {\n    \n  }",
        "  DxvkContext::~DxvkContext() {\n"
        "    if (m_profPool) m_device->vkd()->vkDestroyQueryPool(m_device->vkd()->device(), m_profPool, nullptr);\n"
        "    if (m_profStats) m_device->vkd()->vkDestroyQueryPool(m_device->vkd()->device(), m_profStats, nullptr);\n  }")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::flushCommandList() {\n"
        "    m_device->submitCommandList(",
        "  void DxvkContext::hpFlushCommandListSafe() {\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n"
        "      m_hpDeferredFlush = true;\n"
        "      return;\n"
        "    }\n"
        "    m_hpDeferredFlush = false;\n"
        "    this->flushCommandList();\n"
        "  }\n\n"
        "  void DxvkContext::flushCommandList() {\n"
        "    m_hpDeferredFlush = false;\n"
        "    if (m_profFrame) m_profSubmits++;\n"
        "    m_device->submitCommandList(")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::tmFullBarrier() {",
        "  void DxvkContext::hpProfEndFrame(bool doProf) {\n"
        "    if (!m_deferredClears.empty()) this->spillRenderPass(false);\n"
        "    if (!doProf) return;\n"
        "    static constexpr uint32_t kProfMaxQ = 2048;\n"
        "    if (!m_profPool) {\n"
        "      VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };\n"
        "      qi.queryType = VK_QUERY_TYPE_TIMESTAMP;\n"
        "      qi.queryCount = kProfMaxQ;\n"
        "      m_device->vkd()->vkCreateQueryPool(m_device->vkd()->device(), &qi, nullptr, &m_profPool);\n"
        "      if (m_device->features().core.features.pipelineStatisticsQuery) {\n"
        "        qi.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;\n"
        "        qi.queryCount = 128;\n"
        "        qi.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT\n"
        "          | VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT | VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;\n"
        "        if (m_device->vkd()->vkCreateQueryPool(m_device->vkd()->device(), &qi, nullptr, &m_profStats) != VK_SUCCESS) m_profStats = VK_NULL_HANDLE;\n"
        "      }\n"
        "    }\n"
        "    m_profFrame++;\n"
        "    if (m_profSnap && m_profPool) {\n"
        "      this->flushCommandList();\n"
        "      { HpLate late(HpLate::Measure); m_device->waitForIdle(); }\n"
        "      uint32_t nq = m_profNextQ;\n"
        "      std::vector<uint64_t> ts(nq, 0);\n"
        "      double periodMs = double(m_device->adapter()->deviceProperties().limits.timestampPeriod) * 1e-6;\n"
        "      if (nq > 0 && m_device->vkd()->vkGetQueryPoolResults(m_device->vkd()->device(), m_profPool, 0, nq,\n"
        "            nq * sizeof(uint64_t), ts.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {\n"
        "        std::vector<uint64_t> st(size_t(m_profNextS) * 3, 0);\n"
        "        if (m_profNextS && m_device->vkd()->vkGetQueryPoolResults(m_device->vkd()->device(), m_profStats, 0, m_profNextS,\n"
        "              st.size() * sizeof(uint64_t), st.data(), 3 * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) st.clear();\n"
        "        struct Row { double ms; HpProfEntry e; };\n"
        "        std::vector<Row> rows;\n"
        "        double sumGfx = 0, sumCs = 0;\n"
        "        uint64_t minT = ~0ull, maxT = 0;\n"
        "        for (auto& e : m_profEntries) {\n"
        "          if (e.qEnd < nq && e.qStart < nq && ts[e.qEnd] >= ts[e.qStart]) {\n"
        "            if (ts[e.qStart] < minT) minT = ts[e.qStart];\n"
        "            if (ts[e.qEnd] > maxT) maxT = ts[e.qEnd];\n"
        "            double ms = double(ts[e.qEnd] - ts[e.qStart]) * periodMs;\n"
        "            if (e.kind == 'G') sumGfx += ms; else sumCs += ms;\n"
        "            rows.push_back({ ms, e });\n"
        "          }\n"
        "        }\n"
        "        double spanMs = (maxT >= minT && minT != ~0ull) ? double(maxT - minT) * periodMs : 0.0;\n"
        "        Logger::warn(str::format(\"[gpuprof] f=\", m_profFrame, \" submits=\", m_profSubmits, \" rps=\", m_profRps,\n"
        "          \" (loadC=\", m_profLoadC, \" optLc=\", m_profOptLc, \" clrM=\", m_profClrMerged, \" clrS=\", m_profClrSplit, \" loadD=\", m_profLoadD, \") spills=\", m_profSpills,\n"
        "          \" draws=\", m_profDraws, \" cs=\", m_profCs, \" rtb=\", m_profReadback,\n"
        "          \" | span=\", int(spanMs * 100) / 100.0, \"ms gfx=\", int(sumGfx * 100) / 100.0,\n"
        "          \"ms cs=\", int(sumCs * 100) / 100.0, \"ms entries=\", rows.size()));\n"
        "        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ms > b.ms; });\n"
        "        for (size_t i = 0; i < rows.size() && i < 25; i++) {\n"
        "          const auto& r = rows[i];\n"
        "          if (r.e.kind == 'G')\n"
        "            Logger::warn(str::format(\"[gpuprof] #\", i + 1, \" GFX \", int(r.ms * 1000) / 1000.0, \"ms \",\n"
        "              r.e.w, \"x\", r.e.h, \" rt=\", r.e.aux, \" drw=\", r.e.draws,\n"
        "              \" lc=\", int(r.e.loadC), \" ld=\", int(r.e.loadD),\n"
        "              r.e.stat >= 0 && size_t(r.e.stat) * 3 + 2 < st.size() ? str::format(\" kvtx=\", st[r.e.stat * 3] / 1000, \" ktri=\", st[r.e.stat * 3 + 1] / 1000, \" kpix=\", st[r.e.stat * 3 + 2] / 1000) : std::string(),\n"
        "              \" \", r.e.shader));\n"
        "          else\n"
        "            Logger::warn(str::format(\"[gpuprof] #\", i + 1, \" CS  \", int(r.ms * 1000) / 1000.0, \"ms \",\n"
        "              r.e.w, \"x\", r.e.h, \"x\", r.e.aux, \" spv=\", r.e.draws, \"B \", r.e.shader));\n"
        "        }\n"
        "      }\n"
        "      m_profSnap = false;\n"
        "    }\n"
        "    m_profSubmits = m_profRps = m_profLoadC = m_profLoadD = m_profOptLc = m_profClrMerged = m_profClrSplit = m_profSpills = m_profDraws = m_profCs = m_profReadback = 0;\n"
        "    m_profEntries.clear();\n"
        "    m_profNextQ = 0;\n"
        "    m_profNextS = 0;\n"
        "    m_profOpenRp = -1;\n"
        "    if (m_profPool && (m_profFrame == 850 || m_profFrame % 1800 == 1750 || (hitch_drop && hitch_drop()))) {\n"
        "      m_profSnap = true;\n"
        "      m_profResetDone = false;\n"
        "    }\n"
        "  }\n\n"
        "  void DxvkContext::tmFullBarrier() {")
replace("src/dxvk/dxvk_context.cpp",
        "    m_cmd->cmdBeginRenderPass(&info,\n"
        "      VK_SUBPASS_CONTENTS_INLINE);\n",
        "    if (m_profFrame) {\n"
        "      m_profRps++;\n"
        "      uint8_t lc = 0, ld = 0;\n"
        "      uint32_t nc = 0;\n"
        "      for (uint32_t ci = 0; ci < MaxNumRenderTargets; ci++) {\n"
        "        if (framebuffer->getColorTarget(ci).view != nullptr) {\n"
        "          nc++;\n"
        "          if (ops.colorOps[ci].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) lc = 1;\n"
        "        }\n"
        "      }\n"
        "      if (framebuffer->getDepthTarget().view != nullptr && ops.depthOps.loadOpD == VK_ATTACHMENT_LOAD_OP_LOAD) ld = 1;\n"
        "      if (lc) m_profLoadC++;\n"
        "      if (ld) m_profLoadD++;\n"
        "      if (m_profSnap && m_profPool && m_profNextQ + 2 <= 2048) {\n"
        "        if (!m_profResetDone) { m_cmd->cmdResetQueryPool(m_profPool, 0, 2048); m_profResetDone = true; }\n"
        "        uint32_t qs = m_profNextQ++;\n"
        "        m_cmd->cmdWriteTimestamp(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_profPool, qs);\n"
        "        m_profOpenRp = int32_t(m_profEntries.size());\n"
        "        m_profRpStartDraws = m_cmd->statCounters().getCtr(DxvkStatCounter::CmdDrawCalls);\n"
        "        m_profEntries.push_back({ 'G', qs, 2048, fbSize.width, fbSize.height, nc, 0, lc, ld, std::string() });\n"
        "        if (m_profStats && m_profNextS < 128) {\n"
        "          if (!m_profNextS) m_cmd->cmdResetQueryPool(m_profStats, 0, 128);\n"
        "          m_profEntries.back().stat = int32_t(m_profNextS);\n"
        "          m_cmd->cmdBeginQuery(m_profStats, m_profNextS++, 0);\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "    m_cmd->cmdBeginRenderPass(&info,\n"
        "      VK_SUBPASS_CONTENTS_INLINE);\n")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::renderPassUnbindFramebuffer() {\n"
        "    m_cmd->cmdEndRenderPass();\n"
        "  }",
        "  void DxvkContext::renderPassUnbindFramebuffer() {\n"
        "    m_cmd->cmdEndRenderPass();\n"
        "    if (m_profOpenRp >= 0) {\n"
        "      auto& e = m_profEntries[m_profOpenRp];\n"
        "      uint64_t dc = m_cmd->statCounters().getCtr(DxvkStatCounter::CmdDrawCalls);\n"
        "      if (e.stat >= 0) m_cmd->cmdEndQuery(m_profStats, uint32_t(e.stat));\n"
        "      e.draws = uint32_t(dc >= m_profRpStartDraws ? dc - m_profRpStartDraws : 0);\n"
        "      m_profDraws += e.draws;\n"
        "      if (m_state.gp.shaders.fs != nullptr) e.shader = m_state.gp.shaders.fs->debugName();\n"
        "      if (m_profNextQ < 2048) {\n"
        "        e.qEnd = m_profNextQ++;\n"
        "        m_cmd->cmdWriteTimestamp(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_profPool, e.qEnd);\n"
        "      }\n"
        "      m_profOpenRp = -1;\n"
        "    }\n"
        "  }")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::spillRenderPass(bool suspend) {\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n",
        "  void DxvkContext::spillRenderPass(bool suspend) {\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n"
        "      if (m_profFrame && suspend) m_profSpills++;\n")
replace("src/dxvk/dxvk_context.cpp",
        "      m_cmd->cmdDispatch(x, y, z);\n",
        "      uint32_t hpQs = 2048;\n"
        "      if (m_profFrame) {\n"
        "        m_profCs++;\n"
        "        if (m_profSnap && m_profPool && m_profNextQ + 2 <= 2048) {\n"
        "          if (!m_profResetDone) { m_cmd->cmdResetQueryPool(m_profPool, 0, 2048); m_profResetDone = true; }\n"
        "          hpQs = m_profNextQ++;\n"
        "          m_cmd->cmdWriteTimestamp(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_profPool, hpQs);\n"
        "        }\n"
        "      }\n"
        "      m_cmd->cmdDispatch(x, y, z);\n"
        "      if (hpQs < 2048) {\n"
        "        uint32_t hpQe = m_profNextQ++;\n"
        "        m_cmd->cmdWriteTimestamp(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_profPool, hpQe);\n"
        "        const auto& cs = m_state.cp.shaders.cs;\n"
        "        std::string hpImgs;                         // what it writes (w) and reads (r)\n"
        "        if (x * y * z >= 256 && m_state.cp.pipeline != nullptr) for (uint32_t i = 0; i < m_state.cp.pipeline->layout()->bindingCount(); i++) {\n"
        "          const auto& bd = m_state.cp.pipeline->layout()->binding(i);\n"
        "          const auto& iv = m_rc[bd.slot].imageView;\n"
        "          if (iv == nullptr || (bd.type != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE && bd.type != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) || hpImgs.size() > 200) continue;\n"
        "          const auto& ii = iv->imageInfo();\n"
        "          hpImgs += str::format(bd.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ? \" w\" : \" r\", ii.extent.width, \"x\", ii.extent.height, \"x\", std::max(ii.extent.depth, ii.numLayers), \":\", uint32_t(ii.format));\n"
        "        }\n"
        "        m_profEntries.push_back({ 'C', hpQs, hpQe, x, y, z, cs != nullptr ? uint32_t(cs->spirvBytes()) : 0u, 0, 0, (cs != nullptr ? cs->debugName() : std::string()) + hpImgs });\n"
        "      }\n")
replace("src/dxvk/dxvk_context.cpp",
        "      m_cmd->cmdDispatchIndirect(\n"
        "        bufferSlice.handle,\n"
        "        bufferSlice.offset);\n",
        "      uint32_t hpQs = 2048;\n"
        "      if (m_profFrame) {\n"
        "        m_profCs++;\n"
        "        if (m_profSnap && m_profPool && m_profNextQ + 2 <= 2048) {\n"
        "          if (!m_profResetDone) { m_cmd->cmdResetQueryPool(m_profPool, 0, 2048); m_profResetDone = true; }\n"
        "          hpQs = m_profNextQ++;\n"
        "          m_cmd->cmdWriteTimestamp(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_profPool, hpQs);\n"
        "        }\n"
        "      }\n"
        "      m_cmd->cmdDispatchIndirect(\n"
        "        bufferSlice.handle,\n"
        "        bufferSlice.offset);\n"
        "      if (hpQs < 2048) {\n"
        "        uint32_t hpQe = m_profNextQ++;\n"
        "        m_cmd->cmdWriteTimestamp(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_profPool, hpQe);\n"
        "        const auto& cs = m_state.cp.shaders.cs;\n"
        "        m_profEntries.push_back({ 'C', hpQs, hpQe, 0, 0, 0, cs != nullptr ? uint32_t(cs->spirvBytes()) : 0u, 0, 0, cs != nullptr ? cs->debugName() : std::string() });\n"
        "      }\n")
replace("src/dxvk/dxvk_context.cpp",
        "  void DxvkContext::emitRenderTargetReadbackBarrier() {\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n",
        "  void DxvkContext::emitRenderTargetReadbackBarrier() {\n"
        "    if (m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n"
        "      if (m_profFrame) m_profReadback++;\n")

# ---- Every GPU: missing features do not end the game; PC textures on GPUs without them -----------
# (a) A feature DXVK asks for is used when the GPU has it. Mali, PowerVR and older Exynos lack a few (BC textures,
# cull distances, logic operations...): Direct3D 11 was then not offered at all.
t = (args.output / D).read_text()
t, n = re.subn(r"\n( +)enabled\.((?:core\.features|ext\w+|shaderDrawParameters)\.\w+)( +)= VK_TRUE;", r"\n\1enabled.\2\3= supported.\2;", t)
if n < 10:
    raise SystemExit("Patch mismatch: optional features: %d" % n)
(args.output / D).write_text(t)
replace(D, "      enabled.core.features.textureCompressionBC                  = supported.core.features.textureCompressionBC;",
        "      enabled.core.features.textureCompressionBC                  = supported.core.features.textureCompressionBC;\n"
        "      enabled.core.features.textureCompressionETC2                = supported.core.features.textureCompressionETC2;")
# (b) BC textures become ETC2 / EAC ones (hp_bcemu.cpp): the format table, and each place where the game's data arrives.
FM = "src/dxvk/dxvk_format.cpp"
replace(FM, "std::array<DxvkFormatInfo, 152> g_formatInfos", "std::array<DxvkFormatInfo, 162> g_formatInfos")
etc = "".join("    // ETC2 / EAC\n    { %d, VK_IMAGE_ASPECT_COLOR_BIT, %s, VkExtent3D { 4, 4, 1 } },\n" % (
    size, "DxvkFormatFlags(DxvkFormatFlag::BlockCompressed, DxvkFormatFlag::ColorSpaceSrgb)" if srgb else "DxvkFormatFlag::BlockCompressed")
    for size, srgb in ((8, 0), (8, 1), (8, 0), (8, 1), (16, 0), (16, 1), (8, 0), (8, 0), (16, 0), (16, 0)))
replace(FM, "    // VK_FORMAT_G8B8G8R8_422_UNORM_KHR\n", etc + "    // VK_FORMAT_G8B8G8R8_422_UNORM_KHR\n")
replace(FM, "VK_FORMAT_BC7_SRGB_BLOCK            },", "VK_FORMAT_EAC_R11G11_SNORM_BLOCK    },")
FT = "src/dxgi/dxgi_format.cpp"
replace(FT, '#include "dxgi_format.h"\n', '#include "dxgi_format.h"\n#include "hp_bcemu.h"\n')
replace(FT, "    if (!adapter->features().ext4444Formats.formatA4R4G4B4) {",
        "    bcemu::init(adapter->features().core.features.textureCompressionBC);\n"
        "    if (bcemu::on()) {\n"
        "      Logger::warn(\"hp: no BC textures on this GPU: ETC2 / EAC instead\");\n"
        "      for (auto& m : m_dxgiFormats) { m.FormatColor = bcemu::map(m.FormatColor); m.FormatRaw = bcemu::map(m.FormatRaw); }\n"
        "      for (auto& f : m_dxgiFamilies) for (UINT i = 0; i < f.FormatCount; i++) f.Formats[i] = bcemu::map(f.Formats[i]);\n"
        "    }\n\n"
        "    if (!adapter->features().ext4444Formats.formatA4R4G4B4) {")
IN = "src/d3d11/d3d11_initializer.cpp"
replace(IN, '#include "d3d11_device.h"\n', '#include "d3d11_device.h"\n#include "hp_bcemu.h"\n#include <vector>\n')
replace(IN, "              m_context->uploadImage(\n                image, subresourceLayers,\n                pInitialData[id].pSysMem,\n"
        "                pInitialData[id].SysMemPitch,\n                pInitialData[id].SysMemSlicePitch);",
        "              const void* hpData = pInitialData[id].pSysMem;\n"
        "              UINT hpRow = pInitialData[id].SysMemPitch, hpSlice = pInitialData[id].SysMemSlicePitch;\n"
        "              std::vector<uint8_t> hpBlocks;\n"
        "              if (bcemu::on() && bcemu::isBc(packedFormat)) {\n"
        "                VkExtent3D one = { mipLevelExtent.width, mipLevelExtent.height, 1 };\n"
        "                hpBlocks.resize(bcemu::size(packedFormat, mipLevelExtent));\n"
        "                bcemu::convert(packedFormat, hpBlocks.data(), hpData, hpRow, hpSlice, mipLevelExtent);\n"
        "                hpData = hpBlocks.data();\n"
        "                hpSlice = UINT(bcemu::size(packedFormat, one));\n"
        "                hpRow = hpSlice / ((mipLevelExtent.height + 3) / 4);\n"
        "              }\n"
        "              m_context->uploadImage(\n                image, subresourceLayers,\n                hpData, hpRow, hpSlice);")
CT = "src/d3d11/d3d11_context.cpp"
replace(CT, '#include "d3d11_context.h"\n', '#include "d3d11_context.h"\n#include "hp_bcemu.h"\n')
replace(CT, "      util::packImageData(stagingSlice.mapPtr(0),\n        pSrcData, SrcRowPitch, SrcDepthPitch, 0, 0,",
        "      if (bcemu::on() && bcemu::isBc(packedFormat))\n"
        "        bcemu::convert(packedFormat, stagingSlice.mapPtr(0), pSrcData, SrcRowPitch, SrcDepthPitch, extent);\n"
        "      else\n"
        "      util::packImageData(stagingSlice.mapPtr(0),\n        pSrcData, SrcRowPitch, SrcDepthPitch, 0, 0,")
replace(CT, "            VkImageSubresourceLayers dstLayer = { dstAspectMask,\n              pDstLayers->mipLevel, pDstLayers->baseArrayLayer + i, 1 };\n",
        "            VkImageSubresourceLayers dstLayer = { dstAspectMask,\n              pDstLayers->mipLevel, pDstLayers->baseArrayLayer + i, 1 };\n\n"
        "            // a staging texture keeps the game's own blocks: converted on the way into the image\n"
        "            VkFormat hpBc = pSrcTexture->GetPackedFormat();\n"
        "            if (bcemu::on() && bcemu::isBc(hpBc) && bcemu::isBc(pDstTexture->GetPackedFormat())) {\n"
        "              auto layout = pSrcTexture->GetSubresourceLayout(srcAspectMask, srcSubresource);\n"
        "              auto slice = AllocStagingBuffer(bcemu::size(hpBc, dstExtent));\n"
        "              bcemu::convert(hpBc, slice.mapPtr(0),\n"
        "                pSrcTexture->GetMappedBuffer(srcSubresource)->mapPtr(pSrcTexture->ComputeMappedOffset(srcSubresource, j, SrcOffset)),\n"
        "                layout.RowPitch, layout.DepthPitch, dstExtent);\n"
        "              VkImageSubresource sub = { dstLayer.aspectMask, dstLayer.mipLevel, dstLayer.baseArrayLayer };\n"
        "              UpdateImage(pDstTexture, &sub, DstOffset, dstExtent, std::move(slice));\n"
        "              continue;\n"
        "            }\n")
replace(CI, '#include "d3d11_context_imm.h"\n', '#include "d3d11_context_imm.h"\n#include "hp_bcemu.h"\n')
replace(CI, "      UpdateImage(pResource, &subresource, VkOffset3D { 0, 0, 0 },\n        pResource->MipLevelExtent(subresource.mipLevel),",
        "      if (bcemu::on() && bcemu::isBc(pResource->GetPackedFormat())) {\n"
        "        VkExtent3D e = pResource->MipLevelExtent(subresource.mipLevel);\n"
        "        auto layout = pResource->GetSubresourceLayout(aspectMask, Subresource);\n"
        "        auto slice = AllocStagingBuffer(bcemu::size(pResource->GetPackedFormat(), e));\n"
        "        bcemu::convert(pResource->GetPackedFormat(), slice.mapPtr(0), pResource->GetMappedBuffer(Subresource)->mapPtr(0), layout.RowPitch, layout.DepthPitch, e);\n"
        "        UpdateImage(pResource, &subresource, VkOffset3D { 0, 0, 0 }, e, std::move(slice));\n"
        "        return;\n"
        "      }\n"
        "      UpdateImage(pResource, &subresource, VkOffset3D { 0, 0, 0 },\n        pResource->MipLevelExtent(subresource.mipLevel),")

# ---- GPUs without clip / cull distances or wireframe (Mali) -----------------------------------
# DXVK declares both capabilities in every vertex / hull / domain / geometry shader, used or not. A driver without the
# feature may crash on such a shader (seen: Mali-G720, driver 49.1, the first pipeline). Declared only where the GPU has
# them; without them the arrays are left out and wireframe is drawn filled.
DC = "src/dxbc/dxbc_compiler.cpp"
DV = "src/dxvk/dxvk_device.cpp"
replace(DC, "namespace dxvk {\n", "namespace dxvk {\n\n  extern bool g_hpClipDistance, g_hpCullDistance;    // dxvk_device.cpp\n")
replace(DC, "    m_module.enableCapability(spv::CapabilityClipDistance);\n", "    if (g_hpClipDistance) m_module.enableCapability(spv::CapabilityClipDistance);\n", 0)
replace(DC, "    m_module.enableCapability(spv::CapabilityCullDistance);\n", "    if (g_hpCullDistance) m_module.enableCapability(spv::CapabilityCullDistance);\n", 0)
replace(DC, "    if (length == 0)\n      return 0;\n    \n    uint32_t t_f32",
        "    if (length == 0 || !(builtIn == spv::BuiltInClipDistance ? g_hpClipDistance : g_hpCullDistance))\n      return 0;\n    \n    uint32_t t_f32")
replace(DV, "namespace dxvk {\n", "namespace dxvk {\n\n  bool g_hpClipDistance = true, g_hpCullDistance = true;\n")
replace(DV, "    m_submissionQueue   (this) {\n",
        "    m_submissionQueue   (this) {\n    g_hpClipDistance = m_features.core.features.shaderClipDistance;\n    g_hpCullDistance = m_features.core.features.shaderCullDistance;\n")
replace(GC, "    rsInfo.polygonMode            = state.rs.polygonMode();\n",
        "    rsInfo.polygonMode            = state.rs.polygonMode();\n    if (!m_pipeMgr->m_device->features().core.features.fillModeNonSolid)\n      rsInfo.polygonMode          = VK_POLYGON_MODE_FILL;\n")

# Reading a texture on Mali. Every read is followed by "if nothing is bound here, take zero instead", and the condition is a vector
# constant made of a specialization constant. Arm's shader compiler takes that vector for false: every read of two or more
# channels gives zero, while a read of one channel (letters) works. Seen as a black GALVAN with nothing but texts on a
# Mali-G720 (driver 49.1). Known from github.com/brayan6264/dxvk-mali-android (Mali-G77), DXVK-Sarek #36 and leegao's
# bionic-vulkan-wrapper #93. The check is left out there: an empty slot has DXVK's own picture of zeros (dxvk_unbound.cpp).
replace(DC, "  extern bool g_hpClipDistance, g_hpCullDistance;", "  extern bool g_hpNoBoundCheck, g_hpClipDistance, g_hpCullDistance;")
replace(DV, "  bool g_hpClipDistance = true, g_hpCullDistance = true;\n", "  bool g_hpNoBoundCheck = false, g_hpClipDistance = true, g_hpCullDistance = true;\n")
replace(DV, "    g_hpClipDistance = m_features.core.features.shaderClipDistance;\n",
        "    g_hpClipDistance = m_features.core.features.shaderClipDistance;\n"
        "    g_hpNoBoundCheck = m_properties.core.properties.vendorID == 0x13B5;\n"
        "    if (g_hpNoBoundCheck) Logger::info(\"hp: Mali: textures are read without the bound check\");\n")
t2 = (args.output / DC).read_text()
t2, n = re.subn(r"(result|mergedResult)\.id = m_module\.opSelect\(getVectorTypeId\(\1\.type\),\n      emitBuildVector\(bound, result\.type\.ccount\)\.id, result\.id,",
                r"if (g_hpNoBoundCheck) \1.id = result.id;\n    else \1.id = m_module.opSelect(getVectorTypeId(\1.type),\n      emitBuildVector(bound, result.type.ccount).id, result.id,", t2)
if n != 3:
    raise SystemExit("Patch mismatch: bound check: %d" % n)
(args.output / DC).write_text(t2)

# A colour format that this GPU cannot blend into (Mali: 32-bit floats): such a pipeline is not valid, and a mobile driver may
# draw nothing with it. From our Fire Pro app (gfx/patches/10_adreno_perf.patch), which runs on a Mali-G720.
replace(GC, "      if ((m_fsOut & (1 << i)) == 0)\n        omBlendAttachments[i].colorWriteMask = 0;\n",
        "      if ((m_fsOut & (1 << i)) == 0)\n        omBlendAttachments[i].colorWriteMask = 0;\n\n"
        "      const VkFormat hpFormat = passFormat.color[i].format;\n"
        "      if (omBlendAttachments[i].blendEnable && hpFormat != VK_FORMAT_UNDEFINED\n"
        "       && !(m_pipeMgr->m_device->adapter()->formatProperties(hpFormat).optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) {\n"
        "        static std::atomic<uint32_t> told{0};\n"
        "        if (told++ < 4) Logger::warn(str::format(\"hp: this GPU cannot blend into \", hpFormat, \": drawn without\"));\n"
        "        omBlendAttachments[i].blendEnable = VK_FALSE;\n"
        "      }\n")
replace(GC, '#include "dxvk_graphics.h"\n', '#include "dxvk_graphics.h"\n#include <atomic>\n')

# The screen's buffers with 8 bits a colour on Mali, as in Fire Pro there. (Unreal asks for 10; Android's compositor on a MediaTek
# phone is one more thing between such a picture and the screen, and nobody sees the difference at this size.)
replace("src/d3d11/d3d11_swapchain.cpp", "    uint32_t n = 0;\n\n    switch (Format) {\n",
        "    uint32_t n = 0;\n\n"
        "    if (Format == DXGI_FORMAT_R10G10B10A2_UNORM && m_device->adapter()->deviceProperties().vendorID == 0x13B5)\n"
        "      Format = DXGI_FORMAT_R8G8B8A8_UNORM;\n\n"
        "    switch (Format) {\n")

# ---- a graphics driver that has stopped for good ----------------------------------------------
QU = "src/dxvk/dxvk_queue.cpp"
replace(QU, "namespace dxvk {\n", "extern \"C\" void hp_gpu_lost(void);      // android/native/android_main.c\n\nnamespace dxvk {\n")
replace(QU, "        Logger::err(str::format(\"DxvkSubmissionQueue: Command submission failed: \", status));\n",
        "        Logger::err(str::format(\"DxvkSubmissionQueue: Command submission failed: \", status));\n"
        "        if (status == VK_ERROR_DEVICE_LOST) hp_gpu_lost();\n")
replace(QU, "        Logger::err(str::format(\"DxvkSubmissionQueue: Failed to sync fence: \", status));\n",
        "        Logger::err(str::format(\"DxvkSubmissionQueue: Failed to sync fence: \", status));\n"
        "        if (status == VK_ERROR_DEVICE_LOST) hp_gpu_lost();\n")

# ---- one line of numbers every 10 s: is it the GPU or the CPU, and how much is drawn ----
replace("src/d3d11/d3d11_swapchain.cpp",
        "    immediateContext->HpProfEndFrame();\n    immediateContext->Flush();\n",
        "    immediateContext->HpProfEndFrame();\n    immediateContext->Flush();\n    hpFrameStats(m_device.ptr());\n")
replace("src/d3d11/d3d11_swapchain.cpp",
        "  HRESULT D3D11SwapChain::PresentImage(UINT SyncInterval) {\n",
        "  extern std::atomic<int> g_hpBigCs;\n  std::string hpBigCsMark();\n}\n"
        "extern \"C\" void gpu_kgsl_busy(int busy);     /* runtime/src/gpu_boost.c */\n"
        "extern \"C\" void usf_picture_load(int busy, int draws) __attribute__((weak));     /* runtime/src/game_unlock.c */\n"
        "namespace dxvk {\n\n"
        "  static void hpFrameStats(DxvkDevice* dev) {\n"
        "    static auto t0 = dxvk::high_resolution_clock::now();\n"
        "    static DxvkStatCounters old = dev->getStatCounters();\n"
        "    static uint32_t frames = 0;\n"
        "    frames++;\n"
        "    auto t = dxvk::high_resolution_clock::now();\n"
        "    int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(t - t0).count();\n"
        "    static auto t2 = t0;                    /* and every 2 s: how busy, how many things in a picture */\n"
        "    static DxvkStatCounters old2 = old;\n"
        "    static uint32_t frames2 = 0;\n"
        "    frames2++;\n"
        "    int64_t us2 = std::chrono::duration_cast<std::chrono::microseconds>(t - t2).count();\n"
        "    if (us2 >= 2000000) {\n"
        "      DxvkStatCounters now2 = dev->getStatCounters(), d2 = now2.diff(old2);\n"
        "      if (usf_picture_load) usf_picture_load(int(100 - std::min<int64_t>(int64_t(d2.getCtr(DxvkStatCounter::GpuIdleTicks)) * 100 / us2, 100)),\n"
        "        int(d2.getCtr(DxvkStatCounter::CmdDrawCalls) / frames2));\n"
        "      old2 = now2; t2 = t; frames2 = 0;\n"
        "    }\n"
        "    if (us < 10000000) return;\n"
        "    static bool marked = false;             /* a whole 10 s with the big shaders: the driver can do them */\n"
        "    if (g_hpBigCs == 1) { if (marked) { remove(hpBigCsMark().c_str()); g_hpBigCs = 2; } marked = true; }\n"
        "    DxvkStatCounters now = dev->getStatCounters(), d = now.diff(old);\n"
        "    auto per = [&] (DxvkStatCounter c) { return uint32_t(d.getCtr(c) / frames); };\n"
        "    int64_t idle = int64_t(d.getCtr(DxvkStatCounter::GpuIdleTicks));\n"
        "    Logger::warn(str::format(\"prof: \", frames * 10000000ull / us / 10, \".\", frames * 10000000ull / us % 10, \" fps, GPU busy \",\n"
        "      100 - std::min<int64_t>(idle * 100 / us, 100), \"%, per frame: \", per(DxvkStatCounter::CmdDrawCalls), \" draws, \",\n"
        "      per(DxvkStatCounter::CmdDispatchCalls), \" dispatches, \", per(DxvkStatCounter::CmdRenderPassCount), \" passes, \",\n"
        "      per(DxvkStatCounter::QueueSubmitCount), \" submits; pipelines \", now.getCtr(DxvkStatCounter::PipeCountGraphics), \" + \",\n"
        "      now.getCtr(DxvkStatCounter::PipeCountCompute), now.getCtr(DxvkStatCounter::PipeCompilerBusy) ? \", compiling\" : \"\"));\n"
        "    gpu_kgsl_busy(int(100 - std::min<int64_t>(idle * 100 / us, 100)));\n"
        "    old = now; t0 = t; frames = 0;\n"
        "  }\n\n\n"
        "  HRESULT D3D11SwapChain::PresentImage(UINT SyncInterval) {\n")

# ---- Why a picture is late (runtime/src/hitch.c), and names for DXVK's threads (all were called like the thread that made them) ---
shutil.copy2(here / "hp_late.h", args.output / "src/util/hp_late.h")
for f, inc in (("src/d3d11/d3d11_context_imm.cpp", '#include "d3d11_context_imm.h"\n'), ("src/d3d11/d3d11_swapchain.cpp", '#include "d3d11_swapchain.h"\n'),
               ("src/d3d11/d3d11_shader.cpp", '#include "d3d11_shader.h"\n'), ("src/dxvk/dxvk_memory.cpp", '#include "dxvk_memory.h"\n'),
               ("src/dxvk/dxvk_context.cpp", '#include "dxvk_context.h"\n')):
    replace(f, inc, inc + '#include "../util/hp_late.h"\n')
replace("src/d3d11/d3d11_context_imm.cpp",
        "    // Determine access type to wait for based on map mode\n    DxvkAccess access = MapType == D3D11_MAP_READ\n",
        "    HpLate late(HpLate::Data);\n    // Determine access type to wait for based on map mode\n    DxvkAccess access = MapType == D3D11_MAP_READ\n")
replace("src/d3d11/d3d11_context_imm.cpp",
        "    HRESULT hr = query->GetData(pData, GetDataFlags);\n",
        "    HRESULT hr = query->GetData(pData, GetDataFlags);\n"
        "    // (asked again and again until the answer is there: from the first \"not yet\" to the answer)\n"
        "    // Only without a pause between the questions: one asked once a picture holds nobody up.\n"
        "    static thread_local uint64_t hpSince = 0, hpLast = 0;\n"
        "    if (hitch_add && (hr == S_FALSE || hpSince)) {\n"
        "      const uint64_t t = w64_now_ns();\n"
        "      if (t - hpLast > 3000000) hpSince = 0;\n"
        "      if (hr != S_FALSE) { if (hpSince) hitch_add(HpLate::Hidden, hpSince); hpSince = 0; }\n"
        "      else if (!hpSince) hpSince = t;\n"
        "      hpLast = t;\n"
        "    }\n")
replace(SW, "    // Wait for the sync event so that we respect the maximum frame latency\n",
        "    HpLate late(HpLate::Chip);\n    // Wait for the sync event so that we respect the maximum frame latency\n")
replace(SW, "    // Recreate swap chain if the previous present call failed\n",
        "    HpLate late(HpLate::Chip);\n    // Recreate swap chain if the previous present call failed\n")
replace("src/d3d11/d3d11_shader.cpp", "    const std::string name = pShaderKey->toString();\n",
        "    HpLate late(HpLate::Shader);\n    const std::string name = pShaderKey->toString();\n")
replace("src/dxvk/dxvk_memory.cpp", "    VkMemoryPriorityAllocateInfoEXT prio;\n", "    HpLate late(HpLate::Memory);\n    VkMemoryPriorityAllocateInfoEXT prio;\n")
replace("src/util/platform/util_env_linux.cpp", "  void setThreadName(const std::string& name) {\n  }\n",
        "  void setThreadName(const std::string& name) {\n    ::pthread_setname_np(::pthread_self(), name.substr(0, 15).c_str());\n  }\n")
replace("src/util/platform/util_env_linux.cpp", '#include "util_env.h"\n', '#include "util_env.h"\n#include <pthread.h>\n')

# ---- Is a film on the screen? (runtime/src/film.c) ---
replace("src/d3d11/d3d11_context.cpp", '#include "d3d11_context.h"\n', '#include "d3d11_context.h"\nextern "C" { extern volatile int film_w, film_h; void film_seen(void); }\n')
replace("src/d3d11/d3d11_context.cpp",
        "      auto resView = static_cast<D3D11ShaderResourceView*>(ppResources[i]);\n      \n      if (Bindings.views[StartSlot + i] != resView) {\n",
        "      auto resView = static_cast<D3D11ShaderResourceView*>(ppResources[i]);\n      \n"
        "      if (ShaderStage == DxbcProgramType::PixelShader && unlikely(film_w) && resView) {\n"
        "        auto hpView = resView->GetImageView();\n"
        "        if (hpView != nullptr && int(hpView->imageInfo().extent.width) == film_w && int(hpView->imageInfo().extent.height) == film_h) film_seen();\n"
        "      }\n"
        "      if (Bindings.views[StartSlot + i] != resView) {\n")

# ---- Where the chip was when the driver stopped (hp_trace.cpp) ---
shutil.copy2(here / "hp_trace.h", args.output / "src/dxvk/hp_trace.h")
CX = "src/dxvk/dxvk_context.cpp"
replace("src/dxvk/dxvk_cmdlist.h", "    void cmdWriteTimestamp(\n", "    VkCommandBuffer hpExec() const { return m_execBuffer; }\n\n    void cmdWriteTimestamp(\n")
replace("src/dxvk/dxvk_context.h", "    int32_t m_profOpenRp = -1;\n", "    int32_t m_profOpenRp = -1;\n    uint32_t m_hpTraceRp = 0;\n    uint64_t m_hpTraceDraws = 0;\n")
replace(CX, '#include "../util/hp_late.h"\n', '#include "../util/hp_late.h"\n#include "hp_trace.h"\n')
replace(CX, "    m_cmd->cmdBeginRenderPass(&info,\n      VK_SUBPASS_CONTENTS_INLINE);\n",
        "    m_hpTraceRp = hpTraceBegin(m_device.ptr(), m_cmd->hpExec(), 'G', fbSize.width, fbSize.height, framebuffer->numAttachments());\n"
        "    m_hpTraceDraws = m_cmd->statCounters().getCtr(DxvkStatCounter::CmdDrawCalls);\n"
        "    m_cmd->cmdBeginRenderPass(&info,\n      VK_SUBPASS_CONTENTS_INLINE);\n")
replace(CX, "  void DxvkContext::renderPassUnbindFramebuffer() {\n    m_cmd->cmdEndRenderPass();\n",
        "  void DxvkContext::renderPassUnbindFramebuffer() {\n    m_cmd->cmdEndRenderPass();\n"
        "    if (m_hpTraceRp) {\n"
        "      const auto& vs = m_state.gp.shaders.vs; const auto& fs = m_state.gp.shaders.fs;\n"
        "      hpTraceEnd(m_device.ptr(), m_cmd->hpExec(), m_hpTraceRp, vs != nullptr ? vs->debugName() : std::string(), fs != nullptr ? fs->debugName() : std::string(),\n"
        "        uint32_t(m_cmd->statCounters().getCtr(DxvkStatCounter::CmdDrawCalls) - m_hpTraceDraws));\n"
        "      m_hpTraceRp = 0;\n"
        "    }\n")
for call, kind, size in (("      m_cmd->cmdDispatch(x, y, z);\n", "C", "x, y, z"),
                         ("      m_cmd->cmdDispatchIndirect(\n        bufferSlice.handle,\n        bufferSlice.offset);\n", "I", "0, 0, 0")):
    replace(CX, call,
        "      const uint32_t hpT = hpTraceBegin(m_device.ptr(), m_cmd->hpExec(), '" + kind + "', " + size + ");\n" + call +
        "      hpTraceEnd(m_device.ptr(), m_cmd->hpExec(), hpT, m_state.cp.shaders.cs != nullptr ? m_state.cp.shaders.cs->debugName() : std::string(), std::string(), 0);\n")

# ---- Descriptor pools of 512 sets, not 2048 ---
# A pool is reset for every command list (about 8 a picture here), and some drivers clean its whole memory each time, however
# little of it was used (found by FF7Recomp, github.com/bhuiyah/ff7-recomp-android, on Adreno's own driver: 23 % of the
# process with pools of 10240 sets, 6 % with 1024). A command list that needs more takes a second pool, as before.
replace("src/dxvk/dxvk_descriptor.cpp", "constexpr uint32_t MaxSets = 2048;", "constexpr uint32_t MaxSets = 512;")

# ---- A black screen: which step is the first black one? (hp_look.cpp) ---
shutil.copy2(here / "hp_look.h", args.output / "src/d3d11/hp_look.h")
IM = "src/d3d11/d3d11_context_imm.cpp"
replace(IM, '#include "d3d11_context_imm.h"\n', '#include "d3d11_context_imm.h"\n#include "hp_look.h"\n')
for args_ in ("          UINT                              NumViews,\n"
              "          ID3D11RenderTargetView* const*    ppRenderTargetViews,\n"
              "          ID3D11DepthStencilView*           pDepthStencilView) {\n",
              "    const UINT*                             pUAVInitialCounts) {\n"):
    replace(IM, args_ + "    if (int m = hp_rp_mode())", args_ + "    if (unlikely(hp_look_on)) hp_look_step(this);\n    if (int m = hp_rp_mode())")

# ---- Sharper picture: FSR 1's RCAS (AMD FidelityFX Super Resolution 1.0, MIT licence) on the way to the screen ---
# The game's finished picture goes 1:1 into the swap chain (or frame generation's input) through the blitter's copy shader.
# With W64_SHARP=1 the copy is RCAS instead: 5 reads, edges get their contrast back after Unreal's own upscale from the
# render scale, without the halos of a plain sharpen (the lobe is limited by the neighbours' min and max). Less than a tenth of
# a millisecond at 720p. The full FSR 1 (EASU) would mean a swap chain at the screen's size, and frame generation on 2 to 3
# times the pixels: more heat, so not here. Android's compositor still scales the surface to the screen.
(args.output / "src/dxvk/shaders/dxvk_present_frag_sharp.frag").write_text("""#version 450
// FSR 1 RCAS, after ffx_fsr1.h (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT licence), for 1:1 presents.
layout(constant_id = 1) const bool s_gamma_bound = true;

layout(binding = 0) uniform sampler2D s_image;
layout(binding = 1) uniform sampler1D s_gamma;

layout(location = 0) out vec4 o_color;

layout(push_constant)
uniform present_info_t {
  ivec2 src_offset;
  ivec2 dst_offset;
  vec4  style;                                 // the mod menu's look: 0 or comic, brightness, strength of the colours, warm (+) or cold (-)
};

vec3 look(vec3 c, vec3 b, vec3 d, vec3 f, vec3 h) {
  const vec3 EYE = vec3(0.299, 0.587, 0.114);
  if (style.x > 0.5) {                         // comic: few steps of light, dark lines where the picture changes
    float y = dot(c, EYE);
    float s = (floor(y * 5.0) + smoothstep(0.35, 0.65, fract(y * 5.0)) + 0.35) / 5.0;
    c *= s / max(y, 0.02);
    float line = abs(dot(d - f, EYE)) + abs(dot(b - h, EYE));
    c *= 1.0 - 0.85 * smoothstep(0.10, 0.28, line);
  }
  c = mix(vec3(dot(c, EYE)), c, style.z) * style.y;
  c *= vec3(1.0 + 0.16 * style.w, 1.0 + 0.03 * style.w, 1.0 - 0.18 * style.w);
  return clamp(c, 0.0, 1.0);
}

const float SHARPNESS  = 0.25;                 // stops: 0 is the strongest (FSR's default 0.2)
const float RCAS_LIMIT = 0.25 - 1.0 / 16.0;

vec3 at(ivec2 p, ivec2 hi) { return texelFetch(s_image, clamp(p, ivec2(0), hi), 0).rgb; }

void main() {
  ivec2 p  = ivec2(gl_FragCoord.xy) + src_offset - dst_offset;
  ivec2 hi = textureSize(s_image, 0) - 1;
  vec3 b = at(p + ivec2( 0, -1), hi);
  vec3 d = at(p + ivec2(-1,  0), hi);
  vec3 e = at(p, hi);
  vec3 f = at(p + ivec2( 1,  0), hi);
  vec3 h = at(p + ivec2( 0,  1), hi);
  vec3 mn4 = min(min(b, d), min(f, h));
  vec3 mx4 = max(max(b, d), max(f, h));
  vec3 hitMin = mn4 / max(4.0 * mx4, vec3(1.0 / 4096.0));
  vec3 hitMax = (1.0 - mx4) / min(4.0 * mn4 - 4.0, vec3(-1.0 / 4096.0));
  vec3 lobeRGB = max(-hitMin, hitMax);
  float lobe = max(-RCAS_LIMIT, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * exp2(-SHARPNESS);
  vec3 c = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
  c = clamp(c, min(mn4, e), max(mx4, e));
  if (style != vec4(0.0, 1.0, 1.0, 0.0)) c = look(c, b, d, f, h);
  o_color = vec4(c, 1.0);

  if (s_gamma_bound) {
    o_color = vec4(
      texture(s_gamma, o_color.r).r,
      texture(s_gamma, o_color.g).g,
      texture(s_gamma, o_color.b).b,
      1.0f);
  }
}
""")
BL = "src/dxvk/dxvk_swapchain_blitter.cpp"
replace(BL, "#include <dxvk_present_frag.h>\n", "#include <dxvk_present_frag.h>\n#include <dxvk_present_frag_sharp.h>\n#include <cstdlib>\n"
        "extern \"C\" volatile float usf_style[4] __attribute__((weak));     /* runtime/src/game_unlock.c: the mod menu's look */\n")
replace("src/dxvk/dxvk_swapchain_blitter.h", "        VkOffset2D dstOffset;\n      };\n", "        VkOffset2D dstOffset;\n      };\n      float style[4] = { 0.0f, 1.0f, 1.0f, 0.0f };\n")
replace(BL, "    ctx->pushConstants(0, sizeof(args), &args);\n", "    if (usf_style) for (int i = 0; i < 4; i++) args.style[i] = usf_style[i];\n    ctx->pushConstants(0, sizeof(args), &args);\n")
replace(BL, "      this->draw(ctx, sameSize ? m_fsCopy : m_fsBlit,",
        "      static const bool sharp = [] { const char* v = std::getenv(\"W64_SHARP\"); return v && *v == '1'; }();\n"
        "      this->draw(ctx, sameSize ? (sharp ? m_fsSharp : m_fsCopy) : m_fsBlit,")
replace(BL, "    const SpirvCodeBuffer fsCodeCopy(dxvk_present_frag);\n",
        "    const SpirvCodeBuffer fsCodeCopy(dxvk_present_frag);\n    const SpirvCodeBuffer fsCodeSharp(dxvk_present_frag_sharp);\n")
replace(BL, "    m_fsResolve = m_device->createShader(\n",
        "    m_fsSharp = m_device->createShader(\n"
        "      VK_SHADER_STAGE_FRAGMENT_BIT,\n"
        "      fsResourceSlots.size(),\n"
        "      fsResourceSlots.data(),\n"
        "      { 0u, 1u, 0u, sizeof(PresenterArgs) },\n"
        "      fsCodeSharp);\n\n"
        "    m_fsResolve = m_device->createShader(\n")
replace("src/dxvk/dxvk_swapchain_blitter.h", "    Rc<DxvkShader>      m_fsCopy;\n", "    Rc<DxvkShader>      m_fsCopy;\n    Rc<DxvkShader>      m_fsSharp;\n")

(args.output / "version.h").write_text('#define DXVK_VERSION "native-1.9.2b-re2-android"\n')
(args.output / "PINNED_REVISION").write_text(PIN + "\n")
(args.output / "PREPARE_SHA256").write_text(hashlib.sha256(pathlib.Path(__file__).read_bytes()).hexdigest() + "\n")
print("Prepared DXVK", PIN, "->", args.output)
