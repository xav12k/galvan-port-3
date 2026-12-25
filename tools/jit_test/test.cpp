#include "test.h"
#ifdef _WIN32
extern "C" int _fltused = 0;
extern "C" void *memcpy(void *d, const void *s, u64 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; while (n--) { *a++ = *b++; __asm__ volatile("" ::: "memory"); } return d; }
extern "C" void *memset(void *d, int v, u64 n) { u8 *a = (u8 *)d; while (n--) { *a++ = (u8)v; __asm__ volatile("" ::: "memory"); } return d; }
#endif
extern "C" u64 random_functions(u64 n, u64 seed);
NI void fill(u8 *p, u32 n, u8 v) { for (u32 i = 0; i < n; i++) p[i] = (u8)(v + i); }

/* small functions: what a call costs */
NI u64 fib(u64 n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
NI u64 leaf(u64 a, u64 b) { return a * 3 + b; }
NI u64 calls(u64 n, u64 s) { for (u64 i = 0; i < n; i++) s = leaf(s, i) ^ leaf(i, s); return s; }

/* virtual calls */
struct Shape { u64 k; virtual u64 area(u64 v) = 0; virtual u64 twice(u64 v) { return area(area(v)); } };
struct A : Shape { u64 area(u64 v) override { return v * 5 + k; } };
struct B : Shape { u64 area(u64 v) override { return (v >> 3) ^ k; } };
struct C : B { u64 twice(u64 v) override { return B::area(v) + k; } };
extern "C" void __cxa_pure_virtual() { for (;;); }
extern "C" int _purecall() { for (;;); }
NI u64 loop_v(Shape **l, u64 n, u64 s) { for (u64 i = 0; i < n; i++) s += l[i % 3]->twice(s + i); return s; }
NI u64 virtuals(u64 n, u64 s) { A a; B b; C c; a.k = 11; b.k = 22; c.k = 33; Shape *l[3] = { &a, &b, &c }; return loop_v(l, n, s); }

/* boxes against boxes, like a collision query: floats, local vectors, passed by pointer */
struct V { float x, y, z, w; };
struct Box { V lo, hi; };
NI void grow(Box *o, const Box *a, float r) { o->lo = { a->lo.x - r, a->lo.y - r, a->lo.z - r, 0 }; o->hi = { a->hi.x + r, a->hi.y + r, a->hi.z + r, 0 }; }
NI bool hit(const Box *a, const Box *b) { return a->lo.x <= b->hi.x && b->lo.x <= a->hi.x && a->lo.y <= b->hi.y && b->lo.y <= a->hi.y && a->lo.z <= b->hi.z && b->lo.z <= a->hi.z; }
static Box world[512];
NI u64 boxes(u64 n, u64 s) {
    u32 r = (u32)s | 1; u64 h = 0;
    for (u32 i = 0; i < 512; i++) { float q[3]; for (int k = 0; k < 3; k++) { r = r * 1664525u + 1013904223u; q[k] = (float)(r >> 20); } world[i] = { { q[0], q[1], q[2], 0 }, { q[0] + 90, q[1] + 70, q[2] + 300, 0 } }; }
    for (u64 i = 0; i < n; i++) { Box g; grow(&g, &world[i & 511], (float)(i & 63)); for (u32 k = 0; k < 64; k++) if (hit(&g, &world[(i * 7 + k) & 511])) h = h * 31 + k; }
    return h;
}

/* sorting: recursion, swaps in memory */
static u32 arr[4096];
NI void qs(u32 *a, i64 lo, i64 hi) { if (lo >= hi) return; u32 p = a[(lo + hi) / 2]; i64 i = lo, j = hi; while (i <= j) { while (a[i] < p) i++; while (a[j] > p) j--; if (i <= j) { u32 t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; } } qs(a, lo, j); qs(a, i, hi); }
NI u64 sorting(u64 n, u64 s) { u64 h = s; for (u64 r = 0; r < n; r++) { for (u32 i = 0; i < 4096; i++) { s = s * 6364136223846793005ull + 1; arr[i] = (u32)(s >> 40); } qs(arr, 0, 4095); for (u32 i = 0; i < 4096; i += 97) h = h * 131 + arr[i]; } return h; }

/* a hash table and a list: loads and stores through pointers */
struct Node { Node *next; u64 key, val; };
static Node nodes[4096]; static Node *heads[1024];
NI u64 table(u64 n, u64 s) {
    for (u32 i = 0; i < 1024; i++) heads[i] = 0;
    u64 h = 0;
    for (u64 i = 0; i < n; i++) { u64 k = (s += 0x9E3779B97F4A7C15ull) >> 50; Node **p = &heads[k & 1023]; Node *q = *p; while (q && q->key != k) q = q->next; if (q) { q->val += i; h ^= q->val; } else { Node *m = &nodes[i & 4095]; if (!m->key) { m->key = k; m->val = i; m->next = *p; *p = m; } } }
    for (u32 i = 0; i < 4096; i++) nodes[i].key = 0;
    return h;
}

/* odd addresses, some across 16-byte lines */
static u8 raw[8192];
template <class T> static inline T get(const void *p) { T v; __builtin_memcpy(&v, p, sizeof v); return v; }
template <class T> static inline void put(void *p, T v) { __builtin_memcpy(p, &v, sizeof v); }
NI u64 copy_small(u8 *d, const u8 *s, u64 n) { u64 a = get<u64>(s), b = get<u64>(s + n - 8); put(d, a); put(d + n - 8, b); return a ^ b; }
NI u64 odd(u64 n, u64 s) { u64 h = s; for (u64 i = 0; i < 8192; i++) raw[i] = (u8)(i * 7); for (u64 i = 0; i < n; i++) { h = h * 33 + copy_small(raw + (h & 2047), raw + 4096 + ((h >> 12) & 2047), 8 + (i & 7)); put<u32>(raw + (h >> 5) % 8000, (u32)h); h += get<u32>(raw + (h >> 9) % 8000) + get<u16>(raw + (h >> 7) % 8000); } return h; }

/* a state machine: jump table, many live values */
NI u64 machine(u64 n, u64 s) {
    u64 a = s, b = 1, c = 2, d = 3, e = 4, f = 5, pc = 0;
    for (u64 i = 0; i < n; i++) switch (pc) {
        case 0: a += b; pc = a & 7; break; case 1: b ^= c << 3; pc = 2 + (b & 3); break; case 2: c = c * 5 + d; pc = 0; break; case 3: d -= e; pc = (d >> 5) & 7; break;
        case 4: e = leaf(e, f); pc = 5; break; case 5: f = f * 7 + a; pc = 6; break; case 6: a ^= f >> 9; pc = f & 1 ? 1 : 3; break; default: b += a / (e | 1); pc = 4; }
    return a ^ b ^ c ^ d ^ e ^ f;
}
/* matrix times vector, doubles */
NI u64 matrices(u64 n, u64 s) { double m[16], v[4] = { 1, 2, 3, 4 }; for (int i = 0; i < 16; i++) m[i] = (double)((s >> i) & 7) * 0.0625 - 0.2; for (u64 r = 0; r < n; r++) { double o[4]; for (int i = 0; i < 4; i++) { o[i] = 0.25; for (int k = 0; k < 4; k++) o[i] += m[i * 4 + k] * v[k]; } for (int i = 0; i < 4; i++) v[i] = o[i]; } return (u64)(i64)(v[0] * 1000) ^ (u64)(i64)(v[1] * 1000) << 16 ^ (u64)(i64)(v[3] * 1000) << 32; }

/* jumps from function to function, far deeper than the translator nests them, also through a pointer */
NI u64 ping(u64 n, u64 s, u64 k); NI u64 pong(u64 n, u64 s, u64 k);
typedef u64 (*P)(u64, u64, u64); static volatile P ptr = ping;
NI u64 ping(u64 n, u64 s, u64 k) { if (!n) return s; __attribute__((musttail)) return pong(n - 1, s * 3 + k, k ^ n); }
NI u64 pong(u64 n, u64 s, u64 k) { if (!n) return ~s; if (n % 3 == 0) __attribute__((musttail)) return ptr(n - 1, s ^ k, k + 5); __attribute__((musttail)) return ping(n - 1, s + (k << 7), k + 1); }
NI u64 tails(u64 n, u64 s) { ptr = ping; u64 h = 0; for (u64 i = 0; i < n; i++) h = h * 7 + ping(i & 7, s + i, h); return h ^ pong(n % 40000, s, 9); }

/* a function in three ranges, as Microsoft's compiler makes them, with a loop across their seams */
#ifdef _WIN32
extern "C" u64 seams(u64 n, u64 s);
__asm__(R"(
    .intel_syntax noprefix
    .text
    .globl seams
    .p2align 4
seams:
    mov rax, rdx
    test rcx, rcx
    je 3f
seams1:
    push rbx
    mov rbx, 7
1:  lea rax, [rax + rax*4 + 3]
    test al, 1
    je seams2
    xor rax, rbx
    add rbx, 3
2:  dec rcx
    jne 1b
    pop rbx
3:  ret
seams2:
    add rax, rcx
    ror rax, 9
    jmp 2b
seams3:
    .section .xdata,"dr"
    .p2align 2
sx0: .byte 1, 0, 0, 0
sx1: .byte 0x21, 0, 0, 0
    .rva seams, seams1, sx0
    .section .pdata,"dr"
    .rva seams, seams1, sx0
    .rva seams1, seams2, sx1
    .rva seams2, seams3, sx1
    .text
    .att_syntax
)");
#else
NI u64 seams(u64 n, u64 s) { u64 a = s, b = 7; for (; n; n--) { a = a * 5 + 3; if (a & 1) { a ^= b; b += 3; } else { a += n; a = a >> 9 | a << 55; } } return a; }
#endif

/* products of 128 bits, their overflow, divisions with and without a sign */
#define MULHI(a, b) (u64)((unsigned __int128)(a) * (b) >> 64)
#define SMULHI(a, b) (u64)((__int128)(a) * (b) >> 64)
NI u64 u32div(u32 a, u32 b) { return (u64)(a / b) << 32 | a % b; }
NI u64 i32div(i32 a, i32 b) { return (u64)(u32)(a / b) << 32 | (u32)(a % b); }
NI u64 u64div(u64 a, u64 b) { return a / b * 31 + a % b; }
NI u64 i64div(i64 a, i64 b) { return (u64)(a / b) * 31 + (u64)(a % b); }
NI u64 muldiv(u64 n, u64 s) {
    u64 h = s;
    for (u64 i = 0; i < n; i++) {
        s = s * 6364136223846793005ull + 1442695040888963407ull; u64 a = s >> (i & 63), b = (s ^ s >> 31) >> (i * 7 & 63); u64 v; i64 w; i32 x;
        h = h * 31 + MULHI(a, b) + SMULHI((i64)s, (i64)b) * 3 + a * b;
        h += __builtin_mul_overflow(a, b, &v) * 5 + __builtin_mul_overflow((i64)a, (i64)b, &w) * 7 + __builtin_mul_overflow((i32)a, (i32)b, &x) * 11; h ^= v + (u64)w + (u32)x;
        h += u32div((u32)a, (u32)b | 1) ^ u64div(a, b | 1);
        i32 d = (i32)b; i64 e = (i64)(s ^ b); if (!d || (d == -1 && (i32)a == (i32)0x80000000)) d = -3; if (!e || e == -1) e = -5;
        h = h * 7 + i32div((i32)a, d) + i64div((i64)s, e) + i32div((i32)a & 0xffff, -1) + i64div((i64)a >> 1, -1);
    }
    return h;
}

NI u64 run_test(u64 id, u64 n, u64 s) {
    switch (id) {
    case 0: return fib(n); case 1: return calls(n, s); case 2: return virtuals(n, s); case 3: return boxes(n, s); case 4: return sorting(n, s);
    case 5: return table(n, s); case 6: return odd(n, s); case 7: return machine(n, s); case 8: return matrices(n, s); case 9: return random_functions(n, s); case 10: return tails(n, s); case 11: return seams(n, s); case 12: return muldiv(n, s);
    } return 0;
}
