// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/zone.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// zone.c is the engine's memory: one caller-supplied buffer carved three ways.
// The port's shape follows from that, and from the ownership model written
// before it started (history/rust_phase6_zone_ownership.md).
//
// 1. One buffer, three lifetimes.  `Z_*` is a first-fit zone allocator over a
//    linked list of memblocks, `Hunk_*` bumps from the bottom and the top with
//    marks, and `Cache_*` keeps reloadable records in the hunk.  They are not
//    independent: Hunk_AllocName calls Cache_FreeLow and Hunk_HighAllocName
//    calls Cache_FreeHigh, so growing the hunk evicts or *relocates* cache
//    entries -- Cache_Move re-copies an entry and rewrites the caller's
//    cache_user_t.data.
//
// 2. The port owns the structure, not the memory.  The zonelist, the memblock
//    chains, the hunk counters and the cache records are internal state; the
//    buffer they live in belongs to the caller, as does every cache_user_t
//    (embedded in qpic_t, model_t and friends) and every pointer an allocator
//    returns.  Rust never adopts any of them.
//
// 3. Failure never returns.  Twenty-nine Sys_Error sites are the whole error
//    channel; there is no NULL to check except where the C itself returns one
//    (Hunk_HighAllocName on exhaustion, Cache_Check for an empty entry).
//
// 4. Select pool sizes and cache registration per binary. Two consequences:
//    Memory_Init must set up both cache rings even where the cache is unused,
//    or Cache_FreeLow in Hunk_AllocName would read uninitialised links; and the
//    "flush" command is registered only where the target has the cache API,
//    because Cmd_Exists decides whether a cvar name is refused.
//
// Deliberately not ported: the Z_DEBUG_COMMANDS reporting block
// (Hunk_Print, Z_Print, Cache_Print, Memory_Display_f, Zone_Display_f,
// Cache_Display_f, Memory_Stats_f).  Its entry points are the four
// Cmd_AddCommand calls that stand behind `#if Z_DEBUG_COMMANDS`, which is 0 in
// this tree, and every one of those functions is `static` and called from
// nowhere else -- they cannot be reached from the exported API, so the
// differential harness could not compare them even if they were ported.  Z_CheckHeap
// and the PARANOID consistency calls are kept, behind the same constants the C
// uses, because they are reachable from the exported allocators when a build
// turns those knobs on.

// All allocator entry points run on the engine thread. After Memory_Init,
// the backing allocation and the allocator's headers/links must stay live
// and intact. Only payloads belong to callers. Hunk growth may invalidate
// cache data; no arena or handle borrow may span a call back into the engine.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint, c_void};

pub(crate) const MAIN_BYTES: c_int = if crate::CLIENT { 2 << 20 } else { 1 << 20 };
pub(crate) const SECONDARY_BYTES: c_int = if crate::CLIENT { 0x40000 } else { 0 };

/// Only the graphical executable can change modes via -dedicated. In hwsv
/// isDedicated is a C macro, not a symbol.
///
/// # Safety
/// On the client, read the engine's dedicated flag on its owning thread.
pub(crate) unsafe fn dedicated() -> bool {
    extern "C" { static isDedicated: c_int; }
    // SAFETY: only clients bind the live engine flag; the server short-circuits.
    !crate::CLIENT || unsafe { isDedicated != 0 }
}

//============================================================================
// the engine the port reaches
//============================================================================

#[cfg(feature = "cmd")]
use crate::cmd::Cmd_AddCommand;
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_AddCommand(cmd_name: *const c_char, function: Option<unsafe extern "C" fn()>);
}
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, siz: usize) -> usize;
}

extern "C" {
    /// engine/h2shared/common.h, FUNC_NORETURN.
    fn Sys_Error(fmt: *const c_char, ...) -> !;

    /// The real function behind the Con_Printf / Con_DPrintf macros.
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);

    fn COM_CheckParm(parm: *const c_char) -> c_int;

    /// `quakeparms_t *host_parms` -- see QuakeParmsC below.  The port reads the
    /// command line the way zone.c does, through the `com_argc` / `com_argv`
    /// macros (common.h:92-93), which are `host_parms->argc` and
    /// `host_parms->argv`; there is no com_argc symbol to bind.
    static host_parms: *mut QuakeParmsC;

    fn atoi(s: *const c_char) -> c_int;
    fn strlen(s: *const c_char) -> usize;
    fn memset(dst: *mut c_void, c: c_int, n: usize) -> *mut c_void;
    fn memcpy(dst: *mut c_void, src: *const c_void, n: usize) -> *mut c_void;
}

/// `_PRINT_NORMAL` / `_PRINT_DEVEL` from engine/h2shared/printsys.h.
const PRINT_NORMAL: c_uint = 0;
const PRINT_DEVEL: c_uint = 2;

//============================================================================
// constants
//============================================================================

/// `Z_MAINZONE` / `Z_SECZONE` from engine/h2shared/zone.h.
const Z_MAINZONE: c_int = 1 << 0;
const Z_SECZONE: c_int = 1 << 1;

/// The two per-zone magics.  They are what ties a memblock back to its zone:
/// Z_Free finds the zone by matching `block->magic` against each
/// `zonelist_t.magic`.
const ZMAGIC: c_int = 0x1d4a11;
const ZMAGIC2: c_int = 0xf382da;

/// `hunk_t.sentinal`.
const HUNK_SENTINAL: c_int = 0x1df001ed;

/// A free fragment smaller than this is not split off; it stays part of the
/// allocated block.
const MINFRAGMENT: c_int = 64;

/// `HUNKNAME_LEN` / `CACHENAME_LEN`.
const HUNKNAME_LEN: usize = 24;
const CACHENAME_LEN: usize = 32;

/// `Z_CHECKHEAP` and `PARANOID` from the C.  Both are 0 in this tree; the
/// checks are ported and kept behind these constants so turning a knob on in
/// the C keeps working here too.
const Z_CHECKHEAP: bool = false;
const PARANOID: bool = false;

//============================================================================
// the structures
//============================================================================

/// `memblock_t` -- the zone's block header.  `pad` is in the C on purpose: it
/// pads the four ints to a 64-bit boundary before the two pointers.
#[repr(C)]
pub struct MemBlockC {
    pub size: c_int, /* including the header and possibly tiny fragments */
    pub tag: c_int,  /* a tag of 0 is a free block */
    pub magic: c_int, /* should be ZMAGIC */
    pub pad: c_int,
    pub next: *mut MemBlockC,
    pub prev: *mut MemBlockC,
}

/// `memzone_t` -- one zone: its total size, the start/end cap of the block
/// list, and the rover the next first-fit search starts from.
#[repr(C)]
pub struct MemZoneC {
    pub size: c_int, /* total bytes malloced, including header */
    pub blocklist: MemBlockC,
    pub rover: *mut MemBlockC,
}

/// `zonelist_t` -- a registered zone.  `name` is the caller's string (the
/// static "MAINZONE" / "SEC_ZONE" names), not a copy.
#[repr(C)]
pub struct ZonelistC {
    pub id: c_int,
    pub magic: c_int,
    pub name: *const c_char,
    pub zone: *mut MemZoneC,
    pub next: *mut ZonelistC,
}

/// `hunk_t` -- a hunk allocation's header.  `size` includes the header.
#[repr(C)]
pub struct HunkC {
    pub sentinal: c_int,
    pub size: c_int,
    pub name: [c_char; HUNKNAME_LEN],
}

/// `cache_user_t` from zone.h -- the caller's handle on a cached object.  The
/// port reads and writes `data` and never allocates or moves the struct.
#[repr(C)]
pub struct CacheUserC {
    pub data: *mut c_void,
}

/// `cache_system_t` -- the cache's own record, stored immediately before the
/// data it describes, so `Cache_Check` reaches it as `c->data - 1`.
#[repr(C)]
pub struct CacheSystemC {
    pub size: c_int, /* including this header */
    pub user: *mut CacheUserC,
    pub name: [c_char; CACHENAME_LEN],
    pub prev: *mut CacheSystemC,
    pub next: *mut CacheSystemC,
    pub lru_prev: *mut CacheSystemC, /* for LRU flushing */
    pub lru_next: *mut CacheSystemC,
}

/// `quakeparms_t` from engine/hexen2/host.h -- the same definition is in
/// hexenworld/server/host.h and hexen2/server/host.h.  Only `argc` and `argv`
/// are read, but the whole struct is spelled out so the fields land where the
/// C compiler puts them.
#[repr(C)]
pub struct QuakeParmsC {
    pub basedir: *const c_char,
    pub userdir: *const c_char,
    pub argc: c_int,
    pub argv: *mut *mut c_char,
    pub membase: *mut c_void,
    pub memsize: c_int,
    pub errstate: c_int,
}

// The layouts are derived from the pointer width rather than written down,
// because the same archive is built for wasm32 where a pointer is four bytes.
const PTR_SIZE: usize = core::mem::size_of::<*mut c_void>();
const PTR_ALIGN: usize = core::mem::align_of::<*mut c_void>();

const fn align_up(x: usize, align: usize) -> usize {
    (x + align - 1) & !(align - 1)
}

const _: () = {
    assert!(core::mem::offset_of!(MemBlockC, size) == 0);
    assert!(core::mem::offset_of!(MemBlockC, tag) == 4);
    assert!(core::mem::offset_of!(MemBlockC, magic) == 8);
    assert!(core::mem::offset_of!(MemBlockC, pad) == 12);
    assert!(core::mem::offset_of!(MemBlockC, next) == 16);
    assert!(core::mem::offset_of!(MemBlockC, prev) == 16 + PTR_SIZE);
    assert!(core::mem::size_of::<MemBlockC>() == 16 + 2 * PTR_SIZE);

    assert!(core::mem::offset_of!(MemZoneC, size) == 0);
    assert!(core::mem::offset_of!(MemZoneC, blocklist) == align_up(4, PTR_ALIGN));
    assert!(core::mem::offset_of!(MemZoneC, rover)
        == align_up(4, PTR_ALIGN) + core::mem::size_of::<MemBlockC>());
    assert!(core::mem::size_of::<MemZoneC>()
        == align_up(
            align_up(4, PTR_ALIGN) + core::mem::size_of::<MemBlockC>() + PTR_SIZE,
            PTR_ALIGN
        ));

    assert!(core::mem::offset_of!(ZonelistC, id) == 0);
    assert!(core::mem::offset_of!(ZonelistC, magic) == 4);
    // name follows the two ints, so it is at 8 on every pointer width; the
    // pointers after it are what the width moves.
    assert!(core::mem::offset_of!(ZonelistC, name) == 8);
    assert!(core::mem::offset_of!(ZonelistC, zone) == 8 + PTR_SIZE);
    assert!(core::mem::offset_of!(ZonelistC, next) == 8 + 2 * PTR_SIZE);
    assert!(core::mem::size_of::<ZonelistC>()
        == align_up(8 + 3 * PTR_SIZE, PTR_ALIGN));

    assert!(core::mem::offset_of!(HunkC, sentinal) == 0);
    assert!(core::mem::offset_of!(HunkC, size) == 4);
    assert!(core::mem::offset_of!(HunkC, name) == 8);
    assert!(core::mem::size_of::<HunkC>() == 8 + HUNKNAME_LEN);

    assert!(core::mem::offset_of!(CacheUserC, data) == 0);
    assert!(core::mem::size_of::<CacheUserC>() == PTR_SIZE);

    assert!(core::mem::offset_of!(CacheSystemC, size) == 0);
    assert!(core::mem::offset_of!(CacheSystemC, user) == align_up(4, PTR_ALIGN));
    assert!(core::mem::offset_of!(CacheSystemC, name) == align_up(4, PTR_ALIGN) + PTR_SIZE);
    assert!(core::mem::offset_of!(CacheSystemC, prev)
        == align_up(4, PTR_ALIGN) + PTR_SIZE + CACHENAME_LEN);
    assert!(core::mem::offset_of!(CacheSystemC, next)
        == align_up(4, PTR_ALIGN) + PTR_SIZE + CACHENAME_LEN + PTR_SIZE);
    assert!(core::mem::offset_of!(CacheSystemC, lru_prev)
        == align_up(4, PTR_ALIGN) + PTR_SIZE + CACHENAME_LEN + 2 * PTR_SIZE);
    assert!(core::mem::offset_of!(CacheSystemC, lru_next)
        == align_up(4, PTR_ALIGN) + PTR_SIZE + CACHENAME_LEN + 3 * PTR_SIZE);
    assert!(core::mem::size_of::<CacheSystemC>()
        == align_up(
            align_up(4, PTR_ALIGN) + PTR_SIZE + CACHENAME_LEN + 4 * PTR_SIZE,
            PTR_ALIGN
        ));

    assert!(core::mem::offset_of!(QuakeParmsC, basedir) == 0);
    assert!(core::mem::offset_of!(QuakeParmsC, userdir) == PTR_SIZE);
    assert!(core::mem::offset_of!(QuakeParmsC, argc) == 2 * PTR_SIZE);
    assert!(core::mem::offset_of!(QuakeParmsC, argv) == align_up(2 * PTR_SIZE + 4, PTR_ALIGN));
    assert!(core::mem::offset_of!(QuakeParmsC, membase)
        == align_up(2 * PTR_SIZE + 4, PTR_ALIGN) + PTR_SIZE);
    assert!(core::mem::offset_of!(QuakeParmsC, memsize)
        == align_up(2 * PTR_SIZE + 4, PTR_ALIGN) + 2 * PTR_SIZE);
    assert!(core::mem::offset_of!(QuakeParmsC, errstate)
        == align_up(2 * PTR_SIZE + 4, PTR_ALIGN) + 2 * PTR_SIZE + 4);
    assert!(core::mem::size_of::<QuakeParmsC>()
        == align_up(align_up(2 * PTR_SIZE + 4, PTR_ALIGN) + 2 * PTR_SIZE + 8, PTR_ALIGN));
};

// The layout accessors let engine/rust/tests/abi_layout.c check these against
// the C compiler's own layout on the host and, under node, on wasm32 -- the
// zone structures are private to zone.c and zone.h, so that program copies the
// definitions rather than including them, as it already does for mplane_t.
macro_rules! size_accessor {
    ($name:ident, $ty:ty) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            core::mem::size_of::<$ty>()
        }
    };
}

macro_rules! align_accessor {
    ($name:ident, $ty:ty) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            core::mem::align_of::<$ty>()
        }
    };
}

macro_rules! offset_accessor {
    ($name:ident, $ty:ty, $field:ident) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            core::mem::offset_of!($ty, $field)
        }
    };
}

size_accessor!(MemBlockC_sizeof, MemBlockC);
align_accessor!(MemBlockC_alignof, MemBlockC);
offset_accessor!(MemBlockC_offsetof_size, MemBlockC, size);
offset_accessor!(MemBlockC_offsetof_tag, MemBlockC, tag);
offset_accessor!(MemBlockC_offsetof_magic, MemBlockC, magic);
offset_accessor!(MemBlockC_offsetof_pad, MemBlockC, pad);
offset_accessor!(MemBlockC_offsetof_next, MemBlockC, next);
offset_accessor!(MemBlockC_offsetof_prev, MemBlockC, prev);

size_accessor!(MemZoneC_sizeof, MemZoneC);
offset_accessor!(MemZoneC_offsetof_size, MemZoneC, size);
offset_accessor!(MemZoneC_offsetof_blocklist, MemZoneC, blocklist);
offset_accessor!(MemZoneC_offsetof_rover, MemZoneC, rover);

size_accessor!(ZonelistC_sizeof, ZonelistC);
offset_accessor!(ZonelistC_offsetof_id, ZonelistC, id);
offset_accessor!(ZonelistC_offsetof_magic, ZonelistC, magic);
offset_accessor!(ZonelistC_offsetof_name, ZonelistC, name);
offset_accessor!(ZonelistC_offsetof_zone, ZonelistC, zone);
offset_accessor!(ZonelistC_offsetof_next, ZonelistC, next);

size_accessor!(HunkC_sizeof, HunkC);
offset_accessor!(HunkC_offsetof_sentinal, HunkC, sentinal);
offset_accessor!(HunkC_offsetof_size, HunkC, size);
offset_accessor!(HunkC_offsetof_name, HunkC, name);

size_accessor!(CacheUserC_sizeof, CacheUserC);
offset_accessor!(CacheUserC_offsetof_data, CacheUserC, data);

size_accessor!(CacheSystemC_sizeof, CacheSystemC);
align_accessor!(CacheSystemC_alignof, CacheSystemC);
offset_accessor!(CacheSystemC_offsetof_size, CacheSystemC, size);
offset_accessor!(CacheSystemC_offsetof_user, CacheSystemC, user);
offset_accessor!(CacheSystemC_offsetof_name, CacheSystemC, name);
offset_accessor!(CacheSystemC_offsetof_prev, CacheSystemC, prev);
offset_accessor!(CacheSystemC_offsetof_next, CacheSystemC, next);
offset_accessor!(CacheSystemC_offsetof_lru_prev, CacheSystemC, lru_prev);
offset_accessor!(CacheSystemC_offsetof_lru_next, CacheSystemC, lru_next);

size_accessor!(QuakeParmsC_sizeof, QuakeParmsC);
offset_accessor!(QuakeParmsC_offsetof_basedir, QuakeParmsC, basedir);
offset_accessor!(QuakeParmsC_offsetof_userdir, QuakeParmsC, userdir);
offset_accessor!(QuakeParmsC_offsetof_argc, QuakeParmsC, argc);
offset_accessor!(QuakeParmsC_offsetof_argv, QuakeParmsC, argv);
offset_accessor!(QuakeParmsC_offsetof_membase, QuakeParmsC, membase);
offset_accessor!(QuakeParmsC_offsetof_memsize, QuakeParmsC, memsize);
offset_accessor!(QuakeParmsC_offsetof_errstate, QuakeParmsC, errstate);

// Work in byte offsets, not slices over the arena: live payloads in the same
// allocation may be borrowed by C. List tokens are opaque to the searches.
#[forbid(unsafe_code)]
mod layout {
    use super::{c_int, CacheSystemC, HunkC, MemBlockC, MAIN_BYTES, MINFRAGMENT};
    use core::mem::size_of;

    pub fn main_bytes(kb: Option<c_int>) -> c_int {
        match kb {
            Some(kb) => kb * 1024,
            None => MAIN_BYTES,
        }
    }

    pub fn zone_bytes(payload: c_int) -> c_int {
        let size = payload + size_of::<MemBlockC>() as c_int + 4; // trailing magic
        (size + 7) & !7
    }

    // A full turn from the rover, including its predecessor. Coalescing
    // guarantees that every free candidate follows an allocated block.
    pub fn first_fit<T>(
        blocks: impl Iterator<Item = (T, c_int, c_int)>,
        size: c_int,
    ) -> Option<(T, Option<c_int>)> {
        for (block, tag, bytes) in blocks {
            if tag == 0 && bytes >= size {
                let extra = bytes - size;
                let split = if extra > MINFRAGMENT { Some(extra) } else { None };
                return Some((block, split));
            }
        }
        None
    }

    pub fn aligned(size: c_int) -> c_int {
        (size + 15) & !15
    }

    pub fn hunk_bytes(size: c_int) -> c_int {
        size_of::<HunkC>() as c_int + aligned(size)
    }

    pub fn cache_bytes(size: c_int) -> c_int {
        (size + size_of::<CacheSystemC>() as c_int + 15) & !15
    }

    #[derive(Clone, Copy)]
    pub struct Marks {
        pub size: c_int,
        pub low: c_int,
        pub high: c_int,
    }

    impl Marks {
        pub fn high_start(self) -> c_int {
            self.size - self.high
        }

        pub fn free(self) -> c_int {
            self.high_start() - self.low
        }

        pub fn cache_mib(self) -> f64 {
            self.free() as f64 / ((1024 * 1024) as f64)
        }

        pub fn release_low(self, mark: c_int) -> Option<(c_int, usize)> {
            (0..=self.low).contains(&mark).then(|| (mark, (self.low - mark) as usize))
        }

        pub fn release_high(self, mark: c_int) -> Option<(c_int, usize)> {
            (0..=self.high).contains(&mark).then(|| (self.high_start(), (self.high - mark) as usize))
        }

        // Insert before the returned record (the sentinel for a tail gap).
        // During relocation the low mark may already overlap the first
        // record: skip the bottom gap and measure from each record's end.
        pub fn cache_fit<T>(
            self,
            records: impl Iterator<Item = (T, c_int, c_int)>,
            head: T,
            size: c_int,
            mut skip_bottom: bool,
        ) -> Option<(c_int, T)> {
            let mut start = self.low;
            for (record, offset, bytes) in records {
                if !skip_bottom && offset - start >= size {
                    return Some((start, record));
                }
                skip_bottom = false;
                start = offset + bytes;
            }
            (self.high_start() - start >= size).then_some((start, head))
        }
    }
}

//============================================================================
// the ported state
//============================================================================

/// The static "MAINZONE" / "SEC_ZONE" names.  `zonelist_t.name` points at
/// these, exactly as the C's `static char mainzone[]` is pointed at.
pub(super) static MAINZONE: [c_char; 9] = [b'M' as c_char, b'A' as c_char, b'I' as c_char,
    b'N' as c_char, b'Z' as c_char, b'O' as c_char, b'N' as c_char, b'E' as c_char,
    0];
pub(super) static SEC_ZONE: [c_char; 9] = [b'S' as c_char, b'E' as c_char, b'C' as c_char,
    b'_' as c_char, b'Z' as c_char, b'O' as c_char, b'N' as c_char, b'E' as c_char,
    0];

static mut ZONELIST: *mut ZonelistC = core::ptr::null_mut();

static mut HUNK_BASE: *mut u8 = core::ptr::null_mut();
pub(super) static mut MARKS: layout::Marks = layout::Marks { size: 0, low: 0, high: 0 };
static mut HUNK_TEMPACTIVE: bool = false;
static mut HUNK_TEMPMARK: c_int = 0;

/// `static cache_system_t cache_head` -- the sentinel of both the address-ordered
/// list and the LRU list. Initialized by Memory_Init in every target, including
/// the ones that never allocate a cache entry (see the module comment).
pub(super) static mut CACHE_HEAD: CacheSystemC = CacheSystemC {
    size: 0,
    user: core::ptr::null_mut(),
    name: [0; CACHENAME_LEN],
    prev: core::ptr::null_mut(),
    next: core::ptr::null_mut(),
    lru_prev: core::ptr::null_mut(),
    lru_next: core::ptr::null_mut(),
};

//============================================================================
// the zone allocator
//============================================================================

/// # Safety
/// `left` and `right` are consecutive free blocks in this engine-thread zone.
unsafe fn merge_free(zone: *mut MemZoneC, left: *mut MemBlockC, right: *mut MemBlockC) {
    // SAFETY: both blocks and the successor (possibly the sentinel) are linked.
    unsafe {
        (*left).size += (*right).size;
        (*left).next = (*right).next;
        (*(*left).next).prev = left;
    }
    // SAFETY: redirect the zone's cursor if we just removed its block.
    if unsafe { (*zone).rover } == right {
        // SAFETY: left remains in the live chain.
        unsafe { (*zone).rover = left };
    }
}

/// # Safety
/// On the engine thread, pass a zone payload base with its header intact.
/// Relinquish all access to the payload and any embedded cache handles first.
#[no_mangle]
pub unsafe extern "C" fn Z_Free(ptr: *mut c_void) {
    if ptr.is_null() {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: NULL pointer".as_ptr(), c"Z_Free".as_ptr()) };
    }
    let mut block = ptr.cast::<MemBlockC>().wrapping_sub(1);
    // SAFETY: the payload immediately follows its readable header.
    let (tag, magic) = unsafe { ((*block).tag, (*block).magic) };
    if tag == 0 {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: freed a freed pointer".as_ptr(), c"Z_Free".as_ptr()) };
    }

    // SAFETY: the initialized zone registry is engine-thread owned.
    let mut z = unsafe { ZONELIST };
    while !z.is_null() {
        // SAFETY: each registered node lives in the permanent low hunk.
        let (zone_magic, next) = unsafe { ((*z).magic, (*z).next) };
        if zone_magic == magic {
            break;
        }
        z = next;
    }
    if z.is_null() {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: freed a pointer without ZMAGIC".as_ptr(), c"Z_Free".as_ptr()) };
    }

    // SAFETY: the matching zone owns this block and its circular links.
    let (zone, prev) = unsafe {
        (*block).tag = 0;
        ((*z).zone, (*block).prev)
    };
    // SAFETY: both neighbors are linked headers; the sentinel is never free.
    if unsafe { (*prev).tag } == 0 {
        // SAFETY: adjacent blocks are now both free.
        unsafe { merge_free(zone, prev, block) };
        block = prev;
    }
    // SAFETY: re-read the successor from the surviving header after coalescing.
    let next = unsafe { (*block).next };
    // SAFETY: this link still names a header or the sentinel.
    if unsafe { (*next).tag } == 0 {
        // SAFETY: adjacent blocks are now both free.
        unsafe { merge_free(zone, block, next) };
    }
}

/// # Safety
/// `z` is an initialized, exclusively managed zone on the engine thread.
/// The nonnegative request including header, magic and alignment fits a C int.
unsafe fn z_tag_malloc(z: *mut ZonelistC, size: c_int, tag: c_int) -> *mut c_void {
    if tag == 0 {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: tried to use a 0 tag".as_ptr(), c"Z_TagMalloc".as_ptr()) };
    }
    let size = layout::zone_bytes(size);
    // SAFETY: the registry entry and its rover are live throughout the search.
    let (zone, first, magic) = unsafe { ((*z).zone, (*(*z).zone).rover, (*z).magic) };
    let mut rover = Some(first);
    let blocks = core::iter::from_fn(|| {
        let block = rover?;
        // SAFETY: follow only the zone's circular chain, never the payload.
        let (next, tag, bytes) = unsafe { ((*block).next, (*block).tag, (*block).size) };
        rover = (next != first).then_some(next);
        Some((block, tag, bytes))
    });
    let Some((base, split)) = layout::first_fit(blocks, size) else {
        return core::ptr::null_mut();
    };
    if let Some(extra) = split {
        let tail = base.cast::<u8>().wrapping_add(size as usize).cast::<MemBlockC>();
        // SAFETY: the aligned remainder exceeds MINFRAGMENT and fits a header.
        // Splice it into the same list without touching the C padding bytes.
        unsafe {
            (*tail).size = extra;
            (*tail).tag = 0;
            (*tail).prev = base;
            (*tail).magic = magic;
            (*tail).next = (*base).next;
            (*(*tail).next).prev = tail;
            (*base).next = tail;
            (*base).size = size;
        }
    }
    // SAFETY: the chosen free block includes four bytes for the marker even
    // when a small remainder was retained. Advance before returning ownership.
    unsafe {
        (*base).tag = tag;
        (*zone).rover = (*base).next;
        (*base).magic = magic;
        let end = base.cast::<u8>().wrapping_add((*base).size as usize);
        end.wrapping_sub(4).cast::<c_int>().write_unaligned(magic);
    }
    base.wrapping_add(1).cast()
}

/// # Safety
/// The engine thread owns `zone`; each forward link names a readable header.
unsafe fn z_check_heap(zone: *mut MemZoneC) {
    // SAFETY: the zone has a permanent embedded sentinel.
    let head = unsafe { &raw mut (*zone).blocklist };
    // SAFETY: the sentinel anchors the initialized circular list.
    let mut block = unsafe { (*head).next };
    loop {
        // SAFETY: forward links stay live and the check never mutates them.
        let (next, bytes, tag) = unsafe { ((*block).next, (*block).size, (*block).tag) };
        if next == head {
            break;
        }
        if block.cast::<u8>().wrapping_offset(bytes as isize) != next.cast() {
            // SAFETY: static format and function name.
            unsafe { Sys_Error(c"%s: block size does not touch the next block".as_ptr(), c"Z_CheckHeap".as_ptr()) };
        }
        // SAFETY: next is another readable header in this chain.
        let (prev, next_tag) = unsafe { ((*next).prev, (*next).tag) };
        if prev != block {
            // SAFETY: static format and function name.
            unsafe { Sys_Error(c"%s: next block doesn't have proper back link".as_ptr(), c"Z_CheckHeap".as_ptr()) };
        }
        if tag == 0 && next_tag == 0 {
            // SAFETY: static format and function name.
            unsafe { Sys_Error(c"%s: two consecutive free blocks".as_ptr(), c"Z_CheckHeap".as_ptr()) };
        }
        block = next;
    }
}

/// # Safety
/// Use the initialized engine thread. `size` must be nonnegative and fit a
/// C int with header, marker and rounding. Return the payload only to Z_Free.
#[no_mangle]
pub unsafe extern "C" fn Z_Malloc(size: c_int, zone_id: c_int) -> *mut c_void {
    // SAFETY: the registry belongs to this thread.
    let mut z = unsafe { ZONELIST };
    while !z.is_null() {
        // SAFETY: each registered node lives in the permanent low hunk.
        let (id, next) = unsafe { ((*z).id, (*z).next) };
        if id & zone_id != 0 {
            break;
        }
        z = next;
    }
    if z.is_null() {
        // SAFETY: static strings and the requested C int.
        unsafe { Sys_Error(c"%s: Bad zone id %i".as_ptr(), c"Z_Malloc".as_ptr(), zone_id) };
    }
    if Z_CHECKHEAP {
        // SAFETY: z was found in the initialized registry.
        unsafe { z_check_heap((*z).zone) };
    }
    // SAFETY: the matching zone is live; the caller supplies the size contract.
    let buf = unsafe { z_tag_malloc(z, size, 1) };
    if buf.is_null() {
        // SAFETY: static strings and the original C int, not the rounded size.
        unsafe { Sys_Error(c"%s: failed on allocation of %i bytes".as_ptr(), c"Z_Malloc".as_ptr(), size) };
    }
    // SAFETY: zero only the requested bytes, not the marker or retained slack.
    unsafe { memset(buf, 0, size as usize); }
    buf
}

/// # Safety
/// On the initialized engine thread, `s` must remain a readable C string
/// through the copy and its terminated length must satisfy Z_Malloc.
#[no_mangle]
pub unsafe extern "C" fn Z_Strdup(s: *const c_char) -> *mut c_char {
    // SAFETY: s is terminated and stays live across zone allocation.
    let sz = unsafe { strlen(s) } + 1;
    // SAFETY: the terminated length fits the zone request.
    let ptr = unsafe { Z_Malloc(sz as c_int, Z_MAINZONE) };
    // SAFETY: the new payload is disjoint from s and includes room for NUL.
    unsafe { memcpy(ptr, s.cast(), sz) };
    ptr.cast()
}

//============================================================================
// the hunk
//============================================================================

/// # Safety
/// On the initialized engine thread, the low hunk must be walkable by headers.
#[no_mangle]
pub unsafe extern "C" fn Hunk_Check() {
    // SAFETY: snapshot the thread's arena without borrowing its live payloads.
    let (base, marks) = unsafe { (HUNK_BASE, MARKS) };
    let mut offset = 0;
    while offset != marks.low {
        let h = base.wrapping_offset(offset as isize).cast::<HunkC>();
        // SAFETY: each low allocation starts with an aligned hunk header.
        let (sentinal, size) = unsafe { ((*h).sentinal, (*h).size) };
        if sentinal != HUNK_SENTINAL {
            // SAFETY: static format and function name.
            unsafe { Sys_Error(c"%s: trashed sentinal".as_ptr(), c"Hunk_Check".as_ptr()) };
        }
        if size < core::mem::size_of::<HunkC>() as c_int || size > marks.size - offset {
            // SAFETY: static format and function name.
            unsafe { Sys_Error(c"%s: bad size".as_ptr(), c"Hunk_Check".as_ptr()) };
        }
        offset += size;
    }
}

/// # Safety
/// `h` starts an aligned, reserved, cache-free range of `size` bytes including
/// a header. `name` is a readable C string outside that range.
unsafe fn init_hunk(h: *mut HunkC, size: c_int, name: *const c_char) -> *mut c_void {
    // SAFETY: the reservation is exclusive and covers the entire header.
    unsafe {
        memset(h.cast(), 0, size as usize);
        (*h).size = size;
        (*h).sentinal = HUNK_SENTINAL;
    }
    // SAFETY: copy into the inline array without borrowing the rest of the arena.
    unsafe { q_strlcpy((&raw mut (*h).name).cast(), name, HUNKNAME_LEN) };
    h.wrapping_add(1).cast()
}

/// # Safety
/// Use the initialized engine thread with no outstanding cache data borrows.
/// The rounded request with header must fit a C int. `name` must remain a
/// readable C string through cache relocation and initialization.
#[no_mangle]
pub unsafe extern "C" fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void {
    if PARANOID {
        // SAFETY: the initialized low hunk is still intact.
        unsafe { Hunk_Check() };
    }
    if size < 0 {
        // SAFETY: the caller's C string and C int match the static format.
        unsafe { Sys_Error(c"%s: bad size: %i for %s".as_ptr(), c"Hunk_AllocName".as_ptr(), size, name) };
    }
    let size = layout::hunk_bytes(size);
    // SAFETY: engine-thread snapshot; no callback intervenes on success.
    let (base, marks) = unsafe { (HUNK_BASE, MARKS) };
    if marks.free() < size {
        let kb = marks.size / 1024;
        // SAFETY: diagnostic arguments are C strings and C ints, heap in KB.
        unsafe {
            Sys_Error(
                c"%s: failed on %i bytes for %s\nThe heap is %i KB; start with -heapsize <KB> for more (e.g. -heapsize %i)"
                    .as_ptr(),
                c"Hunk_AllocName".as_ptr(), size, name, kb, kb * 2,
            )
        };
    }
    let h = base.wrapping_add(marks.low as usize).cast::<HunkC>();
    // SAFETY: reserve before moving entries so relocation sees the new boundary.
    unsafe {
        MARKS.low += size;
        cache_free_low(MARKS.low);
    }
    // SAFETY: all overlapping records are gone; the name survives relocation.
    unsafe { init_hunk(h, size, name) }
}

/// # Safety
/// Same thread, size and cache invalidation contract as Hunk_AllocName.
#[no_mangle]
pub unsafe extern "C" fn Hunk_Alloc(size: c_int) -> *mut c_void {
    // SAFETY: forward the caller's contract with a permanent literal.
    unsafe { Hunk_AllocName(size, c"unknown".as_ptr()) }
}

/// # Safety
/// Read the initialized allocator only on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn Hunk_LowMark() -> c_int {
    // SAFETY: no concurrent mark updates on the engine thread.
    unsafe { MARKS.low }
}

/// # Safety
/// On the engine thread, restore a live low mark above the permanent zones.
/// Retire all uses and cache handles in the released range first.
#[no_mangle]
pub unsafe extern "C" fn Hunk_FreeToLowMark(mark: c_int) {
    // SAFETY: snapshot the initialized engine-owned counters.
    let (base, marks) = unsafe { (HUNK_BASE, MARKS) };
    let Some((start, bytes)) = marks.release_low(mark) else {
        // SAFETY: static strings and the requested C int.
        unsafe { Sys_Error(c"%s: bad mark %i".as_ptr(), c"Hunk_FreeToLowMark".as_ptr(), mark) };
    };
    // SAFETY: clear only the relinquished low range before making it available.
    unsafe {
        memset(base.wrapping_add(start as usize).cast(), 0, bytes);
        MARKS.low = mark;
    }
}

/// # Safety
/// The engine thread has finished using any outstanding temporary allocation.
unsafe fn discard_temp() {
    // SAFETY: only the engine thread changes the temporary allocation state.
    if unsafe { HUNK_TEMPACTIVE } {
        // SAFETY: deactivate first so the saved high mark is restored only once.
        unsafe {
            HUNK_TEMPACTIVE = false;
            Hunk_FreeToHighMark(HUNK_TEMPMARK);
        }
    }
}

/// # Safety
/// On the initialized engine thread, stop using temporary data before calling.
#[no_mangle]
pub unsafe extern "C" fn Hunk_HighMark() -> c_int {
    // SAFETY: the caller has released the temporary payload.
    unsafe { discard_temp() };
    // SAFETY: read the mark only after the temporary reservation is gone.
    unsafe { MARKS.high }
}

/// # Safety
/// On the engine thread, restore a live high mark. Retire all uses and cache
/// handles in the released range, including the temporary allocation, first.
#[no_mangle]
pub unsafe extern "C" fn Hunk_FreeToHighMark(mark: c_int) {
    // SAFETY: temporary storage is no longer in use.
    unsafe { discard_temp() };
    // SAFETY: snapshot after the temporary mark has been restored.
    let (base, marks) = unsafe { (HUNK_BASE, MARKS) };
    let Some((start, bytes)) = marks.release_high(mark) else {
        // SAFETY: static strings and the requested C int.
        unsafe { Sys_Error(c"%s: bad mark %i".as_ptr(), c"Hunk_FreeToHighMark".as_ptr(), mark) };
    };
    // SAFETY: this range starts at the old high boundary and ends at the new one.
    unsafe {
        memset(base.wrapping_add(start as usize).cast(), 0, bytes);
        MARKS.high = mark;
    }
}

/// Returns NULL on exhaustion, unlike low-hunk allocation.
///
/// # Safety
/// Same contract as Hunk_AllocName. Release temporary data first; `name`
/// must also survive its release.
#[no_mangle]
pub unsafe extern "C" fn Hunk_HighAllocName(size: c_int, name: *const c_char) -> *mut c_void {
    if size < 0 {
        // SAFETY: static strings and the requested C int.
        unsafe { Sys_Error(c"%s: bad size: %i".as_ptr(), c"Hunk_HighAllocName".as_ptr(), size) };
    }
    // SAFETY: the caller has stopped using temporary data.
    unsafe { discard_temp() };
    if PARANOID {
        // SAFETY: the initialized low hunk is intact.
        unsafe { Hunk_Check() };
    }
    let size = layout::hunk_bytes(size);
    // SAFETY: the engine thread owns the counters.
    let marks = unsafe { MARKS };
    if marks.free() < size {
        // SAFETY: matching static strings and C int; no state borrow spans printing.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%s: failed on %i bytes\n".as_ptr(),
                c"Hunk_HighAllocName".as_ptr(), size);
        }
        return core::ptr::null_mut();
    }
    // SAFETY: reserve first and evict overlapping records before accessing bytes.
    let h = unsafe {
        MARKS.high += size;
        cache_free_high(MARKS.high);
        HUNK_BASE.wrapping_add(MARKS.high_start() as usize).cast::<HunkC>()
    };
    // SAFETY: the aligned reservation is now exclusive and the name still live.
    unsafe { init_hunk(h, size, name) }
}

/// # Safety
/// Same thread, size and invalidation rules as Hunk_HighAllocName. The result
/// expires at the next temporary allocation or high-mark operation.
#[no_mangle]
pub unsafe extern "C" fn Hunk_TempAlloc(size: c_int) -> *mut c_void {
    let size = layout::aligned(size);
    // SAFETY: Hunk_HighMark retires the previous temp before recording the mark.
    unsafe { HUNK_TEMPMARK = Hunk_HighMark() };
    // SAFETY: the caller permits high-hunk growth and the name is permanent.
    let buf = unsafe { Hunk_HighAllocName(size, c"temp".as_ptr()) };
    // SAFETY: the engine owns this flag; even NULL leaves the temp mark active.
    unsafe { HUNK_TEMPACTIVE = true; }
    buf
}

/// # Safety
/// Hunk_AllocName's contract applies to `name` and the terminated length of
/// `s`. The source C string must survive hunk growth and cache relocation.
#[no_mangle]
pub unsafe extern "C" fn Hunk_Strdup(s: *const c_char, name: *const c_char) -> *mut c_char {
    // SAFETY: s is readable through the NUL.
    let sz = unsafe { strlen(s) } + 1;
    // SAFETY: length and name meet the low-hunk allocation contract.
    let ptr = unsafe { Hunk_AllocName(sz as c_int, name) };
    // SAFETY: new writable storage is disjoint from the still-live source.
    unsafe { memcpy(ptr, s.cast(), sz) };
    ptr.cast()
}

//============================================================================
// the cache
//============================================================================

/// # Safety
/// `c` is a linked record on the engine thread. Its handle remains writable
/// and no outstanding payload access can overlap relocation or eviction.
unsafe fn cache_move(c: *mut CacheSystemC) {
    // SAFETY: only read the linked record; its caller-owned handle stays put.
    let (size, user) = unsafe { ((*c).size, (*c).user) };
    // SAFETY: keep the old record linked and exclude the bottom gap.
    let new_cs = unsafe { cache_try_alloc(size, true) };
    if !new_cs.is_null() {
        // SAFETY: the two reservations are disjoint and equally sized. Preserve
        // payload padding and the entire fixed-size name, not the old links.
        unsafe {
            memcpy(new_cs.wrapping_add(1).cast(), c.wrapping_add(1).cast(),
                size as usize - core::mem::size_of::<CacheSystemC>());
            (*new_cs).user = user;
            (*new_cs).name = (*c).name;
        }
    }
    // SAFETY: the handle still names the old record, including on failed moves.
    unsafe { Cache_Free(user) };
    if !new_cs.is_null() {
        // SAFETY: publish the replacement only after unlinking the old record.
        unsafe { (*user).data = new_cs.wrapping_add(1).cast() };
    }
}

/// # Safety
/// The engine thread has reserved the new low range but not overwritten it.
/// Cache records and handles remain live and movable.
unsafe fn cache_free_low(new_low_hunk: c_int) {
    // SAFETY: the committed low mark lies in the caller's arena.
    let boundary = unsafe { HUNK_BASE }.wrapping_add(new_low_hunk as usize);
    loop {
        // SAFETY: refresh the initialized address-list head after each move.
        let c = unsafe { CACHE_HEAD.next };
        if c == &raw mut CACHE_HEAD || c.cast::<u8>() >= boundary {
            return;
        }
        // SAFETY: the overlapping first record is still linked and unmodified.
        unsafe { cache_move(c) };
    }
}

/// # Safety
/// Like cache_free_low, but for a just-reserved high range.
unsafe fn cache_free_high(new_high_hunk: c_int) {
    // SAFETY: the committed high mark lies in the caller's arena.
    let boundary = unsafe { HUNK_BASE.wrapping_add((MARKS.size - new_high_hunk) as usize) };
    let mut prev = core::ptr::null_mut();
    loop {
        // SAFETY: refresh the initialized tail after each relocation or eviction.
        let c = unsafe { CACHE_HEAD.prev };
        if c == &raw mut CACHE_HEAD {
            return;
        }
        // SAFETY: c is a linked record; size includes its header.
        let bytes = unsafe { (*c).size };
        if c.cast::<u8>().wrapping_add(bytes as usize) <= boundary {
            return;
        }
        if c == prev {
            // SAFETY: the tail could not move clear; its handle is still live.
            unsafe { Cache_Free((*c).user) };
        } else {
            // SAFETY: the high allocation has not written to the record yet.
            unsafe { cache_move(c) };
            prev = c;
        }
    }
}

/// # Safety
/// The engine thread owns the LRU chain; `cs` is a linked, writable record.
unsafe fn cache_unlink_lru(cs: *mut CacheSystemC) {
    // SAFETY: these are the record's own LRU links, not its address links.
    let (next, prev) = unsafe { ((*cs).lru_next, (*cs).lru_prev) };
    if next.is_null() || prev.is_null() {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: NULL link".as_ptr(), c"Cache_UnlinkLRU".as_ptr()) };
    }
    // SAFETY: neighbors are live and can both be the sentinel. Use raw stores.
    unsafe {
        (*next).lru_prev = prev;
        (*prev).lru_next = next;
        (*cs).lru_prev = core::ptr::null_mut();
        (*cs).lru_next = core::ptr::null_mut();
    }
}

/// # Safety
/// The engine thread owns the initialized list and the detached `cs` record.
unsafe fn cache_make_lru(cs: *mut CacheSystemC) {
    // SAFETY: both initialized link fields belong to this record.
    let (next, prev) = unsafe { ((*cs).lru_next, (*cs).lru_prev) };
    if !next.is_null() || !prev.is_null() {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: active link".as_ptr(), c"Cache_MakeLRU".as_ptr()) };
    }
    // SAFETY: splice before the first LRU entry, possibly the sentinel itself.
    unsafe {
        (*CACHE_HEAD.lru_next).lru_prev = cs;
        (*cs).lru_next = CACHE_HEAD.lru_next;
        (*cs).lru_prev = &raw mut CACHE_HEAD;
        CACHE_HEAD.lru_next = cs;
    }
}

/// # Safety
/// Engine-thread access to an initialized address and LRU list. `size` includes
/// a header and padding. While moving, the original record is still linked.
/// The caller must finish the handle association before returning to C.
unsafe fn cache_try_alloc(size: c_int, moving: bool) -> *mut CacheSystemC {
    let head = &raw mut CACHE_HEAD;
    // SAFETY: snapshot the arena and list cursor; no callback during the search.
    let (base, marks, mut cursor) = unsafe { (HUNK_BASE, MARKS, CACHE_HEAD.next) };
    if !moving && cursor == head && marks.free() < size {
        // SAFETY: matching static strings and rounded C int.
        unsafe {
            Sys_Error(
                c"%s: out of hunk memory (failed to allocate %i bytes)".as_ptr(),
                c"Cache_TryAlloc".as_ptr(), size,
            )
        };
    }
    let records = core::iter::from_fn(|| {
        let cs = cursor;
        if cs == head {
            return None;
        }
        // SAFETY: all non-sentinel links point into the same C-int-sized
        // allocation as base. No records are moved until the search ends.
        let (offset, bytes) = unsafe {
            cursor = (*cs).next;
            (cs.cast::<u8>().offset_from(base) as c_int, (*cs).size)
        };
        Some((cs, offset, bytes))
    });
    let Some((start, next)) = marks.cache_fit(records, head, size, moving) else {
        return core::ptr::null_mut();
    };
    let cs = base.wrapping_add(start as usize).cast::<CacheSystemC>();
    // SAFETY: the aligned gap includes a complete header. Only clear the header;
    // the address links work unchanged for the empty list and the tail gap.
    unsafe {
        memset(cs.cast(), 0, core::mem::size_of::<CacheSystemC>());
        (*cs).size = size;
        (*cs).next = next;
        (*cs).prev = (*next).prev;
        (*(*next).prev).next = cs;
        (*next).prev = cs;
    }
    // SAFETY: the fresh header's LRU links are both null.
    unsafe { cache_make_lru(cs) };
    cs
}

/// # Safety
/// The engine thread has released all cache data borrows. Each registered
/// handle is still writable at its original address.
#[no_mangle]
pub unsafe extern "C" fn Cache_Flush() {
    loop {
        // SAFETY: the initialized list stays live, but its first link changes.
        let first = unsafe { CACHE_HEAD.next };
        if first == &raw mut CACHE_HEAD {
            break;
        }
        // SAFETY: this non-sentinel record has a live caller-owned handle.
        unsafe { Cache_Free((*first).user) };
    }
}

/// # Safety
/// Use the engine thread with the allocator and console initialized.
#[no_mangle]
pub unsafe extern "C" fn Cache_Report() {
    // SAFETY: take the counters by value before re-entering the console.
    let marks = unsafe { MARKS };
    // SAFETY: the static format takes one promoted double.
    unsafe { CON_Printf(PRINT_DEVEL, c"%4.1f megabyte data cache\n".as_ptr(), marks.cache_mib()) };
}

/// # Safety
/// On the engine thread, `c` must be a writable handle with unchanged data.
/// Stop using its payload before eviction.
#[no_mangle]
pub unsafe extern "C" fn Cache_Free(c: *mut CacheUserC) {
    // SAFETY: c is the original caller-owned handle.
    let data = unsafe { (*c).data };
    if data.is_null() {
        // SAFETY: static format and function name.
        unsafe { Sys_Error(c"%s: not allocated".as_ptr(), c"Cache_Free".as_ptr()) };
    }
    let cs = data.cast::<CacheSystemC>().wrapping_sub(1);
    // SAFETY: the payload immediately follows a linked record. Unlink from
    // address order and invalidate the handle without freeing either object.
    unsafe {
        (*(*cs).prev).next = (*cs).next;
        (*(*cs).next).prev = (*cs).prev;
        (*cs).next = core::ptr::null_mut();
        (*cs).prev = core::ptr::null_mut();
        (*c).data = core::ptr::null_mut();
    }
    // SAFETY: the record remains linked in the separate LRU list.
    unsafe { cache_unlink_lru(cs) };
}

/// # Safety
/// Pass a live engine-thread handle, empty or still pointing to its original
/// cache-managed payload. Recheck after any allocation that can move or evict it.
#[no_mangle]
pub unsafe extern "C" fn Cache_Check(c: *mut CacheUserC) -> *mut c_void {
    // SAFETY: c is readable even on a cache miss.
    let data = unsafe { (*c).data };
    if data.is_null() {
        return data;
    }
    let hit = data.cast::<CacheSystemC>().wrapping_sub(1);
    // SAFETY: the header immediately precedes this hit. Detach it before
    // promoting it to the LRU head; neither operation changes the handle.
    unsafe {
        cache_unlink_lru(hit);
        cache_make_lru(hit);
    }
    data
}

/// # Safety
/// On the initialized engine thread, `c` must be an empty, writable handle
/// that stays at its address until eviction or Cache_Free. `name` is a C
/// string live through eviction. No cache payload borrows may survive this
/// call, and a positive request including header and rounding must fit a C int.
#[no_mangle]
pub unsafe extern "C" fn Cache_Alloc(
    c: *mut CacheUserC,
    size: c_int,
    name: *const c_char,
) -> *mut c_void {
    // SAFETY: c is initialized caller-owned storage.
    if !unsafe { (*c).data }.is_null() {
        // SAFETY: static format and the caller's C string.
        unsafe { Sys_Error(c"%s: %s is already allocated".as_ptr(), c"Cache_Alloc".as_ptr(), name) };
    }
    if size <= 0 {
        // SAFETY: the caller's C string and C int match the static format.
        unsafe { Sys_Error(c"%s: bad size %i for %s".as_ptr(), c"Cache_Alloc".as_ptr(), size, name) };
    }
    let size = layout::cache_bytes(size);
    loop {
        // SAFETY: the positive request now includes header and alignment.
        let cs = unsafe { cache_try_alloc(size, false) };
        if !cs.is_null() {
            // SAFETY: this fresh header has a fixed-size name and no owner.
            // Associate the caller's stable handle before exposing the entry.
            unsafe {
                q_strlcpy((&raw mut (*cs).name).cast(), name, CACHENAME_LEN);
                (*c).data = cs.wrapping_add(1).cast();
                (*cs).user = c;
            }
            break;
        }
        // SAFETY: the initialized LRU tail is refreshed after each eviction.
        let tail = unsafe { CACHE_HEAD.lru_prev };
        if tail == &raw mut CACHE_HEAD {
            // SAFETY: static format and function name.
            unsafe { Sys_Error(c"%s: out of memory".as_ptr(), c"Cache_Alloc".as_ptr()) };
        }
        // SAFETY: this non-sentinel tail owns a live handle; eviction is allowed.
        unsafe { Cache_Free((*tail).user) };
    }
    // SAFETY: c is now associated with the new linked record.
    unsafe { Cache_Check(c) }
}

//============================================================================
// initialization
//============================================================================

/// # Safety
/// The engine thread has initialized the hunk and cache. `name` is permanent,
/// `id` and `magic` are unique, and `size` fits both zone and block headers.
unsafe fn memory_init_zone(name: *const c_char, id: c_int, magic: c_int, size: c_int) {
    // SAFETY: the first reservation fits one aligned registry entry.
    let z = unsafe { Hunk_AllocName(core::mem::size_of::<ZonelistC>() as c_int, name) }
        .cast::<ZonelistC>();
    // SAFETY: the entry is exclusive and unpublished during initialization.
    unsafe {
        (*z).id = id;
        (*z).magic = magic;
        (*z).name = name;
    }
    // SAFETY: the second reservation contains the zone header and initial block.
    let zone = unsafe { Hunk_AllocName(size, name) }.cast::<MemZoneC>();
    let block = zone.wrapping_add(1).cast::<MemBlockC>();
    // SAFETY: set up the sentinel inside the fresh zeroed zone header.
    let head = unsafe {
        (*z).zone = zone;
        (*zone).blocklist.next = block;
        (*zone).blocklist.prev = block;
        (*zone).blocklist.tag = 1;
        (*zone).rover = block;
        &raw mut (*zone).blocklist
    };
    // SAFETY: the initial free block takes all remaining bytes. Publish only
    // after both links point back to the initialized sentinel.
    unsafe {
        (*block).prev = head;
        (*block).next = head;
        (*block).tag = 0;
        (*block).magic = magic;
        (*block).size = size - core::mem::size_of::<MemZoneC>() as c_int;
        (*z).next = ZONELIST;
        ZONELIST = z;
    }
}

/// # Safety
/// Call once on the engine thread. `buf` supplies one writable allocation of
/// `size` bytes, both ends 16-byte aligned, for the allocator's lifetime. Keep
/// host_parms and its argv strings live during startup. Any -zone override
/// must specify a positive KiB count representable with hunk overhead in a
/// C int. The engine must serialize allocator and handle access thereafter.
#[no_mangle]
pub unsafe extern "C" fn Memory_Init(buf: *mut c_void, size: c_int) {
    let head = &raw mut CACHE_HEAD;
    // SAFETY: exclusive startup. Initialize both rings even on servers:
    // every low hunk allocation inspects the cache before writing.
    unsafe {
        HUNK_BASE = buf.cast();
        MARKS = layout::Marks { size, low: 0, high: 0 };
        CACHE_HEAD.next = head;
        CACHE_HEAD.prev = head;
        CACHE_HEAD.lru_next = head;
        CACHE_HEAD.lru_prev = head;
    }
    // SAFETY: static option name and initialized engine command line.
    let p = unsafe { COM_CheckParm(c"-zone".as_ptr()) };
    // SAFETY: COM_CheckParm returns zero or an argv index; check for its value.
    let kb = if p != 0 && p < unsafe { (*host_parms).argc } - 1 {
        // SAFETY: the following argv entry is a live C string. Keep libc's
        // decimal-prefix and whitespace semantics.
        Some(unsafe { atoi(*(*host_parms).argv.add(p as usize + 1)) })
    } else {
        None
    };
    let zonesize = layout::main_bytes(kb);
    // SAFETY: the main zone has a permanent name and a valid configured size.
    unsafe { memory_init_zone(MAINZONE.as_ptr(), Z_MAINZONE, ZMAGIC, zonesize) };
    // SAFETY: consult the live mode on the client thread only.
    if SECONDARY_BYTES > 0 && !unsafe { dedicated() } {
        // SAFETY: the fixed secondary zone has its own id, magic and static name.
        unsafe { memory_init_zone(SEC_ZONE.as_ptr(), Z_SECZONE, ZMAGIC2, SECONDARY_BYTES) };
    }
    if crate::CLIENT {
        // SAFETY: zones and both cache rings are ready before command registration
        // can allocate. The engine invokes the permanent callback on this thread.
        unsafe { Cmd_AddCommand(c"flush".as_ptr(), Some(Cache_Flush)) };
    }
}
