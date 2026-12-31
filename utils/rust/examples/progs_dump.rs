// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
//! List builtins in function-table order, as in utils/progs_dump.c.
#![forbid(unsafe_code)]

use std::io::{self, Write};
use std::{env, fs, process::ExitCode};

fn dump() -> io::Result<()> {
    let mut args = env::args_os();
    let exe = args.next().unwrap_or_default();
    let path = args.next().ok_or_else(|| {
        io::Error::other(format!("Usage: {} <progs.dat>", exe.to_string_lossy()))
    })?;
    let data = fs::read(&path)?;
    // Only these two tables matter. Do not decode statements or rely on
    // their version-specific layout when inspecting an unfamiliar image.
    let header = data
        .get(..60)
        .ok_or_else(|| io::Error::other("Incomplete progs header"))?;
    let word = |i: usize| u32::from_le_bytes(header[i * 4..][..4].try_into().unwrap());
    let section = |i, stride| {
        (word(i + 1) as usize)
            .checked_mul(stride)
            .and_then(|len| data.get(word(i) as usize..)?.get(..len))
            .ok_or_else(|| {
                io::Error::other(format!("Progs section at header word {i} outside file"))
            })
    };
    let strings = section(10, 1)?;
    let functions = section(8, 36)?;
    let mut out = io::stdout().lock();
    write!(out, "progs.dat analysis for: ")?;
    out.write_all(path.as_encoded_bytes())?;
    writeln!(
        out,
        "\nVersion: {}\nCRC: {}\nFunctions: {}",
        word(0), word(1), word(9)
    )?;
    writeln!(out, "Strings: {} (at offset {})\n", strings.len(), word(10))?;
    writeln!(out, "=== BUILTINS USED ===")?;
    let mut highest = 0;
    for record in functions.chunks_exact(36) {
        let first = i32::from_le_bytes(record[..4].try_into().unwrap());
        if first >= 0 {
            continue;
        }
        let number = first.unsigned_abs();
        let offset = u32::from_le_bytes(record[16..20].try_into().unwrap()) as usize;
        let name = strings
            .get(offset..)
            .and_then(|s| std::ffi::CStr::from_bytes_until_nul(s).ok())
            .ok_or_else(|| io::Error::other(format!("Invalid builtin name at offset {offset}")))?;
        write!(out, "  [{number:3}] ")?;
        out.write_all(name.to_bytes())?;
        writeln!(out)?;
        highest = highest.max(number);
    }
    writeln!(out, "\nHighest builtin number used: {highest}")
}

fn main() -> ExitCode {
    match dump() {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("{error}");
            ExitCode::FAILURE
        }
    }
}
