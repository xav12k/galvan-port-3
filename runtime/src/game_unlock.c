/*
 * game_unlock.c - the cheat codes: all aliens, crystals. At the end: the preview picture in the game's menu.
 *
 * GALVAN keeps every alien with its tags (Gameplay.State.Available, .Enabled, .CanUnlock, .Unlocked). The button runs the game's own
 * function "Unlock Character" for each one that is available, the way its vending machine does (type "Form"), on the game's main
 * thread, through Unreal's own way of running a function by its name (ProcessEvent). Then it counts. If nothing changed, it has
 * Unreal add the tag "Unlocked" itself. Aliens without any tag are not finished in the game: they are left alone.
 * At the end, and only if there is no saved game yet, the game's own "Save GALVAN" is run, so that they stay.
 *
 * (0.3.9 gave the console's command "Unlock All": it does nothing in 0.19.4, and it ran "Unlock Character" without the type.)
 * Nothing in the game's files is changed. The addresses are those of GALVAN 0.19.4; with another version the button says so.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <pthread.h>
#include <stdatomic.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#include <strings.h>

#ifndef UNLOCK_OBJECTS
#define UNLOCK_OBJECTS 0x149404e50ull                     /* the list of all objects, see game_look.c */
#define UNLOCK_NAMES   0x149321300ull                     /* the name table */
#endif
#define RUN_FUNCTION 0x1415bf7d0ull                       /* UObject::ProcessEvent(object, function, parameters) */
#define RUN_SLOT     0x260                                /* its place in an object's table of functions */

void w64_unlock_start(int others);                        /* others: also those that the game has not switched on */
void w64_unlock_state(int out[3]);                        /* 0 nothing, 1 at work, 2 done, 3 not in the game yet, 4 did not work; unlocked; all */
void w64_unlock_tick(CPU *c);                             /* user32.c: on the game's main thread */
_Atomic int w64_unlock_waiting;
void w64_crystals_start(void);                            /* the button MAX CRYSTALS */
void w64_crystals_state(int out[3]);                      /* the same states; how many there are now; 0 */

static int get(uint64_t at, void *to, size_t n)
{
    struct iovec l = { to, n }, r = { (void *)(uintptr_t)at, n };
    if (at < 0x10000 || syscall(SYS_process_vm_readv, getpid(), &l, 1UL, &r, 1UL, 0UL) != (long)n) { memset(to, 0, n); return 0; }
    return 1;
}
static uint64_t g64(uint64_t a) { uint64_t v; get(a, &v, 8); return v; }
static uint32_t g32(uint64_t a) { uint32_t v; get(a, &v, 4); return v; }
static uint32_t g16(uint64_t a) { uint16_t v; get(a, &v, 2); return v; }
static const char *name_of(uint32_t id, char *b, size_t cap)
{
    const uint64_t block = g64(UNLOCK_NAMES + 0x10 + 8 * (uint64_t)(id >> 16)), at = block + 2 * (uint64_t)(id & 0xFFFF);
    uint16_t h;
    b[0] = 0;
    if (!block || !get(at, &h, 2) || (h & 1)) return b;
    size_t n = h >> 6;
    if (n >= cap) n = cap - 1;
    if (!get(at + 2, b, n)) n = 0;
    b[n] = 0;
    return b;
}
#define NM(at, b) name_of(g32(at), b, sizeof b)
static uint64_t object(uint32_t i)
{
    const uint64_t chunk = g64(g64(UNLOCK_OBJECTS) + 8 * (uint64_t)(i >> 16));
    return chunk ? g64(chunk + 24 * (uint64_t)(i & 0xFFFF)) : 0;
}
static int alive(uint64_t o) { return o && object(g32(o + 0x0C)) == o; }
static uint64_t function(uint64_t cls, const char *name)
{
    char b[128];
    for (int up = 0; cls && up < 24; up++, cls = g64(cls + 0x40)) {
        uint64_t f = g64(cls + 0x48);
        for (int i = 0; f && i < 4000; i++, f = g64(f + 0x28)) if (!strcmp(NM(f + 0x18, b), name)) return f;
    }
    return 0;
}
static uint64_t variable(uint64_t cls, const char *name)
{
    char b[128];
    for (int up = 0; cls && up < 24; up++, cls = g64(cls + 0x40)) {
        uint64_t p = g64(cls + 0x50);
        for (int i = 0; p && i < 4000; i++, p = g64(p + 0x18)) if (!strcmp(NM(p + 0x20, b), name)) return p;
    }
    return 0;
}

/* ------------------------------------------------------------------ one call on the game's main thread */
static struct { uint64_t obj, fn; uint8_t *parms; uint64_t list, list_is, at; size_t n; } g_job;   /* at: goes into the parameters and back */
static _Atomic int g_done;
typedef struct { uint64_t obj, fn; uint8_t *parms; } call_t;
static struct { call_t *c; int n; } g_more;               /* or several, one after the other */
void w64_unlock_tick(CPU *c)
{
    if (atomic_load_explicit(&w64_unlock_waiting, memory_order_acquire) != 1) return;
    atomic_store(&w64_unlock_waiting, 0);
    int ok = 0;
    if (g_more.n) {
        const uint64_t r[4] = { c->rcx, c->rdx, c->r8, c->r9 };
        for (int i = 0; i < g_more.n; i++) {
            const call_t *m = &g_more.c[i];
            const uint64_t run = alive(m->obj) && alive(m->fn) ? g64(g64(m->obj) + RUN_SLOT) : 0;
            if (run >= 0x140001000ull && run < 0x147255000ull) w64_call(c, run, 3, m->obj, m->fn, (uint64_t)(uintptr_t)m->parms);
        }
        c->rcx = r[0]; c->rdx = r[1]; c->r8 = r[2]; c->r9 = r[3];
        g_more.n = 0;
        atomic_store_explicit(&g_done, 1, memory_order_release);
        return;
    }
    const uint64_t run = alive(g_job.obj) && alive(g_job.fn) ? g64(g64(g_job.obj) + RUN_SLOT) : 0;
    if (g_job.at && g64(g_job.list) != g_job.list_is) { }                                          /* the list has moved: not now */
    else if (run >= 0x140001000ull && run < 0x147255000ull) {
        if (g_job.at) memcpy(g_job.parms, (void *)(uintptr_t)g_job.at, g_job.n);
        const uint64_t r[4] = { c->rcx, c->rdx, c->r8, c->r9 };
        w64_call(c, run, 3, g_job.obj, g_job.fn, (uint64_t)(uintptr_t)g_job.parms);
        c->rcx = r[0]; c->rdx = r[1]; c->r8 = r[2]; c->r9 = r[3];
        if (g_job.at) memcpy((void *)(uintptr_t)g_job.at, g_job.parms, g_job.n);
        ok = 1;
    }
    atomic_store_explicit(&g_done, ok ? 1 : -1, memory_order_release);
}
/* Runs it and waits for the end. The parameters stay (they are never freed: the game may still hold something out of them). */
static int run_one(uint64_t obj, uint64_t fn, uint8_t *parms, uint64_t list, uint64_t list_is, uint64_t at, size_t n);
static pthread_mutex_t g_one = PTHREAD_MUTEX_INITIALIZER;   /* (the menu's thread asks too) */
static int run_with(uint64_t obj, uint64_t fn, uint8_t *parms, uint64_t list, uint64_t list_is, uint64_t at, size_t n)
{
    pthread_mutex_lock(&g_one);
    const int ok = run_one(obj, fn, parms, list, list_is, at, n);
    pthread_mutex_unlock(&g_one);
    return ok;
}
static int run_many(call_t *c, int n)                     /* a few in each picture, so that none takes long */
{
    int ok = 1;
    for (int i = 0; ok && i < n; i += 12) {
        pthread_mutex_lock(&g_one);
        g_more.c = c + i; g_more.n = n - i < 12 ? n - i : 12;
        ok = run_one(0, 0, NULL, 0, 0, 0, 0);
        g_more.n = 0;
        pthread_mutex_unlock(&g_one);
    }
    return ok;
}
static int run_one(uint64_t obj, uint64_t fn, uint8_t *parms, uint64_t list, uint64_t list_is, uint64_t at, size_t n)
{
    g_job.obj = obj; g_job.fn = fn; g_job.parms = parms; g_job.list = list; g_job.list_is = list_is; g_job.at = at; g_job.n = n;
    atomic_store(&g_done, 0);
    atomic_store_explicit(&w64_unlock_waiting, 1, memory_order_release);
    for (int i = 0; i < 2000; i++) {
        const int d = atomic_load_explicit(&g_done, memory_order_acquire);
        if (d) return d > 0;
        usleep(5000);
    }
    int still = 1;
    if (atomic_compare_exchange_strong(&w64_unlock_waiting, &still, 0)) { w64_log("[unlock] the game's main thread does not answer"); return 0; }
    while (!atomic_load_explicit(&g_done, memory_order_acquire)) usleep(20000);                   /* it has begun: wait for the end */
    return atomic_load(&g_done) > 0;
}

static int run(uint64_t obj, uint64_t fn, uint8_t *parms) { return run_with(obj, fn, parms, 0, 0, 0, 0); }

/* the number of a name in Unreal's table; 0 if it has none */
static uint32_t name_id(const char *name)
{
    const size_t want = strlen(name);
    const uint32_t blocks = g32(UNLOCK_NAMES + 8);
    static uint8_t b[0x20000 + 2048];
    for (uint32_t k = 0; k <= blocks && k < 8192; k++) {
        const uint64_t at = g64(UNLOCK_NAMES + 0x10 + 8 * (uint64_t)k);
        if (!at) break;
        size_t have = 0;
        while (have < 0x20000 && get(at + have, b + have, 4096)) have += 4096;
        for (size_t i = 0; i + 2 <= have;) {
            uint16_t h;
            memcpy(&h, b + i, 2);
            const size_t n = h >> 6;
            if (!n) break;
            if (!(h & 1) && n == want && i + 2 + n <= have && !strncasecmp((char *)b + i + 2, name, n)) return k << 16 | (uint32_t)(i / 2);
            i += 2 + n * (h & 1 ? 2 : 1);
            i += i & 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ parameters */
#define P_PARM 0x80u
#define P_OUT  0x100u
#define P_RET  0x400u
static uint8_t *room_for(uint64_t fn)
{
    const size_t n = ((size_t)g16(fn + 0xB6) + 64 + 63) & ~(size_t)63;
    uint8_t *p = aligned_alloc(64, n);
    if (p) memset(p, 0, n);
    return p;
}
/* the next parameter of that kind that goes in (out = 0) or comes out (out = 1) */
static uint64_t parm(uint64_t fn, const char *name, const char *kind, int out)
{
    char b[128];
    uint64_t p = g64(fn + 0x50);
    for (int i = 0; p && i < 64; i++, p = g64(p + 0x18)) {
        const uint32_t f = g32(p + 0x38);
        if (!(f & P_PARM)) continue;
        if (out ? !(f & P_OUT) : (f & P_RET) != 0) continue;
        if (name && strcmp(NM(p + 0x20, b), name)) continue;
        if (kind && !strstr(NM(g64(p + 8), b), kind)) continue;
        return p;
    }
    return 0;
}
static int set_parm(uint64_t fn, uint8_t *parms, const char *name, const void *v, size_t n)
{
    const uint64_t p = parm(fn, name, NULL, 0);
    if (!p || g32(p + 0x34) < n) return 0;
    memcpy(parms + g32(p + 0x44), v, n);
    return 1;
}
static void tell_function(uint64_t fn)
{
    char line[900], b[128], k[64];
    int n = snprintf(line, sizeof line, "%s(", NM(fn + 0x18, b));
    uint64_t p = g64(fn + 0x50);
    for (int i = 0; p && i < 24 && n < (int)sizeof line - 220; i++, p = g64(p + 0x18)) {
        const uint32_t f = g32(p + 0x38);
        if (f & P_PARM) n += snprintf(line + n, sizeof line - (size_t)n, "%s%s %s", f & P_OUT ? " out " : " ", NM(g64(p + 8), k), NM(p + 0x20, b));
    }
    w64_log("[unlock]   %s )", line);
}

/* ------------------------------------------------------------------ the list of aliens */
typedef struct { uint64_t at, tags; } alien_t;            /* its key (40 bytes: which file it is) and its tags */
static uint64_t g_list, g_list_is;                        /* where the game keeps the list, and where its pieces are */
static alien_t g_rest[256];                               /* aliens without a tag that have a character to turn into */
static int g_rests;
static int g_unfinished;                                  /* aliens without a tag */
static int has_tag(uint64_t tags, const char *yes, const char *no)
{
    char b[128];
    const uint64_t d = g64(tags); const int n = (int)g32(tags + 8);
    for (int i = 0; i < n && i < 32; i++) if (strcasestr(NM(d + 8 * (uint64_t)i, b), yes) && !(no && strcasestr(b, no))) return 1;
    return 0;
}
/* those that are only a name in 0.19.4: no character (TBP_...) in the game's list of files */
static int has_character(const char *n)
{
    static const char *const no[] = { "Eyeguy", "Astrodactyl", "Atomix", "BallWeevil", "Gutrot", "KickinHawk", "PeskyDust", "Toepick",
        "Walkatrout", "Whampire", "Gax", "Overflow", "Slapback" };
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) if (strcasestr(n, no[i])) return 0;
    return 1;
}
static int entries(uint64_t game, uint64_t cls, const char *map, alien_t *to, int cap)
{
    char b[128];
    const uint64_t p = variable(cls, map);
    if (!p) return 0;
    const uint64_t at = game + g32(p + 0x44), d = g64(at);
    const int n = (int)g32(at + 8), vo = (int)g32(p + 0x80), sz = (int)g32(p + 0x8C);
    int m = 0;
    g_list = at; g_list_is = d; g_unfinished = g_rests = 0;
    if (sz < 48 || sz > 4096 || vo < 40 || vo + 32 > sz) return 0;
    for (int i = 0; i < n && i < 1000 && m < cap; i++) {
        const uint64_t e = d + (uint64_t)i * (uint64_t)sz;
        if (!*NM(e + 16, b) || !strcmp(b, "None")) continue;
        if ((int)g32(e + (uint64_t)vo + 8) <= 0) {
            g_unfinished++;
            if (has_character(b) && g_rests < 256) g_rest[g_rests++] = (alien_t){ e, e + (uint64_t)vo };
            continue;
        }
        to[m++] = (alien_t){ e, e + (uint64_t)vo };
    }
    return m;
}
static int aliens(uint64_t game, uint64_t cls, alien_t *to, int cap) { return entries(game, cls, "Transformations", to, cap); }
static int count_open(const alien_t *a, int n)
{
    int m = 0;
    for (int i = 0; i < n; i++) m += has_tag(a[i].tags, "State.Unlocked", NULL);
    return m;
}
/* which tags there are, and how often: tells whether something changed */
static void tell_tags(const char *when, const alien_t *a, int n)
{
    static struct { char s[96]; int n; } t[40];
    char line[1400], b[128];
    int m = 0, k = 0;
    for (int i = 0; i < n; i++) {
        const uint64_t d = g64(a[i].tags); const int c = (int)g32(a[i].tags + 8);
        for (int j = 0; j < c && j < 32; j++) {
            int x = 0;
            NM(d + 8 * (uint64_t)j, b);
            while (x < m && strncmp(t[x].s, b, sizeof t[x].s - 1)) x++;
            if (x == m) { if (m == 40) continue; snprintf(t[m].s, sizeof t[m].s, "%.95s", b); t[m++].n = 0; }
            t[x].n++;
        }
    }
    line[0] = 0;
    for (int i = 0; i < m && k < (int)sizeof line - 120; i++) k += snprintf(line + k, sizeof line - (size_t)k, " %s x%d", t[i].s, t[i].n);
    w64_log("[unlock] %s: %d aliens, %d unlocked, %d more not finished in the game; tags:%s", when, n, count_open(a, n), g_unfinished, line);
}

/* ------------------------------------------------------------------ */
static _Atomic int g_state, g_have, g_all;
static uint64_t g_game, g_tags;                           /* the game's main object, Unreal's helper for tags */
static void look(void)
{
    char a[128];
    const uint32_t num = g32(UNLOCK_OBJECTS + 0x14);
    g_game = g_tags = 0;
    if (num < 1000 || num > 8000000) return;
    for (uint32_t i = 0; i < num && !(g_game && g_tags); i++) {
        const uint64_t o = object(i), k = o ? g64(o + 0x10) : 0;
        if (!k) continue;
        const int first = (g32(o + 8) & 0x10) != 0;       /* the pattern of its class, not a real one */
        NM(k + 0x18, a);
        if (!strcmp(a, "Galvan_GameInstance_C")) { if (!first) g_game = o; }
        else if (!strcmp(a, "BlueprintGameplayTagLibrary")) { if (first) g_tags = o; }
    }
}
/* the game's own way, for one alien */
static int by_game(uint64_t fn, uint64_t key, uint32_t form, const alien_t *a)
{
    const uint32_t type[2] = { form, 0 };
    uint8_t *p = room_for(fn);
    return p && get(a->at, p + g32(key + 0x44), 40) && set_parm(fn, p, "Type", type, 8) && run(g_game, fn, p);
}
static int all_by_game(uint64_t cls, const alien_t *a, int n)
{
    const uint64_t fn = function(cls, "Unlock Character"), key = fn ? parm(fn, NULL, "SoftObjectProperty", 0) : 0;
    const uint32_t form = name_id("Form");
    if (fn) tell_function(fn);
    if (!key || g32(key + 0x34) != 40 || !form) { w64_log("[unlock] the game's own way is not there (type %u)", form); return 0; }
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (has_tag(a[i].tags, "State.Unlocked", NULL)) continue;
        if (g64(g_list) != g_list_is) { w64_log("[unlock] the list has moved after %d", m); return m; }
        if (!by_game(fn, key, form, &a[i])) return m;
        m++;
        usleep(60000);
        if (m == 3 && !has_tag(a[i].tags, "State.Unlocked", NULL)) {      /* it may take a moment */
            usleep(700000);
            if (!has_tag(a[i].tags, "State.Unlocked", NULL)) { w64_log("[unlock] the game's own way changes nothing"); return m; }
        }
    }
    w64_log("[unlock] %d aliens the game's own way", m);
    return m;
}
/* the tag itself, added by Unreal: it owns the memory of the list */
static void all_by_tag(const alien_t *a, int n)
{
    const uint64_t fn = g_tags ? function(g64(g_tags + 0x10), "AddGameplayTag") : 0;
    const uint64_t box = fn ? parm(fn, "TagContainer", NULL, 0) : 0;
    const uint32_t tag[2] = { name_id("Gameplay.State.Unlocked"), 0 };
    if (!box || g32(box + 0x44) || g32(box + 0x34) != 32 || !tag[0]) { w64_log("[unlock] no way to add a tag"); return; }
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (has_tag(a[i].tags, "State.Unlocked", NULL)) continue;
        uint8_t *p = room_for(fn);
        if (!p || !set_parm(fn, p, "Tag", tag, 8) || !run_with(g_tags, fn, p, g_list, g_list_is, a[i].tags, 32)) break;
        m++;
    }
    w64_log("[unlock] the tag added to %d aliens", m);
}
/* the aliens that the game has not switched on: all four tags, the way the others have them */
static void the_rest(void)
{
    static const char *const tags[] = { "Gameplay.State.Available", "Gameplay.State.Enabled", "Gameplay.State.CanUnlock", "Gameplay.State.Unlocked" };
    char b[128], line[1200];
    const uint64_t fn = g_tags ? function(g64(g_tags + 0x10), "AddGameplayTag") : 0;
    const uint64_t box = fn ? parm(fn, "TagContainer", NULL, 0) : 0;
    uint32_t id[4];
    int k = 0;
    line[0] = 0;
    for (int i = 0; i < g_rests && k < (int)sizeof line - 130; i++) k += snprintf(line + k, sizeof line - (size_t)k, " %s", NM(g_rest[i].at + 16, b));
    w64_log("[unlock] %d without a tag, %d of them with a character:%s", g_unfinished, g_rests, line);
    for (int t = 0; t < 4; t++) if (!(id[t] = name_id(tags[t]))) { w64_log("[unlock] no tag %s", tags[t]); return; }
    if (!box || g32(box + 0x44) || g32(box + 0x34) != 32) { w64_log("[unlock] no way to add a tag"); return; }
    for (int i = 0; i < g_rests; i++) for (int t = 0; t < 4; t++) {
        const uint32_t tag[2] = { id[t], 0 };
        uint8_t *p = room_for(fn);
        if (!p || !set_parm(fn, p, "Tag", tag, 8) || !run_with(g_tags, fn, p, g_list, g_list_is, g_rest[i].tags, 32)) return;
    }
}
/* The Omnitrixes: the same kind of list, "Unlock Omnitrix" is the game's function. In the game's menu they are bought with crystals
 * by holding UNLOCK; a code of their own opens them all. Those without a tag are not finished in the game. */
static _Atomic int g_ostate, g_ohave, g_oall;
static int omnitrixes(uint64_t cls)
{
    static alien_t a[64];
    char b[128], line[900];
    int n = entries(g_game, cls, "Omnitrixes", a, 64), k = 0;
    line[0] = 0;
    for (int i = 0; i < n && k < (int)sizeof line - 130; i++) k += snprintf(line + k, sizeof line - (size_t)k, " %s%s", NM(a[i].at + 16, b), has_tag(a[i].tags, "State.Unlocked", NULL) ? " (open)" : "");
    w64_log("[omnitrix] %d, %d more without a tag:%s", n, g_unfinished, line);
    if (!n) return 3;
    tell_tags("omnitrixes before", a, n);
    atomic_store(&g_oall, n); atomic_store(&g_ohave, count_open(a, n));
    if (count_open(a, n) == n) return 2;
    const uint64_t fn = function(cls, "Unlock Omnitrix"), key = fn ? parm(fn, NULL, "SoftObjectProperty", 0) : 0;
    if (fn) tell_function(fn);
    for (int i = 0; key && g32(key + 0x34) == 40 && i < n; i++) {
        if (has_tag(a[i].tags, "State.Unlocked", NULL)) continue;
        uint8_t *p = room_for(fn);
        if (g64(g_list) != g_list_is || !p || !get(a[i].at, p + g32(key + 0x44), 40) || !run(g_game, fn, p)) break;
        usleep(60000);
    }
    usleep(500000);
    n = entries(g_game, cls, "Omnitrixes", a, 64);
    if (n && count_open(a, n) < n) { all_by_tag(a, n); usleep(200000); n = entries(g_game, cls, "Omnitrixes", a, 64); }
    tell_tags("omnitrixes after", a, n);
    atomic_store(&g_ohave, count_open(a, n));
    return n && count_open(a, n) == n ? 2 : 4;
}
/* The powers: the features of the Omnitrixes ("Features": ultimate forms, master control, ...) and what each alien can do ("Abilities").
 * The same kind of list again. The features go the game's way first, because the Omnitrix that is worn listens to it. */
static _Atomic int g_pstate, g_phave, g_pall;
static void features_by_game(uint64_t cls, const alien_t *a, int n)
{
    static const char *const way[] = { "Unlock Feature", "Set Feature Unlocked" };
    char b[128];
    for (int w = 0; w < 2; w++) {
        const uint64_t fn = function(cls, way[w]), key = fn ? parm(fn, NULL, "SoftObjectProperty", 0) : 0;
        if (fn) tell_function(fn);
        if (!key || g32(key + 0x34) != 40) continue;
        for (int i = 0; i < n; i++) {
            if (has_tag(a[i].tags, "State.Unlocked", NULL)) continue;
            uint8_t *p = room_for(fn);
            if (g64(g_list) != g_list_is || !p || !get(a[i].at, p + g32(key + 0x44), 40)) return;
            uint64_t q = g64(fn + 0x50);
            for (int k = 0; q && k < 24; k++, q = g64(q + 0x18)) {                 /* yes to "unlocked", no to a message about it */
                const uint32_t f = g32(q + 0x38);
                if ((f & P_PARM) && !(f & P_RET) && !strcmp(NM(g64(q + 8), b), "BoolProperty") && !strcasestr(NM(q + 0x20, b), "notif") && !strcasestr(b, "show")) p[g32(q + 0x44)] = 1;
            }
            if (!run(g_game, fn, p)) return;
            usleep(60000);
        }
        usleep(300000);
        if (count_open(a, n) == n) return;
    }
}
static int powers(uint64_t cls)
{
    static const char *const map[] = { "Features", "Abilities" };
    static alien_t a[512];
    char b[128];
    static char line[2600];
    int all = 0, open = 0;
    for (int w = 0; w < 2; w++) {
        int n = entries(g_game, cls, map[w], a, 512), k = 0;
        line[0] = 0;
        for (int i = 0; i < n && w == 0; i++) k += snprintf(line + k, sizeof line - (size_t)k, " %s%s", NM(a[i].at + 16, b), has_tag(a[i].tags, "State.Unlocked", NULL) ? " (open)" : "");
        w64_log("[powers] %s: %d, %d more without a tag:%s", map[w], n, g_unfinished, line);
        if (!n) continue;
        tell_tags(map[w], a, n);
        if (w == 0 && count_open(a, n) < n) { features_by_game(cls, a, n); n = entries(g_game, cls, map[w], a, 512); }
        if (count_open(a, n) < n) { all_by_tag(a, n); usleep(200000); n = entries(g_game, cls, map[w], a, 512); }
        tell_tags(map[w], a, n);
        all += n; open += count_open(a, n);
        atomic_store(&g_pall, all); atomic_store(&g_phave, open);
    }
    return !all ? 3 : open == all ? 2 : 4;
}
/* which features each Omnitrix has: the ultimate forms need one that knows them */
static void who_has_what(void)
{
    char b[128], line[900];
    const uint32_t num = g32(UNLOCK_OBJECTS + 0x14);
    for (uint32_t i = 0; i < num && i < 4000000; i++) {
        const uint64_t o = object(i);
        if (!o || strncmp(NM(o + 0x18, b), "DA_", 3)) continue;
        if (!strstr(b, "Prototype") && !strstr(b, "Recalibrated") && !strstr(b, "Ultimatrix") && !strstr(b, "Official")) continue;
        const uint64_t f = variable(g64(o + 0x10), "Features");
        if (!f || strcmp(NM(g64(f + 8), line), "ArrayProperty")) continue;
        const uint64_t at = o + g32(f + 0x44), d = g64(at);
        const int n = (int)g32(at + 8);
        int k = snprintf(line, sizeof line, "%s:", b);
        for (int j = 0; j < n && j < 16; j++) k += snprintf(line + k, sizeof line - (size_t)k, " %s", NM(d + 40 * (uint64_t)j + 16, b));
        w64_log("[powers] %s", line);
    }
}
int w64_save_seen;                                        /* game_look.c: there is a saved game, or was one written */
static void save(uint64_t cls)
{
    const uint64_t fn = function(cls, "Save GALVAN");
    if (!fn) return;
    tell_function(fn);
    if (w64_save_seen) { w64_log("[unlock] there is a saved game: left to the game"); return; }
    if (parm(fn, NULL, NULL, 0)) { w64_log("[unlock] not saved: it wants to know something"); return; }
    uint8_t *p = room_for(fn);
    w64_log("[unlock] the game is asked to save: %s", p && run(g_game, fn, p) ? "done" : "no");
}
static void *unlock_main(void *u)
{
    const int others = u != NULL;
    prctl(PR_SET_NAME, "IO-unlock", 0, 0, 0);
    static alien_t a[512];
    static const uint8_t is[] = { 0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x00 };
    int result = 4;
    if (g_nmods <= 0 || g_mods[0].base != 0x140000000ull || g_mods[0].size < 0x9f00000 || memcmp((void *)(uintptr_t)RUN_FUNCTION, is, sizeof is)) {
        w64_log("[unlock] another version of the game");
        goto end;
    }
    look();
    const uint64_t cls = g_game ? g64(g_game + 0x10) : 0;
    int n = cls ? aliens(g_game, cls, a, 512) : 0;
    if (!n) { w64_log("[unlock] no list of aliens yet"); result = 3; goto end; }
    if (g64(g64(g_game) + RUN_SLOT) != RUN_FUNCTION) { w64_log("[unlock] the game's table of functions is another one"); goto end; }
    tell_tags("before", a, n);
    const int before = count_open(a, n);
    int now = before;
    atomic_store(&g_all, n); atomic_store(&g_have, now);
    for (int go = 0; go < 3 && now < n; go++) {
        if (go == 1 && now == before) continue;           /* (again only if the list moved on the way) */
        if (go < 2) all_by_game(cls, a, n);
        else all_by_tag(a, n);
        usleep(500000);
        n = aliens(g_game, cls, a, 512); now = count_open(a, n);
        tell_tags(go < 2 ? "after the game's own way" : "after the tag", a, n);
    }
    atomic_store(&g_all, n); atomic_store(&g_have, now);
    if (others) {
        if (!g_rests) w64_log("[unlock] no others");
        the_rest();
        usleep(300000);
        n = aliens(g_game, cls, a, 512); now = count_open(a, n);
        tell_tags("with the others", a, n);
        atomic_store(&g_all, n); atomic_store(&g_have, now);
    }
    if (now > before) save(cls);
    result = n && now == n ? 2 : 4;
end:
    atomic_store(&g_state, result);
    return NULL;
}
/* ------------------------------------------------------------------ crystals */
/* The game calls them Money: a number in its main object (500 at the start), which its rewards raise with "Increase Money". The button
 * runs that function with what is missing to 9,999,999, so that the menus hear of it; only if nothing changes the number itself is set. */
#ifndef CRYSTALS
#define CRYSTALS 9999999ll
#endif
static _Atomic int g_cstate, g_cnow;
static void *crystals_main(void *u)
{
    (void)u;
    prctl(PR_SET_NAME, "IO-crystals", 0, 0, 0);
    static const uint8_t is[] = { 0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x00 };
    static const char *const kind[] = { "Int64Property", "IntProperty", "DoubleProperty", "FloatProperty" };
    char b[128];
    int result = 4;
    if (g_nmods <= 0 || g_mods[0].base != 0x140000000ull || g_mods[0].size < 0x9f00000 || memcmp((void *)(uintptr_t)RUN_FUNCTION, is, sizeof is)) {
        w64_log("[crystals] another version of the game");
        goto end;
    }
    look();
    const uint64_t cls = g_game ? g64(g_game + 0x10) : 0, var = cls ? variable(cls, "Money") : 0;
    if (!cls) { result = 3; goto end; }
    if (!var || strcmp(NM(g64(var + 8), b), "Int64Property") || g64(g64(g_game) + RUN_SLOT) != RUN_FUNCTION) { w64_log("[crystals] no such number in the game"); goto end; }
    const uint64_t at = g_game + g32(var + 0x44);
    const long long before = (long long)g64(at);
    if (before < CRYSTALS) {
        const uint64_t fn = function(cls, "Increase Money");
        uint64_t in = 0;
        int k = 0;
        if (fn) tell_function(fn);
        for (; fn && k < 4; k++) if ((in = parm(fn, NULL, kind[k], 0)) != 0) break;
        uint8_t *p = in ? room_for(fn) : NULL;
        if (p) {
            const long long more = CRYSTALS - before;
            uint8_t *to = p + g32(in + 0x44);
            if (k == 0) memcpy(to, &more, 8);
            else if (k == 1) { const int32_t v = (int32_t)more; memcpy(to, &v, 4); }
            else if (k == 2) { const double v = (double)more; memcpy(to, &v, 8); }
            else { const float v = (float)more; memcpy(to, &v, 4); }
            w64_log("[crystals] the game's own way: %s", run(g_game, fn, p) ? "done" : "no answer");
            usleep(300000);
        }
        if (alive(g_game) && (long long)g64(at) < CRYSTALS) {
            w64_log("[crystals] now %lld: the number itself is set", (long long)g64(at));
            __atomic_store_n((long long *)(uintptr_t)at, CRYSTALS, __ATOMIC_RELAXED);
        }
    }
    const long long now = (long long)g64(at);
    w64_log("[crystals] %lld -> %lld", before, now);
    atomic_store(&g_cnow, now > 0x7fffffff ? 0x7fffffff : (int)now);
    result = now >= CRYSTALS ? 2 : 4;
end:
    atomic_store(&g_cstate, result);
    return NULL;
}
static _Atomic int g_state, g_cstate, g_ostate, g_pstate;
static int busy(int x) { (void)x; return atomic_load(&g_state) == 1 || atomic_load(&g_cstate) == 1 || atomic_load(&g_ostate) == 1 || atomic_load(&g_pstate) == 1; }
void w64_crystals_start(void)
{
    pthread_t t;
    if (busy(0) || atomic_exchange(&g_cstate, 1) == 1) return;       /* (one at a time: they share g_job) */
    if (pthread_create(&t, NULL, crystals_main, NULL)) atomic_store(&g_cstate, 4); else pthread_detach(t);
}
void w64_crystals_state(int out[3]) { out[0] = atomic_load(&g_cstate); out[1] = atomic_load(&g_cnow); out[2] = 0; }

static void *omnitrix_main(void *u)
{
    const int what = u != NULL;                           /* the powers, not the Omnitrixes */
    prctl(PR_SET_NAME, "IO-omnitrix", 0, 0, 0);
    static const uint8_t is[] = { 0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x00 };
    int result = 4;
    if (g_nmods <= 0 || g_mods[0].base != 0x140000000ull || g_mods[0].size < 0x9f00000 || memcmp((void *)(uintptr_t)RUN_FUNCTION, is, sizeof is)) w64_log("[omnitrix] another version of the game");
    else {
        look();
        const uint64_t cls = g_game ? g64(g_game + 0x10) : 0;
        if (!cls) result = 3;
        else if (g64(g64(g_game) + RUN_SLOT) != RUN_FUNCTION) w64_log("[omnitrix] the game's table of functions is another one");
        else if (what) { result = powers(cls); who_has_what(); if (atomic_load(&g_phave)) save(cls); }
        else { const int before = atomic_load(&g_ohave); result = omnitrixes(cls); if (atomic_load(&g_ohave) > before) save(cls); }
    }
    atomic_store(what ? &g_pstate : &g_ostate, result);
    return NULL;
}
void w64_omnitrix_start(void)
{
    pthread_t t;
    if (busy(0) || atomic_exchange(&g_ostate, 1) == 1) return;
    atomic_store(&g_ohave, 0); atomic_store(&g_oall, 0);
    if (pthread_create(&t, NULL, omnitrix_main, NULL)) atomic_store(&g_ostate, 4); else pthread_detach(t);
}
void w64_powers_start(void)
{
    pthread_t t;
    if (busy(0) || atomic_exchange(&g_pstate, 1) == 1) return;
    atomic_store(&g_phave, 0); atomic_store(&g_pall, 0);
    if (pthread_create(&t, NULL, omnitrix_main, (void *)1)) atomic_store(&g_pstate, 4); else pthread_detach(t);
}
void w64_powers_state(int out[3]) { out[0] = atomic_load(&g_pstate); out[1] = atomic_load(&g_phave); out[2] = atomic_load(&g_pall); }
void w64_omnitrix_state(int out[3]) { out[0] = atomic_load(&g_ostate); out[1] = atomic_load(&g_ohave); out[2] = atomic_load(&g_oall); }

void w64_unlock_start(int others)
{
    pthread_t t;
    if (busy(0) || atomic_exchange(&g_state, 1) == 1) return;
    atomic_store(&g_have, 0); atomic_store(&g_all, 0);
    if (pthread_create(&t, NULL, unlock_main, others ? (void *)1 : NULL)) atomic_store(&g_state, 4); else pthread_detach(t);
}
void w64_unlock_state(int out[3]) { out[0] = atomic_load(&g_state); out[1] = atomic_load(&g_have); out[2] = atomic_load(&g_all); }

/* ------------------------------------------------------------------ the game menu's preview picture */
/* The game's menu shows the chosen alien or Omnitrix as a second picture of a small 3D room, 1980 x 1080 whatever the resolution is:
 * more work for a phone's graphics chip than the city behind it. While a menu is open (the game shows its pointer) this looks for
 * such pictures and has Unreal make them half as wide and high ("ResizeRenderTarget2D"). */
int w64_user32_cursor_shown(void) __attribute__((weak));
static uint64_t g_rt_cls, g_draw;                         /* the class of these pictures, Unreal's helper for them */
static uint32_t g_rt_w, g_rt_h;                           /* where their size is in them */
static uint64_t g_small[32]; static int g_smalls;
static void smaller(uint64_t o)
{
    uint32_t w = g32(o + g_rt_w), h = g32(o + g_rt_h);
    char b[128];
    if (w < 1600 || w > 4096 || h < 900 || h > 2304 || w * 10 < h * 13 || w * 10 > h * 26) return;       /* (a screen's shape) */
    int tries = 0;
    for (int i = 0; i < g_smalls; i++) tries += g_small[i] == o;
    if (tries >= 3 || g_smalls >= 32) return;
    g_small[g_smalls++] = o;
    const uint64_t fn = function(g64(g_draw + 0x10), "ResizeRenderTarget2D");
    uint8_t *p = fn ? room_for(fn) : NULL;
    const uint32_t nw = w / 2, nh = h / 2;
    if (!p || !set_parm(fn, p, "TextureRenderTarget", &o, 8) || !set_parm(fn, p, "Width", &nw, 4) || !set_parm(fn, p, "Height", &nh, 4)) { w64_log("[menu] no way to change a picture's size"); if (fn) tell_function(fn); return; }
    const int ok = run(g_draw, fn, p);
    w64_log("[menu] the preview %s: %u x %u -> %u x %u%s", NM(o + 0x18, b), w, h, g32(o + g_rt_w), g32(o + g_rt_h), ok ? "" : " (no answer)");
}
/* every object's class, a thousand at a time */
static int find_pictures(void)
{
    enum { N = 1000 };
    static struct { uint64_t o, x[2]; } item[N];
    static uint64_t k[N], seen[8192];
    static struct iovec r[N];
    char b[128];
    const uint32_t num = g32(UNLOCK_OBJECTS + 0x14);
    uint64_t found[32];
    int n = 0;
    if (num < 1000 || num > 8000000) return 0;
    const int learn = !g_rt_cls;                          /* the first time: which class it is */
    if (learn) { memset(seen, 0, sizeof seen); g_draw = 0; }
    for (uint32_t i = 0; i < num;) {
        uint32_t m = num - i < N ? num - i : N;
        if ((i & 0xFFFF) + m > 0x10000) m = 0x10000 - (i & 0xFFFF);
        const uint64_t chunk = g64(g64(UNLOCK_OBJECTS) + 8 * (uint64_t)(i >> 16));
        if (!chunk || !get(chunk + 24 * (uint64_t)(i & 0xFFFF), item, 24 * (size_t)m)) { i += m; continue; }
        i += m;
        uint32_t c = 0;
        for (uint32_t j = 0; j < m; j++) if (item[j].o > 0x10000) { item[c].o = item[j].o; r[c].iov_base = (void *)(uintptr_t)(item[j].o + 0x10); r[c++].iov_len = 8; }
        for (uint32_t at = 0; at < c;) {
            struct iovec l = { k + at, 8 * (size_t)(c - at) };
            const long got = syscall(SYS_process_vm_readv, getpid(), &l, 1UL, r + at, (unsigned long)(c - at), 0UL);
            const uint32_t have = got > 0 ? (uint32_t)(got / 8) : 0;
            for (uint32_t j = at; j < at + have; j++) {
                if (!learn) { if (k[j] == g_rt_cls && n < 32) found[n++] = item[j].o; continue; }
                uint32_t q = (uint32_t)(k[j] >> 4) * 2654435761u >> 19;
                int tries = 0;
                while (seen[q] && seen[q] != k[j] && tries++ < 64) q = (q + 1) & 8191;
                if (seen[q] == k[j]) continue;
                seen[q] = k[j];
                NM(k[j] + 0x18, b);
                if (!strcmp(b, "KismetRenderingLibrary")) g_draw = item[j].o;
                else if (!strcmp(b, "TextureRenderTarget2D")) {
                    const uint64_t w = variable(k[j], "SizeX"), h = variable(k[j], "SizeY");
                    if (w && h) { g_rt_w = g32(w + 0x44); g_rt_h = g32(h + 0x44); g_rt_cls = k[j]; }
                }
            }
            at += have;
            if (at < c) at++;                             /* (one that has just gone) */
        }
    }
    if (learn) {
        if (!g_draw) g_rt_cls = 0;                        /* both or none */
        return g_rt_cls ? find_pictures() : 0;
    }
    for (int i = 0; i < n; i++) if (!(g32(found[i] + 8) & 0x10)) smaller(found[i]);
    return n;
}
/* ------------------------------------------------------------------ the city */
/* What the main thread, the one that is full, spends its time on in the streets (0.3.21's log, "[scripts]"): the traffic, cars with
 * real physics whose script "Drive" runs on a timer, so that with fewer pictures a second it runs several times in each; walking
 * people, 8 to each path; and small scripts that look around in every picture. So:
 *  - a timer of the traffic runs once in a picture at most;
 *  - the small scripts look around a few times a second;
 *  - Low: one of three cars ("Low-end phone": five of six) is parked: hidden, no collision, no physics, no ticks, no timer. They still exist, so that no script
 *    misses them. "Low-end phone" has 3 people on a path instead of 8, the others are put away the same way.
 * Looked through every 10 s, on this thread; the game's own functions do it, on the main thread. */
static uint64_t g_rlib;                                   /* Default__KismetRenderingLibrary (the galaxy sky's pictures) */
enum { K_NONE = 1, K_CAR, K_DRIVE, K_OBSTACLE, K_PATH, K_CROWD, K_SKY, K_NEAR, K_DATA, K_TIMER, K_MESH, K_WIDGET, K_BAR, K_GAME, K_DECAL, K_DAY, K_WEATHER, K_WKIND, K_PLAYER, K_UI, K_KINDS };     /* (from K_DECAL on: not things of the streets) */
static struct { uint64_t cls; int n; uint8_t kind; } g_cls[16384];
typedef struct { uint64_t o; int kind; } thing_t;
static int kind_of(uint64_t cls)
{
    char b[128];
    for (int up = 0; cls && up < 12; up++, cls = g64(cls + 0x40)) {
        NM(cls + 0x18, b);
        if (!strcmp(b, "Actor") || !strcmp(b, "ActorComponent")) break;
        if (!strcmp(b, "BP_Traffic_car_parent_C")) return K_CAR;
        if (!strcmp(b, "BP_Traffic_Car_Component_C")) return K_DRIVE;
        if (!strcmp(b, "BP_Traffic_obstacle_Component_C")) return K_OBSTACLE;
        if (!strncmp(b, "BP_Traffic_path", 15)) return K_PATH;
        if (!strcmp(b, "BP_SplineCrowd_C")) return K_CROWD;
        if (!strcmp(b, "UDS_PlayerOcclusion_C")) return K_SKY;
        if (!strcmp(b, "BPC_PlayerDistance_C") || !strcmp(b, "BPC_Wind_C") || !strcmp(b, "BPC_ScreenWidget_Base_C") ||
            !strcmp(b, "BPC_InteractionKey_C") || !strcmp(b, "DynamicHealth_BPC_C")) return K_NEAR;
        if (!strcmp(b, "SkeletalMeshComponent")) return K_MESH;
        if (!strcmp(b, "WidgetComponent")) return K_WIDGET;
        if (!strcmp(b, "DecalComponent")) return K_DECAL;
        if (!strcmp(b, "GALVAN_UltraDynamicSky_C") || !strcmp(b, "Ultra_Dynamic_Sky_C")) return K_DAY;
        if (!strcmp(b, "GALVAN_UltraDynamicWeather_C") || !strcmp(b, "Ultra_Dynamic_Weather_C")) return K_WEATHER;
        if (!strcmp(b, "UDS_Weather_Settings_C")) return K_WKIND;
        if (!strcmp(b, "GALVAN_PlayerController_C")) return K_PLAYER;
        if (!strcmp(b, "UserWidget")) return K_UI;
        if (!strcmp(b, "BP_ExtendedProgressBar_C")) return K_BAR;
        if (!strcmp(b, "Galvan_GameData_C")) return K_DATA;
        if (!strcmp(b, "Galvan_GameInstance_C")) return K_GAME;
        if (!strcmp(b, "KismetSystemLibrary")) return K_TIMER;
    }
    return K_NONE;
}
static uint64_t g_lib, g_inst;                            /* Unreal's helper for commands, the game's main object */
/* every object that is one of those, and with "of": every component of these actors. A thousand at a time. */
static int walk(thing_t *to, int cap, const uint64_t *of, int ofs)
{
    enum { N = 500 };
    static struct { uint64_t o, x[2]; } item[N];
    static struct { uint32_t flags, i; uint64_t cls, name, outer; } h[N];
    static struct iovec r[N];
    const uint32_t num = g32(UNLOCK_OBJECTS + 0x14);
    int n = 0;
    if (num < 1000 || num > 8000000) return 0;
    for (size_t i = 0; i < sizeof g_cls / sizeof *g_cls; i++) g_cls[i].n = 0;
    for (uint32_t i = 0; i < num;) {
        uint32_t m = num - i < N ? num - i : N, c = 0;
        if ((i & 0xFFFF) + m > 0x10000) m = 0x10000 - (i & 0xFFFF);
        const uint64_t chunk = g64(g64(UNLOCK_OBJECTS) + 8 * (uint64_t)(i >> 16));
        const int have = chunk && get(chunk + 24 * (uint64_t)(i & 0xFFFF), item, 24 * (size_t)m);
        i += m;
        if (!have) continue;
        for (uint32_t j = 0; j < m; j++) if (item[j].o > 0x10000) { item[c].o = item[j].o; r[c].iov_base = (void *)(uintptr_t)(item[j].o + 8); r[c++].iov_len = sizeof *h; }
        for (uint32_t at = 0; at < c;) {
            struct iovec l = { h + at, sizeof *h * (size_t)(c - at) };
            const long got = syscall(SYS_process_vm_readv, getpid(), &l, 1UL, r + at, (unsigned long)(c - at), 0UL);
            const uint32_t good = got > 0 ? (uint32_t)((size_t)got / sizeof *h) : 0;
            for (uint32_t j = at; j < at + good; j++) {
                if (h[j].flags & 0x30) {                  /* a class's own copy, a template */
                    if (h[j].flags & 0x10) { char b[128]; NM(item[j].o + 0x18, b);
                        if (n < cap && !strcmp(b, "Default__KismetSystemLibrary")) to[n++] = (thing_t){ item[j].o, K_TIMER };
                        else if (!strcmp(b, "Default__KismetRenderingLibrary")) g_rlib = item[j].o; }
                    continue;
                }
                uint32_t q = (uint32_t)(h[j].cls >> 4) * 2654435761u >> 18;
                int tries = 0;
                while (g_cls[q].cls && g_cls[q].cls != h[j].cls && tries++ < 200) q = (q + 1) & 16383;
                if (g_cls[q].cls && g_cls[q].cls != h[j].cls) continue;
                if (!g_cls[q].cls) { g_cls[q].kind = (uint8_t)kind_of(h[j].cls); g_cls[q].cls = h[j].cls; }
                g_cls[q].n++;
                if (of) { for (int k = 0; k < ofs; k++) if (h[j].outer == of[k] && n < cap) { to[n++] = (thing_t){ item[j].o, 0 }; break; } }
                else if (g_cls[q].kind == K_UI && h[j].outer != g_inst) { }              /* (only whole screens, not the parts of one) */
                else if (g_cls[q].kind != K_NONE && n < cap) to[n++] = (thing_t){ item[j].o, g_cls[q].kind };
            }
            at += good;
            if (at < c) at++;
        }
    }
    return n;
}
static void tell_world(void)                              /* what there is most of */
{
    char b[128], line[2600];
    int k = 0;
    line[0] = 0;
    static uint8_t told[16384];
    memset(told, 0, sizeof told);
    for (int t = 0; t < 60; t++) {
        int m = -1;
        for (int i = 0; i < 16384; i++) if (g_cls[i].n > 2 && !told[i] && (m < 0 || g_cls[i].n > g_cls[m].n)) m = i;
        if (m < 0) break;
        told[m] = 1;
        NM(g_cls[m].cls + 0x18, b);
        const size_t e = strlen(b);
        if (!(e > 2 && !strcmp(b + e - 2, "_C")) && !strstr(b, "Component")) { t--; continue; }
        if (k < (int)sizeof line - 150) k += snprintf(line + k, sizeof line - (size_t)k, " %s %d;", b, g_cls[m].n);
    }
    w64_log("[world] what there is most of:%s", line);
}
/* one call of a function that takes at most one number or yes/no */
static int add_call(call_t *c, int n, int cap, uint64_t o, const char *name, const char *kind, const void *v, size_t size)
{
    const uint64_t fn = function(g64(o + 0x10), name), q = fn && kind ? parm(fn, NULL, kind, 0) : 0;
    if (!fn || (kind && !q) || n >= cap) return n;
    uint8_t *p = room_for(fn);
    if (!p) return n;
    if (q) memcpy(p + g32(q + 0x44), v, size);
    c[n] = (call_t){ o, fn, p };
    return n + 1;
}
/* Looping timers: when that object has one for that function, the same again, but once in a picture at most and not more often than
 * "least". Many at once: two questions for each, then the new timers. A script sets some of them later than we look: 4 looks. (A
 * function with parameters has none, 0.3.22's log: a car's "Drive" and "Set Distance on road".) */
static const struct { int kind; const char *name; float least; } TIMERS[] = {
    { K_PATH, "Sort objects order array event", 0.5f }, { K_SKY, "Runtime Tick", 0.3f }, { K_BAR, "Update Widget", 0.2f },
    { K_NEAR, "Track", 0.25f }, { K_NEAR, "Calculate Alert Distance", 0.25f } };
enum { TIMER_KINDS = sizeof TIMERS / sizeof *TIMERS, ASKED = 1500 };
static float ret_float(uint64_t fn, const uint8_t *p)
{
    uint64_t q = g64(fn + 0x50);
    float v = -1;
    for (int i = 0; q && i < 12; i++, q = g64(q + 0x18)) if (g32(q + 0x38) & P_RET) memcpy(&v, p + g32(q + 0x44), 4);
    return v;
}
static void calm_timers(uint64_t lib, const thing_t *t, int n)
{
    static uint16_t text[TIMER_KINDS][64];
    static struct { uint64_t o; uint8_t k, looks; } seen[6000]; static int ns;
    static struct { uint64_t o; int k; } ask[ASKED];
    static call_t c[2 * ASKED];
    const uint64_t lc = g64(lib + 0x10), el = function(lc, "K2_GetTimerElapsedTime"), re = function(lc, "K2_GetTimerRemainingTime"), st = function(lc, "K2_SetTimer");
    if (!el || !re || !st) return;
    int na = 0, nc = 0, set[TIMER_KINDS] = { 0 };
    float was[TIMER_KINDS] = { 0 };
    for (int i = 0; i < n && na < ASKED; i++) for (int k = 0; k < TIMER_KINDS && na < ASKED; k++) {
        if (t[i].kind != TIMERS[k].kind) continue;
        int j = 0;
        while (j < ns && (seen[j].o != t[i].o || seen[j].k != k)) j++;
        if (j == ns) { if (ns == 6000) continue; seen[ns].o = t[i].o; seen[ns].k = (uint8_t)k; seen[ns++].looks = function(g64(t[i].o + 0x10), TIMERS[k].name) ? 0 : 4; }
        if (seen[j].looks >= 4) continue;
        seen[j].looks++;
        ask[na].o = t[i].o; ask[na++].k = k;
    }
    if (!na) return;
    struct { const uint16_t *s; int32_t n, max; } str[TIMER_KINDS];
    for (int k = 0; k < TIMER_KINDS; k++) {
        const int l = (int)strlen(TIMERS[k].name);
        for (int i = 0; i < l; i++) text[k][i] = (uint16_t)TIMERS[k].name[i];
        str[k].s = text[k]; str[k].n = str[k].max = l + 1;
    }
    for (int i = 0; i < na; i++) for (int w = 0; w < 2; w++) {
        const uint64_t fn = w ? re : el;
        uint8_t *p = room_for(fn);
        if (!p || !set_parm(fn, p, "Object", &ask[i].o, 8) || !set_parm(fn, p, "FunctionName", &str[ask[i].k], 16)) return;
        c[nc++] = (call_t){ lib, fn, p };
    }
    if (!run_many(c, nc)) return;
    nc = 0;
    for (int i = 0; i < na; i++) {
        const float a = ret_float(el, c[2 * i].parms), b = ret_float(re, c[2 * i + 1].parms), all = a + b;
        const int k = ask[i].k;
        free(c[2 * i].parms); free(c[2 * i + 1].parms);
        if (!(a >= 0) || !(b >= 0) || all < 0.0005f || all >= TIMERS[k].least) continue;
        const float none = 0; const uint8_t yes = 1;
        uint8_t *p = room_for(st);
        if (!p || !set_parm(st, p, "Object", &ask[i].o, 8) || !set_parm(st, p, "FunctionName", &str[k], 16) || !set_parm(st, p, "Time", &TIMERS[k].least, 4) ||
            !set_parm(st, p, "bLooping", &yes, 1) || !set_parm(st, p, "bMaxOncePerFrame", &yes, 1)) continue;
        set_parm(st, p, "InitialStartDelay", &none, 4);
        c[nc++] = (call_t){ lib, st, p };                 /* (its place is one whose questions are read already) */
        for (int j = 0; j < ns; j++) if (seen[j].o == ask[i].o && seen[j].k == k) seen[j].looks = 4;
        set[k]++; was[k] = all;
    }
    if (nc && run_many(c, nc)) for (int i = 0; i < nc; i++) free(c[i].parms);
    for (int k = 0; k < TIMER_KINDS; k++) if (set[k]) w64_log("[city] %s: %d timers, every %.0f ms -> %.0f", TIMERS[k].name, set[k], (double)was[k] * 1000, (double)TIMERS[k].least * 1000);
}
/* A character that is not in the picture: no animation but what a move of its needs (the engine's own choice "OnlyTickMontagesWhenNotRendered").
 * The alien one was before stays there, hidden, and all of them went on: with each transformation the main thread had more to do
 * (0.3.22's log: Four Arms, Gravattack, Way Big, Water Hazard and Nanomech, while playing as Wildvine). */
/* (Not one that is itself invisible all the time: such a body moves the one that is seen, and must go on.) */
static int flag(uint64_t o, const char *name)             /* a yes/no variable: -1 when there is none */
{
    const uint64_t v = variable(g64(o + 0x10), name);
    uint8_t how[4] = { 0 }, b = 0;                        /* size of the field, byte in it, mask of the byte, mask of the field */
    if (!v || !get(v + 0x70, how, 4) || !how[2] || !get(o + g32(v + 0x44) + how[1], &b, 1)) return -1;
    return (b & how[2]) != 0;
}
static int only_when_seen(uint64_t o, int *drivers)
{
    if (flag(o, "bVisible") != 1 || flag(o, "bHiddenInGame") != 0) { ++*drivers; return 0; }
    const uint64_t v = variable(g64(o + 0x10), "VisibilityBasedAnimTickOption");
    uint8_t is = 0;
    if (!v || !get(o + g32(v + 0x44), &is, 1) || is >= 3) return 0;
    *(uint8_t *)(uintptr_t)(o + g32(v + 0x44)) = 3;
    return 1;
}
static int is_in(uint64_t *l, int n, uint64_t o) { for (int i = 0; i < n; i++) if (l[i] == o) return 1; return 0; }
/* ------------------------------------------------------------------ the mod menu: what the player chose (Mods.java) */
static struct { volatile int scale, npc, cars, marks, hour, weather, size, hud, omni, omni2, omnifx, hair, clothes, eyes, special, space, skin; } M = { 0, -1, -1, 12, -1, 0, 100, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
extern volatile int usf_calm __attribute__((weak));       /* steady.c */
volatile float usf_style[4] = { 0, 1, 1, 0 };             /* the picture's look (gfx/dxvk/prepare.py): 0 or comic, brightness, strength of the colours, warm (+) or cold (-) */
static pthread_mutex_t g_mod_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { char name[56]; float v, is; } g_cv[48];   /* the engine's settings: wanted, and what the game has */
static int g_cvs; static volatile int g_mod_new, g_bad;   /* g_bad: 1 time of day, 2 weather, 4 size, 8 HUD, 16 a setting, 32 the Omnitrix: did not work here */
/* "name value" in each line. The first time it is what the game starts with. */
void w64_mods(const char *s)
{
    static int again;
    static const char *const MINE[] = { "@scale", "@npc", "@cars", "@marks", "@hour", "@weather", "@size", "@hud", "@omni", "@omni2", "@omnifx", "@hair", "@clothes", "@eyes", "@special", "@space", "@skin" };
    volatile int *const to[] = { &M.scale, &M.npc, &M.cars, &M.marks, &M.hour, &M.weather, &M.size, &M.hud, &M.omni, &M.omni2, &M.omnifx, &M.hair, &M.clothes, &M.eyes, &M.special, &M.space, &M.skin };
    static const char *const STYLE[] = { "@comic", "@bright", "@colour", "@warm" };
    pthread_mutex_lock(&g_mod_mu);
    while (s && *s) {
        char n[56]; float v;
        if (sscanf(s, "%55s %f", n, &v) == 2) {
            int i = 0;
            if (n[0] == '@') { for (; i < 17; i++) if (!strcmp(n, MINE[i])) *to[i] = (int)v; if (!strcmp(n, "@calm") && &usf_calm) usf_calm = (int)v; for (i = 0; i < 4; i++) if (!strcmp(n, STYLE[i])) usf_style[i] = v; }
            else {
                while (i < g_cvs && strcmp(g_cv[i].name, n)) i++;
                if (i == g_cvs && g_cvs < 48) { strcpy(g_cv[g_cvs].name, n); g_cv[g_cvs++].is = v; }
                if (i < g_cvs) { g_cv[i].v = v; if (!again) g_cv[i].is = v; }
            }
        }
        s = strchr(s, '\n');
        if (s) s++;
    }
    again = 1;
    g_bad = 0; g_mod_new++;
    pthread_mutex_unlock(&g_mod_mu);
}
int w64_mods_bad(void) { return g_bad; }
static uint64_t g_day, g_weather, g_player, g_ui[96], g_wkind[40]; static int g_uis, g_wkinds;
static void see_players_things(const thing_t *t, int n)
{
    g_uis = g_wkinds = 0; g_day = g_weather = g_player = 0;
    for (int i = 0; i < n; i++) switch (t[i].kind) {
        case K_DAY: g_day = t[i].o; break;
        case K_WEATHER: g_weather = t[i].o; break;
        case K_PLAYER: g_player = t[i].o; break;
        case K_WKIND: if (g_wkinds < 40) g_wkind[g_wkinds++] = t[i].o; break;
        case K_UI: if (g_uis < 96) g_ui[g_uis++] = t[i].o; break;
        default: break;
    }
}
/* Burnt marks. Heatblast's fire leaves one after the other, and each goes over nearly all of the picture when he stands in them: 112 of
 * them in 0.3.28's log, twice 56 pictures full of pixels, 16 of the 33 ms that there are. The ones that came last are seen, the others
 * lie under them: while the graphics chip has much to do, the 12 newest stay. Those that belong to the streets (there when nothing was
 * burning, or an actor of their own) are never touched. */
static int see_marks(const thing_t *t, int n, int act, call_t *c, int cap)
{
    enum { KNOWN = 4096 };
    static struct { uint64_t o; uint32_t nr; uint8_t gone; } m[KNOWN]; static int nm; static uint32_t nr;
    char b[128];
    static uint8_t here[KNOWN];
    memset(here, 0, sizeof here);
    for (int i = 0; i < n; i++) {
        if (t[i].kind != K_DECAL) continue;
        int j = 0;
        while (j < nm && m[j].o != t[i].o) j++;
        if (j == nm) {
            if (nm == KNOWN) continue;
            const uint64_t out = g64(t[i].o + 0x20);
            m[nm].o = t[i].o; m[nm].gone = 0;
            m[nm++].nr = !act || !strcmp(NM(g64(out + 0x10) + 0x18, b), "DecalActor") ? 0 : ++nr;       /* 0: the street's */
        }
        here[j] = 1;
    }
    int k = 0;
    for (int j = 0; j < nm; j++) if (here[j]) { m[k] = m[j]; k++; }     /* (one that is no longer there: its place is free) */
    nm = k;
    if (!act) return 0;
    int seen = 0, nc = 0;
    for (int j = 0; j < nm; j++) seen += m[j].nr && !m[j].gone;
    while (seen - nc > M.marks) {
        int old = -1;
        for (int j = 0; j < nm; j++) if (m[j].nr && !m[j].gone && (old < 0 || m[j].nr < m[old].nr)) old = j;
        const uint8_t no = 0;
        const int was = nc;
        nc = add_call(c, nc, cap, m[old].o, "SetVisibility", "BoolProperty", &no, 1);
        if (nc == was) break;
        m[old].gone = 1;
    }
    return nc;
}
static void city(int low)
{
    enum { CAP = 9000, CALLS = 6000, KNOWN = 24000 };
    static thing_t t[CAP], part[CAP];
    static call_t c[CALLS];
    static uint64_t known[KNOWN], away[600];
    static int nk, worlds, sums[4], weak = -1;
    if (weak < 0) { const char *w = getenv("W64_WEAK"); weak = w && *w == '1'; }       /* "Low-end phone": one car of 6, three people a path */
    const int people = M.npc >= 0 ? M.npc : weak ? 3 : 8, drive = M.cars >= 0 ? M.cars : weak ? 17 : low ? 67 : 100;    /* drive: of a hundred cars */
    static int people0 = -1, drive0 = -1;
    if ((people0 >= 0 && people < people0) || (drive0 >= 0 && drive < drive0)) { nk = 0; sums[0] = sums[1] = 0; }        /* fewer, from the mod menu: looked at again. (More: with the next start.) */
    people0 = people0 < 0 || people < people0 ? people : people0; drive0 = drive0 < 0 || drive < drive0 ? drive : drive0;
    static const float half = 0.5f, quarter = 0.25f, tenth = 0.1f;
    static const uint8_t yes = 1, no = 0;
    uint64_t lib = 0;
    int n = walk(t, CAP, NULL, 0), nc = 0, na = 0, seen = 0, fresh = 0;
    for (int i = 0; i < n; i++) { if (t[i].kind == K_TIMER) lib = g_lib = t[i].o; if (t[i].kind == K_GAME) g_inst = t[i].o; seen += t[i].kind == K_CAR || t[i].kind == K_CROWD; }
    int still = 0, drivers = 0;
    if (nk > KNOWN - 6000) nk = 0;
    if (seen && worlds < 2 && (worlds == 0 || nk > 0)) { worlds++; tell_world(); }
    see_marks(t, n, 0, NULL, 0);
    see_players_things(t, n);
    for (int i = 0; i < n; i++) {
        const uint64_t o = t[i].o;
        if (t[i].kind >= K_DECAL) continue;
        if (t[i].kind == K_DATA) {
            const uint64_t v = drive < 100 ? variable(g64(o + 0x10), "MaxAICars") : 0;
            if (v && g32(o + g32(v + 0x44)) == 15 && !is_in(known, nk, o)) { *(uint32_t *)(uintptr_t)(o + g32(v + 0x44)) = (uint32_t)((15 * drive + 50) / 100); w64_log("[city] at most 15 cars of the other kind -> %d", (15 * drive + 50) / 100); }
        }
        if (t[i].kind == K_TIMER || is_in(known, nk, o) || nk >= KNOWN) continue;
        known[nk++] = o;
        fresh++;
        switch (t[i].kind) {
        case K_CAR: if ((uint32_t)(o >> 4) * 2654435761u / 42949673u >= (uint32_t)drive && na < 600) { away[na++] = o; sums[0]++; } else sums[1]++; break;
        case K_SKY: nc = add_call(c, nc, CALLS, o, "SetComponentTickInterval", "FloatProperty", &half, 4); break;
        case K_NEAR: nc = add_call(c, nc, CALLS, o, "SetComponentTickInterval", "FloatProperty", &quarter, 4); break;
        case K_MESH: still += only_when_seen(o, &drivers); break;
        case K_WIDGET: if (low) nc = add_call(c, nc, CALLS, o, "SetComponentTickInterval", "FloatProperty", &tenth, 4); break;
        case K_DRIVE: if (low) nc = add_call(c, nc, CALLS, o, "SetComponentTickInterval", "FloatProperty", &tenth, 4); break;
        case K_OBSTACLE: nc = add_call(c, nc, CALLS, o, "SetComponentTickInterval", "FloatProperty", &quarter, 4); break;
        case K_CROWD: {
            const uint64_t k = g64(o + 0x10), all = variable(k, "TotalSpawns"), list = variable(k, "NPCList");
            if (people >= 8 || !all || !list) break;
            const uint64_t at = o + g32(list + 0x44), d = g64(at);
            const int have = (int)g32(at + 8);
            if ((int)g32(o + g32(all + 0x44)) > people) *(uint32_t *)(uintptr_t)(o + g32(all + 0x44)) = (uint32_t)people;
            if (have <= people || have > 200 || !d) { if (!have) nk--; break; }       /* (none yet: again next time) */
            for (int j = people; j < have && na < 600; j++) { const uint64_t p = g64(d + 8 * (uint64_t)j); if (p) { away[na++] = p; sums[2]++; } }
            *(uint32_t *)(uintptr_t)(at + 8) = (uint32_t)people;
            break; }
        }
    }
    if (na) {
        const int np = walk(part, CAP, away, na);
        for (int i = 0; i < np; i++) {
            nc = add_call(c, nc, CALLS, part[i].o, "SetSimulatePhysics", "BoolProperty", &no, 1);
            nc = add_call(c, nc, CALLS, part[i].o, "SetComponentTickEnabled", "BoolProperty", &no, 1);
        }
        for (int i = 0; i < na; i++) {
            nc = add_call(c, nc, CALLS, away[i], "SetActorTickEnabled", "BoolProperty", &no, 1);
            nc = add_call(c, nc, CALLS, away[i], "SetActorEnableCollision", "BoolProperty", &no, 1);
            nc = add_call(c, nc, CALLS, away[i], "SetActorHiddenInGame", "BoolProperty", &yes, 1);
        }
        sums[3] += np;
    }
    const int ok = nc ? run_many(c, nc) : 1;
    for (int i = 0; i < nc && ok; i++) free(c[i].parms);
    if (still || drivers) w64_log("[city] %d characters: animated only while they can be seen; %d invisible ones left as they are", still, drivers);
    if (lib) calm_timers(lib, t, n);
    if (fresh) w64_log("[city] %d new things; cars: %d parked, %d drive; people put away: %d; %d calls%s%s", fresh, sums[0], sums[1], sums[2], nc, ok ? "" : ", no answer", lib ? "" : ", no timers");
}
/* ------------------------------------------------------------------ fewer pixels while it is hot */
/* The picture was always drawn at the same size, however hot the phone was: then the phone takes half of its clocks away and the game
 * falls from 30 to 16-22 (0.3.22's log). And some powers fill the picture many times over: Heatblast's fire, 35 screens of pixels in each
 * of two steps, 20 ms a picture, graphics chip 95 % busy, 12 to 20 pictures a second. So there are two smaller sizes, 88 and 77 % of the
 * usual width and height (a quarter and two fifths fewer pixels); FSR 1's sharpening stays on. Step 1 from 37.5 degrees, step 2 from 39,
 * or one step more when the chip is over 88 % busy, for a minute at least. Back when it is cooler. Not under 40 % of the screen's size.
 * It is the game's own setting r.ScreenPercentage, set by its own command, on the main thread. W64_COOL=0: never. */
extern volatile int usf_battery __attribute__((weak)), usf_gpu_busy __attribute__((weak));
static uint64_t sec_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec; }
static int pixel_step(int bat, int busy, uint64_t now)    /* 0, 1, 2 */
{
    static int warm, load; static uint64_t since;
    if (bat > 0) {
        if (warm < 1 && bat >= 375) warm = 1;
        if (warm < 2 && bat >= 390) warm = 2;
        if (warm > 1 && bat < 380) warm = 1;
        if (warm > 0 && bat < 365) warm = 0;
    }
    if (busy >= 88) { if (!load || now - since >= 10) { if (load < 2) load++; } since = now; }
    else if (load && now - since >= 60 && busy >= 0 && busy < 72) { load--; since = now; }
    const int s = warm + load;
    return s > 2 ? 2 : s;
}
static int say(const char *cmd)                           /* as if typed into the game's console */
{
    static uint16_t text[96];
    const int l = (int)strlen(cmd);
    const uint64_t fn = function(g64(g_lib + 0x10), "ExecuteConsoleCommand");
    uint8_t *p = fn && l < 95 ? room_for(fn) : NULL;
    if (!p) return 0;
    for (int i = 0; i <= l; i++) text[i] = (uint8_t)cmd[i];
    const struct { const uint16_t *s; int32_t n, max; } str = { text, l + 1, l + 1 };
    const int ok = set_parm(fn, p, "WorldContextObject", &g_inst, 8) && set_parm(fn, p, "Command", &str, 16) && run(g_lib, fn, p);
    if (ok) free(p);                                      /* (without an answer it may still be read later) */
    return ok;
}
static float value_of(const char *name)                   /* what a setting of the engine is now, -1: no answer */
{
    static uint16_t text[64];
    const int l = (int)strlen(name);
    const uint64_t fn = function(g64(g_lib + 0x10), "GetConsoleVariableFloatValue");
    uint8_t *p = fn && l < 63 ? room_for(fn) : NULL;
    if (!p) return -1;
    for (int i = 0; i <= l; i++) text[i] = (uint8_t)name[i];
    const struct { const uint16_t *s; int32_t n, max; } str = { text, l + 1, l + 1 };
    float v = -1;
    if (set_parm(fn, p, "VariableName", &str, 16) && run(g_lib, fn, p)) { v = ret_float(fn, p); free(p); }
    return v;
}
/* What DXVK counts every 2 s: how busy the graphics chip is, and how many things a picture has. */
static volatile int g_busy2 = -1, g_draws2;
void usf_picture_load(int busy, int draws) { g_busy2 = busy; g_draws2 = draws; }
static int set_to(const char *name, float v)
{
    char cmd[90];
    snprintf(cmd, sizeof cmd, "%s %.2f", name, (double)v);
    if (!say(cmd)) return 0;
    const float is = value_of(name);
    return is > v - 0.02f && is < v + 0.02f;
}
/* Too much at once, seen every second:
 *  - many burnt marks: the older ones go (see_marks). If it is not those, the effects' own marks (Niagara) rest until it is calm.
 *  - 2000 things and more in a picture instead of 300 to 900 (0.3.31's log: 7208, six million corners, 20 pictures a second): far
 *    things simpler and sooner out of sight, until there are fewer for a quarter of a minute. */
static int far_on; static float far0, simple0;
static void too_much(void)
{
    static thing_t t[9000];
    static call_t c[400];
    static uint64_t calm_since, full_since, looked;
    static int rest_on, told, tries;
    const int busy = g_busy2, draws = g_draws2;
    const uint64_t now = sec_now();
    const char *e = getenv("W64_COOL");
    if ((e && *e == '0') || busy < 0 || !g_lib || !g_inst || !alive(g_lib) || !alive(g_inst)) return;
    if (!far_on && draws >= 2000 && tries < 3) {
        if (told++ < 2) { walk(t, 1, NULL, 0); tell_world(); }
        far0 = value_of("r.ViewDistanceScale"); simple0 = value_of("r.StaticMeshLODDistanceScale");
        if (far0 > 0 && simple0 > 0) {
            const int ok = set_to("r.ViewDistanceScale", far0 * 0.6f) & set_to("r.StaticMeshLODDistanceScale", simple0 * 2);
            w64_log("[much] %d things in a picture, GPU %d%% busy: far things simpler%s", draws, busy, ok ? "" : " (not taken)");
            far_on = 1; tries = ok ? 0 : tries + 1;
        } else tries++;
        full_since = now;
    } else if (far_on) {
        if (draws >= 1100) full_since = now;
        if (now - full_since >= 15) { set_to("r.ViewDistanceScale", far0); set_to("r.StaticMeshLODDistanceScale", simple0); far_on = 0; w64_log("[much] %d things: as before", draws); }
    }
    if (busy >= 78 && now - looked >= 2) {
        looked = now;
        const int n = walk(t, 9000, NULL, 0), nc = see_marks(t, n, 1, c, 400);
        if (nc && run_many(c, nc)) { for (int i = 0; i < nc; i++) free(c[i].parms); w64_log("[much] GPU %d%% busy: %d older burnt marks put away, the %d newest stay", busy, nc, M.marks); }
        else if (!nc && !rest_on && M.marks >= 12 && busy >= 90 && draws < 2000) { rest_on = set_to("fx.Niagara.DecalRenderer.Enabled", 0) ? 1 : -1; w64_log("[much] GPU %d%% busy: the effects' marks rest%s", busy, rest_on < 0 ? " (not taken)" : ""); }
    }
    if (busy >= 70) calm_since = now;
    if (rest_on > 0 && now - calm_since >= 15) { set_to("fx.Niagara.DecalRenderer.Enabled", 1); rest_on = 0; w64_log("[much] calm: the effects' marks are back"); }
}
static void fewer_pixels(void)
{
    static int base = -1, is, failed, changed;
    static const int part[] = { 100, 88, 77 };
    if (base < 0) { const char *e = getenv("W64_COOL"), *s = getenv("W64_SCALE"); base = e && *e == '0' ? 0 : s ? atoi(s) : 0; }
    if (base > 0 && M.scale > 0 && M.scale != base) { base = M.scale; changed = 1; failed = 0; }       /* the mod menu's sharpness */
    if (base < 41 || failed > 2 || !g_lib || !g_inst) return;
    const int bat = &usf_battery ? usf_battery : 0, busy = &usf_gpu_busy ? usf_gpu_busy : -1, s = pixel_step(bat, busy, sec_now());
    if (s == is && !changed) return;
    if (!alive(g_inst) || !alive(g_lib)) { g_inst = 0; return; }        /* (the next look at the city finds it again) */
    int want = (base * part[s] + 50) / 100;
    if (want < 40) want = 40;
    char cmd[64];
    snprintf(cmd, sizeof cmd, "r.ScreenPercentage %d", want);
    const int ok = say(cmd);
    const float v = ok ? value_of("r.ScreenPercentage") : -1;
    failed = v > want - 1 && v < want + 1 ? 0 : failed + 1;
    w64_log("[cool] battery %.1f C, GPU %d%% busy: step %d, the game draws %d%% of the size instead of %d%%%s", bat / 10.0, busy, s, want, base, failed ? " (not taken)" : "");
    is = s; changed = 0;
}
/* ------------------------------------------------------------------ the mod menu's wishes, in the game */
static uint64_t like(uint64_t cls, const char *name, int fn)     /* a variable (or function) whatever its spaces and capitals are */
{
    char b[128];
    for (int up = 0; cls && up < 24; up++, cls = g64(cls + 0x40)) {
        uint64_t p = g64(cls + (fn ? 0x48 : 0x50));
        for (int i = 0; p && i < 4000; i++, p = g64(p + (fn ? 0x28 : 0x18))) {
            const char *a = NM(p + (fn ? 0x18 : 0x20), b), *w = name;
            while (*a && *w) { if (*a == ' ' || *a == '_') { a++; continue; } if ((*a | 32) != (*w | 32)) break; a++; w++; }
            if (!*a && !*w) return p;
        }
    }
    return 0;
}
static void hour_of_day(void)
{
    static uint64_t day, at; static int wide, told; static double full;
    if (M.hour < 0 || !alive(g_day)) return;
    if (day != g_day) {
        const uint64_t v = like(g64(g_day + 0x10), "TimeOfDay", 0);
        wide = v && g32(v + 0x34) == 8; at = v && (wide || g32(v + 0x34) == 4) ? g_day + g32(v + 0x44) : 0; day = g_day;
        if (at) {
            float f; double d;
            if (wide) memcpy(&d, (void *)(uintptr_t)at, 8); else { memcpy(&f, (void *)(uintptr_t)at, 4); d = f; }
            full = 2400;                             /* (Ultra Dynamic Sky: 0 to 2400) */
            w64_log("[mods] the sky's clock says %.1f", d);
        }
        if (!at && told++ < 3) w64_log("[mods] the sky has no clock here");
    }
    if (!at) { g_bad |= 1; return; }
    const double d = M.hour * full / 2400; const float f = (float)d;
    if (wide) memcpy((void *)(uintptr_t)at, &d, 8); else memcpy((void *)(uintptr_t)at, &f, 4);
}
static void set_weather(void)
{
    /* the kinds that the game has in its memory (0.3.33's log) */
    static const char *const KIND[] = { "", "Clear_Skies", "Partly_Cloudy", "Overcast", "Foggy", "Rain_Light", "Rain", "Rain_Thunderstorm", "Snow_Light", "Snow", "Snow_Blizzard", "Sand_Dust_Storm" };
    enum { KINDS = 11, CHANGING = 12 };
    static int is, pick; static uint64_t on, since; static int told;
    if (M.weather <= 0) { is = 0; return; }
    if (M.weather > CHANGING || !alive(g_weather)) return;
    int want = M.weather;
    if (want == CHANGING) {                               /* another one every 3 minutes */
        if (!pick || sec_now() - since >= 180) { const int was = pick; while (pick == was || !pick) pick = 1 + rand() % KINDS; since = sec_now(); }
        want = pick;
    }
    if (is == want && on == g_weather) return;
    is = want; on = g_weather;
    char b[128], all[900]; int n = 0; uint64_t best = 0;
    all[0] = 0;
    for (int i = 0; i < g_wkinds; i++) {
        if (!alive(g_wkind[i])) continue;
        NM(g_wkind[i] + 0x18, b);
        if (n < 760) n += snprintf(all + n, sizeof all - (size_t)n, " %s", b);
        if (!strcasecmp(b, KIND[want])) best = g_wkind[i];
    }
    if (!told++) w64_log("[mods] kinds of weather in the game now:%s", n ? all : " none");
    const uint64_t fn = like(g64(g_weather + 0x10), "ChangeWeather", 1), q = fn ? parm(fn, NULL, "ObjectProperty", 0) : 0;
    uint8_t *p = best && q ? room_for(fn) : NULL;
    if (!p) { g_bad |= 2; if (fn) tell_function(fn); w64_log("[mods] weather %s: not here (%s)", KIND[want], !best ? "no such kind" : "no way to change it"); return; }
    memcpy(p + g32(q + 0x44), &best, 8);
    const uint64_t h = parm(fn, NULL, "FloatProperty", 0) ? parm(fn, NULL, "FloatProperty", 0) : parm(fn, NULL, "DoubleProperty", 0);
    const float f = 5; const double d = 5;
    if (h) memcpy(p + g32(h + 0x44), g32(h + 0x34) == 8 ? (const void *)&d : (const void *)&f, g32(h + 0x34) == 8 ? 8 : 4);
    const int ok = run(g_weather, fn, p);
    if (!ok) g_bad |= 2;
    w64_log("[mods] weather: %s%s", KIND[want], ok ? "" : " (no answer)");
}
/* ------------------------------------------------------------------ the colour of the Omnitrix
 * On Ben's wrist and on the body of each alien it is a material of its own, or so it is hoped: one with such a name, on a part of who the
 * player is now. It gets a changeable copy, and the colours in it that are green become the player's. Other materials are never touched,
 * so that no whole alien turns blue. What there is goes to the log, once for each body. */
typedef struct { float r, g, b, a; } rgba_t;
static const rgba_t COLOUR[] = { { 0, 0, 0, 1 }, { .05f, .25f, 1, 1 }, { 1, .03f, .03f, 1 }, { .5f, .06f, 1, 1 }, { 1, .6f, .05f, 1 }, { 1, .25f, .02f, 1 },
    { 1, 1, 1, 1 }, { 1, .12f, .55f, 1 }, { .03f, .9f, 1, 1 }, { .012f, .012f, .012f, 1 }, { .1f, 1, .1f, 1 }, { .55f, .58f, .63f, 1 } };
enum { COLOURS = sizeof COLOUR / sizeof *COLOUR, SPOTS = 48 };
/* second: 0 the Omnitrix's first colour, 1 its second, 2 Ben's hair, 3 his shirt, 4 his eyes, 6 his trousers, 7 the stripes on his shirt */
static struct { uint64_t mat; uint8_t name[8]; rgba_t was; int second; } g_spot[SPOTS]; static int g_spots;
static int of_trix(const char *s)
{
    static const char *const W[] = { "omnitrix", "omni_", "_omni", "ultimatrix", "prototrix", "hourglass", "trix", "BadgeAF" };
    for (unsigned i = 0; i < sizeof W / sizeof *W; i++) if (strcasestr(s, W[i])) return 1;
    return 0;
}
static int derives(uint64_t o, const char *name) { char b[128]; int up = 0; for (uint64_t c = g64(o + 0x10); c && up < 16; c = g64(c + 0x40), up++) if (!strcmp(NM(c + 0x18, b), name)) return 1; return 0; }
static int parts_of(uint64_t actor, uint64_t *to, int n, int cap, int deep)
{
    static const char *const LIST[] = { "BlueprintCreatedComponents", "InstanceComponents", "Children" };
    const uint64_t cls = g64(actor + 0x10), mesh = variable(cls, "Mesh");
    if (mesh && n < cap && alive(g64(actor + g32(mesh + 0x44)))) to[n++] = g64(actor + g32(mesh + 0x44));
    for (int k = 0; k < 3; k++) {
        const uint64_t v = variable(cls, LIST[k]), a = v ? g64(actor + g32(v + 0x44)) : 0;
        const int m = v ? (int)g32(actor + g32(v + 0x44) + 8) : 0;
        for (int i = 0; a && i < m && i < 200 && n < cap; i++) {
            const uint64_t o = g64(a + 8ull * (unsigned)i);
            if (!alive(o)) continue;
            if (k == 2) { if (deep) n = parts_of(o, to, n, cap, 0); continue; }
            int j = 0;
            while (j < n && to[j] != o) j++;
            if (j == n && derives(o, "MeshComponent")) to[n++] = o;
        }
    }
    return n;
}
static int paint(const rgba_t *first, const rgba_t *second, const rgba_t *hair, const rgba_t *clothes, const rgba_t *eyes, const rgba_t *legs, const rgba_t *stripes)   /* NULL: as they were */
{
    static call_t c[SPOTS]; int nc = 0;
    for (int i = 0; i < g_spots; i++) {
        if (!alive(g_spot[i].mat)) continue;
        const uint64_t fn = function(g64(g_spot[i].mat + 0x10), "SetVectorParameterValue");
        const uint64_t a = fn ? parm(fn, NULL, "NameProperty", 0) : 0, b = fn ? parm(fn, NULL, "StructProperty", 0) : 0;
        uint8_t *p = a && b ? room_for(fn) : NULL;
        if (!p) continue;
        rgba_t v = g_spot[i].was;
        const int kind = g_spot[i].second;
        const rgba_t *w = kind == 7 ? stripes : kind == 6 ? legs : kind == 4 ? eyes : kind == 3 ? clothes : kind == 2 ? hair : kind ? second : first;
        if (w) {                                          /* as bright as it was */
            float m = v.r > v.g ? v.r : v.g;
            if (v.b > m) m = v.b;
            if (m < .2f) m = 1;
            if (kind >= 2 && kind < 6 && m < .6f) m = .6f;      /* (hair is dark: its colour would hardly be seen) */
            if (kind >= 6) m = 1;                               /* dark blue and black as they are */
            if (kind >= 2 && w->r > .9f && w->g > .9f && w->b > .9f && m < .95f) m = .95f;   /* white is white, not grey */
            v.r = w->r * m; v.g = w->g * m; v.b = w->b * m;
        }
        memcpy(p + g32(a + 0x44), g_spot[i].name, 8);
        memcpy(p + g32(b + 0x44), &v, 16);
        c[nc++] = (call_t){ g_spot[i].mat, fn, p };
    }
    if (!nc || !run_many(c, nc)) return 0;
    for (int i = 0; i < nc; i++) free(c[i].parms);
    return nc;
}
/* Does this material, or one it was made from, name a colour of the eyes? */
static int names_eyes(uint64_t m)
{
    char b[128];
    for (int k = 0; k < 6 && alive(m); k++) {
        const uint64_t v = variable(g64(m + 0x10), "VectorParameterValues"), a = v ? g64(m + g32(v + 0x44)) : 0;
        const int cnt = v ? (int)g32(m + g32(v + 0x44) + 8) : 0;
        for (int x = 0; a && x < cnt && x < 64; x++) {
            NM(a + 48ull * (unsigned)x, b);
            if (strcasestr(b, "eye") || strcasestr(b, "iris") || strcasestr(b, "pupil")) return 1;
        }
        const uint64_t up = variable(g64(m + 0x10), "Parent");
        m = up ? g64(m + g32(up + 0x44)) : 0;
    }
    return 0;
}
static void find_trix(uint64_t who)
{
    static uint64_t told[40]; static int nt;
    static uint64_t part[64]; static call_t c[256]; static struct { uint64_t o; int slot; } at[256];
    char b[128], d[128], line[700];
    g_spots = 0;
    const int n = parts_of(who, part, 0, 64, 1);
    int nc = 0, na = 0, tell = 1, first = 1;
    const uint64_t cls = g64(who + 0x10);
    for (int i = 0; i < nt; i++) if (told[i] == cls) tell = 0;
    if (tell && nt < 40) told[nt++] = cls; else tell = 0;
    for (int i = 0; i < n; i++) nc = add_call(c, nc, 256, part[i], "GetNumMaterials", NULL, NULL, 0);
    if (nc != n || !nc || !run_many(c, nc)) { w64_log("[omni] %s: %d parts, no answer", NM(cls + 0x18, b), n); return; }
    for (int i = 0; i < nc; i++) {
        const uint64_t q = parm(c[i].fn, NULL, "IntProperty", 1);
        int32_t m = 0;
        if (q) memcpy(&m, c[i].parms + g32(q + 0x44), 4);
        free(c[i].parms);
        for (int k = 0; k < m && k < 32 && na < 256; k++) { at[na].o = part[i]; at[na++].slot = k; }
    }
    nc = 0;
    for (int i = 0; i < na; i++) nc = add_call(c, nc, 256, at[i].o, "GetMaterial", "IntProperty", &at[i].slot, 4);
    if (nc != na || !nc || !run_many(c, nc)) return;
    int ln = 0;
    line[0] = 0;
    for (int i = 0; i < na; i++) {
        const uint64_t q = parm(c[i].fn, NULL, "ObjectProperty", 1);
        uint64_t mat = 0;
        if (q) memcpy(&mat, c[i].parms + g32(q + 0x44), 8);
        free(c[i].parms);
        if (!alive(mat)) continue;
        uint64_t up = mat;                                /* a changeable copy has the name of its own: look at what it was made from */
        int hit = of_trix(NM(at[i].o + 0x18, d)), hair = 0, clothes = 0, face = 0, eye = 0;
        /* (Ben, 0.3.34's log: the Omnitrix is the parts Core, Dial and Body with MI_BenTennyson, he himself has MI_Ben_Jacket, _Face, _Hair.) */
        const int ben = strstr(NM(cls + 0x18, b), "BenTennyson") != NULL;
        for (int k = 0; k < 6 && alive(up); k++) {
            hit |= of_trix(NM(up + 0x18, b)) || (ben && (strstr(b, "MI_BenTennyson") || strstr(b, "M_Hologram")));
            hair |= ben && strstr(b, "MI_Ben_Hair") != NULL;
            /* his shirt only, the jacket of 0.3.34's log (not his trousers or shoes); the face for the colours of his eyes */
            if (ben && strstr(b, "MI_Ben_") && !strstr(b, "MI_Ben_Hair")) {
                if (strcasestr(b, "eye") || strcasestr(b, "iris")) eye = 1;
                else if (strcasestr(b, "face") || strcasestr(b, "head")) face = 1;
                else if (strcasestr(b, "jacket") || strcasestr(b, "shirt") || strcasestr(b, "top") || strcasestr(b, "torso") || strcasestr(b, "hoodie")) clothes = 1;
            }
            if (tell && !k && ln < 560) ln += snprintf(line + ln, sizeof line - (size_t)ln, "%s%s/%s", ln ? ", " : "", d, b);
            const uint64_t v = variable(g64(up + 0x10), "Parent");
            up = v ? g64(up + g32(v + 0x44)) : 0;
        }
        /* an alien's eyes: a material of their own, or the colours of the eyes in another one (only when eyes are chosen) */
        if (!ben && !hit && M.eyes > 0) {
            for (uint64_t u = mat; !eye && alive(u); ) { eye = strcasestr(NM(u + 0x18, b), "eye") != NULL; const uint64_t v = variable(g64(u + 0x10), "Parent"); u = v ? g64(u + g32(v + 0x44)) : 0; }
            if (!eye && names_eyes(mat)) face = 1;
        }
        /* (the face is kept even with no eye colour: the detector then lists its colours, and only eye colours change) */
        /* 0.3.37: the trousers took the shirt's red. A part of his own for the legs, by its name: the trousers' colours only, the shoes left alone */
        const int legs = ben && clothes && (strcasestr(d, "pant") || strcasestr(d, "trouser") || strcasestr(d, "leg") || strcasestr(d, "lower") || strcasestr(d, "bottom") || strcasestr(d, "jean"));
        if (ben && clothes && (strcasestr(d, "shoe") || strcasestr(d, "feet") || strcasestr(d, "foot") || strcasestr(d, "sneaker"))) clothes = 0;
        if (hit) clothes = face = eye = 0;
        if (hair) clothes = face = eye = 0;
        /* Special Ben: an alien's own green (bands, visor, the lines on the body) turns red, like the Omnitrix */
        const int alien = !ben && !hit && !hair && !clothes && !face && !eye && M.special > 0;
        if (!hit && !hair && !clothes && !face && !eye && !alien) continue;
        const int mine = hair ? 2 : clothes ? 3 : eye ? 4 : face ? 5 : alien ? 6 : 0;      /* 5: the face, where only the eyes' colours count; 6: an alien, only its green */
        uint64_t mid = mat;
        if (!derives(mat, "MaterialInstanceDynamic")) {
            const uint64_t fn = function(g64(at[i].o + 0x10), "CreateDynamicMaterialInstance"), e = fn ? parm(fn, NULL, "IntProperty", 0) : 0, s = fn ? parm(fn, NULL, "ObjectProperty", 0) : 0, r = fn ? parm(fn, NULL, "ObjectProperty", 1) : 0;
            uint8_t *p = e && s && r ? room_for(fn) : NULL;
            if (!p) continue;
            memcpy(p + g32(e + 0x44), &at[i].slot, 4); memcpy(p + g32(s + 0x44), &mat, 8);
            if (!run(at[i].o, fn, p)) continue;
            memcpy(&mid, p + g32(r + 0x44), 8); free(p);
            if (!alive(mid)) continue;
        }
        /* the detector: which pictures it uses (the colours may be drawn into them, then no colour setting changes them) */
        if (tell && mine >= 2) {
            char tl[600], tx[128]; int tn = 0; tl[0] = 0;
            for (uint64_t u = mat; alive(u) && tn < 540; ) {
                const uint64_t v = variable(g64(u + 0x10), "TextureParameterValues"), a = v ? g64(u + g32(v + 0x44)) : 0;
                const int cnt = v ? (int)g32(u + g32(v + 0x44) + 8) : 0;
                for (int x = 0; a && x < cnt && x < 24 && tn < 540; x++) {
                    const uint64_t tex = g64(a + 40ull * (unsigned)x + 16);
                    tn += snprintf(tl + tn, sizeof tl - (size_t)tn, "%s\"%s\"=%s", tn ? ", " : "", NM(a + 40ull * (unsigned)x, b), alive(tex) ? NM(tex + 0x18, tx) : "?");
                }
                const uint64_t pv = variable(g64(u + 0x10), "Parent"); u = pv ? g64(u + g32(pv + 0x44)) : 0;
            }
            w64_log("[omni] %s slot %d (%s): pictures: %s", NM(at[i].o + 0x18, d), at[i].slot, mine == 2 ? "hair" : mine == 3 ? (legs ? "trousers" : "shirt") : mine == 6 ? "alien" : "eyes", tn ? tl : "none");
        }
        NM(at[i].o + 0x18, d);
        /* its colours: those that it, or one that it was made from, names */
        uint64_t m = mat; int found = 0;
        for (int k = 0; k < 6 && alive(m); k++) {
            const uint64_t v = variable(g64(m + 0x10), "VectorParameterValues"), a = v ? g64(m + g32(v + 0x44)) : 0;
            const int cnt = v ? (int)g32(m + g32(v + 0x44) + 8) : 0;
            for (int x = 0; a && x < cnt && x < 64 && g_spots < SPOTS; x++) {
                uint8_t e[48];
                if (!get(a + 48ull * (unsigned)x, e, 48)) break;
                int have = 0;
                for (int y = 0; y < g_spots; y++) have |= g_spot[y].mat == mid && !memcmp(g_spot[y].name, e, 8);
                rgba_t val; memcpy(&val, e + 16, 16);
                if (have || !(val.r >= 0 && val.r < 1e4f && val.g >= 0 && val.g < 1e4f && val.b >= 0 && val.b < 1e4f)) continue;
                const int green = val.g > .02f && val.g > val.r * 1.25f && val.g > val.b * 1.25f;
                NM(a + 48ull * (unsigned)x, b);
                const char *why = "left alone";
#define TELL() do { if (tell) w64_log("[omni] %s slot %d: colour \"%s\" %.2f %.2f %.2f%s -> %s", d, at[i].slot, b, (double)val.r, (double)val.g, (double)val.b, green ? " (green)" : "", why); } while (0)
                const int eyes_here = strcasestr(b, "eye") || strcasestr(b, "iris") || strcasestr(b, "pupil");
                /* the logo on his shirt: a green colour of it, or one named so (it may glow) */
                const int logo = mine == 3 && (green || strcasestr(b, "logo") || strcasestr(b, "emblem") || strcasestr(b, "symbol") || strcasestr(b, "stripe") || strcasestr(b, "badge"));
                if (mine == 6) { if (!green) { TELL(); continue; } why = "alien green -> Omnitrix colour"; TELL();
                    g_spot[g_spots].mat = mid; memcpy(g_spot[g_spots].name, e, 8); g_spot[g_spots].was = val; g_spot[g_spots++].second = 0; found++; continue; }
                /* the 10 logo stays as the game draws it (Xavier's picture: a white circle with a black 10) */
                if (mine == 3 && (strcasestr(b, "logo") || strcasestr(b, "emblem") || strcasestr(b, "symbol") || strcasestr(b, "badge"))) { why = "left alone (logo)"; TELL(); continue; }
                if (mine >= 2 && !logo && (strcasestr(b, "emiss") || strcasestr(b, "glow"))) { TELL(); continue; }   /* his clothes and hair do not start to shine */
                const int part = mine == 3 && (strcasestr(b, "pant") || strcasestr(b, "trouser") || strcasestr(b, "jean") || strcasestr(b, "stripe") || strcasestr(b, "trim"));
                if (mine == 5) { if (!eyes_here) { TELL(); continue; } }
                else if (!logo && !part && !legs && !(mine ? 0 : green) && !strcasestr(b, "color") && !strcasestr(b, "colour") && !strcasestr(b, "tint")) { TELL(); continue; }
                int kind = mine == 5 ? 4 : mine ? mine : !green;
                if (mine == 3 && !strncasecmp(b, "Color 3", 7)) { why = "left alone (skin)"; TELL(); continue; }
                if (mine == 3 && !strncasecmp(b, "Color 2B", 8)) { why = "left alone (black shirt)"; TELL(); continue; }
                /* 0.3.38's log: his jacket, trousers, shirt, shoes and skin are one material with colour groups (1 jacket, 2 trousers, 2B shirt, 3 skin) */
                if (mine == 3 && !strncasecmp(b, "Color 2", 7)) kind = 6;
                else if (mine == 3 && (!strncasecmp(b, "Color 1", 7) || strcasestr(b, "hero") || strcasestr(b, "core"))) kind = 3;
                else if (mine == 3) {                             /* another material: its parts by name */
                    if (strcasestr(b, "pant") || strcasestr(b, "trouser") || strcasestr(b, "leg") || strcasestr(b, "jean") || strcasestr(b, "bottom")) kind = 6;
                    else if (strcasestr(b, "stripe") || strcasestr(b, "line") || strcasestr(b, "trim") || strcasestr(b, "band")) kind = 7;
                    else if (strcasestr(b, "skin") || strcasestr(b, "hand") || strcasestr(b, "glove") || strcasestr(b, "shoe") || strcasestr(b, "sole") || strcasestr(b, "lace")) { TELL(); continue; }
                    else {                                        /* no part in its name: by the colour it had (his jacket is green, his trousers dark blue, the stripes white) */
                        float hi = val.r > val.g ? val.r : val.g, lo = val.r < val.g ? val.r : val.g;
                        if (val.b > hi) hi = val.b;
                        if (val.b < lo) lo = val.b;
                        if (lo > .7f) kind = 7;
                        else if (hi < .06f) { why = "left alone (black)"; TELL(); continue; }
                        else if (!green && val.b > val.r * 1.3f && val.b >= val.g && hi < .5f) kind = 6;
                    }
                }
                why = kind == 7 ? "stripes" : kind == 6 ? "trousers" : kind == 4 ? "eyes" : kind == 3 ? (logo ? "shirt (logo)" : "shirt") : kind == 2 ? "hair" : kind ? "Omnitrix 2nd" : "Omnitrix";
                TELL();
                g_spot[g_spots].mat = mid; memcpy(g_spot[g_spots].name, e, 8); g_spot[g_spots].was = val;
                g_spot[g_spots++].second = kind; found++;
            }
            const uint64_t up2 = variable(g64(m + 0x10), "Parent");
            m = up2 ? g64(m + g32(up2 + 0x44)) : 0;
        }
#undef TELL
        if (!found && (mine == 5 || mine == 6)) continue;                /* a face that names no eye colour: left as it is */
        if (!found) {                                     /* none is named: the usual names, if the game knows them at all */
            static const char *const USUAL[] = { "Emissive Color", "EmissiveColor", "Emissive", "Color", "Glow Color", "GlowColor", "Omnitrix Color", "OmnitrixColor", "Base Color", "BaseColor", "Tint", "Hair Color", "HairColor" };
            for (unsigned y = 0; y < sizeof USUAL / sizeof *USUAL && g_spots < SPOTS; y++) {
                if (mine >= 2 && (strcasestr(USUAL[y], "emiss") || strcasestr(USUAL[y], "glow") || strcasestr(USUAL[y], "omnitrix"))) continue;
                const uint32_t id = name_id(USUAL[y]);
                if (!id) continue;
                g_spot[g_spots].mat = mid; memset(g_spot[g_spots].name, 0, 8); memcpy(g_spot[g_spots].name, &id, 4);
                g_spot[g_spots].was = mine ? (rgba_t){ .2f, .1f, .05f, 1 } : COLOUR[10]; g_spot[g_spots++].second = mine ? mine : y >= 8;
            }
            if (tell) w64_log("[omni] %s slot %d: names no colour, the usual names are tried", d, at[i].slot);
        }
    }
    (void)first;
    if (tell) w64_log("[omni] %s, %d parts, %d materials: %s", NM(cls + 0x18, b), n, na, line);
    /* the detector for a new model (a mod pack puts one at the same place): each part's model, where it is in the game, its skeleton */
    if (tell) for (int i = 0; i < n; i++) {
        const uint64_t pc = g64(part[i] + 0x10), v = variable(pc, "SkeletalMeshAsset") ? variable(pc, "SkeletalMeshAsset") : variable(pc, "SkeletalMesh");
        const uint64_t mesh = v ? g64(part[i] + g32(v + 0x44)) : 0;
        if (!alive(mesh)) continue;
        char mp[400], sp[400], x[128]; int ml = 0, sl = 0;
        mp[0] = sp[0] = 0;
        for (uint64_t o = mesh, k = 0; alive(o) && k < 8; o = g64(o + 0x20), k++) { char t2[400]; snprintf(t2, sizeof t2, "%s%s%s", NM(o + 0x18, x), ml ? "." : "", mp); ml = snprintf(mp, sizeof mp, "%s", t2); }
        const uint64_t sv = variable(g64(mesh + 0x10), "Skeleton"), sk = sv ? g64(mesh + g32(sv + 0x44)) : 0;
        for (uint64_t o = sk, k = 0; alive(o) && k < 8; o = g64(o + 0x20), k++) { char t2[400]; snprintf(t2, sizeof t2, "%s%s%s", NM(o + 0x18, x), sl ? "." : "", sp); sl = snprintf(sp, sizeof sp, "%s", t2); }
        w64_log("[model] %s %s: model %s, skeleton %s", NM(cls + 0x18, b), NM(part[i] + 0x18, d), mp, sl ? sp : "?");
        /* Ben's bones, for a new model made to fit them (a script puts its bones onto these): name, parent, where each is at rest */
        static int dumped;
        if (strstr(b, "BenTennyson") && !dumped) {
            const uint64_t fnn = function(pc, "GetNumBones"), fbn = function(pc, "GetBoneName"), fpb = function(pc, "GetParentBone"), frp = function(pc, "GetRefPoseTransform");
            int nb = 0;
            uint8_t *q = fnn ? room_for(fnn) : NULL;
            const uint64_t r0 = fnn ? parm(fnn, NULL, "IntProperty", 1) : 0;
            if (q && r0 && run(part[i], fnn, q)) memcpy(&nb, q + g32(r0 + 0x44), 4);
            free(q);
            if (nb < 8 || nb > 600 || !fbn || !fpb) continue;
            dumped = 1;
            w64_log("[bones] %s: %d bones (name, parent, position x y z, rotation x y z w, scale)", NM(part[i] + 0x18, d), nb);
            for (int bi = 0; bi < nb; bi++) {
                uint8_t nm8[8] = { 0 }, pn8[8] = { 0 }; double tr[12] = { 0 };
                const uint64_t ai = parm(fbn, NULL, "IntProperty", 0), ar = parm(fbn, NULL, "NameProperty", 1);
                uint8_t *p1 = ai && ar ? room_for(fbn) : NULL;
                if (!p1) break;
                memcpy(p1 + g32(ai + 0x44), &bi, 4);
                if (run(part[i], fbn, p1)) memcpy(nm8, p1 + g32(ar + 0x44), 8);
                free(p1);
                const uint64_t bn = parm(fpb, NULL, "NameProperty", 0), br = parm(fpb, NULL, "NameProperty", 1);
                uint8_t *p2 = bn && br ? room_for(fpb) : NULL;
                if (p2) { memcpy(p2 + g32(bn + 0x44), nm8, 8); if (run(part[i], fpb, p2)) memcpy(pn8, p2 + g32(br + 0x44), 8); free(p2); }
                if (frp) {
                    const uint64_t ti = parm(frp, NULL, "IntProperty", 0), tr0 = parm(frp, NULL, "StructProperty", 1);
                    uint8_t *p3 = ti && tr0 ? room_for(frp) : NULL;
                    if (p3) { memcpy(p3 + g32(ti + 0x44), &bi, 4); if (run(part[i], frp, p3) && g32(tr0 + 0x34) >= 96) memcpy(tr, p3 + g32(tr0 + 0x44), 96); free(p3); }
                }
                char bnm[128], pnm[128];
                name_of(g32((uint64_t)(uintptr_t)nm8), bnm, sizeof bnm); name_of(g32((uint64_t)(uintptr_t)pn8), pnm, sizeof pnm);
                /* FTransform (doubles): rotation x y z w, position x y z (and a pad), scale x y z */
                w64_log("[bone] %d %s %s %.4f %.4f %.4f %.6f %.6f %.6f %.6f %.4f %.4f %.4f", bi, bnm, pn8[0] || pn8[1] || pn8[2] || pn8[3] ? pnm : "-",
                        tr[4], tr[5], tr[6], tr[0], tr[1], tr[2], tr[3], tr[8], tr[9], tr[10]);
            }
        }
    }
}
static rgba_t turn_of(double t)                            /* the rainbow */
{
    rgba_t c = { 0, 0, 0, 1 };
    const double h = t * 6; const int s = (int)h % 6; const float f = (float)(h - (int)h);
    c.r = s == 0 || s == 5 ? 1 : s == 1 ? 1 - f : s == 4 ? f : .02f;
    c.g = s == 1 || s == 2 ? 1 : s == 0 ? f : s == 3 ? 1 - f : .02f;
    c.b = s == 3 || s == 4 ? 1 : s == 2 ? f : s == 5 ? 1 - f : .02f;
    return c;
}
/* ------------------------------------------------------------------ the galaxy sky (mod menu: Night sky)
 * Xavier's pictures, a purple planet for the moon and a blue and purple galaxy, come with the app (assets/sky, put in C:\Temp by
 * Mods.java) and become pictures of the game (KismetRenderingLibrary's ImportFileAsTexture2D). The sky (Ultra Dynamic Sky) gets them
 * where it names a picture of the moon or of the stars, and purple and blue where it names their colours: in its own settings and in
 * its changeable materials. What it has goes to the log once; all is put back when it is turned off. */
static uint64_t load_picture(uint64_t ctx, const char *win)
{
    const uint64_t fn = alive(g_rlib) ? function(g64(g_rlib + 0x10), "ImportFileAsTexture2D") : 0;
    const uint64_t w = fn ? parm(fn, NULL, "ObjectProperty", 0) : 0, f = fn ? parm(fn, NULL, "StrProperty", 0) : 0, r = fn ? parm(fn, NULL, "ObjectProperty", 1) : 0;
    uint8_t *p = w && f && r ? room_for(fn) : NULL;
    if (!p) { w64_log("[sky] no way to load a picture (%s)", fn ? "another kind of function" : alive(g_rlib) ? "no such function" : "no library"); return 0; }
    static uint16_t name[2][160]; static int k;
    uint16_t *s = name[k++ & 1]; int n = 0;
    while (win[n] && n < 159) { s[n] = (uint8_t)win[n]; n++; }
    s[n] = 0;
    struct { uint64_t data; int32_t num, max; } fs = { (uint64_t)(uintptr_t)s, n + 1, n + 1 };
    memcpy(p + g32(w + 0x44), &ctx, 8); memcpy(p + g32(f + 0x44), &fs, 16);
    uint64_t tex = 0;
    if (run(g_rlib, fn, p)) memcpy(&tex, p + g32(r + 0x44), 8);
    free(p);
    w64_log("[sky] picture %s: %s", win, alive(tex) ? "loaded" : "not loaded");
    return alive(tex) ? tex : 0;
}
static int is_moon(const char *n) { return strcasestr(n, "moon") != NULL; }
static int is_space(const char *n) { return strcasestr(n, "star") || strcasestr(n, "night sky") || strcasestr(n, "nightsky") || strcasestr(n, "milky") || strcasestr(n, "space") || strcasestr(n, "galaxy"); }
/* only where a flat picture is now (a picture of the whole sky around, a cube, would not take one) */
static int flat_picture(uint64_t o) { char b[128]; return alive(o) && !strcmp(NM(g64(o + 0x10) + 0x18, b), "Texture2D"); }
static int is_colour(const char *n) { return strcasestr(n, "color") || strcasestr(n, "colour") || strcasestr(n, "tint"); }
static void set_space(void)
{
    enum { KEPT = 64 };
    static struct { uint64_t at, mid; uint8_t name[8]; int size, tex; uint8_t was[16]; } kept[KEPT];
    static int nk, on; static uint64_t day, moon, sky; static double last;
    static const rgba_t MOONC = { .62f, .36f, 1, 1 }, SKYC = { .42f, .5f, 1, 1 };
    char b[128], t[128];
    if (!M.space || !alive(g_day)) {                      /* off: as it was */
        if (!on) return;
        for (int i = 0; i < nk; i++) {
            if (!kept[i].mid) { memcpy((void *)(uintptr_t)kept[i].at, kept[i].was, (size_t)kept[i].size); continue; }
            if (!alive(kept[i].mid)) continue;
            const uint64_t fn = function(g64(kept[i].mid + 0x10), kept[i].tex ? "SetTextureParameterValue" : "SetVectorParameterValue");
            const uint64_t a = fn ? parm(fn, NULL, "NameProperty", 0) : 0, v = fn ? parm(fn, NULL, kept[i].tex ? "ObjectProperty" : "StructProperty", 0) : 0;
            uint8_t *p = a && v ? room_for(fn) : NULL;
            if (!p) continue;
            memcpy(p + g32(a + 0x44), kept[i].name, 8); memcpy(p + g32(v + 0x44), kept[i].was, kept[i].tex ? 8 : 16);
            run(kept[i].mid, fn, p); free(p);
        }
        w64_log("[sky] the galaxy sky is off: %d things back as they were", nk);
        nk = on = 0; day = 0;
        return;
    }
    if (day == g_day && sec_now() - last < 5) return;    /* (again every 5 s: the sky may set its own colours again) */
    const int first = day != g_day;
    if (first) {
        nk = 0;
        moon = load_picture(g_day, "C:\\Temp\\galvan_moon.png");
        sky = load_picture(g_day, "C:\\Temp\\galvan_night.jpg");
    }
    day = g_day; last = sec_now(); on = 1;
    int changed = 0;
    /* its own settings */
    for (uint64_t cls = g64(g_day + 0x10); cls; cls = g64(cls + 0x40)) {
        for (uint64_t p = g64(cls + 0x50); p; p = g64(p + 0x18)) {
            const char *n = NM(p + 0x20, b), *ty = NM(g64(p + 8), t);
            const int mo = is_moon(n), sp = !mo && is_space(n);
            if (!mo && !sp) continue;
            const uint32_t size = g32(p + 0x34); const uint64_t at = g_day + g32(p + 0x44);
            uint8_t now[16] = { 0 };
            if (size <= 16) memcpy(now, (void *)(uintptr_t)at, size);
            const char *did = "left alone";
            uint8_t want[16]; int w = 0;
            if (strstr(ty, "ObjectProperty") && size == 8 && (strcasestr(n, "tex") || strcasestr(n, "picture"))) {
                const uint64_t x = mo ? moon : sky, was = g64(at);
                int mine = 0;
                for (int i = 0; i < nk; i++) mine |= !kept[i].mid && kept[i].at == at;
                if (x && (mine || flat_picture(was))) { memcpy(want, &x, 8); w = 8; did = mo ? "the purple moon" : "the galaxy"; }
                else if (x) did = "left alone (not a flat picture)";
            } else if (strstr(ty, "StructProperty") && size == 16 && is_colour(n)) {
                memcpy(want, mo ? &MOONC : &SKYC, 16); w = 16; did = mo ? "purple" : "blue";
            } else if (strstr(ty, "BoolProperty") && size == 1 && strcasestr(n, "custom") && strcasestr(n, "tex")) {
                want[0] = 1; w = 1; did = "on";
            } else if (mo && (strcasestr(n, "scale") || strcasestr(n, "size")) && (strstr(ty, "FloatProperty") || strstr(ty, "DoubleProperty"))) {
                int seen = 0;
                for (int i = 0; i < nk; i++) seen |= !kept[i].mid && kept[i].at == at;
                if (!seen) {
                    if (size == 4) { float f; memcpy(&f, now, 4); f *= 2; memcpy(want, &f, 4); } else { double d; memcpy(&d, now, 8); d *= 2; memcpy(want, &d, 8); }
                    w = (int)size; did = "twice as big";
                } else did = "twice as big";
            }
            if (first) w64_log("[sky] setting \"%s\" (%s, %u bytes): %s", n, ty, size, did);
            if (!w || !memcmp(now, want, (size_t)w)) continue;
            int seen = 0;
            for (int i = 0; i < nk; i++) seen |= !kept[i].mid && kept[i].at == at;
            if (!seen && nk < KEPT) { kept[nk].at = at; kept[nk].mid = 0; kept[nk].size = w; memcpy(kept[nk].was, now, 16); nk++; }
            memcpy((void *)(uintptr_t)at, want, (size_t)w); changed++;
        }
    }
    /* its changeable materials */
    for (uint64_t cls = g64(g_day + 0x10); cls; cls = g64(cls + 0x40)) {
        for (uint64_t p = g64(cls + 0x50); p; p = g64(p + 0x18)) {
            if (!strstr(NM(g64(p + 8), t), "ObjectProperty") || g32(p + 0x34) != 8) continue;
            const uint64_t mid = g64(g_day + g32(p + 0x44));
            if (!alive(mid) || !derives(mid, "MaterialInstanceDynamic")) continue;
            char mn[128]; NM(p + 0x20, mn);
            for (int tex = 0; tex < 2; tex++) {
                const uint64_t fn = function(g64(mid + 0x10), tex ? "SetTextureParameterValue" : "SetVectorParameterValue");
                const uint64_t a = fn ? parm(fn, NULL, "NameProperty", 0) : 0, v = fn ? parm(fn, NULL, tex ? "ObjectProperty" : "StructProperty", 0) : 0;
                if (!a || !v) continue;
                for (uint64_t m = mid; alive(m); ) {
                    const uint64_t vv = variable(g64(m + 0x10), tex ? "TextureParameterValues" : "VectorParameterValues"), arr = vv ? g64(m + g32(vv + 0x44)) : 0;
                    const int cnt = vv ? (int)g32(m + g32(vv + 0x44) + 8) : 0;
                    const unsigned stride = tex ? 40 : 48;
                    for (int x = 0; arr && x < cnt && x < 64; x++) {
                        const char *n = NM(arr + stride * (unsigned)x, b);
                        const int mo = is_moon(n), sp = !mo && is_space(n);
                        if (!mo && !sp) continue;
                        if (tex ? !(mo ? moon : sky) : !is_colour(n)) continue;
                        uint8_t e[48];
                        if (!get(arr + stride * (unsigned)x, e, stride)) break;
                        if (tex) { uint64_t o; memcpy(&o, e + 16, 8); if (o != moon && o != sky && !flat_picture(o)) continue; }
                        int seen = 0;
                        for (int i = 0; i < nk; i++) seen |= kept[i].mid == mid && !memcmp(kept[i].name, e, 8);
                        if (!seen && nk < KEPT) { kept[nk].mid = mid; kept[nk].at = 0; kept[nk].tex = tex; memcpy(kept[nk].name, e, 8); memcpy(kept[nk].was, e + 16, 16); nk++; }
                        uint8_t *q = room_for(fn);
                        if (!q) continue;
                        const uint64_t x8 = mo ? moon : sky;
                        memcpy(q + g32(a + 0x44), e, 8);
                        if (tex) memcpy(q + g32(v + 0x44), &x8, 8); else memcpy(q + g32(v + 0x44), mo ? &MOONC : &SKYC, 16);
                        if (run(mid, fn, q)) changed++;
                        free(q);
                        if (first) w64_log("[sky] material \"%s\": %s \"%s\" -> %s", mn, tex ? "picture" : "colour", n, tex ? (mo ? "the purple moon" : "the galaxy") : (mo ? "purple" : "blue"));
                    }
                    const uint64_t up = variable(g64(m + 0x10), "Parent");
                    m = up ? g64(m + g32(up + 0x44)) : 0;
                    if (m && !derives(m, "MaterialInstance")) break;
                }
            }
        }
    }
    if (first) {                                          /* what it can do to take new settings */
        char fl[600]; int fn = 0; fl[0] = 0;
        for (uint64_t cls = g64(g_day + 0x10); cls && fn < 540; cls = g64(cls + 0x40))
            for (uint64_t f = g64(cls + 0x48); f && fn < 540; f = g64(f + 0x28)) {
                const char *n = NM(f + 0x18, b);
                if (strcasestr(n, "update") || strcasestr(n, "static") || strcasestr(n, "construct") || strcasestr(n, "moon") || strcasestr(n, "star")) fn += snprintf(fl + fn, sizeof fl - (size_t)fn, "%s%s", fn ? ", " : "", n);
            }
        w64_log("[sky] what the sky can do: %s", fn ? fl : "nothing of these");
        const char *const AGAIN[] = { "Update Static Variables", "UpdateStaticVariables", "Static Properties", "Update Settings" };
        for (unsigned i = 0; i < sizeof AGAIN / sizeof *AGAIN; i++) {
            const uint64_t f = like(g64(g_day + 0x10), AGAIN[i], 1);
            uint8_t *q = f && !g64(f + 0x50) ? room_for(f) : NULL;
            if (!q) continue;
            const int ok = run(g_day, f, q); free(q);
            w64_log("[sky] %s: %s", AGAIN[i], ok ? "done" : "no answer");
            break;
        }
        w64_log("[sky] the galaxy sky is on: %d changes", changed);
    }
}
static void set_trix(int turn)                            /* five times a second */
{
    static uint64_t who, looked; static int c1, c2, fx, c3, c4, c5, c6, on, told;
    const int want = M.omni > 0 || M.omnifx == 2 || M.hair > 0 || M.clothes > 0 || M.eyes > 0 || M.special > 0;
    if (!want && !on) return;
    if (!alive(g_player)) return;
    const uint64_t v = variable(g64(g_player + 0x10), "Pawn"), o = v ? g64(g_player + g32(v + 0x44)) : 0;
    if (!alive(o)) return;
    const int other = o != who;
    if (!want) { paint(NULL, NULL, NULL, NULL, NULL, NULL, NULL); on = 0; who = 0; return; }
    if (other || (!g_spots && sec_now() - looked >= 20)) { who = o; looked = sec_now(); usleep(300000); find_trix(o); if (!g_spots) { g_bad |= 32; if (told++ < 6) w64_log("[omni] no part of its own found here"); } }
    if (!g_spots) return;
    if (!other && c1 == M.omni && c2 == M.omni2 && fx == M.omnifx && c3 == M.hair && c4 == M.clothes && c5 == M.eyes && c6 == M.special && on && !fx && c3 != 5) return;
    const int a = M.omni > 0 && M.omni < COLOURS ? M.omni : 10, b = M.omni2 > 0 && M.omni2 < COLOURS ? M.omni2 : 0;
    rgba_t x = COLOUR[a], y = b ? COLOUR[b] : x;
    if (M.omnifx == 2) { x = turn_of((turn % 60) / 60.0); y = b ? y : x; }
    if (M.omnifx == 1) {                                  /* from one to the other and back in 6 s */
        const int s = turn % 30; const float f = s < 15 ? s / 15.0f : (30 - s) / 15.0f;
        const rgba_t z = b ? COLOUR[b] : (rgba_t){ x.r * .15f, x.g * .15f, x.b * .15f, 1 };
        x = (rgba_t){ x.r + (z.r - x.r) * f, x.g + (z.g - x.g) * f, x.b + (z.b - x.b) * f, 1 };
        y = b ? COLOUR[b] : x;
    }
    static const int HAIR[] = { 0, 1, 10, 7, 3, 0, 6 };    /* blue, green, pink, purple; 5: the rainbow; 6: white */
    rgba_t h = M.hair == 5 ? turn_of((turn % 60) / 60.0) : M.hair > 0 && M.hair < 7 ? COLOUR[HAIR[M.hair]] : x;
    const rgba_t cl = COLOUR[M.clothes > 0 && M.clothes < COLOURS ? M.clothes : 0], ey = COLOUR[M.eyes > 0 && M.eyes < COLOURS ? M.eyes : 0];
    const int trix = M.omni > 0 || M.omnifx == 2;
    /* Special Ben: dark blue trousers and black stripes as well (what Mods.java sends for him: white hair, red shirt, eyes and Omnitrix) */
    static const rgba_t LEGS = { .03f, .05f, .16f, 1 }, STRIPES = { .01f, .01f, .01f, 1 };
    const int n = paint(trix ? &x : NULL, trix && (b || M.omnifx) ? &y : NULL, M.hair > 0 ? &h : NULL, M.clothes > 0 ? &cl : NULL, M.eyes > 0 ? &ey : NULL,
                        M.special > 0 ? &LEGS : NULL, M.special > 0 ? &STRIPES : NULL);
    if (!on || other || c1 != M.omni || c2 != M.omni2 || fx != M.omnifx || c3 != M.hair || c4 != M.clothes || c5 != M.eyes || c6 != M.special) { char nb[128]; w64_log("[omni] %s: %d colours changed (%d, %d, %d, hair %d, clothes %d, eyes %d)", NM(g64(o + 0x10) + 0x18, nb), n, M.omni, M.omni2, M.omnifx, M.hair, M.clothes, M.eyes); }
    c1 = M.omni; c2 = M.omni2; fx = M.omnifx; c3 = M.hair; c4 = M.clothes; c5 = M.eyes; c6 = M.special; on = 1;
}
/* Ben's model from a mod pack (Mods.java skinPacks, 0.3.43). The pack replaces the mesh of his body (CharacterMesh0) with Xavier's
 * model, fitted to Ben's own bones; his other parts (Face, Upperbody, Lowerbody, Shoes) are hidden, and each material slot of the new
 * body gets its picture C:\Temp\skin\<slot>.png: in a changeable copy of the slot's material, its colour pictures take it, its masks
 * take black (black.png). Everything it finds and does goes to the log as [skin], once for each Ben. */
static int skin_hide(const char *part) { return !strcmp(part, "Face") || !strcmp(part, "Upperbody") || !strcmp(part, "Lowerbody") || !strcmp(part, "Shoes"); }
static void set_skin(void)
{
    static uint64_t done; static int tries;
    if (M.skin <= 0 || !alive(g_player)) return;
    const uint64_t v = variable(g64(g_player + 0x10), "Pawn"), o = v ? g64(g_player + g32(v + 0x44)) : 0;
    char b[128], d[128];
    if (!alive(o) || o == done || !strstr(NM(g64(o + 0x10) + 0x18, b), "BenTennyson")) return;
    if (tries++ > 40) return;                             /* (a Ben that never takes it is not tried for ever) */
    /* the pack's pictures come with it: none there means no pack, and his own parts stay (0.3.43: only his arms were left) */
    if (!load_picture(o, "C:\\Temp\\skin\\0.png")) { w64_log("[skin] no pictures of the pack in C:\\Temp\\skin: Ben is left as he is"); done = o; return; }
    static uint64_t part[64];
    const int n = parts_of(o, part, 0, 64, 1);
    int hidden = 0, pics = 0, slots = 0;
    uint64_t body = 0;
    for (int i = 0; i < n; i++) {
        NM(part[i] + 0x18, d);
        if (!strcmp(d, "CharacterMesh0")) body = part[i];
        if (!skin_hide(d)) continue;
        const uint64_t fn = function(g64(part[i] + 0x10), "SetVisibility");
        uint8_t *p = fn ? room_for(fn) : NULL;
        if (!p) { w64_log("[skin] %s: no way to hide it", d); continue; }
        const uint8_t no = 0, yes = 1;
        set_parm(fn, p, "bNewVisibility", &no, 1); set_parm(fn, p, "bPropagateToChildren", &yes, 1);
        if (run(part[i], fn, p)) hidden++;
        free(p);
    }
    if (!body) { w64_log("[skin] %s: no body part (CharacterMesh0)", NM(g64(o + 0x10) + 0x18, b)); return; }
    /* the model in the body part: the pack's own, or the game's (then the pack did not load) */
    const uint64_t smv = like(g64(body + 0x10), "SkeletalMeshAsset", 0) ? like(g64(body + 0x10), "SkeletalMeshAsset", 0) : like(g64(body + 0x10), "SkeletalMesh", 0);
    const uint64_t sm = smv ? g64(body + g32(smv + 0x44)) : 0;
    call_t c[1]; int nc = add_call(c, 0, 1, body, "GetNumMaterials", NULL, NULL, 0);
    if (nc && run_many(c, nc)) { const uint64_t q = parm(c[0].fn, NULL, "IntProperty", 1); if (q) memcpy(&slots, c[0].parms + g32(q + 0x44), 4); free(c[0].parms); }
    w64_log("[skin] %s: model %s, %d material slots, %d parts hidden", NM(g64(o + 0x10) + 0x18, b), alive(sm) ? NM(sm + 0x18, d) : "?", slots, hidden);
    const uint64_t black = load_picture(o, "C:\\Temp\\skin\\black.png");
    for (int k = 0; k < slots && k < 32; k++) {
        char win[64]; snprintf(win, sizeof win, "C:\\Temp\\skin\\%d.png", k);
        const uint64_t pic = load_picture(o, win);
        if (!pic) continue;
        call_t g[1]; int ng = add_call(g, 0, 1, body, "GetMaterial", "IntProperty", &k, 4);
        uint64_t mat = 0;
        if (ng && run_many(g, ng)) { const uint64_t q = parm(g[0].fn, NULL, "ObjectProperty", 1); if (q) memcpy(&mat, g[0].parms + g32(q + 0x44), 8); free(g[0].parms); }
        if (!alive(mat)) { w64_log("[skin] slot %d: no material", k); continue; }
        uint64_t mid = mat;
        if (!derives(mat, "MaterialInstanceDynamic")) {
            const uint64_t fn = function(g64(body + 0x10), "CreateDynamicMaterialInstance"), e = fn ? parm(fn, NULL, "IntProperty", 0) : 0, sp = fn ? parm(fn, NULL, "ObjectProperty", 0) : 0, r = fn ? parm(fn, NULL, "ObjectProperty", 1) : 0;
            uint8_t *p = e && sp && r ? room_for(fn) : NULL;
            if (!p) continue;
            memcpy(p + g32(e + 0x44), &k, 4); memcpy(p + g32(sp + 0x44), &mat, 8);
            if (run(body, fn, p)) memcpy(&mid, p + g32(r + 0x44), 8);
            free(p);
            if (!alive(mid)) { w64_log("[skin] slot %d: no changeable copy of %s", k, NM(mat + 0x18, d)); continue; }
        }
        const uint64_t fn = function(g64(mid + 0x10), "SetTextureParameterValue");
        const uint64_t a = fn ? parm(fn, NULL, "NameProperty", 0) : 0, tv = fn ? parm(fn, NULL, "ObjectProperty", 0) : 0;
        char line[600]; int ln = 0, set = 0; line[0] = 0;
        for (uint64_t m = mid; a && tv && alive(m); ) {       /* the pictures it names, here and in what it was made from */
            const uint64_t vv = variable(g64(m + 0x10), "TextureParameterValues"), arr = vv ? g64(m + g32(vv + 0x44)) : 0;
            const int cnt = vv ? (int)g32(m + g32(vv + 0x44) + 8) : 0;
            for (int x = 0; arr && x < cnt && x < 32; x++) {
                uint8_t e[40];
                if (!get(arr + 40u * (unsigned)x, e, 40)) break;
                const char *pn = NM(arr + 40u * (unsigned)x, b);
                const int mask = strcasestr(pn, "mask") || strcasestr(pn, " id") || strcasestr(pn, "normal");
                const uint64_t to = mask ? black : pic;
                if (mask && strcasestr(pn, "normal")) continue;
                if (!to) continue;
                uint8_t *q = room_for(fn);
                if (!q) continue;
                memcpy(q + g32(a + 0x44), e, 8); memcpy(q + g32(tv + 0x44), &to, 8);
                if (run(mid, fn, q)) { set++; if (ln < 540) ln += snprintf(line + ln, sizeof line - (size_t)ln, "%s\"%s\"=%s", ln ? ", " : "", pn, mask ? "black" : "picture"); }
                free(q);
            }
            const uint64_t up = variable(g64(m + 0x10), "Parent");
            m = up ? g64(m + g32(up + 0x44)) : 0;
            if (m && !derives(m, "MaterialInstance")) break;
        }
        if (set) pics++;
        w64_log("[skin] slot %d (%s): %s", k, NM(mat + 0x18, d), set ? line : "no picture setting in it");
    }
    w64_log("[skin] done: %d of %d slots have their picture", pics, slots);
    done = o; tries = 0;
}
static void set_size(void)                                /* of who the player is now: each alien is a body of its own */
{
    static struct { uint64_t o; double b[3]; int size; } who[32]; static int n;
    if (!alive(g_player)) return;
    const uint64_t v = variable(g64(g_player + 0x10), "Pawn"), o = v ? g64(g_player + g32(v + 0x44)) : 0;
    if (!alive(o)) return;
    int i = 0;
    while (i < n && who[i].o != o) i++;
    if (i == n && M.size == 100) return;
    if (i < n && who[i].size == M.size) return;
    const uint64_t cls = g64(o + 0x10), set = function(cls, "SetActorScale3D"), is = function(cls, "GetActorScale3D"), in = set ? parm(set, NULL, "StructProperty", 0) : 0;
    if (!in || !is || (g32(in + 0x34) != 24 && g32(in + 0x34) != 12)) { g_bad |= 4; return; }
    const int wide = g32(in + 0x34) == 24;
    if (i == n) {
        if (n == 32) n = i = 0;
        uint8_t *p = room_for(is);
        uint64_t q = g64(is + 0x50);
        if (!p || !q || !run(o, is, p)) { g_bad |= 4; return; }
        for (int k = 0; k < 3; k++) { float f; if (wide) memcpy(&who[i].b[k], p + g32(q + 0x44) + 8 * k, 8); else { memcpy(&f, p + g32(q + 0x44) + 4 * k, 4); who[i].b[k] = f; } }
        free(p);
        if (!(who[i].b[0] > 0.01 && who[i].b[0] < 100)) { g_bad |= 4; return; }
        who[i].o = o; n++;
    }
    uint8_t *p = room_for(set);
    if (!p) return;
    for (int k = 0; k < 3; k++) { const double d = who[i].b[k] * M.size / 100; const float f = (float)d; if (wide) memcpy(p + g32(in + 0x44) + 8 * k, &d, 8); else memcpy(p + g32(in + 0x44) + 4 * k, &f, 4); }
    who[i].size = M.size;
    char b[128];
    if (run(o, set, p)) { free(p); w64_log("[mods] %s: %d%% of its size", NM(cls + 0x18, b), M.size); } else g_bad |= 4;
}
/* The game's own signs on the screen: seen through while the player wants none. In a menu (the pointer is there) they always show. */
/* ------------------------------------------------------------------ Albedo mode's red Omnitrix screens
 * The alien wheel, its icons and hologram, the arrows, the panel and the health bar at the top: green in the game, red in Albedo mode.
 * Every screen is walked, widget by widget (a screen's tree, a panel's slots), and what is green becomes red through the widget's own
 * setter: an image's colour or tint, a text's colour, a bar's fill, a border's colour, and the green colours of an image's material.
 * A picture that is green in itself cannot change so; the log names those (the detector), once. All goes back when it is turned off. */
static int ui_green(const float *c) { return c[1] > .15f && c[1] > c[0] * 1.4f && c[1] > c[2] * 1.4f && c[1] <= 50 && c[0] >= 0 && c[2] >= 0 && c[3] > 0 && c[3] <= 1.01f; }
static int ui_set(uint64_t w, const char *fn_name, const void *v, size_t n)      /* a setter with one colour, or a colour and the rule (FSlateColor) */
{
    const uint64_t fn = function(g64(w + 0x10), fn_name), q = fn ? parm(fn, NULL, "StructProperty", 0) : 0;
    uint8_t *p = q ? room_for(fn) : NULL;
    if (!p) return 0;
    memcpy(p + g32(q + 0x44), v, n);                      /* (FSlateColor: the colour, then rule 0, the colour given) */
    const int ok = run(w, fn, p); free(p);
    return ok;
}
static void set_ui_red(void)
{
    enum { KEPT = 600, CLS = 96, MAX = 2500 };
    static struct { uint64_t w; uint8_t kind, name[8]; float was[4]; } kept[KEPT];
    static struct { uint64_t cls; int32_t tree, root, slots, content, col, colsize, brush, brushsize, fill, bcol; uint8_t image, text, bar, border; } cc[CLS];
    static int nk, ncc, on, told; static uint64_t said[64]; static int nsaid;
    static uint64_t stack[MAX];
    static const float RED[4] = { 1, .03f, .03f, 1 };
    static const char *const SETTER[] = { "", "SetColorAndOpacity", "SetColorAndOpacity", "SetFillColorAndOpacity", "SetBrushColor", "SetBrushTintColor" };
    char b[128], d[128], e2[128];
    if (!M.special) {                                     /* off: green again */
        if (!on) return;
        int back = 0;
        for (int i = 0; i < nk; i++) {
            if (!alive(kept[i].w)) continue;
            if (kept[i].kind == 6) {
                const uint64_t fn = function(g64(kept[i].w + 0x10), "SetVectorParameterValue"), a = fn ? parm(fn, NULL, "NameProperty", 0) : 0, v = fn ? parm(fn, NULL, "StructProperty", 0) : 0;
                uint8_t *p = a && v ? room_for(fn) : NULL;
                if (!p) continue;
                memcpy(p + g32(a + 0x44), kept[i].name, 8); memcpy(p + g32(v + 0x44), kept[i].was, 16);
                back += run(kept[i].w, fn, p); free(p);
            } else back += ui_set(kept[i].w, SETTER[kept[i].kind], kept[i].was, 16);
        }
        w64_log("[ui] Albedo mode off: %d colours green again", back);
        nk = on = 0;
        return;
    }
    on = 1;
    int n = 0, seen = 0, changed = 0;
    for (int i = 0; i < g_uis && n < MAX; i++) stack[n++] = g_ui[i];
    while (n && seen < MAX) {
        const uint64_t w = stack[--n];
        if (!alive(w)) continue;
        seen++;
        const uint64_t cls = g64(w + 0x10);
        int k = 0;
        while (k < ncc && cc[k].cls != cls) k++;
        if (k == ncc) {                                   /* what this kind of widget has, once */
            if (ncc == CLS) k = ncc - 1; else ncc++;
            uint64_t v;
            cc[k].cls = cls;
#define OFF(name) ((v = variable(cls, name)) ? (int32_t)g32(v + 0x44) : -1)
            cc[k].tree = OFF("WidgetTree"); cc[k].root = OFF("RootWidget"); cc[k].slots = OFF("Slots"); cc[k].content = OFF("Content");
            cc[k].col = OFF("ColorAndOpacity"); cc[k].colsize = v ? (int32_t)g32(v + 0x34) : 0;
            cc[k].brush = OFF("Brush"); cc[k].brushsize = v ? (int32_t)g32(v + 0x34) : 0;
            cc[k].fill = OFF("FillColorAndOpacity"); cc[k].bcol = OFF("BrushColor");
#undef OFF
            cc[k].image = derives(w, "Image"); cc[k].text = derives(w, "TextBlock") || derives(w, "RichTextBlock"); cc[k].bar = derives(w, "ProgressBar"); cc[k].border = derives(w, "Border");
        }
        /* its children */
        if (cc[k].tree >= 0 && n < MAX) stack[n++] = g64(w + (uint64_t)cc[k].tree);
        if (cc[k].root >= 0 && n < MAX) stack[n++] = g64(w + (uint64_t)cc[k].root);
        if (cc[k].content >= 0 && n < MAX) stack[n++] = g64(w + (uint64_t)cc[k].content);
        if (cc[k].slots >= 0) {
            const uint64_t arr = g64(w + (uint64_t)cc[k].slots); const int cnt = (int)g32(w + (uint64_t)cc[k].slots + 8);
            for (int x = 0; arr && x < cnt && x < 256 && n < MAX; x++) stack[n++] = g64(arr + 8ull * (unsigned)x);
        }
        /* its colours */
        struct { int kind; int32_t off; } what[4]; int nw = 0;
        if (cc[k].image && cc[k].col >= 0 && cc[k].colsize == 16) what[nw++] = (typeof(what[0])){ 1, cc[k].col };
        if (cc[k].text && cc[k].col >= 0) what[nw++] = (typeof(what[0])){ 2, cc[k].col };
        if (cc[k].bar && cc[k].fill >= 0) what[nw++] = (typeof(what[0])){ 3, cc[k].fill };
        if (cc[k].border && cc[k].bcol >= 0) what[nw++] = (typeof(what[0])){ 4, cc[k].bcol };
        for (int x = 0; x < nw; x++) {
            float c[4];
            if (!get(w + (uint64_t)what[x].off, c, 16) || !ui_green(c)) continue;
            float want[4] = { RED[0], RED[1], RED[2], c[3] };
            if (nk < KEPT) { kept[nk].w = w; kept[nk].kind = (uint8_t)what[x].kind; memcpy(kept[nk].was, c, 16); nk++; }
            if (ui_set(w, SETTER[what[x].kind], want, 16)) changed++;
            if (told < 120) { told++; w64_log("[ui] %s %s: %s green %.2f %.2f %.2f -> red", NM(cls + 0x18, b), NM(w + 0x18, d), what[x].kind == 2 ? "text" : what[x].kind == 3 ? "bar" : what[x].kind == 4 ? "border" : "colour", (double)c[0], (double)c[1], (double)c[2]); }
        }
        if (cc[k].image && cc[k].brush >= 0 && cc[k].brushsize >= 32 && cc[k].brushsize <= 0x200) {
            uint8_t br[0x200];
            if (!get(w + (uint64_t)cc[k].brush, br, (size_t)cc[k].brushsize)) continue;
            for (int o = 0; o + 16 <= 0x60 && o + 16 <= cc[k].brushsize; o += 4) {        /* its tint */
                float c[4]; memcpy(c, br + o, 16);
                if (!ui_green(c)) continue;
                float want[4] = { RED[0], RED[1], RED[2], c[3] };
                if (nk < KEPT) { kept[nk].w = w; kept[nk].kind = 5; memcpy(kept[nk].was, c, 16); nk++; }
                if (ui_set(w, "SetBrushTintColor", want, 16)) changed++;
                if (told < 120) { told++; w64_log("[ui] %s %s: tint green -> red", NM(cls + 0x18, b), NM(w + 0x18, d)); }
                break;
            }
            uint64_t res = 0;                             /* its picture, or its material */
            for (int o = 0; o + 8 <= cc[k].brushsize; o += 8) { uint64_t p; memcpy(&p, br + o, 8); if (p > 0x10000 && alive(p) && (derives(p, "MaterialInterface") || derives(p, "Texture"))) { res = p; break; } }
            if (!res) continue;
            if (derives(res, "MaterialInterface")) {
                uint64_t mid = res;
                if (!derives(res, "MaterialInstanceDynamic")) {
                    const uint64_t fn = function(cls, "GetDynamicMaterial"), r = fn ? parm(fn, NULL, "ObjectProperty", 1) : 0;
                    uint8_t *p = r ? room_for(fn) : NULL;
                    mid = 0;
                    if (p && run(w, fn, p)) memcpy(&mid, p + g32(r + 0x44), 8);
                    free(p);
                    if (!alive(mid)) continue;
                }
                const uint64_t fn = function(g64(mid + 0x10), "SetVectorParameterValue"), a = fn ? parm(fn, NULL, "NameProperty", 0) : 0, v = fn ? parm(fn, NULL, "StructProperty", 0) : 0;
                if (!a || !v) continue;
                for (uint64_t m = mid; alive(m); ) {
                    const uint64_t vv = variable(g64(m + 0x10), "VectorParameterValues"), arr = vv ? g64(m + g32(vv + 0x44)) : 0;
                    const int cnt = vv ? (int)g32(m + g32(vv + 0x44) + 8) : 0;
                    for (int x = 0; arr && x < cnt && x < 64; x++) {
                        uint8_t e[48];
                        if (!get(arr + 48ull * (unsigned)x, e, 48)) break;
                        float c[4]; memcpy(c, e + 16, 16);
                        if (!ui_green(c)) continue;
                        int have = 0;
                        for (int y = 0; y < nk; y++) have |= kept[y].w == mid && kept[y].kind == 6 && !memcmp(kept[y].name, e, 8);
                        if (!have && nk < KEPT) { kept[nk].w = mid; kept[nk].kind = 6; memcpy(kept[nk].name, e, 8); memcpy(kept[nk].was, c, 16); nk++; }
                        uint8_t *p = room_for(fn);
                        if (!p) continue;
                        float want[4] = { RED[0], RED[1], RED[2], c[3] };
                        memcpy(p + g32(a + 0x44), e, 8); memcpy(p + g32(v + 0x44), want, 16);
                        changed += run(mid, fn, p); free(p);
                        if (told < 120) { told++; w64_log("[ui] %s %s: material colour \"%s\" green -> red", NM(cls + 0x18, b), NM(w + 0x18, d), NM(arr + 48ull * (unsigned)x, e2)); }
                    }
                    const uint64_t up = variable(g64(m + 0x10), "Parent");
                    m = up ? g64(m + g32(up + 0x44)) : 0;
                }
            } else {                                      /* a picture: green in itself? the detector names it, once */
                int had = 0;
                for (int y = 0; y < nsaid; y++) had |= said[y] == res;
                if (!had && nsaid < 64) { said[nsaid++] = res; w64_log("[ui] %s %s: picture %s (its own colours)", NM(cls + 0x18, b), NM(w + 0x18, d), NM(res + 0x18, e2)); }
            }
        }
    }
    if (changed) w64_log("[ui] Albedo mode: %d colours red (%d widgets looked at)", changed, seen);
}
static void set_hud(int show)
{
    static struct { uint64_t o; float was; } off[96]; static int n;
    if (show && !n) return;
    static call_t c[96]; int nc = 0;
    if (show) {
        for (int i = 0; i < n; i++) if (alive(off[i].o)) nc = add_call(c, nc, 96, off[i].o, "SetRenderOpacity", "FloatProperty", &off[i].was, 4);
        n = 0;
    } else for (int i = 0; i < g_uis && n < 96; i++) {
        const uint64_t o = g_ui[i], v = alive(o) ? variable(g64(o + 0x10), "RenderOpacity") : 0;
        int k = 0; float f = 0; const float none = 0;
        while (k < n && off[k].o != o) k++;
        if (k < n || !v || !get(o + g32(v + 0x44), &f, 4) || !(f > 0.01f)) continue;
        const int was = nc;
        nc = add_call(c, nc, 96, o, "SetRenderOpacity", "FloatProperty", &none, 4);
        if (nc > was) { off[n].o = o; off[n++].was = f; }
    }
    if (nc && run_many(c, nc)) { for (int i = 0; i < nc; i++) free(c[i].parms); w64_log("[mods] the signs on the screen: %d %s", nc, show ? "are back" : "away"); }
    if (!show && !n) g_bad |= 8;
}
static void mods(void)
{
    static int done;
    if (!alive(g_lib) || !alive(g_inst)) return;
    if (done != g_mod_new) {
        done = g_mod_new;
        if (far_on) { set_to("r.ViewDistanceScale", far0); set_to("r.StaticMeshLODDistanceScale", simple0); far_on = 0; }     /* what was there before, then what the player wants */
        for (int i = 0;; i++) {
            char name[56]; float v = 0, is = 0;
            pthread_mutex_lock(&g_mod_mu);
            const int end = i >= g_cvs;
            if (!end) { strcpy(name, g_cv[i].name); v = g_cv[i].v; is = g_cv[i].is; }
            pthread_mutex_unlock(&g_mod_mu);
            if (end) break;
            if (v == is) continue;
            const int ok = set_to(name, v);
            w64_log("[mods] %s %.2f -> %.2f%s", name, (double)is, (double)v, ok ? "" : " (not taken)");
            if (!ok) g_bad |= 16;
            pthread_mutex_lock(&g_mod_mu); g_cv[i].is = v; pthread_mutex_unlock(&g_mod_mu);
        }
    }
    hour_of_day(); set_weather(); set_size(); set_hud(M.hud); set_space(); set_ui_red(); set_skin();
}
static void *menu_main(void *u)
{
    (void)u;
    prctl(PR_SET_NAME, "IO-menu", 0, 0, 0);
    static const uint8_t is[] = { 0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x00 };
    if (!w64_user32_cursor_shown || memcmp((void *)(uintptr_t)RUN_FUNCTION, is, sizeof is)) return NULL;
    sleep(20);
    const char *pre = getenv("W64_GFX_PRESET");
    const int low = pre && !strcmp(pre, "low");
    const char *all = getenv("W64_CITY");
    for (int open = 0, turn = 0;; usleep(200000)) {
        if (!(all && *all == '0') && !w64_user32_cursor_shown()) {
            if (turn % 50 == 0) city(low);
            if (turn % 5 == 2) too_much();
            if (turn % 5 == 4) mods();
            set_trix(turn);
            if (turn++ % 15 == 7) fewer_pixels();
        }
        if (!w64_user32_cursor_shown()) { open = 0; continue; }
        open++;
        if (open == 1) set_hud(1);
        if (open == 1 || open == 3 || open == 6 || open == 12 || open % 75 == 0) find_pictures();
    }
    return NULL;
}
void w64_menu_start(void)
{
    const char *e = getenv("W64_MENU_SMALL");
    pthread_t t;
    if (e && *e == '0') return;
    if (!pthread_create(&t, NULL, menu_main, NULL)) pthread_detach(t);
}

/* prof.c: "BP_Something_C.ReceiveTick" for a function and the object it runs in */
const char *w64_script_name(uint64_t fn, uint64_t obj, char *b, size_t n);
const char *w64_script_name(uint64_t fn, uint64_t obj, char *b, size_t n)
{
    char x[128], y[128];
    snprintf(b, n, "%.60s.%.50s", NM(g64(obj + 0x10) + 0x18, x), NM(fn + 0x18, y));
    return b;
}
