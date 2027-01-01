/*
 * ue4ss_compat.c - what UE4SS (MIT, github.com/UE4SS-RE/RE-UE4SS) needs from Windows and the C++ library and no game here needed before.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <wctype.h>

static void zero_(CPU *c) { RET(0); }
static void nothing_(CPU *c) { RETV(); }
/* a host function from inside a host function: it takes its return address off the stack, ours has to stay */
static uint64_t inner(CPU *c, w64_fn f) { uint64_t sp = c->rsp; f(c); c->rsp = sp; return c->rax; }
static void pass(CPU *c, const char *dll, const char *name) { w64_fn f = w64_find(dll, name); if (f) f(c); else RET(0); }

static void NtWriteFile_(CPU *c)
{
    const char *p = (const char *)(uintptr_t)A(5);
    uint32_t n = AU(6);
    while (n && (p[n - 1] == '\n' || p[n - 1] == '\r')) n--;
    if (n) w64_log("[ue4ss out] %.*s", n > 1500 ? 1500 : (int)n, p);
    if (A(4)) { wr64(A(4), 0); wr64(A(4) + 8, AU(6)); }
    RET(0);
}
static void ProcessPrng_(CPU *c)
{
    uint8_t *p = AP(0);
    for (uint64_t n = A(1); n;) { ssize_t g = getrandom(p, n > 256 ? 256 : n, 0); if (g <= 0) break; p += g; n -= (uint64_t)g; }
    RET(1);
}
static void GetErrorInfo_(CPU *c) { if (A(1)) wr64(A(1), 0); RET(1); }

/* ---- C++20 atomic waits: the same arguments as Windows' own ---- */
static void wait_direct_(CPU *c) { pass(c, "KERNEL32.dll", "WaitOnAddress"); }
static void notify_one_(CPU *c) { pass(c, "KERNEL32.dll", "WakeByAddressSingle"); }
static void notify_all_(CPU *c) { pass(c, "KERNEL32.dll", "WakeByAddressAll"); }
static void calloc_(CPU *c) { pass(c, "api-ms-win-crt-heap-l1-1-0.dll", "calloc"); }
static void free_(CPU *c) { pass(c, "api-ms-win-crt-heap-l1-1-0.dll", "free"); }

/* ---- time zones: one, UTC ---- */
static void tz_zones_(CPU *c)
{
    static const char *names[1] = { "Etc/UTC" }, *links[1];
    static struct { int32_t err; const char *version; uint64_t n; const char **names, **links; } z = { 0, "2026a", 1, names, links };
    RET((uintptr_t)&z);
}
static void tz_current_(CPU *c) { static struct { int32_t err; const char *name; } z = { 0, "Etc/UTC" }; RET((uintptr_t)&z); }
static void tz_info_(CPU *c)
{
    static struct { int32_t err; double from, to; int32_t offset, save; const char *abbrev; } z = { 0, -8.64e15, 8.64e15, 0, 0, "UTC" };
    RET((uintptr_t)&z);
}
static void tz_leap_(CPU *c) { if (A(1)) wr64(A(1), A(0)); RET(0); }

/* ---- std::async (ConcRT): a thread for each piece of work ---- */
typedef struct { uint64_t fn, arg; } chore_t;
static void *chore_main(void *p)
{
    chore_t j = *(chore_t *)p;
    free(p);
    CPU *c = calloc(1, sizeof *c);
    w64_thread_attach(c);
    w64_call(c, j.fn, 1, j.arg);
    w64_thread_detach();
    free(c);
    return NULL;
}
static void schedule_chore_(CPU *c)
{
    chore_t *j = malloc(sizeof *j);
    pthread_attr_t at;
    pthread_t th;
    j->fn = rd64(A(0) + 8); j->arg = rd64(A(0) + 16);
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 16u << 20);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int e = pthread_create(&th, &at, chore_main, j);
    pthread_attr_destroy(&at);
    if (e) { free(j); w64_log("[ue4ss] no thread for std::async: %s", strerror(e)); }
    RET(e ? (uint64_t)-1 : 0);
}
static void tid_(CPU *c) { RET((uint32_t)w64_thread_id()); }
static void ctx_zero_(CPU *c) { if (A(0)) wr64(A(0), 0); RET(A(0)); }
static void call_in_context_(CPU *c)               /* (this, std::function<void()> by value, bool) */
{
    uint64_t f = A(1), impl = rd64(f + 56);
    if (impl) {
        w64_call(c, rd64(rd64(impl) + 16), 1, impl);                          /* _Do_call */
        impl = rd64(f + 56);
        if (impl) w64_call(c, rd64(rd64(impl) + 32), 2, impl, (uint64_t)(impl != f));  /* _Delete_this */
        wr64(f + 56, 0);
    }
    RETV();
}

/* ---- C++ streams and locales ---- */
static void exceptions_(CPU *c) { if (A(0)) wr32(A(0) + 0x14, AU(1) & 0x17); RETV(); }
static void wcscoll_(CPU *c)                       /* (a, a_end, b, b_end, collvec) */
{
    const uint16_t *a = AP(0), *ae = AP(1), *b = AP(2), *be = AP(3);
    for (; a < ae && b < be; a++, b++) if (*a != *b) RET(*a < *b ? (uint64_t)-1 : 1);
    RET(a < ae ? 1 : b < be ? (uint64_t)-1 : 0);
}
static void wcsxfrm_(CPU *c)                       /* (to, to_end, from, from_end, collvec) -> length */
{
    uint64_t room = (A(1) - A(0)) / 2, n = (A(3) - A(2)) / 2;
    if (n <= room && n) memcpy(AP(0), AP(2), n * 2);
    RET(n);
}
static void lcmap(CPU *c, int wide)                /* (locale name, flags, from, n, to, room, ...) */
{
    uint32_t flags = AU(1);
    int n = AI(3), room = AI(5);
    if (n < 0) { n = 0; if (wide) while (rd16(A(2) + (uint64_t)n * 2)) n++; else while (rd8(A(2) + (uint64_t)n)) n++; n++; }
    if (!room) RET((uint64_t)n);
    if (n > room) RET(0);
    for (int i = 0; i < n; i++) {
        uint32_t ch = wide ? rd16(A(2) + (uint64_t)i * 2) : rd8(A(2) + (uint64_t)i);
        if (wide || ch < 128) { if (flags & 0x100) ch = (uint32_t)towlower((wint_t)ch); else if (flags & 0x200) ch = (uint32_t)towupper((wint_t)ch); }
        if (wide) wr16(A(4) + (uint64_t)i * 2, (uint16_t)ch); else wr8(A(4) + (uint64_t)i, (uint8_t)ch);
    }
    RET((uint64_t)n);
}
static void lcmap_a_(CPU *c) { lcmap(c, 0); }
static void lcmap_w_(CPU *c) { lcmap(c, 1); }
static void winerror_map_(CPU *c)
{
    static const struct { int w, e; } m[] = { { 2, 2 }, { 3, 2 }, { 4, 24 }, { 5, 13 }, { 6, 22 }, { 8, 12 }, { 14, 12 }, { 15, 19 }, { 17, 18 }, { 19, 13 }, { 32, 13 },
        { 33, 37 }, { 39, 28 }, { 80, 17 }, { 87, 22 }, { 112, 28 }, { 123, 22 }, { 145, 41 }, { 183, 17 }, { 206, 38 }, { 267, 20 }, { 995, 105 }, { 0, 0 } };
    for (int i = 0; m[i].w; i++) if (m[i].w == AI(0)) RET((uint64_t)m[i].e);
    RET(0);
}
static void getlconv_(CPU *c)
{
    static const uint16_t dot[2] = { '.' }, none[1];
    static struct { const char *s[10]; char n[8]; const uint16_t *w[8]; } l;
    if (!l.s[0]) {
        for (int i = 1; i < 10; i++) l.s[i] = "";
        memset(l.n, 127, 8);
        for (int i = 0; i < 8; i++) l.w[i] = none;
        l.w[0] = dot;
        l.s[0] = ".";
    }
    RET((uintptr_t)&l);
}
static void getcvt_(CPU *c) { uint64_t r = A(1); memset((void *)(uintptr_t)r, 0, 44); wr32(r + 4, 1); wr32(r + 8, 1); RET(r); }
static void xtime_ticks_(CPU *c) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); RET((uint64_t)t.tv_sec * 10000000ull + (uint64_t)t.tv_nsec / 100); }

/* time_put<wchar_t>: put(this, result, iterator { failed, streambuf }, ios, fill, tm, format, modifier) */
static void time_put_(CPU *c)
{
    const uint64_t out = A(1), it = A(2);
    const int32_t *w = AP(5);
    struct tm t = { .tm_sec = w[0], .tm_min = w[1], .tm_hour = w[2], .tm_mday = w[3], .tm_mon = w[4], .tm_year = w[5], .tm_wday = w[6], .tm_yday = w[7], .tm_isdst = w[8] };
    char f[3] = { '%', (char)A(6), 0 }, b[128];
    const uint64_t sb = rd64(it + 8), failed = rd64(it);
    const size_t n = strftime(b, sizeof b, f, &t);
    w64_fn put = w64_find("MSVCP140.dll", "?sputc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAAG_W@Z");
    for (size_t i = 0; put && sb && i < n; i++) { c->rcx = sb; c->rdx = (uint8_t)b[i]; inner(c, put); }
    wr64(out, failed); wr64(out + 8, sb);
    RET(out);
}
static uint64_t g_facet_vt[8];
static uint64_t g_facet[4];
static void time_getcat_(CPU *c)
{
    if (!g_facet[0]) {
        for (int i = 0; i < 8; i++) g_facet_vt[i] = w64_hostfn("time_put", i < 2 ? nothing_ : zero_);
        g_facet[1] = 1;
        g_facet[0] = (uintptr_t)g_facet_vt;
    }
    if (A(0)) wr64(A(0), (uintptr_t)g_facet);
    RET(5);
}

/* codecvt between UTF-16 and UTF-8. A facet of the program's own (codecvt_utf8) is asked itself: virtual functions
 * 3 do_always_noconv, 6 do_in, 7 do_out, 8 do_unshift. */
static void setw_do_(CPU *c) { if (A(0)) wr64(A(0) + 0x28, A(1)); RETV(); }
static void setw_(CPU *c) { static uint64_t f; if (!f) f = w64_hostfn("std::setw", setw_do_); wr64(A(0), f); wr64(A(0) + 8, A(1)); RET(A(0)); }
static int own_slot(CPU *c, int slot, int n, uint64_t *r)
{
    uint64_t f = A(0) ? rd64(A(0)) : 0, a[8];
    if (f > 0x10000) f = rd64(f + (uint64_t)slot * 8);
    if (f <= 0x10000 || W64_IS_SENTINEL(f)) return 0;
    for (int i = 0; i < n; i++) a[i] = A(i);
    *r = w64_callv(c, f, n, a, 0);
    return 1;
}
static void cvt16_ctor_(CPU *c) { if (A(0)) { memset((uint8_t *)AP(0) + 8, 0, 8); wr32(A(0) + 8, AU(1)); } RET(A(0)); }
static void cvt_noconv_(CPU *c) { uint64_t r; if (own_slot(c, 3, 1, &r)) RET(r & 0xFF); RET(1); }
static void cvt_unshift_(CPU *c) { uint64_t r; if (own_slot(c, 8, 5, &r)) RET(r); wr64(A(4), A(2)); RET(0); }
static void cvt16_out_(CPU *c)                     /* (this, state, from, from_end, &from_next, to, to_end, &to_next) */
{
    uint64_t f = A(2), fe = A(3), t = A(5), te = A(6), v;
    int r = 0;
    if (own_slot(c, 7, 8, &v)) RET(v);
    while (f < fe) {
        uint32_t u = rd16(f);
        int used = 2;
        if (u >= 0xD800 && u < 0xDC00) {
            if (f + 4 > fe) { r = 1; break; }
            u = 0x10000 + ((u - 0xD800) << 10) + (rd16(f + 2) - 0xDC00u);
            used = 4;
        }
        int n = u < 0x80 ? 1 : u < 0x800 ? 2 : u < 0x10000 ? 3 : 4;
        if (t + (uint64_t)n > te) { r = 1; break; }
        uint8_t *o = (uint8_t *)(uintptr_t)t;
        if (n == 1) o[0] = (uint8_t)u;
        else { for (int i = n - 1; i > 0; i--) { o[i] = (uint8_t)(0x80 | (u & 63)); u >>= 6; } o[0] = (uint8_t)((0xF00u >> n) | u); }
        t += (uint64_t)n; f += (uint64_t)used;
    }
    wr64(A(4), f); wr64(A(7), t);
    RET((uint64_t)r);
}
static void cvt16_in_(CPU *c)                      /* the same the other way round */
{
    uint64_t f = A(2), fe = A(3), t = A(5), te = A(6), v;
    int r = 0;
    if (own_slot(c, 6, 8, &v)) RET(v);
    while (f < fe) {
        uint32_t u = rd8(f);
        int n = u < 0x80 ? 1 : u < 0xC2 ? 0 : u < 0xE0 ? 2 : u < 0xF0 ? 3 : u < 0xF5 ? 4 : 0;
        if (!n) { r = 2; break; }
        if (f + (uint64_t)n > fe) { r = 1; break; }
        if (n > 1) u &= 0x7Fu >> n;
        for (int i = 1; i < n; i++) u = u << 6 | (rd8(f + (uint64_t)i) & 63u);
        if (t + (u > 0xFFFF ? 4 : 2) > te) { r = 1; break; }
        if (u > 0xFFFF) { u -= 0x10000; wr16(t, (uint16_t)(0xD800 | u >> 10)); wr16(t + 2, (uint16_t)(0xDC00 | (u & 1023))); t += 4; }
        else { wr16(t, (uint16_t)u); t += 2; }
        f += (uint64_t)n;
    }
    wr64(A(4), f); wr64(A(7), t);
    RET((uint64_t)r);
}

/* ---- C library ---- */
static void wcslen_(CPU *c) { RET(w16len(AP(0))); }
static void wcscmp_(CPU *c)
{
    const uint16_t *a = AP(0), *b = AP(1);
    while (*a && *a == *b) { a++; b++; }
    RET(*a == *b ? 0 : *a < *b ? (uint64_t)-1 : 1);
}
static void wcscpy_(CPU *c) { memcpy(AP(0), AP(1), (w16len(AP(1)) + 1) * 2); RET(A(0)); }
static void strcpy_(CPU *c) { strcpy(AP(0), AP(1)); RET(A(0)); }
static void strtof_(CPU *c)
{
    char *e = NULL;
    c->xmm[0].f32[0] = strtof(AS(0), &e);
    if (A(1)) wr64(A(1), (uintptr_t)e);
    RETV();
}
static void ldsign_(CPU *c) { RET((c->xmm[0].u64[0] >> 63) ? 0x8000 : 0); }
static void ftelli64_(CPU *c) { extern FILE *w64_ucrt_fp(uint64_t); FILE *f = w64_ucrt_fp(A(0)); RET(f ? (uint64_t)ftello(f) : (uint64_t)-1); }
static void vfwprintf_s_(CPU *c) { pass(c, "api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vfwprintf"); }
static void lc_names_(CPU *c) { static uint64_t names[6]; RET((uintptr_t)names); }
static void DragQueryPoint_(CPU *c) { if (A(1)) wr64(A(1), 0); RET(0); }

/* No other programs from here (Lua's os.execute and io.popen). */
static void system_(CPU *c) { if (A(0)) { w64_log("[ue4ss] a script wanted to run a program: not done"); errno = ENOSYS; RET((uint64_t)-1); } RET(0); }
static FILE *fp(uint64_t a) { extern FILE *w64_ucrt_fp(uint64_t); return w64_ucrt_fp(a); }
static void fputwc_(CPU *c)
{
    FILE *f = fp(A(1));
    uint16_t u = (uint16_t)A(0);
    if (!f) RET(0xFFFF);
    if (u < 0x80) fputc(u, f);
    else { if (u >= 0x800) { fputc(0xE0 | u >> 12, f); fputc(0x80 | (u >> 6 & 63), f); } else fputc(0xC0 | u >> 6, f); fputc(0x80 | (u & 63), f); }
    RET(ferror(f) ? 0xFFFF : u);
}
static void fgetwc_(CPU *c)
{
    FILE *f = fp(A(0));
    int b = f ? fgetc(f) : EOF;
    if (b == EOF) RET(0xFFFF);
    int n = b >= 0xC2 && b < 0xE0 ? 1 : b >= 0xE0 && b < 0xF0 ? 2 : 0;
    uint32_t u = (uint32_t)(n ? b & (n == 1 ? 31 : 15) : b);
    while (n--) { int x = fgetc(f); if (x == EOF) break; u = u << 6 | (uint32_t)(x & 63); }
    RET(u & 0xFFFF);
}
static void ungetwc_(CPU *c) { FILE *f = fp(A(1)); if (f && (uint16_t)A(0) != 0xFFFF) ungetc((uint8_t)A(0), f); RET((uint16_t)A(0)); }
static void getc_(CPU *c) { FILE *f = fp(A(0)); RET((uint32_t)(f ? fgetc(f) : EOF)); }
static void freopen_(CPU *c) { RET(0); }                      /* (stdout to a console window: there is none) */
static void freopen_s_(CPU *c) { if (A(0)) wr64(A(0), 0); RET(2); }
static void wfopen_s_(CPU *c)
{
    uint64_t out = A(0);
    if (!out) RET(22);
    c->rcx = A(1); c->rdx = A(2);
    w64_fn o = w64_find("api-ms-win-crt-stdio-l1-1-0.dll", "_wfopen");
    uint64_t f = o ? inner(c, o) : 0;
    wr64(out, f);
    RET(f ? 0 : 2);
}
static void isblank_(CPU *c) { RET(AI(0) == ' ' || AI(0) == 9); }
static void ispunct_(CPU *c) { int x = AI(0); RET(x > 32 && x < 127 && !isalnum(x)); }
static void towlower_(CPU *c) { RET((uint16_t)towlower((wint_t)(uint16_t)A(0))); }
static void strcoll_(CPU *c) { RET((uint32_t)strcmp(AS(0), AS(1))); }
static void difftime_(CPU *c) { c->xmm[0].f64[0] = (double)((int64_t)A(0) - (int64_t)A(1)); RETV(); }
static void strtoull_(CPU *c) { char *e = NULL; uint64_t v = strtoull(AS(0), &e, AI(2)); if (A(1)) wr64(A(1), (uintptr_t)e); RET(v); }
static void condition_mask_(CPU *c)                            /* VerSetConditionMask(mask, type bits, condition) */
{
    static const int at[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    uint64_t m = A(0);
    for (int i = 0; i < 8; i++) if (AU(1) >> i & 1) { m |= (A(2) & 7) << (at[i] * 3); break; }
    RET(m);
}

#define CC "MSVCP140.dll"
#define IO "api-ms-win-crt-stdio-l1-1-0.dll"
#define AW "MSVCP140_ATOMIC_WAIT.dll"
#define ST "api-ms-win-crt-string-l1-1-0.dll"
static const w64_export_t tab[] = {
    { "ntdll.dll", "NtWriteFile", NtWriteFile_ }, { "bcryptprimitives.dll", "ProcessPrng", ProcessPrng_ },
    { "OLEAUT32.dll", "#200", GetErrorInfo_ }, { "SHELL32.dll", "DragQueryPoint", DragQueryPoint_ },
    { AW, "__std_atomic_wait_direct", wait_direct_ }, { AW, "__std_atomic_notify_one_direct", notify_one_ }, { AW, "__std_atomic_notify_all_direct", notify_all_ },
    { AW, "__std_calloc_crt", calloc_ }, { AW, "__std_free_crt", free_ },
    { AW, "__std_tzdb_get_time_zones", tz_zones_ }, { AW, "__std_tzdb_delete_time_zones", nothing_ },
    { AW, "__std_tzdb_get_current_zone", tz_current_ }, { AW, "__std_tzdb_delete_current_zone", nothing_ },
    { AW, "__std_tzdb_get_sys_info", tz_info_ }, { AW, "__std_tzdb_delete_sys_info", nothing_ },
    { AW, "__std_tzdb_get_leap_seconds", tz_leap_ }, { AW, "__std_tzdb_delete_leap_seconds", nothing_ },
    { CC, "?_LogWorkItemCompleted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", nothing_ },
    { CC, "?_LogWorkItemStarted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", nothing_ },
    { CC, "?_LogTaskExecutionCompleted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", nothing_ },
    { CC, "?_LogTaskCompleted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", nothing_ },
    { CC, "?_LogCancelTask@_TaskEventLogger@details@Concurrency@@QEAAXXZ", nothing_ },
    { CC, "?_LogScheduleTask@_TaskEventLogger@details@Concurrency@@QEAAX_N@Z", nothing_ },
    { CC, "??0task_continuation_context@Concurrency@@AEAA@XZ", ctx_zero_ },
    { CC, "?ReportUnhandledError@_ExceptionHolder@details@Concurrency@@AEAAXXZ", nothing_ },
    { CC, "?_Capture@_ContextCallback@details@Concurrency@@AEAAXXZ", ctx_zero_ },
    { CC, "?_Reset@_ContextCallback@details@Concurrency@@AEAAXXZ", ctx_zero_ },
    { CC, "?_CallInContext@_ContextCallback@details@Concurrency@@QEBAXV?$function@$$A6AXXZ@std@@_N@Z", call_in_context_ },
    { CC, "?GetCurrentThreadId@platform@details@Concurrency@@YAJXZ", tid_ },
    { CC, "?_ReportUnobservedException@details@Concurrency@@YAXXZ", nothing_ },
    { CC, "?_Schedule_chore@details@Concurrency@@YAHPEAU_Threadpool_chore@12@@Z", schedule_chore_ },
    { CC, "?_Release_chore@details@Concurrency@@YAXPEAU_Threadpool_chore@12@@Z", nothing_ },
    { CC, "?exceptions@ios_base@std@@QEAAXH@Z", exceptions_ },
    { CC, "_Wcscoll", wcscoll_ }, { CC, "_Wcsxfrm", wcsxfrm_ }, { CC, "__crtLCMapStringA", lcmap_a_ }, { CC, "__crtLCMapStringW", lcmap_w_ },
    { CC, "?_Winerror_map@std@@YAHH@Z", winerror_map_ },
    { CC, "?_Getlconv@_Locinfo@std@@QEBAPEBUlconv@@XZ", getlconv_ }, { CC, "?_Getcvt@_Locinfo@std@@QEBA?AU_Cvtvec@@XZ", getcvt_ },
    { CC, "_Xtime_get_ticks", xtime_ticks_ },
    { CC, "?_Getcat@?$time_put@_WV?$ostreambuf_iterator@_WU?$char_traits@_W@std@@@std@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", time_getcat_ },
    { CC, "?put@?$time_put@_WV?$ostreambuf_iterator@_WU?$char_traits@_W@std@@@std@@@std@@QEBA?AV?$ostreambuf_iterator@_WU?$char_traits@_W@std@@@2@V32@AEAVios_base@2@_WPEBUtm@@DD@Z", time_put_ },
    { CC, "??0?$codecvt@_SDU_Mbstatet@@@std@@QEAA@_K@Z", cvt16_ctor_ }, { CC, "??1?$codecvt@_SDU_Mbstatet@@@std@@MEAA@XZ", nothing_ },
    { CC, "?out@?$codecvt@_SDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEB_S1AEAPEB_SPEAD3AEAPEAD@Z", cvt16_out_ },
    { "ntdll.dll", "VerSetConditionMask", condition_mask_ }, { "api-ms-win-crt-runtime-l1-1-0.dll", "system", system_ },
    { IO, "tmpfile", zero_ }, { IO, "tmpnam", zero_ }, { IO, "_popen", zero_ }, { IO, "_pclose", zero_ }, { IO, "fputwc", fputwc_ }, { IO, "fgetwc", fgetwc_ },
    { IO, "ungetwc", ungetwc_ }, { IO, "getc", getc_ }, { IO, "freopen", freopen_ }, { IO, "freopen_s", freopen_s_ }, { IO, "_wfopen_s", wfopen_s_ },
    { ST, "isblank", isblank_ }, { ST, "ispunct", ispunct_ }, { ST, "towlower", towlower_ }, { ST, "strcoll", strcoll_ },
    { "api-ms-win-crt-time-l1-1-0.dll", "_difftime64", difftime_ }, { "api-ms-win-crt-convert-l1-1-0.dll", "strtoull", strtoull_ },
    { "api-ms-win-crt-locale-l1-1-0.dll", "___lc_codepage_func", zero_ }, { "api-ms-win-crt-locale-l1-1-0.dll", "___lc_collate_cp_func", zero_ },
    { "api-ms-win-crt-locale-l1-1-0.dll", "localeconv", getlconv_ },
    { ST, "wcslen", wcslen_ }, { ST, "wcscmp", wcscmp_ }, { ST, "wcscpy", wcscpy_ }, { ST, "strcpy", strcpy_ },
    { "api-ms-win-crt-convert-l1-1-0.dll", "strtof", strtof_ }, { "api-ms-win-crt-math-l1-1-0.dll", "_ldsign", ldsign_ },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_ftelli64", ftelli64_ }, { "api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vfwprintf_s", vfwprintf_s_ },
    { "api-ms-win-crt-locale-l1-1-0.dll", "___lc_locale_name_func", lc_names_ },
    { 0 }
};

/* ==== In place of placeholders that other games are content with: only while UE4SS is there (hooks.c) ==== */

/* basic_streambuf's virtual functions: 10 seekoff(result, offset, from, mode), 11 seekpos(result, position, mode) */
static uint64_t ios_of(uint64_t s) { uint64_t vb = s ? rd64(s) : 0; return vb ? s + (uint64_t)(int64_t)(int32_t)rd32(vb + 4) : 0; }
static int64_t pos_of(uint64_t p) { return (int64_t)rd64(p) + (int64_t)rd64(p + 8); }
static void bad_pos(uint64_t r) { memset((void *)(uintptr_t)r, 0, 24); wr64(r, ~0ull); }
static void no_pos_(CPU *c) { bad_pos(A(1)); RET(A(1)); }
static void tell(CPU *c, uint32_t mode)
{
    uint64_t self = A(0), out = A(1), ios = ios_of(self), sb = ios ? rd64(ios + 0x48) : 0;
    if (!sb || rd32(ios + 0x10) & 6) { bad_pos(out); RET(out); }
    w64_call(c, rd64(rd64(sb) + 80), 5, sb, out, (uint64_t)0, (uint64_t)1, (uint64_t)mode);
    RET(out);
}
static void tellg_(CPU *c) { tell(c, 1); }
static void tellp_(CPU *c) { tell(c, 2); }
static void seek(CPU *c, uint32_t mode, int absolute)
{
    uint64_t self = A(0), ios = ios_of(self), sb = ios ? rd64(ios + 0x48) : 0, a = A(1), from = A(2);
    uint64_t *r = calloc(3, 8);
    if (ios && mode == 1) wr32(ios + 0x10, rd32(ios + 0x10) & ~1u);
    if (sb && !(rd32(ios + 0x10) & 6)) {
        const uint64_t vt = rd64(sb), out = (uintptr_t)r;
        if (absolute) w64_call(c, rd64(vt + 88), 4, sb, out, a, (uint64_t)mode);
        else w64_call(c, rd64(vt + 80), 5, sb, out, a, (uint64_t)(uint32_t)from, (uint64_t)mode);
        if (pos_of(out) == -1) wr32(ios + 0x10, rd32(ios + 0x10) | 2);
    }
    free(r);
    RET(self);
}
static void seekg_off_(CPU *c) { seek(c, 1, 0); }
static void seekp_off_(CPU *c) { seek(c, 2, 0); }
static void seekg_pos_(CPU *c) { seek(c, 1, 1); }
static void seekp_pos_(CPU *c) { seek(c, 2, 1); }
static void fgetpos_(CPU *c) { FILE *f = fp(A(0)); if (!f) RET(22); off_t o = ftello(f); if (o < 0) RET(22); wr64(A(1), (uint64_t)o); RET(0); }
static void fsetpos_(CPU *c) { FILE *f = fp(A(0)); RET(f && !fseeko(f, (off_t)rd64(A(1)), SEEK_SET) ? 0 : 22); }
/* _get_stream_buffer_pointers(file, char ***base, char ***next, int **count): the file's buffer. Always an empty one: every byte goes
 * through fgetc, fputc, fread and fwrite. */
static void stream_pointers_(CPU *c)
{
    static struct { uint64_t f; char *base, *next; int count; } t[256];
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static unsigned turn;
    int i;
    pthread_mutex_lock(&mu);
    for (i = 0; i < 256 && t[i].f != A(0); i++) ;
    if (i == 256) { i = (int)(turn++ & 255); t[i].f = A(0); }
    t[i].base = t[i].next = NULL; t[i].count = 0;
    pthread_mutex_unlock(&mu);
    if (A(1)) wr64(A(1), (uintptr_t)&t[i].base);
    if (A(2)) wr64(A(2), (uintptr_t)&t[i].next);
    if (A(3)) wr64(A(3), (uintptr_t)&t[i].count);
    RET(0);
}
static void clearerr_(CPU *c) { FILE *f = fp(A(0)); if (f) clearerr(f); RETV(); }
static void ios_fill_(CPU *c) { uint64_t i = A(0); uint8_t o = rd8(i + 0x58); wr8(i + 0x58, (uint8_t)A(1)); RET(o); }
static void mbrtowc_(CPU *c)                       /* (to, from, n, state, cvt) */
{
    if (!A(1) || !A(2)) RET(A(1) ? (uint64_t)-2 : 0);
    uint8_t b = rd8(A(1));
    if (A(0)) wr16(A(0), b);
    RET(b ? 1 : 0);
}

/* Numbers with the stream's own settings: base, sign, prefix, capitals, width, fill, where the fill goes */
static uint64_t ios_of(uint64_t s);
static void put_text(CPU *c, uint64_t self, const char *t, int n, int prefix, int wide)
{
    char b[400];
    const uint64_t ios = ios_of(self);
    const uint32_t fl = rd32(ios + 0x18);
    const int64_t w = (int64_t)rd64(ios + 0x28);
    const uint16_t fill = wide ? rd16(ios + 0x58) : rd8(ios + 0x58);
    int pad = w > n ? (int)(w - n) : 0, o = 0;
    if (pad > 300) pad = 300;
    const int before = (fl & 0x1C0) == 0x40 ? n : (fl & 0x1C0) == 0x100 ? prefix : 0;      /* left, internal, right */
    memcpy(b, t, (size_t)before); o = before;
    memset(b + o, 1, (size_t)pad); o += pad;
    memcpy(b + o, t + before, (size_t)(n - before)); o += n - before;
    wr64(ios + 0x28, 0);
    uint16_t wb[400];
    for (int i = 0; i < o; i++) { if (wide) wb[i] = b[i] == 1 ? fill : (uint8_t)b[i]; else if (b[i] == 1) b[i] = (char)fill; }
    static w64_fn put[2];
    if (!put[wide]) put[wide] = w64_find("MSVCP140.dll", wide ? "?sputn@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAA_JPEB_W_J@Z" : "?sputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAA_JPEBD_J@Z");
    uint64_t sb = rd64(ios + 0x48);
    if (sb && put[wide] && !(rd32(ios + 0x10) & 7)) { c->rcx = sb; c->rdx = wide ? (uintptr_t)wb : (uintptr_t)b; c->r8 = (uint64_t)o; inner(c, put[wide]); }
    RET(self);
}
static void put_int(CPU *c, int bits, int is_signed, int wide)
{
    const uint64_t self = A(0), ios = ios_of(self);
    const uint32_t fl = ios ? rd32(ios + 0x18) : 0x201;
    uint64_t v = A(1);
    char b[80];
    int n = 0, p = 0;
    if (!ios) RET(self);
    if (bits < 64) v &= (1ull << bits) - 1;
    const uint32_t base = fl & 0xE00;                                                      /* dec 0x200, oct 0x400, hex 0x800 */
    if (base == 0x800) n = snprintf(b, sizeof b, fl & 4 ? (fl & 8 ? "0X%llX" : "%llX") : fl & 8 ? "0x%llx" : "%llx", (unsigned long long)v), p = fl & 8 ? 2 : 0;
    else if (base == 0x400) n = snprintf(b, sizeof b, fl & 8 ? "%#llo" : "%llo", (unsigned long long)v);
    else if (is_signed) { int64_t i = bits < 64 ? (int64_t)(v << (64 - bits)) >> (64 - bits) : (int64_t)v; n = snprintf(b, sizeof b, fl & 32 ? "%+lld" : "%lld", (long long)i); p = b[0] == '-' || b[0] == '+'; }
    else n = snprintf(b, sizeof b, "%llu", (unsigned long long)v);
    put_text(c, self, b, n, p, wide);
}
#define PUT(name, bits, sign) static void name##_(CPU *c) { put_int(c, bits, sign, 0); } static void w##name##_(CPU *c) { put_int(c, bits, sign, 1); }
PUT(pi16, 16, 1) PUT(pu16, 16, 0) PUT(pi32, 32, 1) PUT(pu32, 32, 0) PUT(pi64, 64, 1) PUT(pu64, 64, 0)

/* std::locale's insides: +8 references, +0x10 facets, +0x18 how many, +0x20 categories, +0x28 name { char *, char } */
static void new_locimp_(CPU *c)                    /* a copy, whose facets may be replaced */
{
    uint64_t from = A(0), *l = calloc(8, 8);
    const uint64_t n = rd64(from + 0x18), room = n < 64 ? 64 : n + 32;
    uint64_t *v = calloc(room, 8);
    memcpy(v, (void *)(uintptr_t)rd64(from + 0x10), n * 8);
    l[0] = rd64(from); l[1] = 1; l[2] = (uintptr_t)v; l[3] = room; l[4] = rd64(from + 0x20);
    RET((uintptr_t)l);
}
static void addfac_(CPU *c)                        /* (this, facet, id) */
{
    uint64_t l = A(0), f = A(1), id = A(2), n = rd64(l + 0x18);
    if (id >= n) {
        uint64_t *v = calloc(id + 32, 8);
        memcpy(v, (void *)(uintptr_t)rd64(l + 0x10), n * 8);
        wr64(l + 0x10, (uintptr_t)v); wr64(l + 0x18, id + 32);
    }
    if (f) wr32(f + 8, rd32(f + 8) + 1);
    wr64(rd64(l + 0x10) + id * 8, f);
    RETV();
}
static void facet_ctor_(CPU *c) { if (A(0)) { memset((uint8_t *)(uintptr_t)A(0) + 8, 0, 8); wr32(A(0) + 8, AU(1)); } RET(A(0)); }

static w64_module_t *module_of(uint64_t h) { return h ? w64_module_by_base(h) : &g_mods[0]; }
static void GetModuleInformation_(CPU *c)          /* (process, module, MODULEINFO *, size) */
{
    w64_module_t *m = module_of(A(1));
    if (!m || !A(2) || AU(3) < 24) { w64_set_last_error(6); RET(0); }
    wr64(A(2), m->base); wr32(A(2) + 8, (uint32_t)m->size); wr64(A(2) + 16, m == &g_mods[0] ? w64_entry : m->base);
    RET(1);
}
static void EnumProcessModules_(CPU *c)            /* (process, HMODULE *, bytes, needed *) */
{
    for (int i = 0; i < g_nmods && (uint32_t)(i + 1) * 8 <= AU(2); i++) wr64(A(1) + (uint64_t)i * 8, g_mods[i].base);
    if (A(3)) wr32(A(3), (uint32_t)g_nmods * 8);
    RET(1);
}
static void GetModuleBaseNameA_(CPU *c)
{
    w64_module_t *m = module_of(A(1));
    const char *n = m ? m->spec->file : "", *s = strrchr(n, '/');
    if (!m || !AU(3)) RET(0);
    snprintf(AP(2), AU(3), "%s", s ? s + 1 : n);
    RET(strlen(AP(2)));
}
static void VirtualQueryEx_(CPU *c) { c->rcx = A(1); c->rdx = A(2); c->r8 = A(3); pass(c, "KERNEL32.dll", "VirtualQuery"); }
static void no_handle_(CPU *c) { RET(~0ull); }
static void GetClassNameW_(CPU *c) { RET((uint64_t)(AI(2) > 0 ? utf8_to_w16("UnrealWindow", AP(1), AI(2)) - 1 : 0)); }

#define WIS "@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAA"
#define CIS "@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAA"
#define WOS "@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAA"
#define COS "@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAA"
#define FPOS "?AV?$fpos@U_Mbstatet@@@2@"
#define CO "?$basic_ostream@DU?$char_traits@D@std@@@std@@"
#define WO "?$basic_ostream@_WU?$char_traits@_W@std@@@std@@"
#define WV "?$codecvt@_WDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@"
const w64_export_t w64_ue4ss_over[] = {
    { CC, "??6" CO "QEAAAEAV01@F@Z", pi16_ }, { CC, "??6" WO "QEAAAEAV01@F@Z", wpi16_ },
    { CC, "??6" CO "QEAAAEAV01@G@Z", pu16_ }, { CC, "??6" WO "QEAAAEAV01@G@Z", wpu16_ },
    { CC, "??6" CO "QEAAAEAV01@H@Z", pi32_ }, { CC, "??6" WO "QEAAAEAV01@H@Z", wpi32_ },
    { CC, "??6" CO "QEAAAEAV01@I@Z", pu32_ }, { CC, "??6" WO "QEAAAEAV01@I@Z", wpu32_ },
    { CC, "??6" CO "QEAAAEAV01@J@Z", pi32_ }, { CC, "??6" WO "QEAAAEAV01@J@Z", wpi32_ },
    { CC, "??6" CO "QEAAAEAV01@K@Z", pu32_ }, { CC, "??6" WO "QEAAAEAV01@K@Z", wpu32_ },
    { CC, "??6" CO "QEAAAEAV01@_J@Z", pi64_ }, { CC, "??6" WO "QEAAAEAV01@_J@Z", wpi64_ },
    { CC, "??6" CO "QEAAAEAV01@_K@Z", pu64_ }, { CC, "??6" WO "QEAAAEAV01@_K@Z", wpu64_ },
    { CC, "?out@" WV "PEB_W1AEAPEB_WPEAD3AEAPEAD@Z", cvt16_out_ }, { CC, "?in@" WV "PEBD1AEAPEBDPEA_W3AEAPEA_W@Z", cvt16_in_ },
    { CC, "?unshift@" WV "PEAD1AEAPEAD@Z", cvt_unshift_ }, { CC, "?always_noconv@codecvt_base@std@@QEBA_NXZ", cvt_noconv_ },
    { CC, "?tellg" WIS FPOS "XZ", tellg_ }, { CC, "?tellg" CIS FPOS "XZ", tellg_ }, { CC, "?tellp" WOS FPOS "XZ", tellp_ }, { CC, "?tellp" COS FPOS "XZ", tellp_ },
    { CC, "?seekg" WIS "AEAV12@_JH@Z", seekg_off_ }, { CC, "?seekg" CIS "AEAV12@_JH@Z", seekg_off_ },
    { CC, "?seekp" WOS "AEAV12@_JH@Z", seekp_off_ }, { CC, "?seekp" COS "AEAV12@_JH@Z", seekp_off_ },
    { CC, "?seekg" WIS "AEAV12@V?$fpos@U_Mbstatet@@@2@@Z", seekg_pos_ }, { CC, "?seekg" CIS "AEAV12@V?$fpos@U_Mbstatet@@@2@@Z", seekg_pos_ },
    { CC, "?seekp" WOS "AEAV12@V?$fpos@U_Mbstatet@@@2@@Z", seekp_pos_ }, { CC, "?seekp" COS "AEAV12@V?$fpos@U_Mbstatet@@@2@@Z", seekp_pos_ },
    { CC, "?seekoff@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA" FPOS "_JHH@Z", no_pos_ }, { CC, "?seekoff@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAA" FPOS "_JHH@Z", no_pos_ },
    { CC, "?seekpos@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA" FPOS "V32@H@Z", no_pos_ }, { CC, "?seekpos@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAA" FPOS "V32@H@Z", no_pos_ },
    { CC, "?fill@?$basic_ios@DU?$char_traits@D@std@@@std@@QEAADD@Z", ios_fill_ }, { CC, "_Mbrtowc", mbrtowc_ }, { CC, "?setw@std@@YA?AU?$_Smanip@_J@1@_J@Z", setw_ },
    { CC, "?_New_Locimp@_Locimp@locale@std@@CAPEAV123@AEBV123@@Z", new_locimp_ }, { CC, "?_Addfac@_Locimp@locale@std@@AEAAXPEAVfacet@23@_K@Z", addfac_ },
    { CC, "??0?$codecvt@_WDU_Mbstatet@@@std@@QEAA@_K@Z", facet_ctor_ },
    { IO, "_get_stream_buffer_pointers", stream_pointers_ }, { IO, "fgetpos", fgetpos_ }, { IO, "fsetpos", fsetpos_ }, { IO, "clearerr", clearerr_ },
    { "KERNEL32.dll", "K32GetModuleInformation", GetModuleInformation_ }, { "PSAPI.DLL", "GetModuleInformation", GetModuleInformation_ },
    { "KERNEL32.dll", "K32EnumProcessModules", EnumProcessModules_ }, { "KERNEL32.dll", "K32GetModuleBaseNameA", GetModuleBaseNameA_ },
    { "KERNEL32.dll", "VirtualQueryEx", VirtualQueryEx_ }, { "KERNEL32.dll", "FindFirstChangeNotificationW", no_handle_ },
    { "USER32.dll", "GetClassNameW", GetClassNameW_ },
    { 0 }
};
__attribute__((constructor)) static void ue4ss_compat_init(void) { w64_register_fallback(tab); }
