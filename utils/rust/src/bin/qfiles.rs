// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/qfiles/qfiles.c and utils/common/qdir.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use hexen_tools::{atoi, crc16, open_error};
use std::env;
use std::ffi::OsStr;
use std::fs::{self, File};
use std::io::{self, BufWriter, IsTerminal, Read, Seek, Write};
use std::path::{Path, PathBuf};
use std::process::{self, Command};

fn usage() -> ! {
    println!("qfiles -pak <0 / 1 / 2 / 3> : build a .pak file");
    println!("qfiles -bspmodels : regenerates all brush models");
    process::exit(1);
}

fn write_error(_: io::Error) -> String {
    "File write failure".into()
}

#[cfg(unix)]
fn native(bytes: &[u8]) -> Result<&OsStr, String> {
    use std::os::unix::ffi::OsStrExt;
    Ok(OsStr::from_bytes(bytes))
}

#[cfg(not(unix))]
fn native(bytes: &[u8]) -> Result<&OsStr, String> {
    std::str::from_utf8(bytes)
        .map(OsStr::new)
        .map_err(|e| e.to_string())
}

fn game_dir(out: &mut impl Write) -> Result<PathBuf, String> {
    let mut cwd = env::current_dir().map_err(|_| "Couldn't determine current directory")?;
    if cwd.as_os_str().len() >= 1024 {
        return Err("Couldn't determine current directory".into());
    }
    cwd.push("");
    let path = cwd.as_os_str().as_encoded_bytes();
    if path.len() >= 1024 {
        let line = if cfg!(windows) { 124 } else { 395 };
        return Err(format!("Q_getwd: {line}: string buffer overflow!"));
    }
    // SetQdirFromPath searches backwards for the last case-insensitive match.
    let base = path
        .windows(4)
        .rposition(|word| word.eq_ignore_ascii_case(b"h2mp"))
        .unwrap_or_else(|| hexen_tools::fatal_bytes(&[b"SetQdirFromPath: no 'h2mp' in ", path]))
        + 5;
    out.write_all(b"qdir: ").map_err(write_error)?;
    out.write_all(&path[..base]).map_err(write_error)?;
    writeln!(out).map_err(write_error)?;
    let Some(end) = path[base..]
        .iter()
        .position(|&c| std::path::is_separator(char::from(c)))
    else {
        out.flush().map_err(write_error)?;
        hexen_tools::fatal_bytes(&[b"No gamedir in ", path]);
    };
    let dir = &path[..base + end + 1];
    out.write_all(b"gamedir: ").map_err(write_error)?;
    out.write_all(dir).map_err(write_error)?;
    writeln!(out).map_err(write_error)?;
    Ok(PathBuf::from(native(dir)?))
}

// files.dat uses scanf's %i, unlike the decimal argument of -pak.
fn number(input: &mut &[u8]) -> Option<i32> {
    *input = input.trim_ascii_start();
    let negative = input.starts_with(b"-");
    if negative || input.starts_with(b"+") {
        *input = &input[1..];
    }
    let base = match *input {
        [b'0', b'x' | b'X', rest @ ..] => {
            *input = rest;
            16
        }
        [b'0', ..] => 8,
        _ => 10,
    };
    let mut value = 0u32;
    let start = input.len();
    while let Some((&c, rest)) = input.split_first() {
        let Some(digit) = char::from(c).to_digit(base) else {
            break;
        };
        value = value.wrapping_mul(base).wrapping_add(digit);
        *input = rest;
    }
    if input.len() == start {
        return None;
    }
    Some(if negative { value.wrapping_neg() } else { value } as i32)
}

struct Entry<'a> {
    block: i32,
    name: &'a [u8],
}

fn group<'a>(
    input: &mut &'a [u8],
    label: &str,
    out: &mut impl Write,
) -> Result<Vec<Entry<'a>>, String> {
    let count = number(input).unwrap_or_default();
    if count > 1024 {
        return Err("Too many files in pak file".into());
    }
    writeln!(out, "{count:3} {label}").map_err(write_error)?;
    Ok((0..count)
        .map(|_| {
            let Some(block) = number(input) else {
                return Entry { block: 0, name: &[] };
            };
            let word = input.trim_ascii_start();
            let end = word.iter().position(u8::is_ascii_whitespace).unwrap_or(word.len());
            *input = &word[end..];
            Entry { block, name: &word[..end] }
        })
        .collect())
}

fn pack(
    dir: &Path,
    index: i32,
    groups: [(&[u8], &[Entry]); 3],
    out: &mut impl Write,
) -> Result<(), String> {
    let target = dir.join(format!("pak{index}.pak"));
    let mut pak = BufWriter::new(File::create(&target).map_err(|e| {
        let _ = out.flush();
        open_error(&target, &e)
    })?);
    let mut header = *b"PACK\0\0\0\0\0\0\0\0";
    pak.write_all(&header).map_err(write_error)?;
    let mut offset = header.len() as u32;
    let mut directory = Vec::new();
    let mut source = dir.as_os_str().as_encoded_bytes().to_vec();
    let prefix_len = source.len();
    let mut buf = [0; 4096];
    let block = index.wrapping_add(1);
    for (prefix, entries) in groups {
        for entry in entries {
            // pak1 includes all later blocks as well as its own.
            if entry.block != block && !(block == 2 && entry.block > block) {
                continue;
            }
            source.truncate(prefix_len);
            source.extend_from_slice(prefix);
            source.extend_from_slice(entry.name);
            let path = Path::new(native(&source)?);
            let mut input = File::open(path).map_err(|e| {
                let _ = out.flush();
                open_error(path, &e)
            })?;
            let size = input.metadata().map_err(|_| "File read failure")?.len();
            let size = u32::try_from(size).map_err(|_| "File read failure")?;

            // dpackfile_t stores a zero-terminated, zero-padded 56-byte name.
            let name = &source[prefix_len..source.len().min(prefix_len + 55)];
            write!(out, "{:width$}", "", width = 64 - name.len()).map_err(write_error)?;
            out.write_all(name).map_err(write_error)?;
            writeln!(out, " : {size:7}").map_err(write_error)?;
            directory.extend_from_slice(name);
            directory.resize(directory.len() + 56 - name.len(), 0);
            directory.extend_from_slice(&offset.to_le_bytes());
            directory.extend_from_slice(&size.to_le_bytes());
            offset = offset.checked_add(size).ok_or("File write failure")?;

            let mut left = size as usize;
            while left != 0 {
                let count = left.min(buf.len());
                input
                    .read_exact(&mut buf[..count])
                    .map_err(|_| "File read failure")?;
                pak.write_all(&buf[..count]).map_err(write_error)?;
                left -= count;
            }
        }
    }
    pak.write_all(&directory).map_err(write_error)?;
    header[4..8].copy_from_slice(&offset.to_le_bytes());
    header[8..].copy_from_slice(&(directory.len() as u32).to_le_bytes());
    pak.rewind().map_err(write_error)?;
    pak.write_all(&header).map_err(write_error)?;
    pak.flush().map_err(write_error)?;
    writeln!(
        out,
        "{} files packed in {} bytes ({} crc)",
        directory.len() / 64,
        offset - header.len() as u32,
        crc16(&directory)
    )
    .map_err(write_error)
}

fn bsp_models(dir: &Path, models: &[Entry]) -> Result<(), String> {
    for entry in models {
        let Some(stem) = entry.name.strip_suffix(b".bsp") else {
            continue;
        };
        let mut path = dir.to_path_buf();
        path.as_mut_os_string().push(native(stem)?);
        // Keep system()'s shell diagnostics and continue even if a tool fails.
        // Pass the path as data, never as part of the shell program.
        #[cfg(unix)]
        for command in ["qbsp \"$1\"", "light -extra \"$1\""] {
            let _ = Command::new("/bin/sh")
                .args(["-c", command, "sh"])
                .arg(&path)
                .status();
        }
        #[cfg(not(unix))]
        {
            let _ = Command::new("qbsp").arg(&path).status();
            let _ = Command::new("light").arg("-extra").arg(&path).status();
        }
    }
    Ok(())
}

fn qfiles() -> Result<(), String> {
    let mut args = env::args_os().skip(1);
    let Some(command) = args.next() else { usage() };
    let index = match command.as_encoded_bytes() {
        b"-pak" if args.len() == 1 => Some(atoi(args.next().unwrap().as_encoded_bytes())),
        b"-pak" => usage(),
        b"-bspmodels" => None,
        _ => hexen_tools::fatal_bytes(&[b"unknown command: ", command.as_encoded_bytes()]),
    };
    // As with stdio, redirected output stays buffered while the child tools run.
    let stdout = io::stdout().lock();
    let mut out = BufWriter::with_capacity(if stdout.is_terminal() { 0 } else { 4096 }, stdout);
    let dir = game_dir(&mut out)?;
    let data = fs::read("files.dat").map_err(|e| open_error("files.dat", &e))?;
    let mut input = data.as_slice();
    let sounds = group(&mut input, "sounds", &mut out)?;
    let models = group(&mut input, "models", &mut out)?;
    let files = group(&mut input, "files", &mut out)?;
    if let Some(index) = index {
        let groups: [(&[u8], &[Entry]); 3] = [(b"sound/", &sounds), (b"", &models), (b"", &files)];
        pack(&dir, index, groups, &mut out)?;
    } else {
        bsp_models(&dir, &models)?;
    }
    out.flush().map_err(write_error)
}

fn main() {
    hexen_tools::run(qfiles);
}
