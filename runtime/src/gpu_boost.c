/* (From the Rayman Origins PC port.) The Adreno's clock on Android: the game keeps the kernel's GPU driver (KGSL) from leaving the GPU in a low state.
 *
 * Why: measured on a Redmi 10C (Adreno 610) with Turnip's own GPU timings: the same title-screen frame took 25.7 ms of
 * GPU time in one run and 85 ms in another (the "10 fps until you pull the status bar down" state): the work did not
 * change, the GPU's clock did. Neither libadrenotools' turbo nor power constraints on the Vulkan driver's contexts
 * changed it (those contexts are not made with KGSL_CONTEXT_PWR_CONSTRAINT).
 * What it does: a thread opens /dev/kgsl-3d0 (any app may, no root), makes a context of its own with the power
 * constraint flag, asks for the highest power level on it, and submits a tiny command buffer every 30 ms with the
 * constraint flag (each such submission renews the constraint). Thermal limits still apply.
 * The fallback of the KGSL hook below (on by default where it finds nothing to hook); USF_GPU_BOOST=1 asks for it anyway, 0 turns it off, 2 makes the same submissions without the constraint (a test:
 * on the Redmi 10C they alone end the slow state).
 * Measured on the Redmi 10C, title screen: 10.8 fps (3 runs of 3) without it, 35.8 with it; the GPU then at 1115 MHz.
 * USF_GPU_CLOCK=1 (analysis): the same command buffer copies the GPU's cycle counters to memory (CP_REG_TO_MEM:
 * RBBM always-count, CP busy cycles, the 19.2 MHz always-on counter); every 2 s: "gpu clock: <MHz> ...".
 * What it does not do: anything on the PC or on a GPU that is not an Adreno (no /dev/kgsl-3d0).
 */
#ifdef __ANDROID__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <elf.h>
#include <link.h>

void w64_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* the kernel's KGSL interface (msm_kgsl.h, UAPI) */
struct kgsl_prop { unsigned int type; void *value; size_t sizebytes; };
struct kgsl_constraint { unsigned int type; unsigned int context_id; void *data; size_t size; };
struct kgsl_constraint_pwrlevel { unsigned int level; };
struct kgsl_ctx_create { unsigned int flags; unsigned int id; };
struct kgsl_alloc_id { unsigned int id; unsigned int flags; size_t size; size_t mmapsize; unsigned long gpuaddr; unsigned long pad[2]; };
struct kgsl_cmd_obj { unsigned long long offset, gpuaddr, size; unsigned int flags, id; };
struct kgsl_gpu_cmd { unsigned long long flags, cmdlist; unsigned int cmdsize, numcmds; unsigned long long objlist;
                      unsigned int objsize, numobjs; unsigned long long synclist; unsigned int syncsize, numsyncs, context_id, timestamp; };
struct kgsl_pc_get { unsigned int groupid, countable, offset, offset_hi, pad; };
#define KGSL_IOC_TYPE 0x09
#define IOCTL_KGSL_DRAWCTXT_CREATE _IOWR(KGSL_IOC_TYPE, 0x13, struct kgsl_ctx_create)
/* why the driver stopped: whose work it was, and which addresses the chip could not reach (gpu_kgsl_faults) */
struct kgsl_pagefault { uint64_t addr, reserved[2]; uint32_t type, pad; };
struct kgsl_fault { uint64_t list; uint32_t type, count, size, pad; };
struct kgsl_fault_report { uint64_t list; uint32_t n, size, context_id, pad; };
#define IOCTL_KGSL_GETPROPERTY _IOWR(KGSL_IOC_TYPE, 0x2, struct kgsl_prop)
#define IOCTL_KGSL_GET_FAULT_REPORT _IOWR(KGSL_IOC_TYPE, 0x5E, struct kgsl_fault_report)
#define KGSL_PROP_GPU_RESET_STAT 0x9
#define KGSL_CONTEXT_FAULT_INFO 0x40000000u
#define IOCTL_KGSL_SETPROPERTY _IOW(KGSL_IOC_TYPE, 0x32, struct kgsl_prop)
#define IOCTL_KGSL_GPUMEM_ALLOC_ID _IOWR(KGSL_IOC_TYPE, 0x34, struct kgsl_alloc_id)
#define IOCTL_KGSL_PERFCOUNTER_GET _IOWR(KGSL_IOC_TYPE, 0x38, struct kgsl_pc_get)
#define IOCTL_KGSL_GPU_COMMAND _IOWR(KGSL_IOC_TYPE, 0x4A, struct kgsl_gpu_cmd)
#define KGSL_PROP_PWR_CONSTRAINT 0x12
#define KGSL_CONSTRAINT_PWRLEVEL 1
#define KGSL_CONSTRAINT_PWR_MAX 1
#define KGSL_CONTEXT_NO_GMEM_ALLOC 0x2
#define KGSL_CONTEXT_PREAMBLE 0x10
#define KGSL_CONTEXT_PWR_CONSTRAINT 0x800
#define KGSL_CMDBATCH_PWR_CONSTRAINT KGSL_CONTEXT_PWR_CONSTRAINT
#define KGSL_CONTEXT_TYPE_GL (1u << 20)
#define KGSL_CMDLIST_IB 1
#define CP_NOP_PKT7 0x70108000u                /* type-7 CP_NOP, no payload (with its parity bits) */
#define CP_REG_TO_MEM 0x3e
#define A6XX_CP_ALWAYS_ON_COUNTER 0x0980

static unsigned parity(unsigned v) { v ^= v >> 16; v ^= v >> 8; v ^= v >> 4; return (~(0x6996u >> (v & 0xf))) & 1; }
static uint32_t pkt7(unsigned op, unsigned cnt) { return 0x70000000u | cnt | parity(cnt) << 15 | (op & 0x7f) << 16 | parity(op) << 23; }

/* the counters' copy into the IB's memory (USF_GPU_CLOCK); returns the dwords written. Slot 0: RBBM always-count (GPU
 * cycles), 1: CP busy, 2: the always-on counter, then USF_GPU_COUNTERS="<group>:<countable>,..." (KGSL group ids:
 * UCHE 8, TP 9, SP 10, RB 11, VBIF/GBIF 13, CCU 24, LRZ 25; countables: Mesa's a6xx_perfcntrs.xml) */
#define MAXC 32
static unsigned nc, cgrp[MAXC], ccnt[MAXC];
static unsigned clock_ib(int fd, uint32_t *ib, unsigned long gpuaddr) {
    unsigned reg[MAXC] = {0}, n = 0;
    cgrp[0] = 0x1; ccnt[0] = 0; cgrp[1] = 0x0; ccnt[1] = 2; nc = 3;
    const char *l = getenv("USF_GPU_COUNTERS");
    while (l && *l && nc < MAXC) {
        unsigned g, c; int used = 0;
        if (sscanf(l, "%u:%u%n", &g, &c, &used) != 2) break;
        cgrp[nc] = g; ccnt[nc] = c; nc++;
        l += used;
        if (*l == ',') l++;
    }
    for (unsigned i = 0; i < nc; i++) {
        if (i == 2) { reg[i] = A6XX_CP_ALWAYS_ON_COUNTER; continue; }
        struct kgsl_pc_get g = {cgrp[i], ccnt[i], 0, 0, 0};
        if (ioctl(fd, IOCTL_KGSL_PERFCOUNTER_GET, &g)) w64_log("[perf] gpu clock: counter %u:%u refused (%d)", cgrp[i], ccnt[i], errno);
        else reg[i] = g.offset;
    }
    for (unsigned i = 0; i < nc; i++) {
        uint64_t dst = gpuaddr + 2048 + 8 * i;
        if (!reg[i]) continue;
        ib[n++] = pkt7(CP_REG_TO_MEM, 3);
        ib[n++] = reg[i] | 2u << 18 | 1u << 30;          /* 2 registers, 64-bit */
        ib[n++] = (uint32_t)dst;
        ib[n++] = (uint32_t)(dst >> 32);
    }
    w64_log("[perf] gpu clock: %u counters", nc);
    return n;
}

static void *boost_loop(void *arg) {
    int constrain = arg != NULL;
    int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) { w64_log("[perf] GPU boost: no /dev/kgsl-3d0"); return NULL; }
    struct kgsl_ctx_create cc = {(constrain ? KGSL_CONTEXT_PWR_CONSTRAINT : 0) | KGSL_CONTEXT_NO_GMEM_ALLOC |
                                 KGSL_CONTEXT_PREAMBLE | KGSL_CONTEXT_TYPE_GL, 0};
    if (ioctl(fd, IOCTL_KGSL_DRAWCTXT_CREATE, &cc)) { w64_log("[perf] GPU boost: context refused"); close(fd); return NULL; }
    struct kgsl_constraint_pwrlevel lvl = {KGSL_CONSTRAINT_PWR_MAX};
    struct kgsl_constraint c = {KGSL_CONSTRAINT_PWRLEVEL, cc.id, &lvl, sizeof lvl};
    struct kgsl_prop p = {KGSL_PROP_PWR_CONSTRAINT, &c, sizeof c};
    int set = constrain ? ioctl(fd, IOCTL_KGSL_SETPROPERTY, &p) : -1;
    struct kgsl_alloc_id a = {0, 0, 4096, 0, 0, {0, 0}};
    if (ioctl(fd, IOCTL_KGSL_GPUMEM_ALLOC_ID, &a)) { w64_log("[perf] GPU boost: no GPU memory"); close(fd); return NULL; }
    uint32_t *ib = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)a.id << 12);
    if (ib == MAP_FAILED) { w64_log("[perf] GPU boost: no mapping"); close(fd); return NULL; }
    unsigned n = getenv("USF_GPU_CLOCK") ? clock_ib(fd, ib, a.gpuaddr) : 0;
    if (!n) ib[n++] = CP_NOP_PKT7;
    volatile uint64_t *out = (volatile uint64_t *)(ib + 512);
    w64_log("[perf] GPU boost: context %u (constraint %s), %u dwords every 30 ms", cc.id, set ? "off" : "set", n);
    int fails = 0;
    uint64_t last[MAXC] = {0};
    for (unsigned k = 0;; k++) {
        struct kgsl_cmd_obj o = {0, a.gpuaddr, 4 * n, KGSL_CMDLIST_IB, a.id};
        struct kgsl_gpu_cmd g = {constrain ? KGSL_CMDBATCH_PWR_CONSTRAINT : 0, (uintptr_t)&o, sizeof o, 1, 0, 0, 0, 0, 0, 0, cc.id, 0};
        if (ioctl(fd, IOCTL_KGSL_GPU_COMMAND, &g) && fails++ < 3) w64_log("[perf] GPU boost: submit failed (%d)", errno);
        usleep(30000);
        if (n > 1 && k % 66 == 65) {                     /* every ~2 s */
            uint64_t v[MAXC];
            for (unsigned i = 0; i < nc; i++) v[i] = out[i];
            double t = (double)(v[2] - last[2]) / 19.2e6, cyc = (double)(v[0] - last[0]);
            if (last[2] && t > 0 && cyc > 0) {
                w64_log("[perf] gpu clock: %.0f MHz average over %.1f s, CP busy %.0f%% of those cycles",
                        cyc / t / 1e6, t, 100.0 * (double)(v[1] - last[1]) / cyc);
                for (unsigned i = 3; i < nc; i++)
                    w64_log("[perf] gpu counter %u:%u: %.1f%% of GPU cycles, %.2f M a second", cgrp[i], ccnt[i],
                            100.0 * (double)(v[i] - last[i]) / cyc, (double)(v[i] - last[i]) / t / 1e6);
            }
            for (unsigned i = 0; i < nc; i++) last[i] = v[i];
        }
    }
    return NULL;
}

/* The driver's own contexts with the power constraint: the
 * driver's ioctl calls (its GOT entry for "ioctl", in the driver's libraries) go through hook_ioctl, which adds
 * KGSL_CONTEXT_PWR_CONSTRAINT to each context it makes and asks for the highest power level on it, and flags each of
 * its submissions so (the constraint is renewed by each). No submissions of our own. USF_KGSL_HOOK=0 turns it off. */
static int (*real_ioctl)(int, unsigned long, ...);
static int hooked_ctx;
/* The highest clock costs heat even when the chip waits for the processor half of the time (GALVAN on a Snapdragon 7+ Gen 2: 45 %
 * busy at the highest clock, while the heat took the processor's from 2.9 to 1.5 GHz, and with it the frame rate). So the flag is
 * only set while the graphics chip is the limit; without it the phone chooses the clock. */
static volatile int want_max = 1;
static volatile int easy, hold, wait = 6, since;           /* in steps of 10 s */
void gpu_kgsl_busy(int busy);
void gpu_kgsl_faster(void);
extern volatile int usf_hot;                             /* android_perf.c */
extern volatile int usf_gpu_busy;                        /* steady.c */
void gpu_kgsl_busy(int busy) {                          /* every 10 s, from DXVK: percent of the time with work */
    static int fixed = -1;
    usf_gpu_busy = busy;
    if (fixed < 0) { const char *e = getenv("USF_GPU_MAX"); fixed = e && *e == '1'; }
    if (!hooked_ctx || fixed) return;
    since++;
    if (want_max) {
        easy = busy < 65 ? easy + 1 : 0;
        /* A hot phone, and hardly anything to do for 20 s: the processor is the limit, and it needs the heat for itself (0.2.8's log: the city with
         * the chip 30 % busy at its highest clock and the processor down from 2.5 to 1.1 GHz: 20 pictures a second). */
        static int idle;
        idle = usf_hot && busy < 45 ? idle + 1 : 0;
        if (hold > 0 && idle < 2) { hold--; return; }
        if (idle >= 2) hold = 0;
        if (easy >= 2) { want_max = 0; easy = since = 0; w64_log("[perf] GPU busy %d%% at its highest clock: the phone chooses the clock", busy); }
    } else if (busy >= 92) {
        want_max = 1; hold = wait;                      /* a minute at least, twice as long each time */
        if (wait < 48) wait *= 2;
        w64_log("[perf] GPU busy %d%%: highest clock again", busy);
    }
}
/* The pictures come too late (steady.c): the phone took the clock too far down. */
void gpu_kgsl_faster(void) {
    if (!hooked_ctx) return;
    if (!want_max) {
        if (since < 12 && wait < 48) wait *= 2;         /* given back too early the last time */
        w64_log("[perf] pictures too late, GPU busy %d%%: highest clock for %d s", usf_gpu_busy, wait * 10);
        want_max = 1; hold = wait; easy = 0;
    } else if (hold < 2) hold = 2;
}
/* The kernel keeps a context's constraint until it is taken back (0.1.3 only left out the flag: the clock stayed). */
static struct { unsigned id; int max, fd; } ctxs[8];
static void constrain_ctx(int fd, unsigned id, int max) {
    struct kgsl_constraint_pwrlevel lvl = {KGSL_CONSTRAINT_PWR_MAX};
    struct kgsl_constraint c = {max ? KGSL_CONSTRAINT_PWRLEVEL : 0, id, max ? &lvl : NULL, max ? sizeof lvl : 0};
    struct kgsl_prop p = {KGSL_PROP_PWR_CONSTRAINT, &c, sizeof c};
    int e = real_ioctl(fd, IOCTL_KGSL_SETPROPERTY, &p);
    static int told;
    if (told++ < 12) w64_log("[perf] kgsl hook: context %u %s%s", id, max ? "at the highest clock" : "without the constraint", e ? " (refused)" : "");
}
static int hook_ioctl(int fd, unsigned long req, void *arg) {
    unsigned nr = (unsigned)(req & 0xFFFF);
    unsigned asked = 0;
    if (arg && nr == 0x0913) {                          /* DRAWCTXT_CREATE */
        asked = ((struct kgsl_ctx_create *)arg)->flags;
        ((struct kgsl_ctx_create *)arg)->flags = asked | KGSL_CONTEXT_PWR_CONSTRAINT | KGSL_CONTEXT_FAULT_INFO;
    }
    if (arg && nr == 0x094A && want_max) ((struct kgsl_gpu_cmd *)arg)->flags |= KGSL_CMDBATCH_PWR_CONSTRAINT;     /* GPU_COMMAND */
    if (arg && nr == 0x094A) {
        unsigned id = ((struct kgsl_gpu_cmd *)arg)->context_id;
        for (int i = 0; i < 8; i++) if (ctxs[i].id == id && id && ctxs[i].max != want_max) { ctxs[i].max = want_max; constrain_ctx(fd, id, ctxs[i].max); }
    }
    int r = real_ioctl(fd, req, arg);
    if (r < 0 && arg && nr == 0x0913 && errno == EINVAL) {        /* a kernel that does not know the list of faults */
        ((struct kgsl_ctx_create *)arg)->flags = asked | KGSL_CONTEXT_PWR_CONSTRAINT;
        r = real_ioctl(fd, req, arg);
    }
    /* The driver asks whose work stopped the chip, and the kernel tells it only once: the answer goes into the log. */
    if (r == 0 && arg && nr == 0x0902 && ((struct kgsl_prop *)arg)->type == KGSL_PROP_GPU_RESET_STAT && ((struct kgsl_prop *)arg)->value) {
        const unsigned v = *(const unsigned *)((struct kgsl_prop *)arg)->value;
        static int said;
        if (v && said++ < 6) w64_log("[gpu] the kernel to the driver: %s", v == 1 ? "your work stopped the chip" : v == 2 ? "the work of another program stopped the chip" : "the chip was stopped, not known by whom");
    }
    /* waits for the chip's work that end with an error */
    if (r < 0 && nr != 0x094A && nr != 0x0913 && errno != EINTR && errno != EAGAIN && errno != ETIMEDOUT) {
        int e = errno;
        static int said;
        if (said++ < 12) w64_log("[gpu] the driver's call %#x: error %d (%s)", nr, e, strerror(e));
        errno = e;
    }
    if (r < 0 && nr == 0x094A) {
        int e = errno;
        static int told;
        if (e != EINTR && e != EAGAIN && told++ < 4) w64_log("[perf] kgsl: the driver's work was refused: %d (%s)", e, strerror(e));
        errno = e;
    }
    if (r == 0 && arg && nr == 0x0913) {
        unsigned id = ((struct kgsl_ctx_create *)arg)->id;
        int k = 0;
        for (int i = 0; i < 8; i++) if (ctxs[i].id == id) { k = i; break; } else if (!ctxs[i].id) k = i;
        ctxs[k].id = id; ctxs[k].max = 1; ctxs[k].fd = fd;
        struct kgsl_constraint_pwrlevel lvl = {KGSL_CONSTRAINT_PWR_MAX};
        struct kgsl_constraint c = {KGSL_CONSTRAINT_PWRLEVEL, ((struct kgsl_ctx_create *)arg)->id, &lvl, sizeof lvl};
        struct kgsl_prop p = {KGSL_PROP_PWR_CONSTRAINT, &c, sizeof c};
        int e = real_ioctl(fd, IOCTL_KGSL_SETPROPERTY, &p);
        if (hooked_ctx++ < 4) w64_log("[perf] kgsl hook: driver context %u with the power constraint (%s)", c.context_id, e ? "refused" : "max level");
    }
    return r;
}
/* The driver has stopped: what the kernel knows about it, for each of the driver's contexts. */
void gpu_kgsl_faults(void);
void gpu_kgsl_faults(void) {
    static const char *const why[] = { "not touched", "its work stopped the chip", "stopped by the work of another", "stopped, not known by whom" };
    for (int i = 0; i < 8 && real_ioctl; i++) {
        if (!ctxs[i].id) continue;
        unsigned v = ctxs[i].id;
        struct kgsl_prop p = { KGSL_PROP_GPU_RESET_STAT, &v, sizeof v };
        int e = real_ioctl(ctxs[i].fd, IOCTL_KGSL_GETPROPERTY, &p);
        w64_log("[gpu] driver context %u: %s", ctxs[i].id, e ? "no answer" : v < 4 ? why[v] : "?");
        struct kgsl_fault f[4];
        struct kgsl_fault_report r = { 0, 0, 0, ctxs[i].id, 0 };
        memset(f, 0, sizeof f);
        if (real_ioctl(ctxs[i].fd, IOCTL_KGSL_GET_FAULT_REPORT, &r) || !r.n) { w64_log("[gpu]   no bad addresses reported"); continue; }
        if (r.n > 4) r.n = 4;
        r.list = (uintptr_t)f; r.size = sizeof f[0];
        if (real_ioctl(ctxs[i].fd, IOCTL_KGSL_GET_FAULT_REPORT, &r)) continue;
        static struct kgsl_pagefault pf[4][16];
        for (unsigned k = 0; k < r.n && k < 4; k++) {
            if (f[k].count > 16) f[k].count = 16;
            f[k].list = (uintptr_t)pf[k]; f[k].size = sizeof pf[0][0];
        }
        if (real_ioctl(ctxs[i].fd, IOCTL_KGSL_GET_FAULT_REPORT, &r)) continue;
        for (unsigned k = 0; k < r.n && k < 4; k++)
            for (unsigned j = 0; f[k].type == 1 && j < f[k].count && j < 16; j++)
                w64_log("[gpu]   bad address %#llx:%s%s%s%s", (unsigned long long)pf[k][j].addr, pf[k][j].type & 1 ? " read" : "", pf[k][j].type & 2 ? " written" : "",
                        pf[k][j].type & 4 ? ", no memory there" : "", pf[k][j].type & 8 ? ", not allowed" : "");
    }
}
static int patch_lib(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    int *patched = data;
    const char *n = info->dlpi_name;
    if (!n || !(strstr(n, "vulkan") || strstr(n, "freedreno") || strstr(n, "adreno") || strstr(n, "gsl"))) return 0;
    const ElfW(Dyn) *dyn = NULL;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn) *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    if (!dyn) return 0;
    const ElfW(Sym) *sym = NULL; const char *str = NULL; const ElfW(Rela) *rel[2] = {NULL, NULL}; size_t rsz[2] = {0, 0};
    for (; dyn->d_tag != DT_NULL; dyn++) {
        uintptr_t v = dyn->d_un.d_ptr;
        if (v && v < info->dlpi_addr) v += info->dlpi_addr;    /* (some linkers leave them relative) */
        if (dyn->d_tag == DT_SYMTAB) sym = (const ElfW(Sym) *)v;
        else if (dyn->d_tag == DT_STRTAB) str = (const char *)v;
        else if (dyn->d_tag == DT_JMPREL) rel[0] = (const ElfW(Rela) *)v;
        else if (dyn->d_tag == DT_PLTRELSZ) rsz[0] = dyn->d_un.d_val;
        else if (dyn->d_tag == DT_RELA) rel[1] = (const ElfW(Rela) *)v;
        else if (dyn->d_tag == DT_RELASZ) rsz[1] = dyn->d_un.d_val;
    }
    if (!sym || !str) return 0;
    for (int t = 0; t < 2; t++)
        for (size_t k = 0; rel[t] && k < rsz[t] / sizeof(ElfW(Rela)); k++) {
            unsigned type = (unsigned)ELF64_R_TYPE(rel[t][k].r_info), si = (unsigned)ELF64_R_SYM(rel[t][k].r_info);
            if ((type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) || !si) continue;
            if (strcmp(str + sym[si].st_name, "ioctl")) continue;
            void **slot = (void **)(info->dlpi_addr + rel[t][k].r_offset);
            if (*slot == (void *)hook_ioctl) continue;
            uintptr_t pg = (uintptr_t)slot & ~(uintptr_t)4095;
            if (mprotect((void *)pg, 4096, PROT_READ | PROT_WRITE)) continue;
            if (!real_ioctl) real_ioctl = (int (*)(int, unsigned long, ...))*slot;
            *slot = (void *)hook_ioctl;
            w64_log("[perf] kgsl hook: ioctl of %s", n);
            (*patched)++;
        }
    return 0;
}
/* after the driver is loaded, before DXVK makes its device: 1 if any driver library was hooked */
int gpu_kgsl_hook(void);
int gpu_kgsl_hook(void) {
    const char *e = getenv("USF_KGSL_HOOK");
    if ((e && *e == '0') || access("/dev/kgsl-3d0", F_OK)) return 0;
    int patched = 0;
    dl_iterate_phdr(patch_lib, &patched);
    if (!patched) w64_log("[perf] kgsl hook: no driver library calls ioctl through its GOT");
    return patched > 0;
}

/* DXVK's instance is made (the system's driver is loaded only then): the hook on the driver's ioctl; the pinger
 * (boost_loop) when the hook found nothing, or when USF_GPU_BOOST asks for it
 * (0 off, 1 with the constraint, 2 without). */
void gpu_boost_start(void);
void gpu_boost_start(void) {
    static int done;
    if (done++) return;
    int hooked = gpu_kgsl_hook();
    const char *e = getenv("USF_GPU_BOOST");
    int mode = e ? atoi(e) : hooked ? 0 : 1;
    if (mode != 1 && mode != 2) return;
    pthread_t t;
    if (pthread_create(&t, NULL, boost_loop, mode == 1 ? (void *)1 : NULL) == 0) pthread_detach(t);
}
#else
void gpu_kgsl_busy(int busy);
extern volatile int usf_gpu_busy;
void gpu_kgsl_busy(int busy) { usf_gpu_busy = busy; }
void gpu_kgsl_faster(void);
void gpu_kgsl_faster(void) {}
void gpu_kgsl_faults(void);
void gpu_kgsl_faults(void) {}
#endif
