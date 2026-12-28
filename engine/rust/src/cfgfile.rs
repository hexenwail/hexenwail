// SPDX-License-Identifier: GPL-2.0-or-later
// Early config.cfg reads and command-line overrides, from engine/h2shared/cfgfile.c.
// Copyright (C) 2008-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int, CStr};
use core::ptr;

use crate::quakefs::{
    FSHandleC, FS_OpenFileHandle, FS_fclose, FS_feof, FS_ferror, FS_fgets, FS_rewind,
};
use crate::quakestore::PATH_MAX;
use crate::zone::QuakeParmsC;

#[cfg(feature = "cvar")]
use crate::cvar::Cvar_Set;
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(feature = "sys_files")]
use crate::sys_files::Sys_fopen;
#[cfg(feature = "sys_unix")]
use crate::sys_unix::Sys_filesize;
#[cfg(feature = "sys_win")]
use crate::sys_win::Sys_filesize;

extern "C" {
    #[cfg(not(feature = "cvar"))]
    fn Cvar_Set(name: *const c_char, value: *const c_char);
    #[cfg(not(feature = "strlcpy"))]
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
    #[cfg(not(any(feature = "sys_unix", feature = "sys_win")))]
    fn Sys_filesize(path: *const c_char) -> core::ffi::c_long;
    #[cfg(not(feature = "sys_files"))]
    fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut core::ffi::c_void;
    #[cfg(not(feature = "engine_storage"))]
    fn FS_SharedConfigPath(name: *const c_char, write: c_int, path: *mut c_char, size: usize) -> c_int;
    fn COM_CheckParm(param: *const c_char) -> c_int;
    static host_parms: *mut QuakeParmsC;
}

// One handle, shared by the startup readers on the engine thread. The
// filesystem owns its stream or inflated archive data until FS_fclose.
static mut CONFIG: FSHandleC = unsafe { core::mem::zeroed() };
static mut OPEN: bool = false;

#[no_mangle]
pub unsafe extern "C" fn CFG_CloseConfig() {
    if OPEN {
        FS_fclose(&raw mut CONFIG);
        OPEN = false;
    }
}

#[no_mangle]
pub unsafe extern "C" fn CFG_OpenConfig(name: *const c_char) -> c_int {
    CFG_CloseConfig();
    let mut path = [0; PATH_MAX];
    #[cfg(feature = "engine_storage")]
    let shared = crate::cfgshare::shared_config_path(name, false, &mut path);
    #[cfg(not(feature = "engine_storage"))]
    let shared = FS_SharedConfigPath(name, 0, path.as_mut_ptr(), path.len()) != 0;
    if shared {
        // Match exec's mission-pack redirect to data1's loose config.cfg.
        let length = Sys_filesize(path.as_ptr());
        if length < 0 {
            return -1;
        }
        let file = Sys_fopen(path.as_ptr(), c"rb".as_ptr());
        if file.is_null() {
            return -1;
        }
        CONFIG = FSHandleC { file, length, ..core::mem::zeroed() };
    } else if FS_OpenFileHandle(name, &raw mut CONFIG, ptr::null_mut()) < 0 {
        return -1;
    }
    OPEN = true;
    0
}

// Normalize in place. A quoted value runs from the first quote through
// the final quote; a hand-edited plain value must be a single token.
fn assignment(buf: &mut [u8]) -> Option<(&[u8], *const c_char)> {
    let mut end = 0;
    for byte in buf.iter_mut() {
        match *byte {
            0 | b'\r' | b'\n' => break,
            b'\t' => *byte = b' ',
            _ => (),
        }
        end += 1;
    }
    while end > 0 && buf[end - 1] == b' ' {
        end -= 1;
    }
    let quoted = end > 0 && buf[end - 1] == b'"';
    if quoted {
        end -= 1;
    }
    buf[end] = 0;
    let line = &buf[..end];
    let split = line.iter().position(|&c| c == b' ')?;
    let mut value = &line[split + 1..];
    if quoted {
        value = &value[value.iter().position(|&c| c == b'"')? + 1..];
    } else {
        while let Some(rest) = value.strip_prefix(b" ") {
            value = rest;
        }
        if value.is_empty() || value.iter().any(|c| matches!(c, b' ' | b'"' | b';' | b'/')) {
            return None;
        }
    }
    Some((&line[..split], value.as_ptr().cast()))
}

#[no_mangle]
pub unsafe extern "C" fn CFG_ReadCvars(vars: *const *const c_char, count: c_int) {
    if !OPEN || count < 1 {
        return;
    }
    // Read to the end so the last assignment wins, then rewind for the next subsystem.
    let mut buf = [0u8; 1024];
    let file = &raw mut CONFIG;
    while !FS_fgets(buf.as_mut_ptr().cast(), buf.len() as c_int, file).is_null() {
        if let Some((key, value)) = assignment(&mut buf) {
            for i in 0..count {
                let name = *vars.add(i as usize);
                if name.is_null() {
                    break;
                }
                if CStr::from_ptr(name).to_bytes() == key {
                    Cvar_Set(name, value);
                    break;
                }
            }
        }
        if FS_feof(file) != 0 || FS_ferror(file) != 0 {
            break;
        }
    }
    FS_rewind(file);
}

#[no_mangle]
pub unsafe extern "C" fn CFG_ReadCvarOverrides(vars: *const *const c_char, count: c_int) {
    let mut param = [0; 64];
    param[0] = b'+' as c_char;
    for i in 0..count {
        let name = *vars.add(i as usize);
        q_strlcpy(param.as_mut_ptr().add(1), name, param.len() - 1);
        let index = COM_CheckParm(param.as_ptr());
        if index != 0 && index < (*host_parms).argc - 1 {
            let value = *(*host_parms).argv.add(index as usize + 1);
            if !matches!(*value as u8, b'-' | b'+') {
                Cvar_Set(name, value);
            }
        }
    }
}
