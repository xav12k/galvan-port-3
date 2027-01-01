/* (From BelmanteGu's USF4 port, used with permission.) Android: keep the game's threads on the fast cores and their clocks up.
 *
 * Why: the game's threads work one after the other within a frame (each waits for the previous one), so no core is
 * busy all the time; the phone's governor then keeps the cores it runs on at a low clock (measured on the Galaxy
 * S23: the mid cores at 1.79 of 2.8 GHz, the prime core at 0.86 of 3.36 GHz, 37 fps with the GPU never waited for).
 * What it does: the game's threads (CreateThread, and the main thread) are kept off the little cores
 * (sched_setaffinity to the cores whose top clock is above the lowest cluster's) when there are 4 fast cores or more;
 * with fewer (Snapdragon 6xx / 7xx: 2 fast cores and 6 little ones) only the main thread is, the others go where
 * the scheduler puts them: all 25 threads on 2 cores (the game's job workers, its render thread, DXVK's, the sound)
 * held a Galaxy Tab S6 Lite's fight at ~30 fps with 6 cores idle. USF_PIN_ALL=1 pins them all anyway. And a
 * performance hint session
 * (ADPF, API 33+, looked up with dlsym) is told the frame target (16.7 ms) and each frame's real duration, so the
 * system raises the clocks when the frames are late. USF_NO_PERF=1 turns it off, USF_PERF_LOG=1 logs it.
 * What it does not do: anything off Android (the functions are empty there).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <signal.h>
#include <stdint.h>

void usf_perf_thread(void);
void usf_perf_frame(void);
volatile int32_t usf_draw_tid;                            /* the thread making the draw calls (dxvk_bridge.c) */

#ifndef __ANDROID__
volatile int usf_hot;
#include <unistd.h>
#include <sys/syscall.h>
int32_t usf_gettid(void) { return (int32_t)syscall(SYS_gettid); }
int32_t usf_main_tid(void) { return (int32_t)getpid(); }
void usf_perf_thread(void) {}
void usf_perf_frame(void) {}
void usf_perf_named(const char *n) { (void)n; }
void usf_perf_paced(void) {}
#else
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void w64_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

typedef void *(*GetManager)(void);
typedef void *(*CreateSession)(void *manager, const int32_t *tids, size_t n, int64_t target_ns);
typedef int (*ReportDuration)(void *session, int64_t ns);         /* (and the one that changes the wanted time: the same shape) */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t tids[64];
static int ntids, session_tids, inited, off, logging;
static cpu_set_t fast, prime, rest;                       /* rest: the fast cores without the prime one */
static cpu_set_t little;                                  /* the slowest cluster, when it is a really small one */
static int have_fast, nfast, have_prime, have_little;
static void *session;
static GetManager get_manager;
static CreateSession create_session;
static ReportDuration report, new_target;
static const int64_t TARGET_NS = 16666667;
volatile int usf_screen;                                  /* pictures a second that the screen shows, 0: not known */
volatile int usf_battery;                                 /* tenths of a degree, 0: not known */
extern volatile int usf_fps_now;                          /* steady.c */
extern volatile int usf_test;                             /* steady.c: the heat test */
uint64_t usf_main_cpu_ns(void);

static long cpu_num(int cpu, const char *what) {
    char p[96];
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/%s", cpu, what);
    FILE *f = fopen(p, "r");
    long v = 0;
    if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}
static long max_freq(int cpu) {
    char p[96];
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
    FILE *f = fopen(p, "r");
    long v = 0;
    if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}

static void init(void) {
    inited = 1;
    off = getenv("USF_NO_PERF") != NULL;
    logging = getenv("USF_PERF_LOG") != NULL;
    if (off) return;
    long fq[32], lo = 0;
    int n = 0;
    for (int i = 0; i < 32; i++) { fq[i] = max_freq(i); if (fq[i] > 0) { n = i + 1; if (!lo || fq[i] < lo) lo = fq[i]; } }
    CPU_ZERO(&fast); CPU_ZERO(&little);
    for (int i = 0; i < n; i++) if (fq[i] > lo) { CPU_SET(i, &fast); have_fast = 1; nfast++; } else if (fq[i] > 0) CPU_SET(i, &little);
    have_little = have_fast && nfast >= 4 && n - nfast >= 3;
    /* One core faster than all others and 3 or more fast ones beside it: that core is for the game's main thread alone
     * (GALVAN on a Snapdragon 7+ Gen 2: the main thread is what the frame rate waits for, 90 % of a core, and it moved
     * between the mid cores while the prime core ran at 0.8 GHz). USF_NO_PRIME=1: as before. */
    long hi = 0;
    int nhi = 0, at = 0;
    for (int i = 0; i < n; i++) if (fq[i] > hi) { hi = fq[i]; nhi = 1; at = i; } else if (fq[i] == hi) nhi++;
    if (nhi == 1 && nfast >= 4 && !getenv("USF_NO_PRIME")) {
        CPU_ZERO(&prime); CPU_SET(at, &prime);
        rest = fast; CPU_CLR(at, &rest);
        have_prime = 1;
        /* Phones without little cores (Dimensity 8400, 9300, 9400): the slowest group is a big core at a lower clock, half as fast as
         * the prime one or better. The other threads may use it too: 3 cores for all of them left 4 good ones idle. */
        long best = cpu_num(at, "cpu_capacity"), low = 0;
        for (int i = 0; i < n; i++) if (fq[i] == lo) low = cpu_num(i, "cpu_capacity");
        if (best > 0 && low * 2 >= best) {
            for (int i = 0; i < n; i++) if (i != at) CPU_SET(i, &rest);
            have_little = 0;
            w64_log("[perf] no little cores (%ld of %ld): the other threads use every other core", low, best);
        }
        w64_log("[perf] core %d (%ld MHz) is for the main thread", at, hi / 1000);
    }
    void *lib = dlopen("libandroid.so", RTLD_NOW);
    if (lib) {
        get_manager = (GetManager)dlsym(lib, "APerformanceHint_getManager");
        create_session = (CreateSession)dlsym(lib, "APerformanceHint_createSession");
        report = (ReportDuration)dlsym(lib, "APerformanceHint_reportActualWorkDuration");
        new_target = (ReportDuration)dlsym(lib, "APerformanceHint_updateTargetWorkDuration");
    }
    w64_log("[perf] %d cores, %d fast (%s), ADPF %s", n, nfast, nfast >= 4 ? "every game thread on them" : "the main thread on them",
            get_manager && create_session && report ? "available" : "not available");
}

/* Called first thing on each game thread (and once on the main thread). */
void usf_perf_thread(void) {
    pthread_mutex_lock(&lock);
    if (!inited) init();
    if (!off) {
        int32_t tid = gettid();
        int pin = have_fast && (nfast >= 4 || ntids == 0 || getenv("USF_PIN_ALL"));   /* (the main thread is first) */
        cpu_set_t any;                                   /* (a new thread inherits its creator's mask: set it) */
        CPU_ZERO(&any);
        for (int i = 0; i < 32; i++) CPU_SET(i, &any);
        cpu_set_t *want = !pin ? &any : have_prime ? (ntids == 0 ? &prime : &rest) : &fast;
        if (have_fast && sched_setaffinity(0, sizeof fast, want) != 0 && logging)
            w64_log("[perf] affinity of %d refused", tid);
        if (ntids < 64) tids[ntids++] = tid;
        if (logging) w64_log("[perf] thread %d %s", tid, pin ? "on the fast cores" : "free");
    }
    pthread_mutex_unlock(&lock);
}

/* The four little cores had only the sound to do (0.1.8's log). Now Unreal's background workers and everything else that is not the
 * picture's own chain (game, render, RHI and foreground threads, DXVK, the driver) may use every core but the prime one; Android
 * places them. A frame can wait for a background worker, and on a little core that takes longer, so for the workers it is
 * tried out in the game: 8 stretches of 6 s, in turn with and without the little cores; they stay off them only where that makes
 * the pictures slower by more than 4 %. W64_LITTLE=0: never, 1: always. */
static int32_t workers[32];
static int nworkers, spread = 1;
static cpu_set_t wide;                                    /* every core but the prime one */
static int64_t paced_at;

static void place_workers(int on) {
    spread = on;
    for (int i = 0; i < nworkers; i++) sched_setaffinity(workers[i], sizeof wide, on ? &wide : have_prime ? &rest : &fast);
}
static void try_out(int64_t t, int64_t busy) {
    static int64_t start, again, sum[2], n[2], cur, curn;
    static int step = -1;
    if (!nworkers || t < again || usf_test) return;
    if (step < 0) { if (busy < 9000000) return; step = 0; start = t; cur = curn = 0; sum[0] = sum[1] = n[0] = n[1] = 0; place_workers(1); return; }
    if (t - start > 500000000 && busy < 200000000) { cur += busy; curn++; }          /* (not the change itself, not a loading pause) */
    if (t - start < 6500000000LL) return;
    int ok = curn > 60 && cur / curn > 9000000;           /* a menu, a film or a calm place says nothing */
    if (ok) { sum[spread] += cur / curn; n[spread]++; step++; }
    start = t; cur = curn = 0;
    if (step < 8) { if (ok) place_workers(!(step & 1)); return; }
    double with = (double)sum[1] / n[1] / 1e6, without = (double)sum[0] / n[0] / 1e6;
    place_workers(with <= without * 1.04);
    w64_log("[perf] %d background threads: a picture takes %.2f ms with the little cores, %.2f ms without: %s", nworkers, with, without,
            spread ? "all 8 cores" : "fast cores only");
    step = -1;
    again = t + 300000000000LL;
}
void usf_perf_paced(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); paced_at = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec; }

static void help_thread(const char *name) {
    static const char *const chain[] = { "GameThread", "RenderThread", "RHI", "Foreground", "dxvk", "SDL" };
    const char *l = getenv("W64_LITTLE");
    if (l && *l == '0') return;
    for (size_t i = 0; i < sizeof chain / sizeof *chain; i++) if (!strncmp(name, chain[i], strlen(chain[i]))) return;
    pthread_mutex_lock(&lock);
    wide = little;
    for (int i = 0; i < 32; i++) if (CPU_ISSET(i, have_prime ? &rest : &fast)) CPU_SET(i, &wide);
    int worker = !strncmp(name, "Background", 10), new_ = 1;
    int32_t me = gettid();
    for (int i = 0; i < nworkers; i++) if (workers[i] == me) new_ = 0;
    if (worker && new_ && nworkers < 32 && !(l && *l == '1')) workers[nworkers++] = me;
    int ok = sched_setaffinity(0, sizeof wide, worker && !spread ? (have_prime ? &rest : &fast) : &wide) == 0;
    pthread_mutex_unlock(&lock);
    static int told;
    if (ok && told++ < 40) w64_log("[perf] %s may use the little cores too", name);
}

/* A thread has told its name. Unreal's sound mixer (a sixth of a mid core, always, with 85 ms of sound in reserve) goes to the
 * little cores: less heat, and the mid cores' time is for the picture. USF_AUDIO_FAST=1: as before. */
void usf_perf_named(const char *name) {
    if (off || !have_little || !name) return;
    if (strncmp(name, "AudioMixerRende", 15) || getenv("USF_AUDIO_FAST")) { help_thread(name); return; }
    if (sched_setaffinity(0, sizeof little, &little) == 0) w64_log("[perf] sound mixer on the little cores");
}

int32_t usf_gettid(void) { return gettid(); }
int32_t usf_main_tid(void) { return ntids ? tids[0] : 0; }

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* With 2 fast cores (sweep): the thread that presents (the game's render thread) is put on the fast cores too, and
 * every other thread whose mask is only the fast cores (it inherited the main thread's or the render thread's: DXVK's
 * command thread, the GPU driver's, SDL's) is let free, so the 2 fast cores carry the game's two serial threads. Why:
 * on the Galaxy A32 (Helio G80, 2 x A75 + 6 x A55) the render thread ran on the little cores (40-50 ms of CPU a
 * frame in a fight) while DXVK's thread took a fast core next to the main one; the fight's frame rate did not move
 * between 270 and 540 lines (the GPU was not the limit). Done at the first Present and every 2 s (new threads). */
static long cur_freq(int cpu) {
    char p[96];
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
    FILE *f = fopen(p, "r");
    long v = 0;
    if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}
/* A hot phone can hold the prime core below the others: 3 looks (6 s) slower than them and the main thread may use all
 * fast cores again; 20 s later the prime core gets another try. */
static void prime_or_not(void) {
    static int slow, away;
    if (!ntids) return;
    if (away) {
        if (--away == 0) { sched_setaffinity(tids[0], sizeof prime, &prime); slow = 0; }
        return;
    }
    long pf = 0, best = 0;
    for (int i = 0; i < 32; i++) {
        if (CPU_ISSET(i, &prime)) pf = cur_freq(i);
        else if (CPU_ISSET(i, &rest)) { long v = cur_freq(i); if (v > best) best = v; }
    }
    /* (Only when it is much slower: at the same clock it does about a third more per second than the others.) */
    slow = pf && best && pf * 4 < best * 3 ? slow + 1 : 0;
    if (slow < 3) return;
    static int told;
    if (told++ < 10) w64_log("[perf] prime core at %ld MHz, others at %ld: main thread on all fast cores for 20 s", pf / 1000, best / 1000);
    sched_setaffinity(tids[0], sizeof fast, &fast);
    away = 10;
}
/* Slower cores for the same work (steady.c, usf_ease). In 0.3.22's log the mid cores were at their highest clock, 2.5 GHz, for threads
 * that worked a quarter of the time, until the phone was hot and took half of it away. Android lets an app tell the most speed
 * that a thread of its own is worth (uclamp, 1024 is the fastest core at its highest clock); a phone that does not know it says so once.
 * W64_EASE=0: never. */
struct sched_ext_ { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t priority; uint64_t runtime, deadline, period; uint32_t least, most; };
static volatile sig_atomic_t not_allowed;
static void on_sigsys(int n) { (void)n; not_allowed = 1; }
static int worth(int32_t tid, uint32_t most) {             /* (274: sched_setattr on ARM64) */
    struct sched_ext_ a = { .size = 56, .flags = 0x08 | 0x10 | 0x40, .most = most };     /* keep policy, keep the rest, only the most */
    return syscall(274, tid, &a, 0) == 0 ? 0 : errno;
}
static int ease_on = -1, ease_now;
static void ease_look(void) {
    extern volatile int usf_ease;
    if (ease_on < 0) {
        const char *e = getenv("W64_EASE");
        ease_on = !(e && *e == '0') && have_prime;
        if (ease_on) {                                   /* (a system filter that does not know the call sends a signal instead of an error) */
            struct sigaction sa = { .sa_handler = on_sigsys }, old;
            sigaction(SIGSYS, &sa, &old);
            const int err = worth(gettid(), 1024);
            sigaction(SIGSYS, &old, NULL);
            ease_on = !err && !not_allowed;
            w64_log("[ease] the speed of a thread can %s (%d%s)", ease_on ? "be limited" : "not be limited here", err, not_allowed ? ", not allowed" : "");
        }
    }
    if (!ease_on) return;
    if (usf_ease != ease_now) {
        static int told;
        ease_now = usf_ease;
        if (told++ < 30) w64_log("[ease] %s", ease_now ? "pictures in time: slower cores are enough" : "all of the speed again");
    } else if (!ease_now) return;                         /* (while it is on: new threads get it too) */
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        const int32_t t = atoi(e->d_name);
        if (t > 0) worth(t, !ease_now ? 1024 : ntids && t == tids[0] ? 800 : 560);
    }
    if (d) closedir(d);
}
static void sweep_prime(void) {                           /* threads made by the main one (DXVK's, the driver's) got its mask */
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    cpu_set_t cur;
    while (d && (e = readdir(d))) {
        int32_t t = atoi(e->d_name);
        if (t <= 0 || (ntids && t == tids[0])) continue;
        CPU_ZERO(&cur);
        if (sched_getaffinity(t, sizeof cur, &cur) == 0 && (CPU_EQUAL(&cur, &prime) || CPU_EQUAL(&cur, &fast)))
            sched_setaffinity(t, sizeof rest, &rest);
    }
    if (d) closedir(d);
}
static int first_cpu(const cpu_set_t *c) {
    for (int i = 0; i < 32; i++) if (CPU_ISSET(i, c)) return i;
    return 0;
}
/* How hot the phone is, in Android's own words, twice a minute (without it a slow city looks like a slow app). status: 0 none,
 * 1 light, 2 moderate, 3 severe (the clocks go down), 4 and more critical; the number behind it: 1.0 is where "severe" starts. */
volatile int usf_hot;                                     /* the phone takes its clocks down, or is about to (gpu_boost.c, steady.c) */
static long top_freq(int cpu, const char *which) {
    char p[96];
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/%s", cpu, which);
    FILE *f = fopen(p, "r");
    long v = 0;
    if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}
static void tell_heat(void) {
    static void *mgr;
    static int (*status)(void *);
    static float (*room)(void *, int);
    static int n, last = -1;
    if (n++ == 0) {
        void *lib = dlopen("libandroid.so", RTLD_NOW);
        void *(*get)(void) = lib ? (void *(*)(void))dlsym(lib, "AThermal_acquireManager") : NULL;
        if (lib) {
            status = (int (*)(void *))dlsym(lib, "AThermal_getCurrentThermalStatus");
            room = (float (*)(void *, int))dlsym(lib, "AThermal_getThermalHeadroom");
        }
        if (get && status) mgr = get();
    }
    if (!mgr || n % 3 != 1) return;                       /* (a question to another process: every 6 s) */
    int st = status(mgr);
    const float used = room ? room(mgr, 0) : -1.0f;
    const int mid = first_cpu(&rest);
    const long may = top_freq(mid, "scaling_max_freq"), can = top_freq(mid, "cpuinfo_max_freq");
    /* The battery's temperature (from Java, tenths of a degree): some phones, a Poco F5 among them, say "status 0" and no number for
     * the limit while they are already at half their clock. It is known before that. (Idea: WWE2K14-Android, UnknuwProjects.) */
    static int warm;
    const int bat = usf_battery;
    if (bat >= 400) warm = 1; else if (bat < 385) warm = 0;
    usf_hot = warm || st >= 2 || used >= 0.85f || (may > 0 && can > 0 && may * 4 < can * 3);
    if (st == last && n % 15 != 1) return;
    last = st;
    w64_log("[heat] battery %.1f C, status %d, %.2f of the limit%s | screen %d Hz | fast cores %ld and %ld MHz", bat / 10.0, st, (double)used, usf_hot ? ", hot" : "", usf_screen,
            cur_freq(CPU_COUNT(&prime) ? first_cpu(&prime) : 0) / 1000, cur_freq(first_cpu(&rest)) / 1000);
}
static int test_cores(void) {                             /* 1: it decides about the cores now */
    static int was;
    const int t = usf_test & 12;
    if (t != was) {
        was = t;
        if (ntids) sched_setaffinity(tids[0], sizeof rest, t & 4 ? &rest : have_prime ? &prime : &fast);
        for (int i = 0; i < nworkers; i++) sched_setaffinity(workers[i], sizeof wide, t & 8 ? &little : spread ? &wide : have_prime ? &rest : &fast);
    }
    return (t & 4) != 0;
}
static void sweep(void) {
    tell_heat();
    if (have_little && test_cores()) return;
    static int32_t render;
    if (have_prime) { prime_or_not(); sweep_prime(); ease_look(); return; }
    if (!have_fast || nfast >= 4 || getenv("USF_PIN_ALL")) return;
    if (!render) {
        render = gettid();
        if (render != (ntids ? tids[0] : 0)) sched_setaffinity(0, sizeof fast, &fast);
        w64_log("[perf] render thread %d on the fast cores", render);
    }
    static int32_t drawer;                               /* the game's draw-call thread, when it is another one */
    if (!drawer && usf_draw_tid && usf_draw_tid != render && !getenv("USF_DRAW_FREE")) {
        drawer = usf_draw_tid;
        sched_setaffinity(drawer, sizeof fast, &fast);
        w64_log("[perf] draw thread %d on the fast cores", drawer);
    }
    cpu_set_t any, cur;
    CPU_ZERO(&any);
    for (int i = 0; i < 32; i++) CPU_SET(i, &any);
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    int freed = 0;
    while (d && (e = readdir(d))) {
        int32_t t = atoi(e->d_name);
        if (t <= 0 || t == render || t == drawer || (ntids && t == tids[0])) continue;
        CPU_ZERO(&cur);
        if (sched_getaffinity(t, sizeof cur, &cur) == 0 && CPU_EQUAL(&cur, &fast) && sched_setaffinity(t, sizeof any, &any) == 0)
            freed++;
    }
    if (d) closedir(d);
    if (freed && logging) w64_log("[perf] %d inherited threads freed from the fast cores", freed);
}

/* Called at each Present: the frame's duration goes to the hint session (made, or given the new threads, here). */
void usf_perf_frame(void) {
    static int64_t last, swept;
    if (!off && inited) {
        int64_t t = now_ns();
        if (t - swept > 2000000000LL) { swept = t; sweep(); }
        if (paced_at && t > paced_at) try_out(t, t - paced_at);
    }
    if (off || !report) { if (!inited) { pthread_mutex_lock(&lock); if (!inited) init(); pthread_mutex_unlock(&lock); } return; }
    int64_t t = now_ns(), d = last ? t - last : 0;
    last = t;
    pthread_mutex_lock(&lock);
    if (!session_tids && ntids) {                               /* the main thread and the one that draws: a frame's work.
                                                                 * (With all 39 of the game's threads it was refused.) */
        int32_t two[2] = {tids[0], gettid()};
        size_t n = two[1] == two[0] ? 1 : 2;
        void *m = get_manager ? get_manager() : NULL;
        session = m ? create_session(m, two, n, TARGET_NS) : NULL;
        session_tids = 1;
        w64_log("[perf] hint session for %d threads %s", (int)n, session ? "made" : "refused");
    }
    void *s = session;
    pthread_mutex_unlock(&lock);
    /* What is asked for is the rate of now, and what is told is the work, not the time from picture to picture: with the waiting in it
     * the phone thinks that it is always late and keeps its clocks up. (Both from wwe2k14-recomp, Jarrod.) */
    if (s) {
        static int fps;
        static int64_t mine, main_;
        if (new_target && usf_fps_now > 0 && usf_fps_now != fps) { fps = usf_fps_now; new_target(s, 1000000000LL / fps); }
        struct timespec c;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c);
        const int64_t a = c.tv_sec * 1000000000LL + c.tv_nsec, b = (int64_t)usf_main_cpu_ns();
        int64_t w = a - mine > b - main_ ? a - mine : b - main_;
        const int first = !mine;
        mine = a; main_ = b;
        if (!first && w > 0 && d > 0 && d < 1000000000LL) report(s, w < d ? w : d);
    }
}
#endif
