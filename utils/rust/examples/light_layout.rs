// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
//! Compare the production colour grid with the engine's brush reader (#531).
#![allow(dead_code)]
// The engine's no_std scalar wrappers have the same signatures as std's
// f64 operations used by the brush reader (sqrt, floor and ceil).
use std::primitive::f64 as libm_math;

#[path = "../../../engine/rust/src/brush_types.rs"]
mod brush_types;
#[path = "../../../engine/rust/src/bspx.rs"]
mod bspx;
#[path = "../src/bin/light/samples.rs"]
mod samples;
#[path = "../src/bin/light/trace.rs"]
mod trace;

// Match the engine's DotProductDBL: widen each component before multiplying.
// The brush reader applies the offset before rounding the result to f32.
mod vector {
    pub fn dot_f64(a: [f32; 3], b: [f32; 3]) -> f64 {
        crate::trace::dot(a.map(f64::from), b.map(f64::from))
    }
}

mod brush {
    include!("../../../engine/rust/src/cl_content/brush.rs");

    pub fn measure(vertices: &[[f32; 3]], axes: &[[f32; 4]; 2]) -> ([i32; 2], [i32; 2]) {
        let n = vertices.len() as i32;
        let mut edges = vec![Edge {
            v: [0, 0],
            cached: 0,
        }];
        edges.extend((0..n as u32).map(|i| Edge {
            v: [i, (i + 1) % n as u32],
            cached: 0,
        }));
        let surfedges: Vec<_> = (1..=n).collect();
        let winding = Winding {
            vertices: vertices.as_ptr(),
            edges: edges.as_ptr(),
            surfedges: surfedges.as_ptr(),
            nvertices: n,
            nedges: n + 1,
            nsurfedges: n,
        };
        let (mut mins, mut extents) = ([0; 2], [0; 2]);
        // All three arrays remain live through the call. No lightmap override.
        let result = unsafe {
            CL_BrushLighting(
                &winding,
                0,
                n,
                axes,
                0,
                255,
                &mut mins,
                &mut extents,
                std::ptr::null(),
                std::ptr::null_mut(),
                &mut [0; 4],
                &mut 0,
            )
        };
        assert_eq!(result, 0);
        (mins.map(|v| v / 16), extents.map(|v| v / 16))
    }
}

fn main() {
    use std::array::from_fn;
    for line in std::io::stdin().lines() {
        let line = line.unwrap();
        let mut fields = line.split_ascii_whitespace();
        let n: usize = fields.next().unwrap().parse().unwrap();
        let mut next = || fields.next().unwrap().parse::<f64>().unwrap();
        let offset = from_fn(|_| next());
        let axes = from_fn(|_| from_fn(|_| next() as f32));
        let vertices: Vec<_> = (0..n).map(|_| from_fn(|_| next() as f32)).collect();
        let ([s, t], [w, h]) = brush::measure(&vertices, &axes);
        let points: Vec<_> = vertices.into_iter().map(|p| p.map(f64::from)).collect();
        let [a, b] =
            axes.map(|v| samples::Axis::new(&points, v, offset, false, true, false).unwrap());
        println!(
            "{} {} {} {} {s} {t} {w} {h} {} {}",
            a.first,
            b.first,
            a.count - 1,
            b.count - 1,
            a.shift,
            b.shift
        );
    }
}
