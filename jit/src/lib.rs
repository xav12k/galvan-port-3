//! Clean-room `libre2jit.a` entrypoint: on-device x86-64 -> ARM64/x86-64 Cranelift JIT
//! for multi-module Win64 PE images (zero copyrighted game bytes).

pub mod ahead;
pub mod arena;
pub mod cache;
pub mod cpu;
pub mod decoder;
pub mod lower;
pub mod lower_ext;
pub mod memory;
pub mod sha256;

use crate::ahead::{Ahead, Progress};
use crate::arena::{CodeTable, WxArena};
use crate::cache::{DiskCache, FLAG_EH};
use crate::cpu::*;
use crate::decoder::MappedPe;
use core::ffi::{c_char, c_void, CStr};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock, RwLock};

struct JitEngine {
    images: RwLock<Vec<MappedPe>>,
    nt_table: CodeTable,
    arena: WxArena,
    compile_lock: Mutex<()>,
    cache: RwLock<Option<DiskCache>>,
    compiled_count: AtomicU64,
    cache_loaded_count: AtomicU64,
    prepare_total: AtomicU64,
    ahead: RwLock<Option<Ahead>>,
    ahead_progress: Progress,
    /// Functions taken from the file of `ahead`, while playing.
    ahead_used: AtomicU64,
    /// Code that the program wrote or changed while it runs (hooks): never from a file, never into one.
    changed: RwLock<Vec<(u64, u64)>>,
}

impl JitEngine {
    fn new() -> Self {
        Self {
            images: RwLock::new(Vec::new()),
            nt_table: CodeTable::new(),
            arena: WxArena::new(),
            compile_lock: Mutex::new(()),
            cache: RwLock::new(None),
            compiled_count: AtomicU64::new(0),
            cache_loaded_count: AtomicU64::new(0),
            prepare_total: AtomicU64::new(0),
            ahead: RwLock::new(None),
            ahead_progress: Progress::default(),
            ahead_used: AtomicU64::new(0),
            changed: RwLock::new(Vec::new()),
        }
    }

    #[inline(always)]
    pub(crate) fn nt_fast_lookup(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }
        self.find_or_compile(target)
    }

    fn find_or_compile(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }

        let _guard = self.compile_lock.lock().unwrap();
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }
        let changed = self.changed.read().unwrap().iter().any(|r| target >= r.0 && target < r.1);
        if !changed {
            if let Some(hit) = self.from_ahead(target) {
                return Some(hit);
            }
        }

        let imgs = self.images.read().unwrap();
        let pe = imgs.iter().find(|p| p.contains_code(target))?;
        let has_eh = pe.is_eh_entry(target);

        let decoded = match decoder::decode_function(pe, target, 0) {
            Ok(d) => d,
            Err(e) => {
                eprintln!("[jit] decode_err target=0x{target:x} err={e}");
                return None;
            }
        };

        let compiled = match lower::compile_function(&decoded, 0, true) {
            Ok(c) => c,
            Err(e) => {
                eprintln!("[jit] compile_err target=0x{target:x} err={e}");
                return None;
            }
        };

        // Persist unpatched template bytes + relocs to on-device cache before patching.
        if let Ok(cache_guard) = self.cache.read() {
            if let Some(dc) = cache_guard.as_ref().filter(|_| !changed) {
                let flags = if has_eh { FLAG_EH } else { 0 };
                dc.append(target, flags, &compiled);
            }
        }

        let mut patched = compiled.bytes;
        if let Err(e) = lower::patch_relocs(&mut patched, &compiled.relocs) {
            eprintln!("[jit] reloc_err target=0x{target:x} err={e}");
            return None;
        }

        // Concurrent-safe W^X emit: never toggles PROT_EXEC off any page with live code.
        let ptr = match self.arena.emit_live(&patched) {
            Ok(p) => p,
            Err(e) => {
                eprintln!("[jit] arena_err target=0x{target:x} err={e}");
                return None;
            }
        };

        let func: SeNtFn64 = unsafe { core::mem::transmute(ptr) };
        self.nt_table.insert_tagged(target, func, has_eh);
        let n = self.compiled_count.fetch_add(1, Ordering::Relaxed) + 1;
        if n <= 8 || (n & (n - 1)) == 0 {
            eprintln!(
                "[jit] compiled count={n} target=0x{target:x} insns={} bytes={} eh={}",
                decoded.instructions.len(),
                patched.len(),
                has_eh as u8
            );
        }
        Some((func, has_eh))
    }

    /// A function that was translated ahead of time, with its neighbours. (The lock is held.)
    fn from_ahead(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        let g = self.ahead.read().unwrap();
        let mut found = g.as_ref()?.read(target);
        let ch = self.changed.read().unwrap();
        found.retain(|f| f.va == target || (self.nt_table.get_tagged(f.va).is_none() && !ch.iter().any(|r| f.va >= r.0 && f.va < r.1)));
        drop(ch);
        if let (Some(f), Some(dc)) = (found.first(), self.cache.read().unwrap().as_ref()) {
            // The game needs this one: next time it is loaded with the others at the start.
            dc.append(f.va, if f.has_eh { FLAG_EH } else { 0 }, &f.code);
        }
        for f in found.iter_mut() {
            lower::patch_relocs(&mut f.code.bytes, &f.code.relocs).ok()?;
        }
        let codes: Vec<&[u8]> = found.iter().map(|f| f.code.bytes.as_slice()).collect();
        let at = self.arena.emit_live_many(&codes).ok()?;
        let mut hit = None;
        for (f, p) in found.iter().zip(at) {
            let func: SeNtFn64 = unsafe { core::mem::transmute(p) };
            self.nt_table.insert_tagged(f.va, func, f.has_eh);
            if f.va == target {
                hit = Some((func, f.has_eh));
            }
        }
        self.ahead_used.fetch_add(1, Ordering::Relaxed);
        hit
    }

    /// Ahead of time: the rest of the program (see `ahead.rs`). `W64_AHEAD=0`: not.
    fn prepare_ahead(&self) {
        if std::env::var("W64_AHEAD").is_ok_and(|v| v == "0") {
            return;
        }
        let Some((dir, tag, pe_size)) = self.cache.read().unwrap().as_ref().and_then(|c| c.place()) else { return };
        let Some(mut a) = Ahead::open(&dir, &tag, pe_size) else { return };
        if !a.complete {
            let free = ahead::free_space(&dir);
            if free < 2000 << 20 {
                eprintln!("[ahead] only {} MB free: functions are translated while playing", free >> 20);
            } else {
                let t0 = std::time::Instant::now();
                let imgs = self.images.read().unwrap();
                let Some(pe) = imgs.first() else { return };
                let cores = unsafe { libc::sysconf(libc::_SC_NPROCESSORS_CONF) }.clamp(1, 8) as usize;
                eprintln!("[ahead] {} functions are there, the rest of the program is translated on {cores} cores", a.len());
                let r = a.build(
                    pe,
                    pe.entry(),
                    cores,
                    &|va| self.nt_table.get_tagged(va).is_some(),
                    &|d| lower::compile_function(d, 0, true),
                    &self.ahead_progress,
                );
                match r {
                    Ok(n) => eprintln!("[ahead] {n} functions translated in {:.1} s", t0.elapsed().as_secs_f32()),
                    Err(e) => eprintln!("[ahead] stopped: {e}"),
                }
            }
        }
        // (All known before the game's first step: the loading screen need not wait for the rounding.)
        self.ahead_progress.done.store(self.ahead_progress.total.load(Ordering::Relaxed), Ordering::Relaxed);
        eprintln!("[ahead] {} functions ready in the file, {} MB, complete {}", a.len(), a.bytes() >> 20, a.complete as u8);
        *self.ahead.write().unwrap() = Some(a);
    }

    /// Translates some functions together, without the lock (only the entry into the table and the file needs it).
    fn prepare_batch(&self, targets: &[u64]) {
        let mut made = Vec::with_capacity(targets.len());
        {
            let imgs = self.images.read().unwrap();
            for &target in targets {
                if self.nt_table.get_tagged(target).is_some() {
                    continue;
                }
                let Some(pe) = imgs.iter().find(|p| p.contains_code(target)) else { continue };
                let Ok(decoded) = decoder::decode_function(pe, target, 0) else { continue };
                let Ok(code) = lower::compile_function(&decoded, 0, true) else { continue };
                let mut bytes = code.bytes.clone();
                if lower::patch_relocs(&mut bytes, &code.relocs).is_ok() {
                    made.push((target, pe.is_eh_entry(target), code, bytes));
                }
            }
        }
        let bytes: Vec<Vec<u8>> = made.iter_mut().map(|m| core::mem::take(&mut m.3)).collect();
        let Ok(at) = self.arena.emit_apart(&bytes) else { return };
        let _guard = self.compile_lock.lock().unwrap();
        for ((target, has_eh, code, _), p) in made.iter().zip(at) {
            if self.nt_table.get_tagged(*target).is_some() {
                continue;
            }
            if let Ok(g) = self.cache.read() {
                if let Some(ref dc) = *g {
                    dc.append(*target, if *has_eh { FLAG_EH } else { 0 }, code);
                }
            }
            self.nt_table.insert_tagged(*target, unsafe { core::mem::transmute::<*const u8, SeNtFn64>(p) }, *has_eh);
            self.compiled_count.fetch_add(1, Ordering::Relaxed);
        }
    }

    /// After an update of the translator: the functions that the file of the version before knew are translated again, on
    /// all cores, before the game starts. (One by one while playing would mean stutter for many minutes.)
    fn prepare(&self) {
        let list: Vec<u64> = {
            let g = self.cache.read().unwrap();
            let Some(ref dc) = *g else { return };
            let mut seen = std::collections::HashSet::new();
            let imgs = self.images.read().unwrap();
            // (Not the places inside functions: the old translator left a function at each of its seams.)
            let start = |t| imgs.iter().any(|p| p.contains_code(t) && p.pdata_range_for(t).is_none_or(|r| r.0 == t));
            dc.old_functions()
                .into_iter()
                .filter(|&t| start(t))
                .chain(dc.stale.iter().copied())
                .filter(|&t| seen.insert(t) && self.nt_table.get_tagged(t).is_none())
                .collect()
        };
        if !list.is_empty() {
            let t0 = std::time::Instant::now();
            // (Not available_parallelism(): this thread may be tied to one core, and so would its threads be.)
            let cores = unsafe { libc::sysconf(libc::_SC_NPROCESSORS_CONF) }.clamp(1, 8) as usize;
            eprintln!("[jit] translating {} functions again on {cores} cores", list.len());
            self.prepare_total.store(list.len() as u64, Ordering::Relaxed);
            let next = core::sync::atomic::AtomicUsize::new(0);
            const N: usize = 48;
            std::thread::scope(|s| {
                for _ in 0..cores {
                    let _ = std::thread::Builder::new().stack_size(16 << 20).spawn_scoped(s, || {
                        unsafe {
                            let all = [0xFFu8; 128];
                            libc::sched_setaffinity(0, all.len(), all.as_ptr() as *const _);
                        }
                        loop {
                        let i = next.fetch_add(N, Ordering::Relaxed);
                        if i >= list.len() {
                            break;
                        }
                        self.prepare_batch(&list[i..(i + N).min(list.len())]);
                        }
                    });
                }
            });
            eprintln!(
                "[jit] translated {} functions again in {:.1} s",
                self.compiled_count.load(Ordering::Relaxed),
                t0.elapsed().as_secs_f32()
            );
        }
        if let Some(ref dc) = *self.cache.read().unwrap() {
            dc.remove_old();
        }
    }
}

static ENGINE: OnceLock<JitEngine> = OnceLock::new();

fn engine() -> &'static JitEngine {
    let e = ENGINE.get_or_init(JitEngine::new);
    ENGINE_P.store(e as *const JitEngine as *mut JitEngine, Ordering::Release);
    e
}

/// The engine once it is made: a look without OnceLock's acquire load (see `CodeTable::find_raw`).
static ENGINE_P: core::sync::atomic::AtomicPtr<JitEngine> = core::sync::atomic::AtomicPtr::new(core::ptr::null_mut());

/// A compiled function, by the big table alone: address and C++ handler bit, or 0.
#[inline(always)]
pub(crate) fn nt_find_raw(target: u64) -> usize {
    let p = ENGINE_P.load(Ordering::Relaxed);
    if p.is_null() { 0 } else { unsafe { (*p).nt_table.find_raw(target) } }
}

#[inline(always)]
pub(crate) fn nt_fast_lookup_global(entry: u64) -> Option<(SeNtFn64, bool)> {
    engine().nt_fast_lookup(entry)
}

// ============================================================================
// Clean-room C ABI (`runtime/src/w64_jit.h`)
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn w64_jit_lookup_host_pc(host_pc: usize, off_out: *mut usize) -> u64 {
    if let Some(eng) = ENGINE.get() {
        let (va, off) = eng.nt_table.lookup_host_pc(host_pc);
        if !off_out.is_null() {
            *off_out = off;
        }
        return va;
    }
    0
}

/// For `n` host code addresses: the guest function each one lies in, or 0.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_lookup_many(pcs: *const u64, vas: *mut u64, n: usize) {
    let table = match ENGINE.get() {
        Some(eng) => eng.nt_table.sorted_by_host(),
        None => Vec::new(),
    };
    for i in 0..n {
        let pc = *pcs.add(i) as usize;
        let k = table.partition_point(|e| e.0 <= pc);
        *vas.add(i) = if k > 0 && pc - table[k - 1].0 < 0x40000 { table[k - 1].1 } else { 0 };
    }
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_set_eh_hook(eh_call_fn: *mut c_void) {
    memory::EH_CALL_HOOK.store(eh_call_fn, Ordering::Release);
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_set_trap_hook(trap_fn: *mut c_void) {
    memory::TRAP_HOOK.store(trap_fn, Ordering::Release);
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_init(
    image_base: u64,
    image_bytes: *const u8,
    image_size: usize,
    cache_dir: *const c_char,
) -> i32 {
    if image_bytes.is_null() || image_size == 0 {
        return -1;
    }
    let eng = engine();
    let pe = MappedPe::from_memory(image_base, image_bytes, image_size);
    let pe_slice = core::slice::from_raw_parts(image_bytes, image_size);
    /* Hash the first executable (.text) section only so runtime IAT patching with
     * host ASLR data-import addresses never invalidates the persistent disk cache. */
    let mut hash_slice = pe_slice;
    if pe_slice.len() >= 0x40 {
        let pe_off = u32::from_le_bytes([pe_slice[0x3c], pe_slice[0x3d], pe_slice[0x3e], pe_slice[0x3f]]) as usize;
        if pe_off + 24 <= pe_slice.len() {
            let nsecs = u16::from_le_bytes([pe_slice[pe_off + 6], pe_slice[pe_off + 7]]) as usize;
            let opt_sz = u16::from_le_bytes([pe_slice[pe_off + 20], pe_slice[pe_off + 21]]) as usize;
            let sec_base = pe_off + 24 + opt_sz;
            for i in 0..nsecs {
                let so = sec_base + i * 40;
                if so + 40 > pe_slice.len() { break; }
                let ch = u32::from_le_bytes([pe_slice[so + 36], pe_slice[so + 37], pe_slice[so + 38], pe_slice[so + 39]]);
                if (ch & 0x2000_0000) != 0 {
                    let vs = u32::from_le_bytes([pe_slice[so + 8], pe_slice[so + 9], pe_slice[so + 10], pe_slice[so + 11]]) as usize;
                    let va = u32::from_le_bytes([pe_slice[so + 12], pe_slice[so + 13], pe_slice[so + 14], pe_slice[so + 15]]) as usize;
                    let end = va.saturating_add(vs).min(pe_slice.len());
                    if end > va {
                        hash_slice = &pe_slice[va..end];
                        break;
                    }
                }
            }
        }
    }
    let pe_sha16 = sha256::sha256_hex_prefix(hash_slice, 8);

    eng.nt_table.clear();
    let cache_dir_str = if !cache_dir.is_null() {
        CStr::from_ptr(cache_dir).to_str().unwrap_or("")
    } else {
        ""
    };
    let (dc, loaded) = DiskCache::open_and_load(
        cache_dir_str,
        &pe_sha16,
        image_size as u64,
        &eng.arena,
        &eng.nt_table,
    );
    eng.cache_loaded_count.store(loaded as u64, Ordering::Relaxed);
    *eng.cache.write().unwrap() = dc;

    eprintln!(
        "[jit] init base=0x{:x} size=0x{:x} code=0x{:x}..0x{:x} pdata={} eh={} cached={} sha16={}",
        pe.base,
        pe.size,
        pe.code_lo,
        pe.code_hi,
        pe.pdata.len(),
        pe.eh_funcs.len(),
        loaded,
        pe_sha16
    );
    let mut imgs = eng.images.write().unwrap();
    imgs.clear();
    imgs.push(pe);
    0
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_add_image(
    image_base: u64,
    image_bytes: *const u8,
    image_size: usize,
) -> i32 {
    if image_bytes.is_null() || image_size == 0 {
        return -1;
    }
    let eng = engine();
    let pe = MappedPe::from_memory(image_base, image_bytes, image_size);
    eprintln!(
        "[jit] add_image base=0x{:x} size=0x{:x} code=0x{:x}..0x{:x} pdata={} eh={}",
        pe.base,
        pe.size,
        pe.code_lo,
        pe.code_hi,
        pe.pdata.len(),
        pe.eh_funcs.len()
    );
    eng.images.write().unwrap().push(pe);
    0
}

/// Once all images are there. Returns when the functions known from an older version are translated.
#[no_mangle]
pub extern "C" fn w64_jit_prepare() {
    engine().prepare();
    engine().prepare_ahead();
}

/// The work ahead of time: how many functions, how many of them are done, and how many the game took from the file.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_ahead(total: *mut u64, done: *mut u64, used: *mut u64) {
    let v = ENGINE.get().map_or((0, 0, 0), |e| {
        let p = &e.ahead_progress;
        (p.total.load(Ordering::Relaxed), p.done.load(Ordering::Relaxed), e.ahead_used.load(Ordering::Relaxed))
    });
    for (p, v) in [(total, v.0), (done, v.1), (used, v.2)] {
        if !p.is_null() {
            *p = v;
        }
    }
}

/// The runtime changed the program's code at `va` in memory: the function there is translated from what is there now. (Not
/// written to the file, where its first translation stays.)
#[no_mangle]
pub extern "C" fn w64_jit_retranslate(va: u64) -> i32 {
    let eng = engine();
    let imgs = eng.images.read().unwrap();
    let Some(pe) = imgs.iter().find(|p| p.contains_code(va)) else { return -1 };
    let lo = pe.pdata_range_for(va).map_or(va, |r| r.0);
    let Ok(decoded) = decoder::decode_function(pe, lo, 0) else { return -1 };
    let Ok(mut code) = lower::compile_function(&decoded, 0, true) else { return -1 };
    if lower::patch_relocs(&mut code.bytes, &code.relocs).is_err() {
        return -1;
    }
    let _guard = eng.compile_lock.lock().unwrap();
    let Ok(at) = eng.arena.emit_live(&code.bytes) else { return -1 };
    eng.nt_table.insert_tagged(lo, unsafe { core::mem::transmute::<*const u8, SeNtFn64>(at) }, pe.is_eh_entry(lo));
    0
}

/// Pages outside the program's images that hold code: a small open table, looked at without a lock for each call that leaves the
/// images (only once there is one).
static ANY_PLAIN: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);
static PLAIN: [AtomicU64; 4096] = [const { AtomicU64::new(0) }; 4096];

#[inline(always)]
fn plain_slot(page: u64) -> usize {
    (page.wrapping_mul(0x9E37_79B9_7F4A_7C15) >> 52) as usize
}

#[inline(always)]
pub(crate) fn is_plain_code(va: u64) -> bool {
    if !ANY_PLAIN.load(Ordering::Relaxed) {
        return false;
    }
    let page = va >> 12;
    let mut i = plain_slot(page);
    for _ in 0..PLAIN.len() {
        match PLAIN[i].load(Ordering::Relaxed) {
            0 => return false,
            p if p == page => return true,
            _ => i = (i + 1) & (PLAIN.len() - 1),
        }
    }
    false
}

#[no_mangle]
pub extern "C" fn w64_jit_is_plain_code(va: u64) -> i32 {
    is_plain_code(va) as i32
}

/// Memory outside the images that the program made executable. What was translated there before is forgotten.
#[no_mangle]
pub extern "C" fn w64_jit_add_code(base: u64, size: u64) -> i32 {
    let (lo, hi) = (base & !0xFFF, (base + size + 0xFFF) & !0xFFF);
    if size == 0 || hi <= lo || hi - lo > 64 << 20 {
        return -1;
    }
    let eng = engine();
    let _guard = eng.compile_lock.lock().unwrap();
    let mut imgs = eng.images.write().unwrap();
    if imgs.iter().any(|p| p.contains_code(lo) && hi <= p.code_hi) {
        drop(imgs);
        eng.nt_table.forget(base, base + size);
        return 0;
    }
    let used = PLAIN.iter().filter(|p| p.load(Ordering::Relaxed) != 0).count();
    if used + ((hi - lo) >> 12) as usize > PLAIN.len() / 2 {
        eprintln!("[jit] too much code outside the program: 0x{lo:x}..0x{hi:x} not taken");
        return -1;
    }
    // (The new one before those it may overlap. Never in front of the program itself, which others take as the first.)
    let at = imgs.len().min(1);
    imgs.insert(at, MappedPe::plain(lo, (hi - lo) as usize));
    for page in lo >> 12..hi >> 12 {
        let mut i = plain_slot(page);
        loop {
            match PLAIN[i].load(Ordering::Relaxed) {
                0 => {
                    PLAIN[i].store(page, Ordering::Release);
                    break;
                }
                p if p == page => break,
                _ => i = (i + 1) & (PLAIN.len() - 1),
            }
        }
    }
    eng.changed.write().unwrap().push((lo, hi));
    ANY_PLAIN.store(true, Ordering::Release);
    0
}

/// Images whose translations are not kept in the file: another version of a mod loader may come to the same address.
#[no_mangle]
pub extern "C" fn w64_jit_not_kept(base: u64, size: u64) {
    engine().changed.write().unwrap().push((base, base + size));
}

/// The program changed its own code at `lo..hi` (a hook was set or taken away): the functions there are translated anew at their
/// next call. Returns how many translations were forgotten.
#[no_mangle]
pub extern "C" fn w64_jit_code_changed(lo: u64, hi: u64) -> i32 {
    let eng = engine();
    let _guard = eng.compile_lock.lock().unwrap();
    let (mut a, mut b) = (lo, hi);
    {
        let imgs = eng.images.read().unwrap();
        if let Some(pe) = imgs.iter().find(|p| p.contains_code(lo)) {
            for va in [lo, hi.saturating_sub(1)] {
                if let Some(r) = pe.pdata_range_for(va) {
                    a = a.min(r.0);
                    b = b.max(r.1);
                }
            }
        }
    }
    {
        let mut ch = eng.changed.write().unwrap();
        if !ch.contains(&(a, b)) {
            ch.push((a, b));
        }
    }
    eng.nt_table.forget(a, b) as i32
}

/// How many functions `w64_jit_prepare` has to translate (0: nothing to do).
#[no_mangle]
pub extern "C" fn w64_jit_prepare_total() -> u64 {
    ENGINE.get().map_or(0, |e| e.prepare_total.load(Ordering::Relaxed))
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_refresh_image(
    image_base: u64,
    image_bytes: *const u8,
    image_size: usize,
) -> i32 {
    if image_bytes.is_null() || image_size == 0 {
        return -1;
    }
    let eng = engine();
    let pe = MappedPe::from_memory(image_base, image_bytes, image_size);
    eprintln!(
        "[jit] refresh_image base=0x{:x} size=0x{:x} code=0x{:x}..0x{:x} pdata={} eh={}",
        pe.base, pe.size, pe.code_lo, pe.code_hi, pe.pdata.len(), pe.eh_funcs.len()
    );
    let mut imgs = eng.images.write().unwrap();
    if let Some(slot) = imgs.iter_mut().find(|m| m.base == image_base) {
        *slot = pe;
    } else {
        imgs.push(pe);
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_call(c: *mut SeCpu, mut target: u64) -> i32 {
    if c.is_null() {
        return SE_TARGET;
    }
    memory::link_cpu(c);
    let entry_ret = if (*c).r[4] != 0 {
        core::ptr::read_unaligned((*c).r[4] as *const u64)
    } else {
        0
    };
    let eng = engine();
    loop {
        let Some((func, has_eh)) = eng.nt_fast_lookup(target) else {
            if let Some(disp) = (*c).dispatch {
                let drc = disp(c, target);
                if drc == SE_OK && (*c).error == SE_OK && (*c).rip != entry_ret && (*c).rip != 0 && (*c).rip != target {
                    target = (*c).rip;
                    continue;
                }
                return drc;
            }
            (*c).rip = target;
            (*c).error = SE_TARGET;
            return SE_TARGET;
        };
        let rc = memory::invoke_jit(c, target, func, has_eh);
        if (*c).error == SE_OK
            && (rc == SE_TAIL_PENDING || (rc == SE_OK && (*c).rip != entry_ret && (*c).rip != 0))
        {
            target = (*c).rip;
            continue;
        }
        return rc;
    }
}

/// Direct continuation entry (skips EH push since caller's landing pad is already active).
#[no_mangle]
pub unsafe extern "C" fn w64_jit_call_raw(c: *mut SeCpu, mut target: u64) -> i32 {
    if c.is_null() {
        return SE_TARGET;
    }
    memory::link_cpu(c);
    let eng = engine();
    let Some((func, _)) = eng.nt_fast_lookup(target) else {
        (*c).rip = target;
        (*c).error = SE_TARGET;
        return SE_TARGET;
    };
    let mut rc = memory::enter(c, func);
    while rc == SE_TAIL_PENDING && (*c).error == SE_OK {
        target = (*c).rip;
        let Some((f2, eh2)) = eng.nt_fast_lookup(target) else {
            if let Some(disp) = (*c).dispatch {
                return disp(c, target);
            }
            (*c).rip = target;
            (*c).error = SE_TARGET;
            return SE_TARGET;
        };
        rc = memory::invoke_jit(c, target, f2, eh2);
    }
    rc
}

#[no_mangle]
pub extern "C" fn w64_jit_stats(compiled_out: *mut u64, cached_out: *mut u64) {
    let eng = engine();
    if !compiled_out.is_null() {
        unsafe { *compiled_out = eng.compiled_count.load(Ordering::Relaxed); }
    }
    if !cached_out.is_null() {
        unsafe { *cached_out = eng.cache_loaded_count.load(Ordering::Relaxed); }
    }
}
