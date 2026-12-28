// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::quakestore::{join, PATH_MAX};
use core::ffi::{c_char, c_int, CStr};
use core::mem::MaybeUninit;

#[cfg(feature = "sys_unix")]
use crate::sys_unix as platform;
#[cfg(feature = "sys_win")]
use crate::sys_win as platform;
#[cfg(not(any(feature = "sys_unix", feature = "sys_win")))]
mod platform {
    use super::c_char;
    #[cfg(feature = "quakefs")]
    pub use crate::quakefs::FSFindC as Find;
    #[cfg(not(feature = "quakefs"))]
    pub(crate) use crate::quakestore::FindC as Find;
    extern "C" {
        pub fn Sys_FindFirstFile(
            ctx: *mut Find,
            path: *const c_char,
            pattern: *const c_char,
        ) -> *const c_char;
        pub fn Sys_FindNextFile(ctx: *mut Find) -> *const c_char;
        pub fn Sys_FindClose(ctx: *mut Find);
        pub fn Sys_unlink(path: *const c_char) -> i32;
        pub fn Sys_rmdir(path: *const c_char) -> i32;
    }
}

// The enumerator owns the current name. Finish each operation before asking
// for the next one, and release the handle even on the first copy error.
unsafe fn visit(
    dir: *const c_char,
    pattern: *const c_char,
    mut apply: impl FnMut(&[u8]) -> c_int,
) -> c_int {
    let mut search = MaybeUninit::<platform::Find>::uninit();
    let ctx = search.as_mut_ptr();
    let mut file = platform::Sys_FindFirstFile(ctx, dir, pattern);
    let mut result = 0;
    while !file.is_null() {
        result = apply(CStr::from_ptr(file).to_bytes());
        if result != 0 {
            break;
        }
        file = platform::Sys_FindNextFile(ctx);
    }
    platform::Sys_FindClose(ctx);
    result
}

#[cfg(feature = "quakefs")]
pub(crate) use crate::quakefs::FS_GetUserdir;
#[cfg(not(feature = "quakefs"))]
extern "C" {
    pub(crate) fn FS_GetUserdir() -> *const c_char;
}

#[no_mangle]
pub unsafe extern "C" fn Host_DeleteSave(dir: *const c_char) {
    let path = CStr::from_ptr(dir).to_bytes();
    let root = CStr::from_ptr(FS_GetUserdir()).to_bytes();
    // Both the menu and the console pass a path below the current game.
    // A byte prefix alone also accepts the root itself and sibling names.
    let Some(slot) = path
        .strip_prefix(root)
        .and_then(|tail| match tail.split_first()? {
            (b'/', rest) => Some(rest),
            #[cfg(windows)]
            (b'\\', rest) => Some(rest),
            _ => None,
        })
    else {
        return;
    };
    if root.is_empty()
        || slot
            .split(|&b| b == b'/' || b == b'\\')
            .any(|part| part.is_empty() || part == b"." || part == b"..")
    {
        return;
    }
    let mut info = [0; PATH_MAX];
    if !join(&mut info, &[path, b"/info.dat"]) {
        return;
    }
    Host_RemoveGIPFiles(dir);
    platform::Sys_unlink(info.as_ptr());
    platform::Sys_rmdir(dir);
}

#[no_mangle]
pub unsafe extern "C" fn Host_RemoveGIPFiles(path: *const c_char) {
    let dir = if path.is_null() {
        FS_GetUserdir()
    } else {
        path
    };
    let prefix = CStr::from_ptr(dir).to_bytes();
    let mut full = [0; PATH_MAX];
    visit(dir, c"*.gip".as_ptr(), |name| {
        // Never unlink a truncated name: it could identify another file.
        if join(&mut full, &[prefix, b"/", name]) {
            platform::Sys_unlink(full.as_ptr());
        }
        0
    });
}

#[cfg(feature = "engine_storage")]
// A background save must not enter the console or jump to the main thread's
// Host_Error. Only h2ded always copies synchronously.
unsafe fn report(fmt: &CStr, from: *const c_char, to: *const c_char) {
    #[cfg(feature = "h2ded_target")]
    {
        extern "C" {
            fn CON_Printf(flags: u32, fmt: *const c_char, ...);
        }
        CON_Printf(
            crate::server_client_h2::PRINT_NORMAL,
            fmt.as_ptr(),
            from,
            to,
        );
    }
    #[cfg(not(feature = "h2ded_target"))]
    {
        extern "C" {
            fn Host_PrintAsync(fmt: *const c_char, ...);
        }
        Host_PrintAsync(fmt.as_ptr(), from, to);
    }
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_CopyFiles(
    source: *const c_char,
    pattern: *const c_char,
    dest: *const c_char,
) -> c_int {
    let prefix = CStr::from_ptr(source).to_bytes();
    let dest = CStr::from_ptr(dest).to_bytes();
    let mut from = [0; PATH_MAX];
    let mut to = [0; PATH_MAX];
    visit(source, pattern, |name| {
        if !join(&mut from, &[prefix, b"/", name]) || !join(&mut to, &[dest, b"/", name]) {
            report(
                c"Host_CopyFiles: string buffer overflow!\n",
                from.as_ptr(),
                to.as_ptr(),
            );
            return -1;
        }
        let result = crate::quakefs::FS_CopyFile(from.as_ptr(), to.as_ptr());
        if result != 0 {
            report(c"Error copying %s to %s\n", from.as_ptr(), to.as_ptr());
        }
        result
    })
}
