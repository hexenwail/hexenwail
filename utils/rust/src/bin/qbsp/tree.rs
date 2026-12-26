// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::csg::{self, Surface};
use super::geom::*;
use super::{Result, TexInfo};
use std::mem;

// Nodes and original faces are stored in front-first depth-first order.
// Indices stay stable through outside filling and T-junction splitting.
pub struct Cell {
    pub bounds: Bounds,
    pub plane: usize,
    pub children: [usize; 2],
    pub contents: i32,
    // Node polygons for branches, marksurface references for leaves.
    pub faces: Vec<usize>,
}

pub struct Tree {
    pub cells: Vec<Cell>,
    pub faces: Vec<Polygon>,
}

fn crosses(f: &Polygon, cut: Cut, kind: usize) -> bool {
    let (mut front, mut back) = (false, false);
    for &p in &f.points {
        if kind < 3 {
            front |= p[kind] > cut.dist + ON;
            back |= p[kind] < cut.dist - ON;
        } else {
            let d = cut.distance(p);
            front |= d > ON;
            back |= d < -ON;
        }
        if front && back {
            return true;
        }
    }
    false
}

fn distribution(bounds: Bounds, axis: usize, dist: f64) -> f64 {
    let mut sum = 0.0;
    for i in 0..3 {
        if i == axis {
            sum += (bounds.max[i] - dist).powi(2) + (dist - bounds.min[i]).powi(2);
        } else {
            sum += 2.0 * (bounds.max[i] - bounds.min[i]).powi(2);
        }
    }
    sum
}

fn choose(surfaces: &[Surface], planes: &[Cut], mid: bool) -> Option<usize> {
    let mut candidates = surfaces.iter().enumerate().filter(|(_, s)| !s.on_node);
    let (first, _) = candidates.next()?;
    if candidates.next().is_none() {
        return Some(first);
    }
    let mut bounds = Bounds::default();
    for s in surfaces {
        bounds.include(s.bounds.min);
        bounds.include(s.bounds.max);
    }
    let mut best = None;
    let mut best_splits = 99999;
    let mut best_dist = if mid { 6.0 * 8192.0 * 8192.0 } else { 9e30 };
    for (i, s) in surfaces.iter().enumerate() {
        if s.on_node {
            continue;
        }
        let cut = planes[s.plane];
        let kind = cut.kind();
        let mut splits = 0;
        if mid {
            // The first pass tries to balance space, ignoring non-axial planes.
            if kind > 2 {
                continue;
            }
        } else {
            // In the final pass minimize splits. Once tied, count at most
            // one more crossing per surface, as in ChoosePlaneFromList.
            for (j, other) in surfaces.iter().enumerate() {
                if i == j || other.on_node {
                    continue;
                }
                for face in &other.faces {
                    if crosses(face, cut, kind) {
                        splits += 1;
                        if splits >= best_splits {
                            break;
                        }
                    }
                }
                if splits > best_splits {
                    break;
                }
            }
            if splits > best_splits || (splits == best_splits && kind > 2) {
                continue;
            }
        }
        if kind < 3 {
            let d = distribution(bounds, kind, cut.dist * cut.normal[kind]);
            if d > best_dist && (mid || splits == best_splits) {
                continue;
            }
            best_dist = d;
        }
        best_splits = splits;
        best = Some(i);
    }
    best.or(if mid { Some(first) } else { None })
}

fn subdivide(faces: &mut Vec<Polygon>, textures: &[TexInfo]) -> Result<()> {
    // Cut off a 224-texel strip at a time, leaving room for the lightmap
    // sample border. The low-coordinate (back) fragment is processed first.
    let mut pending = mem::take(faces);
    pending.reverse();
    while let Some(mut f) = pending.pop() {
        let texture = &textures[f.tex];
        if texture.flags & 1 == 0 {
            for [x, y, z, _] in texture.vecs {
                let v = [x, y, z].map(f64::from);
                loop {
                    let (mut min, mut max) = (9999.0f32, -9999.0f32);
                    for &p in &f.points {
                        let s = dot(p, v) as f32;
                        min = min.min(s);
                        max = max.max(s);
                    }
                    if max - min <= 240.0 {
                        break;
                    }
                    let cut = Cut {
                        normal: unit(v),
                        dist: (min + 224.0) as f64 / length(v),
                    };
                    let [Some(front), Some(back)] = f.split(cut)? else {
                        return Err("SubdivideFace: didn't split the polygon".into());
                    };
                    pending.push(front);
                    f = back;
                }
            }
        }
        faces.push(f);
    }
    Ok(())
}

fn divide(s: Surface, split: Cut, planes: &[Cut], out: &mut [Vec<Surface>; 2]) -> Result<()> {
    let plane = planes[s.plane];
    let parallel = equal(plane.normal, split.normal);
    if parallel && plane.dist != split.dist {
        out[usize::from(plane.dist < split.dist)].push(s);
        return Ok(());
    }
    let mut lists = [Vec::new(), Vec::new()];
    for f in s.faces.into_iter().rev() {
        if parallel {
            lists[f.side].push(f);
        } else {
            for (list, part) in lists.iter_mut().zip(f.split(split)?) {
                if let Some(part) = part {
                    list.push(part);
                }
            }
        }
    }
    // Preserve the old bounding box if all faces moved to one side, or
    // if this was the chosen node plane. It affects future tie breaking.
    let recalc = !parallel && lists.iter().all(|l| !l.is_empty());
    for (dst, faces) in out.iter_mut().zip(lists) {
        if faces.is_empty() {
            continue;
        }
        dst.push(if recalc {
            Surface::new(s.plane, faces, s.on_node)
        } else {
            Surface {
                faces,
                on_node: parallel || s.on_node,
                ..s
            }
        });
    }
    Ok(())
}

impl Tree {
    pub fn build(
        surfaces: Vec<Surface>,
        bounds: Bounds,
        planes: &[Cut],
        textures: &[TexInfo],
        mid: bool,
        verbose: bool,
    ) -> Result<Self> {
        if verbose {
            println!("----- SolidBSP -----");
        }
        let mut cells: Vec<Cell> = Vec::new();
        let mut faces = Vec::new();
        let mut stack = vec![(bounds.padded(), surfaces, None::<(usize, usize)>)];
        while let Some((bounds, mut list, parent)) = stack.pop() {
            let index = cells.len();
            if let Some((node, side)) = parent {
                cells[node].children[side] = index;
            }
            let mut cell = Cell {
                bounds,
                plane: 0,
                children: [0; 2],
                contents: 0,
                faces: Vec::new(),
            };
            if let Some(which) = choose(&list, planes, mid) {
                let surface = &mut list[which];
                cell.plane = surface.plane;
                subdivide(&mut surface.faces, textures)?;
                for f in surface.faces.iter_mut().rev() {
                    let id = faces.len();
                    faces.push(f.clone());
                    cell.faces.push(id);
                    f.original = Some(id);
                }
                let cut = planes[cell.plane];
                let mut sides = [Vec::new(), Vec::new()];
                for s in list.into_iter().rev() {
                    divide(s, cut, planes, &mut sides)?;
                }
                let mut child_bounds = [bounds; 2];
                let axis = cut.kind();
                if axis < 3 {
                    child_bounds[0].min[axis] = cut.dist;
                    child_bounds[1].max[axis] = cut.dist;
                }
                for (side, surfaces) in sides.into_iter().enumerate().rev() {
                    stack.push((child_bounds[side], surfaces, Some((index, side))));
                }
            } else {
                for f in list.into_iter().flat_map(|s| s.faces) {
                    if cell.contents != 0 && cell.contents != f.contents[0] {
                        return Err("Mixed face contents in leafnode".into());
                    }
                    cell.contents = f.contents[0];
                    if let Some(id) = f.original {
                        cell.faces.push(id);
                    }
                }
                if cell.contents == 0 {
                    cell.contents = SOLID;
                }
            }
            cells.push(cell);
        }
        if verbose {
            let count = |kind| cells.iter().filter(|c| c.contents == kind).count();
            let water = cells.iter().filter(|c| c.contents <= WATER).count();
            let marks: usize = cells
                .iter()
                .filter(|c| c.contents != 0)
                .map(|c| c.faces.len())
                .sum();
            println!(
                "{:5} split nodes\n{:5} solid leafs\n{:5} empty leafs",
                count(0),
                count(SOLID),
                count(EMPTY)
            );
            println!(
                "{water:5} water leafs\n{marks:5} leaffaces\n{:5} nodefaces",
                faces.len()
            );
        }
        Ok(Self { cells, faces })
    }

    pub fn gather(self, planes: usize) -> Vec<Surface> {
        let mut lists = vec![Vec::new(); planes];
        for face in self.faces {
            if !face.points.is_empty() {
                lists[face.plane].push(face);
            }
        }
        csg::surfaces(lists)
    }
}
