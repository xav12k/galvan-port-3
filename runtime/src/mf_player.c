/*
 * mf_player.c - Windows Media Foundation, as far as Unreal's WmfMedia plugin uses it to play a movie file:
 *   source resolver -> media source (one picture and one sound stream) -> topology -> media session, and the
 *   "sample grabber" that hands every decoded piece to the game at its time. Decoding: mf_decode.c.
 * GALVAN plays its transformation and tutorial films this way; without it they are black.
 *
 * Threads: one for all events (the session's events go to the game's IMFAsyncCallback, one at a time, each after the game
 * asked for the next), one per stream that decodes, waits for the clock and calls the game. The game's functions are only
 * called from these threads, never from inside one of its own calls, as on Windows.
 * Objects are not freed when their count reaches 0 (a film makes some thirty small ones); what they hold of the game's is.
 */
#define _GNU_SOURCE
#include "w64.h"
#include "mf_decode.h"
#include "film.h"
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint64_t w64_qpc(void);
const char *w64_current_hostfn(void);
uint64_t w64_now_ns(void);

#define OK_ 0
#define E_NOTIMPL_   0x80004001u
#define E_NOINTERFACE_ 0x80004002u
#define E_FAIL_      0x80004005u
#define E_INVALIDARG_ 0x80070057u
#define MF_E_ATTRIBUTENOTFOUND 0xC00D36E6u
#define MF_E_INVALIDTYPE 0xC00D36BDu
#define MF_E_SHUTDOWN 0xC00D3E85u
#define MF_E_NO_MORE_TYPES 0xC00D36B9u
#define MF_E_UNSUPPORTED_BYTESTREAM_TYPE 0xC00D36C4u
#define MF_E_UNSUPPORTED_SERVICE 0xC00D36BAu
#define MF_E_UNSUPPORTED_RATE 0xC00D36D8u
#define MF_E_THINNING_UNSUPPORTED 0xC00D36D9u
#define MF_E_REVERSE_UNSUPPORTED 0xC00D36DAu
#define MF_E_NO_EVENTS 0xC00D3E80u

typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } guid_t;
#define G(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) static const guid_t n = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }
#define FCC(n, a) G(n, a, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71)
FCC(VideoType, 0x73646976); FCC(AudioType, 0x73647561);          /* 'vids' 'auds' */
FCC(SubH264, 0x34363248); FCC(SubAAC, 0x1610);
G(MT_MAJOR, 0x48EBA18E, 0xF8C9, 0x4687, 0xBF, 0x11, 0x0A, 0x74, 0xC9, 0xF9, 0x6A, 0x8F);
G(MT_SUB, 0xF7E34C9A, 0x42E8, 0x4714, 0xB7, 0x4B, 0xCB, 0x29, 0xD7, 0x2C, 0x35, 0xE5);
G(MT_CHANNELS, 0x37E48BF5, 0x645E, 0x4C5B, 0x89, 0xDE, 0xAD, 0xA9, 0xE2, 0x9B, 0x69, 0x6A);
G(MT_RATE, 0x5FAEEAE7, 0x0290, 0x4C31, 0x9E, 0x8A, 0xC5, 0x34, 0xF6, 0x8D, 0x9D, 0xBA);
G(MT_BITS, 0xF2DEB57F, 0x40FA, 0x4764, 0xAA, 0x33, 0xED, 0x4F, 0x2D, 0x1F, 0xF6, 0x69);
G(MT_FRAME_SIZE, 0x1652C33D, 0xD6B2, 0x4012, 0xB8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xA3, 0x7D);
G(MT_FRAME_RATE, 0xC459A2E8, 0x3D2C, 0x4E44, 0xB1, 0x32, 0xFE, 0xE5, 0x15, 0x6C, 0x7B, 0xB0);
G(MT_ASPECT, 0xC6376A1E, 0x8D0A, 0x4027, 0xBE, 0x45, 0x6D, 0x9A, 0x0A, 0xD3, 0x9B, 0xB6);
G(MT_INTERLACE, 0xE2724BB8, 0xE676, 0x4806, 0xB4, 0xB2, 0xA8, 0xD6, 0xEF, 0xB4, 0x4C, 0xCD);
G(PD_DURATION, 0x6C990D33, 0xBB8E, 0x477A, 0x85, 0x98, 0x0D, 0x5D, 0x96, 0xFC, 0xD8, 0x8A);
G(TN_SD, 0x835C58EE, 0xE075, 0x4BC7, 0xBC, 0xBA, 0x4D, 0xE0, 0x00, 0xDF, 0x9A, 0xE6);
G(EV_TOPO_STATUS, 0x30C5018D, 0x9A53, 0x454B, 0xAD, 0x9E, 0x6D, 0x5F, 0x8F, 0xA7, 0xC4, 0x3B);
G(EV_CAPS, 0x7E5EBCD0, 0x11B8, 0x4ABE, 0xAF, 0xAD, 0x10, 0xF6, 0x59, 0x9A, 0x7F, 0x42);
G(IID_Unknown, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
G(IID_Attributes, 0x2CD2D921, 0xC447, 0x44A7, 0xA1, 0x3C, 0x4A, 0xDA, 0xBF, 0xC2, 0x47, 0xE3);
G(IID_MediaType, 0x44AE0FA8, 0xEA31, 0x4109, 0x8D, 0x2E, 0x4C, 0xAE, 0x49, 0x97, 0xC5, 0x55);
G(IID_PD, 0x03CB2711, 0x24D7, 0x4DB6, 0xA1, 0x7F, 0xF3, 0xA7, 0xA4, 0x79, 0xA5, 0x36);
G(IID_SD, 0x56C03D9C, 0x9DBB, 0x45F5, 0xAB, 0x4B, 0xD8, 0x0F, 0x47, 0xC0, 0x59, 0x38);
G(IID_Handler, 0xE93DCF6C, 0x4B07, 0x4E1E, 0x81, 0x23, 0xAA, 0x16, 0xED, 0x6E, 0xAD, 0xF5);
G(IID_Source, 0x279A808D, 0xAEC7, 0x40C8, 0x9C, 0x6B, 0xA6, 0xB4, 0x92, 0xC7, 0x8A, 0x66);
G(IID_EventGen, 0x2CD0BD52, 0xBCD5, 0x4B89, 0xB6, 0x2C, 0xEA, 0xDC, 0x0C, 0x03, 0x1E, 0x7D);
G(IID_Resolver, 0xFBE5A32D, 0xA497, 0x4B61, 0xBB, 0x85, 0x97, 0xB1, 0xA8, 0x48, 0xA6, 0xE3);
G(IID_Activate, 0x7FEE9E9A, 0x4A89, 0x47A6, 0x89, 0x9C, 0xB6, 0xA5, 0x3A, 0x70, 0xFB, 0x67);
G(IID_Topology, 0x83CF873A, 0xF6DA, 0x4BC8, 0x82, 0x3F, 0xBA, 0xCF, 0xD5, 0x5D, 0xC4, 0x33);
G(IID_Node, 0x83CF873A, 0xF6DA, 0x4BC8, 0x82, 0x3F, 0xBA, 0xCF, 0xD5, 0x5D, 0xC4, 0x30);
G(IID_Session, 0x90377834, 0x21D0, 0x4DEE, 0x82, 0x14, 0xBA, 0x2E, 0x3E, 0x6C, 0x11, 0x27);
G(IID_Event, 0xDF598932, 0xF10C, 0x4E39, 0xBB, 0xA2, 0xC3, 0x08, 0xF1, 0x01, 0xDA, 0xA3);
G(IID_AsyncResult, 0xAC6B7889, 0x0740, 0x4D51, 0x86, 0x19, 0x90, 0x59, 0x94, 0xA5, 0x5C, 0xC6);
G(IID_Clock, 0x2EB1E945, 0x18B8, 0x4139, 0x9B, 0x1A, 0xD5, 0xD5, 0x84, 0x81, 0x85, 0x30);
G(IID_PresClock, 0x868CE85C, 0x8EA9, 0x4F55, 0xAB, 0x82, 0xB0, 0x09, 0xA9, 0x10, 0xA8, 0x05);
G(IID_RateControl, 0x88DDCD21, 0x03C3, 0x4275, 0x91, 0xED, 0x55, 0xEE, 0x39, 0x29, 0x32, 0x8F);
G(IID_RateSupport, 0x0A9CCDBC, 0xD797, 0x4563, 0x96, 0x67, 0x94, 0xEC, 0x5D, 0x79, 0x29, 0x2D);

enum { K_ATTR, K_TYPE, K_PD, K_SD, K_HANDLER, K_SOURCE, K_RESOLVER, K_ACTIVATE, K_TOPO, K_NODE, K_SESSION, K_EVENT, K_RESULT,
       K_CLOCK, K_RATECTL, K_RATESUP, K_N };
static const guid_t *const g_iid[K_N] = { &IID_Attributes, &IID_MediaType, &IID_PD, &IID_SD, &IID_Handler, &IID_Source, &IID_Resolver,
    &IID_Activate, &IID_Topology, &IID_Node, &IID_Session, &IID_Event, &IID_AsyncResult, &IID_PresClock, &IID_RateControl, &IID_RateSupport };
static int has_attr(int k) { return k <= K_SD || k == K_ACTIVATE || k == K_TOPO || k == K_NODE || k == K_EVENT; }

/* PROPVARIANT types */
enum { VT_EMPTY_ = 0, VT_R4_ = 4, VT_R8_ = 5, VT_UNKNOWN_ = 13, VT_UI4_ = 19, VT_I8_ = 20, VT_UI8_ = 21, VT_LPWSTR_ = 31, VT_CLSID_ = 72, VT_BLOB_ = 0x1011 };
typedef struct { guid_t key; int vt; uint32_t n; uint64_t v; } attr_t;      /* v: the value, or a copy (guid, text, bytes), or an object */

typedef struct session session_t;
typedef struct mfo {
    uint64_t vt;                        /* the only thing the game reads itself */
    int32_t refs; int kind;
    attr_t *at; int na, ca;
    struct mfo *type;                   /* handler, stream: the media type; activate: what the game wants to get */
    struct mfo *sd[2]; int nsd, sel[2]; /* presentation */
    struct mfo *handler;                /* stream */
    int id, video;                      /* stream; node: its type */
    char *path; mfd_info_t info;        /* source */
    uint64_t cb;                        /* activate: the game's IMFSampleGrabberSinkCallback */
    struct mfo *node[16]; int nnode;    /* topology */
    uint64_t obj; struct mfo *to;       /* node */
    session_t *s;                       /* session, clock, rate objects */
    uint32_t type_, status; int pvt; uint64_t pv;       /* event: type, status, value */
    uint64_t r_state, r_obj, r_cb; struct mfo *r_ev;    /* async result */
} mfo;

typedef struct qev { struct qev *next; mfo *ev; } qev_t;
enum { C_START, C_STOP, C_PAUSE, C_RESTART, C_RATE, C_SHUTDOWN };
typedef struct qclk { struct qclk *next; int what, gen; int64_t offset; float rate; } qclk_t;
typedef struct { session_t *s; uint64_t cb; int video, eos, eos_gen; volatile int quit; char path[1200]; mfd_info_t info; } stream_t;
struct session {
    mfo *me, *clock, *rc, *rs;
    session_t *next;
    enum { S_STOPPED, S_RUNNING, S_PAUSED, S_CLOSED } state;
    int gen, clock_told, preroll, shut;
    int64_t base_us, start_us, t0_ns, end_us;
    double rate;
    film_clock_t film;
    stream_t *st[4]; int nst;
    uint64_t cb, cb_state;              /* the waiting BeginGetEvent */
    qev_t *ev, **evt; qclk_t *clk, **clkt;
    mfo *topo;
};
typedef struct work { struct work *next; mfo *result; } work_t;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv;
static session_t *g_sessions;
static work_t *g_work, **g_workt = &g_work;
static uint64_t g_vt[K_N];
static void init(void);

/* ---- the game's objects ---- */
static mfo *mine(uint64_t p)
{
    if (p < 0x10000) return NULL;
    uint64_t v = rd64(p);
    for (int i = 0; i < K_N; i++) if (g_vt[i] && v == g_vt[i]) return (mfo *)(uintptr_t)p;
    return NULL;
}
static uint64_t gcall(CPU *c, uint64_t obj, int slot, int n, ...)
{
    uint64_t a[8] = { obj };
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) a[1 + i] = va_arg(ap, uint64_t);
    va_end(ap);
    return w64_callv(c, rd64(rd64(obj) + 8 * (uint64_t)slot), n + 1, a, 0);
}
static void obj_free(CPU *c, mfo *o);
static void ref(CPU *c, uint64_t p)
{
    if (!p) return;
    mfo *o = mine(p);
    if (o) __atomic_add_fetch(&o->refs, 1, __ATOMIC_RELAXED); else gcall(c, p, 1, 0);
}
static void unref(CPU *c, uint64_t p)
{
    if (!p) return;
    mfo *o = mine(p);
    if (!o) { gcall(c, p, 2, 0); return; }
    if (__atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL) == 0) obj_free(c, o);
}
#define P(o) ((uint64_t)(uintptr_t)(o))

static mfo *mk(int kind)
{
    init();
    mfo *o = calloc(1, sizeof *o);
    o->vt = g_vt[kind]; o->refs = 1; o->kind = kind;
    return o;
}
/* A guest reference went to 0: give back what the game gave us. */
static void obj_free(CPU *c, mfo *o)
{
    if (o->kind == K_ACTIVATE && o->cb) { uint64_t p = o->cb; o->cb = 0; unref(c, p); }
    for (int i = 0; i < o->na; i++) if (o->at[i].vt == VT_UNKNOWN_) { uint64_t p = o->at[i].v; o->at[i].vt = VT_EMPTY_; o->at[i].v = 0; unref(c, p); }
    if (o->kind == K_NODE && o->obj) { uint64_t p = o->obj; o->obj = 0; unref(c, p); }
    if (o->kind == K_TOPO) { int n = o->nnode; o->nnode = 0; for (int i = 0; i < n; i++) unref(c, P(o->node[i])); }
    if (o->kind == K_RESULT) {
        uint64_t a = o->r_state, b = o->r_obj, d = o->r_cb;
        o->r_state = o->r_obj = o->r_cb = 0;
        unref(c, a); unref(c, b); unref(c, d);
        if (o->r_ev) { mfo *e = o->r_ev; o->r_ev = NULL; unref(c, P(e)); }
    }
    if (o->kind == K_EVENT && o->pvt == VT_UNKNOWN_) { uint64_t p = o->pv; o->pvt = VT_EMPTY_; o->pv = 0; unref(c, p); }
}

static void QI_(CPU *c)
{
    mfo *o = AP(0);
    const guid_t *g = AP(1);
    int ok = !memcmp(g, &IID_Unknown, 16) || !memcmp(g, g_iid[o->kind], 16)
        || (has_attr(o->kind) && !memcmp(g, &IID_Attributes, 16))
        || ((o->kind == K_SOURCE || o->kind == K_SESSION) && !memcmp(g, &IID_EventGen, 16))
        || (o->kind == K_CLOCK && !memcmp(g, &IID_Clock, 16));
    if (!A(2)) RET(E_INVALIDARG_);
    if (!ok) {
        w64_log("[mf] object %d has no interface %08X-%04X-%04X", o->kind, g->a, g->b, g->c);
        wr64(A(2), 0); RET(E_NOINTERFACE_);
    }
    __atomic_add_fetch(&o->refs, 1, __ATOMIC_RELAXED);
    wr64(A(2), P(o));
    RET(OK_);
}
static void AddRef_(CPU *c) { mfo *o = AP(0); RET((uint32_t)__atomic_add_fetch(&o->refs, 1, __ATOMIC_RELAXED)); }
static void Release_(CPU *c)
{
    mfo *o = AP(0);
    int r = __atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
    if (r == 0) obj_free(c, o);
    RET((uint32_t)(r < 0 ? 0 : r));
}
static void nope(CPU *c)
{
    static const char *seen[64]; static int n;
    const char *nm = w64_current_hostfn();
    int dup = 0;
    for (int i = 0; i < n; i++) if (seen[i] == nm) dup = 1;
    if (!dup && n < 64) { seen[n++] = nm; w64_log("[mf] %s: not here", nm); }
    RET(E_NOTIMPL_);
}
static void give(CPU *c, uint64_t out, mfo *o) { (void)c; __atomic_add_fetch(&o->refs, 1, __ATOMIC_RELAXED); wr64(out, P(o)); }

/* ---- IMFAttributes ---- */
static attr_t *find(mfo *o, const guid_t *k) { for (int i = 0; i < o->na; i++) if (!memcmp(&o->at[i].key, k, 16)) return &o->at[i]; return NULL; }
static attr_t *slot(mfo *o, const guid_t *k)
{
    attr_t *a = find(o, k);
    if (a) return a;
    if (o->na == o->ca) { o->ca = o->ca ? o->ca * 2 : 8; o->at = realloc(o->at, (size_t)o->ca * sizeof *o->at); }
    a = &o->at[o->na++];
    memset(a, 0, sizeof *a);
    a->key = *k;
    return a;
}
static void put(CPU *c, mfo *o, const guid_t *k, int vt, uint64_t v, const void *copy, uint32_t n)
{
    if (vt == VT_UNKNOWN_) ref(c, v);
    void *d = NULL;
    if (copy) { d = calloc(1, (size_t)n + 2); memcpy(d, copy, n); }
    pthread_mutex_lock(&mu);
    attr_t *a = slot(o, k);
    int ovt = a->vt; uint64_t ov = a->v;
    a->vt = vt; a->v = copy ? P(d) : v; a->n = n;
    pthread_mutex_unlock(&mu);
    if (ovt == VT_UNKNOWN_) unref(c, ov);
    else if (ovt == VT_CLSID_ || ovt == VT_LPWSTR_ || ovt == VT_BLOB_) free((void *)(uintptr_t)ov);
}
static void put32(mfo *o, const guid_t *k, uint32_t v) { put(NULL, o, k, VT_UI4_, v, NULL, 0); }
static void put64(mfo *o, const guid_t *k, uint64_t v) { put(NULL, o, k, VT_UI8_, v, NULL, 0); }
static void putg(mfo *o, const guid_t *k, const guid_t *v) { put(NULL, o, k, VT_CLSID_, 0, v, 16); }
static int get(mfo *o, const guid_t *k, attr_t *out)
{
    pthread_mutex_lock(&mu);
    attr_t *a = find(o, k);
    if (a) *out = *a;
    pthread_mutex_unlock(&mu);
    return a != NULL && out->vt != VT_EMPTY_;
}
static uint32_t to_prop(CPU *c, const attr_t *a, uint64_t pv)
{
    if (!pv) return OK_;
    memset((void *)(uintptr_t)pv, 0, 24);
    *(uint16_t *)(uintptr_t)pv = (uint16_t)a->vt;
    if (a->vt == VT_CLSID_ || a->vt == VT_LPWSTR_) { void *d = malloc(a->n + 2); memcpy(d, (void *)(uintptr_t)a->v, a->n); memset((char *)d + a->n, 0, 2); wr64(pv + 8, P(d)); }
    else if (a->vt == VT_BLOB_) { void *d = malloc(a->n + 1); memcpy(d, (void *)(uintptr_t)a->v, a->n); wr32(pv + 8, a->n); wr64(pv + 16, P(d)); }
    else { if (a->vt == VT_UNKNOWN_) ref(c, a->v); wr64(pv + 8, a->v); }
    return OK_;
}
static void a_GetItem(CPU *c) { attr_t a; if (!get(AP(0), AP(1), &a)) RET(MF_E_ATTRIBUTENOTFOUND); RET(to_prop(c, &a, A(2))); }
static void a_GetItemType(CPU *c) { attr_t a; if (!get(AP(0), AP(1), &a)) RET(MF_E_ATTRIBUTENOTFOUND); wr32(A(2), (uint32_t)a.vt); RET(OK_); }
#define GETT(t) attr_t a; if (!get(AP(0), AP(1), &a)) RET(MF_E_ATTRIBUTENOTFOUND); if (a.vt != (t)) RET(MF_E_INVALIDTYPE)
static void a_GetUINT32(CPU *c) { GETT(VT_UI4_); wr32(A(2), (uint32_t)a.v); RET(OK_); }
static void a_GetUINT64(CPU *c) { GETT(VT_UI8_); wr64(A(2), a.v); RET(OK_); }
static void a_GetDouble(CPU *c) { GETT(VT_R8_); wr64(A(2), a.v); RET(OK_); }
static void a_GetGUID(CPU *c) { GETT(VT_CLSID_); memcpy(AP(2), (void *)(uintptr_t)a.v, 16); RET(OK_); }
static void a_GetStringLength(CPU *c) { GETT(VT_LPWSTR_); wr32(A(2), a.n / 2); RET(OK_); }
static void a_GetString(CPU *c)
{
    GETT(VT_LPWSTR_);
    if (AU(3) < a.n / 2 + 1) RET(0x8007007Au);
    memcpy(AP(2), (void *)(uintptr_t)a.v, a.n); memset((char *)AP(2) + a.n, 0, 2);
    if (A(4)) wr32(A(4), a.n / 2);
    RET(OK_);
}
static void a_GetAllocatedString(CPU *c)
{
    GETT(VT_LPWSTR_);
    char *d = calloc(1, a.n + 2);                                    /* CoTaskMemFree = free */
    memcpy(d, (void *)(uintptr_t)a.v, a.n);
    wr64(A(2), P(d)); if (A(3)) wr32(A(3), a.n / 2);
    RET(OK_);
}
static void a_GetBlobSize(CPU *c) { GETT(VT_BLOB_); wr32(A(2), a.n); RET(OK_); }
static void a_GetBlob(CPU *c) { GETT(VT_BLOB_); if (AU(3) < a.n) RET(0x8007007Au); memcpy(AP(2), (void *)(uintptr_t)a.v, a.n); if (A(4)) wr32(A(4), a.n); RET(OK_); }
static void a_GetAllocatedBlob(CPU *c) { GETT(VT_BLOB_); void *d = malloc(a.n + 1); memcpy(d, (void *)(uintptr_t)a.v, a.n); wr64(A(2), P(d)); wr32(A(3), a.n); RET(OK_); }
static void a_GetUnknown(CPU *c) { GETT(VT_UNKNOWN_); uint64_t out = A(3), iid = A(2); RET(gcall(c, a.v, 0, 2, iid, out)); }
static void a_SetItem(CPU *c)
{
    uint64_t pv = A(2); int vt = pv ? *(uint16_t *)(uintptr_t)pv : 0;
    uint64_t v = pv ? rd64(pv + 8) : 0;
    if (vt == VT_CLSID_) put(c, AP(0), AP(1), vt, 0, (void *)(uintptr_t)v, 16);
    else if (vt == VT_LPWSTR_) { const uint16_t *s = (const uint16_t *)(uintptr_t)v; uint32_t n = 0; while (s && s[n]) n++; put(c, AP(0), AP(1), vt, 0, s, n * 2); }
    else if (vt == VT_BLOB_) put(c, AP(0), AP(1), vt, 0, (void *)(uintptr_t)rd64(pv + 16), (uint32_t)v);
    else if (vt == VT_UI4_) put(c, AP(0), AP(1), vt, (uint32_t)v, NULL, 0);
    else put(c, AP(0), AP(1), vt, v, NULL, 0);
    RET(OK_);
}
static void a_DeleteItem(CPU *c) { put(c, AP(0), AP(1), VT_EMPTY_, 0, NULL, 0); RET(OK_); }
static void a_SetUINT32(CPU *c) { put(c, AP(0), AP(1), VT_UI4_, AU(2), NULL, 0); RET(OK_); }
static void a_SetUINT64(CPU *c) { put(c, AP(0), AP(1), VT_UI8_, A(2), NULL, 0); RET(OK_); }
static void a_SetDouble(CPU *c) { double d = AD(2); uint64_t v; memcpy(&v, &d, 8); put(c, AP(0), AP(1), VT_R8_, v, NULL, 0); RET(OK_); }
static void a_SetGUID(CPU *c) { put(c, AP(0), AP(1), VT_CLSID_, 0, AP(2), 16); RET(OK_); }
static void a_SetString(CPU *c) { const uint16_t *s = AW(2); uint32_t n = 0; while (s && s[n]) n++; put(c, AP(0), AP(1), VT_LPWSTR_, 0, s ? (const void *)s : "\0", n * 2); RET(OK_); }
static void a_SetBlob(CPU *c) { put(c, AP(0), AP(1), VT_BLOB_, 0, AP(2), AU(3)); RET(OK_); }
static void a_SetUnknown(CPU *c) { put(c, AP(0), AP(1), VT_UNKNOWN_, A(2), NULL, 0); RET(OK_); }
static void ok_(CPU *c) { RET(OK_); }
static void a_GetCount(CPU *c) { mfo *o = AP(0); int n = 0; for (int i = 0; i < o->na; i++) n += o->at[i].vt != VT_EMPTY_; wr32(A(1), (uint32_t)n); RET(OK_); }
static void a_GetItemByIndex(CPU *c)
{
    mfo *o = AP(0); uint32_t k = AU(1);
    for (int i = 0; i < o->na; i++) {
        if (o->at[i].vt == VT_EMPTY_) continue;
        if (k-- == 0) { attr_t a = o->at[i]; if (A(2)) memcpy(AP(2), &a.key, 16); RET(to_prop(c, &a, A(3))); }
    }
    RET(E_INVALIDARG_);
}
static void copy_all(CPU *c, mfo *from, mfo *to)
{
    for (int i = 0; i < from->na; i++) {
        attr_t a = from->at[i];
        int cp = a.vt == VT_CLSID_ || a.vt == VT_LPWSTR_ || a.vt == VT_BLOB_;
        if (a.vt != VT_EMPTY_) put(c, to, &a.key, a.vt, a.v, cp ? (void *)(uintptr_t)a.v : NULL, a.n);
    }
}
static void a_CopyAllItems(CPU *c) { mfo *d = mine(A(1)); if (!d) RET(E_NOTIMPL_); copy_all(c, AP(0), d); RET(OK_); }

/* ---- IMFMediaType ---- */
static void t_GetMajorType(CPU *c) { attr_t a; if (!get(AP(0), &MT_MAJOR, &a) || a.vt != VT_CLSID_) RET(MF_E_ATTRIBUTENOTFOUND); memcpy(AP(1), (void *)(uintptr_t)a.v, 16); RET(OK_); }
static void t_IsCompressed(CPU *c) { attr_t a; wr32(A(1), get(AP(0), &MT_SUB, &a) && (!memcmp((void *)(uintptr_t)a.v, &SubH264, 16) || !memcmp((void *)(uintptr_t)a.v, &SubAAC, 16))); RET(OK_); }
static void t_IsEqual(CPU *c) { if (A(2)) wr32(A(2), A(0) == A(1) ? 0xF : 0); RET(A(0) == A(1) ? OK_ : 1); }

/* ---- presentation / stream descriptor, type handler ---- */
static void p_Count(CPU *c) { mfo *o = AP(0); wr32(A(1), (uint32_t)o->nsd); RET(OK_); }
static void p_ByIndex(CPU *c) { mfo *o = AP(0); uint32_t i = AU(1); if (i >= (uint32_t)o->nsd) RET(E_INVALIDARG_); wr32(A(2), (uint32_t)o->sel[i]); give(c, A(3), o->sd[i]); RET(OK_); }
static void p_Select(CPU *c) { mfo *o = AP(0); uint32_t i = AU(1); if (i >= (uint32_t)o->nsd) RET(E_INVALIDARG_); o->sel[i] = 1; RET(OK_); }
static void p_Deselect(CPU *c) { mfo *o = AP(0); uint32_t i = AU(1); if (i >= (uint32_t)o->nsd) RET(E_INVALIDARG_); o->sel[i] = 0; RET(OK_); }
static void p_Clone(CPU *c)
{
    mfo *o = AP(0), *n = mk(K_PD);
    copy_all(c, o, n);
    n->nsd = o->nsd; for (int i = 0; i < 2; i++) { n->sd[i] = o->sd[i]; n->sel[i] = o->sel[i]; }
    wr64(A(1), P(n)); RET(OK_);
}
static void s_Id(CPU *c) { mfo *o = AP(0); wr32(A(1), (uint32_t)o->id); RET(OK_); }
static void s_Handler(CPU *c) { mfo *o = AP(0); give(c, A(1), o->handler); RET(OK_); }
static void h_IsSupported(CPU *c) { if (A(2)) wr64(A(2), 0); RET(OK_); }
static void h_Count(CPU *c) { wr32(A(1), 1); RET(OK_); }
static void h_ByIndex(CPU *c) { mfo *o = AP(0); if (AU(1)) RET(MF_E_NO_MORE_TYPES); give(c, A(2), o->type); RET(OK_); }
static void h_Get(CPU *c) { mfo *o = AP(0); give(c, A(1), o->type); RET(OK_); }
static void h_Major(CPU *c) { mfo *o = AP(0); memcpy(AP(1), o->video ? &VideoType : &AudioType, 16); RET(OK_); }

/* ---- media source ---- */
static mfo *stream_desc(const mfd_info_t *in, int video, int id)
{
    mfo *t = mk(K_TYPE), *h = mk(K_HANDLER), *d = mk(K_SD);
    putg(t, &MT_MAJOR, video ? &VideoType : &AudioType);
    if (video) {
        /* (whatever the file has: for H.264 the plugin asks for YUY2, which is what mf_decode.c makes) */
        putg(t, &MT_SUB, &SubH264);
        put64(t, &MT_FRAME_SIZE, (uint64_t)(uint32_t)in->width << 32 | (uint32_t)in->height);
        put64(t, &MT_FRAME_RATE, (uint64_t)(uint32_t)(in->fps * 1000 + 0.5) << 32 | 1000u);
        put64(t, &MT_ASPECT, 1ull << 32 | 1);
        put32(t, &MT_INTERLACE, 2);
    } else {
        putg(t, &MT_SUB, &SubAAC);
        put32(t, &MT_CHANNELS, (uint32_t)in->channels);
        put32(t, &MT_RATE, (uint32_t)in->rate);
        put32(t, &MT_BITS, 16);
    }
    h->type = t; h->video = video;
    d->handler = h; d->id = id; d->video = video;
    return d;
}
static void m_Characteristics(CPU *c) { wr32(A(1), 6); RET(OK_); }     /* can seek, can pause */
static void m_CreatePD(CPU *c)
{
    mfo *o = AP(0), *p = mk(K_PD);
    if (o->info.has_video) { p->sel[p->nsd] = 1; p->sd[p->nsd] = stream_desc(&o->info, 1, p->nsd + 1); p->nsd++; }
    if (o->info.has_audio) { p->sel[p->nsd] = 1; p->sd[p->nsd] = stream_desc(&o->info, 0, p->nsd + 1); p->nsd++; }
    for (int i = 0; i < p->nsd; i++) { p->sd[i]->path = o->path; p->sd[i]->info = o->info; }
    put64(p, &PD_DURATION, (uint64_t)o->info.duration_us * 10);
    wr64(A(1), P(p));
    RET(OK_);
}

/* ---- source resolver ---- */
static uint32_t make_source(CPU *c, uint64_t url16, uint64_t bs, uint64_t otype, uint64_t out)
{
    (void)otype;
    char *u = url16 ? w16_to_utf8((const uint16_t *)(uintptr_t)url16, -1) : strdup("");
    const char *w = !strncasecmp(u, "file://", 7) ? u + 7 : u;
    while (*w == '/' && w[1] && w[2] == ':') w++;
    char host[1200], full[1200];
    if (!strncmp(w, "../", 3)) {                                     /* from Galvan/Binaries/Win64: the intro films */
        while (!strncmp(w, "../", 3)) w += 3;
        snprintf(full, sizeof full, "C:/Game/%s", w);
        w = full;
    }
    w64_host_path(w, host, sizeof host);
    mfd_info_t in;
    w64_log("[mf] open %s", w);
    void hitch_add(int kind, uint64_t t0);                           /* hitch.c */
    uint64_t t0 = w64_now_ns();
    int bad = access(host, R_OK) != 0 || mfd_probe(host, &in) != 0;
    hitch_add(4, t0);
    if (bad && bs) {
        /* not a file of its own (inside the game's archive): copy the game's stream */
        static int nr;
        uint64_t len = 0, got = 0;
        snprintf(host, sizeof host, "%s/C/Temp/film%d.mp4", w64_userdir, __atomic_add_fetch(&nr, 1, __ATOMIC_RELAXED) & 7);
        FILE *f = fopen(host, "wb");
        if (f && (uint32_t)gcall(c, bs, 4, 1, P(&len)) == 0) {
            uint8_t *buf = malloc(1 << 20);
            gcall(c, bs, 7, 1, (uint64_t)0);
            while (got < len) {
                uint32_t n = 0;
                if ((int32_t)gcall(c, bs, 9, 3, P(buf), (uint64_t)(1 << 20), P(&n)) < 0 || !n) break;
                fwrite(buf, 1, n, f); got += n;
            }
            free(buf);
        }
        if (f) fclose(f);
        w64_log("[mf]   copied %llu of %llu bytes", (unsigned long long)got, (unsigned long long)len);
        bad = !got || mfd_probe(host, &in) != 0;
    }
    if (bad) { w64_log("[mf]   cannot be played (%s)", host); free(u); return MF_E_UNSUPPORTED_BYTESTREAM_TYPE; }
    mfo *o = mk(K_SOURCE);
    o->path = strdup(host); o->info = in;
    if (otype) wr32(otype, 1);                                       /* MF_OBJECT_MEDIASOURCE */
    wr64(out, P(o));
    free(u);
    return OK_;
}
static void r_FromURL(CPU *c) { RET(make_source(c, A(1), 0, A(4), A(5))); }              /* (this, url, flags, props, *type, **obj) */
static void r_FromStream(CPU *c) { RET(make_source(c, A(2), A(1), A(5), A(6))); }        /* (this, stream, url, flags, props, *type, **obj) */

/* ---- topology ---- */
static void o_AddNode(CPU *c) { mfo *o = AP(0), *n = mine(A(1)); if (!n || o->nnode >= 16) RET(E_FAIL_); ref(c, P(n)); o->node[o->nnode++] = n; RET(OK_); }
static void o_NodeCount(CPU *c) { mfo *o = AP(0); *(uint16_t *)AP(1) = (uint16_t)o->nnode; RET(OK_); }
static void o_GetNode(CPU *c) { mfo *o = AP(0); uint32_t i = AU(1) & 0xFFFF; if (i >= (uint32_t)o->nnode) RET(E_INVALIDARG_); give(c, A(2), o->node[i]); RET(OK_); }
static void o_Clear(CPU *c) { mfo *o = AP(0); int n = o->nnode; o->nnode = 0; for (int i = 0; i < n; i++) unref(c, P(o->node[i])); RET(OK_); }
static void o_Id(CPU *c) { wr64(A(1), P(AP(0))); RET(OK_); }
static void n_SetObject(CPU *c) { mfo *o = AP(0); uint64_t p = A(1), old = o->obj; ref(c, p); o->obj = p; unref(c, old); RET(OK_); }
static void n_GetObject(CPU *c) { mfo *o = AP(0); if (!o->obj) RET(E_FAIL_); ref(c, o->obj); wr64(A(1), o->obj); RET(OK_); }
static void n_GetType(CPU *c) { mfo *o = AP(0); wr32(A(1), (uint32_t)o->id); RET(OK_); }
static void n_Connect(CPU *c) { mfo *o = AP(0); o->to = mine(A(2)); RET(o->to ? OK_ : E_FAIL_); }
static void n_One(CPU *c) { wr32(A(1), 1); RET(OK_); }

/* ---- events ---- */
static mfo *event(uint32_t type, uint32_t status, int vt, uint64_t v)
{
    mfo *e = mk(K_EVENT);
    e->type_ = type; e->status = status; e->pvt = vt; e->pv = v;
    return e;
}
static void post(session_t *s, mfo *e)        /* mu held */
{
    if (s->shut) return;
    qev_t *q = calloc(1, sizeof *q);
    q->ev = e; *s->evt = q; s->evt = &q->next;
    pthread_cond_broadcast(&cv);
}
static void tell_clock(session_t *s, int what, int64_t offset, float rate)    /* mu held */
{
    qclk_t *q = calloc(1, sizeof *q);
    q->what = what; q->offset = offset; q->rate = rate; q->gen = s->gen;
    *s->clkt = q; s->clkt = &q->next;
    pthread_cond_broadcast(&cv);
}
static void e_Type(CPU *c) { mfo *o = AP(0); wr32(A(1), o->type_); RET(OK_); }
static void e_Ext(CPU *c) { memset(AP(1), 0, 16); RET(OK_); }
static void e_Status(CPU *c) { mfo *o = AP(0); wr32(A(1), o->status); RET(OK_); }
static void e_Value(CPU *c)
{
    mfo *o = AP(0); uint64_t pv = A(1);
    memset((void *)(uintptr_t)pv, 0, 24);
    *(uint16_t *)(uintptr_t)pv = (uint16_t)o->pvt;
    if (o->pvt == VT_UNKNOWN_) ref(c, o->pv);
    wr64(pv + 8, o->pv);
    RET(OK_);
}
/* PropVariantClear gives back an object (win_extra.c's only cleared the memory). Only ours: other callers count on that. */
static void PropVariantClear_(CPU *c)
{
    uint64_t pv = A(0);
    if (!pv) RET(OK_);
    uint64_t v = *(uint16_t *)(uintptr_t)pv == VT_UNKNOWN_ ? rd64(pv + 8) : 0;
    memset((void *)(uintptr_t)pv, 0, 24);
    if (v && mine(v)) unref(c, v);
    RET(OK_);
}
static void x_State(CPU *c) { mfo *o = AP(0); if (!o->r_state) { wr64(A(1), 0); RET(0x80004003u); } ref(c, o->r_state); wr64(A(1), o->r_state); RET(OK_); }
static void x_Status(CPU *c) { mfo *o = AP(0); RET(o->status); }
static void x_SetStatus(CPU *c) { mfo *o = AP(0); o->status = AU(1); RET(OK_); }
static void x_Object(CPU *c) { mfo *o = AP(0); if (!o->r_obj) { wr64(A(1), 0); RET(0x80004003u); } ref(c, o->r_obj); wr64(A(1), o->r_obj); RET(OK_); }
static void x_StateRaw(CPU *c) { mfo *o = AP(0); RET(o->r_state); }

static void call_f(CPU *c, uint64_t obj, int slot, uint64_t a1, float f)     /* OnClockSetRate(this, time, float) */
{
    uint64_t a[3] = { obj, a1, 0 };
    memcpy(&a[2], &f, 4);
    w64_callv(c, rd64(rd64(obj) + 8 * (uint64_t)slot), 3, a, 4);
}
static void *event_thread(void *u)
{
    (void)u;
    pthread_setname_np(pthread_self(), "mf-events");
    CPU *c = w64_cpu();
    pthread_mutex_lock(&mu);
    for (;;) {
        int did = 0;
        for (session_t *s = g_sessions; s && !did; s = s->next) {
            if (s->clk) {
                qclk_t *q = s->clk;
                if (!(s->clk = q->next)) s->clkt = &s->clk;
                stream_t *st[4]; int n = s->nst;
                for (int i = 0; i < n; i++) st[i] = s->st[i];
                pthread_mutex_unlock(&mu);
                for (int i = 0; i < n; i++) {
                    uint64_t cb = st[i]->cb, now = w64_qpc();
                    if (!cb) continue;
                    if (q->what == C_START) gcall(c, cb, 3, 2, now, (uint64_t)q->offset);
                    else if (q->what == C_STOP) gcall(c, cb, 4, 1, now);
                    else if (q->what == C_PAUSE) gcall(c, cb, 5, 1, now);
                    else if (q->what == C_RESTART) gcall(c, cb, 6, 1, now);
                    else if (q->what == C_RATE) call_f(c, cb, 7, now, q->rate);
                    else if (q->what == C_SHUTDOWN) gcall(c, cb, 10, 0);
                }
                pthread_mutex_lock(&mu);
                if (q->what == C_START || q->what == C_RESTART) { s->clock_told = q->gen; pthread_cond_broadcast(&cv); }
                free(q);
                did = 1;
            } else if (s->ev && s->cb) {
                qev_t *q = s->ev;
                if (!(s->ev = q->next)) s->evt = &s->ev;
                uint64_t cb = s->cb;
                mfo *r = mk(K_RESULT);
                r->r_state = s->cb_state; r->r_cb = cb; r->r_ev = q->ev;
                s->cb = s->cb_state = 0;
                pthread_mutex_unlock(&mu);
                gcall(c, cb, 4, 1, P(r));                            /* IMFAsyncCallback::Invoke */
                unref(c, P(r));
                free(q);
                pthread_mutex_lock(&mu);
                did = 1;
            }
        }
        if (!did && g_work) {
            work_t *w = g_work;
            if (!(g_work = w->next)) g_workt = &g_work;
            pthread_mutex_unlock(&mu);
            if (w->result->r_cb) gcall(c, w->result->r_cb, 4, 1, P(w->result));
            unref(c, P(w->result));
            free(w);
            pthread_mutex_lock(&mu);
            did = 1;
        }
        if (!did) pthread_cond_wait(&cv, &mu);
    }
    return NULL;
}

/* ---- the clock ---- */
static int64_t clock_us(session_t *s)         /* mu held */
{
    if (s->state != S_RUNNING || s->preroll) return s->base_us;
    int64_t t = s->base_us + (int64_t)((double)((int64_t)w64_now_ns() - s->t0_ns) / 1000.0 * s->rate);
    return s->end_us && t > s->end_us ? s->end_us : t;
}
static void wait_us(int64_t us)               /* mu held */
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (us < 500) us = 500;
    ts.tv_sec += us / 1000000; ts.tv_nsec += (us % 1000000) * 1000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    pthread_cond_timedwait(&cv, &mu, &ts);
}

/* ---- a stream: decode, wait for the time, give it to the game ---- */
static void *stream_thread(void *u)
{
    stream_t *st = u;
    session_t *s = st->s;
    pthread_setname_np(pthread_self(), st->video ? "mf-picture" : "mf-sound");
    CPU *c = w64_cpu();
    mfd_t *d = mfd_open(st->path, st->video, &st->quit);
    if (!d) w64_log("[mf] no decoder for the %s", st->video ? "picture" : "sound");
    int gen = 0, fresh = 1, skipped = 0, given = 0, dropped = 0;
    int64_t last = -1, step = st->video ? (int64_t)(1e6 / (st->info.fps > 1 ? st->info.fps : 30)) : 0;
    int64_t lead = st->video ? 45000 : 120000;
    pthread_mutex_lock(&mu);
    while (!st->quit) {
        if (s->state != S_RUNNING || (st->eos && st->eos_gen == s->gen)) { pthread_cond_wait(&cv, &mu); continue; }
        if (gen != s->gen) {
            gen = s->gen; st->eos = 0; last = -1; skipped = 0;
            int64_t at = s->start_us;
            int seek = !fresh || at > 0;
            pthread_mutex_unlock(&mu);
            if (d && seek) mfd_seek(d, at);
            fresh = 0;
            pthread_mutex_lock(&mu);
            continue;
        }
        /* a picture that will be more than 120 ms late is not worth converting; never more than 5 in a row */
        int want = !(st->video && last >= 0 && !s->preroll && clock_us(s) - (last + step) > 120000 && skipped < 5);
        pthread_mutex_unlock(&mu);
        fresh = 0;
        int64_t pts = 0; uint8_t *data = NULL; size_t n = 0;
        int r = d ? mfd_next(d, &pts, want, &data, &n) : 0;
        pthread_mutex_lock(&mu);
        if (gen != s->gen || st->quit) continue;
        if (r <= 0) {
            st->eos = 1; st->eos_gen = gen;
            if (st->video && s->preroll) { s->preroll = 0; s->t0_ns = (int64_t)w64_now_ns(); pthread_cond_broadcast(&cv); }
            int all = 1;
            for (int i = 0; i < s->nst; i++) if (!s->st[i]->eos || s->st[i]->eos_gen != gen) all = 0;
            if (!all) continue;
            /* the last stream is at its end: when the clock is there too, the film is over */
            while (!st->quit && gen == s->gen && s->state != S_CLOSED && clock_us(s) < s->end_us) {
                if (s->state == S_RUNNING) wait_us(s->end_us - clock_us(s)); else pthread_cond_wait(&cv, &mu);
            }
            if (st->quit || gen != s->gen || s->state != S_RUNNING) continue;
            s->state = S_STOPPED; s->base_us = 0;
            w64_log("[mf] the film is over");
            post(s, event(211, 0, VT_EMPTY_, 0));                    /* MEEndOfPresentation */
            tell_clock(s, C_STOP, 0, 0);
            post(s, event(107, 0, VT_EMPTY_, 0));                    /* MESessionEnded */
            continue;
        }
        last = pts;
        if (!want) { skipped++; dropped++; continue; }
        skipped = 0;
        if (s->preroll && (st->video || s->nst == 1)) { s->preroll = 0; s->t0_ns = (int64_t)w64_now_ns(); pthread_cond_broadcast(&cv); }
        while (!st->quit && gen == s->gen && (s->state != S_RUNNING || s->preroll || s->clock_told != gen || clock_us(s) < pts - lead)) {
            if (s->state != S_RUNNING || s->preroll || s->clock_told != gen) pthread_cond_wait(&cv, &mu);
            else wait_us((int64_t)((double)(pts - lead - clock_us(s)) / (s->rate > 0.05 ? s->rate : 1)));
        }
        if (st->quit || gen != s->gen) continue;
        pthread_mutex_unlock(&mu);
        int64_t dur = st->video ? step : (int64_t)(n / 2 / (size_t)st->info.channels) * 1000000 / st->info.rate;
        guid_t major = st->video ? VideoType : AudioType;
        gcall(c, st->cb, 9, 6, P(&major), (uint64_t)0, (uint64_t)(pts * 10), (uint64_t)(dur * 10), P(data), (uint64_t)n);
        if (st->video) film_given(st->info.width, st->info.height, st->info.fps);
        if (!given++) w64_log("[mf] first %s given to the game (%zu bytes)", st->video ? "picture" : "sound", n);
        pthread_mutex_lock(&mu);
    }
    pthread_mutex_unlock(&mu);
    if (given) w64_log("[mf] %s: %d pieces given, %d late ones left out", st->video ? "picture" : "sound", given, dropped);
    mfd_close(d);
    /* (the event thread may still tell the callback about the clock: it goes after a while) */
    usleep(300000);
    uint64_t cb = st->cb;
    st->cb = 0;
    unref(c, cb);
    w64_thread_detach();
    return NULL;
}

/* ---- media session ---- */
static void drop_streams(session_t *s)        /* mu held */
{
    for (int i = 0; i < s->nst; i++) s->st[i]->quit = 1;
    s->nst = 0; s->gen++;
    pthread_cond_broadcast(&cv);
}
static void s_SetTopology(CPU *c)             /* (this, flags, topology) */
{
    session_t *s = ((mfo *)AP(0))->s;
    mfo *t = mine(A(2));
    stream_t *add[4]; int n = 0;
    int64_t end = 0;
    for (int i = 0; t && i < t->nnode && n < 4; i++) {
        mfo *src = t->node[i], *o = src;
        if (src->id != 1) continue;                                  /* MF_TOPOLOGY_SOURCESTREAM_NODE */
        for (int k = 0; o && o->id != 0 && k < 4; k++) o = o->to;    /* over a transform to the output node */
        attr_t a;
        mfo *sd = get(src, &TN_SD, &a) && a.vt == VT_UNKNOWN_ ? mine(a.v) : NULL, *act = o && o->obj ? mine(o->obj) : NULL;
        if (!sd || !act || act->kind != K_ACTIVATE || !act->cb || !sd->path) { w64_log("[mf] a stream of the topology leads nowhere"); continue; }
        stream_t *st = calloc(1, sizeof *st);
        st->s = s; st->video = sd->video; st->info = sd->info;
        snprintf(st->path, sizeof st->path, "%s", sd->path);
        st->cb = act->cb;
        ref(c, st->cb);
        end = sd->info.duration_us;
        add[n++] = st;
    }
    if (t) { ref(c, P(t)); ref(c, P(t)); ref(c, P(t)); }             /* the session's and the two events' */
    pthread_mutex_lock(&mu);
    if (s->shut) { pthread_mutex_unlock(&mu); RET(MF_E_SHUTDOWN); }
    drop_streams(s);
    for (int i = 0; i < n; i++) s->st[i] = add[i];
    s->nst = n; s->end_us = end; s->base_us = s->start_us = 0; s->state = S_STOPPED;
    mfo *old = s->topo;
    s->topo = t;
    post(s, event(101, 0, t ? VT_UNKNOWN_ : VT_EMPTY_, P(t)));       /* MESessionTopologySet */
    if (t) {
        mfo *e = event(110, 0, VT_EMPTY_, 0);                        /* MESessionCapabilitiesChanged */
        pthread_mutex_unlock(&mu);
        put32(e, &EV_CAPS, 1 | 2 | 4 | 0x10);                        /* start, seek, pause, other speeds */
        mfo *r = event(111, 0, VT_UNKNOWN_, P(t));                   /* MESessionTopologyStatus */
        put32(r, &EV_TOPO_STATUS, 100);                              /* ready */
        pthread_mutex_lock(&mu);
        post(s, e); post(s, r);
    }
    pthread_mutex_unlock(&mu);
    for (int i = 0; i < n; i++) { pthread_t th; if (pthread_create(&th, NULL, stream_thread, add[i]) == 0) pthread_detach(th); }
    if (old) unref(c, P(old));
    w64_log("[mf] film with %d streams, %.1f s", n, (double)end / 1e6);
    RET(OK_);
}
#define SES session_t *s = ((mfo *)AP(0))->s; pthread_mutex_lock(&mu); if (s->shut) { pthread_mutex_unlock(&mu); RET(MF_E_SHUTDOWN); }
#define END(v) pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); RET(v)
static void s_Clear(CPU *c) { SES; drop_streams(s); s->state = S_STOPPED; post(s, event(102, 0, VT_EMPTY_, 0)); END(OK_); }
static void s_Start(CPU *c)                   /* (this, format, PROPVARIANT *position) */
{
    uint64_t pv = A(2);
    int vt = pv ? *(uint16_t *)(uintptr_t)pv : 0;
    int64_t at = vt == VT_I8_ || vt == VT_UI8_ ? (int64_t)rd64(pv + 8) / 10 : -1;
    SES;
    int was = s->state;
    if (at < 0 && was == S_STOPPED) at = 0;
    if (at >= 0) {                                                   /* from a place */
        s->gen++; s->start_us = s->base_us = at; s->preroll = s->nst > 0; s->state = S_RUNNING; s->t0_ns = (int64_t)w64_now_ns();
        tell_clock(s, C_START, at * 10, 0);
    } else if (was != S_RUNNING) {                                   /* on from the pause */
        s->state = S_RUNNING; s->t0_ns = (int64_t)w64_now_ns();
        tell_clock(s, C_RESTART, 0, 0);
    }
    post(s, event(103, 0, VT_EMPTY_, 0));                            /* MESessionStarted */
    END(OK_);
}
static void s_Pause(CPU *c)
{
    SES;
    int64_t t = clock_us(s);
    s->base_us = t;
    if (s->state != S_CLOSED) s->state = S_PAUSED;
    tell_clock(s, C_PAUSE, 0, 0);
    post(s, event(104, 0, VT_EMPTY_, 0));
    END(OK_);
}
static void s_Stop(CPU *c)
{
    SES;
    s->gen++; s->base_us = 0;
    if (s->state != S_CLOSED) s->state = S_STOPPED;
    tell_clock(s, C_STOP, 0, 0);
    post(s, event(105, 0, VT_EMPTY_, 0));
    END(OK_);
}
static void s_Close(CPU *c) { SES; if (s->nst) tell_clock(s, C_STOP, 0, 0); drop_streams(s); s->state = S_CLOSED; post(s, event(106, 0, VT_EMPTY_, 0)); END(OK_); }
static void s_Shutdown(CPU *c)
{
    SES;
    drop_streams(s);
    s->state = S_CLOSED; s->shut = 1;
    uint64_t cb = s->cb, st = s->cb_state;
    s->cb = s->cb_state = 0;
    qev_t *q = s->ev; s->ev = NULL; s->evt = &s->ev;
    mfo *t = s->topo; s->topo = NULL;
    pthread_mutex_unlock(&mu);
    unref(c, cb); unref(c, st);
    while (q) { qev_t *n = q->next; unref(c, P(q->ev)); free(q); q = n; }
    if (t) unref(c, P(t));
    RET(OK_);
}
static void s_GetClock(CPU *c) { session_t *s = ((mfo *)AP(0))->s; give(c, A(1), s->clock); RET(OK_); }
static void s_Caps(CPU *c) { wr32(A(1), 1 | 2 | 4 | 0x10); RET(OK_); }
static void s_FullTopology(CPU *c) { session_t *s = ((mfo *)AP(0))->s; if (!s->topo) RET(E_FAIL_); give(c, A(4), s->topo); RET(OK_); }
static void g_Begin(CPU *c)                   /* BeginGetEvent(this, callback, state) */
{
    session_t *s = ((mfo *)AP(0))->s;
    if (!s) RET(E_NOTIMPL_);
    uint64_t cb = A(1), st = A(2);
    ref(c, cb); ref(c, st);
    pthread_mutex_lock(&mu);
    int no = s->shut || s->cb;
    if (!no) { s->cb = cb; s->cb_state = st; pthread_cond_broadcast(&cv); }
    pthread_mutex_unlock(&mu);
    if (no) { unref(c, cb); unref(c, st); RET(s->shut ? MF_E_SHUTDOWN : 0xC00D36B2u); }
    RET(OK_);
}
static void g_End(CPU *c) { mfo *r = mine(A(1)); if (!r || !r->r_ev) { wr64(A(2), 0); RET(MF_E_NO_EVENTS); } give(c, A(2), r->r_ev); RET(OK_); }
static void g_Get(CPU *c) { RET(MF_E_NO_EVENTS); }

/* ---- clock, rate ---- */
#define SEEN(expr) session_t *s = ((mfo *)AP(0))->s; pthread_mutex_lock(&mu); int64_t t = seen_us(s) * 10; pthread_mutex_unlock(&mu); expr
#define CLK(expr) session_t *s = ((mfo *)AP(0))->s; pthread_mutex_lock(&mu); int64_t t = clock_us(s) * 10; int run = s->state; pthread_mutex_unlock(&mu); (void)t; (void)run; expr
/* the time as the game sees it: with a picture that is on the screen it goes on by whole pictures (film.c) */
static int64_t seen_us(session_t *s)          /* mu held */
{
    int64_t t = clock_us(s);
    stream_t *v = NULL;
    for (int i = 0; i < s->nst; i++) if (s->st[i]->video) v = s->st[i];
    if (s->state != S_RUNNING || s->preroll || !v) { s->film.gen = 0; return t; }
    t = film_time(&s->film, t, s->gen, s->rate, v->info.fps);
    return s->end_us && t > s->end_us ? s->end_us : t;
}
static void k_Chars(CPU *c) { wr32(A(1), 2 | 4); RET(OK_); }
static void k_Correlated(CPU *c) { SEEN(wr64(A(2), (uint64_t)t); wr64(A(3), w64_qpc()); RET(OK_)); }
static void k_Key(CPU *c) { wr32(A(1), 0); RET(OK_); }
static void k_State(CPU *c) { CLK(wr32(A(2), run == S_RUNNING ? 1 : run == S_PAUSED ? 3 : 2); RET(OK_)); }
static void k_Time(CPU *c) { SEEN(wr64(A(1), (uint64_t)t); RET(OK_)); }
static void c_SetRate(CPU *c)                 /* (this, thin, float) */
{
    float r = AF(2);
    if (AU(1)) RET(MF_E_THINNING_UNSUPPORTED);
    if (r < 0) RET(MF_E_REVERSE_UNSUPPORTED);
    if (r == 0 || r > 8) RET(MF_E_UNSUPPORTED_RATE);
    SES;
    s->base_us = clock_us(s); s->t0_ns = (int64_t)w64_now_ns(); s->rate = r;
    uint32_t v; memcpy(&v, &r, 4);
    tell_clock(s, C_RATE, 0, r);
    post(s, event(108, 0, VT_R4_, v));                               /* MESessionRateChanged */
    END(OK_);
}
static void c_GetRate(CPU *c) { session_t *s = ((mfo *)AP(0))->s; if (A(1)) wr32(A(1), 0); float r = (float)s->rate; if (A(2)) memcpy(AP(2), &r, 4); RET(OK_); }
static void rate_end(CPU *c, float v) { if (AU(1)) RET(MF_E_REVERSE_UNSUPPORTED); if (AU(2)) RET(MF_E_THINNING_UNSUPPORTED); memcpy(AP(3), &v, 4); RET(OK_); }
static void q_Slowest(CPU *c) { rate_end(c, 0.0625f); }
static void q_Fastest(CPU *c) { rate_end(c, 8.0f); }
static void q_Is(CPU *c) { float r = AF(2); if (A(3)) memcpy(AP(3), &r, 4); if (AU(1)) RET(MF_E_THINNING_UNSUPPORTED); RET(r >= 0.0625f && r <= 8 ? OK_ : MF_E_UNSUPPORTED_RATE); }

/* ---- functions of mfplat.dll and mf.dll ---- */
static void MFStartup_(CPU *c) { init(); RET(OK_); }
static void MFCreateAttributes_(CPU *c) { wr64(A(0), P(mk(K_ATTR))); RET(OK_); }
static void MFCreateMediaType_(CPU *c) { wr64(A(0), P(mk(K_TYPE))); RET(OK_); }
static void MFCreateSourceResolver_(CPU *c) { wr64(A(0), P(mk(K_RESOLVER))); RET(OK_); }
static void MFCreateTopology_(CPU *c) { wr64(A(0), P(mk(K_TOPO))); RET(OK_); }
static void MFCreateTopologyNode_(CPU *c) { mfo *n = mk(K_NODE); n->id = AI(0); wr64(A(1), P(n)); RET(OK_); }
static void MFCreateSampleGrabberSinkActivate_(CPU *c)      /* (type, callback, **activate) */
{
    mfo *a = mk(K_ACTIVATE);
    a->type = mine(A(0)); a->cb = A(1);
    ref(c, a->cb);
    wr64(A(2), P(a));
    RET(OK_);
}
static void MFCreateMediaSession_(CPU *c)
{
    mfo *o = mk(K_SESSION);
    session_t *s = calloc(1, sizeof *s);
    s->me = o; s->rate = 1; s->evt = &s->ev; s->clkt = &s->clk;
    s->clock = mk(K_CLOCK); s->rc = mk(K_RATECTL); s->rs = mk(K_RATESUP);
    o->s = s->clock->s = s->rc->s = s->rs->s = s;
    pthread_mutex_lock(&mu);
    s->next = g_sessions; g_sessions = s;
    pthread_mutex_unlock(&mu);
    wr64(A(1), P(o));
    RET(OK_);
}
static void MFGetService_(CPU *c)             /* (object, service, iid, **out) */
{
    mfo *o = mine(A(0));
    const guid_t *iid = AP(2);
    if (o && o->s && !memcmp(iid, &IID_RateControl, 16)) { give(c, A(3), o->s->rc); RET(OK_); }
    if (o && o->s && !memcmp(iid, &IID_RateSupport, 16)) { give(c, A(3), o->s->rs); RET(OK_); }
    if (A(3)) wr64(A(3), 0);
    RET(MF_E_UNSUPPORTED_SERVICE);
}
static mfo *result(CPU *c, uint64_t obj, uint64_t cb, uint64_t state)
{
    mfo *r = mk(K_RESULT);
    ref(c, obj); ref(c, cb); ref(c, state);
    r->r_obj = obj; r->r_cb = cb; r->r_state = state;
    return r;
}
static void queue_work(mfo *r)
{
    work_t *w = calloc(1, sizeof *w);
    w->result = r;
    pthread_mutex_lock(&mu);
    *g_workt = w; g_workt = &w->next;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&mu);
}
static void MFCreateAsyncResult_(CPU *c) { wr64(A(3), P(result(c, A(0), A(1), A(2)))); RET(OK_); }
static void MFInvokeCallback_(CPU *c) { mfo *r = mine(A(0)); if (!r) RET(E_INVALIDARG_); ref(c, P(r)); queue_work(r); RET(OK_); }
static void MFPutWorkItem_(CPU *c) { init(); queue_work(result(c, 0, A(1), A(2))); RET(OK_); }
static void MFEnumDeviceSources_(CPU *c) { if (A(1)) wr64(A(1), 0); if (A(2)) wr32(A(2), 0); RET(OK_); }
static void one_(CPU *c) { RET(1); }

const w64_export_t w64_mf_exports[] = {
    { "mfplat.dll", "MFStartup", MFStartup_ }, { "mfplat.dll", "MFShutdown", ok_ },
    { "mfplat.dll", "MFCreateAttributes", MFCreateAttributes_ }, { "mfplat.dll", "MFCreateMediaType", MFCreateMediaType_ },
    { "mfplat.dll", "MFCreateSourceResolver", MFCreateSourceResolver_ }, { "mfplat.dll", "MFCreateAsyncResult", MFCreateAsyncResult_ },
    { "mfplat.dll", "MFInvokeCallback", MFInvokeCallback_ }, { "mfplat.dll", "MFPutWorkItem", MFPutWorkItem_ },
    { "mfplat.dll", "MFCreateEventQueue", nope }, { "mfplat.dll", "MFCreateDXGIDeviceManager", nope },
    { "mfplat.dll", "MFCreateMemoryBuffer", nope }, { "mfplat.dll", "MFCreateAlignedMemoryBuffer", nope },
    { "mfplat.dll", "MFCreateSample", nope }, { "mfplat.dll", "MFCopyImage", nope },
    { "mf.dll", "MFCreateMediaSession", MFCreateMediaSession_ }, { "mf.dll", "MFCreateTopology", MFCreateTopology_ },
    { "mf.dll", "MFCreateTopologyNode", MFCreateTopologyNode_ }, { "mf.dll", "MFGetService", MFGetService_ },
    { "mf.dll", "MFCreateSampleGrabberSinkActivate", MFCreateSampleGrabberSinkActivate_ },
    { "mf.dll", "MFCreateAudioRendererActivate", nope }, { "mf.dll", "MFCreateDeviceSource", nope },
    { "mf.dll", "MFEnumDeviceSources", MFEnumDeviceSources_ }, { "mfreadwrite.dll", "MFCreateSinkWriterFromURL", nope },
    { "ole32.dll", "PropVariantClear", PropVariantClear_ },
    { "WINMM.dll", "waveOutGetNumDevs", one_ },     /* without a sound device the plugin leaves the film's sound out */
    { NULL, NULL, NULL }
};

/* ---- tables of methods ---- */
typedef struct { int kind, slot; const char *name; w64_fn fn; } meth_t;
static const meth_t g_attr_m[] = {
    { 0, 3, "IMFAttributes::GetItem", a_GetItem }, { 0, 4, "IMFAttributes::GetItemType", a_GetItemType }, { 0, 7, "IMFAttributes::GetUINT32", a_GetUINT32 },
    { 0, 8, "IMFAttributes::GetUINT64", a_GetUINT64 }, { 0, 9, "IMFAttributes::GetDouble", a_GetDouble }, { 0, 10, "IMFAttributes::GetGUID", a_GetGUID },
    { 0, 11, "IMFAttributes::GetStringLength", a_GetStringLength }, { 0, 12, "IMFAttributes::GetString", a_GetString },
    { 0, 13, "IMFAttributes::GetAllocatedString", a_GetAllocatedString }, { 0, 14, "IMFAttributes::GetBlobSize", a_GetBlobSize },
    { 0, 15, "IMFAttributes::GetBlob", a_GetBlob }, { 0, 16, "IMFAttributes::GetAllocatedBlob", a_GetAllocatedBlob }, { 0, 17, "IMFAttributes::GetUnknown", a_GetUnknown },
    { 0, 18, "IMFAttributes::SetItem", a_SetItem }, { 0, 19, "IMFAttributes::DeleteItem", a_DeleteItem }, { 0, 21, "IMFAttributes::SetUINT32", a_SetUINT32 },
    { 0, 22, "IMFAttributes::SetUINT64", a_SetUINT64 }, { 0, 23, "IMFAttributes::SetDouble", a_SetDouble }, { 0, 24, "IMFAttributes::SetGUID", a_SetGUID },
    { 0, 25, "IMFAttributes::SetString", a_SetString }, { 0, 26, "IMFAttributes::SetBlob", a_SetBlob }, { 0, 27, "IMFAttributes::SetUnknown", a_SetUnknown },
    { 0, 28, "IMFAttributes::LockStore", ok_ }, { 0, 29, "IMFAttributes::UnlockStore", ok_ }, { 0, 30, "IMFAttributes::GetCount", a_GetCount },
    { 0, 31, "IMFAttributes::GetItemByIndex", a_GetItemByIndex }, { 0, 32, "IMFAttributes::CopyAllItems", a_CopyAllItems },
};
static const meth_t g_m[] = {
    { K_TYPE, 33, "IMFMediaType::GetMajorType", t_GetMajorType }, { K_TYPE, 34, "IMFMediaType::IsCompressedFormat", t_IsCompressed }, { K_TYPE, 35, "IMFMediaType::IsEqual", t_IsEqual },
    { K_PD, 33, "IMFPresentationDescriptor::GetStreamDescriptorCount", p_Count }, { K_PD, 34, "IMFPresentationDescriptor::GetStreamDescriptorByIndex", p_ByIndex },
    { K_PD, 35, "IMFPresentationDescriptor::SelectStream", p_Select }, { K_PD, 36, "IMFPresentationDescriptor::DeselectStream", p_Deselect }, { K_PD, 37, "IMFPresentationDescriptor::Clone", p_Clone },
    { K_SD, 33, "IMFStreamDescriptor::GetStreamIdentifier", s_Id }, { K_SD, 34, "IMFStreamDescriptor::GetMediaTypeHandler", s_Handler },
    { K_HANDLER, 3, "IMFMediaTypeHandler::IsMediaTypeSupported", h_IsSupported }, { K_HANDLER, 4, "IMFMediaTypeHandler::GetMediaTypeCount", h_Count },
    { K_HANDLER, 5, "IMFMediaTypeHandler::GetMediaTypeByIndex", h_ByIndex }, { K_HANDLER, 6, "IMFMediaTypeHandler::SetCurrentMediaType", ok_ },
    { K_HANDLER, 7, "IMFMediaTypeHandler::GetCurrentMediaType", h_Get }, { K_HANDLER, 8, "IMFMediaTypeHandler::GetMajorType", h_Major },
    { K_SOURCE, 3, "IMFMediaSource::GetEvent", g_Get }, { K_SOURCE, 4, "IMFMediaSource::BeginGetEvent", g_Begin }, { K_SOURCE, 5, "IMFMediaSource::EndGetEvent", g_End },
    { K_SOURCE, 6, "IMFMediaSource::QueueEvent", ok_ }, { K_SOURCE, 7, "IMFMediaSource::GetCharacteristics", m_Characteristics },
    { K_SOURCE, 8, "IMFMediaSource::CreatePresentationDescriptor", m_CreatePD }, { K_SOURCE, 9, "IMFMediaSource::Start", nope },
    { K_SOURCE, 10, "IMFMediaSource::Stop", ok_ }, { K_SOURCE, 11, "IMFMediaSource::Pause", ok_ }, { K_SOURCE, 12, "IMFMediaSource::Shutdown", ok_ },
    { K_RESOLVER, 3, "IMFSourceResolver::CreateObjectFromURL", r_FromURL }, { K_RESOLVER, 4, "IMFSourceResolver::CreateObjectFromByteStream", r_FromStream },
    { K_ACTIVATE, 33, "IMFActivate::ActivateObject", nope }, { K_ACTIVATE, 34, "IMFActivate::ShutdownObject", ok_ }, { K_ACTIVATE, 35, "IMFActivate::DetachObject", ok_ },
    { K_TOPO, 33, "IMFTopology::GetTopologyID", o_Id }, { K_TOPO, 34, "IMFTopology::AddNode", o_AddNode }, { K_TOPO, 36, "IMFTopology::GetNodeCount", o_NodeCount },
    { K_TOPO, 37, "IMFTopology::GetNode", o_GetNode }, { K_TOPO, 38, "IMFTopology::Clear", o_Clear },
    { K_NODE, 33, "IMFTopologyNode::SetObject", n_SetObject }, { K_NODE, 34, "IMFTopologyNode::GetObject", n_GetObject }, { K_NODE, 35, "IMFTopologyNode::GetNodeType", n_GetType },
    { K_NODE, 36, "IMFTopologyNode::GetTopoNodeID", o_Id }, { K_NODE, 38, "IMFTopologyNode::GetInputCount", n_One }, { K_NODE, 39, "IMFTopologyNode::GetOutputCount", n_One },
    { K_NODE, 40, "IMFTopologyNode::ConnectOutput", n_Connect },
    { K_SESSION, 3, "IMFMediaSession::GetEvent", g_Get }, { K_SESSION, 4, "IMFMediaSession::BeginGetEvent", g_Begin }, { K_SESSION, 5, "IMFMediaSession::EndGetEvent", g_End },
    { K_SESSION, 6, "IMFMediaSession::QueueEvent", ok_ }, { K_SESSION, 7, "IMFMediaSession::SetTopology", s_SetTopology }, { K_SESSION, 8, "IMFMediaSession::ClearTopologies", s_Clear },
    { K_SESSION, 9, "IMFMediaSession::Start", s_Start }, { K_SESSION, 10, "IMFMediaSession::Pause", s_Pause }, { K_SESSION, 11, "IMFMediaSession::Stop", s_Stop },
    { K_SESSION, 12, "IMFMediaSession::Close", s_Close }, { K_SESSION, 13, "IMFMediaSession::Shutdown", s_Shutdown }, { K_SESSION, 14, "IMFMediaSession::GetClock", s_GetClock },
    { K_SESSION, 15, "IMFMediaSession::GetSessionCapabilities", s_Caps }, { K_SESSION, 16, "IMFMediaSession::GetFullTopology", s_FullTopology },
    { K_EVENT, 33, "IMFMediaEvent::GetType", e_Type }, { K_EVENT, 34, "IMFMediaEvent::GetExtendedType", e_Ext }, { K_EVENT, 35, "IMFMediaEvent::GetStatus", e_Status }, { K_EVENT, 36, "IMFMediaEvent::GetValue", e_Value },
    { K_RESULT, 3, "IMFAsyncResult::GetState", x_State }, { K_RESULT, 4, "IMFAsyncResult::GetStatus", x_Status }, { K_RESULT, 5, "IMFAsyncResult::SetStatus", x_SetStatus },
    { K_RESULT, 6, "IMFAsyncResult::GetObject", x_Object }, { K_RESULT, 7, "IMFAsyncResult::GetStateNoAddRef", x_StateRaw },
    { K_CLOCK, 3, "IMFClock::GetClockCharacteristics", k_Chars }, { K_CLOCK, 4, "IMFClock::GetCorrelatedTime", k_Correlated }, { K_CLOCK, 5, "IMFClock::GetContinuityKey", k_Key },
    { K_CLOCK, 6, "IMFClock::GetState", k_State }, { K_CLOCK, 10, "IMFPresentationClock::GetTime", k_Time },
    { K_RATECTL, 3, "IMFRateControl::SetRate", c_SetRate }, { K_RATECTL, 4, "IMFRateControl::GetRate", c_GetRate },
    { K_RATESUP, 3, "IMFRateSupport::GetSlowestRate", q_Slowest }, { K_RATESUP, 4, "IMFRateSupport::GetFastestRate", q_Fastest }, { K_RATESUP, 5, "IMFRateSupport::IsRateSupported", q_Is },
};
#define NSLOT 48
static void make_tables(void)
{
    static const char *const kn[K_N] = { "IMFAttributes", "IMFMediaType", "IMFPresentationDescriptor", "IMFStreamDescriptor", "IMFMediaTypeHandler", "IMFMediaSource",
        "IMFSourceResolver", "IMFActivate", "IMFTopology", "IMFTopologyNode", "IMFMediaSession", "IMFMediaEvent", "IMFAsyncResult", "IMFPresentationClock", "IMFRateControl", "IMFRateSupport" };
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&cv, &ca);
    for (int k = 0; k < K_N; k++) {
        uint64_t *v = calloc(NSLOT, 8);
        v[0] = w64_hostfn("MF::QueryInterface", QI_); v[1] = w64_hostfn("MF::AddRef", AddRef_); v[2] = w64_hostfn("MF::Release", Release_);
        if (has_attr(k)) for (size_t i = 0; i < sizeof g_attr_m / sizeof *g_attr_m; i++) v[g_attr_m[i].slot] = w64_hostfn(g_attr_m[i].name, g_attr_m[i].fn);
        for (size_t i = 0; i < sizeof g_m / sizeof *g_m; i++) if (g_m[i].kind == k) v[g_m[i].slot] = w64_hostfn(g_m[i].name, g_m[i].fn);
        for (int i = 3; i < NSLOT; i++) if (!v[i]) {
            char *nm = malloc(48);
            snprintf(nm, 48, "%s slot %d", kn[k], i);
            v[i] = w64_hostfn(nm, nope);
        }
        g_vt[k] = P(v);
    }
    pthread_t th;
    if (pthread_create(&th, NULL, event_thread, NULL) == 0) pthread_detach(th);
}
static void init(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, make_tables);
}
