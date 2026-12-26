// SPDX-License-Identifier: GPL-2.0-or-later
// From light/ltface.c and jsh2color/ltface.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Modifications by Kevin Shanahan, 1999-2000
// Copyright (C) 2026 Hexenwail contributors.

use crate::trace::{dot, normalize, sub, Trace, Vec3};
use hexen_tools::bsp::{Bsp, Face, TexInfo};
use std::array::from_fn;

pub struct Grid {
    pub normal: Vec3,
    pub dist: f64,
    pub width: usize,
    pub height: usize,
    pub points: Vec<Vec3>,
}

struct Projection {
    origin: Vec3,
    axes: [Vec3; 2],
}

impl Projection {
    // Invert the texture transform, projecting onto a plane one unit in
    // front of the surface. The cross product and scale are single precision.
    fn new(tex: &TexInfo, normal: Vec3, dist: f64) -> Result<Self, String> {
        let [s, t] = tex.vecs;
        let mut axis = normalize([
            f64::from(t[1] * s[2] - t[2] * s[1]),
            f64::from(t[2] * s[0] - t[0] * s[2]),
            f64::from(t[0] * s[1] - t[1] * s[0]),
        ]);
        // Keep the release tools' projection order. A rounded texture
        // coordinate can move a sample across a split on a rotated face.
        let project = |a: Vec3, b: Vec3| (a[0] * b[0] + a[2] * b[2]) + a[1] * b[1];
        let scale = project(axis, normal) as f32;
        if scale == 0.0 {
            return Err("Texture axis perpendicular to face".into());
        }
        if scale < 0.0 {
            axis = axis.map(|v| -v);
        }
        let scale = f64::from(1.0 / scale.abs());
        let axes = tex.vecs.map(|v| {
            let world: Vec3 = from_fn(|i| f64::from(v[i]));
            let inv_len_squared = 1.0 / project(world, world);
            let offset = project(world, normal) * scale;
            from_fn(|i| (world[i] - offset * axis[i]) * inv_len_squared)
        });
        let origin: Vec3 = from_fn(|i| -f64::from(s[3]) * axes[0][i] - f64::from(t[3]) * axes[1][i]);
        let offset = ((dist + 1.0 - normal[1] * origin[1])
            - (normal[0] * origin[0] + normal[2] * origin[2])) * scale;
        let origin = from_fn(|i| origin[i] + offset * axis[i]);
        Ok(Self { origin, axes })
    }

    fn point(&self, [s, t]: [f64; 2]) -> Vec3 {
        from_fn(|i| self.origin[i] + (self.axes[0][i] * s + self.axes[1][i] * t))
    }

    fn sample<const DOUBLE: bool>(
        &self,
        trace: &Trace<DOUBLE>,
        mut st: [f64; 2],
        mid: [f64; 2],
        center: Vec3,
    ) -> Vec3 {
        // Samples outside the polygon can fall inside a wall. Try six
        // positions, alternately stepping T and S toward the face midpoint.
        for attempt in 0..5 {
            let point = self.point(st);
            if trace.test_line(center, point) {
                return point;
            }
            let i = 1 - attempt % 2;
            st[i] = mid[i].clamp(st[i] - 8.0, st[i] + 8.0);
        }
        let point = self.point(st);
        if trace.test_line(center, point) {
            return point;
        }
        let toward = normalize(sub(center, point));
        from_fn(|i| point[i] + 8.0 * toward[i])
    }
}

pub struct Axis {
    pub mid: f64,
    pub first: i32,
    pub count: usize,
    pub shift: f64,
    extra: bool,
}

impl Axis {
    pub fn new(
        vertices: &[Vec3],
        vector: [f32; 4],
        offset: Vec3,
        extra: bool,
        layout: bool,
        limit: bool,
    ) -> Result<Self, String> {
        let axis = from_fn(|i| f64::from(vector[i]));
        let translate = f64::from(vector[3]);
        let mut min = 999999.0_f64;
        let mut max = -99999.0_f64;
        let mut layout_min = 9999999.0_f32;
        let mut layout_max = -9999999.0_f32;
        for &v in vertices {
            let moved = from_fn(|i| v[i] + offset[i]);
            let value = dot(moved, axis) + translate;
            min = min.min(value);
            max = max.max(value);
            if layout {
                // The engine lays out a .lit using unmoved vertices rounded
                // to float. Only the samples, not that layout, move (#531).
                let value = (dot(v, axis) + translate) as f32;
                layout_min = layout_min.min(value);
                layout_max = layout_max.max(value);
            }
        }
        let mid = (min + max) * 0.5;
        let shift = if layout {
            min = f64::from(layout_min);
            max = f64::from(layout_max);
            dot(offset, axis)
        } else {
            0.0
        };
        let first = (min / 16.0).floor();
        let extent = (max / 16.0).ceil() - first;
        if !(0.0..=f64::from(i32::MAX)).contains(&extent) || (limit && extent > 17.0) {
            return Err("Bad surface extents".into());
        }
        Ok(Self {
            mid,
            first: first as i32,
            shift,
            extra,
            count: extent as usize + 1,
        })
    }

    fn start(&self) -> f64 {
        let bias = if self.extra { 8.0 } else { 0.0 };
        f64::from(self.first) * 16.0 - bias + self.shift
    }
}

impl Grid {
    pub fn new<const DOUBLE: bool>(
        bsp: &Bsp,
        face: &Face,
        trace: &Trace<DOUBLE>,
        offset: Vec3,
        extra: bool,
        layout: bool,
    ) -> Result<Self, String> {
        let plane = bsp.planes.get(face.planenum as usize).ok_or("Invalid face plane")?;
        let tex = bsp.texinfo.get(face.texinfo as usize).ok_or("Invalid face texinfo")?;
        let mut normal = plane.normal.map(f64::from);
        let mut dist = f64::from(plane.dist);
        if DOUBLE {
            let point = from_fn(|i| normal[i] * dist + offset[i]);
            dist = dot(point, normal);
        }
        if face.side != 0 {
            normal = normal.map(|v| -v);
            dist = -dist;
        }
        let projection = Projection::new(tex, normal, dist)?;
        let vertices = bsp.face_vertices(face)?;
        let [s, t] = tex.vecs.map(|v| Axis::new(&vertices, v, offset, extra, layout, !DOUBLE || layout));
        let (s, t) = (s?, t?);
        let mid = [s.mid, t.mid];
        let center = projection.point(mid);
        let factor = if extra { 2 } else { 1 };
        let step = if extra { 8.0 } else { 16.0 };
        let samples = s.count.saturating_mul(t.count).saturating_mul(factor * factor);
        if samples > 64 * 64 * 4 {
            return Err(format!("CalcPoints: surf out of bounds (numsurfpt={samples})"));
        }
        let mut points = Vec::with_capacity(samples);
        let (start_s, start_t) = (s.start(), t.start());
        for row in 0..t.count * factor {
            for col in 0..s.count * factor {
                let st = [start_s + col as f64 * step, start_t + row as f64 * step];
                points.push(projection.sample(trace, st, mid, center));
            }
        }
        Ok(Self { normal, dist, width: s.count, height: t.count, points })
    }
}
