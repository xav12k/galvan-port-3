/* Our own test code for the translator (no game content). Compiled twice: for Windows x86-64 and for this machine. */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32; typedef unsigned long long u64;
typedef int i32; typedef long long i64;
#define NI extern "C" __attribute__((noinline))
struct S { u32 x; u64 y; u16 z; u8 w; float f[4]; };
static inline u32 rot(u32 v, u32 n) { n &= 31; return n ? v << n | v >> (32 - n) : v; }
static inline float clampf(float v) { return v > 1e6f ? 1e6f : v > -1e6f ? v : -1e6f; }
NI void fill(u8 *p, u32 n, u8 v);
