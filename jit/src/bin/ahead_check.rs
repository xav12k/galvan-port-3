//! Runs the translation ahead of time (`src/ahead.rs`) over a whole program on any machine, for ARM64 with all options, and
//! reads the result back: how many functions, how large, how long, and whether one of them makes the translator fail.
//!     ahead_check <program.exe> <folder for the file> [threads]

use re2jit::ahead::{Ahead, Progress};
use re2jit::decoder::MappedPe;
use re2jit::lower::{aarch64_android_isa_with_caps, compile_with, CompiledCode, Opts};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;
use std::time::Instant;

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let raw = std::fs::read(&a[1]).unwrap();
    let threads = a.get(3).and_then(|v| v.parse().ok()).unwrap_or(2);
    let r16 = |o: usize| u16::from_le_bytes(raw[o..o + 2].try_into().unwrap()) as usize;
    let r32 = |o: usize| u32::from_le_bytes(raw[o..o + 4].try_into().unwrap()) as usize;
    let pe = r32(0x3c);
    let opt = pe + 24;
    let base = u64::from_le_bytes(raw[opt + 24..opt + 32].try_into().unwrap());
    let mut img = vec![0u8; r32(opt + 56)];
    let head = r32(opt + 60).min(raw.len());
    img[..head].copy_from_slice(&raw[..head]);
    for i in 0..r16(pe + 6) {
        let s = opt + r16(pe + 20) + i * 40;
        let (va, size, at) = (r32(s + 12), r32(s + 16), r32(s + 20));
        let n = size.min(raw.len() - at.min(raw.len())).min(img.len() - va);
        img[va..va + n].copy_from_slice(&raw[at..at + n]);
    }
    let pe = unsafe { MappedPe::from_memory(base, img.as_ptr(), img.len()) };
    let isa = aarch64_android_isa_with_caps(7);
    let opts = Opts { track: true, links: true, stack: true, lse2: true, regs: true };
    let errors: Mutex<Vec<(u64, String)>> = Mutex::new(Vec::new());
    let slow: Mutex<Vec<(u128, u64, usize)>> = Mutex::new(Vec::new());
    let spent = AtomicU64::new(0);
    let one = |d: &re2jit::decoder::DecodedFunction| -> Result<CompiledCode, String> {
        let t = Instant::now();
        let r = compile_with(d, 0, true, isa.as_ref(), 3, opts)
            .or_else(|_| compile_with(d, 0, true, isa.as_ref(), 3, Opts { track: false, ..opts }));
        let ns = t.elapsed().as_nanos();
        spent.fetch_add(ns as u64, Ordering::Relaxed);
        if ns > 100_000_000 {
            slow.lock().unwrap().push((ns / 1_000_000, d.entry, d.instructions.len()));
        }
        if let Err(ref e) = r {
            errors.lock().unwrap().push((d.entry, e.clone()));
        }
        r
    };
    let dir = std::path::Path::new(&a[2]);
    let size = img.len() as u64;
    let t0 = Instant::now();
    let mut f = Ahead::open(dir, "check", size).unwrap();
    println!("there: {} functions, complete {}", f.len(), f.complete);
    let p = Progress::default();
    if !f.complete {
        let end = std::sync::atomic::AtomicBool::new(false);
        std::thread::scope(|s| {
            let (e, p) = (&end, &p);
            s.spawn(move || {
                let mut n = 0;
                while !e.load(Ordering::Relaxed) {
                    std::thread::sleep(std::time::Duration::from_millis(500));
                    n += 1;
                    if n % 120 == 0 {
                        println!("{} of {}", p.done.load(Ordering::Relaxed), p.total.load(Ordering::Relaxed));
                    }
                }
            });
            let made = f.build(&pe, pe.entry(), threads, &|_| false, &one, p);
            end.store(true, Ordering::Relaxed);
            println!("made {made:?}");
        });
    }
    println!("{} functions, {} MB, {:.1} s ({:.1} s of translating)", f.len(), f.bytes() >> 20, t0.elapsed().as_secs_f32(), spent.load(Ordering::Relaxed) as f64 / 1e9);
    let e = errors.into_inner().unwrap();
    println!("{} can't be translated", e.len());
    for x in e.iter().take(12) {
        println!("  {:x} {}", x.0, x.1.chars().take(200).collect::<String>());
    }
    let mut s = slow.into_inner().unwrap();
    s.sort_unstable_by(|a, b| b.cmp(a));
    println!("{} took over 0.1 s:", s.len());
    for x in s.iter().take(12) {
        println!("  {:x} {} ms, {} instructions", x.1, x.0, x.2);
    }

    // From the file again, as the game does it.
    let f = Ahead::open(dir, "check", size).unwrap();
    let list = re2jit::ahead::starts(&pe, pe.entry());
    // Jumps whose targets the translator doesn't know: each target is translated when the game comes there.
    let (mut tables, mut open, mut long) = (0, Vec::new(), 0);
    for &va in &list {
        if let Ok(d) = re2jit::decoder::decode_function(&pe, va, 0) {
            long += (d.instructions.len() >= 6000) as u32;
            tables += d.tables.len();
            for (at, i) in &d.instructions {
                if i.flow_control() == iced_x86::FlowControl::IndirectBranch && i.op0_kind() == iced_x86::OpKind::Register && !d.tables.contains_key(at) {
                    open.push(*at);
                }
            }
        }
    }
    println!("{} starts; {tables} jumps through known tables, {} others, {long} functions in parts", list.len(), open.len());
    for x in open.iter().step_by(open.len() / 12 + 1) {
        println!("  {x:x}");
    }
    let (mut n, mut bad, mut no, mut with, mut ns, mut most) = (0u64, 0, 0, 0u64, 0u128, 0u128);
    for &va in list.iter().step_by(37) {
        let t = Instant::now();
        let r = f.read(va);
        let d = t.elapsed().as_nanos();
        ns += d;
        most = most.max(d);
        n += 1;
        with += r.len() as u64;
        match r.first() {
            None => no += 1,
            Some(x) if n % 20 == 0 => {
                let d = re2jit::decoder::decode_function(&pe, va, 0).unwrap();
                let c = one2(&d, isa.as_ref(), opts);
                if x.va != va || x.has_eh != pe.is_eh_entry(va) || c.bytes != x.code.bytes || c.relocs != x.code.relocs {
                    bad += 1;
                }
            }
            Some(x) => bad += (x.va != va) as u64,
        }
    }
    println!("read back {n}: {bad} wrong, {no} not there, {:.1} us each (longest {:.1}), {:.1} neighbours", ns as f64 / 1e3 / n as f64, most as f64 / 1e3, with as f64 / n as f64);
}

fn one2(d: &re2jit::decoder::DecodedFunction, isa: &dyn cranelift_codegen::isa::TargetIsa, opts: Opts) -> CompiledCode {
    compile_with(d, 0, true, isa, 3, opts).or_else(|_| compile_with(d, 0, true, isa, 3, Opts { track: false, ..opts })).unwrap()
}
