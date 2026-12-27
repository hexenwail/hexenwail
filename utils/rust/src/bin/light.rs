// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/light/light.c, light.h, ltface.c and utils/common/pathutil.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

#[path = "light/entities.rs"]
mod entities;
#[path = "light/samples.rs"]
mod samples;
#[path = "light/threads.rs"]
mod threads;
#[path = "light/trace.rs"]
mod trace;

use entities::{Entities, Light};
use hexen_tools::bsp::{Bsp, Face};
use hexen_tools::{atof, atoi, default_extension};
use samples::Grid;
use std::path::PathBuf;
use std::time::Instant;
use threads::Threads;
use trace::{dot, normalize, sub, Trace};

const TEX_SPECIAL: i32 = 1;
const MAX_LIGHTING: usize = 0x100000;
const UNUSED: u8 = 255;

struct Options {
    extra: bool,
    dist: f64,
    range: f64,
}

struct FaceLight {
    styles: [u8; 4],
    data: Vec<u8>,
}

struct World<'a> {
    bsp: &'a Bsp,
    trace: Trace<false>,
    lights: &'a [Light],
    options: Options,
}

impl World<'_> {
    fn illuminate(&self, light: &Light, grid: &Grid, samples: &mut [f64]) -> bool {
        let mut hit = false;
        for (&point, sample) in grid.points.iter().zip(samples) {
            let dist = self.trace.cast_ray(light.origin, point) * self.options.dist;
            if dist < 0.0 {
                continue;
            }
            let incoming = normalize(sub(light.origin, point));
            if let Some(spot) = &light.spot {
                if dot(spot.direction, incoming) > spot.cutoff {
                    continue;
                }
            }
            let angle = 0.5 + 0.5 * dot(incoming, grid.normal);
            let add = (light.level - dist) * angle;
            if add >= 0.0 {
                *sample += add;
                hit |= *sample > 1.0;
            }
        }
        hit
    }

    fn light_face(&self, face: &Face) -> Result<FaceLight, String> {
        let mut result = FaceLight { styles: [UNUSED; 4], data: Vec::new() };
        let tex = self.bsp.texinfo.get(face.texinfo as usize).ok_or("Invalid face texinfo")?;
        if tex.flags & TEX_SPECIAL != 0 {
            return Ok(result);
        }
        let grid = Grid::new(self.bsp, face, &self.trace, [0.0; 3], self.options.extra, false)?;
        let size = grid.width * grid.height;
        let mut maps: [Vec<f64>; 4] = Default::default();
        let mut count = 0;
        for light in self.lights {
            let dist = self.options.dist * (dot(light.origin, grid.normal) - grid.dist);
            if dist <= 0.0 || dist > light.level {
                continue;
            }
            let index = result.styles[..count].iter().position(|&s| s == light.style).unwrap_or(count);
            if index == maps.len() {
                println!("WARNING: Too many light styles on a face");
                continue;
            }
            let samples = &mut maps[index];
            if index == count {
                // The original clears only the base resolution on retry,
                // even with -extra. Commit a style only once it has a hit.
                if samples.is_empty() {
                    samples.resize(grid.points.len(), 0.0);
                } else {
                    samples[..size].fill(0.0);
                }
            }
            if self.illuminate(light, &grid, samples) && index == count {
                result.styles[index] = light.style;
                count += 1;
            }
        }
        result.data.reserve_exact(count * size);
        for samples in &maps[..count] {
            for i in 0..size {
                let value = if self.options.extra {
                    let stride = grid.width * 2;
                    let a = (i / grid.width) * 2 * stride + (i % grid.width) * 2;
                    let b = a + stride;
                    (samples[a] + samples[a + 1] + samples[b] + samples[b + 1]) * 0.25
                } else {
                    samples[i]
                };
                let value = value * self.options.range;
                if value < 0.0 {
                    return Err("light < 0".into());
                }
                result.data.push(value as u8);
            }
        }
        Ok(result)
    }
}

fn place_faces(bsp: &mut Bsp, output: Vec<FaceLight>) -> Result<Vec<u8>, String> {
    // Pack in face order, independent of worker order. Alignment gaps in
    // a relit BSP retain their previous bytes, just as in dlightdata.
    let old = std::mem::take(&mut bsp.lighting);
    let mut size = 0usize;
    for lit in &output {
        if !lit.data.is_empty() {
            size = size.next_multiple_of(4) + lit.data.len();
        }
    }
    if size > MAX_LIGHTING {
        return Err("PlaceFaceSpace: overrun".into());
    }
    bsp.lighting.reserve_exact(size);
    for (face, lit) in bsp.faces.iter_mut().zip(output) {
        face.styles = lit.styles;
        face.lightofs = -1;
        if lit.data.is_empty() {
            continue;
        }
        while bsp.lighting.len() % 4 != 0 {
            bsp.lighting.push(old.get(bsp.lighting.len()).copied().unwrap_or(0));
        }
        face.lightofs = bsp.lighting.len() as i32;
        bsp.lighting.extend_from_slice(&lit.data);
    }
    println!("lightdatasize: {size}");
    Ok(old)
}

fn light() -> Result<(), String> {
    const USAGE: &str = "usage: light [-threads num] [-extra] [-dist ?] [-range ?] bspfile";
    println!("----- LightFaces ----");
    let mut requested = -1;
    let mut options = Options { extra: false, dist: 1.0, range: 0.5 };
    let mut args = std::env::args_os().skip(1);
    let mut source = loop {
        let arg = args.next().ok_or(USAGE)?;
        let mut value = || args.next().ok_or_else(|| format!("Missing argument to \"{}\"", arg.to_string_lossy()));
        match arg.as_encoded_bytes() {
            b"-threads" => requested = atoi(value()?.as_encoded_bytes()),
            b"-dist" => options.dist = f64::from(atof(value()?.as_encoded_bytes()) as f32),
            b"-range" => options.range = f64::from(atof(value()?.as_encoded_bytes()) as f32),
            b"-extra" => {
                options.extra = true;
                println!("extra sampling enabled");
            }
            [b'-', ..] => return Err(format!("Unknown option \"{}\"", arg.to_string_lossy())),
            _ => break PathBuf::from(arg),
        }
    };
    if args.next().is_some() {
        return Err(USAGE.into());
    }
    let threads = Threads::new(requested, 0);
    let start = Instant::now();
    source.set_extension("");
    default_extension(&mut source, ".bsp");
    let mut bsp = Bsp::load(&source)?;
    let old_entities = std::mem::take(&mut bsp.entities);
    let entities = Entities::load(&old_entities)?;
    let world = World {
        bsp: &bsp,
        trace: Trace::new(&bsp)?,
        lights: &entities.lights,
        options,
    };
    let output = threads.map(
        bsp.faces.len(),
        |id| println!("Thread {id} started"),
        |i| world.light_face(&bsp.faces[i]),
    )?;
    let old_lighting = place_faces(&mut bsp, output)?;
    entities.write(&mut bsp.entities)?;
    bsp.write_with_padding(source, &old_entities, &old_lighting, &[])?;
    println!("{:5.1} seconds elapsed", start.elapsed().as_secs_f64());
    Ok(())
}

fn main() {
    hexen_tools::run(light);
}
