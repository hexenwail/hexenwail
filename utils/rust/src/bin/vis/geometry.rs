// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use std::borrow::Cow;

pub const MAX_POINTS: usize = 64;
const EPSILON: f64 = 0.1;
pub type Point = [f64; 3];
pub type Winding<'a> = Cow<'a, [Point]>;

fn add(a: Point, b: Point) -> Point {
    std::array::from_fn(|i| a[i] + b[i])
}

fn sub(a: Point, b: Point) -> Point {
    std::array::from_fn(|i| a[i] - b[i])
}

fn scale(a: Point, k: f64) -> Point {
    a.map(|v| v * k)
}

fn dot(a: Point, b: Point) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn cross(a: Point, b: Point) -> Point {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

#[derive(Clone, Copy)]
pub struct Plane {
    normal: Point,
    dist: f32,
}

impl Plane {
    pub fn from_points(points: &[Point]) -> Self {
        let a = sub(points[0], points[1]);
        let b = sub(points[2], points[1]);
        let mut normal = cross(a, b);
        let length = dot(normal, normal).sqrt();
        if length != 0.0 {
            normal = scale(normal, length.recip());
        }
        Self {
            normal,
            dist: dot(points[0], normal) as f32,
        }
    }

    pub fn flipped(self) -> Self {
        Self {
            normal: self.normal.map(|v| -v),
            dist: -self.dist,
        }
    }

    pub fn parallel(self, other: Self) -> bool {
        sub(self.normal, other.normal).iter().all(|v| v.abs() <= 0.001)
    }

    // VIS uses single-precision distances for classification, but computes
    // intersections below with the original double-precision dot product.
    fn distance(self, point: Point) -> f64 {
        (dot(point, self.normal) as f32 - self.dist) as f64
    }

    pub fn in_front(self, points: &[Point]) -> bool {
        points.iter().any(|&p| self.distance(p) > EPSILON)
    }

    // Retain the front half of a winding. Only a split needs new storage.
    pub fn clip(self, points: &mut Winding<'_>) -> Result<bool, String> {
        let mut distances = [0.0; MAX_POINTS];
        let mut front = false;
        let mut back = false;
        for (&p, dist) in points.iter().zip(&mut distances) {
            *dist = dot(p, self.normal) - f64::from(self.dist);
            front |= *dist > EPSILON;
            back |= *dist < -EPSILON;
        }
        if !front || !back {
            return Ok(front);
        }

        let capacity = points.len() + 4;
        if capacity > MAX_POINTS {
            return Err(format!("NewWinding: {capacity} points"));
        }
        let mut clipped = Vec::with_capacity(capacity);
        for (i, &p) in points.iter().enumerate() {
            let d = distances[i];
            if d >= -EPSILON {
                clipped.push(p);
            }
            let next = (i + 1) % points.len();
            let e = distances[next];
            if (d > EPSILON && e < -EPSILON) || (d < -EPSILON && e > EPSILON) {
                let fraction = d / (d - e);
                let q = points[next];
                clipped.push(std::array::from_fn(|k| match self.normal[k] {
                    1.0 => self.dist as f64,
                    -1.0 => -self.dist as f64,
                    _ => p[k] + fraction * (q[k] - p[k]),
                }));
            }
        }
        if clipped.len() > capacity {
            return Err("ClipWinding: points exceeded estimate".into());
        }
        *points = Cow::Owned(clipped);
        Ok(true)
    }
}

fn sphere(points: &[Point]) -> (Point, f64) {
    let sum = points.iter().copied().fold([0.0; 3], add);
    let center = scale(sum, (points.len() as f64).recip());
    let mut radius_sq = 0.0_f64;
    for &point in points {
        let delta = sub(point, center);
        radius_sq = radius_sq.max(dot(delta, delta));
    }
    (center, radius_sq.sqrt())
}

// Conservative cone test from Gil's VIS optimization. A target behind
// the apex must still go through the full separator tests.
fn sphere_reject(source: &[Point], pass: &[Point], target: &[Point]) -> bool {
    let (cs, rs) = sphere(source);
    let (cp, rp) = sphere(pass);
    if rs + rp < EPSILON {
        return false;
    }
    let apex = add(scale(sub(cp, cs), rs / (rs + rp)), cs);
    let axis = sub(cp, apex);
    let length = dot(axis, axis).sqrt();
    if length < EPSILON {
        return false;
    }
    let direction = scale(axis, length.recip());
    let (ct, rt) = sphere(target);
    let distance = dot(sub(ct, apex), direction);
    if distance < 0.0 {
        return false;
    }
    let h = distance + rt;
    let offset = sub(add(scale(direction, h), apex), ct);
    dot(offset, offset).sqrt() - rt > h * (rp * length.recip())
}

#[derive(Default)]
pub struct SeparatorStats {
    pub tested: usize,
    pub rejected: usize,
}

impl SeparatorStats {
    // Each source edge and pass vertex define a candidate separating plane.
    // Orient it with source behind, then keep the same side as pass unless
    // we are running the test with the two windows exchanged.
    pub fn clip(
        &mut self,
        source: &[Point],
        pass: &[Point],
        target: &mut Winding<'_>,
        flip: bool,
        gil: bool,
    ) -> Result<bool, String> {
        if gil {
            let (a, b) = if flip { (pass, source) } else { (source, pass) };
            if sphere_reject(a, b, target) {
                self.rejected += 1;
                return Ok(false);
            }
        }
        self.tested += 1;
        for (i, &start) in source.iter().enumerate() {
            let next = (i + 1) % source.len();
            let edge = sub(source[next], start);
            'vertex: for (j, &vertex) in pass.iter().enumerate() {
                let normal = cross(edge, sub(vertex, start));
                let length_sq = dot(normal, normal);
                if length_sq < EPSILON {
                    continue;
                }
                let normal = scale(normal, length_sq.sqrt().recip());
                let mut plane = Plane {
                    normal,
                    dist: dot(vertex, normal) as f32,
                };
                let side = source
                    .iter()
                    .enumerate()
                    .filter(|&(k, _)| k != i && k != next)
                    .map(|(_, &point)| plane.distance(point))
                    .find(|d| d.abs() > EPSILON);
                let Some(side) = side else { continue };
                if side > 0.0 {
                    plane = plane.flipped();
                }

                let mut front = false;
                for (k, &point) in pass.iter().enumerate() {
                    if k != j {
                        let d = plane.distance(point);
                        if d < -EPSILON {
                            continue 'vertex;
                        }
                        front |= d > EPSILON;
                    }
                }
                if !front {
                    continue;
                }
                if flip {
                    plane = plane.flipped();
                }
                if !plane.clip(target)? {
                    return Ok(false);
                }
            }
        }
        Ok(true)
    }
}
