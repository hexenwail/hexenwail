// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::geom::*;
use super::{Result, TexInfo};
use hexen_tools::{atof, atoi, open_error};
use std::path::Path;

#[derive(Clone, Copy)]
pub struct Side {
    pub cut: Cut,
    pub tex: usize,
}

#[derive(Default)]
pub struct Entity {
    pub origin: V,
    pub brushes: Vec<Vec<Side>>,
    pairs: Vec<(Vec<u8>, Vec<u8>)>,
}

impl Entity {
    pub fn value(&self, key: &[u8]) -> &[u8] {
        self.pairs
            .iter()
            .rev()
            .find(|(k, _)| k == key)
            .map_or(&[], |(_, v)| v.as_slice())
    }

    pub fn set(&mut self, key: &[u8], value: String) {
        if let Some((_, v)) = self.pairs.iter_mut().rev().find(|(k, _)| k == key) {
            *v = value.into_bytes();
        } else {
            self.pairs.push((key.to_vec(), value.into_bytes()));
        }
    }

    pub fn print(&self) {
        for (k, v) in self.pairs.iter().rev() {
            let padding = &b"                    "[k.len().min(20)..];
            super::print_bytes(&[padding, k, b" : ", v]);
        }
    }
}

#[derive(Default)]
pub struct Map {
    pub entities: Vec<Entity>,
    pub names: Vec<Vec<u8>>,
    pub texinfo: Vec<TexInfo>,
    brushes: usize,
}

// Map tokens, unlike COM_Parse tokens, are whitespace-delimited. Brush
// attributes must be on the same line, and quoted strings are raw bytes.
struct Tokens<'a> {
    data: &'a [u8],
    line: usize,
}

impl<'a> Tokens<'a> {
    fn next(&mut self, cross_line: bool) -> Result<Option<&'a [u8]>> {
        loop {
            while let Some((&c, rest)) = self.data.split_first() {
                if (c as std::ffi::c_char) > 32 {
                    break;
                }
                if c == b'\n' {
                    if !cross_line {
                        return Err(format!("Line {} is incomplete", self.line));
                    }
                    self.line += 1;
                }
                self.data = rest;
            }
            if !self.data.starts_with(b"//") {
                break;
            }
            if !cross_line {
                return Err(format!("Line {} is incomplete\n", self.line));
            }
            // Historical diagnostics don't count the newline following a comment.
            self.data = self
                .data
                .splitn(2, |&c| c == b'\n')
                .nth(1)
                .unwrap_or_default();
        }
        if self.data.is_empty() {
            return Ok(None);
        }
        let quoted = self.data[0] == b'"';
        let input = &self.data[usize::from(quoted)..];
        let n = input
            .iter()
            .position(|&c| {
                if quoted {
                    c == b'"'
                } else {
                    (c as std::ffi::c_char) <= 32
                }
            })
            .unwrap_or(input.len());
        if n >= 128 {
            return Err(format!("Token too large on line {}", self.line));
        }
        if quoted && n == input.len() {
            return Err("EOF inside quoted token".into());
        }
        self.data = &input[n + usize::from(quoted)..];
        Ok(Some(&input[..n]))
    }

    fn field(&mut self) -> Result<&'a [u8]> {
        self.next(false)?
            .ok_or_else(|| format!("Line {} is incomplete", self.line))
    }
}

pub fn prefix(name: &[u8], start: &[u8]) -> bool {
    name.get(..start.len())
        .is_some_and(|s| s.eq_ignore_ascii_case(start))
}

fn texture_axes(normal: V, shift: [f32; 2], rotation: i32, scales: [f32; 2]) -> [[f32; 4]; 2] {
    // Break ties in QuakeEd's Z, X, Y order, comparing at float precision.
    let [x, y, z] = normal.map(|n| n.abs() as f32);
    let (s, t) = if z >= x && z >= y {
        (0, 1)
    } else if x >= y {
        (1, 2)
    } else {
        (0, 2)
    };
    let (sin, cos) = match rotation {
        0 => (0.0, 1.0),
        90 => (1.0, 0.0),
        180 => (0.0, -1.0),
        270 => (-1.0, 0.0),
        _ => {
            // The release compiler uses a single-precision reciprocal here.
            let angle = ((rotation as f32 * (1.0 / 180.0)) as f64 * std::f64::consts::PI) as f32;
            angle.sin_cos()
        }
    };
    let mut vecs = [[0.0; 4]; 2];
    for (i, mut v) in [axis(s, 1.0), axis(t, -1.0)].into_iter().enumerate() {
        let (a, b) = (v[s], v[t]);
        v[s] = cos as f64 * a - sin as f64 * b;
        v[t] = sin as f64 * a + cos as f64 * b;
        let scale = if scales[i] == 0.0 {
            1.0
        } else {
            scales[i] as f64
        };
        for j in 0..3 {
            vecs[i][j] = (v[j] / scale) as f32;
        }
        vecs[i][3] = shift[i];
    }
    vecs
}

impl Map {
    pub fn miptex(&mut self, name: &[u8]) -> Result<i32> {
        if let Some(i) = self.names.iter().position(|s| s == name) {
            return Ok(i as i32);
        }
        if self.names.len() == 4096 {
            return Err("nummiptex == MAX_MAP_TEXINFO".into());
        }
        self.names.push(name.to_vec());
        Ok(self.names.len() as i32 - 1)
    }

    fn texture(&mut self, tx: TexInfo) -> Result<usize> {
        if let Some(i) = self.texinfo.iter().position(|t| *t == tx) {
            return Ok(i);
        }
        if self.texinfo.len() == 4096 {
            return Err("numtexinfo == MAX_MAP_TEXINFO".into());
        }
        self.texinfo.push(tx);
        Ok(self.texinfo.len() - 1)
    }

    fn brush(&mut self, input: &mut Tokens, ent: &mut Entity) -> Result<()> {
        let mut sides: Vec<Side> = Vec::new();
        let mut name = &b""[..];
        while let Some(token) = input.next(true)? {
            if token == b"}" {
                break;
            }
            let mut points = [[0.0; 3]; 3];
            for (i, p) in points.iter_mut().enumerate() {
                let open = if i == 0 {
                    Some(token)
                } else {
                    input.next(true)?
                };
                if open != Some(&b"("[..]) {
                    return Err("parsing brush".into());
                }
                for x in p {
                    *x = atoi(input.field()?) as f64;
                }
                if input.field()? != b")" {
                    return Err("parsing brush".into());
                }
            }
            name = input.field()?;
            let miptex = self.miptex(name)?;
            let shift = [atoi(input.field()?) as f32, atoi(input.field()?) as f32];
            let rotation = atoi(input.field()?);
            let scales = [atof(input.field()?) as f32, atof(input.field()?) as f32];
            input.field()?; // Hexen II's additional light field is not emitted in BSPs.
            if sides
                .iter()
                .any(|s| points.iter().all(|&p| s.cut.distance(p).abs() <= ON))
            {
                println!("WARNING: brush with duplicate plane");
                continue;
            }
            let [a, b, c] = points;
            let normal = cross(sub(a, b), sub(c, b));
            if equal(normal, [0.0; 3]) {
                println!("WARNING: brush plane with no normal");
                break;
            }
            let normal = unit(normal);
            let [x, y, z] = normal;
            let cut = Cut {
                normal,
                dist: b[1] * y + (b[0] * x + b[2] * z),
            };
            let tex = self.texture(TexInfo {
                vecs: texture_axes(normal, shift, rotation, scales),
                miptex,
                flags: i32::from(name.starts_with(b"*") || prefix(name, b"sky")),
            })?;
            sides.push(Side { cut, tex });
        }
        sides.reverse();
        if prefix(name, b"origin") {
            if self.entities.is_empty() {
                return Err("Origin brushes not allowed in world".into());
            }
            let mut center = [0.0; 3];
            for side in sides {
                for (x, n) in center.iter_mut().zip(side.cut.normal) {
                    if n.abs() == 1.0 {
                        *x += n * side.cut.dist;
                    }
                }
            }
            let [x, y, z] = center.map(|x| (x * 0.5) as i32);
            ent.set(b"origin", format!("{x} {y} {z}"));
        } else {
            if self.brushes == 4096 {
                return Err("nummapbrushes == MAX_MAP_BRUSHES".into());
            }
            self.brushes += 1;
            ent.brushes.push(sides);
        }
        Ok(())
    }

    fn entity(&mut self, input: &mut Tokens) -> Result<()> {
        if self.entities.len() == 1024 {
            return Err("num_entities == MAX_MAP_ENTITIES".into());
        }
        let mut ent = Entity::default();
        loop {
            match input.next(true)? {
                None => return Err("ParseEntity: EOF without closing brace".into()),
                Some(b"}") => break,
                Some(b"{") => self.brush(input, &mut ent)?,
                Some(key) => {
                    if key.len() >= 31 {
                        return Err("ParseEpair: token too long".into());
                    }
                    ent.pairs.push((key.to_vec(), input.field()?.to_vec()));
                }
            }
        }
        let mut origin = [0.0; 3];
        let mut text = ent.value(b"origin");
        for x in &mut origin {
            let Some(value) = hexen_tools::parse_float(&mut text) else {
                break;
            };
            *x = value;
        }
        if origin != [0.0; 3] {
            ent.origin = origin;
            for side in ent.brushes.iter_mut().flatten() {
                let [x, y, z] = side.cut.normal;
                side.cut.dist = (side.cut.dist - origin[2] * z) - (origin[0] * x + origin[1] * y);
            }
        }
        self.entities.push(ent);
        Ok(())
    }

    pub fn load(path: &Path) -> Result<Self> {
        let data = std::fs::read(path).map_err(|e| open_error(path, &e))?;
        let mut input = Tokens {
            data: data.split(|&x| x == 0).next().unwrap_or_default(),
            line: 1,
        };
        let mut map = Self::default();
        while let Some(token) = input.next(true)? {
            if token != b"{" {
                return Err("ParseEntity: { not found".into());
            }
            map.entity(&mut input)?;
        }
        super::print_path("--- LoadMapFile ---\n", path);
        println!(
            "{:5} brushes\n{:5} entities",
            map.brushes,
            map.entities.len()
        );
        println!(
            "{:5} miptex\n{:5} texinfo",
            map.names.len(),
            map.texinfo.len()
        );
        Ok(map)
    }

    pub fn entity_lump(&self) -> Result<Vec<u8>> {
        let mut out = Vec::new();
        for entity in &self.entities {
            if entity.pairs.is_empty() {
                continue;
            }
            out.extend_from_slice(b"{\n");
            for (k, v) in entity.pairs.iter().rev() {
                out.push(b'"');
                out.extend_from_slice(k);
                out.extend_from_slice(b"\" \"");
                out.extend_from_slice(v);
                out.extend_from_slice(b"\"\n");
            }
            out.extend_from_slice(b"}\n");
            if out.len() > 81920 {
                return Err("Entity text too long".into());
            }
        }
        out.push(0);
        Ok(out)
    }
}
