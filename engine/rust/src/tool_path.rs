// SPDX-License-Identifier: GPL-2.0-or-later
// Utility filename and game directory handling, from utils/common/pathutil.c
// and utils/common/qdir.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

//! The utilities operate on NUL-terminated byte strings, not UTF-8 or
//! normalized paths. Callers supply writable buffers of the advertised sizes
//! and serialize access to qdir.h's globals and the two expansion buffers.
//! The line numbers passed to qerr_* are part of the tools' diagnostics.

use crate::strlcpy::q_strlcpy;
use core::ffi::{c_char, c_int, CStr};
use core::mem::MaybeUninit;
use core::ptr;

// common/q_stdinc.h uses the target's PATH_MAX, unlike qdir.h's fixed arrays.
pub(crate) const MAX_OSPATH: usize = if cfg!(windows) {
    260
} else if cfg!(any(
    target_vendor = "apple",
    target_os = "freebsd",
    target_os = "netbsd",
    target_os = "openbsd",
    target_os = "dragonfly"
)) {
    1024
} else {
    4096
};

pub(crate) fn is_separator(c: u8) -> bool {
    c == b'/' || (cfg!(windows) && c == b'\\')
}

unsafe fn is_absolute(path: *const c_char) -> bool {
    // filenames.h treats drive-relative names (D:file) as absolute too.
    is_separator(*path as u8) || (cfg!(windows) && *path != 0 && *path.add(1) as u8 == b':')
}

extern "C" {
    fn qerr_strlcat(caller: *const c_char, line: c_int, dst: *mut c_char, src: *const c_char, size: usize) -> usize;
    fn qerr_strlcpy(caller: *const c_char, line: c_int, dst: *mut c_char, src: *const c_char, size: usize) -> usize;
    fn qerr_snprintf(caller: *const c_char, line: c_int, dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
    fn COM_Error(fmt: *const c_char, ...) -> !;
    fn printf(fmt: *const c_char, ...) -> c_int;
    fn Q_getwd(out: *mut c_char, size: usize, trailing_dirsep: c_int);
    fn Q_CopyFile(from: *const c_char, to: *const c_char) -> c_int;
}

#[no_mangle]
pub unsafe extern "C" fn DefaultExtension(path: *mut c_char, extension: *const c_char, len: usize) {
    let bytes = CStr::from_ptr(path).to_bytes();
    // Byte zero is never considered an extension marker.
    if bytes.is_empty() {
        return;
    }
    for &ch in bytes[1..].iter().rev() {
        if ch == b'.' {
            return;
        }
        if is_separator(ch) {
            break;
        }
    }
    qerr_strlcat(c"DefaultExtension".as_ptr(), 66, path, extension, len);
}

#[no_mangle]
pub unsafe extern "C" fn DefaultPath(path: *mut c_char, basepath: *const c_char, len: usize) {
    if is_absolute(path) {
        return;
    }
    let caller = c"DefaultPath".as_ptr();
    let mut temp = MaybeUninit::<[c_char; MAX_OSPATH]>::uninit();
    let tmp = temp.as_mut_ptr().cast();
    qerr_strlcpy(caller, 76, tmp, path, MAX_OSPATH);
    qerr_strlcpy(caller, 77, path, basepath, len);
    qerr_strlcat(caller, 78, path, tmp, len);
}

#[no_mangle]
pub unsafe extern "C" fn StripFilename(path: *mut c_char) {
    let bytes = CStr::from_ptr(path).to_bytes();
    if !bytes.is_empty() {
        let end = bytes.iter().rposition(|&ch| is_separator(ch)).unwrap_or(0);
        *path.add(end) = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn StripExtension(path: *mut c_char) {
    let bytes = CStr::from_ptr(path).to_bytes();
    // The C scan checks for a separator *after* stepping back one byte.
    for i in (1..bytes.len()).rev() {
        if bytes[i] == b'.' {
            *path.add(i) = 0;
            break;
        }
        if is_separator(bytes[i - 1]) {
            break;
        }
    }
}

// ExtractFilePath/Base look for a separator *before* the last byte, even
// when the last byte is itself a slash. A one-byte input yields neither part.
fn file_parts(bytes: &[u8]) -> (&[u8], &[u8]) {
    if bytes.len() < 2 {
        return (&[], &[]);
    }
    let prefix = &bytes[..bytes.len() - 1];
    let start = prefix.iter().rposition(|&ch| is_separator(ch)).map_or(0, |i| i + 1);
    bytes.split_at(start)
}

unsafe fn extract(part: &[u8], out: *mut c_char, size: usize) {
    // As in pathutil.c, out must have room for at least a terminator.
    let n = part.len().min(size.saturating_sub(1));
    ptr::copy(part.as_ptr().cast(), out, n);
    *out.add(n) = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ExtractFilePath(input: *const c_char, out: *mut c_char, size: usize) {
    let (dir, _) = file_parts(CStr::from_ptr(input).to_bytes());
    extract(dir, out, size);
}

#[no_mangle]
pub unsafe extern "C" fn ExtractFileBase(input: *const c_char, out: *mut c_char, size: usize) {
    let (_, name) = file_parts(CStr::from_ptr(input).to_bytes());
    let end = name.iter().position(|&ch| ch == b'.').unwrap_or(name.len());
    extract(&name[..end], out, size);
}

#[no_mangle]
pub unsafe extern "C" fn FileGetExtension(input: *const c_char) -> *const c_char {
    let bytes = CStr::from_ptr(input).to_bytes();
    // The last non-final dot wins. Return a pointer into the caller's
    // string on success, otherwise a permanent empty string, never NULL.
    for i in (1..bytes.len()).rev() {
        if is_separator(bytes[i]) {
            break;
        }
        if bytes[i - 1] == b'.' {
            return input.add(i);
        }
    }
    c"".as_ptr()
}

#[no_mangle]
pub unsafe extern "C" fn ExtractFileExtension(input: *const c_char, out: *mut c_char, size: usize) {
    let extension = FileGetExtension(input);
    if *extension == 0 {
        *out = 0;
    } else {
        q_strlcpy(out, extension, size);
    }
}

const QDIR_SIZE: usize = 1024;
const BUILDDIR: &CStr = c"h2mp";
type Directory = [c_char; QDIR_SIZE];

#[no_mangle]
pub static mut qdir: Directory = [0; QDIR_SIZE];
#[no_mangle]
pub static mut gamedir: Directory = [0; QDIR_SIZE];
#[no_mangle]
pub static mut archive: c_int = 0;
#[no_mangle]
pub static mut archivedir: Directory = [0; QDIR_SIZE];

unsafe fn set_directory(dest: *mut c_char, path: *const c_char, len: usize, line: c_int) {
    if len >= QDIR_SIZE {
        COM_Error(c"SetQdirFromPath: %d: string buffer overflow!".as_ptr(), line);
    }
    // strncpy copied exactly the prefix, leaving the rest of the initially
    // zero-filled array untouched, including on a second call.
    ptr::copy_nonoverlapping(path, dest, len);
}

#[no_mangle]
pub unsafe extern "C" fn SetQdirFromPath(mut path: *const c_char) {
    let mut temp = MaybeUninit::<Directory>::uninit();
    if !is_absolute(path) {
        let tmp = temp.as_mut_ptr().cast();
        Q_getwd(tmp, QDIR_SIZE, 1);
        qerr_strlcat(c"SetQdirFromPath".as_ptr(), 60, tmp, path, QDIR_SIZE);
        path = tmp;
    }

    let bytes = CStr::from_ptr(path).to_bytes();
    let mark = bytes.iter().rposition(|&ch| is_separator(ch)).map_or(0, |i| i + 1);
    // Search backwards before the filename. The original accepts a match
    // inside a component and includes the byte following h2mp in qdir.
    let base = BUILDDIR.to_bytes();
    let Some(start) = bytes[..mark].windows(base.len()).rposition(|w| w.eq_ignore_ascii_case(base)) else {
        COM_Error(c"SetQdirFromPath: no '%s' in %s".as_ptr(), BUILDDIR.as_ptr(), path);
    };
    let end = start + base.len() + 1;
    let root = (&raw mut qdir).cast();
    set_directory(root, path, end, 78);
    printf(c"qdir: %s\n".as_ptr(), root);

    let Some(offset) = bytes[end..mark].iter().position(|&ch| is_separator(ch)) else {
        COM_Error(c"No gamedir in %s".as_ptr(), path);
    };
    let game = (&raw mut gamedir).cast();
    set_directory(game, path, end + offset + 1, 86);
    printf(c"gamedir: %s\n".as_ptr(), game);
}

#[no_mangle]
pub unsafe extern "C" fn ExpandArg(path: *const c_char) -> *mut c_char {
    static mut FULL: Directory = [0; QDIR_SIZE];
    let full = (&raw mut FULL).cast();
    if is_absolute(path) {
        qerr_strlcpy(c"ExpandArg".as_ptr(), 111, full, path, QDIR_SIZE);
    } else {
        Q_getwd(full, QDIR_SIZE, 1);
        qerr_strlcat(c"ExpandArg".as_ptr(), 107, full, path, QDIR_SIZE);
    }
    full
}

#[no_mangle]
pub unsafe extern "C" fn ExpandPath(path: *const c_char) -> *mut c_char {
    static mut FULL: Directory = [0; QDIR_SIZE];
    let full = (&raw mut FULL).cast();
    if qdir[0] == 0 {
        COM_Error(c"ExpandPath called without qdir set".as_ptr());
    }
    let caller = c"ExpandPath".as_ptr();
    if is_absolute(path) {
        qerr_snprintf(caller, 126, full, QDIR_SIZE, c"%s".as_ptr(), path);
    } else {
        let root = (&raw const qdir).cast::<c_char>();
        qerr_snprintf(caller, 130, full, QDIR_SIZE, c"%s%s".as_ptr(), root, path);
    }
    full
}

#[no_mangle]
pub unsafe extern "C" fn ExpandPathAndArchive(path: *const c_char) -> *mut c_char {
    let expanded = ExpandPath(path);
    if archive != 0 {
        let mut temp = MaybeUninit::<Directory>::uninit();
        let name = temp.as_mut_ptr().cast();
        qerr_snprintf(
            c"ExpandPathAndArchive".as_ptr(), 145, name, QDIR_SIZE,
            c"%s/%s".as_ptr(), (&raw const archivedir).cast::<c_char>(), path,
        );
        Q_CopyFile(expanded, name);
    }
    expanded
}
