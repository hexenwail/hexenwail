// SPDX-License-Identifier: GPL-2.0-or-later
//
// Indexed string resources shared between the client and servers.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int, c_uint, c_void, CStr};
use core::ptr::{self, null_mut};

mod tables;

pub(super) const PRINT_DEVEL: c_uint = 2;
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

// Both arrays live on the map hunk. The VM keeps pointers into the text
// until the map is cleared; neither array moves when a menu opens.
#[derive(Clone, Copy)]
pub(super) struct Lines {
    data: *const c_char,
    index: *const c_int,
}

impl Lines {
    pub(super) const EMPTY: Self = Self { data: ptr::null(), index: ptr::null() };

    pub(super) unsafe fn get(self, idx: c_int) -> *const c_char {
        self.data.add(*self.index.add(idx as usize) as usize)
    }

    // Only terminated lines count, including blank slots. The first CR or
    // LF sets the delimiter; the other byte in a pair advances the start.
    pub(super) unsafe fn parse(data: *mut c_char, carets: bool, tag: &CStr) -> (Self, c_int) {
        let mut delimiter = 0;
        let mut count = 0;
        let mut len = 0;
        let bytes = data.cast::<u8>();
        while *bytes.add(len) != 0 {
            let ch = *bytes.add(len);
            if matches!(ch, b'\r' | b'\n') && (delimiter == 0 || ch == delimiter) {
                delimiter = ch;
                count += 1;
            }
            len += 1;
        }
        if count == 0 {
            return (Self::EMPTY, 0);
        }

        let size = (count + 1) * size_of::<c_int>();
        let index = Hunk_AllocName(size as c_int, tag.as_ptr()).cast::<c_int>();
        let mut start = 0;
        let mut row = 0;
        for (i, ch) in core::slice::from_raw_parts_mut(bytes, len).iter_mut().enumerate() {
            if matches!(*ch, b'\r' | b'\n') {
                if *ch == delimiter {
                    *index.add(row) = start;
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
        (Self { data, index }, count as c_int)
    }
}

static mut HOST: Lines = Lines::EMPTY;
#[no_mangle]
pub static mut host_string_count: c_int = 0;

#[no_mangle]
pub unsafe extern "C" fn Host_ClearStrings() {
    HOST = Lines::EMPTY;
    host_string_count = 0;
}

#[no_mangle]
pub unsafe extern "C" fn Host_ParseStrings(data: *mut c_char, caret_newlines: c_int) -> c_int {
    Host_ClearStrings();
    let (lines, count) = Lines::parse(data, caret_newlines != 0, c"string_index");
    if count != 0 {
        HOST = lines;
        host_string_count = count;
        CON_Printf(PRINT_DEVEL, c"Read in %d string lines\n".as_ptr(), count);
    }
    count
}

#[no_mangle]
pub unsafe extern "C" fn Host_GetString(idx: c_int) -> *const c_char {
    HOST.get(idx)
}

// The built-in tables include a trailing NUL. Both the menu and the hunk
// readers split the text in place, so each needs its own writable copy.
unsafe fn copy_table(src: &[u8], name: *const c_char, use_malloc: bool) -> *mut c_char {
    let dst = if use_malloc {
        malloc(src.len())
    } else {
        Hunk_AllocName(src.len() as c_int, name)
    };
    if !dst.is_null() {
        ptr::copy_nonoverlapping(src.as_ptr(), dst.cast(), src.len());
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
        let portals = gameflags & GAME_PORTALS != 0
            && q_strcasecmp(dir, c"portals".as_ptr()) == 0
            && (FS_FileExists(name, &mut id) == 0 || id == 1);
        let src = match CStr::from_ptr(name).to_bytes() {
            b"strings.txt" if portals => tables::PORTALS_STRINGS,
            b"puzzles.txt" if portals => tables::PORTALS_PUZZLES,
            b"infolist.txt" if portals => tables::PORTALS_INFOLIST,
            file => {
                let data = if use_malloc != 0 {
                    FS_LoadMallocFile(name, path)
                } else {
                    FS_LoadHunkFile(name, path)
                };
                if !size.is_null() {
                    *size = fs_filesize;
                }
                // A Quake mode mounts its gamedir directly over data1.
                if !data.is_null() || gameflags & GAME_REGISTERED == 0 || file != b"strings.txt"
                    || (q_strcasecmp(dir, c"data1".as_ptr()) != 0 && FS_QuakeModeForGame(dir) == 0)
                {
                    return data.cast();
                }
                tables::H2_STRINGS
            }
        };
        let data = copy_table(src, name, use_malloc != 0);
        if !data.is_null() {
            if !path.is_null() {
                *path = if portals { FS_GetPortalsPathID() } else { 1 };
            }
            if !size.is_null() {
                *size = (src.len() - 1) as c_long;
            }
        }
        data
    }

    #[no_mangle]
    pub unsafe extern "C" fn Host_LoadStrings() {
        #[cfg(feature = "cl_string")]
        let data = crate::cl_string::CL_LoadGameStrings(0);
        #[cfg(not(feature = "cl_string"))]
        let data = Host_LoadGameTable(STRINGS.as_ptr(), 0, null_mut(), null_mut());
        if data.is_null() {
            Host_Error(c"Host_LoadStrings: couldn't load strings.txt".as_ptr());
        }
        if Host_ParseStrings(data, 0) == 0 {
            Host_Error(c"Host_LoadStrings: no string lines found".as_ptr());
        }
    }
}

#[cfg(not(any(feature = "hwsv_target", feature = "sys_unix_hw")))]
pub use h2::{Host_LoadGameTable, Host_LoadStrings};
#[cfg(feature = "cl_string")]
pub(super) use h2::{fs_filesize, FS_LoadMallocFile, Host_Error};

// HW's indexed prints use a different table from H2, and Siege differs
// again. Prefer the current gamedir (installed, then bundled), then HW
// (installed, then bundled). Never accept a data1 or portals table. #214
#[no_mangle]
pub unsafe extern "C" fn Host_LoadHWStrings() -> c_int {
    let dir = (&raw const fs_gamedir_nopath).cast::<c_char>();
    let bundle = PR_BundleDir();
    let mut id = 0;
    let hw_family = FS_FileExists(STRINGS.as_ptr(), &mut id) != 0
        && id != 1 && id != FS_GetPortalsPathID();
    let mut data = null_mut();
    if hw_family && id == FS_GetGamedirPathID() {
        data = FS_LoadHunkFile(STRINGS.as_ptr(), null_mut());
    }
    let mut path = [0; crate::quakestore::PATH_MAX];
    if data.is_null() && !bundle.is_null() {
        q_snprintf(path.as_mut_ptr(), path.len(), c"%s/%s/strings.txt".as_ptr(), bundle, dir);
        data = FS_LoadHunkFileFromOSPath(path.as_ptr());
    }
    if data.is_null() && hw_family {
        data = FS_LoadHunkFile(STRINGS.as_ptr(), null_mut());
    }
    if data.is_null() && !bundle.is_null() {
        q_snprintf(path.as_mut_ptr(), path.len(), c"%s/hw/strings.txt".as_ptr(), bundle);
        data = FS_LoadHunkFileFromOSPath(path.as_ptr());
    }
    if !data.is_null() && Host_ParseStrings(data.cast(), 1) != 0 {
        return 1;
    }

    // No pak ships the table. An empty file also gets the built-in copy.
    let src = if q_strcasecmp(dir, c"siege".as_ptr()) == 0 {
        tables::HW_STRINGS_SIEGE
    } else {
        tables::HW_STRINGS_HW
    };
    let data = copy_table(src, c"hwstrings".as_ptr(), false);
    (Host_ParseStrings(data, 1) != 0) as c_int
}
