/* hitch.c - why a picture comes late. The average rate hides it ("24 fps" with every core and the graphics chip half idle), so each
 * place that can hold a picture up adds its time here, and at each Present the time since the last one is looked at:
 *   [late]  a picture that took 1.5 times as long as wanted: which threads worked in that time, and what was compiled, loaded or
 *           waited for (at most 10 of them in 30 s)
 *   [late] 30 s: all pictures of the last 30 s, the time lost, and the sums of the causes
 * The times of different threads overlap; "who" is the thread of the longest one. W64_LATE=0 turns it off. */
#include "w64.h"
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

void hitch_add(int kind, uint64_t t0);                    /* from t0 (w64_now_ns) until now */
void hitch_frame(uint64_t now, int fps);
extern void w64_jit_stats(uint64_t *compiled_out, uint64_t *cached_out);
extern void w64_jit_ahead(uint64_t *total, uint64_t *done, uint64_t *used);

enum { K_GP, K_CP, K_SHADER, K_FILE, K_FILM, K_MEMORY, K_DATA, K_CHIP, K_MEASURE, K_BACK, K_HIDDEN, K_N };
static const char *const kind_name[K_N] = { "graphics programs", "compute programs", "shaders translated", "files read", "film opened",
    "graphics memory", "waited for data of the chip", "waited for the chip", "measuring", "programs in the background", "waited for hidden-or-not answers" };
typedef struct { uint64_t ns, longest; uint32_t n; char who[16]; } cause_t;
static cause_t g_now[K_N], g_sum[K_N];

void hitch_add(int kind, uint64_t t0)
{
    if (kind < 0 || kind >= K_N) return;
    uint64_t d = w64_now_ns() - t0;
    char me[16] = "";
    prctl(PR_GET_NAME, me, 0, 0, 0);
    if ((kind == K_GP || kind == K_CP) && !strncmp(me, "dxvk-", 5) && strcmp(me, "dxvk-cs")) kind = K_BACK;
    cause_t *c = &g_now[kind];
    __atomic_add_fetch(&c->ns, d, __ATOMIC_RELAXED);
    __atomic_add_fetch(&c->n, 1, __ATOMIC_RELAXED);
    if (d > __atomic_load_n(&c->longest, __ATOMIC_RELAXED)) { __atomic_store_n(&c->longest, d, __ATOMIC_RELAXED); memcpy(c->who, me, 16); }
}

/* ---- the busiest threads: looked for every 5 s by a thread of its own, their clocks read at each picture ---- */
#define MAXT 14
typedef struct { int tid; char name[16]; } thr_t;
static thr_t g_thr[2][MAXT];
static volatile int g_nthr[2], g_cur;
static uint64_t thread_ns(int tid)
{
    struct timespec t;
    clockid_t id = (clockid_t)((~(unsigned)tid << 3) | 6);  /* CPUCLOCK_PERTHREAD_MASK | CPUCLOCK_SCHED */
    return clock_gettime(id, &t) == 0 ? (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec : 0;
}
static void *look_loop(void *arg)
{
    (void)arg;
    prctl(PR_SET_NAME, "late-look", 0, 0, 0);
    static struct { int tid; uint64_t ns; } old[256], cur[256];
    static struct { int tid; uint64_t d; } top[MAXT];
    int nold = 0;
    for (;;) {
        int n = 0, k = 0;
        DIR *d = opendir("/proc/self/task");
        struct dirent *e;
        while (d && (e = readdir(d)) && n < 256) {
            int tid = atoi(e->d_name);
            if (tid <= 0) continue;
            cur[n].tid = tid; cur[n].ns = thread_ns(tid);
            uint64_t before = 0;
            for (int i = 0; i < nold; i++) if (old[i].tid == tid) { before = old[i].ns; break; }
            uint64_t dn = cur[n].ns - before;
            n++;
            int at = k < MAXT ? k++ : -1;
            if (at < 0) { int lo = 0; for (int i = 1; i < MAXT; i++) if (top[i].d < top[lo].d) lo = i; if (top[lo].d < dn) at = lo; }
            if (at >= 0) { top[at].tid = tid; top[at].d = dn; }
        }
        if (d) closedir(d);
        memcpy(old, cur, sizeof old); nold = n;
        int to = !g_cur;
        for (int i = 0; i < k; i++) {
            char p[64];
            g_thr[to][i].tid = top[i].tid; g_thr[to][i].name[0] = 0;
            snprintf(p, sizeof p, "/proc/self/task/%d/comm", top[i].tid);
            FILE *f = fopen(p, "r");
            if (f) { if (fgets(g_thr[to][i].name, 16, f)) g_thr[to][i].name[strcspn(g_thr[to][i].name, "\n")] = 0; fclose(f); }
        }
        g_nthr[to] = k;
        __atomic_store_n(&g_cur, to, __ATOMIC_RELEASE);
        sleep(5);
    }
    return NULL;
}

static int put_causes(char *b, size_t cap, const cause_t *c, double least_ms)
{
    int len = 0;
    b[0] = 0;
    for (int k = 0; k < K_N; k++) {
        if (c[k].ns < least_ms * 1e6 || len > (int)cap - 90) continue;
        len += snprintf(b + len, cap - (size_t)len, "%s%u %s %.0f ms (%.15s)", len ? ", " : "", c[k].n, kind_name[k], c[k].ns / 1e6, c[k].who);
    }
    return len;
}

/* At each Present, on the thread that presents. */
void hitch_frame(uint64_t now, int fps)
{
    static int on = -1;
    static uint64_t last, from, lost, cpu0[MAXT], jit0, jit_from;
    static int seen = -1, n, late, told, total;
    static uint16_t hist[402];                            /* half milliseconds */
    static double worst;
    if (on < 0) {
        const char *e = getenv("W64_LATE");
        on = !(e && *e == '0');
        pthread_t t;
        if (on && pthread_create(&t, NULL, look_loop, NULL) == 0) pthread_detach(t);
    }
    if (!on || fps <= 0) return;
    cause_t c[K_N];
    for (int k = 0; k < K_N; k++) {
        c[k].ns = __atomic_exchange_n(&g_now[k].ns, 0, __ATOMIC_RELAXED);
        c[k].n = __atomic_exchange_n(&g_now[k].n, 0, __ATOMIC_RELAXED);
        c[k].longest = __atomic_exchange_n(&g_now[k].longest, 0, __ATOMIC_RELAXED);
        memcpy(c[k].who, g_now[k].who, 16);
    }
    int cur = __atomic_load_n(&g_cur, __ATOMIC_ACQUIRE), nt = g_nthr[cur];
    uint64_t d[MAXT];
    for (int i = 0; i < nt; i++) {
        uint64_t v = thread_ns(g_thr[cur][i].tid);
        d[i] = seen == cur && v > cpu0[i] ? v - cpu0[i] : 0;
        cpu0[i] = v;
    }
    seen = cur;
    static uint64_t used_from;
    uint64_t jit = 0, cached = 0, used = 0;
    w64_jit_stats(&jit, &cached);
    w64_jit_ahead(NULL, NULL, &used);
    if (!last) { last = from = now; jit0 = jit_from = jit; used_from = used; return; }
    double ms = (now - last) / 1e6, want = 1000.0 / fps;
    last = now;
    n++;
    int h = (int)(ms * 2); hist[h > 401 ? 401 : h]++;
    if (ms > worst) worst = ms;
    if (ms > want * 1.15) { late++; lost += (uint64_t)((ms - want) * 1e6); }
    for (int k = 0; k < K_N; k++) {
        g_sum[k].ns += c[k].ns; g_sum[k].n += c[k].n;
        if (c[k].longest > g_sum[k].longest) { g_sum[k].longest = c[k].longest; memcpy(g_sum[k].who, c[k].who, 16); }
    }
    char a[700], b[400];
    if (ms > want * 1.5 && told < 10 && total < 160) {
        told++; total++;
        int len = 0;
        b[0] = 0;
        for (int r = 0; r < 5; r++) {
            int m = -1;
            for (int i = 0; i < nt; i++) if (d[i] > 1500000 && (m < 0 || d[i] > d[m])) m = i;
            if (m < 0) break;
            len += snprintf(b + len, sizeof b - (size_t)len, "%s%s %.0f", len ? ", " : "", g_thr[cur][m].name, d[m] / 1e6);
            d[m] = 0;
        }
        put_causes(a, sizeof a, c, 2.0);
        char j[48] = "";
        if (jit > jit0) snprintf(j, sizeof j, ", %u game functions translated", (unsigned)(jit - jit0));
        w64_log("[late] %.0f ms instead of %.0f | worked: %s | %s%s", ms, want, b, a[0] ? a : "nothing known", j);
    }
    jit0 = jit;
    if (now - from < 30000000000ull) return;
    int half = 0, most = 0, s = 0;
    for (int i = 0; i < 402; i++) { s += hist[i]; if (!half && s * 2 >= n) half = i + 1; if (!most && s * 100 >= n * 95) most = i + 1; }
    put_causes(a, sizeof a, g_sum, 10.0);
    w64_log("[late] 30 s: %d pictures, %.1f ms wanted, half in %.1f, 95 of 100 in %.1f, worst %.0f; %d late, %.0f ms lost | %s; %u functions translated, %u taken from the file",
            n, want, half / 2.0, most / 2.0, worst, late, lost / 1e6, a[0] ? a : "no cause known", (unsigned)(jit - jit_from), (unsigned)(used - used_from));
    memset(hist, 0, sizeof hist); memset(g_sum, 0, sizeof g_sum);
    n = late = told = 0; worst = 0; lost = 0; from = now; jit_from = jit; used_from = used;
}
