/* (From our Fire Pro Wrestling World port.) Atomic operations on addresses that are not a multiple of their size.
 *
 * x86 does them anywhere; ARM64 faults (SIGBUS, BUS_ADRALN) when they are not aligned: always on Cortex-A55 / A76 / A78 (most
 * Mali phones: Dimensity 700 to 8200, Helio, Exynos), on newer cores only when they also cross a 16-byte line.
 * The translator tests addresses itself (lower.rs, mem_load_ex); this is the net under it: the instruction that faulted is
 * done again under one lock, with plain accesses.
 * On processors without ARMv8.1's atomic instructions it finishes the load / store-exclusive loop.
 * On processors with FEAT_LSE2 the translator leaves its own test away (Opts::lse2): a plain load or store that crosses a
 * 16-byte line comes here once, and its instruction is then replaced by the one without ordering, which works everywhere.
 * (Copies of strings and small blocks do that. What threads tell each other does not cross such a line on a PC either:
 * it would not be atomic there.)
 * What it does not do: make it atomic against a plain or an aligned access to a part of the same bytes.
 */
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int usf_unaligned_fault(void *ucontext);                 /* from the SIGBUS handler: 1 when the instruction is done */

#ifdef __aarch64__
#include <ucontext.h>
static int busy;
static void lk(void) { while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) __asm__ volatile("yield"); }
static void ul(void) { __atomic_store_n(&busy, 0, __ATOMIC_RELEASE); }

unsigned usf_unaligned_patched;                          /* for the log */

/* The page stays executable all the time: other threads may be in it. (GALVAN 0.1.5 stopped when two threads came to one
 * place together: the second found the new instruction, which it did not know.) When the system does not allow that, nothing changes
 * and the instruction comes here again. */
static void patch(uint32_t *at, uint32_t ins) {
    uintptr_t ps = (uintptr_t)sysconf(_SC_PAGESIZE), pg = (uintptr_t)at & ~(ps - 1);
    static int off;
    if (__atomic_load_n(&off, __ATOMIC_RELAXED)) return;
    lk();                                                /* two threads, one page */
    if (mprotect((void *)pg, ps, PROT_READ | PROT_WRITE | PROT_EXEC)) __atomic_store_n(&off, 1, __ATOMIC_RELAXED);
    else {
        __atomic_store_n(at, ins, __ATOMIC_RELEASE);
        __builtin___clear_cache((char *)at, (char *)(at + 1));
        mprotect((void *)pg, ps, PROT_READ | PROT_EXEC);
        __atomic_fetch_add(&usf_unaligned_patched, 1, __ATOMIC_RELAXED);
    }
    ul();
}

int usf_unaligned_fault(void *ucontext) {
    ucontext_t *uc = ucontext;
    uint32_t i = *(uint32_t *)(uintptr_t)uc->uc_mcontext.pc;
    uint64_t *x = (uint64_t *)uc->uc_mcontext.regs;
    unsigned rt = i & 31, rn = i >> 5 & 31, rs = i >> 16 & 31;
    size_t z = (size_t)1 << (i >> 30);
    uint64_t at = rn == 31 ? uc->uc_mcontext.sp : x[rn], m = z == 8 ? ~0ull : (1ull << (8 * z)) - 1, old = 0, n;
    uint8_t *p = (uint8_t *)(uintptr_t)at;
#define X(r) ((r) == 31 ? 0 : x[r])
#define SET(r, v) do { if ((r) != 31) x[r] = (v); } while (0)
    if ((i & 0x3FFFFC00u) == 0x38BFC000u) {                   /* ldapr (arena.rs puts it in for ldar) */
        memcpy(&old, p, z);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        SET(rt, old);
        patch((uint32_t *)(uintptr_t)uc->uc_mcontext.pc, (i & 0xC00003FFu) | 0x39400000u);          /* ldr */
    } else if ((i & 0x3F200C00u) == 0x38200000u) {                   /* swp, ldadd, ldclr, ldeor, ldset, ldsmax ... ldumin */
        unsigned op = i >> 12 & 15;
        uint64_t v = X(rs) & m;
        if (op > 8) return 0;
        int sh = 64 - 8 * (int)z;
        lk();
        memcpy(&old, p, z);
        int64_t so = (int64_t)(old << sh), sv = (int64_t)(v << sh);
        n = op == 8 ? v : op == 0 ? old + v : op == 1 ? old & ~v : op == 2 ? old ^ v : op == 3 ? old | v : op == 4 ? (so > sv ? old : v)
          : op == 5 ? (so < sv ? old : v) : op == 6 ? (old > v ? old : v) : (old < v ? old : v);
        memcpy(p, &n, z);
        ul();
        SET(rt, old);
    } else if ((i & 0x3FA07C00u) == 0x08A07C00u) {            /* cas */
        n = X(rt);
        lk();
        memcpy(&old, p, z);
        if (old == (X(rs) & m)) memcpy(p, &n, z);
        ul();
        SET(rs, old);
    } else if ((i & 0x3FFF7C00u) == 0x085F7C00u) {            /* ldxr, ldaxr */
        lk();
        memcpy(&old, p, z);
        ul();
        SET(rt, old);
        /* the loop's other instructions, up to its store: a store at an odd address may fail without a fault (then the
         * loop never ends), so it is done here. Only what compilers put there is known: add, sub, logic, cmp, branches. */
        uint64_t *pc = (uint64_t *)&uc->uc_mcontext.pc;
        int zf = 0;
        for (int k = 0; k < 16; k++) {
            *pc += 4;
            uint32_t q = *(uint32_t *)(uintptr_t)*pc;
            unsigned d = q & 31, a = q >> 5 & 31, b = q >> 16 & 31, sh = q >> 10 & 63;
            uint64_t w = q >> 31 ? ~0ull : 0xFFFFFFFFull, u = X(a) & w, v = (X(b) & w) << sh & w, res;
            if ((q & 0x3FE07C00u) == 0x08007C00u) {
                size_t zz = (size_t)1 << (q >> 30);
                n = X(d);
                lk();
                uint64_t now = 0;
                memcpy(&now, p, zz);
                int ok = now == old && zz == z;
                if (ok) memcpy(p, &n, zz);
                ul();
                SET(b, !ok);
                *pc += 4;
                return 1;
            }
            if ((q & 0x1F200000u) == 0x0B200000u && (q >> 21 & 7) == 1) {      /* add, sub with an extended register (uxtb, uxth) */
                unsigned ext = q >> 13 & 7;
                uint64_t e = X(b);
                e = ext == 0 ? (uint8_t)e : ext == 1 ? (uint16_t)e : ext == 2 ? (uint32_t)e : e;
                res = (q >> 30 & 1 ? u - e : u + e) & w;
                if (q >> 29 & 1) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1FE00000u) == 0x0B000000u) {
                res = (q >> 30 & 1 ? u - v : u + v) & w;
                if (q >> 29 & 1) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1FC00000u) == 0x0A000000u) {
                if (q >> 21 & 1) v = ~v & w;
                unsigned o = q >> 29 & 3;
                res = o == 0 || o == 3 ? u & v : o == 1 ? u | v : u ^ v;
                if (o == 3) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1F800000u) == 0x11000000u) {     /* add, sub with a number */
                v = (uint64_t)(q >> 10 & 0xFFFu) << (q >> 22 & 1 ? 12 : 0);
                if (a == 31) return 0;
                res = (q >> 30 & 1 ? u - v : u + v) & w;
                if (q >> 29 & 1) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1F800000u) == 0x12000000u) {     /* and, orr, eor, ands with a pattern */
                unsigned len = 31u - (unsigned)__builtin_clz((q >> 22 & 1) << 6 | (~sh & 63u)), size = 1u << len, ones = (sh & (size - 1)) + 1, rot = b & 63u & (size - 1), o = q >> 29 & 3;
                uint64_t e = ones == 64 ? ~0ull : (1ull << ones) - 1, em = size == 64 ? ~0ull : (1ull << size) - 1;
                if (q >> 22 & 1) rot = q >> 16 & 63;
                if (rot) e = (e >> rot | e << (size - rot)) & em;
                for (unsigned g = size; g < 64; g *= 2) e |= e << g;
                v = e & w;
                res = o == 0 || o == 3 ? u & v : o == 1 ? u | v : u ^ v;
                if (o == 3) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0xFF00001Eu) == 0x54000000u) {     /* b.eq, b.ne: a compare that failed leaves the loop */
                if (zf != (int)(q & 1)) { *pc += (uint64_t)((int64_t)((int32_t)(q << 8) >> 13) * 4); return 1; }
            } else return 0;
        }
        return 0;
    } else if ((i & 0x3FFFFC00u) == 0x08DFFC00u) {            /* ldar */
        memcpy(&old, p, z);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        SET(rt, old);
        patch((uint32_t *)(uintptr_t)uc->uc_mcontext.pc, (i & 0xC00003FFu) | 0x39400000u);          /* ldr */
    } else if ((i & 0x3FFFFC00u) == 0x089FFC00u) {            /* stlr */
        n = X(rt);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy(p, &n, z);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        patch((uint32_t *)(uintptr_t)uc->uc_mcontext.pc, (i & 0xC00003FFu) | 0x39000000u);          /* str */
    } else if ((i & 0x3FFFFC00u) == 0x39400000u) {            /* ldr, str: another thread came here at the same time and has */
        memcpy(&old, p, z);                                   /* replaced the instruction already (patch) */
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        SET(rt, old);
    } else if ((i & 0x3FFFFC00u) == 0x39000000u) {
        n = X(rt);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy(p, &n, z);
    } else return 0;
    uc->uc_mcontext.pc += 4;
    return 1;
}
#else
unsigned usf_unaligned_patched;
int usf_unaligned_fault(void *ucontext) { (void)ucontext; return 0; }
#endif
