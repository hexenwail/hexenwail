// SPDX-License-Identifier: GPL-2.0-or-later
// BSP2MAP by Janis Jagars (Disastry), modified by Pa3PyX.
// Token parsing and vector math from QBSP and utils/common/mathlib.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use hexen_tools::bsp::{Bsp, Face};
use hexen_tools::{atoi, default_extension};
use std::env;
use std::io::{self, BufWriter, Write};
use std::path::PathBuf;
use std::time::Instant;

const VERSION: &str = "0.12";
const MAX_FACE_EDGES: usize = 100;
type Point = [f32; 3];

#[derive(Default)]
struct Options {
    edges: bool,
    texinfo: bool,
    numbered: bool,
}

struct Tokens<'a> {
    rest: &'a [u8],
    line: usize,
}

impl<'a> Tokens<'a> {
    fn next(&mut self, crossline: bool) -> Result<Option<&'a [u8]>, String> {
        loop {
            while let Some((&c, tail)) = self.rest.split_first() {
                if c as i8 > 32 {
                    break;
                }
                if c == b'\n' {
                    if !crossline {
                        return Err(format!("Line {} is incomplete", self.line));
                    }
                    self.line += 1;
                }
                self.rest = tail;
            }
            if !self.rest.starts_with(b"//") {
                break;
            }
            if !crossline {
                return Err(format!("Line {} is incomplete\n", self.line));
            }
            // QBSP consumes a comment's newline without advancing scriptline.
            let Some(end) = self.rest.iter().position(|&c| c == b'\n') else {
                self.rest = &[];
                return Ok(None);
            };
            self.rest = &self.rest[end + 1..];
        }
        if self.rest.is_empty() {
            return Ok(None);
        }
        let quoted = self.rest[0] == b'"';
        let start = &self.rest[usize::from(quoted)..];
        let len = start
            .iter()
            .position(|&c| if quoted { c == b'"' } else { c as i8 <= 32 })
            .unwrap_or(start.len());
        if len >= 128 {
            return Err(format!("Token too large on line {}", self.line));
        }
        if quoted && len == start.len() {
            return Err("EOF inside quoted token".into());
        }
        self.rest = &start[len + usize::from(quoted)..];
        Ok(Some(&start[..len]))
    }
}

fn equal(a: Point, b: Point) -> bool {
    (0..3).all(|i| f64::from((a[i] - b[i]).abs()) <= 0.001)
}

#[derive(Clone, Copy)]
struct Edge {
    start: Point,
    end: Point,
    direction: Point,
}

impl Edge {
    fn new(start: Point, end: Point) -> Self {
        let v: Point = std::array::from_fn(|i| end[i] - start[i]);
        let len = f64::from(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
        let direction = v.map(|x| (f64::from(x) / len) as f32);
        Self { start, end, direction }
    }
}

fn write_error(_: io::Error) -> String {
    "File write failure".into()
}

fn side(out: &mut impl Write, points: [Point; 3], texture: &[u8]) -> io::Result<()> {
    write!(out, " ")?;
    for [x, y, z] in points {
        write!(out, " ( {x:4.0} {y:4.0} {z:4.0} )")?;
    }
    write!(out, " ")?;
    out.write_all(texture)?;
    writeln!(out, " 0 0 0 1.000000 1.000000 0")
}

struct Export<'a, W> {
    bsp: &'a Bsp,
    out: W,
    options: Options,
    edges: Vec<Edge>,
    next_texture: usize,
}

impl<W: Write> Export<'_, W> {
    fn read_edges(&mut self, face: &Face) -> Result<(), String> {
        if face.numedges < 3 {
            return Err("too few edges for face".into());
        }
        if face.numedges as usize > MAX_FACE_EDGES {
            return Err("too many edges for face".into());
        }
        self.edges.clear();
        let first = face.firstedge as usize;
        let surfedges = self.bsp.surfedges.get(first..).ok_or("bad surfedge")?;
        // The original loop counts accepted edges, not surfedges consumed.
        for &index in surfedges {
            let edge = self.bsp.edges.get(index.unsigned_abs() as usize).ok_or("bad edge")?;
            let reverse = usize::from(index <= 0);
            let vertex = |i: u32| self.bsp.vertices.get(i as usize).copied().ok_or("bad vertex");
            let start = vertex(edge[reverse])?;
            let end = vertex(edge[1 - reverse])?;
            if self.options.edges {
                let n = self.edges.len();
                let [x, y, z] = start;
                let [u, v, w] = end;
                writeln!(
                    self.out,
                    " // edge {n}, ledge {} [{x:4.2} {y:4.2} {z:4.2}] [{u:4.2} {v:4.2} {w:4.2}]",
                    first + n
                )
                .map_err(write_error)?;
            }
            if equal(start, end) {
                if self.options.edges {
                    writeln!(self.out, " // edge skiped (a) : no normal").map_err(write_error)?;
                }
                continue;
            }
            self.edges.push(Edge::new(start, end));
            if self.edges.len() == face.numedges as usize {
                return Ok(());
            }
        }
        Err("too few edges for face".into())
    }

    fn brush(&mut self, face: &Face) -> Result<(), String> {
        self.read_edges(face)?;
        let edges = &self.edges;
        let out = &mut self.out;
        let plane = self.bsp.planes.get(face.planenum as usize).ok_or("bad plane")?;
        if self.options.edges {
            writeln!(out, " // dfaces[face].planenum = {},  side = {}", face.planenum, face.side)
                .map_err(write_error)?;
            let [x, y, z] = plane.normal;
            writeln!(out, " // normal ( {x:4.2} {y:4.2} {z:4.2} ) type {}", plane.kind)
                .map_err(write_error)?;
        }
        let normal = plane.normal.map(|x| x * if face.side == 0 { -2.0 } else { 2.0 });
        let extrude = |p: Point| std::array::from_fn(|i| p[i] + normal[i]);
        let first = edges[0];
        let mut second = 1;
        while second < edges.len() - 2 && equal(first.direction, edges[second].direction) {
            if self.options.edges {
                writeln!(out, " // edge {second} skiped (b) : duplicate plane").map_err(write_error)?;
            }
            second += 1;
        }
        let third = edges[second].end;
        let info = self.bsp.texinfo.get(face.texinfo as usize).ok_or("bad texinfo")?;
        let name = self.bsp.texture_name(info.miptex).unwrap_or_default();
        let mut upper = [0; 16];
        let texture = &mut upper[..name.len()];
        texture.copy_from_slice(name);
        texture.make_ascii_uppercase();
        if self.options.texinfo {
            // Both vectors in the original diagnostic use the first row.
            let [x, y, z, w] = info.vecs[0];
            writeln!(
                out,
                " // texinfo ( {x:4.2} {y:4.2} {z:4.2} {w:4.2} ) ( {x:4.2} {y:4.2} {z:4.2} {w:4.2} )"
            )
            .map_err(write_error)?;
        }
        writeln!(out, " {{").map_err(write_error)?;
        side(out, [first.start, first.end, third], texture).map_err(write_error)?;
        let mut previous = edges[edges.len() - 1].direction;
        for (i, edge) in edges.iter().enumerate() {
            let duplicate = equal(previous, edge.direction);
            previous = edge.direction;
            if duplicate {
                if self.options.edges {
                    let reason = if i == 0 { 'c' } else { 'd' };
                    writeln!(out, " // edge {i} skiped ({reason}) : duplicate plane")
                        .map_err(write_error)?;
                }
                continue;
            }
            side(out, [edge.end, edge.start, extrude(edge.end)], texture).map_err(write_error)?;
        }
        let back = [extrude(first.end), extrude(first.start), extrude(third)];
        if self.options.numbered {
            let mut buffer = [0; 16];
            let mut dest = &mut buffer[..];
            write!(dest, "tx{:04x}", self.next_texture).map_err(write_error)?;
            self.next_texture += 1;
            let size = 16 - dest.len();
            side(out, back, &buffer[..size]).map_err(write_error)?;
        } else {
            side(out, back, texture).map_err(write_error)?;
        }
        writeln!(out, " }}").map_err(write_error)
    }

    fn model(&mut self, index: usize) -> Result<(), String> {
        // Unused slots in the original fixed model table contain zero faces.
        let model = self.bsp.models.get(index).copied().unwrap_or_default();
        writeln!(self.out, " // total brushes: {}", model.numfaces).map_err(write_error)?;
        for i in 0..model.numfaces {
            let index = model.firstface.checked_add(i).ok_or("bad face")? as usize;
            let face = self.bsp.faces.get(index).ok_or("bad face")?;
            self.brush(face)?;
        }
        Ok(())
    }

    fn entities(&mut self) -> Result<(), String> {
        let mut tokens = Tokens {
            rest: self.bsp.entities.split(|&c| c == 0).next().unwrap_or_default(),
            line: 1,
        };
        while let Some(open) = tokens.next(true)? {
            if open != b"{" {
                return Err("ProcessEnts: { not found".into());
            }
            let mut model = -1;
            let mut empty = true;
            loop {
                let key = tokens.next(true)?.ok_or("ParseEnt: EOF without closing brace")?;
                if key == b"}" {
                    break;
                }
                if key.len() >= 31 {
                    return Err("ParseEpar: token too long".into());
                }
                let value = tokens.next(false)?.ok_or_else(|| format!("Line {} is incomplete", tokens.line))?;
                if empty {
                    writeln!(self.out, "{{").map_err(write_error)?;
                    empty = false;
                }
                if key == b"model" {
                    model = atoi(value.get(1..).unwrap_or_default());
                    if !(self.options.edges || self.options.texinfo || self.options.numbered) {
                        continue;
                    }
                    write!(self.out, " //").map_err(write_error)?;
                } else if key == b"classname" && value == b"worldspawn" {
                    model = 0;
                }
                for bytes in [b" \"".as_slice(), key, b"\" \"", value, b"\"\n"] {
                    self.out.write_all(bytes).map_err(write_error)?;
                }
            }
            if model >= 0 {
                self.model(model as usize)?;
            }
            if !empty {
                writeln!(self.out, "}}").map_err(write_error)?;
            }
            if model == -2 {
                break;
            }
        }
        self.out.flush().map_err(write_error)
    }
}

fn bsp2map() -> Result<(), String> {
    let mut options = Options::default();
    let mut args = env::args_os().skip(1);
    let mut source = None;
    for arg in args.by_ref() {
        let level = match arg.as_encoded_bytes() {
            b"-v1" => &mut options.edges,
            b"-v2" => &mut options.texinfo,
            b"-v3" => &mut options.numbered,
            [b'-', ..] => {
                hexen_tools::fatal_bytes(&[b"Unknown option \"", arg.as_encoded_bytes(), b"\""])
            }
            _ => {
                source = Some(PathBuf::from(arg));
                break;
            }
        };
        *level = true;
        println!("//verbose{} = true", arg.as_encoded_bytes()[2] as char);
    }
    let Some(mut path) = source.filter(|_| args.len() == 0) else {
        println!("BSP2MAP {VERSION}  Created by Janis Jagars (Disastry); modified by Pa3PyX");
        return Err("usage: bsp2map [-v1] [-v2] [-v3] bspfile > mapfile".into());
    };
    let start = Instant::now();
    println!("//---------------------");
    let original_len = path.as_os_str().len();
    default_extension(&mut path, ".bsp");
    let source = path.as_os_str().as_encoded_bytes();
    if source.len() > original_len && source.len() >= 1024 {
        return Err("DefaultExtension: 66: string buffer overflow!".into());
    }
    print!("//Created from ");
    io::stdout().write_all(source).map_err(write_error)?;
    println!(" by BSP2MAP {VERSION}");
    let bsp = Bsp::load(path)?;
    Export {
        bsp: &bsp,
        out: BufWriter::new(io::stdout().lock()),
        options,
        edges: Vec::new(),
        next_texture: 0,
    }
    .entities()?;
    println!("//{:5.1} seconds elapsed", start.elapsed().as_secs_f64());
    println!("//---------------------");
    Ok(())
}

fn main() {
    hexen_tools::run(bsp2map);
}
