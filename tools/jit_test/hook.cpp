// Code that is changed while it runs (jit/examples/hook_test.rs). Our own, no library.
typedef unsigned long long u64;
#define NI extern "C" __attribute__((noinline))
NI u64 helper(u64 a) { return a * 31 + 7; }
// Six bytes at the start that a hook moves elsewhere; a loop that goes back to the middle; an entry in the table of functions.
__asm__(".text\n.p2align 4\n.globl target\n.def target; .scl 2; .type 32; .endef\n.seh_proc target\ntarget:\n"
        "push %rbx\n.seh_pushreg %rbx\npush %rsi\n.seh_pushreg %rsi\nsub $40, %rsp\n.seh_stackalloc 40\n.seh_endprologue\n"
        "mov %rcx, %rbx\nmov %rdx, %rsi\nand $7, %rsi\n"
        "1: mov %rbx, %rcx\ncall helper\nmov %rax, %rbx\ndec %rsi\njns 1b\n"
        "mov %rbx, %rax\nadd $40, %rsp\npop %rsi\npop %rbx\nret\n.seh_endproc\n"
        // The same without an entry (Windows: a function that touches no stack)
        ".p2align 4\n.globl leaf\n.def leaf; .scl 2; .type 32; .endef\nleaf:\nlea 5(%rcx,%rdx,4), %rax\nxor %rdx, %rax\nimul $77, %rax, %rax\nret\n.p2align 4\nint3\n");
extern "C" u64 target(u64, u64), leaf(u64, u64);
typedef u64 (*fn)(u64, u64);
fn volatile g_old[2], g_ptr[2] = { target, leaf };
NI u64 mine(u64 a, u64 b) { return g_old[0](a ^ 1, b) * 3 + 1; }
NI u64 mine_leaf(u64 a, u64 b) { return g_old[1](a, b + 2) ^ 0x5555; }
NI u64 callers(u64 a, u64 b, u64 k) { return k ? leaf(a, b) + leaf(b, a) * 3 : target(a, b) + target(b, a) * 3; }
NI u64 by_pointer(u64 a, u64 b, u64 k) { return g_ptr[k](a, b) + g_ptr[k](b, a) * 3; }
extern "C" u64 run_hook(u64 id, u64 a, u64 b) {
  switch (id) {
    case 0: return (u64)target; case 1: return (u64)leaf; case 2: return (u64)mine; case 3: return (u64)mine_leaf;
    case 4: case 5: g_old[id - 4] = (fn)a; return 0;
    case 6: case 7: return callers(a, b, id - 6);
    case 8: case 9: return by_pointer(a, b, id - 8);
  }
  return 0;
}
