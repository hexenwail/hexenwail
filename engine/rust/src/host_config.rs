// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::cvar::{Cvar_ConfigWritten, Cvar_WriteVariables};
use crate::host_frame::{host_initialized, host_parms};
use crate::quakestore::PATH_MAX;
use crate::server_client_h2::{map::MAX_QPATH, PRINT_NORMAL};
use crate::strlcat::q_strlcat;
use crate::strlcpy::q_strlcpy;
use crate::sys_files::Sys_fopen;
use core::ffi::{c_char, c_void, CStr};

extern "C" {
    fn FS_SharedConfigPath(name: *const c_char, write: i32, buf: *mut c_char, len: usize) -> i32;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Key_WriteBindings(file: *mut c_void);
    fn PR_WriteJspSwitches(file: *mut c_void);
    fn PR_WriteJspSwitchesDone();
    fn Sys_rename(src: *const c_char, dst: *const c_char) -> i32;
    fn Sys_unlink(path: *const c_char) -> i32;
    fn ferror(file: *mut c_void) -> i32;
    fn fclose(file: *mut c_void) -> i32;
}

pub(crate) unsafe extern "C" fn save_config() {
    if cmd_source != SRC_COMMAND {
        return;
    }
    if Cmd_Argc() != 2 {
        CON_Printf(
            PRINT_NORMAL,
            c"saveConfig <savename> : save a config file\n".as_ptr(),
        );
        return;
    }
    let name = Cmd_Argv(1);
    let bytes = CStr::from_ptr(name).to_bytes();
    if bytes.starts_with(b".") || bytes.windows(2).any(|s| s == b"..") {
        CON_Printf(PRINT_NORMAL, c"Invalid config name.\n".as_ptr());
        return;
    }
    Host_WriteConfiguration(name);
}

pub(crate) unsafe extern "C" fn write_config() {
    let mut name = [0; MAX_QPATH];
    let arg = if Cmd_Argc() >= 2 {
        Cmd_Argv(1)
    } else {
        c"config.cfg".as_ptr()
    };
    q_strlcpy(name.as_mut_ptr(), arg, name.len());
    if !name.contains(&(b'.' as c_char)) {
        q_strlcat(name.as_mut_ptr(), c".cfg".as_ptr(), name.len());
    }
    Host_WriteConfiguration(name.as_ptr());
    CON_Printf(PRINT_NORMAL, c"Wrote %s\n".as_ptr(), name.as_ptr());
}

// Flushes run during play as well as shutdown. Only replace the previous
// config after the complete temporary file has been successfully closed.
#[no_mangle]
pub unsafe extern "C" fn Host_WriteConfiguration(name: *const c_char) {
    if host_initialized == 0 || crate::client_static::dedicated() || (*host_parms).errstate != 0 {
        return;
    }
    let mut path = [0; PATH_MAX];
    let mut temp = [0; PATH_MAX];
    let mut error = 0;
    // Portal of Praevus shares the base game's config.cfg, not named configs.
    if FS_SharedConfigPath(name, 1, path.as_mut_ptr(), path.len()) == 0 {
        crate::quakefs::FS_MakePath_BUF(3, &mut error, path.as_mut_ptr(), path.len(), name);
    }
    let len = CStr::from_ptr(path.as_ptr()).to_bytes().len();
    if error != 0 || len + 5 > temp.len() {
        CON_Printf(
            PRINT_NORMAL,
            c"Couldn't write %s: path too long.\n".as_ptr(),
            name,
        );
        return;
    }
    temp[..len].copy_from_slice(&path[..len]);
    temp[len..len + 5].copy_from_slice(&(*b".tmp\0").map(|b| b as c_char));
    let f = Sys_fopen(temp.as_ptr(), c"w".as_ptr());
    if !f.is_null() {
        Key_WriteBindings(f);
        // Hide the JSP pool during the generic cvar pass to avoid duplicates.
        PR_WriteJspSwitches(f);
        Cvar_WriteVariables(f);
        PR_WriteJspSwitchesDone();
        let failed = ferror(f) != 0;
        if fclose(f) == 0 && !failed && Sys_rename(temp.as_ptr(), path.as_ptr()) == 0 {
            Cvar_ConfigWritten();
            return;
        }
        Sys_unlink(temp.as_ptr());
    }
    CON_Printf(PRINT_NORMAL, c"Couldn't write %s.\n".as_ptr(), name);
}
