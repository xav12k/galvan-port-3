/*
 * game_look.c - test versions of GALVAN: why does the game not save, and how does it keep the aliens?
 *
 * 1. "[save]" lines: every path with "SaveGames" the game asks for, and what the save plugin (Easy Multi Save) answers when it is
 *    asked to save. It cancels while levels are being loaded ("Save operation cancelled to prevent data loss"), a message only a
 *    development build shows. On a phone "being loaded" can last for ever, so the third cancelled try in a row goes through.
 * 2. saves/game_look.txt: the names and values of the game's own variables that have to do with saving, aliens and crystals, read
 *    from Unreal's object list. Only reads, twice: after two and after four minutes. W64_GAME_LOOK=0 turns both parts off.
 *
 * The addresses are those of GALVAN 0.19.4; the code there is compared first, and with another version nothing happens.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

void look_path(const char *path);
void look_opened(const char *path, int fd, int err);
void look_start(void);
int32_t w64_jit_retranslate(uint64_t va);

/* ------------------------------------------------------------------ saving */
void look_path(const char *path)
{
    static struct { uint32_t hash; int there; } seen[64];
    static int n;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    const char *at = strstr(path, "SaveGames");
    if (!at) return;
    int e = errno;
    uint32_t h = 2166136261u;
    for (const char *p = at; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    int there = access(path, F_OK) == 0, i, tell = 1;
    pthread_mutex_lock(&mu);
    for (i = 0; i < n && seen[i].hash != h; i++) { }
    if (i < n) tell = seen[i].there != there;
    else if (n < 64) n++;
    else tell = 0;
    if (i < 64) { seen[i].hash = h; seen[i].there = there; }
    pthread_mutex_unlock(&mu);
    if (tell) w64_log("[save] the game asks for %s: %s", at, there ? "there" : "not there");
    errno = e;
}
void look_opened(const char *path, int fd, int err)
{
    static int told;
    const char *at = strstr(path, "SaveGames");
    if (at && told++ < 60) w64_log("[save] opened %s: %s", at, fd >= 0 ? "ok" : strerror(err));
}

#define ASK_CALL  0x1444d23a9ull                          /* in the save node: call "is saving not possible now?" */
#define ASK_FN    0x1444d4300ull
#define LOADING   0x1444dc3a0ull                          /* are levels being loaded? */
#define ROOM      0x1444d28f1ull                          /* 15 unused bytes behind a function */
static void may_not_save(CPU *c)
{
    static int row, told;
    uint64_t node = A(0), world = rd64(node + 0x58);
    int no = (int)(w64_call(c, ASK_FN, 1, node) & 0xFF);
    int loading = no ? (int)(w64_call(c, LOADING, 1, world) & 0xFF) : 0;
    row = no ? row + 1 : 0;
    int through = no && row >= 3;
    if (told++ < 40) w64_log("[save] the game wants to save: %s%s", !no ? "yes" : loading ? "no, levels are being loaded" : "no, the world is not loaded for the first time",
                             through ? " (third time: saved all the same)" : "");
    RET(no && !through);
}
static void hook_save(void)
{
    static const uint8_t was[] = { 0x48, 0x8B, 0xCB, 0xE8, 0x52, 0x1F, 0x00, 0x00, 0x84, 0xC0, 0x74, 0x11, 0x80, 0x4B, 0x64, 0x04 };
    static const uint8_t fn[] = { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x56, 0x48, 0x83, 0xEC, 0x50, 0xF6, 0x41, 0x64, 0x08 };
    uint8_t *call = (uint8_t *)(uintptr_t)ASK_CALL, *room = (uint8_t *)(uintptr_t)ROOM;
    int empty = 1;
    for (int i = 0; i < 14; i++) if (room[i] != 0xCC) empty = 0;
    if (!empty || memcmp(call - 3, was, sizeof was) || memcmp((void *)(uintptr_t)ASK_FN, fn, sizeof fn)) { w64_log("[save] another version of the game: not watched"); return; }
    const uint64_t to = w64_hostfn("GALVAN!may_not_save", may_not_save);
    room[0] = 0xFF; room[1] = 0x25; memset(room + 2, 0, 4); memcpy(room + 6, &to, 8);          /* jmp [the next 8 bytes], like an import */
    const int32_t rel = (int32_t)(ROOM - (ASK_CALL + 5));
    memcpy(call + 1, &rel, 4);
    if (w64_jit_retranslate(ASK_CALL)) { memcpy(call - 3, was, sizeof was); w64_log("[save] not watched"); return; }
    w64_log("[save] watched");
}

/* ------------------------------------------------------------------ the game's variables */
#ifndef LOOK_OBJECTS
#define LOOK_OBJECTS 0x149404e50ull                       /* { item **chunks; item *; int max, num; ... }, 65536 items of 24 bytes a chunk */
#define LOOK_NAMES   0x149321300ull                       /* the name table: blocks from +0x10 */
#endif
static int get(uint64_t at, void *to, size_t n)
{
    struct iovec l = { to, n }, r = { (void *)(uintptr_t)at, n };
    if (at < 0x10000 || syscall(SYS_process_vm_readv, getpid(), &l, 1, &r, 1, 0) != (long)n) { memset(to, 0, n); return 0; }
    return 1;
}
static uint64_t g64(uint64_t a) { uint64_t v; get(a, &v, 8); return v; }
static uint32_t g32(uint64_t a) { uint32_t v; get(a, &v, 4); return v; }

static const char *name_of(uint32_t id, char *b, size_t cap)
{
    uint64_t block = g64(LOOK_NAMES + 0x10 + 8 * (uint64_t)(id >> 16));
    struct { uint16_t h; char s[256]; } e;
    b[0] = 0;
    if (!block) return b;
    uint64_t at = block + 2 * (uint64_t)(id & 0xFFFF);
    if (!get(at, &e.h, 2)) return b;
    size_t n = e.h >> 6;
    if (n > 255) n = 255;
    if (e.h & 1) {
        uint16_t w[256];
        if (!get(at + 2, w, 2 * n)) return b;
        for (size_t i = 0; i < n; i++) e.s[i] = w[i] < 128 ? (char)w[i] : '?';
    } else if (!get(at + 2, e.s, n)) return b;
    if (n >= cap) n = cap - 1;
    memcpy(b, e.s, n); b[n] = 0;
    return b;
}
#define NM(at, b) name_of(g32(at), b, sizeof b)
static int wanted(const char *s)
{
    static const char *const w[] = { "save", "alien", "omni", "crystal", "unlock", "currency", "dna", "transform", "playlist", "cheat", "upgrade" };
    for (size_t i = 0; i < sizeof w / sizeof *w; i++) if (strcasestr(s, w[i])) return 1;
    return 0;
}
static FILE *g_f;
static long g_left;
__attribute__((format(printf, 1, 2))) static void out(const char *f, ...)
{
    if (g_left <= 0) return;
    va_list a; va_start(a, f);
    int n = vfprintf(g_f, f, a);
    va_end(a);
    g_left -= n > 0 ? n : 0;
}
/* a variable (FProperty): +0x08 class, +0x18 next, +0x20 name, +0x34 size, +0x44 offset, from +0x70 on what its kind needs */
static void value(uint64_t p, uint64_t at, int depth)
{
    char k[64], b[256];
    NM(g64(p + 8), k);
    if (!strcmp(k, "BoolProperty")) {
        uint8_t m[4], v = 0;
        get(p + 0x70, m, 4); get(at + m[1], &v, 1);
        out("%s", v & (m[3] ? m[3] : 0xFF) ? "true" : "false");
    } else if (!strcmp(k, "IntProperty") || !strcmp(k, "UInt32Property")) out("%d", (int)g32(at));
    else if (!strcmp(k, "ByteProperty") || !strcmp(k, "EnumProperty")) { uint8_t v; get(at, &v, 1); out("%u", v); }
    else if (!strcmp(k, "Int64Property")) out("%lld", (long long)g64(at));
    else if (!strcmp(k, "FloatProperty")) { float v; get(at, &v, 4); out("%g", v); }
    else if (!strcmp(k, "DoubleProperty")) { double v; get(at, &v, 8); out("%g", v); }
    else if (!strcmp(k, "NameProperty")) out("'%s'", NM(at, b));
    else if (!strcmp(k, "StrProperty")) {
        uint16_t w[80]; int n = (int)g32(at + 8);
        if (n > 80) n = 80;
        out("\"");
        if (n > 0 && get(g64(at), w, 2 * (size_t)n)) for (int i = 0; i < n && w[i]; i++) out("%c", w[i] < 128 ? (int)w[i] : '?');
        out("\"");
    } else if (!strcmp(k, "ObjectProperty") || !strcmp(k, "ClassProperty") || !strcmp(k, "ObjectPtrProperty")) { uint64_t o = g64(at); out("%s", o ? NM(o + 0x18, b) : "none"); }
    else if (!strcmp(k, "StructProperty") && depth < 3) {
        uint64_t q = g64(g64(p + 0x70) + 0x50);
        out("{");
        for (int i = 0; q && i < 60; i++, q = g64(q + 0x18)) { out("%s%s=", i ? ", " : "", NM(q + 0x20, b)); value(q, at + g32(q + 0x44), depth + 1); }
        out("}");
    } else if (!strcmp(k, "ArrayProperty") && depth < 3) {
        uint64_t in = g64(p + 0x78), d = g64(at); int n = (int)g32(at + 8), sz = (int)g32(in + 0x34);
        out("%s x %d [", NM(g64(in + 8), b), n);
        for (int i = 0; i < n && i < 60 && sz > 0 && sz < 4096; i++) { if (i) out(", "); value(in, d + (uint64_t)i * (uint64_t)sz, depth + 1); }
        out("]");
    } else if (!strcmp(k, "MapProperty") && depth < 3) {
        uint64_t key = g64(p + 0x70), val = g64(p + 0x78), d = g64(at); int n = (int)g32(at + 8), vo = (int)g32(p + 0x80), sz = (int)g32(p + 0x8C);
        out("map of %d <", n);
        for (int i = 0; i < n && i < 60 && sz >= 8 && sz < 4096 && vo > 0 && vo < sz; i++) { uint64_t e = d + (uint64_t)i * (uint64_t)sz; if (i) out(", "); value(key, e, depth + 1); out(": "); value(val, e + (uint64_t)vo, depth + 1); }
        out(">");
    } else out("(%s)", k);
}
#define MAXC 6000
static uint64_t g_cls[MAXC];
static int g_ncls;
static int known(uint64_t c) { for (int i = 0; i < g_ncls; i++) if (g_cls[i] == c) return 1; return 0; }
static uint64_t object(uint32_t i) { static uint32_t have = ~0u; static uint64_t chunk; if ((i >> 16) != have) { have = i >> 16; chunk = g64(g64(LOOK_OBJECTS) + 8 * (uint64_t)have); } return chunk ? g64(chunk + 24 * (uint64_t)(i & 0xFFFF)) : 0; }

static void look_once(const char *file)
{
    char a[256], b[256], c[256];
    const uint32_t num = g32(LOOK_OBJECTS + 0x14);
    if (num < 1000 || num > 8000000) { w64_log("[look] no list of objects (%u)", num); return; }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.part", file);
    if (!(g_f = fopen(tmp, "w"))) { w64_log("[look] %s: %s", tmp, strerror(errno)); return; }
    g_left = 12 << 20; g_ncls = 0;
    out("%u objects\n", num);
    int calibrated = 0;
    for (uint32_t i = 0; i < num; i++) {
        uint64_t o = object(i), k = o ? g64(o + 0x10) : 0;
        if (!k) continue;
        NM(k + 0x18, a);
        if (!calibrated && !strcmp(a, "ScriptStruct") && !strcmp(NM(o + 0x18, b), "Vector")) {
            calibrated = 1;
            uint64_t p = g64(o + 0x50);
            out("Vector:");
            for (int j = 0; p && j < 3; j++, p = g64(p + 0x18)) out(" %s at %u size %u", NM(p + 0x20, c), g32(p + 0x44), g32(p + 0x34));
            out("\n");
        }
        int isenum = !strcmp(a, "UserDefinedEnum");
        if (isenum) {
            if (!wanted(NM(o + 0x18, b))) continue;
            uint64_t d = g64(o + 0x40); int n = (int)g32(o + 0x48);
            out("\nenum %s:", b);
            for (int j = 0; j < n && j < 200; j++) out(" %s=%lld", NM(d + 16 * (uint64_t)j, c), (long long)g64(d + 16 * (uint64_t)j + 8));
            out("\n");
            continue;
        }
        if (strcmp(a, "BlueprintGeneratedClass") && strcmp(a, "WidgetBlueprintGeneratedClass") && strcmp(a, "UserDefinedStruct")) continue;
        NM(o + 0x18, b);
        int hit = wanted(b);
        uint64_t p = g64(o + 0x50);
        for (int j = 0; p && j < 1500 && !hit; j++, p = g64(p + 0x18)) hit = wanted(NM(p + 0x20, c));
        if (!hit) continue;
        if (g_ncls < MAXC) g_cls[g_ncls++] = o;
        out("\n%s %s : %s\n", a, b, NM(g64(o + 0x40) + 0x18, c));
        p = g64(o + 0x50);
        for (int j = 0; p && j < 1500; j++, p = g64(p + 0x18)) out("  +%#x %s %s\n", g32(p + 0x44), NM(g64(p + 8), a), NM(p + 0x20, c));
        uint64_t f = g64(o + 0x48);
        for (int j = 0; f && j < 1500; j++, f = g64(f + 0x28)) out("%s%s", j ? " " : "  functions: ", NM(f + 0x18, c));
        out("\n");
    }
    out("\n==== values\n");
    int objs = 0;
    for (uint32_t i = 0; i < num && g_left > 0; i++) {
        uint64_t o = object(i), k = o ? g64(o + 0x10) : 0, first = k;
        if (!k || !known(k)) continue;
        int cdo = (g32(o + 8) & 0x10) != 0;
        objs++;
        out("\n%s%s (%s) in %s\n", cdo ? "[default] " : "", NM(o + 0x18, a), NM(k + 0x18, b), NM(g64(o + 0x20) + 0x18, c));
        for (int up = 0; k && up < 12; up++, k = g64(k + 0x40)) {
            if (k != first && !known(k)) continue;
            uint64_t p = g64(k + 0x50);
            for (int j = 0; p && j < 1500; j++, p = g64(p + 0x18)) {
                NM(p + 0x20, a);
                if (!strncmp(a, "CallFunc_", 9) || !strncmp(a, "K2Node_", 7) || !strncmp(a, "Temp_", 5)) continue;
                out("  %s = ", a); value(p, o + g32(p + 0x44), 0); out("\n");
            }
        }
    }
    fclose(g_f);
    rename(tmp, file);
    w64_log("[look] %u objects, %d classes, %d of their objects: written to game_look.txt", num, g_ncls, objs);
}
static void *look_main(void *u)
{
    (void)u;
    prctl(PR_SET_NAME, "game-look", 0, 0, 0);
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
    const char *d = getenv("W64_SAVEDIR");
    char f[1024];
    snprintf(f, sizeof f, "%s/game_look.txt", d && *d ? d : w64_userdir);
    sleep(120);
    look_once(f);
    sleep(120);
    look_once(f);
    return NULL;
}
/* The game's own frame limit (t.MaxFPS). On a Dimensity 8400 the main thread slept two thirds of the time and the game stood at 15
 * pictures a second with everything idle (0.2.8's log): something had set it to 15. A limit under 30, and under the one chosen in
 * the launcher, is put back to that; one of 30 or more is the player's own choice in the game's menu. */
#define MAXFPS_READ 0x144446f76ull                        /* mov rbx, [the setting's values]; the values are two floats */
#define MAXFPS_AT   0x149595818ull
static void *limit_main(void *arg)
{
    (void)arg;
    prctl(PR_SET_NAME, "IO-limit");
    const char *e = getenv("W64_FPS_CAP");
    const float cap = e && *e ? (float)atoi(e) : 0, least = cap > 0 && cap < 30 ? cap : 30;
    float last = -1;
    for (int told = 0;; sleep(3)) {
        float v[2];
        const uint64_t at = g64(MAXFPS_AT);
        if (!at || !get(at, v, sizeof v)) continue;
        if (v[0] != last && told < 30) { told++; w64_log("[limit] the game's own frame limit is %.0f", (double)v[0]); }
        last = v[0];
        if (v[0] <= 0 || v[0] >= least) continue;
        float to[2] = { least, least };
        struct iovec l = { to, sizeof to }, r = { (void *)(uintptr_t)at, sizeof to };
        if (syscall(SYS_process_vm_writev, getpid(), &l, 1, &r, 1, 0) == (long)sizeof to && told < 30) w64_log("[limit] raised to %.0f", (double)least);
    }
    return NULL;
}
static void limit_start(void)
{
    static const uint8_t is[] = { 0x48, 0x8B, 0x1D, 0x9B, 0xE8, 0x14, 0x05 };
    pthread_t t;
    if (memcmp((void *)(uintptr_t)MAXFPS_READ, is, sizeof is)) return;
    if (!pthread_create(&t, NULL, limit_main, NULL)) pthread_detach(t);
}

void look_start(void)
{
    const char *e = getenv("W64_GAME_LOOK");
    static const uint8_t is[] = { 0xE8, 0x52, 0x1F, 0x00, 0x00 };
    if ((e && *e == '0') || g_nmods <= 0 || g_mods[0].base != 0x140000000ull || g_mods[0].size < 0x9f00000 || memcmp((void *)(uintptr_t)ASK_CALL, is, 5)) return;
    limit_start();
    hook_save();
    pthread_t t;
    if (!pthread_create(&t, NULL, look_main, NULL)) pthread_detach(t);
}
