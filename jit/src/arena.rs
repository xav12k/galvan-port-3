//! W^X executable code arena (Android 10-15 SELinux & 16 KiB page safe) +
//! lock-free compiled-function lookup table.

use crate::cpu::SeNtFn64;
use std::collections::HashMap;
use std::ptr;
use std::sync::atomic::{AtomicPtr, AtomicU64, Ordering};
use std::sync::Mutex;

const CACHE_SLOTS: usize = 1 << 19; // 524,288 slots (~8 MiB, holds full 314k-function RE2 AOT bundle)
const CACHE_MASK: usize = CACHE_SLOTS - 1;
/// 64 KiB of address space per thread, of which only the used pages exist. (4096 were too few for Unreal: its main thread calls
/// some thousand functions per frame, and two that share a place throw each other out, each time with a look into the 8 MiB table.)
const L1_SLOTS: usize = 4096; // (since the cells below: only functions with a C++ handler and odd entry points)
const L1_MASK: usize = L1_SLOTS - 1;
const CHUNK_SIZE: usize = 4 * 1024 * 1024; // 4 MiB W^X slabs

/// Counts up when the table is cleared (what the per-thread caches hold is stale then).
static GEN: AtomicU64 = AtomicU64::new(1);

pub struct ThreadL1 {
    gen: u64,
    entries: [(u64, usize); L1_SLOTS],
}

/// The memory comes zeroed from calloc (large: straight from the kernel, page by page as it is used): as a plain
/// thread-local value it would be built on the thread's stack first, and some of the game's stacks are small.
struct L1Box(*mut ThreadL1);
impl Drop for L1Box {
    fn drop(&mut self) {
        unsafe { libc::free(self.0 as *mut _) }
    }
}
thread_local! {
    static L1_CACHE: L1Box = L1Box(unsafe {
        let p = libc::calloc(1, core::mem::size_of::<ThreadL1>()) as *mut ThreadL1;
        if p.is_null() {
            std::process::abort();
        }
        (*p).gen = GEN.load(Ordering::Relaxed);
        p
    });
}

/// The program's code lies in these 3 GiB, functions at multiples of 16: one cell of 8 bytes for each such address, the
/// function's translated code or 0. (0 also for functions with a C++ handler: they need more than a plain call.) 1.5 GiB of
/// address space, of which only the pages in use exist.
pub const CODE_LO: u64 = 0x1_4000_0000;
pub const CODE_LEN: u64 = 0xC000_0000;
static CELLS: AtomicU64 = AtomicU64::new(0);

/// Address of the table of cells, 0 when there is none.
pub fn cells() -> usize {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        let p = unsafe {
            libc::mmap(
                ptr::null_mut(),
                (CODE_LEN / 2) as usize,
                libc::PROT_READ | libc::PROT_WRITE,
                libc::MAP_PRIVATE | libc::MAP_ANONYMOUS | libc::MAP_NORESERVE,
                -1,
                0,
            )
        };
        if p != libc::MAP_FAILED {
            CELLS.store(p as u64, Ordering::Release);
        }
    });
    CELLS.load(Ordering::Acquire) as usize
}

#[inline(always)]
pub fn cell_index(target: u64) -> Option<usize> {
    let o = target.wrapping_sub(CODE_LO);
    if o < CODE_LEN && o & 15 == 0 { Some((o >> 4) as usize) } else { None }
}

/// The plainly callable code for `target`, or 0. `table` is `cells()` (kept in `SeCpu`).
#[inline(always)]
pub unsafe fn cell_load(table: usize, target: u64) -> usize {
    match cell_index(target) {
        Some(i) if table != 0 => (*(table as *const AtomicU64).add(i)).load(Ordering::Relaxed) as usize,
        _ => 0,
    }
}

fn cell_store(target: u64, code: usize) {
    let t = cells();
    if let (Some(i), true) = (cell_index(target), t != 0) {
        unsafe { (*(t as *const AtomicU64).add(i)).store(code as u64, Ordering::Release) };
    }
}

struct Slot {
    target: AtomicU64,
    fn_ptr: AtomicPtr<u8>,
}

/// This thread's cache; the thread's `SeCpu` keeps the pointer, so a call needs no thread-local lookup.
#[inline(always)]
pub fn thread_l1() -> *const ThreadL1 {
    L1_CACHE.with(|b| b.0 as *const ThreadL1)
}

/// The compiled function for `target` if this thread called it before: its address, bit 0 set when it has a C++ handler.
/// 0 when the cache does not know it.
#[inline(always)]
pub unsafe fn l1_probe(l1: *const ThreadL1, target: u64) -> usize {
    if l1.is_null() || (*l1).gen != GEN.load(Ordering::Relaxed) {
        return 0;
    }
    let (k, raw) = *(*l1).entries.get_unchecked(CodeTable::l1_idx(target));
    if k == target { raw } else { 0 }
}

/// `raw` (from `find_raw`) is what this thread's cache holds for `target` from now on.
#[inline(always)]
pub unsafe fn l1_store(l1: *mut ThreadL1, target: u64, raw: usize) {
    if !l1.is_null() && (*l1).gen == GEN.load(Ordering::Relaxed) {
        *(*l1).entries.get_unchecked_mut(CodeTable::l1_idx(target)) = (target, raw);
    }
}

pub struct CodeTable {
    slots: Box<[Slot]>,
    fallback: Mutex<HashMap<u64, usize>>,
}

impl CodeTable {
    pub fn new() -> Self {
        let mut v = Vec::with_capacity(CACHE_SLOTS);
        for _ in 0..CACHE_SLOTS {
            v.push(Slot {
                target: AtomicU64::new(0),
                fn_ptr: AtomicPtr::new(ptr::null_mut()),
            });
        }
        Self {
            slots: v.into_boxed_slice(),
            fallback: Mutex::new(HashMap::new()),
        }
    }

    #[inline(always)]
    fn hash(target: u64) -> usize {
        ((target.wrapping_mul(0x9E37_79B9_7F4A_7C15)) >> 45) as usize & CACHE_MASK
    }

    #[inline(always)]
    fn l1_idx(target: u64) -> usize {
        (((target >> 4) ^ (target >> 14)) as usize) & L1_MASK
    }

    #[inline(always)]
    fn unpack(raw: usize) -> (SeNtFn64, bool) {
        let has_eh = (raw & 1) != 0;
        let func: SeNtFn64 = unsafe { core::mem::transmute(raw & !1usize) };
        (func, has_eh)
    }

    /// The function in the big table: its address with the C++ handler bit, 0 when it is not there. An acquire LOAD (`LDAR`)
    /// would wait here until every earlier store of the thread is out, and the translated code stores all the time; a
    /// load barrier after a plain load gives the same order and does not.
    #[inline(always)]
    pub fn find_raw(&self, target: u64) -> usize {
        let h = Self::hash(target);
        let slot0 = unsafe { self.slots.get_unchecked(h) };
        let k0 = slot0.target.load(Ordering::Relaxed);
        if k0 == target {
            let p = slot0.fn_ptr.load(Ordering::Relaxed) as usize;
            core::sync::atomic::fence(Ordering::Acquire);
            p
        } else if k0 == 0 {
            0
        } else {
            self.get_slow_raw(target, h).unwrap_or(0)
        }
    }

    #[inline(always)]
    pub fn get_tagged(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        let cur_gen = GEN.load(Ordering::Relaxed);
        let idx = Self::l1_idx(target);
        if let Some(hit) = L1_CACHE.with(|b| unsafe {
            let l1 = &mut *b.0;
            if l1.gen == cur_gen {
                let (k, raw) = *l1.entries.get_unchecked(idx);
                if k == target && raw != 0 {
                    return Some(Self::unpack(raw));
                }
            } else {
                l1.entries.fill((0, 0));
                l1.gen = cur_gen;
            }
            None
        }) {
            return Some(hit);
        }

        let h = Self::hash(target);
        let slot0 = unsafe { self.slots.get_unchecked(h) };
        let k0 = slot0.target.load(Ordering::Relaxed);
        let raw = if k0 == target {
            let p = slot0.fn_ptr.load(Ordering::Acquire) as usize;
            if p != 0 { p } else { return None; }
        } else if k0 == 0 {
            return None;
        } else {
            self.get_slow_raw(target, h)?
        };
        L1_CACHE.with(|b| unsafe {
            let l1 = &mut *b.0;
            *l1.entries.get_unchecked_mut(idx) = (target, raw);
        });
        Some(Self::unpack(raw))
    }

    #[cold]
    #[inline(never)]
    fn get_slow_raw(&self, target: u64, h: usize) -> Option<usize> {
        for probe in 1..8 {
            let slot = &self.slots[(h + probe) & CACHE_MASK];
            let k = slot.target.load(Ordering::Relaxed);
            if k == target {
                let p = slot.fn_ptr.load(Ordering::Acquire) as usize;
                if p != 0 {
                    return Some(p);
                }
            } else if k == 0 {
                return None;
            }
        }
        self.fallback.lock().unwrap().get(&target).copied()
    }

    pub fn insert_tagged(&self, target: u64, func: SeNtFn64, has_eh: bool) {
        let raw = (func as usize) | (has_eh as usize);
        cell_store(target, if has_eh { 0 } else { func as usize });
        let ptr_val = raw as *mut u8;
        let h = Self::hash(target);
        for probe in 0..8 {
            let slot = &self.slots[(h + probe) & CACHE_MASK];
            let cur = slot.target.load(Ordering::Relaxed);
            if cur == target {
                slot.fn_ptr.store(ptr_val, Ordering::Release);
                return;
            }
            if cur == 0
                && slot
                    .target
                    .compare_exchange(0, target, Ordering::AcqRel, Ordering::Relaxed)
                    .is_ok()
            {
                slot.fn_ptr.store(ptr_val, Ordering::Release);
                return;
            }
        }
        self.fallback.lock().unwrap().insert(target, raw);
    }

    /// The translations of the functions that start in `lo..hi` are forgotten: the next call translates them anew. Returns how
    /// many there were. (Their old code stays, a thread may be inside.)
    pub fn forget(&self, lo: u64, hi: u64) -> usize {
        let mut n = 0;
        for slot in self.slots.iter() {
            let t = slot.target.load(Ordering::Relaxed);
            if t >= lo && t < hi && !slot.fn_ptr.swap(ptr::null_mut(), Ordering::AcqRel).is_null() {
                cell_store(t, 0);
                n += 1;
            }
        }
        self.fallback.lock().unwrap().retain(|&t, _| {
            let gone = t >= lo && t < hi;
            if gone {
                cell_store(t, 0);
                n += 1;
            }
            !gone
        });
        GEN.fetch_add(1, Ordering::Release);
        n
    }

    pub fn clear(&self) {
        for slot in self.slots.iter() {
            slot.fn_ptr.store(ptr::null_mut(), Ordering::Release);
            slot.target.store(0, Ordering::Release);
        }
        self.fallback.lock().unwrap().clear();
        let t = CELLS.load(Ordering::Acquire);
        if t != 0 {
            unsafe { libc::madvise(t as *mut _, (CODE_LEN / 2) as usize, libc::MADV_DONTNEED) };
        }
        GEN.fetch_add(1, Ordering::Release);
    }

    /// Every compiled function as (host address, guest address), sorted: for the profiler, which looks up many at once.
    pub fn sorted_by_host(&self) -> Vec<(usize, u64)> {
        let mut v: Vec<(usize, u64)> = self
            .slots
            .iter()
            .map(|s| ((s.fn_ptr.load(Ordering::Relaxed) as usize) & !1usize, s.target.load(Ordering::Relaxed)))
            .filter(|e| e.0 != 0)
            .collect();
        v.sort_unstable();
        v
    }

    /// Lock-free reverse lookup (signal-handler safe): finds the compiled guest
    /// function VA whose native code address is closest <= `host_pc`.
    pub fn lookup_host_pc(&self, host_pc: usize) -> (u64, usize) {
        let mut best_va = 0u64;
        let mut best_off = usize::MAX;
        for slot in self.slots.iter() {
            let p = (slot.fn_ptr.load(Ordering::Relaxed) as usize) & !1usize;
            if p != 0 && host_pc >= p {
                let off = host_pc - p;
                if off < best_off && off < 0x100000 {
                    best_off = off;
                    best_va = slot.target.load(Ordering::Relaxed);
                }
            }
        }
        if best_va == 0 { (0, 0) } else { (best_va, best_off) }
    }
}

struct Slab {
    base: *mut u8,
    len: usize,
    used: usize,
}
unsafe impl Send for Slab {}

/// Strict W^X arena: switches current slab RW -> copy -> RX + icache flush.
/// Never maps a page PROT_WRITE|PROT_EXEC simultaneously (Android SELinux safe).
pub struct WxArena {
    slabs: Mutex<Vec<Slab>>,
    page_size: usize,
}

impl WxArena {
    pub fn new() -> Self {
        let ps = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
        let page_size = if ps > 0 { ps as usize } else { 4096 };
        Self {
            slabs: Mutex::new(Vec::new()),
            page_size,
        }
    }

    fn alloc_slab(&self, min_size: usize) -> Result<Slab, String> {
        let size = (min_size.max(CHUNK_SIZE) + self.page_size - 1) & !(self.page_size - 1);
        let p = unsafe {
            libc::mmap(
                ptr::null_mut(),
                size,
                libc::PROT_READ | libc::PROT_EXEC,
                libc::MAP_PRIVATE | libc::MAP_ANONYMOUS,
                -1,
                0,
            )
        };
        if p == libc::MAP_FAILED {
            return Err(format!("mmap W^X slab failed (size={size})"));
        }
        Ok(Slab {
            base: p as *mut u8,
            len: size,
            used: 0,
        })
    }

    /// Emit machine code bytes aligned to 16 bytes into an executable W^X page.
    pub fn emit(&self, code: &[u8]) -> Result<*const u8, String> {
        if code.is_empty() {
            return Err("empty machine code".into());
        }
        let mut slabs = self.slabs.lock().unwrap();
        let need = (code.len() + 15) & !15;
        let has_room = slabs
            .last()
            .map(|s| s.used + need <= s.len)
            .unwrap_or(false);
        if !has_room {
            let slab = self.alloc_slab(need)?;
            slabs.push(slab);
        }
        let slab = slabs.last_mut().unwrap();
        let start_off = slab.used;
        let end_off = start_off + need;
        let page_start = start_off & !(self.page_size - 1);
        let page_end = (end_off + self.page_size - 1) & !(self.page_size - 1);
        let prot_ptr = unsafe { slab.base.add(page_start) };
        let prot_len = page_end - page_start;

        // W^X transition: RX -> RW -> copy -> RX -> clear icache.
        if unsafe { libc::mprotect(prot_ptr as *mut _, prot_len, libc::PROT_READ | libc::PROT_WRITE) } != 0 {
            return Err("mprotect RW failed".into());
        }
        let dst = unsafe { slab.base.add(start_off) };
        unsafe {
            install_code(code, dst);
            // Pad remaining alignment bytes with safe traps/nops
            if need > code.len() {
                ptr::write_bytes(dst.add(code.len()), 0, need - code.len());
            }
        }
        if unsafe { libc::mprotect(prot_ptr as *mut _, prot_len, libc::PROT_READ | libc::PROT_EXEC) } != 0 {
            return Err("mprotect RX failed".into());
        }
        clear_icache(dst, code.len());
        slab.used = end_off;
        Ok(dst)
    }

    /// Batch-emit many compiled functions at startup (single RW -> RX mprotect per 4 MiB slab).
    /// Eliminates hundreds of thousands of mprotect syscalls when loading large AOT bundles.
    pub fn emit_batch(&self, slices: &[&[u8]]) -> Result<Vec<*const u8>, String> {
        let mut out = Vec::with_capacity(slices.len());
        if slices.is_empty() {
            return Ok(out);
        }
        let mut slabs = self.slabs.lock().unwrap();
        let mut idx = 0usize;
        while idx < slices.len() {
            let first_need = (slices[idx].len() + 15) & !15;
            if first_need == 0 {
                return Err("empty machine code in batch".into());
            }
            let has_room = slabs
                .last()
                .map(|s| s.used + first_need <= s.len)
                .unwrap_or(false);
            if !has_room {
                let slab = self.alloc_slab(first_need)?;
                slabs.push(slab);
            }
            let slab = slabs.last_mut().unwrap();
            let batch_start = slab.used;
            let mut cursor = batch_start;
            let mut end_idx = idx;
            while end_idx < slices.len() {
                let need = (slices[end_idx].len() + 15) & !15;
                if need == 0 || cursor + need > slab.len {
                    break;
                }
                cursor += need;
                end_idx += 1;
            }
            let page_start = batch_start & !(self.page_size - 1);
            let page_end = (cursor + self.page_size - 1) & !(self.page_size - 1);
            let prot_ptr = unsafe { slab.base.add(page_start) };
            let prot_len = page_end - page_start;
            if unsafe { libc::mprotect(prot_ptr as *mut _, prot_len, libc::PROT_READ | libc::PROT_WRITE) } != 0 {
                return Err("batch mprotect RW failed".into());
            }
            let mut off = batch_start;
            for code in &slices[idx..end_idx] {
                let need = (code.len() + 15) & !15;
                let dst = unsafe { slab.base.add(off) };
                unsafe {
                    install_code(code, dst);
                    if need > code.len() {
                        ptr::write_bytes(dst.add(code.len()), 0, need - code.len());
                    }
                }
                out.push(dst as *const u8);
                off += need;
            }
            if unsafe { libc::mprotect(prot_ptr as *mut _, prot_len, libc::PROT_READ | libc::PROT_EXEC) } != 0 {
                return Err("batch mprotect RX failed".into());
            }
            clear_icache(unsafe { slab.base.add(batch_start) }, cursor - batch_start);
            slab.used = cursor;
            idx = end_idx;
        }
        Ok(out)
    }

    /// Many functions, one after the other in memory of their own (no page of running code is touched, unlike `emit_batch`).
    pub fn emit_apart(&self, slices: &[Vec<u8>]) -> Result<Vec<*const u8>, String> {
        let need: usize = slices.iter().map(|c| (c.len() + 15) & !15).sum();
        if need == 0 {
            return Ok(Vec::new());
        }
        let size = (need + self.page_size - 1) & !(self.page_size - 1);
        let p = unsafe {
            libc::mmap(ptr::null_mut(), size, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_PRIVATE | libc::MAP_ANONYMOUS, -1, 0)
        };
        if p == libc::MAP_FAILED {
            return Err("mmap failed".into());
        }
        let base = p as *mut u8;
        let mut out = Vec::with_capacity(slices.len());
        let mut off = 0;
        for c in slices {
            unsafe { install_code(c, base.add(off)) };
            out.push(unsafe { base.add(off) } as *const u8);
            off += (c.len() + 15) & !15;
        }
        if unsafe { libc::mprotect(p, size, libc::PROT_READ | libc::PROT_EXEC) } != 0 {
            unsafe { libc::munmap(p, size) };
            return Err("mprotect RX failed".into());
        }
        clear_icache(base, need);
        Ok(out)
    }

    /// Concurrent-safe W^X emit for multi-threaded Unity runtime: always starts on an
    /// unused page so no live thread executing earlier code can ever hit an RW transition.
    pub fn emit_live(&self, code: &[u8]) -> Result<*const u8, String> {
        Ok(self.emit_live_many(&[code])?[0])
    }

    /// The same for some functions together: one behind the other on pages that no code uses yet.
    pub fn emit_live_many(&self, codes: &[&[u8]]) -> Result<Vec<*const u8>, String> {
        let used: usize = codes.iter().map(|c| (c.len() + 15) & !15).sum();
        if codes.iter().any(|c| c.is_empty()) || used == 0 {
            return Err("empty machine code".into());
        }
        let mut slabs = self.slabs.lock().unwrap();
        let need = (used + self.page_size - 1) & !(self.page_size - 1);
        let can_fit = slabs
            .last()
            .map(|s| {
                let aligned = (s.used + self.page_size - 1) & !(self.page_size - 1);
                aligned + need <= s.len
            })
            .unwrap_or(false);
        if !can_fit {
            let slab = self.alloc_slab(need)?;
            slabs.push(slab);
        }
        let slab = slabs.last_mut().unwrap();
        let start_off = (slab.used + self.page_size - 1) & !(self.page_size - 1);
        let dst = unsafe { slab.base.add(start_off) };
        if unsafe { libc::mprotect(dst as *mut _, need, libc::PROT_READ | libc::PROT_WRITE) } != 0 {
            return Err("mprotect RW failed".into());
        }
        // (The pages are fresh from the kernel: what is between the functions is zero.)
        let mut out = Vec::with_capacity(codes.len());
        let mut off = 0;
        for c in codes {
            unsafe { install_code(c, dst.add(off)) };
            out.push(unsafe { dst.add(off) } as *const u8);
            off += (c.len() + 15) & !15;
        }
        if unsafe { libc::mprotect(dst as *mut _, need, libc::PROT_READ | libc::PROT_EXEC) } != 0 {
            return Err("mprotect RX failed".into());
        }
        clear_icache(dst, used);
        slab.used = start_off + need;
        Ok(out)
    }
}

/// ARM64: x86 loads are translated to `LDAR`, which also waits for every earlier `STLR` to finish. x86 does not ask for that
/// (a load may pass an older store to another address). `LDAPR` (FEAT_LRCPC, every core since Cortex-A75) is exactly the
/// x86 rule, takes the same operands and has the same length, so it is put in while the code is copied to its place; the
/// code cache on disk keeps `LDAR` and stays valid. Locked instructions are single `...AL` atomics (FEAT_LSE), which order
/// everything around them; without FEAT_LSE nothing is changed. `SE64_JIT_LDAPR=0` turns it off.
fn use_ldapr() -> bool {
    static ON: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *ON.get_or_init(|| {
        #[cfg(target_arch = "aarch64")]
        {
            let hw = unsafe { libc::getauxval(libc::AT_HWCAP) };
            let on = hw & (1 << 8) != 0 && hw & (1 << 15) != 0 && std::env::var("SE64_JIT_LDAPR").map_or(true, |v| v != "0");
            eprintln!("[jit] loads: {}", if on { "LDAPR" } else { "LDAR" });
            on
        }
        #[cfg(not(target_arch = "aarch64"))]
        {
            false
        }
    })
}

/// `LDAR{B,H,,} Rt, [Rn]` -> `LDAPR{B,H,,} Rt, [Rn]`; any other word unchanged.
#[inline]
pub fn ldar_to_ldapr(w: u32) -> u32 {
    if w & 0x3FFF_FC00 == 0x08DF_FC00 { (w & 0xC000_0000) | 0x38BF_C000 | (w & 0x3FF) } else { w }
}

unsafe fn install_code(code: &[u8], dst: *mut u8) {
    ptr::copy_nonoverlapping(code.as_ptr(), dst, code.len());
    if use_ldapr() {
        let w = dst as *mut u32;
        for i in 0..code.len() / 4 {
            let v = w.add(i).read();
            let n = ldar_to_ldapr(v);
            if n != v {
                w.add(i).write(n);
            }
        }
    }
}

#[inline]
fn clear_icache(start: *const u8, len: usize) {
    #[cfg(target_arch = "aarch64")]
    unsafe {
        // Explicit ARMv8 D-cache clean to PoU + I-cache invalidate to PoU.
        // Works on all Android ARM64 kernels without needing libgcc __clear_cache.
        let mut ctr: u64;
        core::arch::asm!("mrs {}, ctr_el0", out(reg) ctr, options(nomem, nostack, preserves_flags));
        let dline = 4usize << ((ctr >> 16) & 0xf);
        let iline = 4usize << (ctr & 0xf);
        let s = start as usize;
        let e = s + len;
        let mut p = s & !(dline - 1);
        while p < e {
            core::arch::asm!("dc cvau, {}", in(reg) p, options(nostack, preserves_flags));
            p += dline;
        }
        core::arch::asm!("dsb ish", options(nostack, preserves_flags));
        let mut q = s & !(iline - 1);
        while q < e {
            core::arch::asm!("ic ivau, {}", in(reg) q, options(nostack, preserves_flags));
            q += iline;
        }
        core::arch::asm!("dsb ish; isb", options(nostack, preserves_flags));
    }
    #[cfg(not(target_arch = "aarch64"))]
    {
        let _ = (start, len);
    }
}
