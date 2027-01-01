/*
 * w64_jit.c - Clean-room bridge between the Win64 runtime (CPU / eh64 / HLE / DXVK COM)
 * and the on-device Cranelift ARM64/x86-64 JIT backend (libre2jit.a / jit/).
 *
 * Compiled when W64_LAZY_JIT=1 (zero statically lifted game code in the APK).
 */
#ifdef W64_LAZY_JIT
#define _GNU_SOURCE
#include "w64.h"
#include "eh64.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>

/* ---- exact C ABI matching jit/src/cpu.rs ---- */
#define SE_OK 0
#define SE_RETURN_PREDICTION_CAP64 256

typedef struct {
    uint64_t base, size;
    uint8_t *data;
    int32_t writable, _pad;
} SeRegion;

typedef struct {
    uint64_t guest_return, guest_rsp_after;
    void *host_continuation;
} SeReturnPrediction64;

typedef struct SeCpu SeCpu;
typedef int32_t (*SeDispatchFn64)(SeCpu *, uint64_t);
typedef int32_t (*SeNtFn64)(SeCpu *);
int32_t w64_jit_enter(SeCpu *, SeNtFn64);             /* never call one directly: it wants some registers too */
typedef int32_t (*SeCpuidFn64)(void *, uint32_t, uint32_t, uint32_t *);
typedef int32_t (*SeXgetbvFn64)(void *, uint32_t, uint64_t *);

struct SeCpu {
    uint64_t r[16];
    uint64_t rip;
    uint64_t flags;
    uint64_t defined_flags;
    uint8_t  xmm[16][16];
    SeRegion *regions;
    size_t   region_count;
    uint64_t steps;
    uint64_t step_limit;
    int32_t  error;
    int32_t  _pad0;
    SeDispatchFn64 dispatch;
    uint32_t call_depth;
    uint32_t call_limit;
    uint64_t gs_base;
    void    *platform_context;
    SeCpuidFn64  cpuid;
    SeXgetbvFn64 xgetbv;
    uint32_t last_error;
    uint32_t mxcsr;
    void    *execution_context;
    void    *safepoint;
    SeReturnPrediction64 return_predictions[SE_RETURN_PREDICTION_CAP64];
    uint32_t return_prediction_depth;
    uint32_t return_prediction_overflow;
    uint64_t return_prediction_hits;
    uint64_t return_prediction_misses;
    void    *region_gate;
    size_t  *region_count_shared;
};

_Static_assert(sizeof(SeCpu) == 6704, "SeCpu size mismatch with jit/src/cpu.rs");
_Static_assert(offsetof(SeCpu, rip) == 128, "SeCpu.rip offset mismatch");
_Static_assert(offsetof(SeCpu, xmm) == 152, "SeCpu.xmm offset mismatch");
_Static_assert(offsetof(SeCpu, dispatch) == 448, "SeCpu.dispatch offset mismatch");
_Static_assert(offsetof(SeCpu, gs_base) == 464, "SeCpu.gs_base offset mismatch");
_Static_assert(offsetof(SeCpu, mxcsr) == 500, "SeCpu.mxcsr offset mismatch");

/* Rust exports from jit/src/lib.rs */
extern void w64_jit_set_eh_hook(void *eh_call_fn);
extern void w64_jit_set_trap_hook(void *trap_fn);
extern int32_t w64_jit_init(uint64_t image_base, const uint8_t *image_bytes, size_t image_size, const char *cache_dir);
extern int32_t w64_jit_add_image(uint64_t image_base, const uint8_t *image_bytes, size_t image_size);
extern int32_t w64_jit_call(SeCpu *c, uint64_t target);
extern int32_t w64_jit_call_raw(SeCpu *c, uint64_t target);
extern void w64_jit_prepare(void);
extern int32_t w64_jit_retranslate(uint64_t va);
extern void w64_jit_stats(uint64_t *compiled_out, uint64_t *cached_out);
extern void w64_jit_ahead(uint64_t *total, uint64_t *done, uint64_t *used);

extern void dispatch(CPU *c, uint64_t target);
extern int w64_native_call_fast_r(uint64_t *r, uint64_t fn);

/* ---- register sync between w64 CPU and Cranelift SeCpu ---- */
static inline void sync_w64_to_se(SeCpu *sc, const CPU *c)
{
    memcpy(sc->r, &c->rax, 16 * sizeof(uint64_t));
    sc->rip = c->rip;
    uint64_t fl = 2;
    if (c->cf) fl |= 1;
    if (c->pf) fl |= 4;
    if (c->af) fl |= 16;
    if (c->zf) fl |= 64;
    if (c->sf) fl |= 128;
    if (c->of) fl |= 2048;
    sc->flags = fl;
    sc->defined_flags = 0x8D5;
    memcpy(sc->xmm, c->xmm, 16 * 16);
    sc->mxcsr = c->mxcsr ? c->mxcsr : 0x1F80u;
    sc->gs_base = (uint64_t)(uintptr_t)w64_teb;
}

static inline void sync_se_to_w64(CPU *c, const SeCpu *sc)
{
    memcpy(&c->rax, sc->r, 16 * sizeof(uint64_t));
    c->rip = sc->rip;
    uint64_t fl = sc->flags;
    c->cf = (fl & 1) != 0;
    c->pf = (fl & 4) != 0;
    c->af = (fl & 16) != 0;
    c->zf = (fl & 64) != 0;
    c->sf = (fl & 128) != 0;
    c->of = (fl & 2048) != 0;
    memcpy(c->xmm, sc->xmm, 16 * 16);
    c->mxcsr = sc->mxcsr;
}

/* Match AOT do_cpuid() in cpu64.h (baseline x86-64 + SSE2, ECX=0) so Unity 6, IL2CPP,
 * CRT, and Burst take the exact verified baseline 128-bit SSE2 paths without SSE4.2/AVX. */
static int32_t se_cpuid_cb(void *ctx, uint32_t leaf, uint32_t subleaf, uint32_t *out)
{
    (void)ctx; (void)subleaf;
    if (w64_trace) w64_log("[cpuid] leaf=%#x sub=%#x", leaf, subleaf);
    out[0] = out[1] = out[2] = out[3] = 0;
    switch (leaf) {
    case 0:
        out[0] = 1;
        out[1] = 0x756e6547u; /* "Genu" */
        out[3] = 0x49656e69u; /* "ineI" */
        out[2] = 0x6c65746eu; /* "ntel" */
        break;
    case 1:
        out[0] = 0x000306A9u;
        out[1] = 0x00040800u;
        /* UE5.4 checks CPUID leaf 1 ECX bit 20 (SSE4.2) in FWindowsPlatformMisc::PlatformPreInit.
         * Keep SSSE3/SSE4.1/AVX disabled so libpng/zlib/CRT stay on verified SSE2 paths. */
        out[2] = (1u << 13) | (1u << 20);
        out[3] = (1u << 0) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 8) | (1u << 11)
               | (1u << 15) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26);
        break;
    case 0x80000000u:
        out[0] = 0x80000008u;
        break;
    case 0x80000006u:
        /* ECX: cache line size 64, 8-way, 256 KB. UE4 divides by the cache line size. */
        out[2] = 0x01006040u;
        break;
    case 0x80000001u:
        out[2] = 1u;
        out[3] = (1u << 29) | (1u << 20) | (1u << 11);
        break;
    default:
        break;
    }
    return 1;
}

static int32_t se_xgetbv_cb(void *ctx, uint32_t xcr, uint64_t *out)
{
    (void)ctx;
    *out = (xcr == 0) ? 0x3ull : 0ull; /* x87 + SSE */
    return 1;
}

/* ---- Windows functions the game calls all the time ----
 * The full way copies all registers from the translator's struct to the runtime's and back (770 bytes) and goes through
 * dispatch(). For a TlsGetValue that is a hundred times the work of the function itself, and Unreal's main thread makes
 * many thousands of such calls per frame. So:
 *   direct  the function works on the translator's registers (w64_leaf_find in k32_sync.c)
 *   light   the usual function, but only the registers it can use are copied. Only for functions that neither call the
 *           game back, nor throw, nor look at the caller's other registers.
 */
typedef void (*w64_leaf_t)(uint64_t *r, uint64_t teb);
w64_leaf_t w64_leaf_find(const char *name);
static w64_leaf_t volatile g_leaf[W64_SENT_SLOTS];
static uint8_t g_way[W64_SENT_SLOTS];               /* 0 not looked at yet, 1 full, 2 light, 3 direct */
typedef void (*w64_hfn_t)(CPU *);
w64_hfn_t w64_slot_fn(uint32_t i);
static const char *const g_light_names =
    " EnterCriticalSection LeaveCriticalSection TryEnterCriticalSection SetEvent ResetEvent ReleaseSemaphore"
    " GetLastError SetLastError QueryPerformanceFrequency GetTickCount GetTickCount64 GetCurrentProcess GetCurrentThread"
    " GetCurrentProcessId GetCurrentProcessorNumber FlsGetValue FlsSetValue InterlockedPushEntrySList"
    " InterlockedPopEntrySList InterlockedFlushSList WakeByAddressSingle WakeByAddressAll WaitOnAddress"
    " WakeConditionVariable WakeAllConditionVariable GetSystemTimeAsFileTime"
    " malloc free calloc realloc _aligned_malloc _aligned_free memcmp memchr strlen strcmp strncmp strchr strrchr strstr"
    " wcslen wcscmp wcsncmp wcschr wcsrchr wcsstr _wcsicmp _wcsnicmp _stricmp _strnicmp strnlen wcsnlen"
    " tolower toupper isalpha isdigit isalnum isspace iswspace iswdigit iswalpha iswalnum"
    " sin cos tan asin acos atan atan2 exp exp2 log log2 log10 pow sqrt floor ceil round trunc fmod fabs copysign"
    " sinf cosf tanf asinf acosf atanf atan2f expf exp2f logf log2f log10f powf sqrtf floorf ceilf roundf truncf fmodf"
    " copysignf lroundf _finite _isnan _fdclass _dclass _fdsign _dsign _fdtest _dtest nextafterf ldexp ";

static int way_of(uint32_t i, uint64_t target)
{
    const char *nm = w64_hostfn_name(target);
    int way = 1;
    char key[64];
    if (nm && w64_slot_fn(i) && !w64_trace && !getenv("W64_FULL_CALLS") && strlen(nm) < sizeof key - 3) {
        w64_leaf_t lf = w64_leaf_find(nm);
        snprintf(key, sizeof key, " %s ", nm);
        if (lf) { g_leaf[i] = lf; way = 3; }
        else if (strstr(g_light_names, key)) way = 2;
    }
    __atomic_store_n(&g_way[i], (uint8_t)way, __ATOMIC_RELEASE);
    return way;
}

/* Called by Cranelift JIT when a guest CALL/JMP lands outside PE images
 * (HLE sentinels 0xE5E3xxxx, DXVK native COM vtables, or return sentinel 0). */
static int32_t se_dispatch_bridge(SeCpu *sc, uint64_t target)
{
    uint64_t ret_addr = rd64(sc->r[4]);
    { extern int w64_code_open; void w64_code_look(void); if (__builtin_expect(w64_code_open, 0)) w64_code_look(); }     /* hooks.c */
    uint64_t k = target - HLE_BASE;
    if (k < (uint64_t)W64_SENT_SLOTS * HLE_STRIDE) {
        uint32_t i = (uint32_t)(k / HLE_STRIDE);
        sc->_pad0 = (int32_t)i;                     /* for the profiler: the last Windows function */
        w64_leaf_t lf = g_leaf[i];
        /* (Plain loads: an acquire load waits on ARM until all earlier stores are out, and this runs many thousand times per
         * picture. The values never change once they are set, and the functions are the app's own.) */
        int way = lf ? 3 : __atomic_load_n(&g_way[i], __ATOMIC_RELAXED);
        if (__builtin_expect(!way, 0)) { way = way_of(i, target); lf = g_leaf[i]; }
        if (way == 3 && lf) {
            lf(sc->r, sc->gs_base);
            sc->r[4] += 8;
            sc->rip = ret_addr;
            return SE_OK;
        }
        CPU *lc = (CPU *)sc->execution_context;
        if (way == 2 && lc) {
            lc->rcx = sc->r[1]; lc->rdx = sc->r[2]; lc->r8 = sc->r[8]; lc->r9 = sc->r[9]; lc->rsp = sc->r[4];
            memcpy(lc->xmm, sc->xmm, 4 * 16);
            w64_slot_fn(i)(lc);
            sc->r[0] = lc->rax;
            memcpy(sc->xmm, lc->xmm, 16);
            sc->r[4] += 8;
            sc->rip = ret_addr;
            return SE_OK;
        }
    } else if (__builtin_expect(w64_native_call_fast_r(sc->r, target), 1)) {
        sc->rip = ret_addr;
        return SE_OK;
    }
    CPU *c = (CPU *)sc->execution_context;
    if (!c) c = w64_cpu();
    sync_se_to_w64(c, sc);
    dispatch(c, target);
    sync_w64_to_se(sc, c);
    sc->rip = ret_addr;
    return SE_OK;
}

/* C++ EH3/EH4 landing-pad wrapper invoked by Cranelift JIT ONLY for functions whose .pdata
 * unwind info has UNW_FLAG_EHANDLER or UNW_FLAG_UHANDLER (~3% of functions). */
static int32_t w64_jit_eh_call(SeCpu *sc, uint64_t func_va, SeNtFn64 func)
{
    es3_ehframe_t ef;
    jmp_buf jb;
    uint32_t saved_depth = sc->call_depth, saved_tail = sc->return_prediction_depth;
    uint64_t resume_pc = 0;
    es3_eh_push(&ef, func_va, &jb);
    for (;;) {
        if (_setjmp(jb) == 0) {
            int32_t rc = resume_pc ? w64_jit_call_raw(sc, resume_pc) : w64_jit_enter(sc, func);
            es3_eh_pop(&ef);
            return rc;
        }
        /* es3_eh_throw caught an exception in func_va and unwound w64 CPU *c! */
        CPU *c = (CPU *)sc->execution_context;
        if (!c) c = w64_cpu();
        sc->call_depth = saved_depth;
        sc->return_prediction_depth = saved_tail;
        sc->error = SE_OK;
        sync_w64_to_se(sc, c);
        resume_pc = ef.resume;
    }
}

static int32_t w64_jit_single_step(SeCpu *sc, uint64_t trap_rip)
{
    sc->flags &= ~0x100ull;
    CPU *c = (CPU *)sc->execution_context;
    if (!c) c = w64_cpu();
    sync_se_to_w64(c, sc);
    uint64_t target = trap_rip;
    int caught = es3_seh_dispatch(c, trap_rip, 0x80000004u /* STATUS_SINGLE_STEP */, sc->flags, &target);
    if (w64_trace)
        w64_log("[seh] single-step rip=%#llx caught=%d -> %#llx",
                (unsigned long long)trap_rip, caught, (unsigned long long)target);
    sync_w64_to_se(sc, c);
    sc->rip = target;
    sc->error = SE_OK;
    return 257 /* SE_TAIL_PENDING */;
}

static int g_jit_ready;

/* Is an object hidden behind others? Unreal asks the graphics chip with a box for each. Those that were hidden go 16 to a draw,
 * those that were seen are asked now and then - but only objects that never move. One that is marked as movable gets a draw of
 * its own in each picture (FPrimitiveSceneProxy::bAllowApproximateOcclusion = it is not Movable), and GALVAN's world is made
 * of movable objects: 3000 draws in the city, 14 ms of the graphics chip. Here all objects go the first way.
 *     test r10b, r10b; jne precise; test byte [rsp+x], 4 (AllowApproximateOcclusion); je precise    -> the last one: nop
 * (in both forms of FGPUOcclusion...::OcclusionCullPrimitive, found by their form, only when there are exactly these two.) */
static void boxes_in_groups(void)
{
    static const uint8_t form[] = { 0x45, 0x84, 0xD2, 0x0F, 0x85 }, nop6[6] = { 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
    uint8_t *b = (uint8_t *)(uintptr_t)g_mods[0].base, *end = b + g_mods[0].size - 64, *at[2] = { 0 }, was[2][6];
    int found = 0, done = 0;
    if (getenv("W64_SINGLE_BOXES")) return;
    for (uint8_t *p = b; (p = memmem(p, (size_t)(end - p), form, sizeof form)); p++)
        if (p[7] == 0 && p[8] == 0 && p[9] == 0xF6 && p[10] == 0x44 && p[11] == 0x24 && p[13] == 0x04 && p[14] == 0x0F && p[15] == 0x84
            && p[18] == 0 && p[19] == 0) {
            if (found < 2) at[found] = p + 14;
            found++;
        }
    if (found != 2) { w64_log("[compat] hidden or not, 16 objects to a draw: not found (%d)", found); return; }
    for (int i = 0; i < 2; i++) {
        memcpy(was[i], at[i], 6);
        memcpy(at[i], nop6, 6);
        if (w64_jit_retranslate((uint64_t)(uintptr_t)at[i]) == 0) done++;
        else memcpy(at[i], was[i], 6);
    }
    w64_log("[compat] hidden or not, 16 objects to a draw: %d of 2 places changed", done);
}

/* Letters that no font of the game has (Hindi, Tamil, Russian ...). Unreal's last step for them is SlateDebug/Fonts/LastResort.ttf, but
 * a finished game is built with that step off: FLegacySlateFontInfoCache's bIsLastResortFontAvailable = false, and such letters are
 * not drawn at all. The launcher puts a font of the phone there when the chosen language needs one (GameText.java); then it is on:
 *     mov byte [rdi+120h], sil (0)   ->   mov byte [rdi+120h], bpl (0FFh, "not found" in that function)
 * The place is in the second half of the function, which has its own entry in the program's table: both are translated again. */
static void last_font(const char *userdir)
{
    static const uint8_t is[8] = { 0x40, 0x88, 0xB7, 0x20, 0x01, 0x00, 0x00, 0xEB };
    uint8_t *at = (uint8_t *)(uintptr_t)0x1416c26c0ull;
    char font[1300];
    struct stat st;
    snprintf(font, sizeof font, "%s/game_overlay/Engine/Content/SlateDebug/Fonts/LastResort.ttf", userdir && *userdir ? userdir : ".");
    if (stat(font, &st) != 0 || st.st_size < 1000) { w64_log("[text] letters: the game's own fonts"); return; }
    if (g_mods[0].base != 0x140000000ull || g_mods[0].size < 0x1800000 || memcmp(at, is, sizeof is)) { w64_log("[text] letters of the phone: the place was not found"); return; }
    at[2] = 0xAF;
    const int a = w64_jit_retranslate(0x1416c2510ull), b = w64_jit_retranslate(0x1416c2533ull);
    if (a || b) { at[2] = 0xB7; w64_jit_retranslate(0x1416c2510ull); w64_jit_retranslate(0x1416c2533ull); }
    w64_log("[text] letters that the game has no font for: %s (%lld KB)", a || b ? "could not be switched on" : "with a font of the phone", (long long)st.st_size / 1024);
}

int w64_jit_setup(const char *userdir)
{
    if (g_nmods <= 0) return -1;
    char cdir[1200];
    snprintf(cdir, sizeof cdir, "%s/jit_cache", userdir && *userdir ? userdir : ".");
    mkdir(cdir, 0777);
    w64_jit_set_eh_hook((void *)(uintptr_t)w64_jit_eh_call);
    w64_jit_set_trap_hook((void *)(uintptr_t)w64_jit_single_step);
    if (w64_jit_init(g_mods[0].base, (const uint8_t *)(uintptr_t)g_mods[0].base,
                     (size_t)g_mods[0].size, cdir) != 0) {
        w64_log("[jit] w64_jit_init failed");
        return -1;
    }
    for (int i = 1; i < g_nmods; i++) {
        if (w64_jit_add_image(g_mods[i].base, (const uint8_t *)(uintptr_t)g_mods[i].base,
                              (size_t)g_mods[i].size) != 0) {
            w64_log("[jit] w64_jit_add_image failed for %s", g_mods[i].spec->name);
            return -1;
        }
        if (!strcmp(g_mods[i].spec->name, "UE4SS")) { void w64_jit_not_kept(uint64_t, uint64_t); w64_jit_not_kept(g_mods[i].base, g_mods[i].size); }
    }
    w64_jit_prepare();
    boxes_in_groups();
    last_font(userdir);
    { void look_start(void); look_start(); }          /* game_look.c */
    { void text_start(void); text_start(); }          /* game_text.c */
    uint64_t comp = 0, cached = 0, ahead = 0;
    w64_jit_stats(&comp, &cached);
    w64_jit_ahead(&ahead, NULL, NULL);
    if (ahead) w64_log("[jit] %llu functions translated ahead of time", (unsigned long long)ahead);
    { const char *m = getenv("SE64_JIT_TSO"); w64_log("[jit] memory rules: level %s (3 safe, 2 fast, 1 fastest)", m ? m : "3"); }
    w64_log("[jit] Lazy JIT ready (%d PE images, %llu cached functions from %s)",
            g_nmods, (unsigned long long)cached, cdir);
    g_jit_ready = 1;
    return 0;
}

static __thread SeCpu *t_secpu;
static __thread SeCpu *t_active_secpu;

typedef struct w64_sj_frame {
    struct w64_sj_frame *prev;
    jmp_buf jb;
    es3_ehframe_t *saved_eh;
    uint64_t resume_pc;
} w64_sj_frame_t;
static __thread w64_sj_frame_t *t_sj_frame;

int w64_jit_longjmp(CPU *c, uint64_t target_rip)
{
    (void)c;
    if (!t_sj_frame) return 0;
    t_sj_frame->resume_pc = target_rip;
    _longjmp(t_sj_frame->jb, 1);
    return 1;
}

/* The Windows function this thread called last (prof.c, from its signal handler). */
const char *w64_jit_last_hostfn(void)
{
    SeCpu *sc = t_active_secpu;
    const char *n = sc ? w64_hostfn_name(HLE_SENTINEL((uint32_t)sc->_pad0)) : NULL;
    return n ? n : "?";
}

/* its stack pointer in the game, as of the last call (prof.c, from its signal handler) */
uint64_t w64_jit_guest_sp(void) { SeCpu *sc = t_active_secpu; return sc ? sc->r[4] : 0; }

void w64_jit_sync_fault(CPU *c)
{
    if (c && t_active_secpu) sync_se_to_w64(c, t_active_secpu);
}

int w64_jit_dispatch(CPU *c, uint64_t target)
{
    if (!g_jit_ready) return 0;
    SeCpu *sc = t_secpu;
    SeCpu *volatile prev_active = t_active_secpu;
    int nested = (sc != NULL);
    SeCpu local_sc;
    if (!sc) {
        sc = calloc(1, sizeof(SeCpu));
        t_secpu = sc;
    } else {
        /* Nested host->guest callback (e.g. WndProc, TLS callback, catch funclet):
         * use a fresh frame-local SeCpu so outer SeCpu call_depth/error stay intact. */
        memset(&local_sc, 0, sizeof local_sc);
        sc = &local_sc;
    }
    SeCpu *volatile sc_v = sc;
    CPU *volatile c_v = c;
    volatile uint64_t entry_ret = c->rsp ? rd64(c->rsp) : 0;

    sc->dispatch = se_dispatch_bridge;
    sc->cpuid = se_cpuid_cb;
    sc->xgetbv = se_xgetbv_cb;
    sc->call_limit = 16384;
    sc->step_limit = UINT64_MAX;
    sc->error = SE_OK;
    sc->execution_context = c;
    sync_w64_to_se(sc, c);
    t_active_secpu = sc;

    w64_sj_frame_t sj;
    sj.prev = t_sj_frame;
    sj.saved_eh = es3_eh_get_top();
    sj.resume_pc = 0;
    t_sj_frame = &sj;

    int32_t rc;
    if (_setjmp(sj.jb) == 0) {
        rc = w64_jit_call(sc_v, target);
    } else {
        /* Guest longjmp() unwound across host/JIT stack frames: restore EH top,
         * sync restored Win64 regs into SeCpu, and resume guest execution cleanly
         * (including stepping back up guest callers on RET until entry_ret). */
        es3_eh_set_top(sj.saved_eh);
        sc_v->call_depth = 0;
        sc_v->error = SE_OK;
        sc_v->return_prediction_depth = 0;
        sync_w64_to_se(sc_v, c_v);
        t_active_secpu = sc_v;
        uint64_t next_pc = sj.resume_pc;
        rc = SE_OK;
        while (rc == SE_OK && next_pc != entry_ret && next_pc != 0) {
            rc = w64_jit_call_raw(sc_v, next_pc);
            next_pc = sc_v->rip;
        }
    }

    t_sj_frame = sj.prev;
    t_active_secpu = prev_active;
    sync_se_to_w64(c_v, sc_v);
    (void)nested;
    if (rc != SE_OK) {
        w64_fatal(c_v, "[jit] execution error rc=%d err=%d target=%#llx rip=%#llx",
                  rc, sc_v->error, (unsigned long long)target, (unsigned long long)sc_v->rip);
    }
    return 1;
}
#endif /* W64_LAZY_JIT */
