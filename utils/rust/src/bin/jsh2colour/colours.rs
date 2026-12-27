// SPDX-License-Identifier: GPL-2.0-or-later
// Based on MHColour v0.5.
// Copyright (C) 2002 Juraj Styk <jurajstyk@host.sk>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::{entities::World, Colour};
use hexen_tools::{atoi, bsp::Bsp};
use std::collections::HashMap;
use std::path::Path;

const BUILTIN: &[u8] = include_bytes!("../../../../jsh2color/data_unix/default.def");

struct Entry<'a> {
    name: &'a [u8],
    colour: Colour,
    prefix: bool,
}

fn entry(line: &[u8], external: bool) -> Option<Entry<'_>> {
    let line = line.trim_ascii_start();
    let (name, mut rest) = line.split_at(line.iter().position(u8::is_ascii_whitespace)?);
    let mut colour = [0; 3];
    for channel in &mut colour {
        rest = rest.trim_ascii_start();
        let sign = usize::from(matches!(rest.first(), Some(b'+' | b'-')));
        let digits = rest[sign..].iter().take_while(|c| c.is_ascii_digit()).count();
        if digits == 0 {
            return None;
        }
        *channel = atoi(&rest[..sign + digits]).clamp(1, 255);
        rest = &rest[sign + digits..];
    }
    // Only the original lava, lowlight and skull families used prefix tests.
    // The built-in *rtex names matched the terminating NUL as well.
    let prefix = external || (name.starts_with(b"*") && !name.starts_with(b"*rtex"));
    Some(Entry { name, colour, prefix })
}

pub fn external(path: &Path) -> Result<Vec<u8>, String> {
    if path.as_os_str().is_empty() {
        return Ok(Vec::new());
    }
    std::fs::read(path).map_err(|_| format!("ParseDefFile: unable to open \"{}\"", path.display()))
}

pub struct Definitions<'a>(Vec<Entry<'a>>);

impl<'a> Definitions<'a> {
    pub fn new(defaults: bool, path: &Path, file: &'a [u8]) -> Self {
        let mut entries = Vec::new();
        if defaults {
            entries.extend(BUILTIN.split(|&c| c == b'\n').filter_map(|l| entry(l, false)));
        }
        if !path.as_os_str().is_empty() {
            let first = entries.len();
            // The original reader counts complete 1023-byte fgets lines first,
            // then stops after that many successful conversions.
            let lines = file.split_inclusive(|&c| c == b'\n');
            let limit = lines.clone().take_while(|l| l.len() <= 1023 && l.ends_with(b"\n"))
                .take(32784).count();
            for line in lines {
                if let Some(e) = entry(line, true) {
                    entries.push(e);
                }
                if entries.len() - first >= limit {
                    break;
                }
            }
            println!("Loaded {} entries from {}", entries.len() - first, path.display());
        }
        Self(entries)
    }

    fn lookup(&self, name: &[u8]) -> Colour {
        self.0.iter().find(|e| {
            if e.prefix { name.starts_with(e.name) } else { name == e.name }
        }).map_or([1; 3], |e| e.colour)
    }
}

fn colour_name(colour: Colour) -> &'static str {
    match colour {
        [255, 10, 10] => "Red",
        [10, 255, 10] => "Green",
        [10, 10, 255] => "Blue",
        [10, 255, 255] => "Cyan",
        [255, 255, 10] => "Yellow",
        [255, 10, 255] => "Magenta",
        [255, 128, 64] => "Orange",
        _ => "Unknown",
    }
}

#[derive(Clone, Copy)]
pub struct Texture<'a> {
    pub name: &'a [u8],
    pub colour: Colour,
}

/// Validate face texture references once, and resolve each miptex only once
/// even when many texture projections refer to the same external definition.
pub fn check<'a>(bsp: &'a Bsp, world: &World, defs: &Definitions<'_>) -> Result<Option<Vec<Texture<'a>>>, String> {
    println!("\nPre-checking face lighting for potential effectiveness...");
    let mut resolved = HashMap::new();
    let textures: Vec<_> = bsp.texinfo.iter().map(|tex| {
        *resolved.entry(tex.miptex).or_insert_with(|| {
            let name = bsp.texture_name(tex.miptex).unwrap_or_default();
            Texture { name, colour: defs.lookup(name) }
        })
    }).collect();
    let mut total = 0;
    let mut lava = false;
    let mut slime = false;
    let mut counts = HashMap::new();
    for face in &bsp.faces {
        let tex = textures.get(face.texinfo as usize).ok_or("Bad face texinfo")?;
        let [r, g, b] = tex.colour;
        if r == g && g == b {
            continue;
        }
        total += 1;
        match tex.name {
            [b'*', b'l', ..] => lava = true,
            [b'*', b's', ..] => slime = true,
            [b'*', ..] => (),
            _ => *counts.entry(tex.colour).or_insert(0usize) += 1,
        }
    }
    let n = bsp.faces.len();
    let unique = counts.len() + usize::from(lava) + usize::from(slime);
    let mut bad = unique < 3;
    println!("- {} light sources out of {} have already been colored (torches/flames/etc)",
        world.num_coloured, world.num_lights);
    if unique > 0 {
        println!("- {unique} unique color(s) used by texture lighting");
    }
    println!("- {total} faces out of {n} will modify light color");
    for (colour, count) in counts {
        if count > total * 2 / 3 {
            let name = colour_name(colour);
            println!("- {name} light may tend to dominate this BSP ({count} faces out of {total})");
            if name == "Orange" {
                print!("  This is normally not a problem - Orange is quite benign.");
            } else {
                bad = true;
            }
        }
    }
    if (total < n / 50 || bad) && world.num_coloured <= world.num_lights / 4 {
        println!("num_clights <= num_lights / 4:\nEntity lights probably won't help much - don't expect a good result");
    }
    println!();
    Ok((total != 0).then_some(textures))
}
