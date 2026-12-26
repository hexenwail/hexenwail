// SPDX-License-Identifier: GPL-2.0-or-later
// POSIX launcher environment from h2shared/sys_launcherenv.h.
// Copyright (C) 2026 Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

#![cfg(all(unix, not(target_os = "emscripten")))]

// sys_launcherenv.h's POSIX protocol. The C stack holds the saved variables
// across SDL_OpenURL and error reporting. No reference to getenv storage can
// survive a setenv, including the list of names, so preserve it first.
use core::ffi::{c_char, c_void, CStr};
use core::ptr::{copy_nonoverlapping, null_mut};

const MAX: usize = 16;
const PREFIX: &[u8] = b"HEXENWAIL_ORIG_";

#[repr(C)]
pub struct Saved {
    n: i32,
    name: [*mut c_char; MAX],
    ours: [*mut c_char; MAX],
    buf: [u8; 512],
}

extern "C" {
    fn getenv(name: *const c_char) -> *mut c_char;
    fn setenv(name: *const c_char, value: *const c_char, replace: i32) -> i32;
    fn unsetenv(name: *const c_char) -> i32;
    fn strdup(value: *const c_char) -> *mut c_char;
    fn free(ptr: *mut c_void);
}

unsafe fn assign(name: *const c_char, value: *const c_char) {
    if value.is_null() { unsetenv(name); } else { setenv(name, value, 1); }
}

#[no_mangle]
pub unsafe extern "C" fn LauncherEnv_Restore(saved: *mut Saved) {
    (*saved).n = 0;
    let list = getenv(c"HEXENWAIL_LAUNCHER_ENV".as_ptr());
    if list.is_null() { return; }
    let len = CStr::from_ptr(list).count_bytes();
    if len == 0 || len >= 512 { return; }
    let buf = (&raw mut (*saved).buf).cast::<u8>();
    copy_nonoverlapping(list.cast(), buf, len + 1);
    let mut original = [0u8; 160];
    original[..PREFIX.len()].copy_from_slice(PREFIX);
    let mut start = 0;
    let mut n = 0;
    for end in 0..=len {
        if end != len && *buf.add(end) != b' ' { continue; }
        *buf.add(end) = 0;
        let name = buf.add(start).cast::<c_char>();
        let size = end - start;
        start = end + 1;
        if size == 0 || PREFIX.len() + size >= original.len() { continue; }
        // Nested launchers can record a key twice. Never save the already
        // restored value as the launcher's own value on the second hit.
        if (0..n).any(|i| CStr::from_ptr((*saved).name[i]) == CStr::from_ptr(name)) { continue; }
        copy_nonoverlapping(name.cast(), original.as_mut_ptr().add(PREFIX.len()), size + 1);
        let value = getenv(name);
        (*saved).name[n] = name;
        (*saved).ours[n] = if value.is_null() { null_mut() } else { strdup(value) };
        assign(name, getenv(original.as_ptr().cast()));
        n += 1;
        if n == MAX { break; }
    }
    (*saved).n = n as i32;
}

#[no_mangle]
pub unsafe extern "C" fn LauncherEnv_Reapply(saved: *mut Saved) {
    for i in 0..(*saved).n as usize {
        let value = (*saved).ours[i];
        assign((*saved).name[i], value);
        if !value.is_null() {
            free(value.cast());
            (*saved).ours[i] = null_mut();
        }
    }
    (*saved).n = 0;
}
