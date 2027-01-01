// SPDX-License-Identifier: GPL-2.0-or-later
// Win32 path conversions for file I/O and startup (#647).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

use crate::{Buf, Handle, Text as Str};
use core::mem::MaybeUninit;
use core::ptr::{null, null_mut};

pub(crate) const CP_UTF8: u32 = 65001;
pub(crate) const CP_ACP: u32 = 0;
const MB_ERR_INVALID_CHARS: u32 = 8;

extern "system" {
    pub(crate) fn MultiByteToWideChar(cp: u32, flags: u32, src: Str, n: i32, dst: *mut u16, cap: i32) -> i32;
    pub(crate) fn WideCharToMultiByte(cp: u32, flags: u32, src: *const u16, n: i32, dst: Buf, cap: i32,
                                      default: Str, used: *mut i32) -> i32;
    fn GetModuleFileNameW(module: Handle, dst: *mut u16, cap: u32) -> u32;
    fn GetModuleFileNameA(module: Handle, dst: Buf, cap: u32) -> u32;
}

/// Decode strictly, leaving the choice of ANSI fallback to the caller.
/// # Safety
/// Supply a terminated input and cap separate writable UTF-16 units, or
/// null and zero for a sizing query. The count includes the terminator.
pub(crate) unsafe fn wide_utf8(path: Str, out: *mut u16, cap: i32) -> i32 {
    // SAFETY: Win32 reads through the terminator and writes at most cap units.
    unsafe { MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, out, cap) }
}

/// # Safety
/// Provide a terminated wide path and cap separate writable bytes (or null
/// for a zero-capacity query). cap must fit a signed Win32 count.
pub(crate) unsafe fn utf8(path: *const u16, out: Buf, cap: usize) -> i32 {
    // SAFETY: Win32 reads through the terminator, writing at most cap bytes.
    unsafe { WideCharToMultiByte(CP_UTF8, 0, path, -1, out, cap as i32, null(), null_mut()) }
}

pub(crate) fn complete(len: u32, capacity: u32) -> bool {
    len > 0 && len < capacity
}

#[derive(PartialEq, Eq)]
pub(crate) enum ModuleName {
    Directory,
    Argv0,
}

/// Return true for a complete executable name. Directory discovery requires
/// a complete wide lookup; argv[0] always gets a terminated string.
/// # Safety
/// dst must hold N writable bytes, with N positive and fitting a Win32 int.
pub(crate) unsafe fn module_name<const N: usize>(dst: Buf, usage: ModuleName) -> bool {
    let mut buffer = MaybeUninit::<[u16; N]>::uninit();
    let wide = buffer.as_mut_ptr().cast();
    // SAFETY: a null module queries this executable; wide has N units.
    let len = unsafe { GetModuleFileNameW(null_mut(), wide, N as u32) };
    if complete(len, N as u32) {
        // SAFETY: the wide name is terminated and dst holds N separate bytes.
        if unsafe { utf8(wide, dst, N) } != 0 {
            return true;
        }
    } else if usage == ModuleName::Directory {
        return false;
    }
    // UTF-8 may not fit where an ANSI name would. Sys_fopen accepts both.
    // SAFETY: same module and destination capacity as above.
    let len = unsafe { GetModuleFileNameA(null_mut(), dst, N as u32) };
    if usage == ModuleName::Argv0 {
        // SAFETY: force a NUL on failure or truncation within the N-byte buffer.
        unsafe { *dst.add(if len == 0 { 0 } else { N - 1 }) = 0; }
    }
    complete(len, N as u32)
}
