// SPDX-License-Identifier: GPL-2.0-or-later
// Alias model disk formats from common/genmodel.h and utils/genmodel/genmodel.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::model::{length, Bounds, Frame, Model, Package, Skin, TexCoord, Triangle, Vertex};
use super::{normals::NORMALS, stem, Point, Result, MAX_FRAMES, MAX_SKINS, MAX_TRIANGLES, MAX_VERTS};
use hexen_tools::open_error;
use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Seek, Write};

const IDPO: &[u8; 8] = b"IDPO\x06\0\0\0";
const RAPO: &[u8; 8] = b"RAPO\x32\0\0\0";
const ON_SEAM: i32 = 0x20;
const READ_ERROR: &str = "File read failure";
const WRITE_ERROR: &str = "File write failure";

struct Input(BufReader<File>);

impl Input {
    fn bytes<const N: usize>(&mut self) -> Result<[u8; N]> {
        let mut data = [0; N];
        self.0.read_exact(&mut data).map_err(|_| READ_ERROR)?;
        Ok(data)
    }

    fn int(&mut self) -> Result<i32> {
        Ok(i32::from_le_bytes(self.bytes()?))
    }

    fn count(&mut self, max: usize) -> Result<usize> {
        let count = self.int()? as usize;
        if count > max {
            return Err(READ_ERROR.into());
        }
        Ok(count)
    }

    fn float(&mut self) -> Result<f32> {
        Ok(f32::from_le_bytes(self.bytes()?))
    }

    fn point(&mut self) -> Result<Point> {
        Ok([self.float()?, self.float()?, self.float()?])
    }

    fn skin(&mut self, size: usize, interval: f32) -> Result<Skin> {
        let mut pixels = Vec::new();
        self.0.by_ref().take(size as u64).read_to_end(&mut pixels).map_err(|_| READ_ERROR)?;
        if pixels.len() != size {
            return Err(READ_ERROR.into());
        }
        Ok(Skin { interval, pixels })
    }
}

impl Model {
    pub fn read(path: &str) -> Result<Self> {
        let file = File::open(path).map_err(|_| format!("Could not open model {path}\n"))?;
        let mut input = Input(BufReader::new(file));
        let id = input.bytes::<8>()?;
        if &id != IDPO {
            // A short header is a read failure even if its magic is wrong.
            input.bytes::<76>()?;
            return Err(format!("Invalid model version for file {path}\n"));
        }
        let scale = input.point()?;
        let origin = input.point()?;
        let radius = input.float()?;
        let eye = input.point()?;
        let skins = input.count(MAX_SKINS)?;
        let width = input.count(i32::MAX as usize)?;
        let height = input.count(i32::MAX as usize)?;
        let verts = input.count(MAX_VERTS)?;
        let triangles = input.count(MAX_TRIANGLES)?;
        let frames = input.count(MAX_FRAMES)?;
        let sync = input.int()?;
        let flags = input.int()?;
        let size = input.float()?;
        let mut model = Self {
            scale, origin, radius, eye, dimensions: [width, height], sync, flags, size,
            ..Self::default()
        };
        let pixels = width.checked_mul(height).filter(|&s| s <= i32::MAX as usize).ok_or(READ_ERROR)?;
        for _ in 0..skins {
            let skin = if input.int()? == 0 {
                Package::Single(input.skin(pixels, 0.1)?)
            } else {
                let n = input.count(MAX_SKINS)?;
                let mut intervals = Vec::with_capacity(n);
                let mut previous = 0.0;
                for _ in 0..n {
                    let time = input.float()?;
                    intervals.push(time - previous);
                    previous = time;
                }
                let mut group = Vec::with_capacity(n);
                for interval in intervals {
                    group.push(input.skin(pixels, interval)?);
                }
                Package::Group(group)
            };
            model.skins.push(skin);
        }
        model.st.reserve(verts);
        for _ in 0..verts {
            model.st.push(TexCoord {
                sides: if input.int()? == ON_SEAM { 3 } else { 0 },
                s: input.int()?,
                t: input.int()?,
            });
        }
        model.triangles.reserve(triangles);
        for _ in 0..triangles {
            let front = input.int()?;
            let vertices = [input.int()? as usize, input.int()? as usize, input.int()? as usize];
            if vertices.iter().any(|&i| i >= verts) {
                return Err(READ_ERROR.into());
            }
            model.triangles.push(Triangle { front, vertices, texcoords: vertices, degenerate: false });
        }
        model.frames.reserve(frames);
        for _ in 0..frames {
            if input.int()? != 0 {
                return Err("group frames not implemented".into());
            }
            input.bytes::<8>()?; // Discard the old bounding box; recompute on write.
            let name = input.bytes()?;
            let mut vertices = Vec::with_capacity(verts);
            for _ in 0..verts {
                let packed = input.bytes::<4>()?;
                let pos = std::array::from_fn(|i| {
                    let x = f32::from(packed[i]) * scale[i] + origin[i];
                    (f64::from(x) + 0.001) as f32
                });
                vertices.push(Vertex { pos, normal: packed[3] });
            }
            model.frames.push(Package::Single(Frame { name, interval: 0.1, vertices }));
        }
        model.original_size = input.0.stream_position().map_err(|_| READ_ERROR)?;
        Ok(model)
    }
}

struct Output(BufWriter<File>);

impl Output {
    fn bytes(&mut self, data: &[u8]) -> Result<()> {
        self.0.write_all(data).map_err(|_| WRITE_ERROR.into())
    }

    fn int(&mut self, value: i32) -> Result<()> {
        self.bytes(&value.to_le_bytes())
    }

    fn float(&mut self, value: f32) -> Result<()> {
        self.bytes(&value.to_le_bytes())
    }

    fn point(&mut self, point: Point) -> Result<()> {
        for x in point {
            self.float(x)?;
        }
        Ok(())
    }

    fn package<T>(&mut self, package: &Package<T>) -> Result<()> {
        match package {
            Package::Single(_) => self.int(0),
            Package::Group(items) => {
                self.int(1)?;
                self.int(items.len() as i32)
            }
        }
    }

    fn intervals(&mut self, intervals: impl Iterator<Item = f32>) -> Result<()> {
        let mut time = 0.0;
        for interval in intervals {
            time += interval;
            self.float(time)?;
        }
        Ok(())
    }
}

// The fourth byte of each bound is an unused lightnormalindex.
struct BoxBytes([u8; 8]);

impl BoxBytes {
    fn new() -> Self {
        Self([255, 255, 255, 0, 0, 0, 0, 0])
    }

    fn add(&mut self, point: [u8; 3]) {
        for (i, x) in point.into_iter().enumerate() {
            self.0[i] = self.0[i].min(x);
            self.0[i + 4] = self.0[i + 4].max(x);
        }
    }
}

impl Model {
    fn set_bounds(&mut self, bounds: Bounds) {
        let mut dist = [0.0; 3];
        for (i, d) in dist.iter_mut().enumerate() {
            let (min, max) = (bounds.min[i], bounds.max[i]);
            println!("framesmins[{i}]: {min:.6}, framesmaxs[{i}]: {max:.6}");
            *d = min.abs().max(max.abs());
            self.scale[i] = (f64::from(max - min) / 255.9) as f32;
            self.origin[i] = min;
        }
        self.radius = length(dist) as f32;
    }

    fn write_mesh(&self, out: &mut Output, optimize: bool) -> Result<()> {
        for skin in &self.skins {
            out.package(skin)?;
            if let Package::Group(group) = skin {
                out.intervals(group.iter().map(|s| s.interval))?;
            }
            for item in skin.items() {
                out.bytes(&item.pixels)?;
            }
        }
        for st in &self.st {
            out.int(if st.sides == 3 { ON_SEAM } else { 0 })?;
            out.int(st.s)?;
            out.int(st.t)?;
        }
        for t in self.triangles.iter().filter(|t| !t.degenerate) {
            out.int(t.front)?;
            if optimize {
                for index in t.vertices.into_iter().chain(t.texcoords) {
                    out.bytes(&(index as u16).to_le_bytes())?;
                }
            } else {
                for index in t.vertices {
                    out.int(index as i32)?;
                }
            }
        }
        Ok(())
    }

    fn write_frames(&self, out: &mut Output) -> Result<usize> {
        let mut count = 0;
        let mut data = Vec::new();
        for package in &self.frames {
            out.package(package)?;
            let mut group_bounds = BoxBytes::new();
            // Buffer one package so the group bounds can precede the frames
            // without quantizing the same coordinates a second time.
            data.clear();
            for frame in package.items() {
                let mut bounds = BoxBytes::new();
                let start = data.len();
                data.extend_from_slice(&bounds.0);
                data.extend_from_slice(&frame.name);
                for vertex in &frame.vertices {
                    if usize::from(vertex.normal) > NORMALS.len() {
                        return Err(format!("invalid lightnormalindex {}\n", vertex.normal));
                    }
                    let point = std::array::from_fn(|i| {
                        if self.scale[i] == 0.0 {
                            return 0;
                        }
                        ((vertex.pos[i] - self.origin[i]) / self.scale[i]) as i32 as u8
                    });
                    bounds.add(point);
                    data.extend_from_slice(&point);
                    data.push(vertex.normal);
                }
                data[start..start + 8].copy_from_slice(&bounds.0);
                if let Package::Group(_) = package {
                    for i in 0..3 {
                        group_bounds.0[i] = group_bounds.0[i].min(bounds.0[i]);
                        group_bounds.0[i + 4] = group_bounds.0[i + 4].max(bounds.0[i + 4]);
                    }
                }
                count += 1;
            }
            if let Package::Group(group) = package {
                count += 1;
                out.bytes(&group_bounds.0)?;
                out.intervals(group.iter().map(|f| f.interval))?;
            }
            out.bytes(&data)?;
        }
        Ok(count)
    }

    pub fn write(mut self, name: &str, optimize: bool, bounds: Option<Bounds>) -> Result<()> {
        if self.frames.is_empty() {
            println!("no frames grabbed, no file generated");
            return Ok(());
        }
        if self.skins.is_empty() {
            return Err("frames with no skins\n".into());
        }
        if optimize {
            self.optimize();
        }
        let path = format!("{}.mdl", stem(name));
        println!("---------------------\nwriting {path}:");
        let file = File::create(&path).map_err(|e| open_error(&path, &e))?;
        let mut out = Output(BufWriter::new(file));
        if let Some(bounds) = bounds {
            self.set_bounds(bounds);
        }
        let numverts = self.frames[0].items()[0].vertices.len();
        let degenerate = self.triangles.iter().filter(|t| t.degenerate).count();
        let triangles = self.triangles.len() - degenerate;
        out.bytes(if optimize { RAPO } else { IDPO })?;
        out.point(self.scale)?;
        out.point(self.origin)?;
        out.float(self.radius)?;
        out.point(self.eye)?;
        out.int(self.skins.len() as i32)?;
        out.int(self.dimensions[0] as i32)?;
        out.int(self.dimensions[1] as i32)?;
        out.int(numverts as i32)?;
        out.int(triangles as i32)?;
        out.int(self.frames.len() as i32)?;
        out.int(self.sync)?;
        out.int(self.flags)?;
        out.float(self.size)?;
        if optimize {
            out.int(self.st.len() as i32)?;
        }
        self.write_mesh(&mut out, optimize)?;
        let count = self.write_frames(&mut out)?;
        out.0.flush().map_err(|_| WRITE_ERROR)?;
        let size = out.0.stream_position().map_err(|_| WRITE_ERROR)?;
        println!("{:4} frame(s)", self.frames.len());
        println!("{count:4} ungrouped frame(s), including group headers");
        println!("{:4} skin(s)", self.skins.len());
        println!("{degenerate:4} degenerate triangles(s) removed");
        println!("{triangles:4} triangles emitted");
        println!("pixels per triangle {:.6}", self.size);
        println!("{numverts:4} numverts");
        if self.original_size != 0 {
            println!("file size: {size} (Saved {})", self.original_size as i64 - size as i64);
        } else {
            println!("file size: {size}");
        }
        println!("---------------------");
        Ok(())
    }
}
