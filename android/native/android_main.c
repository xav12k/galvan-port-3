/*
 * android_main.c - SDL3 entry on Android for Watch_Dogs (Disrupt Engine, Win64, DX11).
 * SDLActivity calls SDL_main on its SDLThread with <game dir> <user dir>.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <SDL3/SDL.h>
#include <android/log.h>
#include <android/native_window.h>
#include <dirent.h>
#include <dlfcn.h>
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <ucontext.h>
#include <unistd.h>

void *hp_wsi_set_window(ANativeWindow *window);
int hp_wsi_has_window(void);
void hp_wsi_set_screen(uint32_t w, uint32_t h);
void hp_wsi_pause(int paused, int wait_ms);
void w64_user32_away(int away, int wait_ms);              /* user32.c */
int w64_user32_rests(void);
void hp_dxvk_save_pipeline_cache(void) __attribute__((weak));
void wdLoadCustomVulkanDriver(const char *tempDir);
const char *wdGetVulkanDriverSummary(void);
const char *wdGetDetectedGpu(void);
void w64_user32_set_screen(int w, int h);
void w64_user32_post_input(uint32_t msg, uint64_t wp, uint64_t lp);
void w64_user32_key_state(int vk, int down);
void w64_user32_mouse_pos(int x, int y);
void w64_user32_raw_mouse(int dx, int dy, uint16_t buttons, int16_t wheel);
void w64_user32_key(int vk, int down);
void w64_user32_click(int x, int y);
void w64_user32_hold_frames(int n);
unsigned long hp_present_count(void);
void w64_xinput_set(int idx, int connected, uint16_t buttons, uint8_t lt, uint8_t rt,
                    int16_t lx, int16_t ly, int16_t rx, int16_t ry);

extern __thread uint8_t *w64_teb;
CPU *w64_cpu(void);
const char *w64_current_hostfn(void);
int w64_user32_mode(int i, int *w, int *h);

int usf_unaligned_fault(void *ucontext);   /* unaligned.c */
/* Android's own handlers: after our lines in the log the crash goes on to them, so that Android keeps a report with the message
 * of the library that gave up (a graphics driver says there why). The launcher adds it to the log (LastExits.java). */
static struct sigaction g_android_sa[32];
static void on_fault(int sig, siginfo_t *si, void *uc)
{
    if (sig == SIGBUS && si && si->si_code == BUS_ADRALN && uc && usf_unaligned_fault(uc)) return;
    void *hpc = NULL;
    unsigned long long lr = 0, sp = 0;
#if defined(__aarch64__)
    if (uc) {
        const mcontext_t *mc = &((ucontext_t *)uc)->uc_mcontext;
        hpc = (void *)(uintptr_t)mc->pc;
        lr = (unsigned long long)mc->regs[30];
        sp = (unsigned long long)mc->sp;
    }
#elif defined(__x86_64__)
    if (uc) hpc = (void *)((ucontext_t *)uc)->uc_mcontext.gregs[REG_RIP];
#endif
    Dl_info dli;
    memset(&dli, 0, sizeof dli);
    const char *hsym = (hpc && dladdr(hpc, &dli) && dli.dli_sname) ? dli.dli_sname : "?";
    const char *hobj = (hpc && dli.dli_fname) ? dli.dli_fname : "?";
    uint64_t gva = 0;
    size_t goff = 0;
#ifdef W64_LAZY_JIT
    extern uint64_t w64_jit_lookup_host_pc(size_t host_pc, size_t *off_out);
    if (hpc) gva = w64_jit_lookup_host_pc((size_t)(uintptr_t)hpc, &goff);
#endif
    w64_log("[CRASH] signal %d addr=%p host_pc=%p (%s in %s) lr=%#llx sp=%#llx guest_fn=%#llx+%#zx last_hostfn=%s",
            sig, si ? si->si_addr : NULL, hpc, hsym, hobj, lr, sp,
            (unsigned long long)gva, goff, w64_current_hostfn());
#ifdef W64_LAZY_JIT
    { void w64_jit_sync_fault(CPU *c); if (w64_teb) w64_jit_sync_fault(w64_cpu()); }
#endif
    if (w64_teb) w64_backtrace(w64_cpu());
    fflush(stderr);
    static int once;
    if (__atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL)) { for (;;) pause(); }   /* another thread is at it */
    alarm(20);                                                                    /* (never hang here: SIGALRM ends it) */
    const struct sigaction *o = sig > 0 && sig < 32 ? &g_android_sa[sig] : NULL;
    if (o && (o->sa_flags & SA_SIGINFO) && o->sa_sigaction) o->sa_sigaction(sig, si, uc);
    else if (o && !(o->sa_flags & SA_SIGINFO) && o->sa_handler != SIG_DFL && o->sa_handler != SIG_IGN) o->sa_handler(sig);
    signal(sig, SIG_DFL);
    raise(sig);                               /* waits until this handler is left: then the process ends by the signal itself */
}

/* DXVK (dxvk_queue.cpp): the driver has stopped the graphics chip's work for good. The game would stay on a frozen or black
 * picture, so it ends, and the launcher says why (Launcher.onResume). */
void hp_gpu_lost(void);
void hp_gpu_lost(void)
{
    static int once;
    if (__atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL)) { for (;;) pause(); }
    w64_log("[gpu] the graphics driver has stopped (device lost): the game ends");
    extern void hp_trace_report(void) __attribute__((weak));
    if (hp_trace_report) hp_trace_report();
    { void gpu_kgsl_faults(void); gpu_kgsl_faults(); }
    { extern void wdDriverStopped(void); wdDriverStopped(); }   /* the next start: a step more careful (vk_driver.cpp) */
    char p[1200];
    snprintf(p, sizeof p, "%s/gpu_stopped.txt", w64_userdir);
    FILE *f = fopen(p, "w");
    if (f) { fputs(wdGetDetectedGpu(), f); fclose(f); }
    fflush(NULL);
    usleep(1200000);
    _exit(90);
}

void w64_shutdown(int code)
{
    w64_log("[android] exit %d", code);
    _exit(code);
}

static void env_from_property(void)
{
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.wdrecomp.env", v);
    if (!v[0]) return;
    char *save = NULL;
    for (char *t = strtok_r(v, ";", &save); t; t = strtok_r(NULL, ";", &save)) {
        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = 0;
        setenv(t, eq + 1, 1);
        __android_log_print(ANDROID_LOG_INFO, "WDRecomp", "env %s=%s", t, eq + 1);
    }
}

static int g_rc = -1;
static void *game_thread(void *arg)
{
    (void)arg;
    { void usf_perf_thread(void); usf_perf_thread(); }     /* android_perf.c: first the game's main thread, then its others */
    if (w64_load(w64_gamedir)) { w64_log("[android] cannot load the game from %s", w64_gamedir); g_rc = 2; return NULL; }
    g_rc = w64_run_entry();
    w64_log("[android] game returned %d", g_rc);
    w64_shutdown(g_rc);
    return NULL;
}

static SDL_Window *g_win;
static SDL_AudioStream *g_astream;
static int g_ach = 2;
static pthread_mutex_t g_audio_mu = PTHREAD_MUTEX_INITIALIZER;

static void attach_surface(void)
{
    ANativeWindow *nw = SDL_GetPointerProperty(SDL_GetWindowProperties(g_win), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL);
    hp_wsi_set_window(nw);
    w64_log("[android] surface %p", (void *)nw);
}

#define WM_ACTIVATEAPP 0x001C

static bool SDLCALL app_lifecycle_watch(void *userdata, SDL_Event *e)
{
    (void)userdata;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
        if (g_astream) {
            SDL_PauseAudioStreamDevice(g_astream);
            SDL_ClearAudioStream(g_astream);
        }
        w64_user32_post_input(WM_ACTIVATEAPP, 0, 0);
        w64_user32_away(1, 400);
        const int rests = w64_user32_rests();
        hp_wsi_pause(1, 2000);
        hp_wsi_set_window(NULL);
        if (hp_dxvk_save_pipeline_cache) hp_dxvk_save_pipeline_cache();
        w64_log("[android] paused (surface detached)%s", rests ? ", the game rests" : ", the game stops at its next picture");
    } else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        attach_surface();
        hp_wsi_pause(0, 0);
        w64_user32_away(0, 0);
        w64_log("[android] back");
        if (g_astream) SDL_ResumeAudioStreamDevice(g_astream);
        w64_user32_post_input(WM_ACTIVATEAPP, 1, 0);
    }
    return true;
}

/* ---- audio: WASAPI -> single smooth SDL3 stereo float stream ---- */
static int g_dev_frames = 1024;
int w64_audio_sink_open(int rate, int channels)
{
    pthread_mutex_lock(&g_audio_mu);
    if (g_astream) {
        pthread_mutex_unlock(&g_audio_mu);
        return 0;
    }
    const char *ll_env = getenv("W64_AUDIO_LL");
    int low_latency = (ll_env && *ll_env) ? atoi(ll_env) : 1;
    SDL_SetHint(SDL_HINT_POLL_SENTINEL, "0");             /* (some SDL 3 wait for events without sleeping: wwe2k14-recomp, Jarrod) */
    SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, low_latency ? "1" : "0");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, low_latency ? "512" : "1024");
    SDL_AudioSpec spec = { SDL_AUDIO_F32, channels, rate };
    g_astream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!g_astream && low_latency) {
        low_latency = 0;
        SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, "0");
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024");
        g_astream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    }
    if (!g_astream) {
        w64_log("[android] audio: %s", SDL_GetError());
        pthread_mutex_unlock(&g_audio_mu);
        return -1;
    }
    g_ach = channels;
    SDL_AudioSpec dev_spec = { 0 };
    int dev_frames = 0;
    SDL_AudioDeviceID dev_id = SDL_GetAudioStreamDevice(g_astream);
    if (dev_id && SDL_GetAudioDeviceFormat(dev_id, &dev_spec, &dev_frames) && dev_frames > 0)
        g_dev_frames = dev_frames;
    w64_log("[android] audio opened: driver=%s dev=%dHz %dch frames=%d (req=%dHz %dch) ll=%d",
            SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?",
            dev_spec.freq, dev_spec.channels, g_dev_frames, rate, channels, low_latency);
    SDL_ResumeAudioStreamDevice(g_astream);
    pthread_mutex_unlock(&g_audio_mu);
    return 0;
}
void w64_audio_sink_write(const float *frames, int n) { if (g_astream) SDL_PutAudioStreamData(g_astream, frames, n * g_ach * (int)sizeof(float)); }
int w64_audio_sink_queued(void) { return g_astream ? SDL_GetAudioStreamQueued(g_astream) / (g_ach * (int)sizeof(float)) : 0; }
int w64_audio_sink_dev_frames(void) { return g_dev_frames; }

/* ---- gamepads -> XInput pad 0 (SDL hardware gamepad + on-screen PadView) ---- */
static SDL_Gamepad *g_pad;
static struct { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; } g_hw, g_vpad;
static pthread_mutex_t g_pad_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_sw, g_sh;

static void pad_publish(void)
{
    pthread_mutex_lock(&g_pad_mu);
    #define PICK(f) (g_vpad.f ? g_vpad.f : g_hw.f)
    w64_xinput_set(0, 1, g_hw.buttons | g_vpad.buttons,
                   g_hw.lt > g_vpad.lt ? g_hw.lt : g_vpad.lt,
                   g_hw.rt > g_vpad.rt ? g_hw.rt : g_vpad.rt,
                   PICK(lx), PICK(ly), PICK(rx), PICK(ry));
    #undef PICK
    pthread_mutex_unlock(&g_pad_mu);
}

static uint16_t xbutton(int b)
{
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return 0x1000; case SDL_GAMEPAD_BUTTON_EAST: return 0x2000;
    case SDL_GAMEPAD_BUTTON_WEST: return 0x4000; case SDL_GAMEPAD_BUTTON_NORTH: return 0x8000;
    case SDL_GAMEPAD_BUTTON_BACK: return 0x20; case SDL_GAMEPAD_BUTTON_START: return 0x10;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return 0x40; case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return 0x80;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return 0x100; case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return 0x200;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return 0x1; case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return 0x2;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return 0x4; case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return 0x8;
    }
    return 0;
}

static int16_t inv(int16_t v) { return v == -32768 ? 32767 : (int16_t)-v; }

static void gamepad_event(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!g_pad) { g_pad = SDL_OpenGamepad(e->gdevice.which); w64_log("[android] gamepad %s", g_pad ? SDL_GetGamepadName(g_pad) : "?"); }
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (g_pad && SDL_GetGamepadID(g_pad) == e->gdevice.which) { SDL_CloseGamepad(g_pad); g_pad = NULL; memset(&g_hw, 0, sizeof g_hw); }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        uint16_t m = xbutton(e->gbutton.button);
        if (e->gbutton.down) g_hw.buttons |= m; else g_hw.buttons &= (uint16_t)~m;
        break;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        int16_t v = e->gaxis.value;
        switch (e->gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX: g_hw.lx = v; break;
        case SDL_GAMEPAD_AXIS_LEFTY: g_hw.ly = inv(v); break;
        case SDL_GAMEPAD_AXIS_RIGHTX: g_hw.rx = v; break;
        case SDL_GAMEPAD_AXIS_RIGHTY: g_hw.ry = inv(v); break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: g_hw.lt = (uint8_t)(v > 0 ? v >> 7 : 0); break;
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: g_hw.rt = (uint8_t)(v > 0 ? v >> 7 : 0); break;
        }
        break;
    }
    default: return;
    }
    pad_publish();
}

JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeSetPad(JNIEnv *env, jclass cls, jint buttons, jint lt, jint rt,
                                                                       jint lx, jint ly, jint rx, jint ry)
{
    (void)env; (void)cls;
    pthread_mutex_lock(&g_pad_mu);
    g_vpad.buttons = (uint16_t)buttons; g_vpad.lt = (uint8_t)lt; g_vpad.rt = (uint8_t)rt;
    g_vpad.lx = (int16_t)lx; g_vpad.ly = (int16_t)ly; g_vpad.rx = (int16_t)rx; g_vpad.ry = (int16_t)ry;
    pthread_mutex_unlock(&g_pad_mu);
    pad_publish();
}

static void *tap_thread(void *arg)
{
    uint64_t packed = (uint64_t)(uintptr_t)arg;
    int px = (int)(uint32_t)(packed & 0xFFFFFFFFu);
    int py = (int)(uint32_t)(packed >> 32);
    w64_user32_click(px, py);
    return NULL;
}

JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeTap(JNIEnv *env, jclass cls, jfloat x, jfloat y)
{
    (void)env; (void)cls;
    int px = (int)(x * (float)(g_sw > 0 ? g_sw : 1280));
    int py = (int)(y * (float)(g_sh > 0 ? g_sh : 720));
    uint64_t packed = (uint64_t)(uint32_t)px | ((uint64_t)(uint32_t)py << 32);
    pthread_t th;
    if (pthread_create(&th, NULL, tap_thread, (void *)(uintptr_t)packed) == 0) pthread_detach(th);
}

extern volatile int usf_battery;                          /* android_perf.c */
extern volatile int usf_screen;                          /* android_perf.c */
JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeScreen(JNIEnv *env, jclass cls, jint hz)
{
    (void)env; (void)cls;
    usf_screen = hz;
}
JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeBattery(JNIEnv *env, jclass cls, jint tenths)
{
    (void)env; (void)cls;
    usf_battery = tenths;
}

/* A finger that is the mouse (the game's menus): what it does goes through a queue, in order, to a thread of its own, because a press
 * has to wait until the game has seen the pointer arrive. Moves that nobody has looked at yet are replaced by the newest one. */
int w64_user32_cursor_shown(void);
static struct { int what, x, y; } g_mouse[64];
static int g_mouse_n, g_mouse_on;
static pthread_mutex_t g_mouse_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_mouse_cv = PTHREAD_COND_INITIALIZER;
static void *mouse_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "IO-mouse");
    int down = 0, lx = 0, ly = 0;
    for (;;) {
        pthread_mutex_lock(&g_mouse_mu);
        while (!g_mouse_n) pthread_cond_wait(&g_mouse_cv, &g_mouse_mu);
        const int what = g_mouse[0].what, x = what == 3 ? lx : g_mouse[0].x, y = what == 3 ? ly : g_mouse[0].y;
        memmove(g_mouse, g_mouse + 1, sizeof *g_mouse * (size_t)--g_mouse_n);
        pthread_mutex_unlock(&g_mouse_mu);
        const uint64_t at = (uint64_t)(uint16_t)x | (uint64_t)(uint16_t)y << 16;
        if (what != 3) {
            w64_user32_mouse_pos(x, y);
            w64_user32_raw_mouse(x - lx, y - ly, 0, 0);
            w64_user32_post_input(0x0200, down ? 1 : 0, at);
            lx = x; ly = y;
        }
        if (what == 1 && !down) {
            w64_user32_hold_frames(2);
            down = 1;
            w64_user32_key_state(1, 1); w64_user32_raw_mouse(0, 0, 0x0001, 0); w64_user32_post_input(0x0201, 1, at);
            w64_user32_hold_frames(2);                        /* (at least so long, for a short tap) */
        } else if (what >= 2 && down) {
            down = 0;
            w64_user32_key_state(1, 0); w64_user32_raw_mouse(0, 0, 0x0002, 0); w64_user32_post_input(0x0202, 0, at);
        }
    }
    return NULL;
}
JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeMouse(JNIEnv *env, jclass cls, jint what, jfloat x, jfloat y)
{
    (void)env; (void)cls;
    pthread_t th;
    pthread_mutex_lock(&g_mouse_mu);
    if (!g_mouse_on) { g_mouse_on = 1; if (pthread_create(&th, NULL, mouse_thread, NULL)) g_mouse_on = 0; else pthread_detach(th); }
    int i = g_mouse_n;
    if (i && what == 0 && g_mouse[i - 1].what == 0) i--;
    if (i < 64) {
        g_mouse[i].what = what;
        g_mouse[i].x = (int)(x * (float)(g_sw > 0 ? g_sw : 1280));
        g_mouse[i].y = (int)(y * (float)(g_sh > 0 ? g_sh : 720));
        g_mouse_n = i + 1;
    }
    pthread_cond_signal(&g_mouse_cv);
    pthread_mutex_unlock(&g_mouse_mu);
}
JNIEXPORT jboolean JNICALL Java_com_galvan_volvisionmods_WdActivity_nativePointer(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    return w64_user32_cursor_shown() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeLook(JNIEnv *env, jclass cls, jfloat dx, jfloat dy)
{
    (void)env; (void)cls;
    int mx = (int)(dx * (float)(g_sw > 0 ? g_sw : 1280) * 1.2f);
    int my = (int)(dy * (float)(g_sh > 0 ? g_sh : 720) * 1.2f);
    if (mx || my) w64_user32_raw_mouse(mx, my, 0, 0);
}

extern void w64_jit_stats(uint64_t *compiled_out, uint64_t *cached_out) __attribute__((weak));
extern uint64_t w64_jit_prepare_total(void) __attribute__((weak));
extern void w64_jit_ahead(uint64_t *total, uint64_t *done, uint64_t *used) __attribute__((weak));
extern uint64_t hp_native_present_count(void) __attribute__((weak));
extern uint64_t hp_fg_made(void) __attribute__((weak));          /* pictures made between (gfx/dxvk/hp_fg.cpp) */

JNIEXPORT jlongArray JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeBootStats(JNIEnv *env, jclass cls)
{
    (void)cls;
    uint64_t comp = 0, cached = 0;
    if (w64_jit_stats) w64_jit_stats(&comp, &cached);
    uint64_t presents = hp_native_present_count ? hp_native_present_count() : 0;
    uint64_t all = 0, done = 0;
    if (w64_jit_ahead) w64_jit_ahead(&all, &done, NULL);
    jlong vals[7] = { (jlong)comp, (jlong)cached, (jlong)presents, w64_jit_prepare_total ? (jlong)w64_jit_prepare_total() : 0, hp_fg_made ? (jlong)hp_fg_made() : 0,
                      (jlong)all, (jlong)done };
    jlongArray out = (*env)->NewLongArray(env, 7);
    if (out) (*env)->SetLongArrayRegion(env, out, 0, 7, vals);
    return out;
}

JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeKey(JNIEnv *env, jclass cls, jint vk, jboolean down)
{
    (void)env; (void)cls;
    if (vk) w64_user32_key((int)vk, down ? 1 : 0);
    if (down && (vk == 'Z' || vk == 0x0D)) { static int told; if (told++ < 20) w64_log("[android] key %s", vk == 'Z' ? "Z" : "Enter"); }
}

/* A text for the game's own text box, as if it were typed: one character every 35 ms. */
static void *type_thread(void *arg)
{
    uint16_t *t = arg;
    /* first what is in the text box already goes (the end, then backspaces), or a second try stands behind the first */
    w64_user32_key(0x23 /* VK_END */, 1); usleep(30000); w64_user32_key(0x23, 0);
    for (int i = 0; i < 90; i++) { w64_user32_key(0x08, 1); usleep(4000); w64_user32_key(0x08, 0); usleep(4000); }
    usleep(60000);
    for (int i = 0; t[i]; i++) {
        w64_user32_post_input(0x0102 /* WM_CHAR */, t[i], 1);
        usleep(35000);
    }
    free(t);
    return NULL;
}
JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeType(JNIEnv *env, jclass cls, jstring text)
{
    (void)cls;
    jsize n = text ? (*env)->GetStringLength(env, text) : 0;
    if (n <= 0 || n > 400) return;
    uint16_t *t = calloc((size_t)n + 1, 2);
    if (!t) return;
    (*env)->GetStringRegion(env, text, 0, n, (jchar *)t);
    pthread_t th;
    if (pthread_create(&th, NULL, type_thread, t) == 0) pthread_detach(th); else free(t);
    w64_log("[android] %d characters typed", (int)n);
}

/* game_unlock.c: the game's own command "Unlock All" */
extern volatile int usf_test, usf_fps_now;                /* steady.c */
extern volatile int usf_gpu_busy;
/* HeatTest.java: what is tried now, and what the battery gave in the last stretch */
JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeTest(JNIEnv *env, jclass cls, jint what, jstring say)
{
    (void)cls;
    usf_test = what;
    const char *s = say ? (*env)->GetStringUTFChars(env, say, NULL) : NULL;
    if (s) { w64_log("[power] %s | GPU %d%% busy", s, usf_gpu_busy); (*env)->ReleaseStringUTFChars(env, say, s); }
}
void w64_mods(const char *lines);                         /* game_unlock.c */
int w64_mods_bad(void);
JNIEXPORT void JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeMods(JNIEnv *env, jclass cls, jstring lines)
{
    (void)cls;
    const char *s = (*env)->GetStringUTFChars(env, lines, NULL);
    if (s) { w64_mods(s); (*env)->ReleaseStringUTFChars(env, lines, s); }
}
JNIEXPORT jint JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeModsBad(JNIEnv *env, jclass cls) { (void)env; (void)cls; return w64_mods_bad(); }
void w64_unlock_start(int others);
void w64_unlock_state(int out[3]);
void w64_crystals_start(void);
void w64_crystals_state(int out[3]);
void w64_omnitrix_start(void);
void w64_omnitrix_state(int out[3]);
void w64_powers_start(void);
void w64_powers_state(int out[3]);
JNIEXPORT jintArray JNICALL Java_com_galvan_volvisionmods_WdActivity_nativeUnlock(JNIEnv *env, jclass cls, jint what)
{
    (void)cls;
    int v[3];
    if (what == 3) w64_crystals_start();                  /* 3: crystals, 4: only tell about them */
    else if (what == 1 || what == 2) w64_unlock_start(what > 1);
    else if (what == 5) w64_omnitrix_start();             /* 5: Omnitrixes, 6: only tell about them */
    else if (what == 7) w64_powers_start();               /* 7: powers, 8: only tell about them */
    if (what > 6) w64_powers_state(v); else if (what > 4) w64_omnitrix_state(v); else if (what > 2) w64_crystals_state(v); else w64_unlock_state(v);
    const jint j[3] = { v[0], v[1], v[2] };
    jintArray out = (*env)->NewIntArray(env, 3);
    if (out) (*env)->SetIntArrayRegion(env, out, 0, 3, j);
    return out;
}

static int vk_from_scancode(int sc)
{
    if (sc >= 4 && sc <= 29) return 'A' + (sc - 4);
    if (sc >= 30 && sc <= 38) return '1' + (sc - 30);
    if (sc == 39) return '0';
    if (sc >= 58 && sc <= 69) return 0x70 + (sc - 58);
    switch (sc) {
    case 40: return 0x0D; case 41: return 0x1B; case 42: return 0x08; case 43: return 0x09; case 44: return 0x20;
    case 45: return 0xBD; case 46: return 0xBB; case 47: return 0xDB; case 48: return 0xDD; case 49: return 0xDC;
    case 51: return 0xBA; case 52: return 0xDE; case 53: return 0xC0; case 54: return 0xBC; case 55: return 0xBE;
    case 56: return 0xBF; case 57: return 0x14;
    case 73: return 0x2D; case 74: return 0x24; case 75: return 0x21; case 76: return 0x2E; case 77: return 0x23;
    case 78: return 0x22; case 79: return 0x27; case 80: return 0x25; case 81: return 0x28; case 82: return 0x26;
    case 224: case 228: return 0x11;
    case 225: case 229: return 0x10;
    case 226: case 230: return 0x12;
    }
    return 0;
}

static void key(const SDL_KeyboardEvent *k)
{
    int vk = vk_from_scancode(k->scancode);
    if (vk) w64_user32_key(vk, k->type == SDL_EVENT_KEY_DOWN);
}

static void mkdirs(const char *path)
{
    char buf[1400];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') { *p = '\0'; mkdir(buf, 0777); *p = '/'; }
    }
    mkdir(buf, 0777);
}

/* Seed Watch_Dogs GamerProfile.xml into the offline Uplay profile folder inside <userdir>
 * whenever the user switches Resolution, Graphics Preset, or FPS cap in the launcher. */
static void seed_wd_config(const char *userdir, int sw, int sh, int fps_cap, const char *preset)
{
    char dir[1400], p[1500], mp[1500];
    snprintf(dir, sizeof dir, "%s/C/Users/Player/Documents/My Games/Watch_Dogs/00000000-0000-0000-0000-000000000001", userdir);
    mkdirs(dir);
    snprintf(p, sizeof p, "%s/GamerProfile.xml", dir);
    snprintf(mp, sizeof mp, "%s/.cfg_wd_v1", userdir);
    long pages = sysconf(_SC_PHYS_PAGES), ps = sysconf(_SC_PAGESIZE);
    uint64_t ram = (pages > 0 && ps > 0) ? (uint64_t)pages * (uint64_t)ps : (8ull << 30);
    int low_ram = (ram <= (9ull << 30));
    int is_low = (preset && strcmp(preset, "low") == 0);
    int is_high = (preset && strcmp(preset, "high") == 0);

    char want_sig[128], have_sig[128] = "";
    snprintf(want_sig, sizeof want_sig, "%s:%d:%dx%d:r%d\n",
             preset ? preset : "balanced", fps_cap, sw, sh, low_ram);
    FILE *mf = fopen(mp, "rb");
    if (mf) {
        size_t n = fread(have_sig, 1, sizeof have_sig - 1, mf);
        have_sig[n] = 0;
        fclose(mf);
    }
    if (access(p, F_OK) == 0 && strcmp(have_sig, want_sig) == 0) return;

    const char *qual = is_low ? "low" : (is_high ? "high" : "medium");
    const char *texq = is_low ? "low" : (is_high ? (low_ram ? "medium" : "high") : "medium");
    const char *shdq = is_low ? "low" : (is_high ? "high" : "low");
    const char *refq = is_low ? "low" : (is_high ? "high" : "medium");
    const char *shdrq = is_low ? "low" : (is_high ? "high" : "medium");
    const char *watq = is_low ? "low" : (is_high ? "high" : "medium");
    const char *lodq = is_low ? "low" : (is_high ? "high" : "medium");
    const char *aa   = is_low ? "none" : "fxaa";
    const char *ao   = is_low ? "off" : (is_high ? "hbaoplus_low" : "ssao");
    int hdr = is_high ? 1 : 0;

    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f,
        "<GamerProfile bFirstUplayBoot=\"0\" bFirstMPBoot=\"0\" bNeverShowUplayFlow=\"1\" bAskAgainLaterToS=\"0\" NbTimesUserWasAskedForPremiumMembership=\"0\">\r\n"
        "\t<SoundProfile />\r\n"
        "\t<RenderProfile "
        "ResolutionX=\"%d\" ResolutionY=\"%d\" "
        "WindowMode=\"0\" "
        "Quality=\"%s\" "
        "TextureQuality=\"%s\" "
        "ShadowQuality=\"%s\" "
        "ReflectionsQuality=\"%s\" "
        "ShaderQuality=\"%s\" "
        "WaterQuality=\"%s\" "
        "LevelOfDetailQuality=\"%s\" "
        "AntiAliasingMode=\"%s\" "
        "AmbientOcclusionQuality=\"%s\" "
        "DeferredFxQuality=\"console\" "
        "DepthOfField=\"0\" "
        "MotionBlur=\"0\" "
        "HDR=\"%d\" "
        "VSync=\"0\" "
        "MaxDriverBufferedFrames=\"1\" "
        "RefreshRate=\"60\" "
        "/>\r\n"
        "\t<NetworkProfile />\r\n"
        "\t<GameProfile />\r\n"
        "\t<RealTreeProfile />\r\n"
        "\t<EngineProfile />\r\n"
        "\t<ControlMapProfile />\r\n"
        "\t<AlternateControlMapProfile />\r\n"
        "</GamerProfile>\r\n",
        sw, sh, qual, texq, shdq, refq, shdrq, watq, lodq, aa, ao, hdr);
    fclose(f);
    mf = fopen(mp, "wb");
    if (mf) { fputs(want_sig, mf); fclose(mf); }
    w64_log("[android] wrote GamerProfile.xml (%dx%d, preset=%s, %d fps, tex=%s, shd=%s, aa=%s, low_ram=%d)",
            sw, sh, preset ? preset : "balanced", fps_cap, texq, shdq, aa, low_ram);
}

__attribute__((visibility("default"))) int SDL_main(int argc, char *argv[])
{
    env_from_property();
    snprintf(w64_gamedir, sizeof w64_gamedir, "%s", argc > 1 ? argv[1] : "/sdcard/Android/data/com.galvan.volvisionmods/files/game");
    snprintf(w64_userdir, sizeof w64_userdir, "%s", argc > 2 ? argv[2] : "/sdcard/Android/data/com.galvan.volvisionmods/files/user");
    mkdir(w64_userdir, 0777);
    setenv("DXVK_STATE_CACHE_PATH", w64_userdir, 0);
    setenv("DXVK_LOG_PATH", w64_userdir, 0);
    {
        const char *mcache_env = getenv("WD_MESA_CACHE_DIR");
        char mcache[1200];
        if (mcache_env && *mcache_env)
            snprintf(mcache, sizeof mcache, "%s", mcache_env);
        else
            snprintf(mcache, sizeof mcache, "%s/mesa_cache", w64_userdir);
        mkdirs(mcache);
        setenv("MESA_SHADER_CACHE_DIR", mcache, 0);
        setenv("XDG_CACHE_HOME", mcache, 0);
    }
    /* Enable hardware robustBufferAccess/robustness2 for D3D11 out-of-bounds read safety.
     * Keep full DXVK render-pass barriers & store ops (disable RE2-specific RP_OPT/TBDR_OPT
     * shortcuts) so Disrupt Engine's deferred/shadow/readback passes never corrupt GMEM tiles. */
    setenv("HP_GPU_PROF", "1", 0);      /* test versions: the time of every GPU pass, once in 300 frames, in the log */
    setenv("HP_DXVK_NO_ROBUST", "0", 0);
    setenv("HP_DXVK_RP_OPT", "0", 0);
    setenv("HP_DXVK_TBDR_OPT", "0", 0);
    setenv("HP_DXVK_NO_INVPOS", "0", 0);
    {
        char errp[1200];
        snprintf(errp, sizeof errp, "%s/stderr.log", w64_userdir);
        if (freopen(errp, "w", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
    }
    {
        static uint8_t altstack[1 << 16];
        stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack };
        sigaltstack(&ss, NULL);
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_fault;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigaction(SIGSEGV, &sa, &g_android_sa[SIGSEGV]);
        sigaction(SIGBUS, &sa, &g_android_sa[SIGBUS]);
        sigaction(SIGILL, &sa, &g_android_sa[SIGILL]);
        sigaction(SIGFPE, &sa, &g_android_sa[SIGFPE]);
        sigaction(SIGABRT, &sa, &g_android_sa[SIGABRT]);
    }
    if (!getenv("DXVK_CONFIG_FILE")) {
        const char *fe0 = getenv("W64_FPS_CAP");
        int fcap0 = (fe0 && atoi(fe0) == 30) ? 30 : 60;
        char confp[1200];
        snprintf(confp, sizeof confp, "%s/dxvk.conf", w64_userdir);
        FILE *cf = fopen(confp, "w");
        if (cf) {
            fprintf(cf,
                "d3d11.disableMsaa = True\n"
                "d3d11.relaxedBarriers = False\n"
                "d3d11.floatControls = False\n"
                "dxvk.numCompilerThreads = %d\n"
                "dxgi.maxFrameLatency = %d\n",
                (fcap0 <= 30) ? 2 : 3,
                (fcap0 <= 30) ? 2 : 3);
            fclose(cf);
            setenv("DXVK_CONFIG_FILE", confp, 0);
        }
    }
    char logp[1200];
    snprintf(logp, sizeof logp, "%s/runtime.log", w64_userdir);
    unlink(logp);
    setenv("W64_LOGFILE", logp, 0);
    if (getenv("W64_TRACE")) w64_trace = atoi(getenv("W64_TRACE"));
    { extern int g_eh_trace; if (getenv("W64_EH_TRACE")) g_eh_trace = 1; }
    if (chdir(w64_gamedir)) {}

    /* Load selected Vulkan driver (Auto Adreno-6xx/legacy-7xx Turnip / System / Custom user .zip/.so) BEFORE DXVK init. */
    const char *vk_tmp = getenv("WD_VK_TEMP_DIR");
    wdLoadCustomVulkanDriver(vk_tmp ? vk_tmp : w64_userdir);

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) { w64_log("[android] SDL_Init: %s", SDL_GetError()); return 1; }
    g_win = SDL_CreateWindow("GALVAN", 0, 0, SDL_WINDOW_FULLSCREEN);
    if (!g_win) { w64_log("[android] SDL_CreateWindow: %s", SDL_GetError()); return 1; }
    SDL_GetWindowSizeInPixels(g_win, &g_sw, &g_sh);
    const char *rs = getenv("W64_RENDER_SIZE");
    if (rs) sscanf(rs, "%dx%d", &g_sw, &g_sh);
    if (g_sw < g_sh) { int t = g_sw; g_sw = g_sh; g_sh = t; }
    const char *fps_env = getenv("W64_FPS_CAP");
    int fps_cap = (fps_env && atoi(fps_env) == 30) ? 30 : 60;
    const char *preset = getenv("W64_GFX_PRESET");
    if (!preset || !*preset) preset = "balanced";
    w64_user32_set_screen(g_sw, g_sh);
    hp_wsi_set_screen((uint32_t)g_sw, (uint32_t)g_sh);
    char scr[32];
    snprintf(scr, sizeof scr, "%dx%d", g_sw, g_sh);
    setenv("W64_SCREEN", scr, 1);
    (void)seed_wd_config; /* Watch Dogs-only profile seeding, unused here */

    /* Self-describing startup diagnostic header (also persisted for 1-Tap Copy Log). */
    w64_log("[diag] GPU: %s", wdGetDetectedGpu());
    w64_log("[diag] Settings for: %s", getenv("W64_GPU_KIND") ? getenv("W64_GPU_KIND") : "?");
    w64_log("[diag] %s", wdGetVulkanDriverSummary());
    w64_log("[diag] Render: %dx%d | Preset: %s | FPS cap: %d | JIT: wdjit-v2", g_sw, g_sh, preset, fps_cap);
    w64_log("[diag] Game: %s | User: %s | Saves: %s", w64_gamedir, w64_userdir,
            getenv("W64_SAVEDIR") ? getenv("W64_SAVEDIR") : "(default)");
    /* The game's packed files with their sizes: the shader library and everything else is read from them, and a copy with one
     * missing or cut short closes itself at start with an error box (0.3.29's log: "ShaderArchive-Global-"). */
    {
        char pk[1024];
        w64_host_path("C:\\Game\\Galvan\\Content\\Paks", pk, sizeof pk);
        DIR *d = opendir(pk);
        if (!d) w64_log("[diag] game packs: cannot open %s", pk);
        else {
            struct dirent *de; int n = 0;
            while ((de = readdir(d)) && n < 40) {
                if (de->d_name[0] == '.') continue;
                char f[1400]; struct stat st;
                snprintf(f, sizeof f, "%s/%s", pk, de->d_name);
                if (stat(f, &st) == 0) { w64_log("[diag] game pack: %s %lld bytes", de->d_name, (long long)st.st_size); n++; }
            }
            closedir(d);
            if (!n) w64_log("[diag] game packs: none in %s", pk);
        }
    }
    {
        char diagp[1200];
        snprintf(diagp, sizeof diagp, "%s/last_diag.txt", w64_userdir);
        FILE *df = fopen(diagp, "w");
        if (df) {
            fprintf(df, "GPU: %s\n%s\nRender: %dx%d | Preset: %s | FPS: %d | JIT: wdjit-v2\n",
                    wdGetDetectedGpu(), wdGetVulkanDriverSummary(), g_sw, g_sh, preset, fps_cap);
            fclose(df);
        }
    }
    attach_surface();
    SDL_AddEventWatch(app_lifecycle_watch, NULL);
    pad_publish();

    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64u << 20);
    pthread_t th;
    if (pthread_create(&th, &at, game_thread, NULL)) { w64_log("[android] pthread_create failed"); return 1; }

    for (;;) {
        SDL_Event e;
        if (!SDL_WaitEvent(&e)) break;
        switch (e.type) {
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
            key(&e.key);
            break;
        case SDL_EVENT_GAMEPAD_ADDED: case SDL_EVENT_GAMEPAD_REMOVED: case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            gamepad_event(&e);
            break;
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_EXPOSED:
            if (!hp_wsi_has_window()) {
                attach_surface();
                if (hp_wsi_has_window()) {
                    hp_wsi_pause(0, 0);
                    w64_user32_away(0, 0);
                    w64_user32_post_input(WM_ACTIVATEAPP, 1, 0);
                }
            }
            break;
        case SDL_EVENT_TERMINATING:
        case SDL_EVENT_QUIT:
            w64_shutdown(0);
            break;
        default:
            break;
        }
    }
    return 0;
}
