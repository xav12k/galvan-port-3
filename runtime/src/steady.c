/* steady.c - "STEADY" frame rate: 60, 48 or 40 pictures a second, whichever the phone can keep up (W64_FPS_STEADY=1), and the
 * graphics chip's clock for every setting.
 *
 * Without a limit the game takes everything the phone has, is at 50 for two minutes, then the phone is hot, halves its
 * clocks, and it is at 20 (GALVAN on a Snapdragon 7+ Gen 2). An even 40 leaves pauses in which the chip cools down. The
 * rates fit a 120 Hz display (2, 2 and 3 in turn, 3 of its pictures); on a slower one there is no 48.
 * Too slow is a rate more than 4.5 % under the wanted one while the main thread or the graphics chip has much to do. (0.1.9 and 0.2.0
 * counted single late pictures: 60.0 fps in a menu with 5 ms of work went down to 48, 40, 30. And with every step down the
 * phone took the graphics chip's clock down as well, so that 30 did not hold either: 22 to 29.) So the first answer to "too slow"
 * is the chip's highest clock (gpu_boost.c), a lower rate only the second.
 * Up: the main thread's and the graphics chip's work would fit into the shorter time with some room, for 12 s; when a step up
 * turns out wrong, the next try waits twice as long.
 *
 * With frame generation from 60 to 120 (W64_FG_TWICE=1) the steps are: 60 shown at 120; 60 as it is, no pictures made; 30 shown at
 * 60. (0.3.4 had only the first and the last. On a Snapdragon 7+ Gen 2 the made pictures took a third of the graphics chip: 50 fps
 * with 88 % busy, then half the speed, while 60 without them fits.) */
#include "w64.h"
#include "film.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int32_t usf_main_tid(void);
void gpu_kgsl_faster(void);
extern volatile int usf_hot;                               /* android_perf.c */
volatile int usf_gpu_busy = -1;                           /* percent, from DXVK every 10 s (gpu_boost.c) */

static int rates[3] = { 60, 48, 40 }, lowest = 2, twice_60 = 0;
volatile int usf_fg_pause;                                /* 1: no pictures made between the game's (gfx/dxvk/hp_fg.cpp) */
static struct {
    int lv, frames, bad, good, tried;
    uint64_t start, hold_until, hold, up_at, down_at, cpu;
} s;

static uint64_t main_cpu_ns(void) {
    char p[64], b[64];
    snprintf(p, sizeof p, "/proc/self/task/%d/schedstat", usf_main_tid());
    FILE *f = fopen(p, "r");
    unsigned long long v = 0;
    if (f) { if (fgets(b, sizeof b, f)) sscanf(b, "%llu", &v); fclose(f); }
    return v;
}

uint64_t usf_main_cpu_ns(void) { return main_cpu_ns(); }
volatile int usf_fps_now;                                 /* the rate of now, for the phone (android_perf.c) */

/* The heat test (HeatTest.java) tries one thing after the other while the battery's power is measured: 1 no made pictures, 2 an even 20
 * shown at 40, 4 the main thread on a middle core, 8 the workers on the little cores. usf_calm: the cool mode wants the even 20. */
volatile int usf_test, usf_calm;
static uint64_t burst_until;
static int pause_now(uint64_t now) { return (usf_test & 1) || (twice_60 && (s.lv == 1 || (s.lv == 0 && now < burst_until))); }

static const char *step_name(void) {
    if (!twice_60) return "";
    return s.lv == 0 ? ", shown at 120" : s.lv == 1 ? ", made pictures paused" : ", shown at 60";
}

/* How much of the processor's speed is enough (android_perf.c): 1 when the pictures are in time and the main thread has pauses. Slower
 * cores do the same work with less heat; at the first late window all of it is there again, for 20 s at least. */
volatile int usf_ease;
static void ease(uint64_t now, int target, double fps, double work) {
    static uint64_t until;
    const double have = 1000.0 / target;
    if (fps < target * 0.955 || work > have * 0.9) { usf_ease = 0; until = now + 20000000000ull; }
    else if (work > 0 && work < have * 0.62 && now > until) usf_ease = 1;
}
/* 30 shown at 60 on a hot phone that cannot hold the 30 any more (16 to 24, each picture after another time, in 0.3.22's log): an even
 * 20, shown at 40, has pauses in which it cools down. Back when it is not hot, or when the work would fit again. */
static int calm20;
static void hot_and_slow(uint64_t now, double fps, double work, int gpu) {
    static int slow, fits; static uint64_t since;
    if (!calm20) {
        slow = usf_hot && fps > 8 && fps < 24.5 ? slow + 1 : 0;
        if (slow < 3) return;
        calm20 = 1; since = now; fits = 0;
        w64_log("[steady] hot, and %.0f fps instead of 30: an even 20 now, shown at 40", fps);
        return;
    }
    fits = work > 0 && work < 25 && (gpu < 0 || gpu < 58) ? fits + 1 : 0;
    if (now - since < 45000000000ull || (usf_hot && fits < 3)) return;
    calm20 = slow = 0;
    w64_log("[steady] main thread %.1f ms, GPU %d%%%s: 30 again, shown at 60", work, gpu, usf_hot ? "" : ", not hot");
}

/* One window of about 4 s is over. work: ms of the main thread for a picture (0: unknown); gpu: percent (-1: unknown). */
static void judge(uint64_t now, int target, int steady, double fps, double work, int gpu) {
    double have = 1000.0 / target;
    if (fps < 10) { s.bad = s.good = 0; return; }        /* loading */
    if (fps < target * 0.955) {
        s.good = 0;
        if (work < have * 0.6 && gpu < 45) { s.bad = 0; return; }     /* it waits for something else: no rate would help */
        s.bad++;
        /* (Not when the main thread is the limit: on a hot phone the graphics chip's heat takes the processor's clock down, 2.9 to
         * 1.3 GHz in 0.2.0's log, and the pictures come later still.) */
        /* (Nor for a chip that has pauses anyway, or for one slow window: 0.3.6's log, 27.12.: a half second of loading in the menu, 49 % busy,
         * and new alien powers in a fight, 61 % busy, each took the highest clock for minutes. The phone got hot, the processor went from
         * 2.5 to 1.2 GHz, and the game from 30 to 25. 0.3.22's log: at 72 % the same again, for two minutes, before the battery had 39 degrees.) */
        if (s.bad >= 2 && gpu >= 85 && !usf_hot && work < have * 0.8) gpu_kgsl_faster();
        if (!steady || s.bad < 3 || s.lv == lowest) return;
        if (s.tried && now - s.up_at < 40000000000ull) { s.hold = s.hold ? s.hold * 2 : 24000000000ull; if (s.hold > 200000000000ull) s.hold = 200000000000ull; }
        s.hold_until = now + (s.hold ? s.hold : 12000000000ull);
        s.lv++; s.bad = 0; s.tried = 0; s.down_at = now;
        if (twice_60 && s.lv == 1 && gpu >= 0 && gpu < 60) s.lv = 2;       /* the chip is not the limit: a pause would not help */
        usf_fg_pause = pause_now(now);
        w64_log("[steady] %.0f fps, main thread %.1f ms, GPU %d%%: %d fps now%s", fps, work, gpu, rates[s.lv], step_name());
        return;
    }
    s.bad = 0;
    if (!steady) return;
    /* A hot phone: no try to go up, and from 60 down to 30 shown at 60 before it takes its clocks down. Once at half of them it cannot
     * hold 30 either (0.3.19's log: 28 a second at first, 17 after four minutes). In a menu with little to do it may stay. */
    if (usf_hot) {
        s.good = 0;
        if (twice_60 && s.lv < 2 && work > have * 0.45) {
            s.lv = 2; s.down_at = now; s.hold_until = now + 60000000000ull;
            usf_fg_pause = pause_now(now);
            w64_log("[steady] the phone is hot: %d fps now%s", rates[s.lv], step_name());
        }
        return;
    }
    if (s.tried && now - s.up_at > 60000000000ull) { s.tried = 0; s.hold = 0; }
    if (!s.lv || now < s.hold_until || work <= 0) { s.good = 0; return; }
    double want = 1000.0 / rates[s.lv - 1];
    int fits = work < want * 0.8 && (gpu < 0 || gpu / 100.0 * have < want * 0.85);
    /* (The made pictures need about a third of the chip. At a lower clock it is busier with the same work: so a try after a minute too.) */
    if (twice_60 && s.lv == 1) fits = work < want * 0.8 && (gpu < 60 || now - s.down_at > 60000000000ull);
    s.good = fits ? s.good + 1 : 0;
    if (s.good < 3) return;
    s.lv--; s.good = 0; s.tried = 1; s.up_at = now;
    if (twice_60 && s.lv == 1) s.down_at = now;
    usf_fg_pause = pause_now(now);
    w64_log("[steady] main thread %.1f ms, GPU %d%%: %d fps now%s", work, gpu, rates[s.lv], step_name());
}

/* At each Present, before the wait: the rate to hold. */
int usf_rate(uint64_t now, int cap, int steady) {
    if (!s.start) {
        const char *hz = getenv("W64_DISPLAY_HZ");
        const char *twice = getenv("W64_FG_TWICE");
        if (twice && *twice == '1') { rates[1] = 60; rates[2] = 30; twice_60 = 1; }
        else if (hz && *hz && atoi(hz) < 110) { rates[1] = 40; lowest = 1; }
        s.start = now; s.cpu = main_cpu_ns();
    }
    static int made = -1;
    if (made < 0) { const char *f = getenv("W64_FG"); made = f && *f == '1'; }
    const int pairs = made && !steady && cap == 30;
    const int even20 = cap == 30 && !steady && ((usf_test & 2) || (usf_calm && !usf_test));
    int target = steady ? rates[s.lv] : even20 || (pairs && calm20) ? 20 : cap;
    int film = film_present(now, target);                /* a film is on the screen: its rate, and nothing is judged by it */
    if (film) { s.start = now; s.cpu = main_cpu_ns(); s.frames = 0; return film; }
    s.frames++;
    /* A burst, an alien's power for example, is over before the 12 s of judge(): the made pictures stop within a second and come back
     * 4 s after the last slow second. */
    if (twice_60 && s.lv == 0 && steady) {
        static uint64_t from; static int n, told;
        n++;
        if (now - from >= 700000000ull) {
            double f = n / ((double)(now - from) / 1e9);
            if (from && now - from < 1500000000ull && f > 10 && f < 60 * 0.87) {
                if (now >= burst_until && told < 40) { told++; w64_log("[steady] %.0f fps: made pictures paused for the moment", f); }
                burst_until = now + 4000000000ull;
            }
            from = now; n = 0;
        }
    }
    usf_fg_pause = pause_now(now);
    if (now - s.start >= 4000000000ull) {
        uint64_t c = main_cpu_ns();
        double t = (double)(now - s.start) / 1e9;
        const double work = c > s.cpu ? (double)(c - s.cpu) / 1e6 / s.frames : 0;
        judge(now, target, steady, s.frames / t, work, usf_gpu_busy);
        ease(now, target, s.frames / t, work);
        if (pairs) { hot_and_slow(now, s.frames / t, work, usf_gpu_busy); target = calm20 || even20 ? 20 : cap; }
        s.start = now; s.cpu = c; s.frames = 0;
        if (steady) target = rates[s.lv];
    }
    usf_fps_now = target;
    return target;
}
