// SPDX-License-Identifier: GPL-2.0-or-later
// POSIX launcher environment from h2shared/sys_launcherenv.h.
// Copyright (C) 2026 Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

#![cfg(all(unix, not(target_os = "emscripten")))]
#![deny(unsafe_op_in_unsafe_fn)]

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

mod names {
    #![forbid(unsafe_code)]
    use super::PREFIX;

    // Consume one token (including its delimiter) from the private copy.
    // Skip empty or oversized keys without consuming a slot.
    pub(super) fn take(list: &mut [u8], original: &mut [u8; 160]) -> (usize, bool) {
        let size = list.iter().position(|&b| b == b' ').unwrap_or(list.len() - 1);
        list[size] = 0;
        let fits = size != 0 && PREFIX.len() + size < original.len();
        if fits {
            original[PREFIX.len()..=PREFIX.len() + size].copy_from_slice(&list[..=size]);
        }
        (size + 1, fits)
    }
}

/// # Safety
/// Serialize environment access; name and any non-null value are C strings.
unsafe fn assign(name: *const c_char, value: *const c_char) {
    // SAFETY: POSIX copies the value during the call; retain no getenv borrow.
    if value.is_null() {
        unsafe { unsetenv(name); }
    } else {
        unsafe { setenv(name, value, 1); }
    }
}

/// # Safety
/// Provide exclusive, writable Saved storage, unmoved until Reapply, and
/// serialize all environment access during this launcher transaction.
#[no_mangle]
pub unsafe extern "C" fn LauncherEnv_Restore(saved: *mut Saved) {
    // SAFETY: initialize the count even on early return; query a literal key.
    unsafe { (*saved).n = 0; }
    let list = unsafe { getenv(c"HEXENWAIL_LAUNCHER_ENV".as_ptr()) };
    if list.is_null() { return; }
    // SAFETY: no environment operation intervenes before copying the string.
    let len = unsafe { CStr::from_ptr(list) }.count_bytes();
    if len == 0 || len >= 512 { return; }
    // SAFETY: the terminated list fits the distinct 512-byte field. Never
    // form a reference to the rest of the uninitialized C stack record.
    let buf = unsafe { (&raw mut (*saved).buf).cast::<u8>() };
    unsafe { copy_nonoverlapping(list.cast(), buf, len + 1); }
    let mut original = [0u8; 160];
    original[..PREFIX.len()].copy_from_slice(PREFIX);
    let mut start = 0;
    let mut n = 0;
    while start <= len {
        // SAFETY: only borrow the unparsed suffix, through the copied NUL.
        // Earlier names remain disjoint and stable even after setenv.
        let name = unsafe { buf.add(start) }.cast::<c_char>();
        let tail = unsafe { core::slice::from_raw_parts_mut(name.cast(), len + 1 - start) };
        let (consumed, fits) = names::take(tail, &mut original);
        start += consumed;
        if !fits { continue; }
        // Nested launchers can record a key twice. Never save the already
        // restored value as the launcher's own value on the second hit.
        // SAFETY: take terminated this key; only the first n slots are live.
        if (0..n).any(|i| unsafe { CStr::from_ptr((*saved).name[i]) == CStr::from_ptr(name) }) {
            continue;
        }
        // SAFETY: n < MAX. Duplicate getenv storage before the next lookup;
        // both keys point outside the environment and include their NUL.
        unsafe {
            let value = getenv(name);
            (*saved).name[n] = name;
            (*saved).ours[n] = if value.is_null() { null_mut() } else { strdup(value) };
            assign(name, getenv(original.as_ptr().cast()));
        }
        n += 1;
        if n == MAX { break; }
    }
    // SAFETY: publish exactly the initialized prefix.
    unsafe { (*saved).n = n as i32; }
}

/// # Safety
/// Pass the exclusive, unmoved Restore record with environment access serialized.
#[no_mangle]
pub unsafe extern "C" fn LauncherEnv_Reapply(saved: *mut Saved) {
    // SAFETY: Restore initialized this prefix and kept the keys in saved.buf.
    let n = unsafe { (*saved).n };
    for i in 0..n as usize {
        // SAFETY: each non-null strdup allocation is released once after
        // setenv has copied it. No references into saved span the call.
        unsafe {
            let value = (*saved).ours[i];
            assign((*saved).name[i], value);
            if !value.is_null() {
                free(value.cast());
                (*saved).ours[i] = null_mut();
            }
        }
    }
    // SAFETY: no owned values remain.
    unsafe { (*saved).n = 0; }
}
