//! Ahead of time: every function of the program is translated once, before the game starts, into a file of its own
//! (`<cache_dir>/ahead-...bin`). While playing, a function that is called for the first time is read from there (some
//! hundredths of a millisecond) instead of being translated (a millisecond, for the largest ones 400).
//!
//! The code stays on disk until it is wanted: most of it never is, and in memory it would take hundreds of megabytes.
//!
//! File: the header and the records of the cache (`cache.rs`), but with a checksum in the upper 24 bits of the flags; a
//! record without code stands for a function that can't be translated. When all are done, the list `(va, offset)` sorted by
//! address, and at the very end its place. Without that end the work was interrupted and goes on with what is missing.

use crate::cache::{CACHE_MAGIC, CACHE_VERSION, FLAG_EH, RECORD_MAGIC};
use crate::decoder::{decode_function, DecodedFunction, MappedPe};
use crate::lower::CompiledCode;
use crate::memory::CACHE_HELPER_COUNT;
use iced_x86::{FlowControl, Mnemonic, OpKind};
use std::collections::HashSet;
use std::fs::{self, File, OpenOptions};
use std::io::{BufReader, Read, Write};
use std::os::unix::fs::FileExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
use std::sync::Mutex;

const END_MAGIC: &[u8; 8] = b"WDAHEAD1";
/// What is read at once: the function that is wanted and the whole ones behind it, its neighbours in the program.
const WINDOW: usize = 16 * 1024;
const MAX_CODE: usize = 4 * 1024 * 1024;
const MAX_THREADS: usize = 16;

/// How far the work is (read by the loading screen from another thread).
#[derive(Default)]
pub struct Progress {
    pub total: AtomicU64,
    pub done: AtomicU64,
}

pub struct Ahead {
    path: PathBuf,
    file: File,
    /// `(va, offset of the record)`, sorted.
    index: Vec<(u64, u64)>,
    /// Functions that can't be translated.
    without: Vec<u64>,
    /// Where the next record goes.
    end: u64,
    pub complete: bool,
}

pub struct Found {
    pub va: u64,
    pub has_eh: bool,
    pub code: CompiledCode,
}

fn u32_at(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes(b[o..o + 4].try_into().unwrap())
}
fn u64_at(b: &[u8], o: usize) -> u64 {
    u64::from_le_bytes(b[o..o + 8].try_into().unwrap())
}

/// Of the whole record but the checksum itself: the address must be right as well as the code.
fn checksum(h: &[u8], body: &[u8]) -> u32 {
    let mix = |h: u64, w: u64| (h ^ w).wrapping_mul(0x0000_0100_0000_01b3).rotate_left(23);
    let mut x = mix(mix(0xcbf2_9ce4_8422_2325, u64_at(h, 4)), u64_at(h, 16));
    x = mix(x, (u32_at(h, 12) & 0xFF) as u64);
    let mut c = body.chunks_exact(8);
    for w in &mut c {
        x = mix(x, u64::from_le_bytes(w.try_into().unwrap()));
    }
    for &b in c.remainder() {
        x = mix(x, b as u64);
    }
    x = mix(x, x >> 32);
    ((x ^ x >> 29) as u32) << 8
}

fn header(pe_size: u64) -> [u8; 24] {
    let mut h = [0u8; 24];
    h[0..8].copy_from_slice(CACHE_MAGIC);
    h[8..12].copy_from_slice(&CACHE_VERSION.to_le_bytes());
    h[12..16].copy_from_slice(&(CACHE_HELPER_COUNT as u32).to_le_bytes());
    h[16..24].copy_from_slice(&pe_size.to_le_bytes());
    h
}

fn put_record(out: &mut Vec<u8>, va: u64, has_eh: bool, code: Option<&CompiledCode>) {
    let at = out.len();
    out.extend_from_slice(&[0u8; 24]);
    if let Some(c) = code {
        for &(off, id) in &c.relocs {
            out.extend_from_slice(&off.to_le_bytes());
            out.extend_from_slice(&id.to_le_bytes());
            out.extend_from_slice(&0u16.to_le_bytes());
        }
        out.extend_from_slice(&c.bytes);
    }
    let (h, body) = out[at..].split_at_mut(24);
    h[0..4].copy_from_slice(&RECORD_MAGIC.to_le_bytes());
    h[4..12].copy_from_slice(&va.to_le_bytes());
    h[12..16].copy_from_slice(&if has_eh { FLAG_EH } else { 0 }.to_le_bytes());
    h[16..20].copy_from_slice(&code.map_or(0, |c| c.bytes.len() as u32).to_le_bytes());
    h[20..24].copy_from_slice(&code.map_or(0, |c| c.relocs.len() as u32).to_le_bytes());
    let flags = u32_at(h, 12) | checksum(h, body);
    h[12..16].copy_from_slice(&flags.to_le_bytes());
}

/// Length of the record's body, when `h` is the head of one.
fn body_len(h: &[u8]) -> Option<usize> {
    if h.len() < 24 || u32_at(h, 0) != RECORD_MAGIC {
        return None;
    }
    let (code, relocs) = (u32_at(h, 16) as usize, u32_at(h, 20) as usize);
    if code > MAX_CODE || relocs > 65536 { None } else { Some(relocs * 8 + code) }
}

/// The record at the start of `b`, when all of it is there and intact.
fn parse(b: &[u8]) -> Option<(Found, usize)> {
    let len = body_len(b)?;
    let body = b.get(24..24 + len)?;
    let flags = u32_at(b, 12);
    if checksum(&b[..24], body) != flags & 0xFFFF_FF00 {
        return None;
    }
    let n = u32_at(b, 20) as usize;
    let relocs = (0..n).map(|i| (u32_at(body, i * 8), u16::from_le_bytes([body[i * 8 + 4], body[i * 8 + 5]]))).collect();
    let code = CompiledCode { bytes: body[n * 8..].to_vec(), relocs };
    Some((Found { va: u64_at(b, 4), has_eh: flags & FLAG_EH != 0, code }, 24 + len))
}

impl Ahead {
    /// `tag`: everything that makes the code different (processor, options, program). Files with another tag go away.
    pub fn open(dir: &Path, tag: &str, pe_size: u64) -> Option<Ahead> {
        fs::create_dir_all(dir).ok()?;
        let name = format!("ahead-v{CACHE_VERSION}-{tag}.bin");
        for e in fs::read_dir(dir).ok()?.flatten() {
            if e.file_name().to_str().is_some_and(|s| s.starts_with("ahead-") && !s.starts_with(&name)) {
                let _ = fs::remove_file(e.path());
            }
        }
        let path = dir.join(name);
        let file = OpenOptions::new().read(true).write(true).create(true).truncate(false).open(&path).ok()?;
        let len = file.metadata().ok()?.len();
        let mut a = Ahead { path, file, index: Vec::new(), without: Vec::new(), end: 24, complete: false };
        let mut h = [0u8; 24];
        if a.file.read_exact_at(&mut h, 0).is_err() || h != header(pe_size) {
            a.file.set_len(0).ok()?;
            a.file.write_all_at(&header(pe_size), 0).ok()?;
            return Some(a);
        }
        if !a.read_index(len) {
            a.scan(len);
            a.after_a_crash();
        }
        Some(a)
    }

    fn read_index(&mut self, len: u64) -> bool {
        let mut t = [0u8; 24];
        if len < 48 || self.file.read_exact_at(&mut t, len - 24).is_err() || &t[0..8] != END_MAGIC {
            return false;
        }
        let (n, at) = (u64_at(&t, 8), u64_at(&t, 16));
        if n > 1 << 24 || at < 24 || at + n * 16 + 24 != len {
            return false;
        }
        let mut b = vec![0u8; n as usize * 16];
        if self.file.read_exact_at(&mut b, at).is_err() {
            return false;
        }
        self.index = b.chunks_exact(16).map(|e| (u64_at(e, 0), u64_at(e, 8))).collect();
        self.end = at;
        self.complete = self.index.windows(2).all(|w| w[0].0 < w[1].0);
        self.complete
    }

    /// What an interrupted run left: its records, up to the first broken one.
    fn scan(&mut self, len: u64) {
        self.index.clear();
        self.end = 24;
        let Ok(f) = self.file.try_clone() else { return };
        let mut f = BufReader::with_capacity(1 << 20, f);
        let mut h = [0u8; 24];
        use std::io::{Seek, SeekFrom};
        if f.seek(SeekFrom::Start(24)).is_err() {
            return;
        }
        while f.read_exact(&mut h).is_ok() {
            let Some(body) = body_len(&h) else { break };
            let next = self.end + 24 + body as u64;
            if next > len || f.seek_relative(body as i64).is_err() {
                break;
            }
            if u32_at(&h, 16) == 0 { self.without.push(u64_at(&h, 4)) } else { self.index.push((u64_at(&h, 4), self.end)) }
            self.end = next;
        }
        let _ = self.file.set_len(self.end);
        self.index.sort_unstable();
        self.index.dedup_by_key(|e| e.0);
    }

    fn trying_path(&self) -> PathBuf {
        self.path.with_extension("bin.trying")
    }

    /// The run before ended in the middle. Was it one of the functions it worked on? They are left out from now on (and
    /// translated when the game calls them, as always).
    fn after_a_crash(&mut self) {
        let Ok(b) = fs::read(self.trying_path()) else { return };
        let mut out = Vec::new();
        for va in b.chunks_exact(8).map(|c| u64_at(c, 0)).filter(|&v| v != 0) {
            put_record(&mut out, va, false, None);
            self.without.push(va);
        }
        if self.file.write_all_at(&out, self.end).is_ok() {
            self.end += out.len() as u64;
        }
        let _ = fs::remove_file(self.trying_path());
    }

    pub fn len(&self) -> usize {
        self.index.len()
    }

    pub fn is_empty(&self) -> bool {
        self.index.is_empty()
    }

    pub fn bytes(&self) -> u64 {
        self.end
    }

    pub fn has(&self, va: u64) -> bool {
        self.index.binary_search_by_key(&va, |e| e.0).is_ok()
    }

    /// The translation of `va`, first in the list, and of the functions behind it in the file. Empty when it isn't there.
    pub fn read(&self, va: u64) -> Vec<Found> {
        let mut out = Vec::new();
        let Ok(i) = self.index.binary_search_by_key(&va, |e| e.0) else { return out };
        let at = self.index[i].1;
        let mut b = vec![0u8; WINDOW];
        let mut have = 0;
        loop {
            while have < b.len() {
                match self.file.read_at(&mut b[have..], at + have as u64) {
                    Ok(0) => break,
                    Ok(n) => have += n,
                    Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
                    Err(_) => return out,
                }
            }
            match body_len(&b[..have]) {
                Some(n) if 24 + n > b.len() => b.resize(24 + n, 0), // larger than the window
                _ => break,
            }
        }
        let mut p = 0;
        while let Some((f, n)) = parse(&b[p..have]) {
            if out.is_empty() && f.va != va {
                break;
            }
            p += n;
            if !f.code.bytes.is_empty() {
                out.push(f);
            }
        }
        out
    }

    /// Translates everything that `known` doesn't have and the file doesn't either. Returns how many were made.
    pub fn build(
        &mut self,
        pe: &MappedPe,
        entry: u64,
        threads: usize,
        known: &(dyn Fn(u64) -> bool + Sync),
        translate: &(dyn Fn(&DecodedFunction) -> Result<CompiledCode, String> + Sync),
        progress: &Progress,
    ) -> std::io::Result<usize> {
        let threads = threads.clamp(1, MAX_THREADS);
        let trying = Trying::new(&self.trying_path());
        let mut seen: HashSet<u64> = HashSet::new();
        let mut wave = starts(pe, entry);
        let made = AtomicUsize::new(0);
        let without: HashSet<u64> = self.without.iter().copied().collect();
        while !wave.is_empty() {
            seen.extend(wave.iter().copied());
            let missing = |va: u64| !known(va) && !self.has(va) && !without.contains(&va);
            let todo = wave.iter().filter(|&&v| missing(v)).count();
            progress.total.fetch_add(todo as u64, Ordering::Relaxed);
            eprintln!("[ahead] {} functions, {todo} of them to translate", wave.len());
            let next = AtomicUsize::new(0);
            let found: Mutex<HashSet<u64>> = Mutex::new(HashSet::new());
            let sink: Mutex<(u64, Vec<(u64, u64)>, Option<std::io::Error>)> = Mutex::new((self.end, Vec::new(), None));
            const N: usize = 48;
            std::thread::scope(|s| {
                for t in 0..threads {
                    let (next, found, sink, wave, trying, missing, made, file) =
                        (&next, &found, &sink, &wave, &trying, &missing, &made, &self.file);
                    let work = move || {
                        on_every_core();
                        let mut more = Vec::new();
                        loop {
                            let i = next.fetch_add(N, Ordering::Relaxed);
                            if i >= wave.len() {
                                break;
                            }
                            let mut out = Vec::new();
                            let mut at = Vec::new();
                            for &va in &wave[i..(i + N).min(wave.len())] {
                                let want = missing(va);
                                if want {
                                    trying.set(t, va);
                                }
                                if let Ok(d) = decode_function(pe, va, 0) {
                                    calls_of(pe, &d, &mut more);
                                    if want {
                                        let c = translate(&d).ok().filter(|c| !c.bytes.is_empty() && c.bytes.len() <= MAX_CODE);
                                        if c.is_some() {
                                            at.push((va, out.len() as u64));
                                        }
                                        put_record(&mut out, va, pe.is_eh_entry(va), c.as_ref());
                                    }
                                }
                                if want {
                                    trying.set(t, 0);
                                    progress.done.fetch_add(1, Ordering::Relaxed);
                                }
                            }
                            if out.is_empty() {
                                continue;
                            }
                            let mut g = sink.lock().unwrap();
                            if g.2.is_some() {
                                break;
                            }
                            let end = g.0;
                            if let Err(e) = file.write_all_at(&out, end) {
                                g.2 = Some(e); // the disk is full: what is there stays, the rest is done while playing
                                break;
                            }
                            g.0 += out.len() as u64;
                            made.fetch_add(at.len(), Ordering::Relaxed);
                            g.1.extend(at.into_iter().map(|(va, o)| (va, end + o)));
                        }
                        found.lock().unwrap().extend(more);
                    };
                    let _ = std::thread::Builder::new().stack_size(16 << 20).spawn_scoped(s, work);
                }
            });
            let (end, new, err) = sink.into_inner().unwrap();
            self.end = end;
            self.index.extend(new);
            self.index.sort_unstable();
            self.index.dedup_by_key(|e| e.0);
            if let Some(e) = err {
                return Err(e);
            }
            wave = found.into_inner().unwrap().into_iter().filter(|v| !seen.contains(v)).collect();
            wave.sort_unstable();
        }
        let mut t = Vec::with_capacity(self.index.len() * 16 + 24);
        for &(va, off) in &self.index {
            t.extend_from_slice(&va.to_le_bytes());
            t.extend_from_slice(&off.to_le_bytes());
        }
        t.extend_from_slice(END_MAGIC);
        t.extend_from_slice(&(self.index.len() as u64).to_le_bytes());
        t.extend_from_slice(&self.end.to_le_bytes());
        self.file.sync_data()?; // the end is only written when all before it is really there
        self.file.set_len(self.end)?;
        self.file.write_all_at(&t, self.end)?;
        self.file.flush()?;
        self.complete = true;
        drop(trying);
        let _ = fs::remove_file(self.trying_path());
        Ok(made.into_inner())
    }
}

/// The function each thread works on, in memory that the kernel keeps when the app dies (see `after_a_crash`).
struct Trying(*mut AtomicU64);
unsafe impl Sync for Trying {}
unsafe impl Send for Trying {}
const TRYING_LEN: usize = MAX_THREADS * 8;

impl Trying {
    fn new(path: &Path) -> Trying {
        use std::os::fd::AsRawFd;
        let none = Trying(core::ptr::null_mut());
        let Ok(f) = OpenOptions::new().read(true).write(true).create(true).truncate(true).open(path) else { return none };
        if f.set_len(TRYING_LEN as u64).is_err() {
            return none;
        }
        let p = unsafe {
            libc::mmap(core::ptr::null_mut(), TRYING_LEN, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_SHARED, f.as_raw_fd(), 0)
        };
        if p == libc::MAP_FAILED { none } else { Trying(p as *mut AtomicU64) }
    }
    fn set(&self, thread: usize, va: u64) {
        if !self.0.is_null() && thread < MAX_THREADS {
            unsafe { (*self.0.add(thread)).store(va, Ordering::Relaxed) };
        }
    }
}
impl Drop for Trying {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe { libc::munmap(self.0 as *mut _, TRYING_LEN) };
        }
    }
}

/// (The thread that starts the game may be tied to one core, and so would its threads be.)
pub fn on_every_core() {
    unsafe {
        let all = [0xFFu8; 128];
        libc::sched_setaffinity(0, all.len(), all.as_ptr() as *const _);
    }
}

/// The functions that the program itself names: all in `.pdata`, and all that a pointer in its data leads to (virtual
/// functions, callbacks: the loader has a list of all pointers, for when it moves the program).
pub fn starts(pe: &MappedPe, entry: u64) -> Vec<u64> {
    let mut v: Vec<u64> = pe.pdata.iter().map(|r| r.0).chain(core::iter::once(entry)).filter(|&t| pe.contains_code(t)).collect();
    v.extend(pointers(pe).into_iter().filter(|&t| pe.contains_code(t) && pe.pdata_range_for(t).is_none_or(|r| r.0 == t)));
    v.sort_unstable();
    v.dedup();
    v
}

fn pointers(pe: &MappedPe) -> Vec<u64> {
    let mut out = Vec::new();
    let Some(b) = pe.slice_from(pe.base, pe.size) else { return out };
    if b.len() < 0x40 {
        return out;
    }
    let opt = u32_at(b, 0x3c) as usize + 24;
    if opt + 112 + 48 > b.len() {
        return out;
    }
    let (rva, size) = (u32_at(b, opt + 112 + 40) as usize, u32_at(b, opt + 112 + 44) as usize);
    if rva == 0 || rva.saturating_add(size) > b.len() {
        return out;
    }
    let (mut p, end) = (rva, rva + size);
    while p + 8 <= end {
        let (page, len) = (u32_at(b, p) as usize, u32_at(b, p + 4) as usize);
        if len < 8 || p + len > end {
            break;
        }
        for k in (8..len - 1).step_by(2) {
            let e = u16::from_le_bytes([b[p + k], b[p + k + 1]]);
            let at = page + (e & 0xFFF) as usize;
            if e >> 12 == 10 && at + 8 <= b.len() {
                out.push(u64_at(b, at));
            }
        }
        p += len;
    }
    out
}

/// Where a function leads to: its calls, its jumps out, addresses of functions it takes. When it was too long for one
/// translation, also where the rest of itself begins, but only if that is few places: each is a long translation of its own,
/// and a function with a thousand of them would take minutes. (Those are translated when the game comes there, as always.)
fn calls_of(pe: &MappedPe, d: &DecodedFunction, out: &mut Vec<u64>) {
    let cut = d.instructions.len() >= 6000;
    let mut rest: Vec<u64> = Vec::new();
    let mut add = |t: u64| {
        if pe.contains_code(t) && !d.instructions.contains_key(&t) {
            // (In the middle of a function that has a range: only a piece of a long one can lead there.)
            match pe.pdata_range_for(t) {
                Some(r) if r.0 != t => rest.push(t),
                _ => out.push(t),
            }
        }
    };
    for ins in d.instructions.values() {
        if ins.op_count() >= 1 && matches!(ins.op0_kind(), OpKind::NearBranch64 | OpKind::NearBranch32 | OpKind::NearBranch16) {
            add(ins.near_branch_target());
        } else if ins.mnemonic() == Mnemonic::Lea && ins.is_ip_rel_memory_operand() {
            let t = ins.ip_rel_memory_address();
            if t & 15 == 0 && pe.pdata_range_for(t).is_none() {
                add(t);
            }
        }
        let goes_on = matches!(
            ins.flow_control(),
            FlowControl::Next | FlowControl::Call | FlowControl::IndirectCall | FlowControl::ConditionalBranch
        );
        if cut && goes_on && ins.next_ip() < d.bound_hi {
            add(ins.next_ip());
        }
    }
    rest.sort_unstable();
    rest.dedup();
    if !cut || rest.len() <= 3 {
        out.append(&mut rest);
    }
    if out.len() > 1 << 16 {
        out.sort_unstable();
        out.dedup();
    }
}

/// Bytes that are free where `dir` is.
pub fn free_space(dir: &Path) -> u64 {
    use std::os::unix::ffi::OsStrExt;
    let Ok(c) = std::ffi::CString::new(dir.as_os_str().as_bytes()) else { return 0 };
    unsafe {
        let mut s: libc::statvfs = core::mem::zeroed();
        if libc::statvfs(c.as_ptr(), &mut s) != 0 { 0 } else { s.f_bavail as u64 * s.f_frsize as u64 }
    }
}
