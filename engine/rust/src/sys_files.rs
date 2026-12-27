// SPDX-License-Identifier: GPL-2.0-or-later
// UTF-8 file operations and executable directory discovery (#647).
// Copyright (C) 2026  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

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

#[cfg(not(windows))]
mod platform {
    use super::*;

    extern "C" {
        // The system adapter reads the target libc's struct stat, including
        // Emscripten's 64-bit time_t on a 32-bit target.
        fn HW_UnixStat(path: Str, size: *mut i64, modified: *mut i64) -> c_int;
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_fopen(path: Str, mode: Str) -> File {
        fopen(path, mode)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_open(path: Str, flags: c_int, mode: c_int) -> c_int {
        open(path, flags, mode)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_FileMTime(path: Str, mtime: *mut i64) -> c_int {
        // A special file is a successful stat even when it is FS_ENT_NONE.
        HW_UnixStat(path, null_mut(), mtime).min(0)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_NativePath(path: Str, _buf: Buf, _size: usize) -> Str {
        path
    }

    #[cfg(target_os = "linux")]
    pub(super) unsafe fn executable(dst: Buf) -> bool {
        extern "C" {
            fn readlink(path: Str, dst: Buf, size: usize) -> isize;
        }
        let len = readlink(c"/proc/self/exe".as_ptr(), dst, PATH_MAX - 1);
        if len <= 0 || len as usize >= PATH_MAX - 1 {
            return false;
        }
        *dst.add(len as usize) = 0;
        true
    }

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
        _NSGetExecutablePath(raw.as_mut_ptr().cast(), &mut size) == 0
            && !realpath(raw.as_ptr().cast(), dst).is_null()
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
    // 32-bit size). Checked against the target headers in sys_win_target.h.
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
    unsafe fn with_path<T>(path: Str, failure: T, ansi: impl FnOnce() -> T,
                           wide: impl FnOnce(*const u16) -> T) -> T {
        let len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, null_mut(), 0);
        if len <= 0 {
            return ansi();
        }
        let mut stack = MaybeUninit::<[u16; PATH_MAX]>::uninit();
        let heap = len as usize > PATH_MAX;
        let dst = if heap {
            let p = malloc(len as usize * size_of::<u16>()).cast::<u16>();
            if p.is_null() {
                *_errno() = ENOMEM;
                return failure;
            }
            p
        } else {
            stack.as_mut_ptr().cast()
        };
        let result = if MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, dst, len) == len {
            wide(dst)
        } else {
            ansi()
        };
        if heap {
            free(dst.cast());
        }
        result
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_fopen(path: Str, mode: Str) -> File {
        with_path(path, null_mut(), || fopen(path, mode), |wpath| {
            let mut buf = MaybeUninit::<[u16; 16]>::uninit();
            let wmode = buf.as_mut_ptr().cast();
            if MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 16) == 0 {
                *_errno() = EINVAL;
                return null_mut();
            }
            _wfopen(wpath, wmode)
        })
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_open(path: Str, flags: c_int, mode: c_int) -> c_int {
        with_path(path, -1, || open(path, flags, mode), |wpath| _wopen(wpath, flags, mode))
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_FileMTime(path: Str, mtime: *mut i64) -> c_int {
        let mut st = MaybeUninit::<Stat64>::uninit();
        let p = st.as_mut_ptr();
        if with_path(path, -1, || _stat64(path, p), |wpath| _wstat64(wpath, p)) != 0 {
            return -1;
        }
        *mtime = (*p).mtime;
        0
    }

    unsafe fn to_acp(path: *const u16, buf: Buf, cap: i32) -> bool {
        // A best-fit mapping (e.g. a Cyrillic letter to a Latin look-alike)
        // names a different file. Reject any substitution.
        let mut lossy = 0;
        WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, buf, cap, null(), &mut lossy) > 0
            && lossy == 0
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_NativePath(path: Str, buf: Buf, size: usize) -> Str {
        if CStr::from_ptr(path).to_bytes().is_ascii() {
            return path;
        }
        with_path(path, null(), || path, |wpath| {
            let cap = size.min(i32::MAX as usize) as i32;
            if cap == 0 {
                return null();
            }
            if to_acp(wpath, buf, cap) {
                return buf;
            }
            // 8.3 names may not exist (missing file or disabled on volume).
            let len = GetShortPathNameW(wpath, null_mut(), 0);
            if len == 0 {
                return null();
            }
            let short = malloc(len as usize * size_of::<u16>()).cast::<u16>();
            if short.is_null() {
                return null();
            }
            let n = GetShortPathNameW(wpath, short, len);
            let ok = n > 0 && n < len && to_acp(short, buf, cap);
            free(short.cast());
            if ok { buf } else { null() }
        })
    }

    pub(super) unsafe fn executable(dst: Buf) -> bool {
        let mut buf = MaybeUninit::<[u16; PATH_MAX]>::uninit();
        let wide = buf.as_mut_ptr().cast();
        let len = GetModuleFileNameW(null_mut(), wide, PATH_MAX as u32);
        if len == 0 || len as usize >= PATH_MAX {
            return false;
        }
        if WideCharToMultiByte(CP_UTF8, 0, wide, -1, dst, PATH_MAX as i32, null(), null_mut()) > 0 {
            return true;
        }
        // UTF-8 may not fit where an ANSI path would. Sys_fopen accepts it.
        let len = GetModuleFileNameA(null_mut(), dst, PATH_MAX as u32);
        len > 0 && (len as usize) < PATH_MAX
    }
}

pub use platform::{Sys_FileMTime, Sys_NativePath, Sys_fopen, Sys_open};

#[cfg(any(windows, target_os = "linux", target_vendor = "apple"))]
#[no_mangle]
pub unsafe extern "C" fn Sys_GetExeDir() -> Str {
    // sys.h requires first resolution on the main thread. Cache failure as
    // well as success, and never rewrite a published path on a later call.
    static mut DIR: Path = [0; PATH_MAX];
    static mut RESULT: Option<Str> = None;
    if let Some(path) = RESULT {
        return path;
    }
    let dst = (&raw mut DIR).cast();
    let mut dir = null();
    if platform::executable(dst) {
        let path = core::ffi::CStr::from_ptr(dst).to_bytes();
        if let Some(i) = path.iter().rposition(|&c| c == b'/' || (cfg!(windows) && c == b'\\')) {
            *dst.add(i) = 0;
            dir = dst;
        }
    }
    RESULT = Some(dir);
    dir
}

#[cfg(not(any(windows, target_os = "linux", target_vendor = "apple")))]
#[no_mangle]
pub unsafe extern "C" fn Sys_GetExeDir() -> Str {
    null()
}
