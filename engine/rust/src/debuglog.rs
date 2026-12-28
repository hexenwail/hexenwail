// SPDX-License-Identifier: GPL-2.0-or-later
// Console logging for Hexen II clients and dedicated servers.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2008-2010  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::quakestore::PATH_MAX;
use crate::sys_files::Sys_open;
use crate::zone::QuakeParmsC;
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
    #[cfg(not(windows))]
    static HW_UnixPlatform: *const c_char;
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
unsafe fn emit(text: &[u8]) {
    #[cfg(not(windows))]
    write(LOG_FD, text.as_ptr(), text.len());
    #[cfg(windows)]
    _write(LOG_FD, text.as_ptr(), text.len() as c_uint);
}

#[no_mangle]
pub unsafe extern "C" fn LOG_Print(text: *const c_char) {
    if LOG_FD != -1 && !text.is_null() && *text != 0 {
        emit(CStr::from_ptr(text).to_bytes());
    }
}

// Paths, command lines and console text need not be valid UTF-8. Keep bytes
// up to the old strlcat/snprintf limit, including a partial final argument.
fn join<'a>(out: &'a mut [u8], parts: &[&[u8]]) -> &'a [u8] {
    let mut used = 0;
    for part in parts {
        let n = part.len().min(out.len() - used);
        out[used..used + n].copy_from_slice(&part[..n]);
        used += n;
    }
    &out[..used]
}

unsafe fn command_line(buf: &mut [u8], parms: *const QuakeParmsC) {
    const PREFIX: &[u8] = b"Command line: ";
    let mut used = join(buf, &[PREFIX]).len();
    // Leave room for the newline even when the argument list is truncated.
    let limit = buf.len() - 1;
    for i in 0..(*parms).argc {
        let arg = *(*parms).argv.add(i as usize);
        if *arg != 0 && *arg != b' ' as c_char {
            used += join(&mut buf[used..limit], &[CStr::from_ptr(arg).to_bytes(), b" "]).len();
            if used == limit {
                break;
            }
        }
    }
    if used == PREFIX.len() {
        used += join(&mut buf[used..], &[b"(none)"]).len();
    }
    buf[used] = b'\n';
    emit(&buf[..=used]);
}

#[no_mangle]
pub unsafe extern "C" fn LOG_Init(parms: *mut QuakeParmsC) {
    con_debuglog |= LOG_NORMAL;
    if COM_CheckParm(c"-devlog".as_ptr()) != 0 {
        con_debuglog |= LOG_DEVEL;
    }

    let dir = CStr::from_ptr((*parms).userdir).to_bytes();
    let sep: &[u8] = match dir.last() {
        None | Some(b'/') => b"",
        Some(b'\\') if cfg!(windows) => b"",
        _ if cfg!(windows) => b"\\",
        _ => b"/",
    };
    let mut path = [0; PATH_MAX];
    join(&mut path[..PATH_MAX - 1], &[dir, sep, b"qconsole.log"]);
    let mut session = [0; 24];
    Sys_DateTimeString(session.as_mut_ptr());
    LOG_FD = Sys_open(path.as_ptr().cast(), OPEN_FLAGS, 0o666);
    if LOG_FD == -1 {
        con_debuglog = 0;
        Sys_PrintTerm(c"Error: Unable to create log file\n".as_ptr());
        return;
    }

    let level: &[u8] = if con_debuglog & LOG_DEVEL != 0 { b"full" } else { b"normal" };
    let buf = &mut [0; MAX_PRINTMSG - 1];
    emit(join(buf, &[b"LOG started on: ", CStr::from_ptr(session.as_ptr()).to_bytes(),
                     b" - LOG LEVEL: ", level, b"\n"]));
    command_line(buf, parms);

    #[cfg(windows)]
    let platform: &[u8] = if cfg!(target_pointer_width = "64") { b"Win64" } else { b"Windows" };
    #[cfg(not(windows))]
    let platform = CStr::from_ptr(HW_UnixPlatform).to_bytes();
    emit(join(buf, &[concat!("Hexenwail ", env!("HW_VERSION"), " (").as_bytes(), platform, b")\n"]));
    emit(concat!("Based on Hexen II ", env!("ENGINE_VERSION"), " and Hammer of Thyrion 1.5.10\n").as_bytes());
    emit(b"=======================================\n");
}

#[no_mangle]
pub unsafe extern "C" fn LOG_Close() {
    if LOG_FD != -1 {
        close(LOG_FD);
        LOG_FD = -1;
    }
}
