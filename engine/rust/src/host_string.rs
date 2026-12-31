// SPDX-License-Identifier: GPL-2.0-or-later
//
// Indexed string resources shared between the client and servers.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint, c_void, CStr};
use core::ptr::{self, null_mut};

#[forbid(unsafe_code)]
mod tables;

pub(super) use crate::print_flags::PRINT_DEVEL;
const STRINGS: &CStr = c"strings.txt";

extern "C" {
    static mut fs_gamedir_nopath: [c_char; 64];
    fn FS_GetGamedirPathID() -> c_uint;
    fn FS_GetPortalsPathID() -> c_uint;
    fn FS_LoadHunkFile(name: *const c_char, path: *mut c_uint) -> *mut u8;
    fn FS_LoadHunkFileFromOSPath(name: *const c_char) -> *mut u8;
    fn PR_BundleDir() -> *const c_char;
    fn q_snprintf(dst: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;
    fn malloc(size: usize) -> *mut c_void;
    pub(super) fn FS_FileExists(name: *const c_char, path: *mut c_uint) -> c_int;
    pub(super) fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
    pub(super) fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void;
    pub(super) fn CON_Printf(flags: c_uint, format: *const c_char, ...);
}

#[forbid(unsafe_code)]
mod lines {
    use core::ffi::c_int;
    use core::mem::MaybeUninit;

    // Only terminated lines count, including blank slots. The first CR or
    // LF sets the delimiter; the other byte in a pair advances the start.
    pub(super) fn measure(bytes: impl Iterator<Item = u8>) -> Option<(u8, usize, c_int)> {
        let mut delimiter = 0;
        let mut count = 0usize;
        for ch in bytes {
            if matches!(ch, b'\r' | b'\n') && (delimiter == 0 || ch == delimiter) {
                delimiter = ch;
                count += 1;
            }
        }
        if count == 0 {
            return None;
        }
        // Keep the spare slot and leave room for the hunk's 32-byte header
        // and 16-byte alignment in the allocator's signed size arithmetic.
        let size = (count + 1).checked_mul(size_of::<c_int>())?;
        if size > c_int::MAX as usize - 32 - 15 {
            return None;
        }
        Some((delimiter, count, size as c_int))
    }

    pub(super) fn split(
        bytes: &mut [u8], index: &mut [MaybeUninit<c_int>], delimiter: u8, carets: bool,
    ) {
        let mut start = 0;
        let mut row = 0;
        for (i, ch) in bytes.iter_mut().enumerate() {
            if matches!(*ch, b'\r' | b'\n') {
                if *ch == delimiter {
                    index[row].write(start);
                    row += 1;
                    start = (i + 1) as c_int;
                } else {
                    start += 1;
                }
                *ch = 0;
            } else if carets && *ch == b'^' {
                *ch = b'\n';
            }
        }
    }
}

// Both arrays live on the map hunk. The VM keeps pointers into the text
// until the map is cleared; neither array moves when a menu opens.
#[derive(Clone, Copy)]
pub(super) struct Lines {
    data: *const c_char,
    index: *const c_int,
}

impl Lines {
    pub(super) const EMPTY: Self = Self { data: ptr::null(), index: ptr::null() };

    /// # Safety
    /// Both map allocations must still be live and `idx` in the range
    /// `0..count` returned by the same parse.
    pub(super) unsafe fn get(self, idx: c_int) -> *const c_char {
        // SAFETY: split wrote one in-buffer start offset per counted row.
        let offset = unsafe { *self.index.add(idx as usize) };
        unsafe { self.data.add(offset as usize) }
    }

    /// # Safety
    /// `data` must be an exclusively writable, terminated map buffer that
    /// remains live across hunk allocation and all subsequent string uses.
    /// The host thread must own the active hunk.
    pub(super) unsafe fn parse(data: *mut c_char, carets: bool, tag: &CStr) -> (Self, c_int) {
        let bytes = data.cast::<u8>();
        let mut len = 0;
        let input = core::iter::from_fn(|| {
            // SAFETY: increment only for non-NUL bytes in the supplied C
            // string. The single pass measures its length and counts rows.
            let ch = unsafe { *bytes.add(len) };
            if ch == 0 {
                return None;
            }
            len += 1;
            Some(ch)
        });
        let Some((delimiter, count, size)) = lines::measure(input) else {
            return (Self::EMPTY, 0);
        };
        if len > c_int::MAX as usize {
            return (Self::EMPTY, 0);
        }

        // SAFETY: the hunk returns fresh aligned storage or terminates. No
        // borrow of the map buffer is held across the allocation.
        let index = unsafe { Hunk_AllocName(size, tag.as_ptr()) }.cast::<c_int>();
        // SAFETY: the input length excludes its NUL; the separate index has
        // room for all counted offsets, initialized by split before publication.
        let text = unsafe { core::slice::from_raw_parts_mut(bytes, len) };
        let offsets = unsafe { core::slice::from_raw_parts_mut(index.cast(), count) };
        lines::split(text, offsets, delimiter, carets);
        (Self { data, index }, count as c_int)
    }
}

static mut HOST: Lines = Lines::EMPTY;
#[no_mangle]
pub static mut host_string_count: c_int = 0;

/// # Safety
/// The host thread must serialize changes to the map's string table.
#[no_mangle]
pub unsafe extern "C" fn Host_ClearStrings() {
    // SAFETY: invalidate the table and count together before hunk teardown.
    unsafe { HOST = Lines::EMPTY };
    unsafe { host_string_count = 0 };
}

/// # Safety
/// Requires `Lines::parse`'s exclusive map buffer and hunk. Preserve the
/// buffer until all clients of the published string pointers are finished.
#[no_mangle]
pub unsafe extern "C" fn Host_ParseStrings(data: *mut c_char, caret_newlines: c_int) -> c_int {
    // SAFETY: clear the old publication before allocating the new index.
    unsafe { Host_ClearStrings() };
    let (lines, count) = unsafe { Lines::parse(data, caret_newlines != 0, c"string_index") };
    if count != 0 {
        // SAFETY: publish both fields before console reentry. The single
        // integer conversion takes the local count, not a borrowed global.
        unsafe {
            HOST = lines;
            host_string_count = count;
            CON_Printf(PRINT_DEVEL, c"Read in %d string lines\n".as_ptr(), count);
        }
    }
    count
}

/// # Safety
/// On the host thread, `idx` must be in `0..host_string_count`. The result
/// borrows map storage and may not be used after the map hunk is cleared.
#[no_mangle]
pub unsafe extern "C" fn Host_GetString(idx: c_int) -> *const c_char {
    // SAFETY: the caller supplies an index for this published table.
    let lines = unsafe { HOST };
    unsafe { lines.get(idx) }
}

/// The built-in tables include a trailing NUL. Both the menu and the hunk
/// readers split the text in place, so each needs its own writable copy.
///
/// # Safety
/// For a hunk copy the host must own the allocator and `name` must be a
/// terminated tag. Only pass generated tables that fit the hunk's signed size.
unsafe fn copy_table(src: &'static [u8], name: *const c_char, use_malloc: bool) -> *mut c_char {
    let dst = if use_malloc {
        // SAFETY: request the full table length including its terminator.
        unsafe { malloc(src.len()) }
    } else {
        // SAFETY: the generated table fits and the supplied tag is live.
        unsafe { Hunk_AllocName(src.len() as c_int, name) }
    };
    if !dst.is_null() {
        // SAFETY: a successful fresh allocation cannot overlap static bytes.
        unsafe { ptr::copy_nonoverlapping(src.as_ptr(), dst.cast(), src.len()) };
    }
    dst.cast()
}

#[cfg(not(any(feature = "hwsv_target", feature = "sys_unix_hw")))]
mod h2 {
    use super::*;
    use core::ffi::c_long;

    const GAME_REGISTERED: c_uint = 1 << 4;
    const GAME_PORTALS: c_uint = 1 << 7;

    extern "C" {
        static mut gameflags: c_uint;
        fn FS_QuakeModeForGame(dir: *const c_char) -> c_int;
        pub(crate) static mut fs_filesize: c_long;
        pub(crate) fn FS_LoadMallocFile(name: *const c_char, path: *mut c_uint) -> *mut u8;
        pub(crate) fn Host_Error(format: *const c_char, ...) -> !;
    }

    /// # Safety
    /// The host thread must own the filesystem and hunk. `name` is a live
    /// C string; non-null outputs must be writable and disjoint. A malloc
    /// result belongs to the caller; a hunk result lives until map clear.
    #[no_mangle]
    pub unsafe extern "C" fn Host_LoadGameTable(
        name: *const c_char,
        use_malloc: c_int,
        path: *mut c_uint,
        size: *mut c_long,
    ) -> *mut c_char {
        let dir = (&raw const fs_gamedir_nopath).cast();
        let mut id = 0;
        // The mission pack inherits data1's search path but not its indices.
        // Its built-ins sit above data1 and below installed expansion files.
        // SAFETY: the gamedir and filename are terminated; the path probe
        // writes only a local ID and doesn't retain the address.
        let portals = unsafe {
            gameflags & GAME_PORTALS != 0
                && q_strcasecmp(dir, c"portals".as_ptr()) == 0
                && (FS_FileExists(name, &mut id) == 0 || id == 1)
        };
        // SAFETY: compare the C name now. Don't borrow it through the file
        // loader, which may itself call back into the engine.
        let (builtin, strings) = match unsafe { CStr::from_ptr(name) }.to_bytes() {
            b"strings.txt" => (portals.then_some(tables::PORTALS_STRINGS), true),
            b"puzzles.txt" if portals => (Some(tables::PORTALS_PUZZLES), false),
            b"infolist.txt" if portals => (Some(tables::PORTALS_INFOLIST), false),
            _ => (None, false),
        };
        let src = if let Some(table) = builtin {
            table
        } else {
            // SAFETY: both loaders accept a null path or a writable path ID.
            let data = if use_malloc != 0 {
                unsafe { FS_LoadMallocFile(name, path) }
            } else {
                unsafe { FS_LoadHunkFile(name, path) }
            };
            if !size.is_null() {
                // SAFETY: publish the size from this load before further FS calls.
                unsafe { *size = fs_filesize };
            }
            // A Quake mode mounts its gamedir directly over data1.
            // SAFETY: inspect the live host flags and terminated gamedir
            // only on failure. The caller's filename is no longer borrowed.
            if !data.is_null() || unsafe { gameflags } & GAME_REGISTERED == 0 || !strings
                || unsafe { q_strcasecmp(dir, c"data1".as_ptr()) != 0 && FS_QuakeModeForGame(dir) == 0 }
            {
                return data.cast();
            }
            tables::H2_STRINGS
        };
        // SAFETY: the chosen static table fits the hunk, and name is a live tag.
        let data = unsafe { copy_table(src, name, use_malloc != 0) };
        if !data.is_null() {
            if !path.is_null() {
                // SAFETY: optional ID output is writable; use the current path ID.
                unsafe { *path = if portals { FS_GetPortalsPathID() } else { 1 } };
            }
            if !size.is_null() {
                // SAFETY: optional length output excludes the generated NUL.
                unsafe { *size = (src.len() - 1) as c_long };
            }
        }
        data
    }

    /// # Safety
    /// Run on the host thread during map load, with filesystem, hunk and
    /// host error handling initialized. Keep the hunk alive for VM readers.
    #[no_mangle]
    pub unsafe extern "C" fn Host_LoadStrings() {
        // SAFETY: both paths select a writable, terminated map copy, not
        // the menu's separately owned malloc buffer.
        #[cfg(feature = "cl_string")]
        let data = unsafe { crate::cl_string::CL_LoadGameStrings(0) };
        #[cfg(not(feature = "cl_string"))]
        let data = unsafe { Host_LoadGameTable(STRINGS.as_ptr(), 0, null_mut(), null_mut()) };
        if data.is_null() {
            // SAFETY: literal diagnostic; no map borrows cross fatal recovery.
            unsafe { Host_Error(c"Host_LoadStrings: couldn't load strings.txt".as_ptr()) };
        }
        // SAFETY: the map copy is exclusive and survives index allocation.
        if unsafe { Host_ParseStrings(data, 0) } == 0 {
            // SAFETY: parsing returned before reporting an empty table.
            unsafe { Host_Error(c"Host_LoadStrings: no string lines found".as_ptr()) };
        }
    }
}

#[cfg(not(any(feature = "hwsv_target", feature = "sys_unix_hw")))]
pub use h2::{Host_LoadGameTable, Host_LoadStrings};
#[cfg(feature = "cl_string")]
pub(super) use h2::{fs_filesize, FS_LoadMallocFile, Host_Error};

/// HW's indexed prints use a different table from H2, and Siege differs
/// again. Prefer the current gamedir (installed, then bundled), then HW
/// (installed, then bundled). Never accept a data1 or portals table. #214
///
/// # Safety
/// The host must own the active filesystem and map hunk. The gamedir and
/// optional bundle path must stay terminated and live through the search.
#[no_mangle]
pub unsafe extern "C" fn Host_LoadHWStrings() -> c_int {
    let dir = (&raw const fs_gamedir_nopath).cast::<c_char>();
    // SAFETY: the initialized bundle provider returns null or a stable C path.
    let bundle = unsafe { PR_BundleDir() };
    let mut id = 0;
    // SAFETY: the probe writes a local ID and consumes a static filename.
    let hw_family = unsafe {
        FS_FileExists(STRINGS.as_ptr(), &mut id) != 0
            && id != 1 && id != FS_GetPortalsPathID()
    };
    let mut data = null_mut();
    // SAFETY: a matching installed file loads into this map's hunk.
    if hw_family && id == unsafe { FS_GetGamedirPathID() } {
        data = unsafe { FS_LoadHunkFile(STRINGS.as_ptr(), null_mut()) };
    }
    let mut path = [0; crate::quakestore::PATH_MAX];
    if data.is_null() && !bundle.is_null() {
        // SAFETY: both names are terminated; q_snprintf bounds and terminates
        // the local path before the OS loader reads it.
        unsafe {
            q_snprintf(path.as_mut_ptr(), path.len(), c"%s/%s/strings.txt".as_ptr(), bundle, dir);
            data = FS_LoadHunkFileFromOSPath(path.as_ptr());
        }
    }
    if data.is_null() && hw_family {
        // SAFETY: the probe excluded both unrelated game families.
        data = unsafe { FS_LoadHunkFile(STRINGS.as_ptr(), null_mut()) };
    }
    if data.is_null() && !bundle.is_null() {
        // SAFETY: the single %s consumes the live bundle path; the loader
        // consumes the bounded local output synchronously.
        unsafe {
            q_snprintf(path.as_mut_ptr(), path.len(), c"%s/hw/strings.txt".as_ptr(), bundle);
            data = FS_LoadHunkFileFromOSPath(path.as_ptr());
        }
    }
    // SAFETY: a successful hunk load supplies exclusive, NUL-terminated text.
    if !data.is_null() && unsafe { Host_ParseStrings(data.cast(), 1) } != 0 {
        return 1;
    }

    // No pak ships the table. An empty file also gets the built-in copy.
    // SAFETY: the current gamedir is a live C string.
    let src = if unsafe { q_strcasecmp(dir, c"siege".as_ptr()) } == 0 {
        tables::HW_STRINGS_SIEGE
    } else {
        tables::HW_STRINGS_HW
    };
    // SAFETY: these generated tables fit the hunk. Hunk allocation succeeds
    // or terminates, leaving a private terminated copy to split in place.
    let data = unsafe { copy_table(src, c"hwstrings".as_ptr(), false) };
    (unsafe { Host_ParseStrings(data, 1) } != 0) as c_int
}
