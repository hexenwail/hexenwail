// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

#[path = "vis/flow.rs"]
mod flow;
#[path = "vis/geometry.rs"]
mod geometry;
#[path = "light/threads.rs"]
pub mod threads;

use geometry::{Plane, Point, MAX_POINTS};
use hexen_tools::bsp::Bsp;
use hexen_tools::{atoi, default_extension};
use std::path::PathBuf;
use std::sync::{Arc, OnceLock};
use std::time::Instant;

const USAGE: &str = "usage: vis [-nogil] [-threads #] [-level 0-4] [-fast] [-v] bspfile";
const MAX_VISIBILITY: usize = 0x100000;

struct Options {
    threads: threads::Threads,
    gil: bool,
    level: i32,
    verbose: bool,
    fast: bool,
}

fn arguments() -> Result<(Options, PathBuf), String> {
    let mut args = std::env::args_os().skip(1);
    let mut want_threads = -1;
    let mut gil = true;
    let mut level = 2;
    let mut verbose = false;
    let mut fast = false;
    let file = loop {
        let arg = args.next().ok_or(USAGE)?;
        match arg.to_str() {
            Some(flag @ ("-threads" | "-level")) => {
                let value = args
                    .next()
                    .ok_or_else(|| format!("Missing argument to \"{flag}\""))?;
                let value = atoi(value.as_encoded_bytes());
                if flag == "-threads" {
                    want_threads = value;
                } else {
                    level = value;
                    println!("testlevel = {level}");
                }
            }
            Some("-nogil") => {
                println!("Gil's optimizations disabled");
                gil = false;
            }
            Some("-fast") => {
                println!("fastvis = true");
                fast = true;
            }
            Some("-v") => {
                println!("verbose = true");
                verbose = true;
            }
            Some(flag) if flag.starts_with('-') => return Err(format!("Unknown option \"{flag}\"")),
            _ => break PathBuf::from(arg),
        }
    };
    if args.next().is_some() {
        return Err(USAGE.into());
    }
    let options = Options {
        threads: threads::Threads::new(want_threads, 0),
        gil,
        level,
        verbose,
        fast,
    };
    Ok((options, file))
}

struct Portal {
    // Each PRT polygon gives two directed portals with opposing normals.
    plane: Plane,
    points: Arc<[Point]>,
    leaf: usize,
    might: Vec<u64>,
    count: usize,
    visible: OnceLock<Vec<u64>>,
}

struct Graph {
    portals: Vec<Portal>,
    leaves: Vec<Vec<usize>>,
}

struct PortalText<'a>(&'a str);

impl<'a> PortalText<'a> {
    fn token(&mut self) -> &'a str {
        let input = self.0.trim_start();
        let end = input
            .find(|c: char| c.is_ascii_whitespace() || c == '(' || c == ')')
            .unwrap_or(input.len());
        let (token, rest) = input.split_at(end);
        self.0 = rest;
        token
    }

    // Portal counts and leaf numbers are scanf %i fields.
    fn number(&mut self) -> Option<i32> {
        let value = self.token();
        if let Some(hex) = value.strip_prefix("0x").or_else(|| value.strip_prefix("0X")) {
            i32::from_str_radix(hex, 16).ok()
        } else if value.starts_with('0') {
            i32::from_str_radix(value, 8).ok()
        } else {
            value.parse().ok()
        }
    }

    fn point(&mut self) -> Option<Point> {
        self.0 = self.0.trim_start().strip_prefix('(')?;
        let mut point = [0.0; 3];
        for v in &mut point {
            *v = self.token().parse().ok()?;
        }
        self.0 = self.0.trim_start().strip_prefix(')')?;
        Some(point)
    }
}

impl Graph {
    fn parse(text: &str) -> Result<Self, String> {
        let mut input = PortalText(text);
        let magic = input.token();
        let (Some(leaves), Some(count)) = (input.number(), input.number()) else {
            return Err("LoadPortals: failed to read header".into());
        };
        if magic != "PRT1" {
            return Err("LoadPortals: not a portal file".into());
        }
        println!("{leaves:4} portalleafs");
        println!("{count:4} numportals");
        if !(1..=65535).contains(&leaves) || !(0..=65536).contains(&count) {
            return Err("LoadPortals: invalid portal counts".into());
        }
        let mut graph = Self {
            portals: Vec::with_capacity(2 * count as usize),
            leaves: vec![Vec::new(); leaves as usize],
        };
        for i in 0..count {
            let (Some(n), Some(a), Some(b)) = (input.number(), input.number(), input.number())
            else {
                return Err(format!("LoadPortals: Error reading portal {i}"));
            };
            if n > MAX_POINTS as i32 {
                return Err(format!("LoadPortals: portal {i} has too many points"));
            }
            if !(0..leaves).contains(&a) || !(0..leaves).contains(&b) {
                return Err(format!("LoadPortals: portal {i}, leafnums > portalleafs"));
            }
            if n < 3 {
                return Err(format!("LoadPortals: reading portal {i}"));
            }
            let points: Arc<[Point]> = (0..n)
                .map(|_| input.point())
                .collect::<Option<_>>()
                .ok_or_else(|| format!("LoadPortals: reading portal {i}"))?;
            let plane = Plane::from_points(&points);
            for (from, to, plane) in [(a, b, plane.flipped()), (b, a, plane)] {
                let exits = &mut graph.leaves[from as usize];
                if exits.len() == 128 {
                    return Err("Leaf with too many portals".into());
                }
                exits.push(graph.portals.len());
                graph.portals.push(Portal {
                    plane,
                    points: Arc::clone(&points),
                    leaf: to as usize,
                    might: Vec::new(),
                    count: 0,
                    visible: OnceLock::new(),
                });
            }
        }
        Ok(graph)
    }

    fn assemble(&self, bsp: &mut Bsp, options: &Options) -> Result<(), String> {
        let leaves = self.leaves.len();
        let mut row = vec![0; leaves.div_ceil(64)];
        let mut total = 0;
        for (index, exits) in self.leaves.iter().enumerate() {
            row.fill(0);
            for &id in exits {
                let portal = &self.portals[id];
                let mask = if options.fast {
                    &portal.might
                } else {
                    portal.visible.get().ok_or("portal not done")?
                };
                for (word, bits) in row.iter_mut().zip(mask) {
                    *word |= bits;
                }
            }
            if flow::contains(&row, index) {
                return Err("Leaf portals saw into leaf".into());
            }
            flow::insert(&mut row, index);

            // Leaf zero is solid. Preserve the input ambient levels: legacy
            // VIS ran its sound pass on the *other* BSP format's leaf array,
            // so neither BSP29 nor BSP2 serialized those calculations.
            bsp.leaves[index + 1].visofs = bsp.visibility.len() as i32;
            let visible = compress_row(&row, leaves, &mut bsp.visibility);
            if options.verbose {
                println!("leaf {index:4} : {visible:4} visible");
            }
            total += visible;
            if bsp.visibility.len() > MAX_VISIBILITY {
                return Err("Vismap expansion overflow".into());
            }
        }
        println!("average leafs visible: {}", total / leaves);
        Ok(())
    }
}

// Each zero byte starts a run of up to 255 zeros. Do not include the
// machine-word padding of the working bitsets in the BSP stream.
fn compress_row(row: &[u64], leaves: usize, output: &mut Vec<u8>) -> usize {
    let mut count = 0;
    let mut zeros = 0;
    let bytes = row.iter().flat_map(|word| word.to_le_bytes());
    for (i, byte) in bytes.take(leaves.div_ceil(8)).enumerate() {
        if byte == 0 {
            zeros += 1;
            if zeros == 255 {
                output.extend_from_slice(&[0, zeros]);
                zeros = 0;
            }
        } else {
            if zeros != 0 {
                output.extend_from_slice(&[0, zeros]);
                zeros = 0;
            }
            output.push(byte);
            // The historical diagnostic tested (leaf & 3), repeating the
            // low nibble, even though the visibility data uses all 8 bits.
            let low = byte & 15;
            let valid = (leaves - 8 * i).min(8);
            count += ((low | low << 4) & (255 >> (8 - valid))).count_ones() as usize;
        }
    }
    if zeros != 0 {
        output.extend_from_slice(&[0, zeros]);
    }
    count
}

fn vis() -> Result<(), String> {
    println!("---- vis ----");
    let (options, file) = arguments()?;
    let start = Instant::now();
    let mut source = file.with_extension("");
    let mut portal_file = source.clone();
    portal_file.as_mut_os_string().push(".prt");
    default_extension(&mut source, ".bsp");
    let mut bsp = Bsp::load(&source)?;
    let text = std::fs::read_to_string(&portal_file).unwrap_or_else(|_| {
        println!("LoadPortals: couldn't read {}", portal_file.display());
        println!("No vising performed.");
        std::process::exit(1);
    });
    let mut graph = Graph::parse(&text)?;
    drop(text);
    let leaves = graph.leaves.len();
    if leaves >= bsp.leaves.len() {
        return Err("LoadPortals: more portal leaves than BSP leaves".into());
    }
    let stats = graph.calculate(&options)?;
    let old_visibility = std::mem::take(&mut bsp.visibility);
    graph.assemble(&mut bsp, &options)?;
    println!("c_chains: {}", stats.chains);
    println!(
        "visdatasize:{}  compressed from {}",
        bsp.visibility.len(),
        leaves * leaves.div_ceil(8)
    );
    bsp.write_with_padding(&source, &[], &[], &old_visibility)?;
    if options.gil {
        let tested = stats.separators.tested;
        let rejected = stats.separators.rejected;
        if tested == 0 {
            println!("printstats:  no stats");
        } else {
            let percent = 100.0 * (rejected as f32 as f64) / ((tested + rejected) as f32 as f64);
            println!("{percent:.6} % rejected by gilmode");
        }
    }
    println!("{:5.1} seconds elapsed", start.elapsed().as_secs_f64());
    Ok(())
}

fn main() {
    hexen_tools::run(vis);
}
