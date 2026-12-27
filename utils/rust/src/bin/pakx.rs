// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010 Ozkan Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// From utils/pak/pakx.c
use hexen_tools::{pak::Pak, run};
use std::{
    fs,
    io::{self, Read, Seek, SeekFrom},
    path::{Component, Path, PathBuf},
};

fn usage(status: i32) -> ! {
    println!("Usage:  pakx [-outdir <destdir>] <pakfile> [file [file ....]]\n        pakx  -h  to display this help message.\n<destdir> :  Optional. Output directory to extract the files into.\nWithout the [file] arguments, all pak file contents get extracted.\n");
    std::process::exit(status)
}

#[cfg(unix)]
fn entry_path(bytes: &[u8]) -> Result<&Path, String> {
    use std::os::unix::ffi::OsStrExt;
    Ok(Path::new(std::ffi::OsStr::from_bytes(bytes)))
}
#[cfg(not(unix))]
fn entry_path(bytes: &[u8]) -> Result<&Path, String> {
    std::str::from_utf8(bytes)
        .map(Path::new)
        .map_err(|e| e.to_string())
}

fn main() {
    run(extract)
}
fn extract() -> Result<(), String> {
    let args: Vec<_> = std::env::args_os().skip(1).collect();
    if args.iter().any(|a| a == "-h") {
        usage(0)
    }
    let (out, files) = match args.as_slice() {
        [arg, dir, rest @ ..] if arg == "-outdir" => (PathBuf::from(dir), rest),
        [arg] if arg == "-outdir" => usage(1),
        all => (PathBuf::new(), all),
    };
    let Some((file, filters)) = files.split_first() else {
        usage(1)
    };
    let path = Path::new(file);
    let pak = Pak::open(path)?;
    println!("Opened {} ({} files)", path.display(), pak.entries().len());
    let limit = if cfg!(windows) { 260 } else { 4096 };
    if out.as_os_str().len() >= limit - 1 {
        return Err(format!("Output directory too long: {}", out.display()));
    }
    let mut failed = false;
    let mut input = &pak.file;
    for i in 0..filters.len().max(1) {
        let filter = filters.get(i).map(|s| s.as_encoded_bytes());
        let directory = filter.is_some_and(|s| s.ends_with(b"/"));
        let mut found = false;
        for entry in pak.entries() {
            if let Some(key) = filter {
                if !(entry.name == key || directory && entry.name.starts_with(key)) {
                    continue;
                }
            }
            let rel = entry_path(entry.name)?;
            if rel
                .components()
                .any(|c| !matches!(c, Component::Normal(_) | Component::CurDir))
            {
                return Err(format!("Invalid output path: {}", rel.display()));
            }
            let dest = out.join(rel);
            if dest.as_os_str().len() >= limit {
                return Err(format!("Output path too long for {}", rel.display()));
            }
            input
                .seek(SeekFrom::Start(entry.offset))
                .map_err(|_| format!("Cannot seek to {} in {}.", rel.display(), path.display()))?;
            println!("{} --> {}", rel.display(), dest.display());
            let create_error = |_: io::Error| format!("Unable to create file {}", dest.display());
            if let Some(parent) = dest.parent() {
                fs::create_dir_all(parent).map_err(create_error)?;
            }
            let mut output = fs::File::create(&dest).map_err(create_error)?;
            if !matches!(io::copy(&mut input.take(entry.len),&mut output),Ok(n) if n==entry.len) {
                return Err("I/O errors during copy.".into());
            }
            found = true;
            if filter.is_some() && !directory {
                break;
            }
        }
        if !found {
            eprintln!(
                "** {} not in {}",
                filters[i].to_string_lossy(),
                path.display()
            );
            failed = true;
        }
    }
    if failed {
        std::process::exit(1)
    }
    Ok(())
}
