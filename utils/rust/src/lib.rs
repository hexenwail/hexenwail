// SPDX-License-Identifier: GPL-3.0-or-later
// Command and path semantics from utils/common/{cmdlib,pathutil}.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

pub mod bsp;
pub mod pak;
pub mod hw;
pub mod progs;

/// Files written in CRT text mode used CRLF on Windows. Perform this
/// conversion only after computing the portable CRC over logical lines.
pub fn text_bytes(bytes: &[u8]) -> std::borrow::Cow<'_, [u8]> {
    if cfg!(windows) {
        let mut out =
            Vec::with_capacity(bytes.len() + bytes.iter().filter(|&&b| b == b'\n').count());
        for &b in bytes {
            if b == b'\n' {
                out.push(b'\r');
            }
            out.push(b);
        }
        out.into()
    } else {
        bytes.into()
    }
}

/// Utilities historically report fatal errors on stdout with exit status 1.
pub fn run(main: impl FnOnce() -> Result<(), String>) {
    if let Err(message) = main() {
        fatal_bytes(&[message.as_bytes()]);
    }
}

pub fn fatal_bytes(parts: &[&[u8]]) -> ! {
    use std::io::Write;
    let mut out = std::io::stdout().lock();
    let _ = out.write_all(b"*** ERROR: ***\n");
    for part in parts {
        let _ = out.write_all(part);
    }
    let _ = out.write_all(b"\n\n");
    std::process::exit(1);
}

use std::path::{Path, PathBuf};

pub fn os_error(error: &std::io::Error) -> String {
    let mut s = error.to_string();
    if let Some(i) = s.rfind(" (os error ") {
        s.truncate(i);
    }
    s
}
pub fn open_error(path: impl AsRef<Path>, error: &std::io::Error) -> String {
    let path = path.as_ref().as_os_str();
    let message = os_error(error);
    match path.to_str() {
        Some(name) => format!("Error opening {name}: {message}"),
        None => fatal_bytes(&[
            b"Error opening ",
            path.as_encoded_bytes(),
            b": ",
            message.as_bytes(),
        ]),
    }
}
pub fn default_extension(path: &mut PathBuf, extension: &str) {
    let bytes = path.as_os_str().as_encoded_bytes();
    if !bytes.is_empty()
        && !bytes[1..]
            .rsplit(|&b| std::path::is_separator(b as char))
            .next()
            .unwrap()
            .contains(&b'.')
    {
        path.as_mut_os_string().push(extension);
    }
}

// cmdlib.c compares unquoted characters as plain char. Comments start
// only at token boundaries, and quoted empty strings are real tokens.
pub fn parse<'a>(input: &mut &'a [u8]) -> Result<Option<&'a [u8]>, String> {
    let space = |b: u8| (b as std::ffi::c_char) <= 32;
    let punctuation = |b: u8| b"{}()':".contains(&b);
    loop {
        while let Some((&b, rest)) = input.split_first() {
            if b == 0 {
                return Ok(None);
            }
            if !space(b) {
                break;
            }
            *input = rest;
        }
        if input.starts_with(b"//") {
            *input = &input[input
                .iter()
                .position(|&b| b == 0 || b == b'\n')
                .unwrap_or(input.len())..];
        } else if input.starts_with(b"/*") {
            *input = &input[2..];
            while !input.is_empty() && input[0] != 0 && !input.starts_with(b"*/") {
                *input = &input[1..];
            }
            if input.starts_with(b"*/") {
                *input = &input[2..];
            }
        } else {
            break;
        }
    }
    let Some(&first) = input.first() else {
        return Ok(None);
    };
    let quoted = first == b'"';
    if quoted {
        *input = &input[1..];
    }
    let n = if punctuation(first) {
        1
    } else {
        input
            .iter()
            .position(|&b| {
                if quoted {
                    b == 0 || b == b'"'
                } else {
                    space(b) || punctuation(b)
                }
            })
            .unwrap_or(input.len())
    };
    if n >= 1024 {
        return Err("COM_Parse: token too large".into());
    }
    let (token, rest) = input.split_at(n);
    *input = if quoted && rest.first() == Some(&b'"') {
        &rest[1..]
    } else {
        rest
    };
    Ok(Some(token))
}

fn numeric(input: &[u8], float: bool) -> &str {
    let bytes = input.trim_ascii_start();
    let mut i = usize::from(matches!(bytes.first(), Some(b'+' | b'-')));
    let digits = |i: &mut usize| {
        while bytes.get(*i).is_some_and(u8::is_ascii_digit) {
            *i += 1;
        }
    };
    digits(&mut i);
    if float {
        if bytes.get(i) == Some(&b'.') {
            i += 1;
            digits(&mut i);
        }
        if matches!(bytes.get(i), Some(b'e' | b'E')) {
            let exponent = i;
            i += 1;
            i += usize::from(matches!(bytes.get(i), Some(b'+' | b'-')));
            let start = i;
            digits(&mut i);
            if i == start {
                i = exponent;
            }
        }
    }
    std::str::from_utf8(&bytes[..i]).unwrap()
}
pub fn atoi(input: impl AsRef<[u8]>) -> i32 {
    numeric(input.as_ref(), false)
        .parse::<i64>()
        .unwrap_or_default() as i32
}
/// Consume one decimal conversion, preserving the remainder for vector scans.
pub fn parse_float(input: &mut &[u8]) -> Option<f64> {
    let bytes = input.trim_ascii_start();
    let prefix = numeric(bytes, true);
    let value = prefix.parse().ok()?;
    *input = &bytes[prefix.len()..];
    Some(value)
}

pub fn atof(input: impl AsRef<[u8]>) -> f64 {
    numeric(input.as_ref(), true).parse().unwrap_or_default()
}

/// CRC-16/IBM-3740 as used by PACK directories and model skins.
pub fn crc16(data: &[u8]) -> u16 {
    let mut crc = 0xffff;
    for &b in data {
        crc ^= u16::from(b) << 8;
        for _ in 0..8 {
            crc = if crc & 0x8000 != 0 {
                crc << 1 ^ 0x1021
            } else {
                crc << 1
            };
        }
    }
    crc
}
