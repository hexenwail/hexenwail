// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

// Loose paths, engine thread only. The save worker uses direct file I/O.
// A cache failure must cost at most another directory walk, never a false miss.
use super::{free, malloc, q_strlcpy, MAX_OSPATH, MAX_QPATH};
use crate::lookup_batch::FS_LookupBatchGeneration;
use core::ffi::{c_char, c_int, c_void, CStr};
use core::mem::size_of;
use core::ptr::{self, null_mut, NonNull};

const BUCKETS: usize = 256;
const MAX_DIRS: usize = 4096;
const MAX_BYTES: usize = 16 * 1024 * 1024;

type Stamp = [i64; 6]; // device, inode, mtime sec/ns, ctime sec/ns
extern "C" {
    fn HW_UnixClockSeconds() -> i64;
    fn HW_UnixDirStat(path: *const c_char, stamp: *mut i64) -> c_int;
    fn HW_UnixOpenDir(path: *const c_char) -> *mut c_void;
    fn HW_UnixReadDir(dir: *mut c_void, error: *mut c_int) -> *const c_char;
    fn HW_UnixCloseDir(dir: *mut c_void);
    fn calloc(n: usize, size: usize) -> *mut c_void;
    fn realloc(p: *mut c_void, size: usize) -> *mut c_void;
}

struct Directory(*mut c_void);
impl Directory {
    fn open(path: &CStr) -> Option<Self> {
        // SAFETY: path is live and terminated for opendir.
        let dir = unsafe { HW_UnixOpenDir(path.as_ptr()) };
        (!dir.is_null()).then(|| Self(dir))
    }

    fn next(&mut self, error: &mut c_int) -> Option<&CStr> {
        // SAFETY: this exclusive borrow prevents concurrent reads or close.
        let name = unsafe { HW_UnixReadDir(self.0, error) };
        // SAFETY: d_name is terminated and valid until the next directory call.
        (!name.is_null()).then(|| unsafe { CStr::from_ptr(name) })
    }
}

impl Drop for Directory {
    fn drop(&mut self) {
        // SAFETY: open transferred a non-null handle, closed here exactly once.
        unsafe { HW_UnixCloseDir(self.0) }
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
    next: Option<Node>,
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

// A node owns one malloc block followed by its path. Option<Node> uses the
// null niche, so links still cost one pointer. Unlink before releasing a node.
struct Node(NonNull<Listing>);

impl Node {
    fn new(path: &CStr, generation: u32, kind: Kind) -> Option<Self> {
        let bytes = size_of::<Listing>() + path.to_bytes_with_nul().len();
        // SAFETY: the path is bounded by MAX_OSPATH; malloc aligns the header.
        let p = NonNull::new(unsafe { malloc(bytes) }.cast::<Listing>())?;
        let listing = Listing {
            next: None,
            stamp: [0; 6],
            bytes,
            generation,
            kind,
            twins: false,
            names: null_mut(),
            slots: null_mut(),
            mask: 0,
        };
        // SAFETY: the fresh block fits both the header and terminated path,
        // and cannot overlap the caller's input.
        unsafe {
            p.as_ptr().write(listing);
            ptr::copy_nonoverlapping(path.as_ptr(), p.as_ptr().add(1).cast(), path.to_bytes_with_nul().len());
        }
        Some(Self(p))
    }

    fn path(&self) -> &CStr {
        // SAFETY: new stored a terminated string immediately after the header.
        unsafe { CStr::from_ptr(self.0.as_ptr().add(1).cast()) }
    }
}

impl core::ops::Deref for Node {
    type Target = Listing;
    fn deref(&self) -> &Listing {
        // SAFETY: this node owns the initialized header for its entire lifetime.
        unsafe { self.0.as_ref() }
    }
}

impl core::ops::DerefMut for Node {
    fn deref_mut(&mut self) -> &mut Listing {
        // SAFETY: only the unique owner can borrow the header mutably.
        unsafe { self.0.as_mut() }
    }
}

impl Drop for Node {
    fn drop(&mut self) {
        // SAFETY: detached nodes have no successor to drop. The two optional
        // buffers are separate malloc-family allocations, owned by this node.
        unsafe {
            free(self.slots.cast());
            free(self.names.cast());
            free(self.0.as_ptr().cast());
        }
    }
}

impl Listing {
    // Build the hash only after the final realloc. No pointer into a previous
    // allocation escapes, including when we can only read a partial listing.
    fn read(&mut self, path: &CStr) -> Option<bool> {
        let mut dir = Directory::open(path)?;
        let (mut cap, mut used, mut n) = (0usize, 0usize, 0usize);
        let mut error = 0;
        while let Some(name) = dir.next(&mut error) {
            let bytes = name.to_bytes_with_nul();
            let end = used.checked_add(bytes.len())?;
            if end > cap {
                cap = end.max(4096).checked_next_power_of_two()?;
                if cap > i32::MAX as usize {
                    return None;
                }
                // SAFETY: names is null or the last successful realloc result;
                // failure leaves that allocation with the node for cleanup.
                let p = unsafe { realloc(self.names.cast(), cap) };
                if p.is_null() {
                    return None;
                }
                self.names = p.cast();
            }
            // SAFETY: end <= cap; readdir's buffer is separate from ours.
            unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), self.names.add(used), bytes.len()) };
            used = end;
            n += 1;
        }
        drop(dir);
        let count = (n * 2).max(16).checked_next_power_of_two()?;
        let slot_bytes = count.checked_mul(size_of::<u32>())?;
        // SAFETY: calloc provides count initialized, aligned u32 slots.
        self.slots = unsafe { calloc(count, size_of::<u32>()) }.cast();
        if self.slots.is_null() {
            return None;
        }
        self.mask = count - 1;
        if used > 0 && used < cap {
            // SAFETY: shrinking to the initialized prefix preserves every name.
            let p = unsafe { realloc(self.names.cast(), used) };
            if !p.is_null() {
                self.names = p.cast();
                cap = used;
            }
        }
        self.bytes += cap + slot_bytes;
        if used != 0 {
            // SAFETY: the packed prefix is fully initialized, disjoint from the
            // zeroed slots, and neither allocation moves after this point.
            let (names, slots) = unsafe {
                (core::slice::from_raw_parts(self.names, used),
                 core::slice::from_raw_parts_mut(self.slots, count))
            };
            self.twins = cache::build(names, slots);
        }
        Some(error == 0)
    }

    fn find(&self, name: &[u8]) -> Option<&[u8]> {
        // SAFETY: called on a built listing; read allocated mask + 1 slots.
        let slots = unsafe { core::slice::from_raw_parts(self.slots, self.mask + 1) };
        for pos in cache::probes(name, self.mask) {
            let index = slots[pos];
            if index == 0 {
                break;
            }
            // SAFETY: build only stores one-based offsets of complete C strings
            // in the immutable names allocation, even after interrupted reads.
            let real = unsafe { CStr::from_ptr(self.names.add(index as usize - 1).cast()) }.to_bytes();
            if real.eq_ignore_ascii_case(name) {
                return Some(real);
            }
        }
        None
    }
}

type Path = [c_char; MAX_OSPATH];

fn directory_path(buf: &Path) -> &CStr {
    // SAFETY: every c_char is an initialized byte with alignment one.
    let bytes = unsafe { core::slice::from_raw_parts(buf.as_ptr().cast(), buf.len()) };
    CStr::from_bytes_until_nul(bytes).expect("terminated directory path")
}

fn stat(path: &CStr) -> (c_int, Stamp) {
    let mut stamp = [0; 6];
    // SAFETY: HW_UnixDirStat writes six i64 words for a terminated path.
    let status = unsafe { HW_UnixDirStat(path.as_ptr(), stamp.as_mut_ptr()) };
    (status, stamp)
}

fn now() -> i64 {
    // SAFETY: the Unix bridge only queries time(NULL).
    unsafe { HW_UnixClockSeconds() }
}

mod cache {
    #![forbid(unsafe_code)]

    use super::*;

    fn hash(bytes: &[u8], fold: bool) -> usize {
        bytes.iter().fold(2166136261u32, |h, &b| {
            let b = if fold { b.to_ascii_lowercase() } else { b };
            (h ^ b as u32).wrapping_mul(16777619)
        }) as usize
    }

    pub(super) fn probes(name: &[u8], mask: usize) -> impl Iterator<Item = usize> {
        let first = hash(name, true) & mask;
        (first..=mask).chain(0..first)
    }

    // The table is at most half full. Preserve the first spelling readdir
    // returned, including when a second spelling differs only in case.
    pub(super) fn build(names: &[u8], slots: &mut [u32]) -> bool {
        let mut twins = false;
        let mut pos = 0;
        while pos < names.len() {
            let name = CStr::from_bytes_until_nul(&names[pos..]).unwrap().to_bytes();
            for i in probes(name, slots.len() - 1) {
                let index = slots[i];
                if index == 0 {
                    slots[i] = pos as u32 + 1;
                    break;
                }
                let old = CStr::from_bytes_until_nul(&names[index as usize - 1..]).unwrap();
                if old.to_bytes().eq_ignore_ascii_case(name) {
                    twins = true;
                    break;
                }
            }
            pos += name.len() + 1;
        }
        twins
    }

    pub(super) struct Cache {
        table: [Option<Node>; BUCKETS],
        count: usize,
        bytes: usize,
        clock: i64,
    }

    enum Step { Next, Missing, Unknown }

    impl Cache {
        pub const EMPTY: Self = Self {
            table: [const { None }; BUCKETS], count: 0, bytes: 0, clock: 0,
        };

        pub fn flush(&mut self) {
            for head in &mut self.table {
                while let Some(mut node) = head.take() {
                    *head = node.next.take();
                }
            }
            self.count = 0;
            self.bytes = 0;
        }

        fn insert(&mut self, bucket: usize, mut node: Node) {
            if self.count == MAX_DIRS || self.bytes + node.bytes > MAX_BYTES {
                self.flush();
            }
            self.count += 1;
            self.bytes += node.bytes;
            node.next = self.table[bucket].take();
            self.table[bucket] = Some(node);
        }

        fn remember(&mut self, bucket: usize, path: &CStr, generation: u32, kind: Kind) {
            if generation != 0 {
                if let Some(node) = Node::new(path, generation, kind) {
                    self.insert(bucket, node);
                }
            }
        }

        fn step(&mut self, buf: &mut Path, len: &mut usize, name: &[u8], gen: u32, proof: bool) -> Step {
            let path = directory_path(buf);
            let bucket = hash(path.to_bytes(), false) % BUCKETS;
            let now = now();
            if now < self.clock {
                self.flush();
            }
            self.clock = now;
            let mut link = &mut self.table[bucket];
            while link.as_ref().is_some_and(|node| node.path() != path) {
                link = &mut link.as_mut().unwrap().next;
            }
            if let Some(old) = link.as_ref().filter(|old| gen != 0 && old.generation == gen) {
                match old.kind {
                    Kind::Absent => return Step::Missing,
                    Kind::Unkept if proof => return Step::Unknown,
                    Kind::Unkept => (),
                    _ => return use_listing(old, buf, len, name, proof),
                }
            }
            let (status, stamp) = stat(path);
            if let Some(old) = link.as_mut() {
                if status == 1 && old.kind == Kind::Settled && old.stamp == stamp {
                    old.generation = gen;
                    return use_listing(old, buf, len, name, proof);
                }
                self.count -= 1;
                self.bytes -= old.bytes;
                *link = old.next.take();
            }
            if status < 0 {
                return Step::Unknown;
            }
            if status == 0 {
                self.remember(bucket, path, gen, Kind::Absent);
                return Step::Missing;
            }
            // Coarse timestamps can miss a same-tick change. Only trust a
            // fresh listing until the next generation boundary.
            let settled = stamp[2].max(stamp[4]).saturating_add(2) < now;
            let kind = if settled { Kind::Settled } else { Kind::Fresh };
            let Some(mut node) = Node::new(path, gen, kind) else { return Step::Unknown };
            node.stamp = stamp;
            match node.read(path) {
                None => Step::Unknown,
                Some(true) if (settled || gen != 0) && node.bytes <= MAX_BYTES => {
                    let result = use_listing(&node, buf, len, name, proof);
                    self.insert(bucket, node);
                    result
                }
                Some(_) => {
                    // An interrupted readdir can answer one ordinary walk
                    // from its prefix but never proves absence.
                    self.remember(bucket, path, gen, Kind::Unkept);
                    if proof { Step::Unknown } else { use_listing(&node, buf, len, name, false) }
                }
            }
        }

        // In proof mode true means definitely absent, otherwise a successful
        // walk. Never write the caller's output on failure.
        pub fn walk(&mut self, buf: &mut Path, len: &mut usize, mut rest: &[u8], gen: u32, proof: bool) -> bool {
            while !rest.is_empty() {
                let end = rest.iter().position(|&b| b == b'/').unwrap_or(rest.len());
                let name = &rest[..end];
                if proof && (name.is_empty() || name.len() >= MAX_QPATH || name == b"." || name == b"..") {
                    return false;
                }
                let name = &name[..end.min(MAX_QPATH - 1)];
                match self.step(buf, len, name, gen, proof) {
                    Step::Missing => return proof,
                    Step::Unknown if proof || !scan(buf, len, name) => return false,
                    _ => (),
                }
                rest = rest.get(end + 1..).unwrap_or_default();
            }
            !proof
        }
    }

    fn use_listing(d: &Listing, buf: &mut Path, len: &mut usize, name: &[u8], proof: bool) -> Step {
        let Some(real) = d.find(name) else { return Step::Missing };
        // The exact path could use a twin the walk did not take.
        if proof && d.twins && name != real {
            return Step::Unknown;
        }
        append(buf, len, real);
        Step::Next
    }

    fn append(buf: &mut Path, len: &mut usize, name: &[u8]) {
        if *len < MAX_OSPATH - 1 {
            buf[*len] = b'/' as c_char;
            *len += 1;
            let n = name.len().min(MAX_OSPATH - 1 - *len);
            for (dst, &src) in buf[*len..*len + n].iter_mut().zip(name) {
                *dst = src as c_char;
            }
            *len += n;
            buf[*len] = 0;
        }
    }

    fn scan(buf: &mut Path, len: &mut usize, component: &[u8]) -> bool {
        let Some(mut dir) = Directory::open(directory_path(buf)) else { return false };
        let mut error = 0;
        while let Some(name) = dir.next(&mut error) {
            if name.to_bytes().eq_ignore_ascii_case(component) {
                append(buf, len, name.to_bytes());
                return true;
            }
        }
        false
    }
}

static mut CACHE: cache::Cache = cache::Cache::EMPTY;

/// # Safety
/// Only the engine thread may access the cache, outside an active walk.
pub(super) unsafe fn flush() {
    // SAFETY: engine-thread serialization excludes outstanding walks.
    let cache = unsafe { &mut *(&raw mut CACHE) };
    cache.flush();
}

/// # Safety
/// Engine thread only; base is a C string and out, if present, holds
/// MAX_OSPATH writable bytes disjoint from rel.
unsafe fn walk(base: *const c_char, rel: &[u8], out: Option<*mut c_char>, gen: u32) -> bool {
    let mut buf = [0; MAX_OSPATH];
    // SAFETY: base is terminated and the local buffer has the stated capacity.
    let mut len = unsafe { q_strlcpy(buf.as_mut_ptr(), base, MAX_OSPATH) }.min(MAX_OSPATH - 1);
    // SAFETY: the walk calls only allocation and POSIX directory primitives;
    // none reenter the engine while the cache is borrowed.
    let cache = unsafe { &mut *(&raw mut CACHE) };
    if !cache.walk(&mut buf, &mut len, rel, gen, out.is_none()) {
        return false;
    }
    if let Some(out) = out {
        // SAFETY: len + 1 <= MAX_OSPATH; the source is a private stack buffer.
        unsafe { ptr::copy_nonoverlapping(buf.as_ptr(), out, len + 1) };
    }
    true
}

/// # Safety
/// Engine thread only. Both inputs are live C strings. `out` must provide
/// MAX_OSPATH writable bytes disjoint from `rel`.
pub(super) unsafe fn resolve(base: *const c_char, rel: *const c_char, out: *mut c_char) -> bool {
    // SAFETY: the caller owns the engine thread and supplies a live relative path.
    let (gen, rel) = unsafe { (FS_LookupBatchGeneration(), CStr::from_ptr(rel)) };
    // SAFETY: the base and output meet the walk contract above.
    unsafe { walk(base, rel.to_bytes(), Some(out), gen) }
}

/// # Safety
/// Engine thread only. Both inputs must be live C strings for the walk.
pub(super) unsafe fn known_absent(base: *const c_char, rel: *const c_char) -> bool {
    // macOS can normalize a spelling differently in stat and readdir.
    if cfg!(target_vendor = "apple") {
        return false;
    }
    // SAFETY: only the engine thread reads the active batch.
    let gen = unsafe { FS_LookupBatchGeneration() };
    if gen == 0 {
        return false;
    }
    // SAFETY: rel is readable and terminated throughout this lookup.
    let rel = unsafe { CStr::from_ptr(rel) }.to_bytes();
    // SAFETY: the caller supplies a live base, and proof mode writes no output.
    rel.is_ascii() && !rel.contains(&b'\\') && unsafe { walk(base, rel, None, gen) }
}
