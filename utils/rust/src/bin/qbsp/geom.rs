// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::Result;
use std::array::from_fn;

pub const ON: f64 = 0.01;
pub const EQUAL: f64 = 0.001;
pub const ANGLE: f64 = 0.00001;
pub const MAX_EDGES: usize = 32;
pub const MAX_PLANES: usize = 16384;
pub const EMPTY: i32 = -1;
pub const SOLID: i32 = -2;
pub const WATER: i32 = -3;
pub const SLIME: i32 = -4;
pub const LAVA: i32 = -5;
pub const SKY: i32 = -6;

pub type V = [f64; 3];
pub type Winding = Vec<V>;

pub fn add(a: V, b: V) -> V {
    from_fn(|i| a[i] + b[i])
}

pub fn sub(a: V, b: V) -> V {
    from_fn(|i| a[i] - b[i])
}

pub fn scale(a: V, s: f64) -> V {
    a.map(|x| x * s)
}

pub fn dot(a: V, b: V) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

pub fn cross(a: V, b: V) -> V {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

pub fn length(a: V) -> f64 {
    dot(a, a).sqrt()
}

pub fn unit(a: V) -> V {
    let [x, y, z] = a;
    let len = (x * x + (y * y + z * z)).sqrt();
    // Axial components must remain exactly +/-1 for the BSP heuristics.
    if len == 0.0 {
        a
    } else {
        a.map(|x| x / len)
    }
}

pub fn equal(a: V, b: V) -> bool {
    (0..3).all(|i| (a[i] - b[i]).abs() <= EQUAL)
}

pub fn snap(x: f64) -> f64 {
    let rounded = (x + 0.49).floor();
    if (x - rounded).abs() < EQUAL {
        rounded
    } else {
        x
    }
}

pub fn axis(i: usize, sign: f64) -> V {
    let mut v = [0.0; 3];
    v[i] = sign;
    v
}

pub fn major(v: V) -> usize {
    let [x, y, z] = v.map(f64::abs);
    if x >= y && x >= z {
        0
    } else if y >= z {
        1
    } else {
        2
    }
}

pub fn edges(w: &[V]) -> impl Iterator<Item = (V, V)> + '_ {
    w.iter().copied().zip(w.iter().copied().cycle().skip(1))
}

#[derive(Clone, Copy, Debug)]
pub struct Bounds {
    pub min: V,
    pub max: V,
}

impl Default for Bounds {
    fn default() -> Self {
        Self {
            min: [99999.0; 3],
            max: [-99999.0; 3],
        }
    }
}

impl Bounds {
    pub fn include(&mut self, p: V) {
        for (i, x) in p.into_iter().enumerate() {
            self.min[i] = self.min[i].min(x);
            self.max[i] = self.max[i].max(x);
        }
    }

    pub fn intersects(self, other: Self) -> bool {
        (0..3).all(|i| self.min[i] <= other.max[i] && self.max[i] >= other.min[i])
    }

    pub fn padded(self) -> Self {
        Self {
            min: sub(self.min, [24.0; 3]),
            max: add(self.max, [24.0; 3]),
        }
    }
}

#[derive(Clone, Copy, Debug)]
pub struct Cut {
    pub normal: V,
    pub dist: f64,
}

impl Cut {
    pub fn flip(self) -> Self {
        Self {
            normal: self.normal.map(|x| -x),
            dist: -self.dist,
        }
    }

    pub fn distance(self, p: V) -> f64 {
        // Preserve release QBSP's grouping: last-bit differences in clipped
        // vertices can change a tie between two candidate BSP partitions.
        let [x, y, z] = self.normal;
        (p[0] * x + p[1] * y) + (p[2] * z - self.dist)
    }

    pub fn kind(self) -> usize {
        self.normal
            .iter()
            .position(|&x| x == 1.0)
            .unwrap_or_else(|| major(self.normal) + 3)
    }

    pub fn intern(mut self, planes: &mut Vec<Self>) -> Result<(usize, usize)> {
        if (length(self.normal) - 1.0).abs() > ANGLE {
            return Err("FindPlane: normalization error".into());
        }
        // Positive axial planes are canonical. Preserve the sign bits of the
        // other components, including zeroes, in the disk representation.
        let original = self.normal;
        if let Some(a) = self.normal.iter().position(|&x| x == -1.0) {
            self.normal[a] = 1.0;
            self.dist = -self.dist;
        } else if self.normal[major(self.normal)] < 0.0 {
            self = self.flip();
        }
        let side = usize::from(dot(self.normal, original) <= 0.0);
        if let Some(i) = planes.iter().position(|p| {
            (p.dist - self.dist).abs() < ON && dot(p.normal, self.normal) > 1.0 - ANGLE
        }) {
            return Ok((i, side));
        }
        if planes.len() == MAX_PLANES {
            return Err("numbrushplanes == MAX_MAP_PLANES".into());
        }
        planes.push(self);
        Ok((planes.len() - 1, side))
    }

    pub fn base(self) -> Winding {
        let up = axis(if major(self.normal) == 2 { 0 } else { 2 }, 1.0);
        let up = unit(sub(up, scale(self.normal, dot(up, self.normal))));
        let org = scale(self.normal, self.dist);
        let right = scale(cross(up, self.normal), 8192.0);
        let up = scale(up, 8192.0);
        let left = sub(org, right);
        let right = add(org, right);
        vec![add(left, up), add(right, up), sub(right, up), sub(left, up)]
    }

    pub fn clip(self, w: Winding, keep_on: bool) -> Result<Winding> {
        let [front, _] = self.divide(w, false, keep_on)?;
        Ok(front)
    }

    // Points on the cut go to both fragments. A wholly coplanar winding
    // goes to the back, except when clipping a portal to its boundaries.
    pub fn divide(self, w: Winding, keep_back: bool, keep_on: bool) -> Result<[Winding; 2]> {
        let mut d = [0.0; 64];
        let mut front = false;
        let mut back = false;
        for (i, &v) in w.iter().enumerate() {
            d[i] = self.distance(v);
            front |= d[i] > ON;
            back |= d[i] < -ON;
        }
        if !front && (!keep_on || back) {
            return Ok([Vec::new(), w]);
        }
        if !back {
            return Ok([w, Vec::new()]);
        }
        let cap = w.len() + 4;
        if cap > 64 {
            return Err(format!("NewWinding: {cap} points"));
        }
        let mut a = Vec::with_capacity(cap);
        let mut b = Vec::with_capacity(if keep_back { cap } else { 0 });
        for (i, &p) in w.iter().enumerate() {
            if d[i] >= -ON {
                a.push(p);
            }
            if keep_back && d[i] <= ON {
                b.push(p);
            }
            let j = (i + 1) % w.len();
            if (d[i] > ON && d[j] < -ON) || (d[i] < -ON && d[j] > ON) {
                let t = d[i] / (d[i] - d[j]);
                let mid = from_fn(|k| match self.normal[k] {
                    1.0 => self.dist,
                    -1.0 => -self.dist,
                    _ => p[k] + t * (w[j][k] - p[k]),
                });
                a.push(mid);
                if keep_back {
                    b.push(mid);
                }
            }
        }
        if a.len() > cap || b.len() > cap {
            let func = if keep_back {
                "DivideWinding"
            } else {
                "ClipWinding"
            };
            return Err(format!("{func}: points exceeded estimate"));
        }
        Ok([a, b])
    }
}

#[derive(Clone)]
pub struct Polygon {
    pub plane: usize,
    pub side: usize,
    pub tex: usize,
    pub contents: [i32; 2],
    pub points: Winding,
    // A partition fragment refers to its original node face. Once the
    // tree is complete this field links any extra T-junction fragments.
    pub original: Option<usize>,
}

impl Polygon {
    pub fn split(self, cut: Cut) -> Result<[Option<Self>; 2]> {
        let parts = cut.divide(self.points, true, false)?;
        if parts.iter().any(|p| p.len() > MAX_EDGES) {
            return Err("SplitFace: numpoints > MAXEDGES".into());
        }
        Ok(parts.map(|points| (!points.is_empty()).then_some(Self { points, ..self })))
    }
}
