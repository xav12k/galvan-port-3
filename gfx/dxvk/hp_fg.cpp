// hp_fg.cpp - frame generation for GALVAN on Android: Bloodframe (libbloodframe.so, github.com/ducvd89/bloodframe, MIT) makes one
// picture between each two of the game's, and both are shown at an even pace.
//
//   The game's picture n is drawn into real[n % 4] and copied into the library's input n % 2 (hardware buffers that both Vulkan
//   devices see). Right after that work is submitted, the library's is submitted too: it waits for ours on the graphics chip, and
//   our picture n + 1 waits there for the library's, whose input it overwrites. Nothing waits on the processor.
//   Two contexts take turns making the picture between, so that one is still on the screen while the next is being made; both
//   see every picture of the game.
//   A thread of its own shows them: the made one when it is finished, the game's half a picture later. It hands the buffers to
//   Android's compositor in a layer above the game's surface (no swap chain, no further copy).
//
// W64_FG=1 turns it on, W64_FG_MODEL is the folder of the MAKO-FG model, W64_FG_DLL a Lossless.dll of the player's own.
// W64_FG_TWICE=1: from 60 to 120 pictures a second instead of 30 to 60.
#include "src/dxvk/dxvk_device.h"
#include "src/dxvk/dxvk_context.h"
#include "src/dxvk/dxvk_swapchain_blitter.h"
#include "src/d3d11/hp_fg.h"

#ifndef __ANDROID__
namespace dxvk { HpFrameGen* hpFrameGen(const Rc<DxvkDevice>&, VkExtent2D) { return nullptr; } }
#else
#include <android/api-level.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <android/surface_control.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <linux/sync_file.h>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include "bb_lsfg.h"

extern "C" void w64_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
extern "C" uint64_t hp_wsi_surface_gen(void);
extern "C" ANativeWindow* hp_wsi_window_ref(int32_t* w, int32_t* h);      // acquired; the size on the screen
extern "C" void hp_wsi_get_screen(uint32_t* w, uint32_t* h);              // the size of the window's buffers
extern "C" void* hp_vk_entry(void);
extern "C" volatile int usf_fg_pause;                      // runtime/src/steady.c: the chip has no time for made pictures
extern "C" int film_covers(void);                          // runtime/src/film.c
static std::atomic<uint64_t> g_made{0};
extern "C" uint64_t hp_fg_made(void) { return g_made.load(std::memory_order_relaxed); }

namespace {
int64_t now_ns() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec; }
void sleep_until(int64_t ns) {
    timespec t{ time_t(ns / 1000000000), long(ns % 1000000000) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) { }
}
/// Both sync files as one; takes both.
int merged(int a, int b) {
    if (a < 0) return b;
    if (b < 0) return a;
    sync_merge_data m{};
    std::strcpy(m.name, "fg");
    m.fd2 = b;
    int r = ioctl(a, SYNC_IOC_MERGE, &m);
    if (r < 0) { pollfd p{ a, POLLIN, 0 }; poll(&p, 1, 100); close(a); return b; }
    close(a); close(b);
    return m.fence;
}
struct Lib {
    decltype(&bb_lsfg_init_v2) init;
    decltype(&bb_lsfg_create_context) create;
    decltype(&bb_lsfg_present) present;
    decltype(&bb_lsfg_shader_set) set;
    decltype(&bb_lsfg_diagnostics) diag;
};
}

namespace dxvk {
class FrameGen : public HpFrameGen {
    static constexpr uint32_t N = 4;
    struct Shared { AHardwareBuffer* ahb = nullptr; Rc<DxvkImage> image; Rc<DxvkImageView> view; bool fresh = true; };
    struct Job { int64_t at; AHardwareBuffer* made; int madeFd; AHardwareBuffer* real; int realFd; };

    Rc<DxvkDevice> m_dev;
    VkExtent2D m_size;
    Lib m_lib{};
    Shared m_real[N], m_in[2];
    AHardwareBuffer* m_out[2] = { };
    int m_ctx[2] = { -1, -1 };
    VkSemaphore m_wait[N] = { }, m_done[N] = { };
    uint64_t m_n = 0, m_presented = 0;
    std::atomic<bool> m_dead{false};
    std::atomic<int64_t> m_rest{0};                      // until then only the game's own pictures

    PFN_vkGetSemaphoreFdKHR m_getFd = nullptr;
    PFN_vkImportSemaphoreFdKHR m_importFd = nullptr;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID m_ahbProps = nullptr;

    std::mutex m_mu;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;

public:
    FrameGen(const Rc<DxvkDevice>& dev, VkExtent2D size) : m_dev(dev), m_size(size) { }

    bool dead() const { return m_dead.load(std::memory_order_acquire); }
    VkExtent2D size() const { return m_size; }

    bool start() {
        auto vk = m_dev->vkd();
        m_getFd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(vk->sym("vkGetSemaphoreFdKHR"));
        m_importFd = reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vk->sym("vkImportSemaphoreFdKHR"));
        m_ahbProps = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(vk->sym("vkGetAndroidHardwareBufferPropertiesANDROID"));
        if (!m_getFd || !m_importFd || !m_ahbProps) { w64_log("[fg] this graphics driver cannot share pictures (%d %d %d)", !!m_getFd, !!m_importFd, !!m_ahbProps); return false; }
        void* h = dlopen("libbloodframe.so", RTLD_NOW | RTLD_LOCAL);
        if (!h) { w64_log("[fg] %s", dlerror()); return false; }
        m_lib.init = reinterpret_cast<decltype(m_lib.init)>(dlsym(h, "bb_lsfg_init_v2"));
        m_lib.create = reinterpret_cast<decltype(m_lib.create)>(dlsym(h, "bb_lsfg_create_context"));
        m_lib.present = reinterpret_cast<decltype(m_lib.present)>(dlsym(h, "bb_lsfg_present"));
        m_lib.set = reinterpret_cast<decltype(m_lib.set)>(dlsym(h, "bb_lsfg_shader_set"));
        m_lib.diag = reinterpret_cast<decltype(m_lib.diag)>(dlsym(h, "bb_lsfg_diagnostics"));
        if (!m_lib.init || !m_lib.create || !m_lib.present) { w64_log("[fg] libbloodframe.so is another version"); return false; }

        VkPhysicalDeviceIDProperties id{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
        VkPhysicalDeviceProperties2 props{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id };
        m_dev->adapter()->vki()->vkGetPhysicalDeviceProperties2(m_dev->adapter()->handle(), &props);

        const char* dll = getenv("W64_FG_DLL");
        const char* model = getenv("W64_FG_MODEL");
        BbLsfgInfo info{};
        char err[512] = "";
        bool ok = false;
        for (int mako = dll && *dll ? 0 : 1; mako < 2 && !ok; mako++) {
            BbLsfgConfigV2 c{};
            c.struct_size = sizeof c;
            c.version = BB_LSFG_CONFIG_VERSION;
            c.backend = mako ? BB_LSFG_BACKEND_MAKO_EXPERIMENTAL : BB_LSFG_BACKEND_LSFG;
            c.config.vk_get_instance_proc_addr = hp_vk_entry();
            c.config.dll_path = mako ? nullptr : dll;
            std::memcpy(c.config.device_uuid, id.deviceUUID, 16);
            std::memcpy(c.config.driver_uuid, id.driverUUID, 16);
            const char* twice = getenv("W64_FG_TWICE");
            c.config.flow_scale = twice && *twice == '1' ? 0.5f : 0.6f;   // 60 to 120: half the time for it, and half the movement
            c.config.performance = 1;
            c.config.generation_count = 1;
            c.config.shared_format = VK_FORMAT_R8G8B8A8_UNORM;
            c.config.fp16 = 1;
            c.model_path = model;
            ok = m_lib.init(&c, &info, err, sizeof err) == 0;
            w64_log("[fg] %s: %s", mako ? "MAKO-FG" : "Lossless Scaling", ok ? "started" : err);
        }
        if (!ok) return false;

        const uint64_t show = AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
        const uint64_t use = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
        for (auto& s : m_real) if (!shared(s, use | show)) return false;
        for (auto& s : m_in) if (!shared(s, info.input_ahb_usage)) return false;
        for (auto& o : m_out) if (!buffer(o, info.output_ahb_usage | show)) return false;
        for (int i = 0; i < 2; i++) {
            m_ctx[i] = m_lib.create(m_in[0].ahb, m_in[1].ahb, &m_out[i], 1, m_size.width, m_size.height, VK_FORMAT_R8G8B8A8_UNORM, err, sizeof err);
            if (m_ctx[i] < 0) { w64_log("[fg] context: %s", err); return false; }
        }
        for (uint32_t i = 0; i < N; i++) {
            VkExportSemaphoreCreateInfo ex{ VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, nullptr, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT };
            VkSemaphoreCreateInfo si{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            if (vk->vkCreateSemaphore(vk->device(), &si, nullptr, &m_wait[i]) != VK_SUCCESS) return false;
            si.pNext = &ex;
            if (vk->vkCreateSemaphore(vk->device(), &si, nullptr, &m_done[i]) != VK_SUCCESS) return false;
        }
        char line[600] = "";
        if (m_lib.set) { m_lib.set(line, sizeof line); w64_log("[fg] %s", line); }
        if (m_lib.diag) { m_lib.diag(line, sizeof line); w64_log("[fg] %s", line); }
        w64_log("[fg] ready: %ux%u, sync files %d, copies %d %d", m_size.width, m_size.height, info.sync_fd_ok, info.input_copy, info.output_copy);
        std::thread([this] { show_loop(); }).detach();
        return true;
    }

    void record(DxvkContext* ctx, DxvkSwapchainBlitter* blitter, const Rc<DxvkImageView>& src) override {
        Shared& real = m_real[m_n % N];
        Shared& in = m_in[m_n % 2];
        for (Shared* s : { &real, &in }) if (s->fresh) {
            ctx->initImage(s->image, VkImageSubresourceRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }, VK_IMAGE_LAYOUT_UNDEFINED);
            s->fresh = false;
        }
        blitter->presentImage(ctx, real.view, VkRect2D(), src, VkRect2D());
        const VkImageSubresourceLayers l{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        ctx->copyImage(in.image, l, VkOffset3D{ 0, 0, 0 }, real.image, l, VkOffset3D{ 0, 0, 0 }, VkExtent3D{ m_size.width, m_size.height, 1 });
        m_n++;
    }
    VkSemaphore waitFor() const override { return m_n > 1 ? m_wait[(m_n - 1) % N] : VK_NULL_HANDLE; }
    VkSemaphore done() const override { return m_done[(m_n - 1) % N]; }

    VkResult present() override {
        const uint64_t n = m_presented++;
        auto vk = m_dev->vkd();
        int fd = -1;
        VkSemaphoreGetFdInfoKHR gi{ VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr, m_done[n % N], VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT };
        VkResult r = m_getFd(vk->device(), &gi, &fd);
        if (r != VK_SUCCESS) { fail("no sync file", r); fd = -1; }

        int batch = -1, madeFd = -1;
        bool made = false;
        for (int k = 0; k < 2 && !dead(); k++) {
            const int c = int(n + k) & 1;                 // the one whose turn it is first
            const uint32_t want = k == 0 && n > 0 && !usf_fg_pause && !film_covers() && now_ns() > m_rest.load(std::memory_order_relaxed) ? 1 : 0;   // (none between the pictures of a film)
            BbLsfgPresent p{ { -1, -1, -1 }, -1, 0 };
            char err[300] = "";
            if (m_lib.present(m_ctx[c], fd >= 0 ? dup(fd) : -1, want, &p, err, sizeof err) != 0) { w64_log("[fg] %s", err); fail("present", 0); break; }
            batch = merged(batch, p.batch_complete_fd);
            if (want) { made = true; madeFd = p.out_ready_fd[0]; }
            else if (p.out_ready_fd[0] >= 0) close(p.out_ready_fd[0]);
        }
        // The next picture waits for the library; also when something failed, or it would wait for ever.
        VkImportSemaphoreFdInfoKHR ii{ VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, nullptr, m_wait[(n + 1) % N],
            VK_SEMAPHORE_IMPORT_TEMPORARY_BIT, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, batch };
        r = m_importFd(vk->device(), &ii);
        if (r != VK_SUCCESS) {
            if (batch >= 0) close(batch);
            VkSubmitInfo s{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
            s.signalSemaphoreCount = 1;
            s.pSignalSemaphores = &m_wait[(n + 1) % N];
            vk->vkQueueSubmit(m_dev->queues().graphics.queueHandle, 1, &s, VK_NULL_HANDLE);
            fail("import", r);
        }
        {
            std::lock_guard<std::mutex> l(m_mu);
            m_jobs.push_back({ now_ns(), made ? m_out[n & 1] : nullptr, madeFd, m_real[n % N].ahb, fd });
        }
        m_cv.notify_one();
        return VK_SUCCESS;
    }

private:
    void fail(const char* what, int r) {
        if (!m_dead.exchange(true)) w64_log("[fg] %s (%d): frame generation is off now", what, r);
    }

    bool buffer(AHardwareBuffer*& b, uint64_t usage) {
        AHardwareBuffer_Desc d{};
        d.width = m_size.width; d.height = m_size.height; d.layers = 1;
        d.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        d.usage = usage;
        int r = AHardwareBuffer_allocate(&d, &b);
        if (r) w64_log("[fg] no buffer of %ux%u, usage %#llx: %d", d.width, d.height, (unsigned long long)usage, r);
        return r == 0;
    }

    bool shared(Shared& s, uint64_t usage) {
        if (!buffer(s.ahb, usage)) return false;
        auto vk = m_dev->vkd();
        VkAndroidHardwareBufferFormatPropertiesANDROID fp{ VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID };
        VkAndroidHardwareBufferPropertiesANDROID ap{ VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, &fp };
        VkResult r = m_ahbProps(vk->device(), s.ahb, &ap);
        if (r != VK_SUCCESS || !ap.memoryTypeBits) { w64_log("[fg] buffer properties: %d", r); return false; }

        DxvkImageCreateInfo ci;
        ci.type = VK_IMAGE_TYPE_2D;
        ci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ci.flags = 0;
        ci.sampleCount = VK_SAMPLE_COUNT_1_BIT;
        ci.extent = { m_size.width, m_size.height, 1 };
        ci.numLayers = 1;
        ci.mipLevels = 1;
        ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        ci.access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.layout = VK_IMAGE_LAYOUT_GENERAL;
        ci.shared = VK_TRUE;

        VkExternalMemoryImageCreateInfo ei{ VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID };
        VkImageCreateInfo ii{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ei };
        ii.imageType = ci.type;
        ii.format = ci.format;
        ii.extent = ci.extent;
        ii.mipLevels = ii.arrayLayers = 1;
        ii.samples = ci.sampleCount;
        ii.tiling = ci.tiling;
        ii.usage = ci.usage;
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkImage image = VK_NULL_HANDLE;
        if ((r = vk->vkCreateImage(vk->device(), &ii, nullptr, &image)) != VK_SUCCESS) { w64_log("[fg] shared image: %d", r); return false; }

        VkImportAndroidHardwareBufferInfoANDROID im{ VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, nullptr, s.ahb };
        VkMemoryDedicatedAllocateInfo de{ VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &im, image, VK_NULL_HANDLE };
        VkMemoryAllocateInfo mi{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &de, ap.allocationSize, uint32_t(__builtin_ctz(ap.memoryTypeBits)) };
        VkDeviceMemory mem = VK_NULL_HANDLE;
        if ((r = vk->vkAllocateMemory(vk->device(), &mi, nullptr, &mem)) != VK_SUCCESS
         || (r = vk->vkBindImageMemory(vk->device(), image, mem, 0)) != VK_SUCCESS) { w64_log("[fg] shared memory: %d", r); return false; }

        s.image = new DxvkImage(vk, ci, image);           // (lives as long as the game: never given back)
        DxvkImageViewCreateInfo vi;
        vi.type = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ci.format;
        vi.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        vi.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        vi.minLevel = 0; vi.numLevels = 1; vi.minLayer = 0; vi.numLayers = 1;
        s.view = new DxvkImageView(vk, s.image, vi);
        return true;
    }

    // ---- the thread that shows ----
    ASurfaceControl* m_layer = nullptr;
    uint64_t m_layerGen = 0;
    int32_t m_vw = 0, m_vh = 0;
    ARect m_onScreen{ };

    bool layer() {
        const uint64_t gen = hp_wsi_surface_gen();
        if (m_layer && gen == m_layerGen) return true;
        if (m_layer) { ASurfaceControl_release(m_layer); m_layer = nullptr; }
        ANativeWindow* w = hp_wsi_window_ref(&m_vw, &m_vh);
        if (!w) return false;
        m_layer = ASurfaceControl_createFromWindow(w, "galvan-frames");
        ANativeWindow_release(w);
        m_layerGen = gen;
        // Since Android 12 what stretches the small buffers of the game's surface to the screen stretches the layers above it as
        // well (0.2.0 was stretched twice): there the layer has the size of the buffers, before it had that of the screen.
        // In the buffers' size, not the pictures': the game's own back buffer can be larger than the window's buffers (a resolution
        // kept in its settings from a higher setting), and the layer was then stretched once more (0.3.28: the picture too big).
        const bool inBuffers = android_get_device_api_level() >= 31;
        uint32_t bw = 0, bh = 0;
        hp_wsi_get_screen(&bw, &bh);
        if (!bw || !bh) { bw = m_size.width; bh = m_size.height; }
        m_onScreen = inBuffers ? ARect{ 0, 0, int32_t(bw), int32_t(bh) } : ARect{ 0, 0, m_vw, m_vh };
        w64_log("[fg] layer %s: pictures %ux%u shown at %dx%d, screen %dx%d", m_layer ? "made" : "refused", m_size.width, m_size.height,
                m_onScreen.right, m_onScreen.bottom, m_vw, m_vh);
        if (!m_layer) fail("layer", 0);
        return m_layer != nullptr;
    }

    void put(AHardwareBuffer* b, int fd) {               // takes fd
        if (!layer()) { if (fd >= 0) close(fd); return; }
        ASurfaceTransaction* t = ASurfaceTransaction_create();
        ASurfaceTransaction_setBuffer(t, m_layer, b, fd);
        ASurfaceTransaction_setVisibility(t, m_layer, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        ASurfaceTransaction_setZOrder(t, m_layer, 1);
        ASurfaceTransaction_setBufferTransparency(t, m_layer, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
        ASurfaceTransaction_setGeometry(t, m_layer, ARect{ 0, 0, int32_t(m_size.width), int32_t(m_size.height) }, m_onScreen, 0);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
    }
    void hide() {
        if (!m_layer) return;
        ASurfaceTransaction* t = ASurfaceTransaction_create();
        ASurfaceTransaction_setVisibility(t, m_layer, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
        ASurfaceControl_release(m_layer);
        m_layer = nullptr;
    }

    void show_loop() {
        pthread_setname_np(pthread_self(), "RHI-frames");
        int64_t last = 0, lastReal = 0, every = 33333333, told = now_ns(), sumMade = 0;
        uint32_t shown = 0, skipped = 0, lateRun = 0, run = 0;
        int64_t pause = 10000000000ll;
        for (;;) {
            Job j;
            size_t behind;
            {
                std::unique_lock<std::mutex> l(m_mu);
                while (m_jobs.empty()) {
                    if (m_cv.wait_for(l, std::chrono::milliseconds(200)) == std::cv_status::timeout && dead()) { l.unlock(); hide(); return; }
                }
                j = m_jobs.front();
                m_jobs.pop_front();
                behind = m_jobs.size();
            }
            const int64_t d = j.at - last;
            last = j.at;
            if (d > 5000000 && d < 100000000) every += (d - every) / 8;
            const int64_t half = every / 2;
            // Behind, or after a pause: only the game's own picture.
            const bool use = j.made && !behind && d < 150000000;
            if (use) {
                if (j.madeFd >= 0) { pollfd p{ j.madeFd, POLLIN, 0 }; poll(&p, 1, 100); }
                int64_t t = now_ns();
                sumMade += t - j.at;
                if (lastReal + half > t && lastReal + half - t < half) { t = lastReal + half; sleep_until(t); }
                put(j.made, j.madeFd);
                g_made.fetch_add(1, std::memory_order_relaxed);
                shown++;
                sleep_until(t + half);
                lastReal = t + half;
            } else {
                if (j.madeFd >= 0) close(j.madeFd);
                if (j.made) skipped++;
                lastReal = now_ns();
            }
            // Every third made picture too late: the chip is full, and an uneven 30 to 60 looks worse than an even 30. A rest,
            // in which the game gets the chip for itself; longer each time it was no use to come back.
            if (j.made) {
                run++; lateRun += use ? 0 : 1;
                if (run == 120) {
                    if (lateRun > 40) {
                        m_rest = now_ns() + pause;
                        w64_log("[fg] %u of 120 made pictures too late: a rest of %d s", lateRun, int(pause / 1000000000));
                        pause = std::min<int64_t>(pause * 2, 60000000000ll);
                    } else if (lateRun < 10) pause = 10000000000ll;
                    run = lateRun = 0;
                }
            }
            put(j.real, j.realFd);
            if (now_ns() - told > 30000000000ll) {
                w64_log("[fg] %u pictures made and shown, %u left out; one is ready %.1f ms after the game's work is handed over, every %.1f ms",
                    shown, skipped, shown ? double(sumMade) / shown / 1e6 : 0.0, double(every) / 1e6);
                told = now_ns(); shown = skipped = 0; sumMade = 0;
            }
        }
    }
};

HpFrameGen* hpFrameGen(const Rc<DxvkDevice>& device, VkExtent2D size) {
    static std::atomic<int> state{-1};                   // -1 not asked yet, 0 off, 1 starting, 2 on
    static FrameGen* fg = nullptr;
    int s = state.load(std::memory_order_acquire);
    if (s == 0 || s == 1) return nullptr;
    if (s == -1) {
        const char* e = getenv("W64_FG");
        if (!e || *e != '1' || size.width < 64) { state = 0; return nullptr; }
        state = 1;
        fg = new FrameGen(device, size);
        std::thread([] {
            bool ok = false;
            try { ok = fg->start(); } catch (const DxvkError& e) { w64_log("[fg] %s", e.message().c_str()); }
            if (!ok) w64_log("[fg] off: the game's own pictures only");
            state.store(ok ? 2 : 0, std::memory_order_release);
        }).detach();
        return nullptr;
    }
    // A new surface gets a few pictures the usual way first: they give it the size that the layer above goes by.
    static uint64_t gen = ~0ull;
    static int usual = 0;
    if (gen != hp_wsi_surface_gen()) { gen = hp_wsi_surface_gen(); usual = 3; }
    if (usual > 0) { usual--; return nullptr; }
    if (fg->dead() || fg->size().width != size.width || fg->size().height != size.height) return nullptr;
    return fg;
}
}
#endif
