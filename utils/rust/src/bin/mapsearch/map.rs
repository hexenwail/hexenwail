// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 uHexen2 developers
// Copyright (C) 2026 Hexenwail contributors.

//! A tolerant reader. Only completed entities are reported; the first
//! malformed token is diagnosed without losing the results preceding it.

use super::{extension, number::number, space, terminated};
use std::array::from_fn;

type Point = [f64; 3];

#[derive(Clone, Copy)]
pub(super) struct Property<'a> {
    pub key: &'a [u8],
    pub value: &'a [u8],
    pub line: usize,
}

#[derive(Clone, Copy, Default)]
pub(super) struct Entity<'a> {
    pub class: &'a [u8],
    pub target: &'a [u8],
    pub origin: Point,
    pub has_origin: bool,
}

impl<'a> Entity<'a> {
    fn read(props: &[Property<'a>], origin: Point, models: Option<&Models>) -> Self {
        let mut entity = Self { origin, ..Self::default() };
        for prop in props {
            if prop.key.eq_ignore_ascii_case(b"classname") {
                entity.class = prop.value;
            } else if prop.key.eq_ignore_ascii_case(b"targetname") {
                entity.target = prop.value;
            } else if prop.key.eq_ignore_ascii_case(b"origin") {
                let mut input = prop.value;
                let complete = entity.origin.iter_mut().all(|coord| {
                    if let Some(n) = number(&mut input) {
                        *coord = n;
                        true
                    } else {
                        false
                    }
                });
                entity.has_origin |= complete;
            }
        }
        if let Some(models) = models {
            if !entity.has_origin {
                entity.origin = models.center(entity.class, props).unwrap_or_default();
            }
        }
        entity
    }
}

fn cross(a: Point, b: Point) -> Point {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

fn dot(a: Point, b: Point) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

struct Plane {
    normal: Point,
    dist: f64,
}

impl Plane {
    fn new([a, b, c]: [Point; 3]) -> Self {
        let normal = cross(from_fn(|i| a[i] - b[i]), from_fn(|i| c[i] - b[i]));
        let length = dot(normal, normal).sqrt();
        if length < 1e-12 {
            return Self { normal: [0.0; 3], dist: 0.0 };
        }
        let normal = normal.map(|n| n * (1.0 / length));
        Self { normal, dist: dot(normal, b) }
    }

    fn intersect(&self, b: &Self, c: &Self) -> Option<Point> {
        let bc = cross(b.normal, c.normal);
        let det = dot(self.normal, bc);
        if det.abs() < 1e-9 {
            return None;
        }
        let ca = cross(c.normal, self.normal);
        let ab = cross(self.normal, b.normal);
        Some(from_fn(|i| (self.dist * bc[i] + b.dist * ca[i] + c.dist * ab[i]) / det))
    }
}

#[derive(Default)]
struct Geometry {
    planes: Vec<Plane>,
    points: [Point; 3],
    used: usize,
    first: Option<Point>,
    bounds: Option<(Point, Point)>,
}

impl Geometry {
    fn point(&mut self, p: Point) {
        self.first.get_or_insert(p);
        self.points[self.used] = p;
        self.used += 1;
        if self.used == 3 {
            self.planes.push(Plane::new(self.points));
            self.used = 0;
        }
    }

    // A plane's three defining points needn't be anywhere near the brush.
    // Grow the entity's bounds only by intersections inside every half-space.
    fn corners(&mut self) -> bool {
        let mut found = false;
        for (i, a) in self.planes.iter().enumerate() {
            for (j, b) in self.planes.iter().enumerate().skip(i + 1) {
                for c in &self.planes[j + 1..] {
                    let Some(p) = a.intersect(b, c) else { continue };
                    if self.planes.iter().any(|f| dot(f.normal, p) - f.dist > 0.01) {
                        continue;
                    }
                    found = true;
                    let (lo, hi) = self.bounds.get_or_insert((p, p));
                    for axis in 0..3 {
                        if p[axis] < lo[axis] {
                            lo[axis] = p[axis];
                        }
                        if p[axis] > hi[axis] {
                            hi[axis] = p[axis];
                        }
                    }
                }
            }
        }
        found
    }

    fn close_brush(&mut self) {
        if self.planes.len() >= 4 && !self.corners() {
            // Some editors use the opposite winding from qbsp.
            for plane in &mut self.planes {
                plane.normal = plane.normal.map(|x| -x);
                plane.dist = -plane.dist;
            }
            self.corners();
        }
        self.planes.clear();
        self.used = 0;
    }

    fn place(&mut self) -> Point {
        let fallback = self.first.take().unwrap_or_default();
        match self.bounds.take() {
            Some((lo, hi)) => from_fn(|i| (lo[i] + hi[i]) * 0.5),
            None => fallback,
        }
    }
}

struct Reader<'a> {
    input: &'a [u8],
    line: usize,
}

impl<'a> Reader<'a> {
    fn peek(&mut self) -> Option<u8> {
        while let Some((&c, rest)) = self.input.split_first() {
            if space(c) {
                self.line += usize::from(c == b'\n');
                self.input = rest;
            } else if self.input.starts_with(b"//") {
                let end = self.input.iter().position(|&x| x == b'\n')?;
                self.input = &self.input[end..];
            } else {
                return Some(c);
            }
        }
        None
    }

    fn quoted(&mut self) -> Option<&'a [u8]> {
        let text = &self.input[1..];
        for (i, &c) in text.iter().enumerate() {
            if c == b'"' {
                self.input = &text[i + 1..];
                return Some(terminated(&text[..i]));
            }
            self.line += usize::from(c == b'\n');
        }
        None
    }

    fn point(&mut self) -> Option<Point> {
        self.input = &self.input[1..];
        let mut p = [0.0; 3];
        for coord in &mut p {
            self.peek()?;
            *coord = number(&mut self.input)?;
        }
        Some(p)
    }

    fn skip_token(&mut self) {
        while let Some((&c, rest)) = self.input.split_first() {
            if space(c) || matches!(c, b'"' | b'{' | b'}') || self.input.starts_with(b"//") {
                break;
            }
            self.input = rest;
        }
    }
}

pub(super) fn scan<'a>(
    data: &'a [u8],
    compiled: bool,
    mut consume: impl FnMut(Entity<'a>, &[Property<'a>]),
) -> Option<Vec<u8>> {
    let (input, models) = if compiled {
        match bsp(data) {
            Ok((text, models)) => (text, Some(models)),
            Err(err) => return Some(err.into_bytes()),
        }
    } else {
        (data, None)
    };
    let mut reader = Reader { input, line: 1 };
    let mut geometry = Geometry::default();
    let mut props = Vec::new();
    let mut depth = 0;
    let mut warning = None;
    while let Some(c) = reader.peek() {
        let line = reader.line;
        match c {
            b'{' => {
                reader.input = &reader.input[1..];
                depth += 1;
            }
            b'}' => {
                reader.input = &reader.input[1..];
                if depth == 0 {
                    warning.get_or_insert_with(|| format!("stray }} on line {line}").into_bytes());
                    continue;
                }
                depth -= 1;
                if depth == 1 {
                    geometry.close_brush();
                } else if depth == 0 {
                    let entity = Entity::read(&props, geometry.place(), models.as_ref());
                    consume(entity, &props);
                    props.clear();
                }
            }
            b'"' => {
                let Some(key) = reader.quoted() else {
                    warning.get_or_insert_with(|| format!("unterminated string on line {line}").into_bytes());
                    break;
                };
                if depth != 1 {
                    continue;
                }
                if reader.peek() != Some(b'"') {
                    warning.get_or_insert_with(|| {
                        [b"key \"", key, format!("\" on line {line} has no value").as_bytes()].concat()
                    });
                    continue;
                }
                let Some(value) = reader.quoted() else {
                    warning.get_or_insert_with(|| {
                        format!("unterminated string on line {}", reader.line).into_bytes()
                    });
                    break;
                };
                props.push(Property { key, value, line });
            }
            b'(' if depth == 2 => {
                if let Some(point) = reader.point() {
                    geometry.point(point);
                } else {
                    warning.get_or_insert_with(|| {
                        format!("malformed brush plane on line {}", reader.line).into_bytes()
                    });
                }
            }
            _ => reader.skip_token(),
        }
    }
    if depth > 0 {
        warning.get_or_insert_with(|| b"unexpected end of file inside an entity".to_vec());
    }
    if models.is_some_and(|m| m.stride == 0) {
        warning.get_or_insert_with(|| b"models lump unreadable; brush entities are placed at 0 0 0".to_vec());
    }
    warning
}

// MapSearch also reads Quake and BSP2RMQ files, including maps in a PAK.
// Only validate the directory and inspect the two relevant lumps in place;
// requiring a full Hexen II BSP would reject searchable maps.
fn word(data: &[u8], pos: usize) -> i32 {
    i32::from_le_bytes(data[pos..pos + 4].try_into().unwrap())
}

fn range<'a>(file: &'a [u8], entry: &[u8]) -> Option<&'a [u8]> {
    let start = usize::try_from(word(entry, 0)).ok()?;
    let size = usize::try_from(word(entry, 4)).ok()?;
    file.get(start..start.checked_add(size)?)
}

fn bounds(record: &[u8], axis: usize) -> (f32, f32) {
    let float = |at| f32::from_bits(word(record, at) as u32);
    (float(4 * axis), float(12 + 4 * axis))
}

struct Models<'a> {
    data: &'a [u8],
    stride: usize,
}

impl Models<'_> {
    fn plausible(data: &[u8], stride: usize) -> bool {
        !data.is_empty() && data.len() % stride == 0 && data.chunks_exact(stride).all(|record| {
            word(record, stride - 8) >= 0 && word(record, stride - 4) >= 0 && (0..3).all(|i| {
                let (lo, hi) = bounds(record, i);
                lo <= hi + 0.01 && lo.abs() <= 1e6 && hi.abs() <= 1e6
            })
        })
    }

    fn center(&self, class: &[u8], props: &[Property]) -> Option<Point> {
        if self.stride == 0 {
            return None;
        }
        let index = if class.eq_ignore_ascii_case(b"worldspawn") {
            0
        } else {
            let prop = props.iter().find(|p| {
                p.key.eq_ignore_ascii_case(b"model") && p.value.starts_with(b"*")
            })?;
            let text = std::str::from_utf8(&prop.value[1..]).ok()?;
            let n = text.trim_start_matches(|c: char| c.is_ascii() && space(c as u8)).parse::<i64>().ok()?;
            if n < 0 { return None; }
            (n as i32) as usize
        };
        let record = self.data.chunks_exact(self.stride).nth(index)?;
        Some(from_fn(|i| {
            let (lo, hi) = bounds(record, i);
            f64::from(lo + hi) * 0.5
        }))
    }
}

fn bsp(data: &[u8]) -> Result<(&[u8], Models<'_>), String> {
    let directory = data.get(4..124).ok_or("too short to be a BSP")?;
    let version = word(data, 0);
    if version != 29 && !matches!(&data[..4], b"BSP2" | b"2PSB") {
        return Err(format!("not a Quake or Hexen II BSP (version {version})"));
    }
    let mut entities = &[][..];
    let mut models = &[][..];
    for (i, entry) in directory.chunks_exact(8).enumerate() {
        let lump = range(data, entry).ok_or_else(|| format!("lump {i} lies outside the file"))?;
        match i {
            0 => entities = terminated(lump),
            14 => models = lump,
            _ => (),
        }
    }
    let stride = [80, 64].into_iter().find(|&s| Models::plausible(models, s)).unwrap_or(0);
    Ok((entities, Models { data: models, stride }))
}

pub(super) fn pak(data: &[u8]) -> Result<impl Iterator<Item = (&[u8], &[u8])>, &'static str> {
    if data.len() < 12 || !data.starts_with(b"PACK") {
        return Err("not a pak file");
    }
    let directory = range(data, &data[4..]).filter(|dir| dir.len() % 64 == 0)
        .ok_or("pak directory lies outside the file")?;
    Ok(directory.chunks_exact(64).filter_map(move |entry| {
        let name = terminated(&entry[..56]);
        if !name.get(..5)?.eq_ignore_ascii_case(b"maps/") || !extension(name, b".bsp") {
            return None;
        }
        Some((name, range(data, &entry[56..])?))
    }))
}
