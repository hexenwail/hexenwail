// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::geom::*;
use super::map::{prefix, Map, Side};
use super::Result;
use std::array::from_fn;

pub struct Brush {
    pub bounds: Bounds,
    pub faces: Vec<Polygon>,
    pub contents: i32,
}

fn check(points: &[V], normal: V) -> Result<()> {
    if points.len() < 3 {
        return Err(format!("CheckFace: {} points", points.len()));
    }
    for (p, q) in edges(points) {
        for x in p {
            if x.abs() > 18000.0 {
                return Err(format!("CheckFace: BUGUS_RANGE: {x:.6}"));
            }
        }
        let dir = sub(q, p);
        if length(dir) < ON {
            return Err("CheckFace: degenerate edge".into());
        }
        let edge_normal = unit(cross(normal, dir));
        let dist = dot(p, edge_normal) + ON;
        if points.iter().any(|&v| dot(v, edge_normal) > dist) {
            return Err("CheckFace: non-convex".into());
        }
    }
    Ok(())
}

fn create(sides: &[Side], contents: i32, planes: &mut Vec<Cut>) -> Result<Brush> {
    let mut bounds = Bounds::default();
    let mut faces = Vec::with_capacity(sides.len());
    for (i, face) in sides.iter().enumerate() {
        let mut points = face.cut.base();
        for (j, clip) in sides.iter().enumerate() {
            if i == j {
                continue;
            }
            points = clip.cut.flip().clip(points, false)?;
            if points.is_empty() {
                break;
            }
        }
        if points.is_empty() {
            continue;
        }
        if points.len() > MAX_EDGES {
            return Err("f->numpoints > MAXEDGES".into());
        }
        for p in &mut points {
            *p = p.map(snap);
            bounds.include(*p);
        }
        let (plane, side) = face.cut.intern(planes)?;
        let normal = planes[plane].normal;
        check(
            &points,
            if side == 0 {
                normal
            } else {
                scale(normal, -1.0)
            },
        )?;
        faces.push(Polygon {
            plane,
            side,
            tex: face.tex,
            contents: [EMPTY, contents],
            points,
            original: None,
        });
    }
    faces.reverse();
    Ok(Brush {
        bounds,
        faces,
        contents,
    })
}

fn hull_size(hull: usize, old: bool) -> [V; 2] {
    let (radius, down, up) = match (hull, old) {
        (1, _) => (16.0, 32.0, 24.0),
        (2, _) => (24.0, 20.0, 20.0),
        (3, _) => (16.0, 16.0, 12.0),
        (4, true) => (40.0, 42.0, 42.0),
        (5, true) => (48.0, 50.0, 50.0),
        (4, false) => (8.0, 8.0, 8.0),
        (5, false) => (28.0, 40.0, 40.0),
        _ => (0.0, 0.0, 0.0),
    };
    [[-radius, -radius, -down], [radius, radius, up]]
}

fn same(a: Cut, b: Cut) -> bool {
    equal(a.normal, b.normal) && (a.dist - b.dist).abs() < ON
}

fn bevel(sides: &mut Vec<Side>, cut: Cut) -> Result<()> {
    if sides.len() == 64 {
        println!("AddBrushPlane: numbrushfaces == MAX_FACES");
    }
    if !(0.999..=1.001).contains(&(length(cut.normal) as f32)) {
        return Err("AddBrushPlane: bad normal".into());
    }
    if !sides.iter().any(|s| same(s.cut, cut)) {
        sides.push(Side { cut, tex: 0 });
    }
    Ok(())
}

fn test_bevel(sides: &mut Vec<Side>, corners: &[V], cut: Cut) -> Result<()> {
    if sides
        .iter()
        .any(|s| same(s.cut, cut) || same(s.cut, cut.flip()))
    {
        return Ok(());
    }
    let (mut front, mut back) = (false, false);
    for &point in corners {
        let dist = cut.distance(point);
        front |= dist > ON;
        back |= dist < -ON;
        if front && back {
            return Ok(());
        }
    }
    bevel(sides, if front { cut.flip() } else { cut })
}

// Expand the original half-spaces, then bevel corners and edges to keep
// just the supporting planes of the brush swept by the hull's box.
fn expand(sides: &mut Vec<Side>, brush: &Brush, size: [V; 2]) -> Result<()> {
    let mut points = Vec::new();
    let mut corners = Vec::new();
    let mut lines = Vec::new();
    for face in &brush.faces {
        for (p, q) in edges(&face.points) {
            let mut ids = [0; 2];
            for (id, v) in ids.iter_mut().zip([p, q]) {
                if let Some(i) = points.iter().position(|&x| equal(x, v)) {
                    *id = i;
                } else {
                    if points.len() == 32 {
                        return Err("MAX_HULL_POINTS".into());
                    }
                    *id = points.len();
                    points.push(v);
                    for mask in 0..8 {
                        corners.push(from_fn(|k| v[k] + size[(mask >> (2 - k)) & 1][k]));
                    }
                }
            }
            ids.sort_unstable();
            if !lines.iter().any(|&(pair, _, _)| pair == ids) {
                if lines.len() == 64 {
                    return Err("MAX_HULL_EDGES".into());
                }
                lines.push((ids, p, q));
            }
        }
    }
    for s in &mut *sides {
        let n = s.cut.normal;
        let [x, y, z]: V = from_fn(|k| {
            if n[k] == 0.0 {
                0.0
            } else {
                size[usize::from(n[k] > 0.0)][k]
            }
        });
        s.cut.dist = (x * n[0] + y * n[1]) + (s.cut.dist + z * n[2]);
    }
    for i in 0..3 {
        bevel(
            sides,
            Cut {
                normal: axis(i, -1.0),
                dist: -(brush.bounds.min[i] + size[0][i]),
            },
        )?;
        bevel(
            sides,
            Cut {
                normal: axis(i, 1.0),
                dist: brush.bounds.max[i] + size[1][i],
            },
        )?;
    }
    for (_, p, q) in lines {
        let edge = unit(sub(p, q));
        for a in 0..3 {
            let b = (a + 1) % 3;
            let c = (a + 2) % 3;
            let normal = cross(axis(a, 1.0), edge);
            if (length(normal) - 1.0).abs() > ANGLE {
                continue;
            }
            for d in size {
                for e in size {
                    let mut org = p;
                    org[b] += d[b];
                    org[c] += e[c];
                    test_bevel(
                        sides,
                        &corners,
                        Cut {
                            normal,
                            dist: dot(org, normal),
                        },
                    )?;
                }
            }
        }
    }
    Ok(())
}

pub fn load(
    map: &Map,
    entity: usize,
    hull: usize,
    old: bool,
    planes: &mut Vec<Cut>,
) -> Result<(Bounds, Vec<Brush>)> {
    let mut bounds = Bounds::default();
    let mut solid = Vec::new();
    let mut liquid = Vec::new();
    let size = hull_size(hull, old);
    for sides in map.entities[entity].brushes.iter().rev() {
        let Some(first) = sides.first() else {
            println!("WARNING: couldn't create brush faces");
            continue;
        };
        let name = &map.names[map.texinfo[first.tex].miptex as usize];
        if hull == 0 && name.eq_ignore_ascii_case(b"clip") {
            continue;
        }
        let contents = if entity == 0 && name.starts_with(b"*") {
            if hull != 0 {
                continue;
            }
            if prefix(name, b"*lava") {
                LAVA
            } else if prefix(name, b"*slime") {
                SLIME
            } else {
                WATER
            }
        } else if entity == 0 && hull == 0 && prefix(name, b"sky") {
            SKY
        } else {
            SOLID
        };
        let mut brush = create(sides, contents, planes)?;
        if brush.faces.is_empty() {
            println!("WARNING: couldn't create brush faces");
            continue;
        }
        if hull != 0 {
            let mut expanded = sides.iter().map(|s| Side { tex: 0, ..*s }).collect();
            expand(&mut expanded, &brush, size)?;
            brush = create(&expanded, contents, planes)?;
        }
        bounds.include(brush.bounds.min);
        bounds.include(brush.bounds.max);
        if contents == SOLID {
            solid.push(brush);
        } else {
            liquid.push(brush);
        }
    }
    // The C lists put liquids first in reverse source order, followed
    // by solids in source order. This determines coplanar precedence.
    solid.reverse();
    if liquid.is_empty() {
        return Ok((bounds, solid));
    }
    liquid.append(&mut solid);
    Ok((bounds, liquid))
}
