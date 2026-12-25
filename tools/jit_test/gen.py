#!/usr/bin/env python3
"""Random C functions (integer and float arithmetic, local arrays, pointers, loops, calls, switches) for run.sh."""
import random, sys
R = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = 260
T = ["u8", "u16", "u32", "u64", "i32", "i64"]
def expr(v, d=0):
    k = R.random()
    if d > 3 or k < .30: return R.choice(v)
    if k < .40: return str(R.choice([0, 1, 3, 7, 255, 4096, 65537, 0x7fffffff])) + "u"
    a, b = expr(v, d + 1), expr(v, d + 1)
    o = R.choice(["+", "-", "*", "^", "&", "|", "<<", ">>", "/", "%", "?", "==", "<", "rot", "cast"])
    if o in ("<<", ">>"): return f"((u64)({a}) {o} (({b}) & 31))"
    if o in ("/", "%"): return f"(({R.choice(['u32','u64'])})({a}) {o} ((({b}) & 1023) + 1))"
    if o == "?": return f"(({a}) > ({b}) ? ({b}) : {expr(v, d + 1)})"
    if o == "rot": return f"rot((u32)({a}), (u32)({b}))"
    if o == "cast": return f"({R.choice(T)})({a})"
    return f"(({'u64' if o == '*' else 'i64' if o == '<' else 'u64'})({a}) {o} ({b}))"
def body(i):
    v, out = ["a", "b", "c", "d"], []
    n = R.choice([4, 8, 16, 32])
    ty = R.choice(["u32", "u64", "u16", "u8"])
    out.append(f"{ty} t[{n}]; for (u32 i = 0; i < {n}; i++) t[i] = ({ty})(a * i + b);")
    out.append(f"S s = {{ (u32)a, b, (u16)c, (u8)d, {{ (float)(i32)a, 2.0f, (float)(u16)b, 0.5f }} }};")
    v += [f"t[a & {n-1}]", f"t[(b >> 3) & {n-1}]", "s.x", "s.y", "s.z", "s.w"]
    for k in range(R.randint(2, 9)):
        q = R.random()
        if q < .35:
            out.append(f"{R.choice(T)} v{k} = ({R.choice(T)})({expr(v)});"); v.append(f"v{k}")
        elif q < .5:
            out.append(f"for (u32 i = 0; i < ((u32)({expr(v)}) & 15); i++) {{ t[i & {n-1}] += ({ty})({expr(v + ['i'])}); a ^= t[(i * 3) & {n-1}]; }}")
        elif q < .75 and i > 4:
            out.append(f"{R.choice(['a', 'b', 'c', 'd', 's.y'])} = f{R.randrange(max(0, i - 9), i)}({expr(v)}, {expr(v)}, {expr(v)}, {expr(v)});")
        elif q < .82:
            out.append(f"fill((u8 *)t + ({expr(v)}) % ({n} * sizeof(t[0]) / 2), (u32)({expr(v)}) % ({n} * sizeof(t[0]) / 2), (u8)a);")
        elif q < .9:
            out.append(f"s.f[a & 3] = s.f[b & 3] * {R.uniform(-2, 2):.3f}f + s.f[2]; if (s.f[0] > s.f[1]) c += (u32)(i32)(clampf(s.f[1]));")
        elif q < .96:
            out.append("switch ((%s) %% 7) { %s }" % (expr(v), " ".join(f"case {j}: {R.choice('abcd')} += {expr(v)}; {R.choice(['break;', ''])}" for j in range(7))))
        else:
            out.append(f"if (({expr(v)}) & 1) return {expr(v)};")
    out.append(f"for (u32 i = 0; i < {n}; i++) d = d * 31 + t[i];")
    return "    " + "\n    ".join(out) + f"\n    return a ^ (b * 3) ^ c ^ d ^ s.x ^ s.y ^ (u64)(i64)(i32)clampf(s.f[1] + s.f[3]);"
print('#include "test.h"')
for i in range(N):
    print(f"NI u64 f{i}(u64 a, u64 b, u64 c, u64 d) {{\n{body(i)}\n}}")
print("typedef u64 (*F)(u64, u64, u64, u64);\nstatic const F all[] = {" + ", ".join(f"f{i}" for i in range(N)) + "};")
print(f"NI u64 random_functions(u64 n, u64 seed) {{ u64 h = seed; for (u64 r = 0; r < n; r++) {{ u64 v = all[r % {N}](h, h >> 17, h * 7, r); h = h * 0x9E3779B97F4A7C15ull + v + (h >> 29); }} return h; }}")
