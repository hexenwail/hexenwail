// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::brush::Brush;
use super::geom::*;
use super::Result;
use std::mem;

pub struct Surface {
    pub plane: usize,
    pub bounds: Bounds,
    pub on_node: bool,
    pub faces: Vec<Polygon>,
}

impl Surface {
    pub fn new(plane: usize, faces: Vec<Polygon>, on_node: bool) -> Self {
        let mut bounds = Bounds::default();
        for f in &faces {
            for &p in &f.points {
                bounds.include(p);
            }
        }
        Self {
            plane,
            bounds,
            on_node,
            faces,
        }
    }
}

fn merge_points(first: &Polygon, second: &Polygon, normal: V) -> Option<Winding> {
    let a = &first.points;
    let b = &second.points;
    if first.side != second.side
        || first.tex != second.tex
        || first.contents != second.contents
        || a.len() + b.len() > MAX_EDGES
    {
        return None;
    }
    let (i, j) = edges(a).enumerate().find_map(|(i, (p, q))| {
        edges(b)
            .position(|(r, s)| equal(p, s) && equal(q, r))
            .map(|j| (i, j))
    })?;
    // Test both corners of the common edge. Reject a concave join,
    // drop collinear corners, and retain the remaining turns.
    let normal = if first.side == 0 {
        normal
    } else {
        scale(normal, -1.0)
    };
    let p = a[i];
    let q = a[(i + 1) % a.len()];
    let n1 = unit(cross(normal, sub(p, a[(i + a.len() - 1) % a.len()])));
    let n2 = unit(cross(normal, sub(a[(i + 2) % a.len()], q)));
    let d1 = dot(sub(b[(j + 2) % b.len()], p), n1);
    let d2 = dot(sub(b[(j + b.len() - 1) % b.len()], q), n2);
    if d1 > EQUAL || d2 > EQUAL {
        return None;
    }
    let mut points = Vec::with_capacity(a.len() + b.len() - 2);
    for (poly, start, keep) in [(a, i, d2 < -EQUAL), (b, j, d1 < -EQUAL)] {
        for k in (if keep { 1 } else { 2 })..poly.len() {
            points.push(poly[(start + k) % poly.len()]);
        }
    }
    Some(points)
}

// Store the head of a merge list at its end. After each successful join
// search again from the head, as previously unmergeable faces may now fit.
fn merge_into(mut face: Polygon, list: &mut Vec<Polygon>, normal: V) {
    while let Some((i, points)) = list
        .iter()
        .enumerate()
        .rev()
        .find_map(|(i, f)| merge_points(&face, f, normal).map(|points| (i, points)))
    {
        face.points = points;
        list.remove(i);
    }
    list.push(face);
}

pub fn merge_all(surfaces: &mut [Surface], planes: &[Cut]) {
    println!("---- MergeAll ----");
    let mut count = 0;
    for surface in surfaces {
        let mut merged = Vec::new();
        for face in mem::take(&mut surface.faces) {
            merge_into(face, &mut merged, planes[surface.plane].normal);
        }
        count += merged.len();
        surface.faces = merged;
    }
    println!("{count} mergefaces");
}

// Both gathering the trimmed BSP and CSG prepend faces to plane lists,
// then prepend occupied planes in increasing plane-number order.
pub fn surfaces(lists: Vec<Vec<Polygon>>) -> Vec<Surface> {
    lists
        .into_iter()
        .enumerate()
        .rev()
        .filter_map(|(i, mut faces)| {
            if faces.is_empty() {
                return None;
            }
            faces.reverse();
            Some(Surface::new(i, faces, false))
        })
        .collect()
}

pub fn build(mut brushes: Vec<Brush>, planes: &[Cut], verbose: bool) -> Result<Vec<Surface>> {
    if verbose {
        println!("---- CSGFaces ----");
    }
    let mut lists = vec![Vec::new(); planes.len()];
    let mut total = 0;
    let mut kept = 0;
    let mut inside = Vec::new();
    let mut next = Vec::new();
    let mut outside = Vec::new();
    for i in 0..brushes.len() {
        let brush = &mut brushes[i];
        total += brush.faces.len();
        // Only the planes and their orientations are needed when this
        // brush clips the others. Move its windings instead of copying.
        outside.extend(brush.faces.iter_mut().map(|f| Polygon {
            points: mem::take(&mut f.points),
            ..*f
        }));
        let brush = &brushes[i];
        for (j, other) in brushes.iter().enumerate() {
            if i == j || !brush.bounds.intersects(other.bounds) {
                continue;
            }
            mem::swap(&mut inside, &mut outside);
            for cut in &other.faces {
                if inside.is_empty() {
                    break;
                }
                while let Some(face) = inside.pop() {
                    if face.plane == cut.plane {
                        if cut.side != face.side || j > i {
                            next.push(face);
                        } else {
                            outside.push(face);
                        }
                    } else {
                        let mut parts = face.split(planes[cut.plane])?;
                        if let Some(f) = parts[cut.side].take() {
                            outside.push(f);
                        }
                        if let Some(f) = parts[1 - cut.side].take() {
                            next.push(f);
                        }
                    }
                }
                mem::swap(&mut inside, &mut next);
            }
            if brush.contents == SOLID && other.contents <= WATER {
                while let Some(mut f) = inside.pop() {
                    f.contents[0] = other.contents;
                    outside.push(f);
                }
            } else {
                inside.clear();
            }
        }
        kept += outside.len();
        while let Some(face) = outside.pop() {
            let list = &mut lists[face.plane];
            let normal = planes[face.plane].normal;
            let mirror = (brush.contents != SOLID).then(|| {
                let mut back = face.clone();
                back.side ^= 1;
                back.points.reverse();
                back.contents.reverse();
                back
            });
            merge_into(face, list, normal);
            if let Some(back) = mirror {
                merge_into(back, list, normal);
            }
            // The old merge-scrap cleanup reverses the list at every save.
            list.reverse();
        }
    }
    if verbose {
        let merged: usize = lists.iter().map(Vec::len).sum();
        println!("{total:5} brushfaces\n{kept:5} csgfaces\n{merged:5} mergedfaces");
    }
    Ok(surfaces(lists))
}
