/*
 * galvan_compat.c - Windows functions that Unreal Engine 5.6 (GALVAN) imports and the shared runtime did not have.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <arpa/inet.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

static void g_zero(CPU *c) { RET(0); }
static void g_efail(CPU *c) { RET(0x80004005u); }
static void g_one(CPU *c) { RET(1); }

/* CreateFile2(name, access, share, disposition, params): CreateFileW with the flags in a structure */
static void g_createfile2(CPU *c)
{
    static w64_fn cf;
    if (!cf) cf = w64_find("KERNEL32.dll", "CreateFileW");
    uint64_t p = A(4), attr = p ? (rd32(p + 4) | rd32(p + 8)) : 0x80, name = A(0), acc = A(1), share = A(2), disp = A(3);
    static uint64_t va;
    if (!va) va = w64_hostfn("KERNEL32.dll!CreateFileW", cf);
    uint64_t r = w64_call(c, va, 7, name, acc, share, (uint64_t)0, disp, attr, (uint64_t)0);
    RET(r);
}
static void g_inet_ntopw(CPU *c)
{
    int af = AI(0);
    char b[64];
    uint16_t *dst = AP(2);
    if (!AP(1) || !dst || !A(3) || !inet_ntop(af == 23 ? AF_INET6 : AF_INET, AP(1), b, sizeof b) || strlen(b) >= A(3)) RET(0);
    utf8_to_w16(b, dst, (int)A(3));
    RET(A(2));
}
static void g_wcsnlen(CPU *c)
{
    const uint16_t *s = AW(0);
    size_t n = 0, cap = (size_t)A(1);
    while (s && n < cap && s[n]) n++;
    RET(n);
}
static void g_strtof_l(CPU *c) { RETF(AS(0) ? strtof(AS(0), (char **)AP(1)) : 0.0f); }
static void g_fdsign(CPU *c) { RET(signbit(AF(0)) ? 0x8000u : 0); }

/* the *_s forms take the same arguments as the plain ones: they only check more */
static void g_vfprintf_s(CPU *c) { static w64_fn f; if (!f) f = w64_find("api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vfprintf"); f(c); }
static void g_vswprintf_s(CPU *c) { static w64_fn f; if (!f) f = w64_find("api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vswprintf"); f(c); }
static void g_getdcex(CPU *c) { static w64_fn f; if (!f) f = w64_find("USER32.dll", "GetDC"); f(c); }

/* C library: the "_l" forms take a locale we do not have: always "C" */
static void g_strtol_l(CPU *c)
{
    long long v = AS(0) ? strtoll(AS(0), (char **)AP(1), AI(2)) : 0;
    RET((uint32_t)(v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : v));       /* long is 32 bits there */
}
static void g_strtod_l(CPU *c) { RETD(AS(0) ? strtod(AS(0), (char **)AP(1)) : 0.0); }
static void g_mbstowcs(CPU *c)
{
    uint16_t *d = AP(0);
    const char *s = AS(1);
    size_t n = (size_t)A(2), i = 0;
    if (!s) RET(-1);
    if (!d) RET(strlen(s));
    for (; i < n; i++) if (!(d[i] = (uint8_t)s[i])) break;
    RET(i);
}
static void g_copysign(CPU *c) { RETD(copysign(AD(0), AD(1))); }
static void g_neg1(CPU *c) { RET((uint64_t)-1); }
static void g_dup(CPU *c) { int r = AI(0) >= 0 && AI(0) <= 2 ? dup(AI(0)) : -1; RET((uint32_t)r); }
static void g_wfsopen(CPU *c) { static w64_fn f; if (!f) f = w64_find("api-ms-win-crt-stdio-l1-1-0.dll", "_wfopen"); f(c); }
static void g_rand_s(CPU *c)
{
    uint32_t v = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) { if (fread(&v, 4, 1, f) != 1) v = 0; fclose(f); }
    if (!AP(0)) RET(22);
    wr32(A(0), v);
    RET(0);
}
static void g_sys_errlist(CPU *c)
{
    static uint64_t t[44];
    if (!t[0]) for (int i = 43; i >= 0; i--) t[i] = (uint64_t)(uintptr_t)strdup(i < 43 ? strerror(i) : "Unknown error");
    RET((uint64_t)(uintptr_t)t);
}
static void g_create_locale(CPU *c) { static uint64_t loc[32]; RET((uint64_t)(uintptr_t)loc); }
static void g_wenviron(CPU *c)
{
    static uint64_t list[1], p;                                  /* an empty list */
    p = (uint64_t)(uintptr_t)list;
    RET((uint64_t)(uintptr_t)&p);
}
static void g_fullpath(CPU *c)
{
    static uint64_t gfp;
    if (!gfp) gfp = w64_hostfn("KERNEL32.dll!GetFullPathNameA", w64_find("KERNEL32.dll", "GetFullPathNameA"));
    uint64_t buf = A(0), cap = A(2), src = A(1);
    if (!buf) { cap = 1024; buf = (uint64_t)(uintptr_t)calloc(1, cap); }
    uint32_t n = (uint32_t)w64_call(c, gfp, 4, src, cap, buf, (uint64_t)0);
    RET(n && n < cap ? buf : 0);
}
static void g_mbspbrk(CPU *c) { RET((uint64_t)(uintptr_t)(AS(0) && AS(1) ? strpbrk(AS(0), AS(1)) : NULL)); }
static void g_mbsnbcmp(CPU *c) { int r = AS(0) && AS(1) ? strncmp(AS(0), AS(1), (size_t)A(2)) : 0; RET((uint32_t)(r < 0 ? -1 : r > 0)); }

extern __thread uint8_t *w64_teb;
static void g_stack_limits(CPU *c)                               /* (low, high), from the thread's TEB */
{
    uint64_t t = (uint64_t)(uintptr_t)w64_teb;
    if (A(0)) wr64(A(0), t ? rd64(t + 0x10) : 0);
    if (A(1)) wr64(A(1), t ? rd64(t + 0x08) : 0);
    RETV();
}
static uint64_t g_via(CPU *c, const char *fn)
{
    uint64_t *v = calloc(1, 16);
    w64_call(c, w64_hostfn(fn, w64_find("KERNEL32.dll", fn)), 1, (uint64_t)(uintptr_t)v);
    uint64_t r = v[0];
    free(v);
    return r;
}
static void g_perf_freq(CPU *c) { static uint64_t f; if (!f) f = g_via(c, "QueryPerformanceFrequency"); RET(f); }
static void g_perf_count(CPU *c) { RET(g_via(c, "QueryPerformanceCounter")); }

/* DirectSound: no device (Unreal's microphone list asks) */
static void g_nodriver(CPU *c) { RET(0x88780078u); }

/* OpenCV: Unreal's camera calibration tools. The game never uses them, but their plugin hands over its memory functions at
 * the start. */
static void g_cv(CPU *c) { const char *w64_current_hostfn(void); w64_log("[opencv] %s -> not here", w64_current_hostfn()); RET(0); }

static const w64_export_t galvan_exports[] = {
    { "KERNEL32.dll", "CreateFile2", g_createfile2 },
    { "WS2_32.dll", "InetNtopW", g_inet_ntopw },
    { "api-ms-win-crt-string-l1-1-0.dll", "wcsnlen", g_wcsnlen },
    { "api-ms-win-crt-convert-l1-1-0.dll", "_strtof_l", g_strtof_l },
    { "api-ms-win-crt-math-l1-1-0.dll", "_fdsign", g_fdsign },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vfprintf_s", g_vfprintf_s },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vswprintf_s", g_vswprintf_s },
    { "USER32.dll", "GetDCEx", g_getdcex },
    { "USER32.dll", "PrintWindow", g_zero },
    { "USER32.dll", "DestroyAcceleratorTable", g_one },
    { "USER32.dll", "InsertMenuItemW", g_zero },
    { "GDI32.dll", "RoundRect", g_one },
    { "OLEAUT32.dll", "#26", g_efail },                    /* SafeArrayPutElement */
    { "SHLWAPI.dll", "#219", g_efail },                    /* QISearch */
    { "CRYPT32.dll", "CertOpenSystemStoreA", g_zero },
    { "CRYPT32.dll", "CertGetIntendedKeyUsage", g_zero },
    { "CRYPT32.dll", "CertGetEnhancedKeyUsage", g_zero },
    { "MFPlat.DLL", "MFCreateMemoryBuffer", g_efail },
    { "MFPlat.DLL", "MFCopyImage", g_efail },
    { "dbghelp.dll", "SymAddrIncludeInlineTrace", g_zero },
    { "dbghelp.dll", "SymQueryInlineTrace", g_zero },
    { "dbghelp.dll", "SymFromInlineContext", g_zero },
    { "dbghelp.dll", "SymGetLineFromInlineContext", g_zero },
    { "KERNEL32.dll", "GetCurrentThreadStackLimits", g_stack_limits },
    { "MSVCP140.dll", "_Query_perf_frequency", g_perf_freq },
    { "MSVCP140.dll", "_Query_perf_counter", g_perf_count },
    { "api-ms-win-crt-convert-l1-1-0.dll", "_strtol_l", g_strtol_l },
    { "api-ms-win-crt-convert-l1-1-0.dll", "_strtod_l", g_strtod_l },
    { "api-ms-win-crt-convert-l1-1-0.dll", "mbstowcs", g_mbstowcs },
    { "api-ms-win-crt-math-l1-1-0.dll", "copysign", g_copysign },
    { "api-ms-win-crt-math-l1-1-0.dll", "_fdopen", g_zero },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_dup", g_dup },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_dup2", g_neg1 },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_creat", g_neg1 },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_open_osfhandle", g_neg1 },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_wfsopen", g_wfsopen },
    { "api-ms-win-crt-utility-l1-1-0.dll", "rand_s", g_rand_s },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "__sys_errlist", g_sys_errlist },
    { "api-ms-win-crt-locale-l1-1-0.dll", "_create_locale", g_create_locale },
    { "api-ms-win-crt-locale-l1-1-0.dll", "_free_locale", g_zero },
    { "api-ms-win-crt-environment-l1-1-0.dll", "__p__wenviron", g_wenviron },
    { "api-ms-win-crt-filesystem-l1-1-0.dll", "_fullpath", g_fullpath },
    { "api-ms-win-crt-multibyte-l1-1-0.dll", "_mbspbrk", g_mbspbrk },
    { "api-ms-win-crt-multibyte-l1-1-0.dll", "_mbsnbcmp", g_mbsnbcmp },
    { "DSOUND.dll", "#1", g_nodriver }, { "DSOUND.dll", "#3", g_nodriver }, { "DSOUND.dll", "#6", g_nodriver },
    { "DSOUND.dll", "#8", g_nodriver }, { "DSOUND.dll", "#11", g_nodriver }, { "DSOUND.dll", "#12", g_nodriver },
    { "OLEAUT32.dll", "#10", g_efail },                    /* VariantCopy */
    { "OLEAUT32.dll", "#411", g_zero },                    /* SafeArrayCreateVector */
    { "opencv_world455.dll", "?SetMallocAndFree@unreal@cv@@YAXP6APEAX_KI@ZP6AXPEAX@Z@Z", g_zero },
    { "opencv_world455.dll", "??0Mat@cv@@QEAA@V?$Size_@H@1@HPEAX_K@Z", g_cv },
    { "opencv_world455.dll", "??0Mat@cv@@QEAA@XZ", g_cv },
    { "opencv_world455.dll", "?noArray@cv@@YAAEBV_InputOutputArray@1@XZ", g_cv },
    { "opencv_world455.dll", "?empty@Mat@cv@@QEBA_NXZ", g_cv },
    { "opencv_world455.dll", "?calibrate@fisheye@cv@@YANAEBV_InputArray@2@0AEBV?$Size_@H@2@AEBV_InputOutputArray@2@2AEBV_OutputArray@2@3HVTermCriteria@2@@Z", g_cv },
    { "opencv_world455.dll", "??1Mat@cv@@QEAA@XZ", g_cv },
    { "opencv_world455.dll", "?calibrateCamera@cv@@YANAEBV_InputArray@1@0V?$Size_@H@1@AEBV_InputOutputArray@1@2AEBV_OutputArray@1@3HVTermCriteria@1@@Z", g_cv },
    { "opencv_world455.dll", "?imread@cv@@YA?AVMat@1@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@H@Z", g_cv },
    { "opencv_world455.dll", "?checkRange@cv@@YA_NAEBV_InputArray@1@_NPEAV?$Point_@H@1@NN@Z", g_cv },
    { "opencv_world455.dll", "??0Mat@cv@@QEAA@AEBV01@@Z", g_cv },
    { "opencv_world455.dll", "?estimateNewCameraMatrixForUndistortRectify@fisheye@cv@@YAXAEBV_InputArray@2@0AEBV?$Size_@H@2@0AEBV_OutputArray@2@N1N@Z", g_cv },
    { "opencv_world455.dll", "?initUndistortRectifyMap@fisheye@cv@@YAXAEBV_InputArray@2@000AEBV?$Size_@H@2@HAEBV_OutputArray@2@2@Z", g_cv },
    { "opencv_world455.dll", "?initUndistortRectifyMap@cv@@YAXAEBV_InputArray@1@000V?$Size_@H@1@HAEBV_OutputArray@1@2@Z", g_cv },
    { "opencv_world455.dll", "?getOptimalNewCameraMatrix@cv@@YA?AVMat@1@AEBV_InputArray@1@0V?$Size_@H@1@N1PEAV?$Rect_@H@1@_N@Z", g_cv },
    { "opencv_world455.dll", "?calibrationMatrixValues@cv@@YAXAEBV_InputArray@1@V?$Size_@H@1@NNAEAN22AEAV?$Point_@N@1@2@Z", g_cv },
    { "opencv_world455.dll", "?cvtColor@cv@@YAXAEBV_InputArray@1@AEBV_OutputArray@1@HH@Z", g_cv },
    { "opencv_world455.dll", "?cornerSubPix@cv@@YAXAEBV_InputArray@1@AEBV_InputOutputArray@1@V?$Size_@H@1@2VTermCriteria@1@@Z", g_cv },
    { "opencv_world455.dll", "?drawChessboardCorners@cv@@YAXAEBV_InputOutputArray@1@V?$Size_@H@1@AEBV_InputArray@1@_N@Z", g_cv },
    { "opencv_world455.dll", "?findChessboardCorners@cv@@YA_NAEBV_InputArray@1@V?$Size_@H@1@AEBV_OutputArray@1@H@Z", g_cv },
    { "opencv_world455.dll", "?Rodrigues@cv@@YAXAEBV_InputArray@1@AEBV_OutputArray@1@1@Z", g_cv },
    { "opencv_world455.dll", "?drawAxis@aruco@cv@@YAXAEBV_InputOutputArray@2@AEBV_InputArray@2@111M@Z", g_cv },
    { "opencv_world455.dll", "?drawDetectedMarkers@aruco@cv@@YAXAEBV_InputOutputArray@2@AEBV_InputArray@2@1V?$Scalar_@N@2@@Z", g_cv },
    { "opencv_world455.dll", "?estimatePoseSingleMarkers@aruco@cv@@YAXAEBV_InputArray@2@M00AEBV_OutputArray@2@11@Z", g_cv },
    { "opencv_world455.dll", "?detectMarkers@aruco@cv@@YAXAEBV_InputArray@2@AEBU?$Ptr@VDictionary@aruco@cv@@@2@AEBV_OutputArray@2@2AEBU?$Ptr@UDetectorParameters@aruco@cv@@@2@200@Z", g_cv },
    { "opencv_world455.dll", "?create@DetectorParameters@aruco@cv@@SA?AU?$Ptr@UDetectorParameters@aruco@cv@@@3@XZ", g_cv },
    { "opencv_world455.dll", "??4Mat@cv@@QEAAAEAV01@$$QEAV01@@Z", g_cv },
    { "opencv_world455.dll", "??0Mat@cv@@QEAA@HHH@Z", g_cv },
    { "opencv_world455.dll", "?eye@Mat@cv@@SA?AVMatExpr@2@HHH@Z", g_cv },
    { "opencv_world455.dll", "?zeros@Mat@cv@@SA?AVMatExpr@2@HHH@Z", g_cv },
    { "opencv_world455.dll", "??0Mat@cv@@QEAA@HHHPEAX_K@Z", g_cv },
    { "opencv_world455.dll", "?getPredefinedDictionary@aruco@cv@@YA?AU?$Ptr@VDictionary@aruco@cv@@@2@W4PREDEFINED_DICTIONARY_NAME@12@@Z", g_cv },
    { 0 }
};
__attribute__((constructor)) static void galvan_compat_init(void) { w64_register_fallback(galvan_exports); }
