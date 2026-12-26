// SPDX-License-Identifier: GPL-2.0-or-later
// Extract embedded BSP textures as Hexen II HWAL or Quake MIPTEX files.
// Copyright (C) 2007-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

use hexen_tools::bsp::Bsp;
use hexen_tools::{default_extension, open_error, os_error};
use std::env;
use std::fs::{self, File};
use std::io::{self, BufWriter, Write};
use std::path::{Path, PathBuf};

const MIP_HEADER: usize = 40;
const WAL_HEADER: usize = 64;
const WORK_PATH_SIZE: usize = 1024;

fn word(data: &[u8], start: usize) -> u32 {
    u32::from_le_bytes(data[start..start + 4].try_into().unwrap())
}

fn write_texture(data: &[u8], dir: &Path, mip_only: bool) -> Result<(), String> {
    if data.len() < MIP_HEADER {
        eprintln!("Skipping incomplete texture header");
        return Ok(());
    }
    let name = data[..16].split(|&c| c == 0).next().unwrap();
    let label = String::from_utf8_lossy(name);
    if word(data, 24) == 0 {
        println!("Skipping {label}: no embedded pixels");
        return Ok(());
    }
    let width = word(data, 16);
    let height = word(data, 20);
    if width == 0 || height == 0 || (width | height) & 15 != 0 || width > data.len() as u32 / height {
        eprintln!("Skipping {label}: invalid dimensions {width}x{height}");
        return Ok(());
    }

    // The HWAL name field is twice as wide. Keep the entire original name
    // field, including any bytes after the first NUL, in both formats.
    let mut header = [0; WAL_HEADER];
    let header = if mip_only {
        header[..16].copy_from_slice(&data[..16]);
        &mut header[..MIP_HEADER]
    } else {
        header[..8].copy_from_slice(b"HWAL\x01\0\0\0");
        header[8..24].copy_from_slice(&data[..16]);
        &mut header[..]
    };
    let mut offset = header.len() as u32;
    let tail = header.len() - 24;
    header[tail..tail + 8].copy_from_slice(&data[16..24]);
    let mut levels = [&[][..]; 4];
    for (i, level) in levels.iter_mut().enumerate() {
        let src = word(data, 24 + i * 4) as usize;
        let bytes = ((width >> i) * (height >> i)) as usize;
        if src < MIP_HEADER || src > data.len() - bytes {
            eprintln!("Skipping {label}: incomplete mip {i}");
            return Ok(());
        }
        *level = &data[src..src + bytes];
        // Strip any gaps between levels in the input.
        let dest = tail + 8 + i * 4;
        header[dest..dest + 4].copy_from_slice(&offset.to_le_bytes());
        offset += bytes as u32;
    }

    if name.is_empty()
        || name.iter().any(|c| matches!(c, b'/' | b'\\' | b':'))
        || dir.as_os_str().len() + 2 + name.len() + 4 >= WORK_PATH_SIZE
    {
        eprintln!("Skipping invalid texture name {label}");
        return Ok(());
    }
    let mut filename = [0; 20];
    filename[..name.len()].copy_from_slice(name);
    if filename[0] == b'*' {
        filename[0] = b'_';
    }
    let filename = &mut filename[..name.len() + 4];
    filename[name.len()..].copy_from_slice(if mip_only { b".mip" } else { b".wal" });
    #[cfg(unix)]
    let path = {
        use std::os::unix::ffi::OsStrExt;
        dir.join(std::ffi::OsStr::from_bytes(filename))
    };
    #[cfg(not(unix))]
    let path = dir.join(String::from_utf8_lossy(filename).as_ref());

    // The legacy status column counts bytes, not Unicode characters.
    let pad = 15usize.saturating_sub(name.len());
    println!("{:pad$}{label} ({width:4} x {height:<4}) -> {}", "", path.display());
    let file = File::create(&path).map_err(|e| open_error(&path, &e))?;
    let mut out = BufWriter::new(file);
    for part in std::iter::once(&header[..]).chain(levels) {
        out.write_all(part).map_err(|_| "File write failure")?;
    }
    out.flush().map_err(|_| format!("Error closing {}", path.display()))
}

fn extract(path: &Path, mip_only: bool) -> Result<(), String> {
    let data = Bsp::load(path)?.textures;
    println!("Extracting MIPTEX data from {}...", path.display());
    if data.is_empty() {
        return Ok(());
    }
    let dir = path.with_file_name("textures");
    if dir.as_os_str().len() + 2 > WORK_PATH_SIZE {
        return Err("MakeWorkPath: insufficient buffer size".into());
    }
    if let Err(e) = fs::create_dir(&dir) {
        if e.kind() != io::ErrorKind::AlreadyExists || !dir.is_dir() {
            return Err(format!("Unable to create directory {}: {}", dir.display(), os_error(&e)));
        }
    }

    // Bsp::load validates the directory extent, but not the individual
    // offsets. The next distinct offset in disk order bounds each texture.
    let directory = (word(&data, 0) as usize + 1) * 4;
    let mut offsets: Vec<_> = data[4..directory]
        .chunks_exact(4)
        .map(|b| i32::from_le_bytes(b.try_into().unwrap()))
        .collect();
    offsets.sort_unstable();
    let mut end = data.len();
    for offset in offsets.into_iter().rev() {
        let start = offset as usize;
        if offset == -1 || start == end {
            continue;
        }
        if start < directory || start > end {
            eprintln!("Skipping invalid texture offset {offset}");
            continue;
        }
        write_texture(&data[start..end], &dir, mip_only)?;
        end = start;
    }
    Ok(())
}

fn help() {
    println!("BSP2WAL v1.0\n\
        Extracts embedded textures from bsp files, converts them into\n\
        HWAL format. The -miponly command line switch makes it skip\n\
        the conversion and write them directly in miptex format.\n\
        Usage: bsp2wal [-miponly] bspfile [bspfiles]");
}

fn bsp2wal() -> Result<(), String> {
    let mut mip_only = false;
    let mut args = env::args_os().skip(1).peekable();
    while let Some(arg) = args.next_if(|arg| arg.as_encoded_bytes().starts_with(b"-")) {
        match arg.as_encoded_bytes() {
            b"-miponly" => mip_only = true,
            b"-h" | b"--help" => return Ok(help()),
            _ => {
                help();
                return Err(format!("Unknown option \"{}\"", arg.to_string_lossy()));
            }
        }
    }
    if args.peek().is_none() {
        help();
        return Err("No input file specified.".into());
    }
    for arg in args {
        println!("---------------------");
        let mut path = PathBuf::from(arg);
        default_extension(&mut path, ".bsp");
        extract(&path, mip_only)?;
        println!("---------------------");
    }
    Ok(())
}

fn main() {
    hexen_tools::run(bsp2wal);
}
