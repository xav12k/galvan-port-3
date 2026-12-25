/*
 * film.c - a film on the screen (GALVAN's transformation): even pictures.
 *
 * The film has 30 pictures a second and a clock of its own; the game asks for "the picture for now" once in each of its pictures.
 * Its pictures come at 30, 40 or 48 a second, some a little early, some late: a film picture is shown for one, two or no
 * pictures of the game in turn, and that is seen as stutter, however high the frame rate. So while a film can be seen:
 *   - the game runs at the film's own rate (25 to 30), one picture of the game for each of the film;
 *   - the film's clock goes on by one picture for each picture of the game, not with the time in between; when it is most of a
 *     picture away from the real time (and the sound), it skips one or waits for one;
 *   - no made pictures (frame generation): between two cuts of a film they are a smear.
 * "Can be seen": the pixels drawn read a texture of exactly the film's size (d3d11_context.cpp). Behind the game's back the film
 * often runs on when it is not on the screen any more; then all of this is off.
 */
#include "w64.h"
#include "film.h"
#include <math.h>
#include <sys/syscall.h>
#include <unistd.h>

volatile int film_w, film_h;                              /* the film that plays (0: none) */
static volatile uint64_t g_given;                         /* when its last picture was given to the game */
static volatile double g_fps;
static volatile uint32_t g_present, g_seen;
static volatile int g_pace = 30;                          /* pictures a second the game is held at */
static volatile uint32_t g_tick; static uint64_t g_tick_at;
static int g_shown, g_skips, g_waits; static uint64_t g_from;
int32_t usf_main_tid(void);

void film_given(int w, int h, double fps) { film_w = w; film_h = h; g_fps = fps; g_given = w64_now_ns(); }
void film_seen(void) { g_seen = g_present; }
int film_covers(void) { return film_w && g_shown > 1 && g_present - g_seen <= 2; }

/* At each Present; the rate to hold the game at, or 0. */
int film_present(uint64_t now, int target)
{
    g_present++;
    if (film_w && now > g_given + 500000000ull) film_w = 0;
    int on = film_w && g_present - g_seen <= 2 && g_present > 2;
    if (on) { if (!g_shown++) g_from = now; }
    else if (g_shown) {
        double t = (double)(now - g_from) / 1e9;
        if (g_shown > 15) w64_log("[film] on the screen for %.1f s: %.1f game pictures a second, %d film pictures left out, %d shown twice", t, g_shown / (t > 0 ? t : 1), g_skips, g_waits);
        g_shown = g_skips = g_waits = 0;
    }
    int r = on && g_fps > 24.5 && g_fps < 30.5 && target >= 30 ? (int)(g_fps + 0.5) : 0;
    g_pace = r ? r : target;
    return r;
}

/* The game's main loop has read all its messages: its next picture begins. */
void film_tick(void)
{
    static __thread int me;
    if (!me) me = (int32_t)syscall(SYS_gettid) == usf_main_tid() ? 1 : -1;
    if (me < 0) return;
    uint64_t t = w64_now_ns();
    if (t - g_tick_at < 6000000) return;
    g_tick_at = t; g_tick++;
}

/* The film's time for the game (µs); wall: the real one. */
int64_t film_time(film_clock_t *f, int64_t wall, int gen, double rate, double fps)
{
    const double step = 1e6 / (fps > 1 ? fps : 30), frame = 1e6 / g_pace * rate;
    const uint32_t tick = g_tick, n = tick - f->tick;
    const int same = fabs(frame / step - 1) < 0.02;         /* one for one */
    const double half = same ? (floor((double)wall / step) + 0.5) * step : (double)wall;
    if (!tick || g_shown < 2) { f->gen = 0; return wall; }
    if (f->gen != gen || n > 4 || fabs((double)wall - f->t) > 4 * step) { f->gen = gen; f->tick = tick; f->t = half; return (int64_t)f->t; }
    if (!n) return (int64_t)f->t;
    f->tick = tick;
    const double before = f->t;
    f->t += n * frame;
    const double off = (double)wall - f->t;
    if (off > 0.8 * step) { f->t += step; g_skips++; }
    else if (off < -0.8 * step) { f->t -= step; g_waits++; }
    else if (!same) f->t += off * 0.05;
    if (f->t < before) f->t = before;
    return (int64_t)f->t;
}
