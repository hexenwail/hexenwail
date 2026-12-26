// SPDX-License-Identifier: GPL-2.0-or-later
// From light/trace.c, jsh2color/trace.c and common/mathlib.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Modifications by Kevin Shanahan, 1999-2000
// Copyright (C) 2026 Hexenwail contributors.

use hexen_tools::bsp::Bsp;
use std::ops::{Add, Div, Mul, Sub};

pub type Vec3 = [f64; 3];

pub fn dot(a: Vec3, b: Vec3) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

pub fn sub(a: Vec3, b: Vec3) -> Vec3 {
    std::array::from_fn(|i| a[i] - b[i])
}

pub fn normalize(v: Vec3) -> Vec3 {
    let len = dot(v, v).sqrt();
    if len == 0.0 {
        return v;
    }
    // Rounding a reciprocal first can change colour bytes at 255.
    v.map(|x| x / len)
}

struct Split {
    kind: i32,
    normal: Vec3,
    dist: f32,
    children: [i32; 2],
}

// light clips segments in floats, jsh2colour in doubles. Non-axial plane
// equations use double normals in both tools, even for float endpoints.
trait Coord:
    Copy + From<f32> + Into<f64> + Add<Output = Self> + Sub<Output = Self>
    + Mul<Output = Self> + Div<Output = Self>
{
    fn from_double(x: f64) -> Self;
}

impl Coord for f32 {
    fn from_double(x: f64) -> Self {
        x as f32
    }
}

impl Coord for f64 {
    fn from_double(x: f64) -> Self {
        x
    }
}

impl Split {
    fn distance<T: Coord>(&self, point: [T; 3]) -> T {
        match self.kind {
            0..=2 => point[self.kind as usize] - T::from(self.dist),
            _ => T::from_double(dot(point.map(Into::into), self.normal) - f64::from(self.dist)),
        }
    }
}

pub struct Trace<const DOUBLE: bool = true> {
    nodes: Vec<Split>,
}

impl<const DOUBLE: bool> Trace<DOUBLE> {
    // Flatten just the world tree in depth-first order. Resolve leaves to
    // their contents here, so a ray doesn't have to look up planes or leaves.
    pub fn new(bsp: &Bsp) -> Result<Self, String> {
        let mut nodes: Vec<Split> = Vec::with_capacity(bsp.nodes.len());
        let mut pending = vec![(0, None::<(usize, usize)>)];
        while let Some((index, parent)) = pending.pop() {
            if nodes.len() == bsp.nodes.len() {
                return Err("MakeTnodes: invalid BSP tree".into());
            }
            let node = bsp.nodes.get(index).ok_or("MakeTnodes: invalid node")?;
            let plane = bsp.planes.get(node.planenum as usize).ok_or("MakeTnodes: invalid plane")?;
            let next = nodes.len();
            if let Some((parent, side)) = parent {
                nodes[parent].children[side] = next as i32;
            }
            let mut children = node.children;
            for (side, child) in children.iter_mut().enumerate().rev() {
                if *child >= 0 {
                    pending.push((*child as usize, Some((next, side))));
                } else {
                    let leaf = bsp.leaves.get(!*child as usize).ok_or("MakeTnodes: invalid leaf")?;
                    if leaf.contents >= 0 {
                        return Err("MakeTnodes: invalid leaf contents".into());
                    }
                    *child = leaf.contents;
                }
            }
            nodes.push(Split {
                kind: plane.kind,
                normal: plane.normal.map(f64::from),
                dist: plane.dist,
                children,
            });
        }
        Ok(Self { nodes })
    }

    pub fn test_line(&self, start: Vec3, stop: Vec3) -> bool {
        if DOUBLE {
            self.visible(start, stop)
        } else {
            self.visible(start.map(|x| x as f32), stop.map(|x| x as f32))
        }
    }

    fn visible<T: Coord>(&self, mut start: [T; 3], mut stop: [T; 3]) -> bool {
        const SOLID: i32 = -2;
        const EPSILON: f64 = 0.1;
        // Keep the usual short traversal on the stack, spilling only if
        // the segment actually crosses more than 64 nested partitions.
        let mut stack = [(0, [T::from(0.0); 3]); 64];
        let mut spill = Vec::new();
        let mut top = 0;
        let mut node = 0;
        loop {
            if node < 0 {
                if node == SOLID || top == 0 {
                    return node != SOLID;
                }
                top -= 1;
                start = stop;
                (node, stop) = if top < stack.len() { stack[top] } else { spill.pop().unwrap() };
                continue;
            }
            let split = &self.nodes[node as usize];
            let front = split.distance(start);
            let back = split.distance(stop);
            if front.into() > -EPSILON && back.into() > -EPSILON {
                node = split.children[0];
            } else if front.into() < EPSILON && back.into() < EPSILON {
                node = split.children[1];
            } else {
                // Visit the near part first; its endpoint starts the far part.
                let side = usize::from(front.into() < 0.0);
                let far = (split.children[1 - side], stop);
                if top < stack.len() {
                    stack[top] = far;
                } else {
                    spill.push(far);
                }
                top += 1;
                let frac = front / (front - back);
                stop = std::array::from_fn(|i| start[i] + frac * (stop[i] - start[i]));
                node = split.children[side];
            }
        }
    }

    pub fn cast_ray(&self, start: Vec3, stop: Vec3) -> f64 {
        if !self.test_line(start, stop) {
            return -1.0;
        }
        let delta = sub(stop, start);
        let squared = dot(delta, delta);
        if squared <= 0.0 { 1.0 } else { squared.sqrt() }
    }
}
