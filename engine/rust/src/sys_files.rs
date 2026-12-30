// SPDX-License-Identifier: GPL-2.0-or-later
// UTF-8 file operations and executable directory discovery (#647).
// Copyright (C) 2026  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void};
use core::ptr::{null, null_mut};
#[cfg(any(windows, target_os = "linux", target_vendor = "apple"))]
use crate::quakestore::{Path, PATH_MAX};

type Str = *const c_char;
type Buf = *mut c_char;
type File = *mut c_void;

extern "C" {
    fn fopen(path: Str, mode: Str) -> File;
    #[cfg_attr(windows, link_name = "_open")]
    fn open(path: Str, flags: c_int, ...) -> c_int;
}

#[cfg(any(windows, target_os = "linux", target_vendor = "apple"))]
mod paths {
    #![forbid(unsafe_code)]

    pub(super) fn separator(path: &[u8]) -> Option<usize> {
        path.iter().rposition(|&c| c == b'/' || (cfg!(windows) && c == b'\\'))
    }

    #[cfg(windows)]
    pub(super) fn exact(n: i32, lossy: i32) -> bool {
        n > 0 && lossy == 0
    }

    #[cfg(windows)]
    pub(super) fn complete(len: u32, capacity: u32) -> bool {
        len > 0 && len < capacity
    }
}

#[cfg(not(windows))]
mod platform {
    use super::*;

    extern "C" {
        // The system adapter reads the target libc's struct stat, including
        // Emscripten's 64-bit time_t on a 32-bit target.
        fn HW_UnixStat(path: Str, size: *mut i64, modified: *mut i64) -> c_int;
    }

    /// # Safety
    /// Provide readable C strings and a valid stdio mode.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_fopen(path: Str, mode: Str) -> File {
        // SAFETY: forward both strings unchanged to the local CRT.
        unsafe { fopen(path, mode) }
    }

    /// # Safety
    /// Provide a readable C path and valid open flags and permissions.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_open(path: Str, flags: c_int, mode: c_int) -> c_int {
        // SAFETY: mode supplies the optional creation argument.
        unsafe { open(path, flags, mode) }
    }

    /// # Safety
    /// Supply a readable C path and writable, disjoint timestamp storage.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_FileMTime(path: Str, mtime: *mut i64) -> c_int {
        // A special file is a successful stat even when it is FS_ENT_NONE.
        // SAFETY: stat accepts a null size; the timestamp is caller-owned.
        unsafe { HW_UnixStat(path, null_mut(), mtime) }.min(0)
    }

    /// # Safety
    /// Keep the returned input path alive for its consumers.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_NativePath(path: Str, _buf: Buf, _size: usize) -> Str {
        path
    }

    /// # Safety
    /// dst must have PATH_MAX writable bytes.
    #[cfg(target_os = "linux")]
    pub(super) unsafe fn executable(dst: Buf) -> bool {
        extern "C" {
            fn readlink(path: Str, dst: Buf, size: usize) -> isize;
        }
        // SAFETY: reserve a terminator; readlink doesn't append one.
        let len = unsafe { readlink(c"/proc/self/exe".as_ptr(), dst, PATH_MAX - 1) };
        if len <= 0 || len as usize >= PATH_MAX - 1 {
            return false;
        }
        // SAFETY: len is in the reserved range above.
        unsafe { *dst.add(len as usize) = 0; }
        true
    }

    /// # Safety
    /// dst must have PATH_MAX writable bytes.
    #[cfg(target_vendor = "apple")]
    pub(super) unsafe fn executable(dst: Buf) -> bool {
        extern "C" {
            fn _NSGetExecutablePath(dst: Buf, size: *mut u32) -> c_int;
            fn realpath(path: Str, resolved: Buf) -> Buf;
        }
        // dyld can return a relative path or a symlink. Resolve the binary
        // itself, not the enclosing .app, before removing the filename.
        let mut raw = core::mem::MaybeUninit::<Path>::uninit();
        let mut size = PATH_MAX as u32;
        // SAFETY: dyld initializes a terminated name only on success;
        // realpath writes to a separate PATH_MAX destination.
        let rc = unsafe { _NSGetExecutablePath(raw.as_mut_ptr().cast(), &mut size) };
        rc == 0 && !unsafe { realpath(raw.as_ptr().cast(), dst) }.is_null()
    }
}

#[cfg(windows)]
mod platform {
    use super::*;
    use core::ffi::CStr;
    use core::mem::MaybeUninit;

    const CP_UTF8: u32 = 65001;
    const CP_ACP: u32 = 0;
    const MB_ERR_INVALID_CHARS: u32 = 8;
    const WC_NO_BEST_FIT_CHARS: u32 = 0x400;
    const ENOMEM: c_int = 12;
    const EINVAL: c_int = 22;

    // The CRT's _stat64, not the default struct stat (which can have a
    // 32-bit size). Checked against the target headers in sys_win_target.c.
    #[repr(C)]
    struct Stat64 {
        dev: u32,
        ino: u16,
        mode: u16,
        nlink: i16,
        uid: i16,
        gid: i16,
        rdev: u32,
        size: i64,
        atime: i64,
        mtime: i64,
        ctime: i64,
    }

    extern "C" {
        fn malloc(size: usize) -> *mut c_void;
        fn free(p: *mut c_void);
        fn _errno() -> *mut c_int;
        fn _wfopen(path: *const u16, mode: *const u16) -> File;
        fn _wopen(path: *const u16, flags: c_int, ...) -> c_int;
        fn _stat64(path: Str, st: *mut Stat64) -> c_int;
        fn _wstat64(path: *const u16, st: *mut Stat64) -> c_int;
    }

    extern "system" {
        fn MultiByteToWideChar(cp: u32, flags: u32, src: Str, n: i32, dst: *mut u16, cap: i32) -> i32;
        fn WideCharToMultiByte(cp: u32, flags: u32, src: *const u16, n: i32, dst: Buf, cap: i32,
                               default: Str, used: *mut i32) -> i32;
        fn GetShortPathNameW(path: *const u16, dst: *mut u16, cap: u32) -> u32;
        fn GetModuleFileNameW(module: *mut c_void, dst: *mut u16, cap: u32) -> u32;
        fn GetModuleFileNameA(module: *mut c_void, dst: Buf, cap: u32) -> u32;
    }

    // The environment and a failed wide argv conversion can supply ANSI
    // bytes. Only an invalid UTF-8 path goes to the narrow CRT. Engine paths
    // fit the stack; longer inputs must not be truncated or misread as ANSI.
    /// # Safety
    /// path is a stable C string. wide may use the UTF-16 result only during its call.
    unsafe fn with_path<T>(path: Str, failure: T, ansi: impl FnOnce() -> T,
                           wide: impl FnOnce(*const u16) -> T) -> T {
        // SAFETY: a zero-capacity sizing pass reads through path's NUL.
        let len = unsafe { MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, null_mut(), 0) };
        if len <= 0 {
            return ansi();
        }
        let mut stack = MaybeUninit::<[u16; PATH_MAX]>::uninit();
        let heap = len as usize > PATH_MAX;
        let dst = if heap {
            // SAFETY: len is a positive signed 32-bit count including the NUL.
            let p = unsafe { malloc(len as usize * size_of::<u16>()) }.cast::<u16>();
            if p.is_null() {
                // SAFETY: _errno returns the current thread's writable slot.
                unsafe { *_errno() = ENOMEM; }
                return failure;
            }
            p
        } else {
            stack.as_mut_ptr().cast()
        };
        // SAFETY: both storage choices hold len units, disjoint from path.
        let n = unsafe { MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, dst, len) };
        let result = if n == len {
            wide(dst)
        } else {
            ansi()
        };
        if heap {
            // SAFETY: only the malloc branch owns dst, and wide is done.
            unsafe { free(dst.cast()); }
        }
        result
    }

    /// # Safety
    /// Provide readable C strings and a valid CRT mode.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_fopen(path: Str, mode: Str) -> File {
        let wide = |wpath| {
            let mut buf = MaybeUninit::<[u16; 16]>::uninit();
            let wmode = buf.as_mut_ptr().cast();
            // SAFETY: mode is terminated and the stack buffer holds 16 units.
            if unsafe { MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 16) } == 0 {
                // SAFETY: _errno returns the current thread's writable slot.
                unsafe { *_errno() = EINVAL; }
                return null_mut();
            }
            // SAFETY: with_path and the conversion above supplied terminated inputs.
            unsafe { _wfopen(wpath, wmode) }
        };
        // SAFETY: caller provides both narrow strings; wide retains neither.
        unsafe { with_path(path, null_mut(), || fopen(path, mode), wide) }
    }

    /// # Safety
    /// Provide a readable C path and valid CRT flags and permissions.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_open(path: Str, flags: c_int, mode: c_int) -> c_int {
        // SAFETY: use the original path or with_path's temporary terminated
        // conversion synchronously, with the same creation mode.
        let ansi = || unsafe { open(path, flags, mode) };
        let wide = |wpath| unsafe { _wopen(wpath, flags, mode) };
        unsafe { with_path(path, -1, ansi, wide) }
    }

    /// # Safety
    /// Supply a readable C path and writable, disjoint timestamp storage.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_FileMTime(path: Str, mtime: *mut i64) -> c_int {
        let mut st = MaybeUninit::<Stat64>::uninit();
        let p = st.as_mut_ptr();
        // SAFETY: both calls use the checked CRT layout and consume only
        // their respective live, terminated paths.
        if unsafe { with_path(path, -1, || _stat64(path, p), |wpath| _wstat64(wpath, p)) } != 0 {
            return -1;
        }
        // SAFETY: successful stat initialized mtime.
        unsafe { *mtime = (*p).mtime; }
        0
    }

    /// # Safety
    /// Supply a terminated wide path and cap separate writable bytes.
    unsafe fn to_acp(path: *const u16, buf: Buf, cap: i32) -> bool {
        // A best-fit mapping (e.g. a Cyrillic letter to a Latin look-alike)
        // names a different file. Reject any substitution.
        let mut lossy = 0;
        // SAFETY: the conversion is bounded by the supplied output capacity.
        let n = unsafe { WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, buf, cap, null(), &mut lossy) };
        paths::exact(n, lossy)
    }

    /// # Safety
    /// Supply a C path and size disjoint writable bytes. The result may
    /// borrow either input; keep its storage live while using the name.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_NativePath(path: Str, buf: Buf, size: usize) -> Str {
        // SAFETY: the caller guarantees a terminated input.
        if unsafe { CStr::from_ptr(path) }.to_bytes().is_ascii() {
            return path;
        }
        let wide = |wpath| {
            let cap = size.min(i32::MAX as usize) as i32;
            if cap == 0 {
                return null();
            }
            // SAFETY: with_path keeps the terminated conversion alive, and
            // cap is bounded by the caller's separate output storage.
            if unsafe { to_acp(wpath, buf, cap) } {
                return buf;
            }
            // 8.3 names may not exist (missing file or disabled on volume).
            // SAFETY: a zero-size query needs no destination.
            let len = unsafe { GetShortPathNameW(wpath, null_mut(), 0) };
            if len == 0 {
                return null();
            }
            // SAFETY: Win32 path lengths fit a byte allocation of u16 units.
            let short = unsafe { malloc(len as usize * size_of::<u16>()) }.cast::<u16>();
            if short.is_null() {
                return null();
            }
            // SAFETY: the allocation holds len units. Only convert a complete
            // terminated path, then release the sole temporary allocation.
            let n = unsafe { GetShortPathNameW(wpath, short, len) };
            let ok = paths::complete(n, len) && unsafe { to_acp(short, buf, cap) };
            unsafe { free(short.cast()); }
            if ok { buf } else { null() }
        };
        // SAFETY: wide returns only the caller's buffer or null.
        unsafe { with_path(path, null(), || path, wide) }
    }

    /// # Safety
    /// dst must have PATH_MAX writable bytes.
    pub(super) unsafe fn executable(dst: Buf) -> bool {
        let mut buf = MaybeUninit::<[u16; PATH_MAX]>::uninit();
        let wide = buf.as_mut_ptr().cast();
        // SAFETY: a null module queries this executable; wide has PATH_MAX units.
        let len = unsafe { GetModuleFileNameW(null_mut(), wide, PATH_MAX as u32) };
        if !paths::complete(len, PATH_MAX as u32) {
            return false;
        }
        // SAFETY: the wide name is complete and dst holds PATH_MAX bytes.
        if unsafe { WideCharToMultiByte(CP_UTF8, 0, wide, -1, dst, PATH_MAX as i32, null(), null_mut()) } > 0 {
            return true;
        }
        // UTF-8 may not fit where an ANSI path would. Sys_fopen accepts it.
        // SAFETY: same module and destination capacity as above.
        let len = unsafe { GetModuleFileNameA(null_mut(), dst, PATH_MAX as u32) };
        paths::complete(len, PATH_MAX as u32)
    }
}

pub use platform::{Sys_FileMTime, Sys_NativePath, Sys_fopen, Sys_open};

/// # Safety
/// Resolve once on the main thread before concurrent readers start. Never
/// mutate or free the published directory.
#[cfg(any(windows, target_os = "linux", target_vendor = "apple"))]
#[no_mangle]
pub unsafe extern "C" fn Sys_GetExeDir() -> Str {
    // sys.h requires first resolution on the main thread. Cache failure as
    // well as success, and never rewrite a published path on a later call.
    static mut DIR: Path = [0; PATH_MAX];
    static mut RESULT: Option<Str> = None;
    // SAFETY: the first call is serialized and no later call writes RESULT.
    if let Some(path) = unsafe { RESULT } {
        return path;
    }
    let dst = (&raw mut DIR).cast();
    let mut dir = null();
    // SAFETY: only the first caller writes DIR; it holds PATH_MAX bytes.
    if unsafe { platform::executable(dst) } {
        // SAFETY: success guarantees a terminated path. End the borrow before
        // replacing its last separator with a NUL.
        let path = unsafe { core::ffi::CStr::from_ptr(dst) }.to_bytes();
        if let Some(i) = paths::separator(path) {
            // SAFETY: i is inside this unpublished path.
            unsafe { *dst.add(i) = 0; }
            dir = dst;
        }
    }
    // SAFETY: publish the final value once, including a failed lookup.
    unsafe { RESULT = Some(dir); }
    dir
}

/// # Safety
/// As on supported platforms, make the initial call on the main thread.
#[cfg(not(any(windows, target_os = "linux", target_vendor = "apple")))]
#[no_mangle]
pub unsafe extern "C" fn Sys_GetExeDir() -> Str {
    null()
}
