/*
 * hooks.c - programs that change code while it runs: mod loaders such as UE4SS (github.com/UE4SS-RE/RE-UE4SS, MIT).
 *
 * The game's code is not run from its memory: it is translated, much of it ahead of time. A hook writes a jump over the first bytes of
 * a function in memory, and nobody would notice. Windows is told beforehand (VirtualProtect with "executable and writable"), often
 * not afterwards. So: the bytes are kept when a place is opened for writing, and compared at the next Windows calls of the same
 * thread. Changed: the functions there are translated anew (w64_jit_code_changed). A hook also makes small pieces of code of its
 * own, outside the program: that memory is made known to the translator when it becomes executable (w64_jit_add_code).
 *
 * All this only when a mod loader is there (w64_hooks_on); without one nothing here runs.
 */
#include "w64.h"
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int w64_hooks_on;
#ifdef W64_LAZY_JIT
int32_t w64_jit_add_code(uint64_t base, uint64_t size);
int32_t w64_jit_code_changed(uint64_t lo, uint64_t hi);

enum { OPEN_MAX = 32, OPEN_BYTES = 4096 };
typedef struct { uint64_t at, n; int left; uint8_t *was; } open_t;
static __thread open_t *t_open;                      /* the places this thread opened for writing */
int w64_code_open;                                   /* how many, all threads: the dispatcher looks only when there are any */
static unsigned g_changes;

static int writable_code(uint32_t prot) { prot &= 0xFF; return prot == 0x40 || prot == 0x80; }
static int executable(uint32_t prot) { return (prot & 0xF0) != 0; }

static void tell(uint64_t lo, uint64_t hi)
{
    const int n = w64_jit_code_changed(lo, hi);
    const unsigned k = __atomic_add_fetch(&g_changes, 1, __ATOMIC_RELAXED);
    if (k <= 64 || w64_trace) w64_log("[hook] code changed at %#llx, %llu bytes: %d translations forgotten", (unsigned long long)lo, (unsigned long long)(hi - lo), n);
}

static void look(open_t *o)
{
    const uint8_t *now = (const uint8_t *)(uintptr_t)o->at;
    uint64_t a = 0, b = o->n;
    if (!memcmp(now, o->was, (size_t)o->n)) { o->left--; return; }
    while (now[a] == o->was[a]) a++;
    while (now[b - 1] == o->was[b - 1]) b--;
    memcpy(o->was, now, (size_t)o->n);
    o->left = 64;                                    /* (it may not be finished: a second look at the next calls) */
    tell(o->at + a, o->at + b);
}

/* From the dispatcher, before a Windows call of any thread, while w64_code_open is not 0. */
void w64_code_look(void)
{
    if (!t_open) return;
    for (int i = 0; i < OPEN_MAX; i++) {
        open_t *o = &t_open[i];
        if (!o->was) continue;
        look(o);
        if (o->left <= 0) { free(o->was); o->was = NULL; __atomic_fetch_sub(&w64_code_open, 1, __ATOMIC_RELAXED); }
    }
}

static void open_place(uint64_t at, uint64_t n)
{
    if (!t_open && !(t_open = calloc(OPEN_MAX, sizeof *t_open))) return;
    int f = -1;
    for (int i = 0; i < OPEN_MAX; i++) {
        open_t *o = &t_open[i];
        if (!o->was) { if (f < 0) f = i; continue; }
        if (o->at == at && o->n == n) { look(o); o->left = 4096; return; }
    }
    if (f < 0) { f = 0; look(&t_open[0]); free(t_open[0].was); t_open[0].was = NULL; __atomic_fetch_sub(&w64_code_open, 1, __ATOMIC_RELAXED); }
    uint8_t *was = malloc((size_t)n);
    if (!was) return;
    memcpy(was, (const void *)(uintptr_t)at, (size_t)n);
    t_open[f] = (open_t){ at, n, 4096, was };
    __atomic_fetch_add(&w64_code_open, 1, __ATOMIC_RELAXED);
}

/* VirtualProtect, and VirtualAlloc of memory that is executable from the start. */
void w64_code_protect(uint64_t at, uint64_t n, uint32_t prot)
{
    if (!w64_hooks_on || !at || !n) return;
    w64_module_t *m = w64_module_by_va(at);
    if (!m) { if (executable(prot) && w64_jit_add_code(at, n)) w64_log("[hook] %#llx, %llu bytes: not taken as code", (unsigned long long)at, (unsigned long long)n); return; }
    if (at + n > m->base + m->size) n = m->base + m->size - at;
    if (writable_code(prot)) { for (uint64_t k = 0; k < n && k < OPEN_BYTES * 8; k += OPEN_BYTES) open_place(at + k, n - k < OPEN_BYTES ? n - k : OPEN_BYTES); }
    else if (t_open) w64_code_look();                /* (closed again: what was written is complete) */
}

/* FlushInstructionCache, WriteProcessMemory: the program itself says that there is new code. */
void w64_code_written(uint64_t at, uint64_t n)
{
    if (!w64_hooks_on || !at || !n || n > 16u << 20) return;
    w64_module_t *m = w64_module_by_va(at);
    if (t_open) w64_code_look();
    if (m && n <= 65536) tell(at, at + n);
    else if (!m) { extern int32_t w64_jit_is_plain_code(uint64_t); if (w64_jit_is_plain_code(at)) w64_jit_code_changed(at, at + n); }
}

static void FlushInstructionCache_(CPU *c) { w64_code_written(A(1), A(2)); RET(1); }
static void WriteProcessMemory_(CPU *c)
{
    uint64_t to = A(1), from = A(2), n = A(3);
    if (w64_hooks_on && to && from && n) { memcpy((void *)(uintptr_t)to, (const void *)(uintptr_t)from, (size_t)n); if (w64_module_by_va(to)) w64_code_written(to, n); }
    if (A(4)) wr64(A(4), n);
    RET(1);
}

/* VirtualAlloc2(process, address, size, type, protection, parameters, count): a hook asks for memory near the function, within the reach of
 * a 32-bit jump. First from the top of the range down, above 4 GB (the translator's fast table ends at 8 GB). */
void w64_vreg_add(uint64_t at, uint64_t size);          /* k32_sync.c */
static uint64_t alloc_between(uint64_t lo, uint64_t hi, uint64_t size)
{
    const uint64_t G = 0x10000;
    size = (size + 0xFFF) & ~0xFFFull;
    if (lo < 0x100000000ull && hi > 0x110000000ull) lo = 0x100000000ull;
    lo = (lo + G - 1) & ~(G - 1);
    static uint64_t next;                              /* where the last one was found: the places above are taken */
    uint64_t at = (hi - size) & ~(G - 1), k = __atomic_load_n(&next, __ATOMIC_RELAXED);
    if (k > lo && k < at) at = k;
    for (int i = 0; i < 65536 && at >= lo && at + size <= hi; i++, at -= G) {
        w64_module_t *m = w64_module_by_va(at);
        if (!m) m = w64_module_by_va(at + size - 1);
        if (m) { if (m->base < G + size) return 0; at = ((m->base - size) & ~(G - 1)) + G; continue; }
        void *p = mmap((void *)(uintptr_t)at, (size_t)size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p == MAP_FAILED) continue;
        if ((uint64_t)(uintptr_t)p != at) { munmap(p, (size_t)size); continue; }      /* (a kernel that does not know the flag) */
        w64_vreg_add(at, size);
        __atomic_store_n(&next, at, __ATOMIC_RELAXED);
        return at;
    }
    return 0;
}
static void VirtualAlloc2_(CPU *c)
{
    uint64_t addr = A(1), size = A(2), par = A(5), lo = 0, hi = 0;
    uint32_t type = AU(3), prot = AU(4), n = AU(6);
    for (uint32_t i = 0; par && i < n && i < 8; i++)
        if ((rd64(par + i * 16) & 0xFF) == 1) { uint64_t r = rd64(par + i * 16 + 8); if (r) { lo = rd64(r); hi = rd64(r + 8); hi = hi ? hi + 1 : 0; } }
    if (!addr && (lo || hi)) {
        uint64_t p = size ? alloc_between(lo, hi ? hi : 0x7FFF00000000ull, size) : 0;
        if (!p) { w64_log("[hook] no memory near %#llx..%#llx", (unsigned long long)lo, (unsigned long long)hi); w64_set_last_error(8); RET(0); }
        w64_code_protect(p, size, prot);
        RET(p);
    }
    c->rcx = addr; c->rdx = size; c->r8 = type & 0x3000 ? type & 0x3000 : type; c->r9 = prot;
    w64_fn f = w64_find("KERNEL32.dll", "VirtualAlloc");
    if (f) f(c); else RET(0);
}

/* QueueUserAPC to the thread itself while its DLLs start: Windows runs it before the program's first step. */
static struct { uint64_t fn, arg, tid; } g_apc[16];
static int g_napc;
static pthread_mutex_t g_apc_mu = PTHREAD_MUTEX_INITIALIZER;
static void QueueUserAPC_(CPU *c)
{
    pthread_mutex_lock(&g_apc_mu);
    int ok = g_napc < 16;
    if (ok) { g_apc[g_napc].fn = A(0); g_apc[g_napc].arg = A(2); g_apc[g_napc].tid = w64_thread_id(); g_napc++; }
    pthread_mutex_unlock(&g_apc_mu);
    RET(ok);
}

static const w64_export_t hook_exports[] = {
    { "KERNEL32.dll", "FlushInstructionCache", FlushInstructionCache_ },
    { "KERNEL32.dll", "WriteProcessMemory", WriteProcessMemory_ },
    { "KERNEL32.dll", "QueueUserAPC", QueueUserAPC_ },
    { "KERNELBASE.dll", "VirtualAlloc2", VirtualAlloc2_ },
    { "api-ms-win-core-memory-l1-1-6.dll", "VirtualAlloc2", VirtualAlloc2_ },
    { 0 }
};

static char g_dll[1400], g_logname[1400];
const char *w64_hooks_dll(void) { return g_dll; }

/* What UE4SS writes into its own log goes into ours too (the player sends one file). */
static void *log_main(void *x)
{
    (void)x;
    long at = 0;
    unsigned lines = 0;
    for (char l[1200];; usleep(300000)) {
        FILE *f = fopen(g_logname, "r");
        if (!f) continue;
        fseek(f, at, SEEK_SET);
        while (fgets(l, sizeof l, f)) {
            size_t n = strlen(l);
            if (l[n - 1] != '\n' && n < sizeof l - 1) break;      /* (the rest of the line comes later) */
            at = ftell(f);
            while (n && (l[n - 1] == '\n' || l[n - 1] == '\r')) l[--n] = 0;
            char *t = l[0] == '[' ? strchr(l, ']') : NULL;
            if (n && lines++ < 3000) w64_log("[ue4ss] | %s", t && t[1] ? t + 2 : l);
        }
        fclose(f);
    }
    return NULL;
}

/* Before the modules are mapped: is there a mod loader, and is it wanted? (W64_UE4SS=1, set by the app.) */
int w64_hooks_init(const char *gamedir)
{
    void w64_register_over(const w64_export_t *);
    const char *e = getenv("W64_UE4SS"), *from = getenv("W64_UE4SS_FROM");
    char *const p = g_dll;
    struct stat st;
    if (from) w64_log("[ue4ss] %s", from);
    if (!e || *e != '1') return 0;
    snprintf(p, sizeof g_dll, "%s/game_overlay/Galvan/Binaries/Win64/ue4ss/UE4SS.dll", w64_userdir);
    if (stat(p, &st)) snprintf(p, sizeof g_dll, "%s/Galvan/Binaries/Win64/ue4ss/UE4SS.dll", gamedir);
    if (stat(p, &st)) { w64_log("[ue4ss] switched on, but %s is not there", p); return 0; }
    {
        snprintf(g_logname, sizeof g_logname, "%s/game_overlay/Galvan/Binaries/Win64/ue4ss/UE4SS.log", w64_userdir);
        unlink(g_logname);
        pthread_t th;
        if (!pthread_create(&th, NULL, log_main, NULL)) pthread_detach(th);
    }
    w64_log("[ue4ss] UE4SS.dll, %lld KB", (long long)st.st_size >> 10);
    { extern const w64_export_t w64_ue4ss_over[]; w64_register_over(w64_ue4ss_over); }
    w64_register_over(hook_exports);
    w64_hooks_on = 1;
    return 1;
}

/* After the program's own modules, before its first step. */
void w64_hooks_start(CPU *c)
{
    if (!w64_hooks_on) return;
    w64_module_t *m = w64_module_find("UE4SS");
    if (!m) { w64_log("[ue4ss] not loaded"); return; }
    if (w64_module_attach(m)) { w64_log("[ue4ss] did not start, the game goes on without it"); return; }
    const uint64_t me = w64_thread_id();
    for (int i = 0; i < g_napc; i++)
        if (g_apc[i].fn && g_apc[i].tid == me) { uint64_t f = g_apc[i].fn; g_apc[i].fn = 0; w64_log("[ue4ss] waiting until its mods are loaded"); w64_call(c, f, 1, g_apc[i].arg); }
    w64_log("[ue4ss] started");
}
#else
int w64_hooks_init(const char *d) { (void)d; return 0; }
void w64_hooks_start(CPU *c) { (void)c; }
void w64_code_protect(uint64_t a, uint64_t n, uint32_t p) { (void)a; (void)n; (void)p; }
#endif
