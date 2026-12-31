// SPDX-License-Identifier: GPL-2.0-or-later
// Console logging for Hexen II clients and dedicated servers.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2008-2010  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::quakestore::PATH_MAX;
use crate::sys_files::Sys_open;
use crate::host_args::QuakeParmsC;
use core::ffi::{c_char, c_int, c_uint, CStr};

const LOG_NORMAL: c_uint = 1;
pub(crate) const LOG_DEVEL: c_uint = 2;
const MAX_PRINTMSG: usize = 4096;

// O_WRONLY | O_CREAT | O_TRUNC. Do not force binary mode: the Windows CRT
// translates newlines according to the process's default text mode.
const OPEN_FLAGS: c_int = if cfg!(any(windows, target_os = "solaris", target_os = "illumos",
                                    target_arch = "mips", target_arch = "mips64")) {
    0x301
} else if cfg!(any(target_vendor = "apple", target_os = "freebsd", target_os = "dragonfly",
                   target_os = "openbsd", target_os = "netbsd", target_os = "haiku",
                   target_arch = "sparc", target_arch = "sparc64")) {
    0x601
} else {
    0x241 // Linux and Emscripten
};

extern "C" {
    fn COM_CheckParm(arg: *const c_char) -> c_int;
    fn Sys_DateTimeString(buf: *mut c_char) -> *mut c_char;
    fn Sys_PrintTerm(text: *const c_char);
    static HW_SysPlatform: *const c_char;
    #[cfg(not(windows))]
    fn write(fd: c_int, data: *const u8, count: usize) -> isize;
    #[cfg(windows)]
    fn _write(fd: c_int, data: *const u8, count: c_uint) -> c_int;
    #[cfg_attr(windows, link_name = "_close")]
    fn close(fd: c_int) -> c_int;
}

#[no_mangle]
pub static mut con_debuglog: c_uint = 0;
static mut LOG_FD: c_int = -1;

// One unbuffered write per message, including the fatal-error path.
fn emit(fd: c_int, text: &[u8]) {
    // SAFETY: synchronous CRT writes read at most the supplied slice.
    #[cfg(not(windows))]
    unsafe { write(fd, text.as_ptr(), text.len()); }
    #[cfg(windows)]
    unsafe { _write(fd, text.as_ptr(), text.len() as c_uint); }
}

/// # Safety
/// Serialize log access. Non-null text must remain a readable C string.
#[no_mangle]
pub unsafe extern "C" fn LOG_Print(text: *const c_char) {
    // SAFETY: snapshot the serialized descriptor before accessing caller text.
    let fd = unsafe { LOG_FD };
    if fd != -1 && !text.is_null() {
        // SAFETY: caller provides a terminated string for the write.
        let bytes = unsafe { CStr::from_ptr(text) }.to_bytes();
        if !bytes.is_empty() { emit(fd, bytes); }
    }
}

// Paths, command lines and console text need not be valid UTF-8. Keep bytes
// up to the old strlcat/snprintf limit, including a partial final argument.
mod format {
    #![forbid(unsafe_code)]

    pub(super) fn join<'a>(out: &'a mut [u8], parts: &[&[u8]]) -> &'a [u8] {
        let mut used = 0;
        for part in parts {
            let n = part.len().min(out.len() - used);
            out[used..used + n].copy_from_slice(&part[..n]);
            used += n;
        }
        &out[..used]
    }

    pub(super) fn path(out: &mut [u8], dir: &[u8]) {
        let sep: &[u8] = match dir.last() {
            None | Some(b'/') => b"",
            Some(b'\\') if cfg!(windows) => b"",
            _ if cfg!(windows) => b"\\",
            _ => b"/",
        };
        join(out, &[dir, sep, b"qconsole.log"]);
    }

    pub(super) fn command_line<'a, 'b>(buf: &'a mut [u8], args: impl Iterator<Item = &'b [u8]>) -> &'a [u8] {
        const PREFIX: &[u8] = b"Command line: ";
        let mut used = join(buf, &[PREFIX]).len();
        // Leave room for the newline even when the argument list is truncated.
        let limit = buf.len() - 1;
        for arg in args {
            if !matches!(arg.first(), None | Some(b' ')) {
                used += join(&mut buf[used..limit], &[arg, b" "]).len();
                if used == limit {
                    break;
                }
            }
        }
        if used == PREFIX.len() {
            used += join(&mut buf[used..], &[b"(none)"]).len();
        }
        buf[used] = b'\n';
        &buf[..=used]
    }
}

/// # Safety
/// Run on the startup thread with published parms, a valid userdir and
/// argc readable argument strings. No other log users may race initialization.
#[no_mangle]
pub unsafe extern "C" fn LOG_Init(parms: *mut QuakeParmsC) {
    use format::join;
    // SAFETY: publish normal logging before querying the active command line.
    unsafe { con_debuglog |= LOG_NORMAL; }
    if unsafe { COM_CheckParm(c"-devlog".as_ptr()) } != 0 {
        // SAFETY: startup has exclusive access to this flag.
        unsafe { con_debuglog |= LOG_DEVEL; }
    }

    // SAFETY: userdir is terminated; finish borrowing it before calling out.
    let dir = unsafe { CStr::from_ptr((*parms).userdir) }.to_bytes();
    let mut path = [0; PATH_MAX];
    format::path(&mut path[..PATH_MAX - 1], dir);
    let mut session = [0; 24];
    // SAFETY: session has room for the 20-byte timestamp, and path retains
    // a trailing NUL even when the directory fills the output.
    unsafe { Sys_DateTimeString(session.as_mut_ptr()); }
    let fd = unsafe { Sys_open(path.as_ptr().cast(), OPEN_FLAGS, 0o666) };
    // SAFETY: publish status before any diagnostic may reenter logging.
    unsafe { LOG_FD = fd; }
    if fd == -1 {
        // SAFETY: startup owns the flags; the message has static storage.
        unsafe {
            con_debuglog = 0;
            Sys_PrintTerm(c"Error: Unable to create log file\n".as_ptr());
        }
        return;
    }

    // SAFETY: timestamp is terminated and log flags are serialized.
    let session = unsafe { CStr::from_ptr(session.as_ptr()) }.to_bytes();
    let level: &[u8] = if unsafe { con_debuglog } & LOG_DEVEL != 0 { b"full" } else { b"normal" };
    let buf = &mut [0; MAX_PRINTMSG - 1];
    emit(fd, join(buf, &[b"LOG started on: ", session, b" - LOG LEVEL: ", level, b"\n"]));
    // SAFETY: only the published argc entries are read, and no argument
    // borrow escapes command_line or spans a write.
    let (argc, argv) = unsafe { ((*parms).argc, (*parms).argv) };
    let args = (0..argc).map(|i| unsafe { CStr::from_ptr(*argv.add(i as usize)) }.to_bytes());
    emit(fd, format::command_line(buf, args));

    // SAFETY: the linked target owns this static platform string.
    let platform = unsafe { CStr::from_ptr(HW_SysPlatform) }.to_bytes();
    emit(fd, join(buf, &[concat!("Hexenwail ", env!("HW_VERSION"), " (").as_bytes(), platform, b")\n"]));
    emit(fd, concat!("Based on Hexen II ", env!("ENGINE_VERSION"), " and Hammer of Thyrion 1.5.10\n").as_bytes());
    emit(fd, b"=======================================\n");
}

/// # Safety
/// Serialize with log writes and initialization; the engine owns the descriptor.
#[no_mangle]
pub unsafe extern "C" fn LOG_Close() {
    // SAFETY: LOG_Init published a CRT descriptor or -1 on failure.
    let fd = unsafe { LOG_FD };
    if fd != -1 {
        // SAFETY: no other thread closes or replaces this descriptor.
        unsafe {
            close(fd);
            LOG_FD = -1;
        }
    }
}
