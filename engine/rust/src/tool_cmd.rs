// SPDX-License-Identifier: GPL-2.0-or-later
// Utility command lines and token parsing, from utils/common/cmdlib.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// cmdlib.h exposes process-wide argv and a single token buffer. Callers
// serialize parsing and supply C strings, not necessarily UTF-8. The two
// variadic entry points (COM_Error and qerr_snprintf) stay in cmdlib.c.

use crate::{strlcat::q_strlcat, strlcpy::q_strlcpy};
use core::ffi::{c_char, c_int, c_ulong, c_void, CStr};
use core::ptr;

extern "C" {
    pub(crate) fn COM_Error(format: *const c_char, ...) -> !;
    fn atoi(text: *const c_char) -> c_int;
    fn calloc(count: usize, size: usize) -> *mut c_void;
    fn malloc(size: usize) -> *mut c_void;
}

#[no_mangle]
pub static mut myargc: c_int = 0;
#[no_mangle]
pub static mut myargv: *mut *mut c_char = ptr::null_mut();

const TOKEN_SIZE: usize = 1024;
#[no_mangle]
pub static mut com_token: [c_char; TOKEN_SIZE] = [0; TOKEN_SIZE];

#[no_mangle]
pub unsafe extern "C" fn q_strncasecmp(a: *const c_char, b: *const c_char, n: usize) -> c_int {
    if a == b {
        return 0;
    }
    for i in 0..n {
        // Subtract the folded chars with the target's plain-char signedness.
        let x = (*a.add(i) as u8).to_ascii_lowercase() as c_char;
        let y = (*b.add(i) as u8).to_ascii_lowercase() as c_char;
        if x == 0 || x != y {
            return x as c_int - y as c_int;
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int {
    q_strncasecmp(a, b, usize::MAX)
}

unsafe fn change_case(text: *mut c_char, fold: impl Fn(&u8) -> u8) -> *mut c_char {
    let mut p = text.cast::<u8>();
    while *p != 0 {
        *p = fold(&*p);
        p = p.add(1);
    }
    text
}

#[no_mangle]
pub unsafe extern "C" fn q_strlwr(text: *mut c_char) -> *mut c_char {
    change_case(text, u8::to_ascii_lowercase)
}

#[no_mangle]
pub unsafe extern "C" fn q_strupr(text: *mut c_char) -> *mut c_char {
    change_case(text, u8::to_ascii_uppercase)
}

unsafe fn checked_length(caller: *const c_char, line: c_int, size: usize, len: usize) -> usize {
    if len >= size {
        COM_Error(c"%s: %d: string buffer overflow!".as_ptr(), caller, line);
    }
    len
}

#[no_mangle]
pub unsafe extern "C" fn qerr_strlcat(
    caller: *const c_char,
    line: c_int,
    dst: *mut c_char,
    src: *const c_char,
    size: usize,
) -> usize {
    checked_length(caller, line, size, q_strlcat(dst, src, size))
}

#[no_mangle]
pub unsafe extern "C" fn qerr_strlcpy(
    caller: *const c_char,
    line: c_int,
    dst: *mut c_char,
    src: *const c_char,
    size: usize,
) -> usize {
    checked_length(caller, line, size, q_strlcpy(dst, src, size))
}

#[no_mangle]
pub unsafe extern "C" fn CheckParm(check: *const c_char) -> c_int {
    for i in 1..myargc {
        if q_strcasecmp(check, *myargv.add(i as usize)) == 0 {
            return i;
        }
    }
    0
}

fn punctuation(c: c_char) -> bool {
    matches!(c as u8, b'{' | b'}' | b'(' | b')' | b'\'' | b':')
}

/// Return the next cursor, or NULL only if there was no token. An empty
/// quoted token and a quote terminated by EOF both return a live cursor.
#[no_mangle]
pub unsafe extern "C" fn COM_Parse(mut data: *const c_char) -> *const c_char {
    let token = (&raw mut com_token).cast::<c_char>();
    *token = 0;
    if data.is_null() {
        return ptr::null();
    }

    // Comments are special only at a token boundary. Compare whitespace
    // as plain char, as in cmdlib (high bytes are negative on x86).
    loop {
        while *data <= 32 {
            if *data == 0 {
                return ptr::null();
            }
            data = data.add(1);
        }
        if *data != b'/' as c_char {
            break;
        }
        match *data.add(1) as u8 {
            b'/' => {
                data = data.add(2);
                while *data != 0 && *data != b'\n' as c_char {
                    data = data.add(1);
                }
            }
            b'*' => {
                data = data.add(2);
                while *data != 0 {
                    if *data == b'*' as c_char && *data.add(1) == b'/' as c_char {
                        data = data.add(2);
                        break;
                    }
                    data = data.add(1);
                }
            }
            _ => break,
        }
    }

    if punctuation(*data) {
        *token = *data;
        *token.add(1) = 0;
        return data.add(1);
    }
    let quoted = *data == b'"' as c_char;
    if quoted {
        data = data.add(1);
    }
    let mut len = 0;
    loop {
        let c = *data;
        if quoted {
            if c == 0 || c == b'"' as c_char {
                data = data.add(usize::from(c != 0));
                break;
            }
        } else if c <= 32 || punctuation(c) {
            break;
        }
        if len == TOKEN_SIZE - 1 {
            COM_Error(c"COM_Parse: token too large".as_ptr());
        }
        *token.add(len) = c;
        len += 1;
        data = data.add(1);
    }
    *token.add(len) = 0;
    data
}

#[no_mangle]
pub unsafe extern "C" fn ParseHex(hex: *const c_char) -> c_int {
    let mut p = hex.cast::<u8>();
    let mut num = 0;
    while *p != 0 {
        let digit = match *p {
            b'0'..=b'9' => *p - b'0',
            b'a'..=b'f' => *p - b'a' + 10,
            b'A'..=b'F' => *p - b'A' + 10,
            _ => COM_Error(c"Bad hex number: %s".as_ptr(), hex),
        };
        num = (num << 4) | c_int::from(digit);
        p = p.add(1);
    }
    num
}

#[no_mangle]
pub unsafe extern "C" fn ParseNum(text: *const c_char) -> c_int {
    match *text as u8 {
        b'$' => ParseHex(text.add(1)),
        b'0' if *text.add(1) == b'x' as c_char => ParseHex(text.add(2)),
        _ => atoi(text),
    }
}

// Utility callers release both sorts of allocation with the C runtime's free.
#[no_mangle]
pub unsafe extern "C" fn SafeMalloc(size: usize) -> *mut c_void {
    let p = calloc(1, size);
    if p.is_null() {
        COM_Error(c"SafeMalloc failed for %lu bytes.".as_ptr(), size as c_ulong);
    }
    p
}

#[no_mangle]
pub unsafe extern "C" fn SafeStrdup(text: *const c_char) -> *mut c_char {
    let size = CStr::from_ptr(text).to_bytes_with_nul().len();
    let p = malloc(size).cast::<c_char>();
    if p.is_null() {
        COM_Error(c"SafeStrdup failed for %lu bytes.".as_ptr(), size as c_ulong);
    }
    ptr::copy_nonoverlapping(text, p, size);
    p
}

#[cfg(unix)]
#[no_mangle]
pub unsafe extern "C" fn COM_GetTime() -> f64 {
    use core::ffi::c_long;
    #[repr(C)]
    struct Timeval {
        seconds: c_long,
        #[cfg(target_vendor = "apple")]
        micros: i32,
        #[cfg(not(target_vendor = "apple"))]
        micros: c_long,
    }
    extern "C" {
        fn gettimeofday(tv: *mut Timeval, tz: *mut c_void) -> c_int;
    }
    let mut tv = Timeval { seconds: 0, micros: 0 };
    gettimeofday(&mut tv, ptr::null_mut());
    tv.seconds as f64 + tv.micros as f64 / 1_000_000.0
}

#[cfg(windows)]
#[no_mangle]
pub unsafe extern "C" fn COM_GetTime() -> f64 {
    // Keep local time measured from the Windows FILETIME epoch, not UTC.
    extern "system" {
        fn GetLocalTime(time: *mut [u16; 8]);
        fn SystemTimeToFileTime(time: *const [u16; 8], file: *mut [u32; 2]) -> c_int;
    }
    let mut local = [0; 8];
    let mut file = [0; 2];
    GetLocalTime(&mut local);
    SystemTimeToFileTime(&local, &mut file);
    let ticks = (u64::from(file[1]) << 32) | u64::from(file[0]);
    ticks as f64 / 10_000_000.0
}
