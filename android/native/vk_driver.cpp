// Custom Vulkan driver loader via libadrenotools (BSD-2-Clause) for Watch_Dogs Android.
// Supports:
//   - WD_VK_DRIVER=auto   : Auto-select bundled Mesa Turnip on Adreno 6xx & legacy Adreno 7xx (<Vk1.3);
//                           System Vulkan on newer Adreno 7xx/8xx and Mali/Immortalis/Xclipse.
//   - WD_VK_DRIVER=turnip : Force bundled Mesa Turnip (libvulkan_turnip.so).
//   - WD_VK_DRIVER=system : Force stock System Vulkan driver.
//   - WD_VK_DRIVER_DIR + WD_VK_DRIVER_LIB : Load user-imported custom Vulkan driver (.zip/.so)
//                           via libadrenotools with safe automatic fallback to System Vulkan.
//
// Two-stage SELinux-safe GPU detection: /sys/class/kgsl/kgsl-3d0/gpu_model with fallback through
// system libvulkan.so -> vkGetPhysicalDeviceProperties (vendorID == 0x5143).
#include <android/log.h>
#include <dlfcn.h>
#include <unistd.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#ifdef WD_ADRENOTOOLS
#include <adrenotools/driver.h>
#include <vulkan/vulkan.h>
#endif

extern "C" void dxvkAndroidSetInstanceProcAddr(void* entry);
extern "C" void w64_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
extern "C" char w64_userdir[];

/* Turnip's ways of drawing (TU_DEBUG). It stopped three times on an Adreno 725 during play, the last time while the
 * city's 494 objects went into 6 pictures. Usually it sorts the triangles into tiles and draws those in the chip's own small memory;
 * "sysmem" draws straight to the phone's memory: no sorting pass, no lists that can become too long, nothing to save when Android's
 * own drawing cuts in. If the driver stops all the same, the next starts leave out one more thing each. */
static const char* const g_ways[] = { "", "sysmem", "sysmem,nolrz", "sysmem,nolrz,noubwc" };
static int g_way = -1;
static std::string g_wayDriver;
static std::string wayFile() { return std::string(w64_userdir) + "/turnip_way.txt"; }
static void chooseWay(const std::string& gpu, const std::string& driver) {
    if (std::getenv("TU_DEBUG")) return;
    size_t p = gpu.find_first_of("0123456789");
    const int first = p != std::string::npos && (gpu[p] == '7' || gpu[p] == '8') ? 1 : 0;   /* (a small 6xx is faster with tiles) */
    int from = first;
    if (FILE* f = std::fopen(wayFile().c_str(), "r")) {
        char name[512] = ""; int n = 0;
        if (std::fscanf(f, "%d %511[^\n]", &n, name) == 2 && driver == name && n > first && n < 4) from = n;
        std::fclose(f);
    }
    g_way = from; g_wayDriver = driver;
    if (*g_ways[g_way]) setenv("TU_DEBUG", g_ways[g_way], 1);
    w64_log("[gpu] Turnip's way of drawing: %s", *g_ways[g_way] ? g_ways[g_way] : "its own choice");
}
extern "C" void wdDriverStopped(void) {
    if (g_way < 0 || g_way >= 3) return;
    if (FILE* f = std::fopen(wayFile().c_str(), "w")) {
        std::fprintf(f, "%d %s\n", g_way + 1, g_wayDriver.c_str());
        std::fclose(f);
        w64_log("[gpu] next start with: %s", g_ways[g_way + 1]);
    }
}

static char g_vk_summary[256] = "Vulkan driver: System (default)";
static char g_vk_gpu[128] = "unknown";

extern "C" const char* wdGetVulkanDriverSummary(void) { return g_vk_summary; }
extern "C" const char* wdGetDetectedGpu(void) { return g_vk_gpu; }

static void setSummary(const char* fmt, const char* a, const char* b = "", const char* c = "") {
    std::snprintf(g_vk_summary, sizeof(g_vk_summary), fmt, a ? a : "", b ? b : "", c ? c : "");
    __android_log_print(ANDROID_LOG_INFO, "WDRecomp", "%s", g_vk_summary);
}

#ifdef WD_ADRENOTOOLS
static bool probeVulkanDriverHasAdapter(void* gipaRaw, std::string* outName = nullptr) {
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(gipaRaw);
    if (!gipa) return false;
    auto createInst = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!createInst) return false;
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    if (createInst(&ici, nullptr, &inst) != VK_SUCCESS || !inst) return false;
    auto enumDevs = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
    auto getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto destroyInst = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
    uint32_t count = 0;
    bool ok = enumDevs && enumDevs(inst, &count, nullptr) == VK_SUCCESS && count > 0;
    if (ok && outName && getProps) {
        VkPhysicalDevice dev = VK_NULL_HANDLE;
        uint32_t one = 1;
        if (enumDevs(inst, &one, &dev) == VK_SUCCESS && dev != VK_NULL_HANDLE) {
            VkPhysicalDeviceProperties props{};
            getProps(dev, &props);
            *outName = props.deviceName;
        }
    }
    if (destroyInst) destroyInst(inst, nullptr);
    return ok;
}

static std::string readKgslModel() {
    FILE* fp = std::fopen("/sys/class/kgsl/kgsl-3d0/gpu_model", "r");
    if (!fp) return {};
    char buf[128]{};
    size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
    std::fclose(fp);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) --n;
    return std::string(buf, n);
}

static std::string querySystemVulkanGpu(uint32_t* outVendorId, uint32_t* outApiVersion) {
    if (outVendorId) *outVendorId = 0;
    if (outApiVersion) *outApiVersion = 0;
    void* sysVk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!sysVk) return {};
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(sysVk, "vkGetInstanceProcAddr"));
    std::string name;
    if (gipa) {
        auto createInst = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
        if (createInst) {
            VkApplicationInfo app{};
            app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            app.apiVersion = VK_API_VERSION_1_1;
            VkInstanceCreateInfo ici{};
            ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            ici.pApplicationInfo = &app;
            VkInstance inst = VK_NULL_HANDLE;
            if (createInst(&ici, nullptr, &inst) == VK_SUCCESS && inst) {
                auto enumDevs = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
                auto getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
                auto destroyInst = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
                uint32_t count = 1;
                VkPhysicalDevice dev = VK_NULL_HANDLE;
                if (enumDevs && getProps && enumDevs(inst, &count, &dev) == VK_SUCCESS && count > 0 && dev) {
                    VkPhysicalDeviceProperties props{};
                    getProps(dev, &props);
                    if (outVendorId) *outVendorId = props.vendorID;
                    if (outApiVersion) *outApiVersion = props.apiVersion;
                    name = props.deviceName;
                }
                if (destroyInst) destroyInst(inst, nullptr);
            }
        }
    }
    dlclose(sysVk);
    return name;
}

static bool isTurnipAutoGpu(const std::string& raw, uint32_t vendorId, uint32_t sysApiVersion) {
    if (vendorId != 0 && vendorId != 0x5143) return false; // 0x5143 = Qualcomm
    std::string lower;
    lower.reserve(raw.size());
    for (char c : raw) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    size_t pos = lower.find("adreno");
    if (pos == std::string::npos) return false;
    pos += 6;
    while (pos < lower.size() && !std::isdigit(static_cast<unsigned char>(lower[pos]))) ++pos;
    if (pos >= lower.size()) return false;
    if (lower[pos] == '6') return true; // Adreno 6xx: Auto-Turnip
    if (!lower.compare(pos, 3, "725") || !lower.compare(pos, 3, "730")) return true; // wrong picture with the system's driver
    /* Adreno 7xx/8xx and Mali/Immortalis/Xclipse stay on System Vulkan by default
     * (bundled Mesa Turnip hits VK_ERROR_DEVICE_LOST on Disrupt SM5.0 compute shaders on
     * Adreno 730; users can still manually select Turnip or import a custom .zip/.so driver). */
    return false;
}
#endif

extern "C" void wdLoadCustomVulkanDriver(const char* tempDir) {
#ifdef WD_ADRENOTOOLS
    uint32_t vendorId = 0, sysApiVersion = 0;
    std::string detectedGpu = readKgslModel();
    std::string vkGpu = querySystemVulkanGpu(&vendorId, &sysApiVersion);
    if (detectedGpu.empty()) detectedGpu = vkGpu;
    if (!detectedGpu.empty()) std::snprintf(g_vk_gpu, sizeof(g_vk_gpu), "%s", detectedGpu.c_str());

    Dl_info dli{};
    if (!dladdr(reinterpret_cast<const void*>(&wdLoadCustomVulkanDriver), &dli) || !dli.dli_fname) return;
    std::string hooks(dli.dli_fname);
    auto slash = hooks.rfind('/');
    if (slash == std::string::npos) return;
    hooks.resize(slash + 1);

    std::string drvDir, drvLib;
    const char* extDir = std::getenv("WD_VK_DRIVER_DIR");
    const char* extLib = std::getenv("WD_VK_DRIVER_LIB");
    const char* extName = std::getenv("WD_VK_DRIVER_NAME");
    bool isCustom = (extDir && *extDir && extLib && *extLib);

    if (isCustom) {
        drvDir = extDir;
        drvLib = extLib;
    } else {
        const char* mode = std::getenv("WD_VK_DRIVER");
        if (!mode || !*mode) mode = "auto";
        if (std::strcmp(mode, "system") == 0) {
            setSummary("Vulkan driver: System (manual, gpu='%s')", detectedGpu.c_str());
            return;
        }
        std::string bundled = hooks + "libvulkan_turnip.so";
        if (access(bundled.c_str(), R_OK) != 0) {
            setSummary("Vulkan driver: System (no bundled Turnip, gpu='%s')", detectedGpu.c_str());
            return;
        }
        if (std::strcmp(mode, "turnip") == 0) {
            drvDir = hooks;
            drvLib = "libvulkan_turnip.so";
        } else {
            if (!isTurnipAutoGpu(detectedGpu, vendorId, sysApiVersion)) {
                setSummary("Vulkan driver: System (auto, gpu='%s')", detectedGpu.c_str());
                return;
            }
            drvDir = hooks;
            drvLib = "libvulkan_turnip.so";
        }
    }

    if (!drvDir.empty() && drvDir.back() != '/') drvDir += '/';
    chooseWay(detectedGpu, drvDir + drvLib);
    void* h = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM,
        tempDir && *tempDir ? tempDir : nullptr, hooks.c_str(), drvDir.c_str(), drvLib.c_str(), nullptr, nullptr);
    if (!h && isCustom) {
        std::string fullPath = drvDir + drvLib;
        h = dlopen(fullPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    }
    if (h) {
        void* fn = dlsym(h, "vkGetInstanceProcAddr");
        std::string devName;
        if (fn && probeVulkanDriverHasAdapter(fn, &devName)) {
            std::string devLower;
            for (char c : devName) devLower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            if (!isCustom && devLower.find("turnip") == std::string::npos) {
                dlclose(h);
                setSummary("Vulkan driver: System fallback (Turnip hook fell back to '%s', gpu='%s')",
                    devName.empty() ? drvLib.c_str() : devName.c_str(), detectedGpu.c_str());
                return;
            }
            dxvkAndroidSetInstanceProcAddr(fn);
            if (isCustom) {
                std::string full = drvDir + drvLib;
                setSummary("Vulkan driver: Custom '%s' (%s, gpu='%s')",
                    (extName && *extName) ? extName : drvLib.c_str(),
                    full.c_str(), detectedGpu.c_str());
            } else {
                setSummary("Vulkan driver: Mesa Turnip ('%s', gpu='%s')",
                    devName.empty() ? drvLib.c_str() : devName.c_str(), detectedGpu.c_str());
            }
        } else {
            dlclose(h);
            setSummary("Vulkan driver: System fallback (0 adapters for %s, gpu='%s')", drvLib.c_str(), detectedGpu.c_str());
        }
    } else {
        setSummary("Vulkan driver: System fallback (adrenotools failed for %s, gpu='%s')", drvLib.c_str(), detectedGpu.c_str());
    }
#else
    (void)tempDir;
    setSummary("Vulkan driver: System (libadrenotools disabled)", "");
#endif
}
