//! Hooks on translated code: a jump is written over a function's start, its first instructions go to memory outside the program, and
//! from there a jump leads back into the function's middle. Usage: hook_test hook.exe cache_dir (twice: the second run has the file)
use re2jit::cpu::*;
use std::ffi::CString;
use std::sync::atomic::{AtomicBool, Ordering};

extern "C" {
    fn usf_unaligned_fault(uc: *mut libc::c_void) -> i32;
}
#[link(name = "unaligned", kind = "static")]
extern "C" {}

/// (A hook's jump reads its target from an odd address; the app has the same handler.)
extern "C" fn on_fault(sig: i32, si: *mut libc::siginfo_t, uc: *mut libc::c_void) {
    unsafe {
        if sig == libc::SIGBUS && usf_unaligned_fault(uc) != 0 {
            return;
        }
        eprintln!("signal {sig} at {:p}", (*si).si_addr());
        libc::_exit(3);
    }
}

const BASE: u64 = 0x1_4000_0000;
const NEAR: u64 = 0x1_9000_0000;

unsafe fn map(at: u64, n: usize) -> *mut u8 {
    let p = libc::mmap(at as *mut _, n, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_PRIVATE | libc::MAP_ANONYMOUS | if at != 0 { libc::MAP_FIXED } else { 0 }, -1, 0);
    assert!(p != libc::MAP_FAILED);
    p as *mut u8
}

struct T {
    sc: *mut SeCpu,
    top: u64,
    entry: u64,
}
impl T {
    unsafe fn new(entry: u64) -> T {
        let sc = libc::calloc(1, core::mem::size_of::<SeCpu>()) as *mut SeCpu;
        (*sc).call_limit = 16384;
        (*sc).step_limit = u64::MAX;
        T { sc, top: map(0, 4 << 20) as u64 + (4 << 20) - 0x1000, entry }
    }
    unsafe fn run(&self, id: u64, a: u64, b: u64) -> u64 {
        let c = &mut *self.sc;
        (c.r[1], c.r[2], c.r[8], c.r[4]) = (id, a, b, self.top - 40);
        (c.r[3], c.r[6]) = (0x1234, 0x5678);
        *((self.top - 40) as *mut u64) = 0x7777_0000;
        let rc = re2jit::w64_jit_call(c, self.entry);
        assert_eq!((rc, c.error, c.rip, c.r[4], c.r[3], c.r[6]), (0, 0, 0x7777_0000, self.top - 32, 0x1234, 0x5678), "test {id}");
        c.r[0]
    }
}

fn target(a: u64, b: u64) -> u64 {
    (0..=(b & 7)).fold(a, |v, _| v.wrapping_mul(31).wrapping_add(7))
}
fn leaf(a: u64, b: u64) -> u64 {
    (a.wrapping_add(b.wrapping_mul(4)).wrapping_add(5) ^ b).wrapping_mul(77)
}
fn mine(a: u64, b: u64) -> u64 {
    target(a ^ 1, b).wrapping_mul(3).wrapping_add(1)
}
fn mine_leaf(a: u64, b: u64) -> u64 {
    leaf(a, b.wrapping_add(2)) ^ 0x5555
}
fn both(f: fn(u64, u64) -> u64, a: u64, b: u64) -> u64 {
    f(a, b).wrapping_add(f(b, a).wrapping_mul(3))
}

/// jmp [rip+0]: the address behind it
unsafe fn far_jump(at: u64, to: u64) {
    core::ptr::copy_nonoverlapping([0xFFu8, 0x25, 0, 0, 0, 0].as_ptr(), at as *mut u8, 6);
    core::ptr::write_unaligned((at + 6) as *mut u64, to);
}

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let raw = std::fs::read(&a[1]).unwrap();
    let u16_ = |o: usize| u16::from_le_bytes(raw[o..o + 2].try_into().unwrap()) as usize;
    let u32_ = |o: usize| u32::from_le_bytes(raw[o..o + 4].try_into().unwrap()) as usize;
    unsafe {
        let mut sa: libc::sigaction = core::mem::zeroed();
        sa.sa_sigaction = on_fault as *const () as usize;
        sa.sa_flags = libc::SA_SIGINFO;
        for s in [libc::SIGBUS, libc::SIGSEGV, libc::SIGILL, libc::SIGTRAP] {
            libc::sigaction(s, &sa, core::ptr::null_mut());
        }
        let pe = u32_(0x3c);
        let (nsec, opt) = (u16_(pe + 6), pe + 24);
        let (entry, size, hdr) = (BASE + u32_(opt + 16) as u64, u32_(opt + 56), u32_(opt + 60));
        let img = map(BASE, (size + 0xffff) & !0xffff);
        core::ptr::copy_nonoverlapping(raw.as_ptr(), img, hdr);
        for i in 0..nsec {
            let s = opt + u16_(pe + 20) + i * 40;
            core::ptr::copy_nonoverlapping(raw.as_ptr().add(u32_(s + 20)), img.add(u32_(s + 12)), u32_(s + 16).min(u32_(s + 8)));
        }
        let dir = CString::new(a[2].as_str()).unwrap();
        assert_eq!(re2jit::w64_jit_init(BASE, img, size, dir.as_ptr()), 0);
        re2jit::w64_jit_prepare();
        let t = T::new(entry);
        let at = [t.run(0, 0, 0), t.run(1, 0, 0)];
        let to = [t.run(2, 0, 0), t.run(3, 0, 0)];
        let plain: [fn(u64, u64) -> u64; 2] = [target, leaf];
        let hooked: [fn(u64, u64) -> u64; 2] = [mine, mine_leaf];
        let check = |f: [fn(u64, u64) -> u64; 2], what: &str| {
            for k in 0..200u64 {
                let (x, y) = (k.wrapping_mul(0x9E37_79B9_7F4A_7C15), k * 3 + 1);
                for i in 0..2 {
                    assert_eq!(t.run(6 + i, x, y), both(f[i as usize], x, y), "{what}: called, {i}");
                    assert_eq!(t.run(8 + i, x, y), both(f[i as usize], x, y), "{what}: by pointer, {i}");
                }
            }
            println!("{what}: right");
        };
        check(plain, "as it was");

        // Once with the trampoline near the program, once in the heap, far away
        for far in [false, true] {
            let page = map(if far { 0 } else { NEAR }, 0x1000) as u64;
            let slots = map(NEAR + 0x10000, 0x1000) as u64;
            let (moved, mut was) = ([6usize, 8], [[0u8; 8]; 2]); // (leaf: lea 5, xor 3)
            let set = |on: bool, was: &mut [[u8; 8]; 2]| {
                for i in 0..2usize {
                    t.run(6 + i as u64, 1, 2); // (translated now: nobody reads the place while it is written)
                    if on {
                        core::ptr::copy_nonoverlapping(at[i] as *const u8, was[i].as_mut_ptr(), 8);
                        let tr = page + 0x100 + i as u64 * 64;
                        core::ptr::copy_nonoverlapping(at[i] as *const u8, tr as *mut u8, moved[i]);
                        far_jump(tr + moved[i] as u64, at[i] + moved[i] as u64);
                        assert_eq!(re2jit::w64_jit_add_code(tr, 64), 0);
                        t.run(4 + i as u64, tr, 0);
                        *((slots + i as u64 * 8) as *mut u64) = to[i];
                        let mut j = [0xFFu8, 0x25, 0, 0, 0, 0, 0x90, 0x90];
                        j[2..6].copy_from_slice(&((slots + i as u64 * 8).wrapping_sub(at[i] + 6) as u32).to_le_bytes());
                        core::ptr::copy_nonoverlapping(j.as_ptr(), at[i] as *mut u8, moved[i]);
                    } else {
                        core::ptr::copy_nonoverlapping(was[i].as_ptr(), at[i] as *mut u8, 8);
                    }
                    re2jit::w64_jit_code_changed(at[i], at[i] + moved[i] as u64);
                }
            };
            set(true, &mut was);
            check(hooked, if far { "hooked, far" } else { "hooked, near" });
            set(false, &mut was);
            check(plain, "taken away");

            // Others call the functions while the hooks come and go: each call is the one or the other, never a mixture
            let stop = AtomicBool::new(false);
            std::thread::scope(|s| {
                for n in 0..4u64 {
                    let stop = &stop;
                    std::thread::Builder::new().stack_size(16 << 20).spawn_scoped(s, move || {
                        let t = T::new(entry);
                        let mut k = n;
                        while !stop.load(Ordering::Relaxed) {
                            k += 1;
                            for i in 0..2u64 {
                                let (p, h) = (plain[i as usize], hooked[i as usize]);
                                let g = t.run(6 + i, k, k + 9);
                                let ok = [p, h].iter().any(|x| [p, h].iter().any(|y| g == x(k, k + 9).wrapping_add(y(k + 9, k).wrapping_mul(3))));
                                assert!(ok, "thread {n}: {g:x}");
                            }
                        }
                    }).unwrap();
                }
                for _ in 0..200 {
                    set(true, &mut was);
                    std::thread::sleep(std::time::Duration::from_micros(300));
                    set(false, &mut was);
                    std::thread::sleep(std::time::Duration::from_micros(300));
                }
                stop.store(true, Ordering::Relaxed);
            });
            check(plain, "after 200 times on and off, with 4 threads");
        }
    }
}
