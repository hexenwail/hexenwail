// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Modifications by Kevin Shanahan, 1999-2000; MH, 2001.
// Copyright (C) 2002 Juraj Styk <jurajstyk@host.sk>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

#[path = "jsh2colour/colours.rs"]
mod colours;
#[path = "jsh2colour/entities.rs"]
mod entities;
#[path = "jsh2colour/lighting.rs"]
mod lighting;
#[path = "light/samples.rs"]
mod samples;
#[path = "light/threads.rs"]
mod threads;
#[path = "light/trace.rs"]
mod trace;

use hexen_tools::{atof, atoi, bsp::Bsp, default_extension, os_error};
use std::env;
use std::fs::File;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::Instant;
use trace::Vec3 as Point;

type Colour = [i32; 3];

fn platform() -> &'static str {
    match env::consts::OS {
        "windows" if cfg!(target_pointer_width = "64") => "Win64",
        "windows" => "Windows",
        "linux" => "Linux",
        "dragonfly" => "DragonFly",
        "freebsd" => "FreeBSD",
        "netbsd" => "NetBSD",
        "openbsd" => "OpenBSD",
        "nto" => "QNX",
        "haiku" => "Haiku",
        "macos" => "MacOSX",
        "solaris" => "Solaris",
        "hurd" => "GNU/Hurd",
        _ if cfg!(unix) => "Unix",
        _ => "Unknown",
    }
}

fn write_lit(path: &Path, pixels: &[[u8; 3]]) -> Result<(), String> {
    let Ok(mut file) = File::create(path) else {
        // MakeLITFile historically reports this without failing the command.
        println!("Unable to create {}", path.display());
        return Ok(());
    };
    file.write_all(b"QLIT\x01\x00\x00\x00")
        .and_then(|_| file.write_all(pixels.as_flattened()))
        .map_err(|e| format!("Error writing {}: {}", path.display(), os_error(&e)))?;
    println!("Wrote litfile: {}", path.display());
    Ok(())
}

fn colour() -> Result<(), String> {
    println!("---------------------------------------------------");
    println!("JSH2Colour 1.2.6 - {}", platform());
    println!("based on Tyrlite 0.8, MHColour 0.5 and JSColour 1.0");
    println!("---------------------------------------------------");

    let mut args = env::args_os();
    let program = args.next().unwrap_or_default();
    let mut requested = -1;
    let mut distance = 1.0;
    let mut range = 0.5;
    let mut extra = false;
    let mut defaults = true;
    let mut external = PathBuf::new();
    let mut source = None;
    while let Some(arg) = args.next() {
        let mut value = || args.next().ok_or_else(|| {
            format!("Missing argument to \"{}\"", arg.to_string_lossy())
        });
        match arg.as_encoded_bytes() {
            b"-threads" => requested = atoi(value()?.as_encoded_bytes()),
            b"-dist" => distance = atof(value()?.as_encoded_bytes()) as f32,
            b"-range" => range = atof(value()?.as_encoded_bytes()) as f32,
            b"-extra" => {
                extra = true;
                println!("extra sampling enabled");
            }
            b"-external" => {
                external = value()?.into();
                println!("Using external definition file: {}", external.display());
            }
            b"-nodefault" => {
                defaults = false;
                println!("Ignoring built-in color definition list");
            }
            // Compatibility switches. Only worldspawn sets minimum lighting.
            b"-light" => { value()?; }
            b"-force" | b"-lit" => (),
            [b'-', ..] => return Err(format!("Unknown option \"{}\"", arg.to_string_lossy())),
            _ => {
                source = Some(PathBuf::from(arg));
                break;
            }
        }
    }
    let Some(mut source) = source.filter(|_| args.next().is_none()) else {
        let name = program.to_string_lossy();
        println!("Usage: {name} [-threads #] [-light num] [-extra] [-dist num]");
        println!("{:width$} [-range num] [-nodefault] [-external file] bspfile", "", width = 7 + name.len());
        return Ok(());
    };
    let file = colours::external(&external)?;
    let defs = colours::Definitions::new(defaults, &external, &file);
    let threads = threads::Threads::new(requested, 0x300000);
    let start = Instant::now();
    source.set_extension("");
    default_extension(&mut source, ".bsp");
    let bsp = Bsp::load(&source)?;
    println!("Map file : {}", source.display());
    let mut world = entities::World::load(&bsp, distance)?;
    let scene = lighting::Scene {
        bsp: &bsp,
        trace: trace::Trace::new(&bsp)?,
        threads,
        extra,
        range,
    };
    if let Some(textures) = colours::check(&bsp, &world, &defs)? {
        scene.tint(&mut world, &textures)?;
    } else {
        println!("Skipping texture lighting - no faces modify light color in this BSP!");
    }
    world.normalize_colours()?;
    let pixels = scene.render(&world)?;
    source.set_extension("");
    default_extension(&mut source, ".lit");
    write_lit(&source, &pixels)?;
    println!("{:.1} seconds elapsed", start.elapsed().as_secs_f64());
    Ok(())
}

fn main() {
    hexen_tools::run(colour);
}
