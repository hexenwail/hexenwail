// SPDX-License-Identifier: GPL-2.0-or-later
// Early config.cfg reads and command-line overrides, from engine/h2shared/cfgfile.c.
// Copyright (C) 2008-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, CStr};
use core::ptr;

use crate::quakefs::{
    FSHandleC, FS_OpenFileHandle, FS_fclose, FS_feof, FS_ferror, FS_fgets, FS_rewind,
};
use crate::quakestore::PATH_MAX;
use crate::host_args::QuakeParmsC;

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
// SAFETY: FSHandleC consists of nullable pointers and integers; zero marks
// the inactive handle. OPEN gates all stream access.
static mut CONFIG: FSHandleC = unsafe { core::mem::zeroed() };
static mut OPEN: bool = false;

/// # Safety
/// Engine thread only; no active config reader may still need the stream.
#[no_mangle]
pub unsafe extern "C" fn CFG_CloseConfig() {
    // SAFETY: OPEN identifies our one live handle; close it exactly once.
    if unsafe { OPEN } {
        unsafe {
            FS_fclose(&raw mut CONFIG);
            OPEN = false;
        }
    }
}

/// # Safety
/// As for CFG_CloseConfig, with an initialized filesystem and a stable,
/// terminated filename independent of the previous config handle.
#[no_mangle]
pub unsafe extern "C" fn CFG_OpenConfig(name: *const c_char) -> c_int {
    // SAFETY: The caller has finished with the previous stream.
    unsafe { CFG_CloseConfig() };
    let mut path = [0; PATH_MAX];
    // SAFETY: Both variants receive the caller's filename and the entire
    // independent path buffer; on success it contains a C string.
    #[cfg(feature = "engine_storage")]
    let shared = unsafe { crate::cfgshare::shared_config_path(name, false, &mut path) };
    #[cfg(not(feature = "engine_storage"))]
    let shared = unsafe { FS_SharedConfigPath(name, 0, path.as_mut_ptr(), path.len()) } != 0;
    if shared {
        // Match exec's mission-pack redirect to data1's loose config.cfg.
        // SAFETY: The resolved local path remains live for both calls.
        let length = unsafe { Sys_filesize(path.as_ptr()) };
        if length < 0 {
            return -1;
        }
        let file = unsafe { Sys_fopen(path.as_ptr(), c"rb".as_ptr()) };
        if file.is_null() {
            return -1;
        }
        // SAFETY: Transfer the new stream; zero offsets, flags and null
        // archive storage describe a loose file starting at offset zero.
        unsafe { CONFIG = FSHandleC { file, length, ..core::mem::zeroed() } };
    // SAFETY: CONFIG is closed, exclusively available and path_id is optional.
    } else if unsafe { FS_OpenFileHandle(name, &raw mut CONFIG, ptr::null_mut()) } < 0 {
        return -1;
    }
    // SAFETY: Both successful paths initialized CONFIG on this thread.
    unsafe { OPEN = true };
    0
}

mod parse {
    #![forbid(unsafe_code)]

    // Normalize in place. Return the value with its terminator, including
    // for an empty quoted string. Plain values must be a single token.
    pub(super) fn assignment(buf: &mut [u8]) -> Option<(&[u8], &[u8])> {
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
        *buf.get_mut(end)? = 0;
        let line = &buf[..end];
        let split = line.iter().position(|&c| c == b' ')?;
        let mut start = split + 1;
        if quoted {
            start += line[start..].iter().position(|&c| c == b'"')? + 1;
        } else {
            while start < end && line[start] == b' ' {
                start += 1;
            }
            if start == end || line[start..].iter().any(|c| matches!(c, b' ' | b'"' | b';' | b'/')) {
                return None;
            }
        }
        Some((&line[..split], &buf[start..=end]))
    }

    pub(super) fn override_value(first: u8) -> bool {
        !matches!(first, b'-' | b'+')
    }
}

/// # Safety
/// Engine thread only. `vars` lists up to `count` stable C strings, optionally
/// ending early at a null slot. Setters must not close or replace this stream.
#[no_mangle]
pub unsafe extern "C" fn CFG_ReadCvars(vars: *const *const c_char, count: c_int) {
    // SAFETY: Only the engine thread changes the handle and OPEN.
    if !unsafe { OPEN } || count < 1 {
        return;
    }
    // Read to the end so the last assignment wins, then rewind for the next subsystem.
    let mut buf = [0u8; 1024];
    let file = &raw mut CONFIG;
    // SAFETY: The stream remains open and fgets is bounded by the local array.
    while !unsafe { FS_fgets(buf.as_mut_ptr().cast(), buf.len() as c_int, file) }.is_null() {
        if let Some((key, value)) = parse::assignment(&mut buf) {
            for i in 0..count {
                // SAFETY: Within count, stopping at the first null slot.
                let name = unsafe { *vars.add(i as usize) };
                if name.is_null() {
                    break;
                }
                // SAFETY: Non-null names are terminated. The setter consumes
                // the normalized local value before the next fgets.
                if unsafe { CStr::from_ptr(name) }.to_bytes() == key {
                    unsafe { Cvar_Set(name, value.as_ptr().cast()) };
                    break;
                }
            }
        }
        // SAFETY: No config handle borrow crosses Cvar_Set.
        if unsafe { FS_feof(file) != 0 || FS_ferror(file) != 0 } {
            break;
        }
    }
    // SAFETY: The next reader reuses this same live handle.
    unsafe { FS_rewind(file) };
}

/// # Safety
/// Engine thread only, with live host arguments. Each of the `count` slots
/// must hold a terminated name that remains valid across cvar callbacks.
#[no_mangle]
pub unsafe extern "C" fn CFG_ReadCvarOverrides(vars: *const *const c_char, count: c_int) {
    let mut param = [0; 64];
    param[0] = b'+' as c_char;
    for i in 0..count {
        // SAFETY: Read one caller slot, reserving byte zero for '+' and
        // passing only the remaining capacity to the terminating copy.
        let name = unsafe { *vars.add(i as usize) };
        unsafe { q_strlcpy(param[1..].as_mut_ptr(), name, param.len() - 1) };
        // SAFETY: COM_CheckParm accepts a terminated parameter and returns
        // zero or a positive index into the current host arguments.
        let index = unsafe { COM_CheckParm(param.as_ptr()) };
        if index != 0 && index < unsafe { (*host_parms).argc } - 1 {
            // SAFETY: The following argument exists and is a C string.
            let value = unsafe { *(*host_parms).argv.add(index as usize + 1) };
            if parse::override_value(unsafe { *value } as u8) {
                // SAFETY: Pass only raw stable strings across setter callbacks.
                unsafe { Cvar_Set(name, value) };
            }
        }
    }
}
