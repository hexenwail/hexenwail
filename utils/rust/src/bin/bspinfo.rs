// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/bspinfo/bspinfo.c
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
use hexen_tools::{bsp::Bsp, default_extension, run};
use std::path::PathBuf;

fn main() {
    run(|| {
        let files = std::env::args_os().skip(1);
        if files.len() == 0 {
            return Err("usage: bspinfo bspfile [bspfiles]".into());
        }
        for name in files {
            println!("---------------------");
            let mut source = PathBuf::from(name);
            default_extension(&mut source, ".bsp");
            println!("{}", source.display());
            Bsp::load(source)?.print_sizes();
            println!("---------------------");
        }
        Ok(())
    });
}
