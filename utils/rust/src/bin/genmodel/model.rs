// SPDX-License-Identifier: GPL-2.0-or-later
// Base mesh, animation and vertex optimization from utils/genmodel/genmodel.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{normals::NORMALS, Point, Result, MAX_FRAMES, MAX_SKINS, MAX_VERTS};
use std::collections::HashMap;

pub(super) enum Package<T> {
    Single(T),
    Group(Vec<T>),
}

impl<T> Package<T> {
    pub fn items(&self) -> &[T] {
        match self {
            Self::Single(t) => std::slice::from_ref(t),
            Self::Group(group) => group,
        }
    }

    fn items_mut(&mut self) -> &mut [T] {
        match self {
            Self::Single(t) => std::slice::from_mut(t),
            Self::Group(group) => group,
        }
    }
}

pub(super) struct Skin {
    pub interval: f32,
    pub pixels: Vec<u8>,
}

#[derive(Default)]
pub(super) struct TexCoord {
    pub sides: u8,
    pub s: i32,
    pub t: i32,
}

pub(super) struct Triangle {
    pub front: i32,
    pub vertices: [usize; 3],
    pub texcoords: [usize; 3],
    pub degenerate: bool,
}

#[derive(Default, Clone, Copy)]
pub(super) struct Vertex {
    pub pos: Point,
    pub normal: u8,
}

pub(super) struct Frame {
    pub name: [u8; 16],
    pub interval: f32,
    pub vertices: Vec<Vertex>,
}

#[derive(Default)]
pub(super) struct Model {
    pub scale: Point,
    pub origin: Point,
    pub radius: f32,
    pub eye: Point,
    pub dimensions: [usize; 2],
    pub sync: i32,
    pub flags: i32,
    pub size: f32,
    pub skins: Vec<Package<Skin>>,
    pub st: Vec<TexCoord>,
    pub triangles: Vec<Triangle>,
    pub frames: Vec<Package<Frame>>,
    pub original_size: u64,
}

impl Model {
    pub fn optimize(&mut self) {
        print!("Optimizing vertices...");
        let n = self.st.len();
        let mut unique = vec![false; n];
        let mut replacement = vec![0; n];
        let mut first = HashMap::with_capacity(n);
        for frame in self.frames.iter().flat_map(Package::items) {
            // Keep a vertex if it was the first at its position in ANY frame.
            // For the others use the earliest match in the last frame.
            first.clear();
            for (i, vertex) in frame.vertices.iter().enumerate() {
                let key = vertex.pos.map(|x| if x == 0.0 { 0 } else { x.to_bits() });
                let index = *first.entry(key).or_insert(i);
                unique[i] |= i == index;
                replacement[i] = index;
            }
        }
        let mut count = 0;
        for (i, used) in unique.into_iter().enumerate() {
            if used {
                replacement[i] = count;
                count += 1;
            } else {
                replacement[i] = replacement[replacement[i]];
            }
        }
        println!("Reduced by {}", n - count);
        if count == n {
            return;
        }
        for frame in self.frames.iter_mut().flat_map(Package::items_mut) {
            // A merged vertex inherits the last duplicate's light normal.
            for (i, &dest) in replacement.iter().enumerate() {
                frame.vertices[dest] = frame.vertices[i];
            }
            frame.vertices.truncate(count);
        }
        for tri in &mut self.triangles {
            tri.vertices = tri.vertices.map(|v| replacement[v]);
        }
    }
}

#[derive(Default)]
pub(super) struct Bounds {
    pub min: Point,
    pub max: Point,
}

impl Bounds {
    fn add(&mut self, point: Point) {
        for (i, x) in point.into_iter().enumerate() {
            self.min[i] = self.min[i].min(x);
            self.max[i] = self.max[i].max(x);
        }
    }
}

pub(super) struct Build {
    pub model: Model,
    pub cd_set: bool,
    pub adjust: Point,
    pub scale: f32,
    pub page_scale: [i32; 2],
    base_points: Vec<Point>,
    bounds: Bounds,
    frame_count: usize,
    labels: Vec<[u8; 16]>,
    skin_count: usize,
    area: Option<f32>,
}

impl Default for Build {
    fn default() -> Self {
        Self {
            model: Model { sync: 1, ..Model::default() },
            cd_set: false,
            adjust: [0.0; 3],
            scale: 1.0,
            page_scale: [0; 2],
            base_points: Vec::new(),
            // All animation bounds include the origin, unlike the base mesh.
            bounds: Bounds::default(),
            frame_count: 0,
            labels: Vec::new(),
            skin_count: 0,
            area: None,
        }
    }
}

fn same(a: Point, b: Point) -> bool {
    (0..3).all(|i| f64::from((a[i] - b[i]).abs()) <= 0.001)
}

fn subtract(a: Point, b: Point) -> Point {
    std::array::from_fn(|i| a[i] - b[i])
}

fn cross(a: Point, b: Point) -> Point {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

pub(super) fn length([x, y, z]: Point) -> f64 {
    f64::from(x * x + y * y + z * z).sqrt()
}

fn normalize(v: Point) -> Point {
    let len = length(v);
    if len == 0.0 { v } else { v.map(|x| (f64::from(x) / len) as f32) }
}

fn normal_index(normal: Point) -> u8 {
    let [x, y, z] = normalize(normal).map(f64::from);
    let mut best = f32::NEG_INFINITY;
    let mut index = 0;
    for (i, &[a, b, c]) in NORMALS.iter().enumerate() {
        let dot = (a * x + b * y + c * z) as f32;
        if dot > best {
            best = dot;
            index = i as u8;
        }
    }
    index
}

impl Build {
    pub fn count_skin(&mut self) -> Result<()> {
        self.skin_count += 1;
        if self.skin_count > MAX_SKINS {
            return Err("Too many skins; increase MAXSKINS".into());
        }
        Ok(())
    }

    pub fn count_frame(&mut self) -> Result<()> {
        self.frame_count += 1;
        if self.frame_count >= MAX_FRAMES {
            return Err("Too many frames; increase MAXFRAMES".into());
        }
        Ok(())
    }

    pub fn base(&mut self, tris: &[[Point; 3]]) -> Result<()> {
        println!("Number of triangles (including degenerate triangles): {}", tris.len());
        let points = &mut self.base_points;
        self.model.triangles.clear();
        for &[a, b, c] in tris {
            let mut vertices = [0; 3];
            for (index, p) in vertices.iter_mut().zip([a, b, c]) {
                *index = if let Some(i) = points.iter().position(|&v| same(p, v)) {
                    i
                } else {
                    if points.len() == MAX_VERTS {
                        return Err("Too many vertices; increase MAXVERTS".into());
                    }
                    points.push(p);
                    points.len() - 1
                };
            }
            self.model.triangles.push(Triangle {
                front: 0,
                vertices,
                texcoords: vertices,
                degenerate: same(a, b) || same(b, c) || same(c, a),
            });
        }
        println!("Number of vertices: {}", points.len());
        let [sw, sh] = self.page_scale;
        println!("Extracted scaling info: width {sw}, height {sh}");
        let mut bounds = Bounds { min: [9999999.0; 3], max: [-9999999.0; 3] };
        for &point in points.iter() {
            bounds.add(point);
        }
        let mins = bounds.min.map(f32::floor);
        let maxs = bounds.max.map(f32::ceil);
        let width = maxs[0] - mins[0];
        let height = maxs[2] - mins[2];
        println!("width: {}  height: {}", width as i32, height as i32);
        let scw = (f64::from(sw) * 0.48) as f32;
        let sch = (f64::from(sh) * 0.96) as f32;
        let mut scale = scw / width;
        if height * scale >= sch {
            scale = sch / height;
        }
        let iwidth = (width * scale).ceil() as i32 + 4;
        let iheight = (height * scale).ceil() as i32 + 4;
        println!("scale: {scale:.6}");
        println!("iwidth: {iwidth}  iheight: {iheight}");
        self.model.st.clear();
        self.model.st.resize_with(points.len(), TexCoord::default);
        for tri in &mut self.model.triangles {
            let [a, b, c] = tri.vertices.map(|v| points[v]);
            let normal = cross(subtract(a, b), subtract(c, b));
            let back = normal[1] > 0.0;
            tri.front = i32::from(!back);
            let offset = if back { iwidth + 2 } else { 2 } as f32;
            for &v in &tri.vertices {
                let st = &mut self.model.st[v];
                st.sides |= if back { 2 } else { 1 };
                // The seam uses the front S coordinate even on a back face.
                if !back || st.sides & 1 == 0 {
                    let round = |x: f32| (f64::from(x) + 0.49).floor() as i32;
                    st.s = round((points[v][0] - mins[0]) * scale + offset);
                    st.t = round((maxs[2] - points[v][2]) * scale + 2.0);
                }
            }
        }
        let unpadded = iwidth * 2;
        let padded = (unpadded + 3) & !3;
        self.model.dimensions = [padded as usize, iheight as usize];
        println!("skin width: {padded} (unpadded width {unpadded})  skin height: {iheight}");
        Ok(())
    }

    pub fn frame(&mut self, name: &str, tris: &[[Point; 3]], interval: f32) -> Result<Frame> {
        let mut vertices = vec![Vertex::default(); self.base_points.len()];
        let mut normals = vec![([0.0; 3], 0usize); vertices.len()];
        let mut area = 0.0_f32;
        for (face, &points) in self.model.triangles.iter().zip(tris) {
            if face.degenerate {
                continue;
            }
            let u = subtract(points[0], points[1]);
            let v = subtract(points[2], points[1]);
            if self.area.is_none() {
                let scale = |x| x * self.scale;
                let normal = cross(u.map(scale), v.map(scale));
                area = (f64::from(area) + length(normal) * 0.5) as f32;
            }
            let [nx, ny, nz] = normalize(cross(u, v));
            for (&index, [x, y, z]) in face.vertices.iter().zip(points) {
                let pos = std::array::from_fn(|i| [-y, x, z][i] * self.scale + self.adjust[i]);
                vertices[index].pos = pos;
                self.bounds.add(pos);
                let (sum, count) = &mut normals[index];
                for (s, x) in sum.iter_mut().zip([-ny, nx, nz]) {
                    *s += x;
                }
                *count += 1;
            }
        }
        self.area.get_or_insert(area);
        for (vertex, (sum, count)) in vertices.iter_mut().zip(normals) {
            if count == 0 {
                return Err("Vertex with no non-degenerate triangles attached".into());
            }
            vertex.normal = normal_index(sum.map(|x| x / count as f32));
        }
        // Label slots survive $modelname: only the name and terminator are
        // replaced, but all sixteen bytes go to disk.
        if self.labels.len() <= self.frame_count {
            self.labels.resize(self.frame_count + 1, [0; 16]);
        }
        let label = &mut self.labels[self.frame_count];
        let n = name.len().min(15);
        label[..n].copy_from_slice(&name.as_bytes()[..n]);
        label[n] = 0;
        Ok(Frame { name: *label, interval, vertices })
    }

    pub fn write(&mut self, name: &str, optimize: bool) -> Result<()> {
        let model = &mut self.model;
        model.size = self.area.unwrap_or_default() / model.triangles.len() as f32;
        for (eye, offset) in model.eye.iter_mut().zip(self.adjust) {
            *eye += offset;
        }
        let labels = std::mem::take(&mut self.labels);
        let build = std::mem::replace(self, Self { labels, ..Self::default() });
        build.model.write(name, optimize, Some(build.bounds))
    }
}
