// SPDX-License-Identifier: GPL-2.0-or-later
// Triangle readers and mesh lexer from utils/genmodel/loadtri.c and token.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{stem, Point, Result, MAX_TRIANGLES};
use std::fs;

type Tri = [Point; 3];

#[derive(Default)]
pub(super) struct HtrTransform {
    pub rotate: Point,
    pub translate: Point,
}

pub(super) fn load(name: &str, transform: &HtrTransform) -> Result<Vec<Tri>> {
    // Search order is fixed even when the script supplied an extension.
    let base = stem(name);
    for ext in ["asc", "hrc", "htr", "tri"] {
        let path = format!("{base}.{ext}");
        let Ok(data) = fs::read(&path) else { continue };
        let mut parser = Parser {
            file: &path,
            remaining: &data,
            line: 1,
        };
        return match ext {
            "asc" => parser.asc(),
            "hrc" => parser.hrc(),
            "htr" => parser.htr(transform),
            _ => binary_tri(&path, &data),
        };
    }
    Err(format!("Could not open file '{name}':\nNo ASC, HRC, HTR, or TRI match.\n"))
}

// Both text formats with Euler rotations round the angle and each intermediate
// coordinate to float, but use double-precision trigonometry. HRC and HTR use
// opposite senses of rotation. Keep the original file converter's value of pi.
struct Rotation([(f64, f64); 3]);

impl Rotation {
    #[allow(clippy::approx_constant)]
    fn new(degrees: [f64; 3]) -> Self {
        Self(degrees.map(|d| {
            let radians = (d / 360.0 * 2.0 * 3.14159265) as f32;
            f64::from(radians).sin_cos()
        }))
    }

    fn apply(&self, mut v: Point) -> Point {
        for (axis, &(sin, cos)) in self.0.iter().enumerate() {
            let i = (axis + 1) % 3;
            let j = (axis + 2) % 3;
            let (a, b) = (f64::from(v[i]), f64::from(v[j]));
            v[i] = (a * cos - b * sin) as f32;
            v[j] = (a * sin + b * cos) as f32;
        }
        v
    }
}

const IDENT: &str = "<identifier>";
const INT: &str = "<int_number>";
const FLOAT: &str = "<float_number>";
const EOF: &str = "<EOF>";

struct Parser<'a> {
    file: &'a str,
    remaining: &'a [u8],
    line: usize,
}

impl<'a> Parser<'a> {
    fn error(&self, message: impl std::fmt::Display) -> String {
        format!("File '{}', line {}:\n{message}", self.file, self.line)
    }

    fn next(&mut self) -> Result<(&'a str, &'a [u8])> {
        while let Some((&c, rest)) = self.remaining.split_first() {
            if (33..=127).contains(&c) {
                break;
            }
            self.line += usize::from(c == b'\n' && !rest.is_empty());
            self.remaining = rest;
        }
        let data = self.remaining;
        let Some(&c) = data.first() else { return Ok((EOF, &[])) };
        let mut n = 1;
        let kind = match c {
            127 => EOF,
            b'A'..=b'Z' | b'a'..=b'z' | b'_' => {
                while data.get(n).is_some_and(|b| b.is_ascii_alphanumeric() || *b == b'_') {
                    n += 1;
                    if n == 64 {
                        return Err(self.error("Identifier too long.\n"));
                    }
                }
                match std::str::from_utf8(&data[..n]).unwrap() {
                    s @ ("model" | "mesh" | "vertices" | "position" | "polygons" | "nodes"
                        | "rotation" | "scaling" | "translation" | "vertex" | "HRCH" | "Softimage"
                        | "Named" | "object" | "Tri" | "Vertices" | "Faces" | "Vertex" | "list"
                        | "Face" | "Hexen" | "Triangles" | "Version" | "faces" | "face" | "origin") => s,
                    _ => IDENT,
                }
            }
            b'-' | b'0'..=b'9' => {
                while data.get(n).is_some_and(u8::is_ascii_digit) {
                    n += 1;
                }
                if data.get(n) == Some(&b'.') {
                    n += 1;
                    while data.get(n).is_some_and(u8::is_ascii_digit) {
                        n += 1;
                    }
                    FLOAT
                } else {
                    INT
                }
            }
            b'"' => {
                loop {
                    match data.get(n) {
                        None | Some(127) => return Err(self.error("<EOF> inside string.\n")),
                        Some(b'"') => break,
                        _ if n == 1024 => return Err(self.error("String literal too long.\n")),
                        Some(b'\n') if n + 1 < data.len() => self.line += 1,
                        _ => (),
                    }
                    n += 1;
                }
                n += 1;
                "<string>"
            }
            b'(' | b')' | b'{' | b'}' | b'[' | b']' | b':' => std::str::from_utf8(&data[..1]).unwrap(),
            _ => "<unknown_char>",
        };
        self.remaining = &data[n..];
        Ok((kind, &data[..n]))
    }

    fn find(&mut self, needle: &str) -> Result<()> {
        loop {
            let (kind, _) = self.next()?;
            if kind == needle {
                return Ok(());
            }
            if kind == EOF {
                return Err(format!("File '{}':\nCould not find token '{needle}'.\n", self.file));
            }
        }
    }

    fn require(&mut self, expected: &str) -> Result<&'a [u8]> {
        let (kind, value) = self.next()?;
        if kind != expected && !(expected == FLOAT && kind == INT) {
            return Err(self.error(format_args!("Expected '{expected}', found '{kind}'.\n")));
        }
        Ok(value)
    }

    fn int(&mut self) -> Result<i32> {
        Ok(hexen_tools::atoi(self.require(INT)?))
    }

    fn float(&mut self) -> Result<f32> {
        Ok(hexen_tools::atof(self.require(FLOAT)?) as f32)
    }

    fn point(&mut self) -> Result<Point> {
        Ok([self.float()?, self.float()?, self.float()?])
    }

    fn face_count(&mut self) -> Result<usize> {
        let count = self.int()? as usize;
        if count >= MAX_TRIANGLES {
            return Err(format!("Too many triangles in file {}\n", self.file));
        }
        Ok(count)
    }

    fn index(&mut self, key: &str, index: i32, what: &str) -> Result<()> {
        self.find(key)?;
        if self.int()? != index {
            return Err(self.error(format_args!("{what} index mismatch.\n")));
        }
        Ok(())
    }

    fn vertex(&mut self, vertices: &[Point], one_based: bool) -> Result<Point> {
        let n = self.int()?;
        let index = (n as usize).wrapping_sub(usize::from(one_based));
        vertices.get(index).copied().ok_or_else(|| {
            let op = if one_based { ">=" } else { ">" };
            self.error(format_args!("Vertex number {op} vertexCount: {n}\n"))
        })
    }

    fn asc(&mut self) -> Result<Vec<Tri>> {
        let count = loop {
            for word in ["Named", "object", "Tri", "mesh", "Vertices"] {
                self.find(word)?;
            }
            self.require(":")?;
            let count = self.int()?;
            if count > 0 {
                break count;
            }
        };
        self.find("Faces")?;
        self.require(":")?;
        let faces = self.face_count()?;
        self.find("Vertex")?;
        self.require("list")?;
        let mut vertices = Vec::new();
        for i in 0..count {
            self.index("Vertex", i, "Vertex")?;
            self.require(":")?;
            let mut point = [0.0; 3];
            for v in &mut point {
                self.find(":")?;
                *v = self.float()?;
            }
            vertices.push(point);
        }
        self.find("Face")?;
        self.require("list")?;
        let mut tris = Vec::with_capacity(faces);
        for i in 0..faces {
            self.index("Face", i as i32, "Triangle")?;
            let mut tri = [[0.0; 3]; 3];
            for point in tri.iter_mut().rev() {
                self.find(IDENT)?;
                self.require(":")?;
                *point = self.vertex(&vertices, false)?;
            }
            tris.push(tri);
        }
        Ok(tris)
    }

    fn hrc(&mut self) -> Result<Vec<Tri>> {
        self.require("HRCH")?;
        self.require(":")?;
        self.require("Softimage")?;
        self.find("model")?;
        self.find("scaling")?;
        let scale = self.point()?;
        self.find("rotation")?;
        let [x, y, z] = self.point()?.map(f64::from);
        let rotation = Rotation::new([90.0 - x, -y, -z]);
        self.find("translation")?;
        let translation = self.point()?;
        self.find("mesh")?;
        self.find("vertices")?;
        let count = self.int()?;
        let mut vertices = Vec::new();
        for i in 0..count {
            self.index("[", i, "Vertex")?;
            self.find("position")?;
            let p = self.point()?;
            let rotated = rotation.apply(std::array::from_fn(|j| p[j] * scale[j]));
            vertices.push(std::array::from_fn(|j| rotated[j] + translation[j]));
        }
        self.find("polygons")?;
        let faces = self.face_count()?;
        let mut tris = Vec::with_capacity(faces);
        for i in 0..faces {
            self.index("[", i as i32, "Triangle")?;
            self.find("nodes")?;
            let nodes = self.int()?;
            if nodes != 3 {
                return Err(self.error(format_args!("Bad polygon vertex count: {nodes}.")));
            }
            let mut tri = [[0.0; 3]; 3];
            for (j, point) in tri.iter_mut().rev().enumerate() {
                self.find("[")?;
                let index = self.int()?;
                if index != j as i32 {
                    return Err(self.error(format_args!(
                        "Triangle vertex index mismatch.  {index} should be {j}\n"
                    )));
                }
                self.find("vertex")?;
                *point = self.vertex(&vertices, false)?;
            }
            tris.push(tri);
        }
        Ok(tris)
    }

    fn htr(&mut self, transform: &HtrTransform) -> Result<Vec<Tri>> {
        self.find("Hexen")?;
        self.find("Triangles")?;
        self.find("Version")?;
        let version = self.int()?;
        if version != 1 {
            return Err(format!("Unsupported version ({version}) in file {}\n", self.file));
        }
        self.find("vertices")?;
        let count = self.int()?;
        self.find("faces")?;
        let faces = self.face_count()?;
        self.find("origin")?;
        let origin = self.point()?;
        // Match the release converter's rounding: add the translation first,
        // then subtract the HTR origin, both at single precision.
        let rotation = Rotation::new(transform.rotate.map(f64::from));
        let mut vertices = Vec::new();
        for _ in 0..count {
            self.require("vertex")?;
            let p = self.point()?;
            vertices.push(rotation.apply(std::array::from_fn(|j| {
                (p[j] + transform.translate[j]) - origin[j]
            })));
        }
        let mut tris = Vec::with_capacity(faces);
        for _ in 0..faces {
            self.require("face")?;
            self.require("(")?;
            let mut tri = [[0.0; 3]; 3];
            for point in tri.iter_mut().rev() {
                *point = self.vertex(&vertices, true)?;
            }
            self.require(")")?;
            tris.push(tri);
        }
        Ok(tris)
    }
}

fn binary_tri(path: &str, mut data: &[u8]) -> Result<Vec<Tri>> {
    fn word(data: &mut &[u8]) -> Option<u32> {
        let (bytes, rest) = data.split_at_checked(4)?;
        *data = rest;
        Some(u32::from_be_bytes(bytes.try_into().unwrap()))
    }
    fn name(data: &mut &[u8]) -> Option<()> {
        let end = data.iter().position(|&c| c == 0)?;
        *data = &data[end + 1..];
        Some(())
    }
    let bad = || format!("Bad .TRI file: {path}\n");
    let limit = "Error: too many triangles; increase MAXTRIANGLES\n";
    if word(&mut data) != Some(123322) {
        return Err(bad());
    }
    let mut tris = Vec::new();
    let mut count = 0;
    while !data.is_empty() {
        let tag = f32::from_bits(word(&mut data).ok_or_else(bad)?);
        name(&mut data).ok_or_else(bad)?;
        if tag == -99999.0 {
            continue;
        }
        if tag != 99999.0 {
            return Err(bad());
        }
        count = word(&mut data).ok_or_else(bad)? as usize;
        if count == 0 {
            continue;
        }
        if count >= MAX_TRIANGLES - tris.len() {
            return Err(limit.into());
        }
        name(&mut data).ok_or_else(bad)?;
        for _ in 0..count {
            let mut tri = [[0.0; 3]; 3];
            for point in &mut tri {
                // Each Alias point has normal, position, color and two UV floats.
                let (record, rest) = data.split_at_checked(44).ok_or_else(bad)?;
                data = rest;
                let mut pos = &record[12..24];
                for v in point {
                    *v = f32::from_bits(word(&mut pos).unwrap());
                }
            }
            tris.push(tri);
        }
    }
    // The legacy feof loop made one final pass with the last object's count.
    // Each failed read left the preceding record in place for another byte
    // swap. This affects degenerates, vertex order and the average area.
    if count >= MAX_TRIANGLES - tris.len() {
        return Err(limit.into());
    }
    if let Some(mut last) = tris.last().copied() {
        for _ in 0..count {
            if cfg!(target_endian = "little") {
                last = last.map(|point| point.map(|v| f32::from_bits(v.to_bits().swap_bytes())));
            }
            tris.push(last);
        }
    }
    Ok(tris)
}
