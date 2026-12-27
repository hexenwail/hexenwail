// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010 Ozkan Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// From utils/pak/paklist.c
use hexen_tools::{pak::Pak, run};
use std::{
    io::{self, Write},
    path::Path,
};

fn main() {
    run(|| {
        let mut args = std::env::args_os().skip(1);
        let no_args = args.len() == 0;
        if no_args || std::env::args_os().skip(1).any(|s| s == "-h") {
            println!(
                "Usage:  paklist <pakfile>\n        paklist  -h  to display this help message.\n"
            );
            std::process::exit(i32::from(no_args));
        }
        let file = args.next().unwrap();
        let path = Path::new(&file);
        let pak = Pak::open(path)?;
        println!(
            "PAK file {}: {} bytes, {} files, header crc {}.",
            path.display(),
            pak.size,
            pak.entries().len(),
            pak.crc()
        );
        let rule = "=".repeat(76);
        println!(
            "{rule}\n{:<56}{:>10}{:>10}\n{rule}",
            "Filename", "Length", "Offset"
        );
        let mut out = io::stdout().lock();
        for e in pak.entries() {
            out.write_all(e.name).map_err(|e| e.to_string())?;
            writeln!(
                out,
                "{:width$}{:10}{:10}",
                "",
                e.len,
                e.offset,
                width = 56 - e.name.len()
            )
            .map_err(|e| e.to_string())?;
        }
        Ok(())
    });
}
