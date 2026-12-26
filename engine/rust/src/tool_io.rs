// SPDX-License-Identifier: GPL-2.0-or-later
// File and directory services from utils/common/util_io.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The tools pass native byte strings and CRT FILE pointers. They own loaded
// buffers (free), and serialize one search at a time. A found name belongs to
// the search, valid only until the next call to Q_FindNextFile or Q_FindClose.

use crate::tool_cmd::{qerr_strlcat, qerr_strlcpy, COM_Error};
use crate::tool_path::{is_separator, MAX_OSPATH};
use core::ffi::{c_char, c_int, c_long, c_ulong, c_void, CStr};
use core::mem::MaybeUninit;
use core::ptr::{null, null_mut};

pub use platform::*;

type Str = *const c_char;
type Buf = *mut c_char;
type Handle = *mut c_void;
const FILE: c_int = 1;
const DIRECTORY: c_int = 2;
const SEEK_SET: c_int = 0;
const SEEK_END: c_int = 2;

extern "C" {
    fn malloc(size: usize) -> Handle;
    fn HW_ToolErrno() -> c_int;
    fn strerror(error: c_int) -> Buf;
    fn fopen(path: Str, mode: Str) -> Handle;
    fn fclose(file: Handle) -> c_int;
    fn ftell(file: Handle) -> c_long;
    fn fseek(file: Handle, offset: c_long, origin: c_int) -> c_int;
    fn fread(buf: Handle, size: usize, count: usize, file: Handle) -> usize;
    fn fwrite(buf: *const c_void, size: usize, count: usize, file: Handle) -> usize;
}

#[cfg(not(windows))]
mod platform {
    use super::*;
    use crate::strlcpy::q_strlcpy;
    use crate::tool_cmd::SafeStrdup;

    extern "C" {
        static HW_ToolExist: c_int;
        static HW_ToolPathname: c_int;
        fn HW_ToolMkdir(path: Str) -> c_int;
        fn HW_ToolStat(path: Str, size: *mut c_long) -> c_int;
        fn HW_ToolOpenDir(path: Str) -> Handle;
        fn HW_ToolReadDir(dir: Handle) -> Str;
        fn HW_ToolCloseDir(dir: Handle);
        fn fnmatch(pattern: Str, name: Str, flags: c_int) -> c_int;
        fn free(ptr: Handle);
        fn getcwd(out: Buf, size: usize) -> Buf;
        fn rmdir(path: Str) -> c_int;
        fn unlink(path: Str) -> c_int;
        fn rename(from: Str, to: Str) -> c_int;
    }

    static mut DIR: Handle = null_mut();
    static mut PATTERN: Buf = null_mut();
    static mut MATCH_PATH: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
    static mut PREFIX: usize = 0;

    #[no_mangle]
    pub unsafe extern "C" fn Q_FindFirstFile(path: Str, pattern: Str) -> Str {
        if !DIR.is_null() {
            COM_Error(c"FindFirst without FindClose".as_ptr());
        }
        DIR = HW_ToolOpenDir(path);
        if DIR.is_null() {
            return null();
        }
        PATTERN = SafeStrdup(pattern);
        // Keep the directory prefix across calls. As in util_io.c, replace
        // one trailing slash or backslash with the slash used for stat.
        let dst = (&raw mut MATCH_PATH).cast::<c_char>();
        let len = q_strlcpy(dst, path, MAX_OSPATH);
        PREFIX = len.min(MAX_OSPATH - 1);
        if len == PREFIX && len != 0 && matches!(*dst.add(len - 1) as u8, b'/' | b'\\') {
            PREFIX -= 1;
        }
        if PREFIX < MAX_OSPATH - 1 {
            *dst.add(PREFIX) = b'/' as c_char;
            PREFIX += 1;
        }
        Q_FindNextFile()
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_FindNextFile() -> Str {
        if DIR.is_null() {
            return null();
        }
        let path = (&raw mut MATCH_PATH).cast::<c_char>();
        loop {
            let name = HW_ToolReadDir(DIR);
            if name.is_null() {
                return null();
            }
            if fnmatch(PATTERN, name, HW_ToolPathname) == 0 {
                q_strlcpy(path.add(PREFIX), name, MAX_OSPATH - PREFIX);
                if Q_FileType(path) == FILE {
                    return name;
                }
            }
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_FindClose() {
        if !DIR.is_null() {
            HW_ToolCloseDir(DIR);
            DIR = null_mut();
            free(PATTERN.cast());
            PATTERN = null_mut();
        }
    }

    pub(super) unsafe fn cwd(out: Buf, size: usize) -> bool {
        !getcwd(out, size).is_null()
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_mkdir(path: Str) {
        if HW_ToolMkdir(path) != 0 {
            if HW_ToolErrno() == HW_ToolExist && Q_FileType(path) == DIRECTORY {
                return;
            }
            COM_Error(c"Unable to create directory %s: %s".as_ptr(), path, strerror(HW_ToolErrno()));
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_rmdir(path: Str) -> c_int {
        rmdir(path)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_unlink(path: Str) -> c_int {
        unlink(path)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_rename(from: Str, to: Str) -> c_int {
        rename(from, to)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_filesize(path: Str) -> c_long {
        let mut size = 0;
        if HW_ToolStat(path, &mut size) == FILE { size } else { -1 }
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_FileType(path: Str) -> c_int {
        HW_ToolStat(path, null_mut())
    }
}

#[cfg(windows)]
mod platform {
    use super::*;

    const INVALID: Handle = usize::MAX as Handle;
    const ERROR_ALREADY_EXISTS: u32 = 183;
    const ATTR_DIRECTORY: u32 = 0x10;

    // WIN32_FIND_DATAA: the tools use the ANSI filesystem API, including
    // its wildcard rules, and fopen on the resulting narrow paths.
    #[repr(C)]
    struct FindData {
        attrs: u32,
        times: [u32; 6],
        high: u32,
        low: u32,
        reserved: [u32; 2],
        name: [c_char; 260],
        alternate: [c_char; 14],
    }

    extern "system" {
        fn FindFirstFileA(path: Str, data: *mut FindData) -> Handle;
        fn FindNextFileA(handle: Handle, data: *mut FindData) -> i32;
        fn FindClose(handle: Handle) -> i32;
        fn GetCurrentDirectoryA(size: u32, out: Buf) -> u32;
        fn CreateDirectoryA(path: Str, security: Handle) -> i32;
        fn GetLastError() -> u32;
        fn RemoveDirectoryA(path: Str) -> i32;
        fn DeleteFileA(path: Str) -> i32;
        fn MoveFileA(from: Str, to: Str) -> i32;
        fn GetFileAttributesA(path: Str) -> u32;
    }
    extern "C" {
        fn q_snprintf(dst: Buf, size: usize, fmt: Str, ...) -> c_int;
    }

    static mut FIND: Handle = INVALID;
    static mut DATA: MaybeUninit<FindData> = MaybeUninit::uninit();

    #[no_mangle]
    pub unsafe extern "C" fn Q_FindFirstFile(path: Str, pattern: Str) -> Str {
        if FIND != INVALID {
            COM_Error(c"FindFirst without FindClose".as_ptr());
        }
        let mut spec = MaybeUninit::<[c_char; MAX_OSPATH]>::uninit();
        let dst = spec.as_mut_ptr().cast();
        q_snprintf(dst, MAX_OSPATH, c"%s/%s".as_ptr(), path, pattern);
        let data = (&raw mut DATA).cast::<FindData>();
        FIND = FindFirstFileA(dst, data);
        if FIND == INVALID {
            return null();
        }
        if (*data).attrs & ATTR_DIRECTORY != 0 {
            return Q_FindNextFile();
        }
        (&raw const (*data).name).cast()
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_FindNextFile() -> Str {
        let data = (&raw mut DATA).cast::<FindData>();
        while FIND != INVALID && FindNextFileA(FIND, data) != 0 {
            if (*data).attrs & ATTR_DIRECTORY == 0 {
                return (&raw const (*data).name).cast();
            }
        }
        null()
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_FindClose() {
        if FIND != INVALID {
            FindClose(FIND);
            FIND = INVALID;
        }
    }

    pub(super) unsafe fn cwd(out: Buf, size: usize) -> bool {
        let len = GetCurrentDirectoryA(size as u32, out);
        len != 0 && len as usize <= size
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_mkdir(path: Str) {
        if CreateDirectoryA(path, null_mut()) == 0 && GetLastError() != ERROR_ALREADY_EXISTS {
            COM_Error(c"Unable to create directory %s".as_ptr(), path);
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_rmdir(path: Str) -> c_int {
        -c_int::from(RemoveDirectoryA(path) == 0)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_unlink(path: Str) -> c_int {
        -c_int::from(DeleteFileA(path) == 0)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_rename(from: Str, to: Str) -> c_int {
        -c_int::from(MoveFileA(from, to) == 0)
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_filesize(path: Str) -> c_long {
        let mut data = MaybeUninit::<FindData>::uninit();
        let data = data.as_mut_ptr();
        let handle = FindFirstFileA(path, data);
        if handle == INVALID {
            return -1;
        }
        FindClose(handle);
        if (*data).attrs & ATTR_DIRECTORY != 0 { -1 } else { (*data).low as c_long }
    }

    #[no_mangle]
    pub unsafe extern "C" fn Q_FileType(path: Str) -> c_int {
        match GetFileAttributesA(path) {
            u32::MAX => 0,
            attrs if attrs & ATTR_DIRECTORY != 0 => DIRECTORY,
            _ => FILE,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Q_getwd(out: Buf, size: usize, trailing: c_int) {
    if !platform::cwd(out, size) {
        COM_Error(c"Couldn't determine current directory".as_ptr());
    }
    if trailing != 0 {
        let bytes = CStr::from_ptr(out).to_bytes();
        if bytes.last().is_some_and(|&c| !is_separator(c)) {
            // The line number is part of the tools' overflow diagnostic.
            let (line, sep) = if cfg!(windows) { (124, c"\\") } else { (395, c"/") };
            qerr_strlcat(c"Q_getwd".as_ptr(), line, out, sep.as_ptr(), size);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Q_filelength(file: Handle) -> c_long {
    let pos = ftell(file);
    fseek(file, 0, SEEK_END);
    let end = ftell(file);
    fseek(file, pos, SEEK_SET);
    end
}

unsafe fn safe_open(path: Str, mode: &CStr) -> Handle {
    let file = fopen(path, mode.as_ptr());
    if file.is_null() {
        COM_Error(c"Error opening %s: %s".as_ptr(), path, strerror(HW_ToolErrno()));
    }
    file
}

#[no_mangle]
pub unsafe extern "C" fn SafeOpenWrite(path: Str) -> Handle {
    safe_open(path, c"wb")
}

#[no_mangle]
pub unsafe extern "C" fn SafeOpenRead(path: Str) -> Handle {
    safe_open(path, c"rb")
}

#[no_mangle]
pub unsafe extern "C" fn SafeRead(file: Handle, buf: Handle, count: c_int) {
    if count < 0 || fread(buf, 1, count as usize, file) != count as usize {
        COM_Error(c"File read failure".as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn SafeWrite(file: Handle, buf: *const c_void, count: c_int) {
    if count < 0 || fwrite(buf, 1, count as usize, file) != count as usize {
        COM_Error(c"File write failure".as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn LoadFile(path: Str, out: *mut Handle) -> c_int {
    let file = SafeOpenRead(path);
    let len = Q_filelength(file);
    // Both SafeRead and the public return type use a signed int.
    if len < 0 || len > c_int::MAX as c_long {
        COM_Error(c"File read failure".as_ptr());
    }
    let buf = malloc(len as usize + 1);
    if buf.is_null() {
        COM_Error(c"LoadFile failed for %lu bytes.".as_ptr(), len as c_ulong);
    }
    *buf.cast::<u8>().add(len as usize) = 0;
    SafeRead(file, buf, len as c_int);
    fclose(file);
    *out = buf;
    len as c_int
}

#[no_mangle]
pub unsafe extern "C" fn SaveFile(path: Str, buf: *const c_void, count: c_int) {
    let file = SafeOpenWrite(path);
    SafeWrite(file, buf, count);
    fclose(file);
}

#[no_mangle]
pub unsafe extern "C" fn CreatePath(path: Buf) {
    if path.is_null() || *path == 0 {
        return;
    }
    let mut p = path;
    if cfg!(windows) && *p.add(1) as u8 == b':' {
        p = p.add(2);
    }
    if is_separator(*p as u8) {
        p = p.add(1);
    }
    while *p != 0 {
        let c = *p;
        if is_separator(c as u8) {
            *p = 0;
            Q_mkdir(path);
            *p = c;
        }
        p = p.add(1);
    }
}

unsafe fn open_copy_target(path: Str) -> Handle {
    let out = fopen(path, c"wb".as_ptr());
    if out.is_null() {
        COM_Error(c"Unable to create file %s".as_ptr(), path);
    }
    out
}

// A short read must not write the partial block. PAK extraction leaves
// the input open at its new cursor and reports failure to the caller.
unsafe fn copy_bytes(input: Handle, output: Handle, mut remaining: usize) -> c_int {
    const BLOCK: usize = 8192;
    let mut buf = MaybeUninit::<[u8; BLOCK]>::uninit();
    while remaining != 0 {
        let n = remaining.min(BLOCK);
        if fread(buf.as_mut_ptr().cast(), 1, n, input) != n
            || fwrite(buf.as_ptr().cast(), 1, n, output) != n
        {
            return 1;
        }
        remaining -= n;
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn Q_CopyFile(from: Str, to: Str) -> c_int {
    let mut path = MaybeUninit::<[c_char; MAX_OSPATH]>::uninit();
    let tmp = path.as_mut_ptr().cast();
    qerr_strlcpy(c"Q_CopyFile".as_ptr(), line!() as c_int, tmp, to, MAX_OSPATH);
    CreatePath(tmp);
    let input = fopen(from, c"rb".as_ptr());
    if input.is_null() {
        COM_Error(c"Unable to open file %s".as_ptr(), from);
    }
    let output = open_copy_target(to);
    let status = copy_bytes(input, output, Q_filelength(input) as usize);
    fclose(input);
    fclose(output);
    status
}

#[no_mangle]
pub unsafe extern "C" fn Q_WriteFileFromHandle(input: Handle, path: Buf, size: usize) -> c_int {
    CreatePath(path);
    let output = open_copy_target(path);
    let status = copy_bytes(input, output, size);
    fclose(output);
    status
}
