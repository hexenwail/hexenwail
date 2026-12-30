// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::cvar::{Cvar_ConfigWritten, Cvar_WriteVariables};
use crate::host_frame::{host_initialized, host_parms};
use crate::quakestore::PATH_MAX;
use crate::server_client_h2::{map::MAX_QPATH, PRINT_NORMAL};
use crate::sys_files::Sys_fopen;
use core::ffi::{c_char, c_void, CStr};

extern "C" {
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Key_WriteBindings(file: *mut c_void);
    fn PR_WriteJspSwitches(file: *mut c_void);
    fn PR_WriteJspSwitchesDone();
    fn Sys_rename(src: *const c_char, dst: *const c_char) -> i32;
    fn Sys_unlink(path: *const c_char) -> i32;
    fn ferror(file: *mut c_void) -> i32;
    fn fclose(file: *mut c_void) -> i32;
}

mod paths {
    #![forbid(unsafe_code)]
    use super::{c_char, CStr, MAX_QPATH, PATH_MAX};

    pub(super) fn valid_save_name(name: &CStr) -> bool {
        let bytes = name.to_bytes();
        !bytes.starts_with(b".") && !bytes.windows(2).any(|s| s == b"..")
    }

    pub(super) fn write_name(arg: &CStr, name: &mut [u8; MAX_QPATH]) {
        // Check for a dot only in the retained prefix. The extension can
        // itself truncate, just like appending to the bounded C buffer.
        let bytes = arg.to_bytes();
        let mut len = bytes.len().min(name.len() - 1);
        name[..len].copy_from_slice(&bytes[..len]);
        if !name[..len].contains(&b'.') {
            let n = 4.min(name.len() - 1 - len);
            name[len..len + n].copy_from_slice(&b".cfg"[..n]);
            len += n;
        }
        name[len] = 0;
    }

    pub(super) fn temporary(path: &[c_char; PATH_MAX], temp: &mut [c_char; PATH_MAX]) -> bool {
        let Some(len) = path.iter().position(|&ch| ch == 0) else { return false };
        let suffix = (*b".tmp\0").map(|b| b as c_char);
        if len + suffix.len() > temp.len() {
            return false;
        }
        temp[..len].copy_from_slice(&path[..len]);
        temp[len..len + suffix.len()].copy_from_slice(&suffix);
        true
    }
}

/// # Safety
/// Run in host command dispatch with the current tokens live until the
/// synchronous configuration write returns.
pub(crate) unsafe extern "C" fn save_config() {
    // SAFETY: dispatch owns the command source and argument table.
    if unsafe { cmd_source } != SRC_COMMAND {
        return;
    }
    // SAFETY: dispatch has finished tokenizing the current command.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: literal diagnostic without conversions.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"saveConfig <savename> : save a config file\n".as_ptr(),
            );
        }
        return;
    }
    // SAFETY: token 1 exists and is terminated. End its borrow before I/O.
    let name = unsafe { Cmd_Argv(1) };
    // SAFETY: only the synchronous validation reads the command string.
    if !paths::valid_save_name(unsafe { CStr::from_ptr(name) }) {
        // SAFETY: literal diagnostic without conversions.
        unsafe { CON_Printf(PRINT_NORMAL, c"Invalid config name.\n".as_ptr()) };
        return;
    }
    // SAFETY: dispatch keeps the validated token live for the write.
    unsafe { Host_WriteConfiguration(name) };
}

/// # Safety
/// Run on the host thread with a live command argument table.
pub(crate) unsafe extern "C" fn write_config() {
    let mut name = [0; MAX_QPATH];
    // SAFETY: dispatch owns the table and supplies terminated strings. Copy
    // the argument before any file or console callback can change the tokens.
    let arg = unsafe {
        if Cmd_Argc() >= 2 { CStr::from_ptr(Cmd_Argv(1)) } else { c"config.cfg" }
    };
    paths::write_name(arg, &mut name);
    // SAFETY: the local name is terminated and survives both calls.
    unsafe {
        Host_WriteConfiguration(name.as_ptr().cast());
        CON_Printf(PRINT_NORMAL, c"Wrote %s\n".as_ptr(), name.as_ptr().cast::<c_char>());
    }
}

/// Flushes run during play as well as shutdown. Only replace the previous
/// config after the complete temporary file has been successfully closed.
///
/// # Safety
/// Run on the host thread, with host parameters, filesystem and config
/// writers live if initialized. `name` must remain a readable C string
/// throughout the write. Do not reenter while JSP flags are hidden.
#[no_mangle]
pub unsafe extern "C" fn Host_WriteConfiguration(name: *const c_char) {
    // SAFETY: early shutdown may precede initialization; only consult the
    // host parameters once the host is initialized and a client is present.
    if unsafe { host_initialized == 0 || crate::client_static::dedicated() || (*host_parms).errstate != 0 } {
        return;
    }
    let mut path = [0; PATH_MAX];
    let mut temp = [0; PATH_MAX];
    let mut error = 0;
    // Portal of Praevus shares the base game's config.cfg, not named configs.
    // SAFETY: both builders have exclusive use of the local path buffer
    // and receive the caller's terminated name.
    unsafe {
        if !crate::cfgshare::shared_config_path(name, true, &mut path) {
            crate::quakefs::FS_MakePath_BUF(3, &mut error, path.as_mut_ptr(), path.len(), name);
        }
    }
    if error != 0 || !paths::temporary(&path, &mut temp) {
        // SAFETY: the caller's name matches the single string conversion.
        unsafe { CON_Printf(PRINT_NORMAL, c"Couldn't write %s: path too long.\n".as_ptr(), name) };
        return;
    }
    // SAFETY: both strings are terminated and consumed by fopen.
    let f = unsafe { Sys_fopen(temp.as_ptr(), c"w".as_ptr()) };
    if f.is_null() {
        // SAFETY: the diagnostic consumes the still-live name.
        unsafe { CON_Printf(PRINT_NORMAL, c"Couldn't write %s.\n".as_ptr(), name) };
        return;
    }
    // SAFETY: we own the open stream. The writers neither retain nor close
    // it; restore the JSP pool before inspecting the stream and closing once.
    let closed_ok = unsafe {
        Key_WriteBindings(f);
        PR_WriteJspSwitches(f);
        Cvar_WriteVariables(f);
        PR_WriteJspSwitchesDone();
        let failed = ferror(f) != 0;
        fclose(f) == 0 && !failed
    };
    // SAFETY: both local paths are terminated; the stream has been closed.
    if closed_ok && unsafe { Sys_rename(temp.as_ptr(), path.as_ptr()) } == 0 {
        Cvar_ConfigWritten();
        return;
    }
    // SAFETY: the temporary path and original name remain live on failure.
    unsafe {
        Sys_unlink(temp.as_ptr());
        CON_Printf(PRINT_NORMAL, c"Couldn't write %s.\n".as_ptr(), name);
    }
}
