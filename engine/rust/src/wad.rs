// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/wad.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
//
// wad.c loads gfx.wad -- the tinyfont, conchars, backtile and menu pictures the
// client and the menu draw -- and then edits the *mapped bytes* rather than
// copying them.  Four properties of the C original shape this port.
//
// 1. Every caller of W_LoadWadFile, W_GetLumpName and SwapPic is client-only.
//    The gate expects one definition in hexenwail and at most one in h2ded
//    and hwsv. The frozen fixture is generated with the client layout.
//
// 2. The mutation is in place, inside the zone allocation.  W_CleanupName is
//    documented "Can safely be performed in place" and the call site marks it
//    "CAUTION: in-place editing!!!": it writes lowercased, zero-padded names
//    straight into the mapped lump table, and SwapPic byte-swaps each TYP_QPIC
//    lump's width and height in the mapped data.  Both are observable to every
//    later reader of `wad_base`, so this module keeps a raw pointer and writes
//    through it; it does not copy the wad into Rust-owned memory.
//
// 3. The three exported globals keep the C's exact types and linkage:
//    `int wad_numlumps`, `lumpinfo_t *wad_lumps`, `byte *wad_base`.  Nothing
//    outside wad.c reads them in this tree, but they are part of the header's
//    ABI (wad.h) and of the mapped-image story: wad_lumps points into wad_base.
//    The failure paths do NOT reset them -- the C calls Sys_Error, which never
//    returns, so a failed load leaves wad_numlumps and wad_lumps describing the
//    previous wad while wad_base already points at the failed mapping.  That
//    half-updated state is reachable only through a fatal diagnostic, and it is
//    reproduced rather than tidied up.
//
// 4. Every offset that comes out of the file is treated as a byte offset, not
//    as the address of a `LumpInfoC`/`QPicC` that is known to be aligned.  The
//    C casts to the struct pointer and dereferences, which makes alignment a
//    caller precondition; in Rust that same dereference would be undefined
//    behaviour. Read header words unaligned and walk the table as byte arrays,
//    using the C field offsets even for odd table starts (issue #249).
//
// LittleLong is a compile-time macro in the C (common/q_endian.h: on a
// little-endian host it is the identity, on a big-endian host it is LongSwap).
// The port keeps that shape: `little_long` swaps under cfg(target_endian) and
// is deliberately not a no-op on a big-endian host.  Endianness is therefore a
// property of the bytes that were read, not of the field that held them, which
// is why every read goes through it explicitly.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void};
#[cfg(not(feature = "quakefs"))]
use core::ffi::c_uint;

/// `TYP_QPIC` from engine/h2shared/wad.h.  The one lump type W_LoadWadFile
/// byte-swaps in place; every other type is left as it was mapped.
const TYP_QPIC: c_char = 66;

/// `lumpinfo_t->name`: W_CleanupName walks all 16 bytes, not up to the NUL.
const NAME_LEN: usize = 16;

//============================================================================
// the on-disk and in-header layouts
//============================================================================

/// `wadinfo_t` from engine/h2shared/wad.h.
#[repr(C)]
pub struct WadInfoC {
    pub identification: [c_char; 4],
    pub numlumps: c_int,
    pub infotableofs: c_int,
}

/// `lumpinfo_t` from engine/h2shared/wad.h.  This is also the on-disk entry
/// layout, so the replay checks every field offset, not only the total size.
#[repr(C)]
pub struct LumpInfoC {
    pub filepos: c_int,
    pub disksize: c_int,
    pub size: c_int,
    pub type_: c_char,
    pub compression: c_char,
    pub pad1: c_char,
    pub pad2: c_char,
    pub name: [c_char; NAME_LEN],
}

/// `qpic_t` from engine/h2shared/wad.h -- the header of a TYP_QPIC lump.  Only
/// width and height are byte-swapped; `data` is variably sized and is left
/// alone.
#[repr(C)]
pub struct QPicC {
    pub width: c_int,
    pub height: c_int,
    pub data: [u8; 4],
}

const _: () = {
    assert!(core::mem::offset_of!(WadInfoC, identification) == 0);
    assert!(core::mem::offset_of!(WadInfoC, numlumps) == 4);
    assert!(core::mem::offset_of!(WadInfoC, infotableofs) == 8);
    assert!(core::mem::size_of::<WadInfoC>() == 12);

    assert!(core::mem::offset_of!(LumpInfoC, filepos) == 0);
    assert!(core::mem::offset_of!(LumpInfoC, disksize) == 4);
    assert!(core::mem::offset_of!(LumpInfoC, size) == 8);
    assert!(core::mem::offset_of!(LumpInfoC, type_) == 12);
    assert!(core::mem::offset_of!(LumpInfoC, compression) == 13);
    assert!(core::mem::offset_of!(LumpInfoC, pad1) == 14);
    assert!(core::mem::offset_of!(LumpInfoC, pad2) == 15);
    assert!(core::mem::offset_of!(LumpInfoC, name) == 16);
    assert!(core::mem::size_of::<LumpInfoC>() == 32);
    assert!(core::mem::align_of::<LumpInfoC>() == 4);

    assert!(core::mem::offset_of!(QPicC, width) == 0);
    assert!(core::mem::offset_of!(QPicC, height) == 4);
    assert!(core::mem::offset_of!(QPicC, data) == 8);
    assert!(core::mem::size_of::<QPicC>() == 12);
};

// The replay checks these layouts against the C records from wad.h.
#[no_mangle]
pub extern "C" fn WadInfoC_sizeof() -> usize {
    core::mem::size_of::<WadInfoC>()
}

#[no_mangle]
pub extern "C" fn WadInfoC_offsetof_identification() -> usize {
    core::mem::offset_of!(WadInfoC, identification)
}

#[no_mangle]
pub extern "C" fn WadInfoC_offsetof_numlumps() -> usize {
    core::mem::offset_of!(WadInfoC, numlumps)
}

#[no_mangle]
pub extern "C" fn WadInfoC_offsetof_infotableofs() -> usize {
    core::mem::offset_of!(WadInfoC, infotableofs)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_sizeof() -> usize {
    core::mem::size_of::<LumpInfoC>()
}

#[no_mangle]
pub extern "C" fn LumpInfoC_alignof() -> usize {
    core::mem::align_of::<LumpInfoC>()
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_filepos() -> usize {
    core::mem::offset_of!(LumpInfoC, filepos)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_disksize() -> usize {
    core::mem::offset_of!(LumpInfoC, disksize)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_size() -> usize {
    core::mem::offset_of!(LumpInfoC, size)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_type() -> usize {
    core::mem::offset_of!(LumpInfoC, type_)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_compression() -> usize {
    core::mem::offset_of!(LumpInfoC, compression)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_pad1() -> usize {
    core::mem::offset_of!(LumpInfoC, pad1)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_pad2() -> usize {
    core::mem::offset_of!(LumpInfoC, pad2)
}

#[no_mangle]
pub extern "C" fn LumpInfoC_offsetof_name() -> usize {
    core::mem::offset_of!(LumpInfoC, name)
}

#[no_mangle]
pub extern "C" fn QPicC_sizeof() -> usize {
    core::mem::size_of::<QPicC>()
}

#[no_mangle]
pub extern "C" fn QPicC_alignof() -> usize {
    core::mem::align_of::<QPicC>()
}

#[no_mangle]
pub extern "C" fn QPicC_offsetof_width() -> usize {
    core::mem::offset_of!(QPicC, width)
}

#[no_mangle]
pub extern "C" fn QPicC_offsetof_height() -> usize {
    core::mem::offset_of!(QPicC, height)
}

#[no_mangle]
pub extern "C" fn QPicC_offsetof_data() -> usize {
    core::mem::offset_of!(QPicC, data)
}

/// `LittleLong` as the C macro expands on this host, so the differential
/// harness can compare the two directly instead of only through a decoded
/// field.  On a little-endian host that is the identity; on a big-endian host
/// it is LongSwap, which `swap_bytes` reproduces bit for bit (LongSwap builds
/// the value out of the four bytes with shifts, so the sign bit travels with
/// them).
#[no_mangle]
pub extern "C" fn Wad_LittleLong(v: c_int) -> c_int {
    little_long(v)
}

use image::little_long;

mod image {
    #![forbid(unsafe_code)]

    use super::{LumpInfoC, NAME_LEN, TYP_QPIC};
    use core::ffi::c_int;
    use core::mem::{offset_of, size_of};

    pub(super) type Entry = [u8; size_of::<LumpInfoC>()];
    const FILEPOS: usize = offset_of!(LumpInfoC, filepos);
    const SIZE: usize = offset_of!(LumpInfoC, size);
    const NAME: usize = offset_of!(LumpInfoC, name);

    #[inline]
    pub(super) fn little_long(v: c_int) -> c_int {
        c_int::from_le(v)
    }

    // A full name has no terminator. Never compare beyond the 16-byte field.
    #[allow(non_snake_case)]
    pub(super) fn W_CleanupName(name: &mut [u8]) {
        let mut i = 0;
        while i < NAME_LEN {
            let c = name[i];
            if c == 0 {
                break;
            }
            name[i] = if (b'A'..=b'Z').contains(&c) {
                c + (b'a' - b'A')
            } else {
                c
            };
            i += 1;
        }
        name[i..].fill(0);
    }

    fn swap_word(entry: &mut Entry, offset: usize) -> c_int {
        let bytes = &mut entry[offset..offset + size_of::<c_int>()];
        let value = little_long(c_int::from_ne_bytes(bytes[..].try_into().unwrap()));
        bytes.copy_from_slice(&value.to_ne_bytes());
        value
    }

    pub(super) fn prepare(entry: &mut Entry) -> Option<c_int> {
        let filepos = swap_word(entry, FILEPOS);
        swap_word(entry, SIZE);
        W_CleanupName(&mut entry[NAME..]);
        (entry[offset_of!(LumpInfoC, type_)] == TYP_QPIC as u8).then_some(filepos)
    }

    pub(super) fn find(entries: &[Entry], clean: &[u8; NAME_LEN]) -> Option<usize> {
        entries.iter().position(|entry| &entry[NAME..] == clean)
    }
}

//============================================================================
// the exported state
//============================================================================

/// `int wad_numlumps` -- the number of lumps in the wad last successfully
/// loaded, still holding the previous wad's count if the load failed.
#[no_mangle]
pub static mut wad_numlumps: c_int = 0;

/// `lumpinfo_t *wad_lumps` -- the lump table, inside `wad_base`.
#[no_mangle]
pub static mut wad_lumps: *mut LumpInfoC = core::ptr::null_mut();

/// `byte *wad_base` -- the mapped wad, or NULL before the first load.  The C
/// initialiser is `= NULL`; this is the same value in .bss.
#[no_mangle]
pub static mut wad_base: *mut u8 = core::ptr::null_mut();

#[cfg(feature = "quakefs")]
use crate::quakefs::FS_LoadMallocFile;
extern "C" {
    /// engine/h2shared/quakefs.h.  Returns the wad in malloc'd memory, or NULL.
    /// The C heap rather than the secondary zone, as wad.c: a mod's bigger
    /// gfx.wad must not be able to outgrow a fixed 256 KB zone and abort the
    /// engine (GitHub #126).
    #[cfg(not(feature = "quakefs"))]
    fn FS_LoadMallocFile(path: *const c_char, path_id: *mut c_uint) -> *mut u8;

    /// libc: the release for FS_LoadMallocFile's buffer.
    fn free(ptr: *mut c_void);

    /// engine/h2shared/common.h, FUNC_NORETURN: the fatal paths below never
    /// return, which is why the state they leave behind is the state the
    /// engine dies with rather than a state any caller can observe and repair.
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

//============================================================================
// loading
//============================================================================

/// `W_LoadWadFile`
///
/// # Safety
/// Run on the engine thread with no outstanding users of the previous WAD.
/// `filename` must be a live C string independent of that mapping. The loader
/// supplies a malloc-owned image: the ID must be readable, and WAD2 images
/// must contain the header, declared table and every referenced QPIC header.
#[no_mangle]
pub unsafe extern "C" fn W_LoadWadFile(filename: *const c_char) {
    // SAFETY: the engine owns the previous allocation exclusively.
    if !unsafe { wad_base }.is_null() {
        // SAFETY: the non-null base is the original malloc pointer.
        unsafe { free(wad_base.cast::<c_void>()); }
    }

    // path_id is NULL: the C passes it and never looks at it.
    // SAFETY: the filename survives the load; no path ID is requested.
    let base = unsafe { FS_LoadMallocFile(filename, core::ptr::null_mut()) };
    // SAFETY: publish even a failed mapping before invoking the fatal hook.
    unsafe { wad_base = base };
    if base.is_null() {
        // The old buffer is already released, but wad_base now holds the NULL
        // the call returned -- the C writes it before testing.
        // SAFETY: both %s arguments are live C strings.
        unsafe {
            Sys_Error(c"%s: couldn't load %s".as_ptr(), c"W_LoadWadFile".as_ptr(), filename);
        }
    }

    // Identification is read as four plain chars, not through LittleLong:
    // the check is byte-order independent on purpose, and "2DAW" -- the same
    // four bytes reversed -- is rejected here too.  Read unaligned: `wad_base`
    // is a byte mapping, so nothing guarantees `wadinfo_t`'s alignment.
    // SAFETY: the loader supplies at least the four identification bytes.
    let identification = unsafe { base.cast::<[c_char; 4]>().read_unaligned() };
    if identification[0] != b'W' as c_char
        || identification[1] != b'A' as c_char
        || identification[2] != b'D' as c_char
        || identification[3] != b'2' as c_char
    {
        // SAFETY: filename is the live string for the single %s.
        unsafe { Sys_Error(c"Wad file %s doesn't have WAD2 id\n".as_ptr(), filename) };
    }

    // SAFETY: WAD2 guarantees the rest of the header. No alignment required.
    let header = unsafe { base.cast::<WadInfoC>().read_unaligned() };
    let count = little_long(header.numlumps);
    let infotableofs = little_long(header.infotableofs);
    let table = base.wrapping_offset(infotableofs as isize).cast::<LumpInfoC>();
    // SAFETY: engine-thread publication; no callback observes a partial pair.
    unsafe {
        wad_numlumps = count;
        wad_lumps = table;
    }

    for i in 0..count {
        // SAFETY: the declared table contains this entry. The array is byte
        // aligned and its borrow ends before touching any picture bytes.
        let entry = unsafe { &mut *table.cast::<image::Entry>().add(i as usize) };
        if let Some(filepos) = image::prepare(entry) {
            let pic = base.wrapping_offset(filepos as isize).cast::<QPicC>();
            // SAFETY: the mapped QPIC header is writable and may be unaligned.
            unsafe { SwapPic(pic) };
        }
    }
}

//============================================================================
// lookup
//============================================================================

/// `W_GetLumpinfo`
///
/// # Safety
/// `name` must be a C string. Access the live WAD only on the engine thread;
/// the returned possibly unaligned pointer expires on the next load.
#[no_mangle]
pub unsafe extern "C" fn W_GetLumpinfo(name: *const c_char) -> *mut LumpInfoC {
    // SAFETY: the caller supplies a terminated name.
    let bytes = unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes();
    let mut clean = [0; NAME_LEN];
    let n = bytes.len().min(NAME_LEN);
    clean[..n].copy_from_slice(&bytes[..n]);
    image::W_CleanupName(&mut clean);

    // SAFETY: a successful load publishes the table and count together.
    let (count, table) = unsafe { (wad_numlumps, wad_lumps) };
    if count > 0 {
        // SAFETY: the live mapping spans all entries, even at odd offsets.
        let entries = unsafe { core::slice::from_raw_parts(table.cast::<image::Entry>(), count as usize) };
        if let Some(i) = image::find(entries, &clean) {
            return table.wrapping_add(i);
        }
    }

    // SAFETY: both %s arguments are terminated. Report the original name.
    unsafe {
        Sys_Error(
            c"%s: %s not found".as_ptr(),
            c"W_GetLumpinfo".as_ptr(),
            name,
        );
    }
}

/// `W_GetLumpName` -- a pointer into the mapping, not a copy.
///
/// # Safety
/// Same requirements as `W_GetLumpinfo`. Use the result only within the
/// mapped lump, before the next WAD load.
#[no_mangle]
pub unsafe extern "C" fn W_GetLumpName(name: *const c_char) -> *mut c_void {
    // SAFETY: the caller meets the lookup contract; failure never returns.
    let lump = unsafe { W_GetLumpinfo(name) };
    // SAFETY: filepos is the first word of this live, possibly odd entry.
    let filepos = unsafe { lump.cast::<c_int>().read_unaligned() };
    // SAFETY: no intervening reload; this is the same mapping.
    unsafe { wad_base }
        .wrapping_offset(filepos as isize)
        .cast::<c_void>()
}

// `W_GetLumpNum` is `#if 0` in the C original ("no callers") and stays out of
// the port for the same reason.

//============================================================================
// automatic byte swapping
//============================================================================

/// `SwapPic` -- called from W_LoadWadFile and directly from gl_draw.c, draw.c
/// and menu.c, so it is part of the same ABI and lives with the rest of the
/// port.  It swaps the two header words in place and leaves `data` alone.
///
/// # Safety
/// `pic` must allow exclusive access to two initialized header words.
#[no_mangle]
pub unsafe extern "C" fn SwapPic(pic: *mut QPicC) {
    let base = pic.cast::<u8>();
    let width = base.wrapping_add(core::mem::offset_of!(QPicC, width)).cast::<c_int>();
    let height = base.wrapping_add(core::mem::offset_of!(QPicC, height)).cast::<c_int>();

    // SAFETY: the caller provides exactly these two writable words; neither
    // access assumes alignment and the variable-sized pixel data is untouched.
    unsafe {
        core::ptr::write_unaligned(width, little_long(core::ptr::read_unaligned(width)));
        core::ptr::write_unaligned(height, little_long(core::ptr::read_unaligned(height)));
    }
}
