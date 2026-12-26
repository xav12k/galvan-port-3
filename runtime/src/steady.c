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
 * turns out wrong, the next try waits twice as long. */
#include "w64.h"
#include "film.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int32_t usf_main_tid(void);
void gpu_kgsl_faster(void);
extern volatile int usf_hot;                               /* android_perf.c */
volatile int usf_gpu_busy = -1;                           /* percent, from DXVK every 10 s (gpu_boost.c) */

static int rates[3] = { 60, 48, 40 }, lowest = 2;
static struct {
    int lv, frames, bad, good, tried;
    uint64_t start, hold_until, hold, up_at, cpu;
} s;

static uint64_t main_cpu_ns(void) {
    char p[64], b[64];
    snprintf(p, sizeof p, "/proc/self/task/%d/schedstat", usf_main_tid());
    FILE *f = fopen(p, "r");
    unsigned long long v = 0;
    if (f) { if (fgets(b, sizeof b, f)) sscanf(b, "%llu", &v); fclose(f); }
    return v;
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
        /* (On a hot phone not for a chip that is half idle, 0.2.8's log.) */
        if (gpu >= (usf_hot ? 65 : 45) && work < have * 0.8) gpu_kgsl_faster();
        if (!steady || s.bad < 3 || s.lv == lowest) return;
        if (s.tried && now - s.up_at < 40000000000ull) { s.hold = s.hold ? s.hold * 2 : 24000000000ull; if (s.hold > 200000000000ull) s.hold = 200000000000ull; }
        s.hold_until = now + (s.hold ? s.hold : 12000000000ull);
        s.lv++; s.bad = 0; s.tried = 0;
        w64_log("[steady] %.0f fps, main thread %.1f ms, GPU %d%%: %d fps now", fps, work, gpu, rates[s.lv]);
        return;
    }
    s.bad = 0;
    if (!steady) return;
    if (s.tried && now - s.up_at > 60000000000ull) { s.tried = 0; s.hold = 0; }
    if (!s.lv || now < s.hold_until || work <= 0) { s.good = 0; return; }
    double want = 1000.0 / rates[s.lv - 1];
    int fits = work < want * 0.8 && (gpu < 0 || gpu / 100.0 * have < want * 0.85);
    s.good = fits ? s.good + 1 : 0;
    if (s.good < 3) return;
    s.lv--; s.good = 0; s.tried = 1; s.up_at = now;
    w64_log("[steady] main thread %.1f ms, GPU %d%%: %d fps now", work, gpu, rates[s.lv]);
}

/* At each Present, before the wait: the rate to hold. */
int usf_rate(uint64_t now, int cap, int steady) {
    if (!s.start) {
        const char *hz = getenv("W64_DISPLAY_HZ");
        if (hz && *hz && atoi(hz) < 110) { rates[1] = 40; lowest = 1; }
        s.start = now; s.cpu = main_cpu_ns();
    }
    int target = steady ? rates[s.lv] : cap;
    int film = film_present(now, target);                /* a film is on the screen: its rate, and nothing is judged by it */
    if (film) { s.start = now; s.cpu = main_cpu_ns(); s.frames = 0; return film; }
    s.frames++;
    if (now - s.start >= 4000000000ull) {
        uint64_t c = main_cpu_ns();
        double t = (double)(now - s.start) / 1e9;
        judge(now, target, steady, s.frames / t, c > s.cpu ? (double)(c - s.cpu) / 1e6 / s.frames : 0, usf_gpu_busy);
        s.start = now; s.cpu = c; s.frames = 0;
        if (steady) target = rates[s.lv];
    }
    return target;
}
