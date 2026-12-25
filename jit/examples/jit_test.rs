//! Runs tools/jit_test's program (our own code, a small Windows exe) through the translator and compares every result with
//! the same code compiled for this machine. Usage: jit_test t.exe ref.so cache_dir
use re2jit::cpu::*;
use std::ffi::CString;
use std::time::Instant;

extern "C" {
    fn usf_unaligned_fault(uc: *mut libc::c_void) -> i32;
    static usf_unaligned_patched: u32;
}
#[link(name = "unaligned", kind = "static")]
extern "C" {}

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
        let (entry, size, hdr) = (u32_(opt + 16) as u64, u32_(opt + 56), u32_(opt + 60));
        let map = |at: u64, n: usize| {
            let p = libc::mmap(at as *mut _, n, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_PRIVATE | libc::MAP_ANONYMOUS | if at != 0 { libc::MAP_FIXED } else { 0 }, -1, 0);
            assert!(p != libc::MAP_FAILED);
            p as *mut u8
        };
        let img = map(BASE, (size + 0xffff) & !0xffff);
        core::ptr::copy_nonoverlapping(raw.as_ptr(), img, hdr);
        for i in 0..nsec {
            let s = opt + u16_(pe + 20) + i * 40;
            core::ptr::copy_nonoverlapping(raw.as_ptr().add(u32_(s + 20)), img.add(u32_(s + 12)), u32_(s + 16).min(u32_(s + 8)));
        }
        let lib = libc::dlopen(CString::new(a[2].as_str()).unwrap().as_ptr(), libc::RTLD_NOW);
        assert!(!lib.is_null());
        let want: extern "C" fn(u64, u64, u64) -> u64 = core::mem::transmute(libc::dlsym(lib, c"run_test".as_ptr()));
        let dir = CString::new(a[3].as_str()).unwrap();
        assert_eq!(re2jit::w64_jit_init(BASE, img, size, dir.as_ptr()), 0);
        re2jit::w64_jit_prepare();

        const STACK: usize = 8 << 20;
        let stack = map(0, STACK) as u64 + STACK as u64 - 0x1000;
        let sc = libc::calloc(1, core::mem::size_of::<SeCpu>()) as *mut SeCpu;
        let gate = (*sc).region_gate;
        let mut run = |id: u64, n: u64, s: u64| -> u64 {
            let c = &mut *sc;
            c.region_gate = gate;
            c.call_limit = 16384;
            c.step_limit = u64::MAX;
            for (i, r) in c.r.iter_mut().enumerate() {
                *r = 0x1111_1111_1111_1111 * i as u64;
            }
            let keep = [3usize, 5, 6, 7, 12, 13, 14, 15].map(|i| (i, c.r[i]));
            c.r[1] = id;
            c.r[2] = n;
            c.r[8] = s;
            c.r[4] = stack - 40; // rsp + 8 is a multiple of 16
            let ret = 0x7777_0000u64;
            *((stack - 40) as *mut u64) = ret;
            let rc = re2jit::w64_jit_call(sc, BASE + entry);
            assert_eq!((rc, c.error, c.rip, c.r[4], c.call_depth), (0, 0, ret, stack - 32, 0), "test {id}");
            for (i, v) in keep {
                assert_eq!(c.r[i], v, "test {id}: register {i} not kept");
            }
            c.r[0]
        };
        let tests: [(&str, u64); 12] = [
            ("fib", 32), ("calls", 6_000_000), ("virtual", 6_000_000), ("boxes", 200_000), ("sort", 60),
            ("table", 4_000_000), ("odd", 6_000_000), ("machine", 20_000_000), ("matrix", 3_000_000), ("random", 1_500), ("tails", 1_000_000), ("seams", 10_000_000),
        ];
        let mut bad = 0;
        for (id, (name, n)) in tests.iter().enumerate() {
            let id = id as u64;
            for k in 0..if id == 9 { 18u64 } else { 60 } {
                let (n, s) = (if id == 0 { k % 20 } else { k * k }, k.wrapping_mul(0xD134_2543_DE82_EF95));
                let (g, w) = (run(id, n, s), want(id, n, s));
                if g != w {
                    bad += 1;
                    println!("WRONG {name} n={n} s={s:x}: {g:x}, should be {w:x}");
                    break;
                }
            }
            let mut best = f64::MAX;
            for _ in 0..3 {
                let t = Instant::now();
                std::hint::black_box(run(id, *n, 12345));
                best = best.min(t.elapsed().as_secs_f64());
            }
            let t = Instant::now();
            let w = want(id, *n, 12345);
            let native = t.elapsed().as_secs_f64();
            if run(id, *n, 12345) != w {
                bad += 1;
                println!("WRONG {name}, long run");
            }
            println!("{name:8} {:8.1} ms   native {:8.1} ms", best * 1e3, native * 1e3);
        }
        let (mut a, mut b) = (0, 0);
        re2jit::w64_jit_stats(&mut a, &mut b);
        println!("translated {a}, from the file {b}, odd places replaced {}", usf_unaligned_patched);
        if bad > 0 {
            println!("{bad} WRONG");
            std::process::exit(1);
        }
        println!("all results right");
    }
}
