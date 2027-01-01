// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::quakestore::{any_file, join, PATH_MAX};
use core::ffi::{c_char, c_int, CStr};

#[cfg(feature = "sys_unix")]
pub(crate) use crate::sys_unix::{Sys_mkdir, Sys_rmdir, Sys_unlink};
#[cfg(feature = "sys_win")]
pub(crate) use crate::sys_win::{Sys_mkdir, Sys_rmdir, Sys_unlink};
#[cfg(not(any(feature = "sys_unix", feature = "sys_win")))]
pub(crate) use crate::libc_ffi::{Sys_mkdir, Sys_unlink};
#[cfg(not(any(feature = "sys_unix", feature = "sys_win")))]
extern "C" {
    fn Sys_rmdir(path: *const c_char) -> c_int;
}

fn visit(
    dir: &CStr,
    mut apply: impl FnMut(&[u8]) -> c_int,
) -> c_int {
    let mut result = 0;
    any_file(dir, c"*.gip", |name| {
        result = apply(name.to_bytes());
        result != 0
    });
    result
}

#[cfg(feature = "quakefs")]
pub(crate) use crate::quakefs::FS_GetUserdir;
#[cfg(not(feature = "quakefs"))]
pub(crate) use crate::libc_ffi::FS_GetUserdir;

#[forbid(unsafe_code)]
mod paths {
    use super::{join, c_char, PATH_MAX};

    // A byte prefix alone would accept the root itself and sibling names.
    pub(super) fn slot(info: &mut [c_char; PATH_MAX], path: &[u8], root: &[u8]) -> bool {
        let Some(slot) = path.strip_prefix(root).and_then(|tail| match tail.split_first()? {
            (b'/', rest) => Some(rest),
            #[cfg(windows)]
            (b'\\', rest) => Some(rest),
            _ => None,
        }) else {
            return false;
        };
        !root.is_empty()
            && !slot.split(|&b| b == b'/' || b == b'\\')
                .any(|part| part.is_empty() || part == b"." || part == b"..")
            && join(info, &[path, b"/info.dat"])
    }

    pub(super) fn entry(out: &mut [c_char; PATH_MAX], dir: &[u8], name: &[u8]) -> bool {
        join(out, &[dir, b"/", name])
    }
}

/// # Safety
/// `dir` must remain a readable C string on the host thread, with the
/// current game directory and filesystem stable throughout deletion.
#[no_mangle]
pub unsafe extern "C" fn Host_DeleteSave(dir: *const c_char) {
    // SAFETY: the command/menu path and the active root are terminated.
    let (path, root) = unsafe { (CStr::from_ptr(dir), CStr::from_ptr(FS_GetUserdir())) };
    let mut info = [0; PATH_MAX];
    if !paths::slot(&mut info, path.to_bytes(), root.to_bytes()) {
        return;
    }
    // SAFETY: the validation above produced a complete terminated info path.
    // No directory enumeration remains open when removing the slot itself.
    unsafe {
        Host_RemoveGIPFiles(dir);
        Sys_unlink(info.as_ptr());
        Sys_rmdir(dir);
    }
}

/// # Safety
/// Pass a stable terminated directory, or null on the host thread for the
/// current game directory. Workers must pass their own snapshot path.
#[no_mangle]
pub unsafe extern "C" fn Host_RemoveGIPFiles(path: *const c_char) {
    let dir = if path.is_null() {
        // SAFETY: only the host thread requests the live filesystem root.
        #[cfg(feature = "quakefs")]
        { FS_GetUserdir() }
        #[cfg(not(feature = "quakefs"))]
        // SAFETY: only the host requests the fixture's live filesystem root.
        unsafe { FS_GetUserdir() }
    } else {
        path
    };
    // SAFETY: both sources remain readable and unchanged for this search.
    let dir = unsafe { CStr::from_ptr(dir) };
    let mut full = [0; PATH_MAX];
    visit(dir, |name| {
        // Never unlink a truncated name: it could identify another file.
        if paths::entry(&mut full, dir.to_bytes(), name) {
            // SAFETY: join succeeded and terminated this entry's local path.
            unsafe { Sys_unlink(full.as_ptr()) };
        }
        0
    });
}

#[cfg(feature = "engine_storage")]
// A background save must not enter the console or jump to the main thread's
// Host_Error. Only h2ded always copies synchronously.
/// # Safety
/// Use a literal format accepting zero or two strings, both paths readable
/// and terminated when consumed. Only the save worker or host may report.
unsafe fn report(fmt: &CStr, from: *const c_char, to: *const c_char) {
    #[cfg(any(feature = "h2ded_target", target_arch = "wasm32"))]
    {
        use crate::libc_ffi::CON_Printf;
        // SAFETY: these targets report synchronously on the host thread.
        unsafe { CON_Printf(crate::server_client_h2::PRINT_NORMAL, fmt.as_ptr(), from, to) };
    }
    #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
    // SAFETY: the worker-aware reporter consumes both paths before return.
    unsafe { crate::host_async::report(fmt, from, to) };
}

#[cfg(feature = "engine_storage")]
/// # Safety
/// `source` and `dest` are stable terminated directory paths for the entire
/// traversal. Run on the host or its single worker under save serialization.
pub(crate) unsafe fn copy_gips(source: *const c_char, dest: *const c_char) -> c_int {
    // SAFETY: these are immutable host paths or worker-owned snapshot fields.
    let (source, dest) = unsafe { (CStr::from_ptr(source), CStr::from_ptr(dest)) };
    let mut from = [0; PATH_MAX];
    let mut to = [0; PATH_MAX];
    visit(source, |name| {
        if !paths::entry(&mut from, source.to_bytes(), name)
            || !paths::entry(&mut to, dest.to_bytes(), name)
        {
            // SAFETY: this diagnostic consumes no truncated path arguments.
            unsafe {
                report(c"Host_CopyFiles: string buffer overflow!\n", from.as_ptr(), to.as_ptr());
            }
            return -1;
        }
        // SAFETY: both joins succeeded; the copy only reads these local paths.
        let result = unsafe { crate::quakefs::FS_CopyFile(from.as_ptr(), to.as_ptr()) };
        if result != 0 {
            // SAFETY: both %s arguments still point to the terminated paths.
            unsafe { report(c"Error copying %s to %s\n", from.as_ptr(), to.as_ptr()) };
        }
        result
    })
}
