// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

// Loose paths, engine thread only. The save worker uses direct file I/O.
// A cache failure must cost at most another directory walk, never a false miss.
use super::{free, malloc, q_strlcpy, MAX_OSPATH, MAX_QPATH};
use crate::lookup_batch::FS_LookupBatchGeneration;
use core::ffi::{c_char, c_int, c_void, CStr};
use core::mem::size_of;
use core::ptr::{self, null_mut};

const BUCKETS: usize = 256;
const MAX_DIRS: usize = 4096;
const MAX_BYTES: usize = 16 * 1024 * 1024;

type Stamp = [i64; 6]; // device, inode, mtime sec/ns, ctime sec/ns
extern "C" {
    fn QuakeFS_Clock() -> i64;
    fn QuakeFS_DirStat(path: *const c_char, stamp: *mut i64) -> c_int;
    fn QuakeFS_OpenDir(path: *const c_char) -> *mut c_void;
    fn QuakeFS_ReadName(dir: *mut c_void, error: *mut c_int) -> *const c_char;
    fn QuakeFS_CloseDir(dir: *mut c_void);
    fn calloc(n: usize, size: usize) -> *mut c_void;
    fn realloc(p: *mut c_void, size: usize) -> *mut c_void;
}

struct Directory(*mut c_void);
impl Drop for Directory {
    fn drop(&mut self) {
        unsafe { QuakeFS_CloseDir(self.0) }
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Absent,
    Unkept,
    Fresh,
    Settled,
}

struct Listing {
    next: *mut Listing,
    stamp: Stamp,
    bytes: usize,
    generation: u32,
    kind: Kind,
    twins: bool,
    names: *mut u8,
    slots: *mut u32,
    mask: usize,
    // The allocation ends with the NUL-terminated directory path.
}

static mut TABLE: [*mut Listing; BUCKETS] = [null_mut(); BUCKETS];
static mut COUNT: usize = 0;
static mut BYTES: usize = 0;
static mut CLOCK: i64 = 0;

fn hash(bytes: &[u8], fold: bool) -> usize {
    bytes.iter().fold(2166136261u32, |h, &b| {
        let b = if fold { b.to_ascii_lowercase() } else { b };
        (h ^ b as u32).wrapping_mul(16777619)
    }) as usize
}

unsafe fn allocate(path: &CStr, generation: u32, kind: Kind) -> *mut Listing {
    let bytes = size_of::<Listing>() + path.to_bytes_with_nul().len();
    let d = malloc(bytes).cast::<Listing>();
    if !d.is_null() {
        d.write(Listing {
            next: null_mut(),
            stamp: [0; 6],
            bytes,
            generation,
            kind,
            twins: false,
            names: null_mut(),
            slots: null_mut(),
            mask: 0,
        });
        ptr::copy_nonoverlapping(
            path.as_ptr(),
            d.add(1).cast(),
            path.to_bytes_with_nul().len(),
        );
    }
    d
}

unsafe fn release(d: *mut Listing) {
    free((*d).slots.cast());
    free((*d).names.cast());
    free(d.cast());
}

unsafe fn remove(link: *mut *mut Listing) {
    let d = *link;
    *link = (*d).next;
    COUNT -= 1;
    BYTES -= (*d).bytes;
    release(d);
}

pub(super) unsafe fn flush() {
    for i in 0..BUCKETS {
        while !TABLE[i].is_null() {
            remove(&raw mut TABLE[i]);
        }
    }
}

unsafe fn insert(bucket: usize, d: *mut Listing) {
    if COUNT == MAX_DIRS || BYTES + (*d).bytes > MAX_BYTES {
        flush();
    }
    (*d).next = TABLE[bucket];
    TABLE[bucket] = d;
    COUNT += 1;
    BYTES += (*d).bytes;
}

unsafe fn remember(bucket: usize, path: &CStr, generation: u32, kind: Kind) {
    if generation != 0 {
        let d = allocate(path, generation, kind);
        if !d.is_null() {
            insert(bucket, d);
        }
    }
}

// Each nonzero slot is one plus a byte offset. The table is at most half
// full. Keep the first spelling readdir returned, including for case twins.
unsafe fn slot(d: &Listing, name: &[u8]) -> *mut u32 {
    let mut h = hash(name, true) & d.mask;
    loop {
        let p = d.slots.add(h);
        if *p == 0 || spelling(d, *p).eq_ignore_ascii_case(name) {
            return p;
        }
        h = (h + 1) & d.mask;
    }
}

unsafe fn spelling(d: &Listing, index: u32) -> &[u8] {
    CStr::from_ptr(d.names.add(index as usize - 1).cast()).to_bytes()
}

// Build the hash in a second pass over the packed names. This needs no
// temporary array of offsets, and no pointers survive a realloc.
unsafe fn read(d: &mut Listing, path: &CStr) -> Option<bool> {
    let dir = QuakeFS_OpenDir(path.as_ptr());
    if dir.is_null() {
        return None;
    }
    let dir = Directory(dir);
    let (mut cap, mut used, mut n) = (0usize, 0usize, 0usize);
    let mut error = 0;
    loop {
        let name = QuakeFS_ReadName(dir.0, &mut error);
        if name.is_null() {
            break;
        }
        let bytes = CStr::from_ptr(name).to_bytes_with_nul();
        let end = used.checked_add(bytes.len())?;
        if end > cap {
            cap = end.max(4096).checked_next_power_of_two()?;
            if cap > i32::MAX as usize {
                return None;
            }
            let p = realloc(d.names.cast(), cap);
            if p.is_null() {
                return None;
            }
            d.names = p.cast();
        }
        ptr::copy_nonoverlapping(bytes.as_ptr(), d.names.add(used), bytes.len());
        used = end;
        n += 1;
    }
    drop(dir);
    let count = (n * 2).max(16).checked_next_power_of_two()?;
    d.slots = calloc(count, size_of::<u32>()).cast();
    if d.slots.is_null() {
        return None;
    }
    d.mask = count - 1;
    if used > 0 && used < cap {
        let p = realloc(d.names.cast(), used);
        if !p.is_null() {
            d.names = p.cast();
            cap = used;
        }
    }
    d.bytes += cap + count * size_of::<u32>();
    let mut pos = 0;
    while pos < used {
        let name = spelling(d, pos as u32 + 1);
        let p = slot(d, name);
        let len = name.len();
        if *p == 0 {
            *p = pos as u32 + 1;
        } else {
            d.twins = true;
        }
        pos += len + 1;
    }
    // An interrupted readdir can answer one ordinary walk from its prefix,
    // but never proves absence and must not poison the next lookup.
    Some(error == 0)
}

enum Lookup {
    Missing,
    Unknown,
    Cached(*mut Listing),
    Once(*mut Listing),
}

unsafe fn lookup(path: &CStr, proof: bool) -> Lookup {
    let gen = FS_LookupBatchGeneration();
    let bucket = hash(path.to_bytes(), false) % BUCKETS;
    let now = QuakeFS_Clock();
    if now < CLOCK {
        flush();
    }
    CLOCK = now;
    let mut link = &raw mut TABLE[bucket];
    while !(*link).is_null() && CStr::from_ptr((*link).add(1).cast()) != path {
        link = &raw mut (**link).next;
    }
    let old = *link;
    if gen != 0 && !old.is_null() && (*old).generation == gen {
        match (*old).kind {
            Kind::Absent => return Lookup::Missing,
            Kind::Unkept if proof => return Lookup::Unknown,
            Kind::Unkept => (),
            _ => return Lookup::Cached(old),
        }
    }
    let mut stamp = [0; 6];
    let status = QuakeFS_DirStat(path.as_ptr(), stamp.as_mut_ptr());
    if !old.is_null() {
        if status == 1 && (*old).kind == Kind::Settled && (*old).stamp == stamp {
            (*old).generation = gen;
            return Lookup::Cached(old);
        }
        remove(link);
    }
    if status < 0 {
        return Lookup::Unknown;
    }
    if status == 0 {
        remember(bucket, path, gen, Kind::Absent);
        return Lookup::Missing;
    }
    // Coarse timestamps can miss a same-tick change. Only trust a fresh
    // listing within its batch, never past the next generation boundary.
    let settled = stamp[2].max(stamp[4]).saturating_add(2) < now;
    let d = allocate(path, gen, if settled { Kind::Settled } else { Kind::Fresh });
    if d.is_null() {
        return Lookup::Unknown;
    }
    (*d).stamp = stamp;
    match read(&mut *d, path) {
        None => {
            release(d);
            Lookup::Unknown
        }
        Some(true) if (settled || gen != 0) && (*d).bytes <= MAX_BYTES => {
            insert(bucket, d);
            Lookup::Cached(d)
        }
        Some(_) => {
            remember(bucket, path, gen, Kind::Unkept);
            Lookup::Once(d)
        }
    }
}

type Path = [c_char; MAX_OSPATH];
unsafe fn append(buf: &mut Path, len: &mut usize, name: &[u8]) {
    if *len < MAX_OSPATH - 1 {
        buf[*len] = b'/' as c_char;
        *len += 1;
        let n = name.len().min(MAX_OSPATH - 1 - *len);
        ptr::copy_nonoverlapping(name.as_ptr().cast(), buf.as_mut_ptr().add(*len), n);
        *len += n;
        buf[*len] = 0;
    }
}

unsafe fn scan(buf: &mut Path, len: &mut usize, component: &[u8]) -> bool {
    let dir = QuakeFS_OpenDir(buf.as_ptr());
    if dir.is_null() {
        return false;
    }
    let dir = Directory(dir);
    let mut error = 0;
    loop {
        let p = QuakeFS_ReadName(dir.0, &mut error);
        if p.is_null() {
            return false;
        }
        let name = CStr::from_ptr(p).to_bytes();
        if name.eq_ignore_ascii_case(component) {
            append(buf, len, name);
            return true;
        }
    }
}

// In proof mode true means definitely absent. Otherwise true means a
// successful walk; the caller's output is untouched on failure.
unsafe fn walk(base: *const c_char, rel: &[u8], out: Option<*mut c_char>) -> bool {
    let proof = out.is_none();
    let mut buf = [0; MAX_OSPATH];
    let mut len = q_strlcpy(buf.as_mut_ptr(), base, MAX_OSPATH).min(MAX_OSPATH - 1);
    let mut rest = rel;
    while !rest.is_empty() {
        let end = rest.iter().position(|&b| b == b'/').unwrap_or(rest.len());
        let name = &rest[..end];
        if proof && (name.is_empty() || name.len() >= MAX_QPATH || name == b"." || name == b"..") {
            return false;
        }
        let name = &name[..end.min(MAX_QPATH - 1)];
        let result = lookup(CStr::from_ptr(buf.as_ptr()), proof);
        match result {
            Lookup::Missing => return proof,
            Lookup::Unknown => {
                if proof || !scan(&mut buf, &mut len, name) {
                    return false;
                }
            }
            Lookup::Once(d) if proof => {
                release(d);
                return false;
            }
            Lookup::Cached(d) | Lookup::Once(d) => {
                let k = *slot(&*d, name);
                if k != 0 {
                    let real = spelling(&*d, k);
                    // The exact path could use a twin the walk did not take.
                    if proof && (*d).twins && name != real {
                        return false;
                    }
                    append(&mut buf, &mut len, real);
                }
                if matches!(result, Lookup::Once(_)) {
                    release(d);
                }
                if k == 0 {
                    return proof;
                }
            }
        }
        rest = rest.get(end + 1..).unwrap_or_default();
    }
    if let Some(out) = out {
        ptr::copy_nonoverlapping(buf.as_ptr(), out, len + 1);
        true
    } else {
        false
    }
}

pub(super) unsafe fn resolve(base: *const c_char, rel: *const c_char, out: *mut c_char) -> bool {
    walk(base, CStr::from_ptr(rel).to_bytes(), Some(out))
}

pub(super) unsafe fn known_absent(base: *const c_char, rel: *const c_char) -> bool {
    // macOS can normalize a spelling differently in stat and readdir.
    if cfg!(target_vendor = "apple") || FS_LookupBatchGeneration() == 0 {
        return false;
    }
    let rel = CStr::from_ptr(rel).to_bytes();
    rel.is_ascii() && !rel.contains(&b'\\') && walk(base, rel, None)
}
