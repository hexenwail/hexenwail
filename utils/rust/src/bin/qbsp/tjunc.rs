// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::geom::*;
use super::tree::Tree;
use super::Result;
use std::mem;

const MAX_POINTS: usize = 28;
const BUCKETS: usize = 1024;

struct Line {
    dir: V,
    origin: V,
    distances: Vec<f64>,
}

struct Lines {
    extent: V,
    scale: V,
    buckets: Vec<Vec<Line>>,
    count: usize,
    vertices: usize,
}

impl Lines {
    fn new(bounds: Bounds) -> Self {
        let extent = std::array::from_fn(|i| bounds.min[i].abs().max(bounds.max[i].abs()));
        let size = scale(extent, 2.0);
        let unit = (size[0] * size[1] / BUCKETS as f64).sqrt();
        let nx = (size[0] / unit).trunc();
        let ny = (size[1] / unit).trunc();
        Self {
            extent,
            scale: [nx / size[0], ny / size[1], ny],
            buckets: (0..BUCKETS).map(|_| Vec::new()).collect(),
            count: 0,
            vertices: 0,
        }
    }

    // Parameterize collinear edges by signed distance along one canonical
    // direction, with the nearest point to the world origin as t = 0.
    fn find(&mut self, p: V, q: V) -> Result<(&mut Line, [f64; 2])> {
        let mut dir = unit(sub(q, p));
        let i = dir
            .iter()
            .position(|d| d.abs() > EQUAL)
            .ok_or("CanonicalVector: degenerate")?;
        dir[..i].fill(0.0);
        if dir[i] < 0.0 {
            dir = scale(dir, -1.0);
        }
        let (a, b) = (dot(p, dir), dot(q, dir));
        let origin = sub(p, scale(dir, a));
        let range = [a.min(b), a.max(b)];
        let [x, y, stride] = self.scale;
        let hash = x * (origin[0] + self.extent[0]) * stride + y * (origin[1] + self.extent[1]);
        let bucket = &mut self.buckets[(hash as isize as usize).min(BUCKETS - 1)];
        let index = if let Some(index) = bucket
            .iter()
            .rposition(|l| equal(l.origin, origin) && equal(l.dir, dir))
        {
            index
        } else {
            if self.count == 65536 {
                return Err("FindEdge: numwedges == MAXWEDGES".into());
            }
            self.count += 1;
            bucket.push(Line {
                dir,
                origin,
                distances: Vec::new(),
            });
            bucket.len() - 1
        };
        Ok((&mut bucket[index], range))
    }

    fn add(&mut self, p: V, q: V) -> Result<()> {
        let (line, ts) = self.find(p, q)?;
        let vertices = &mut line.distances;
        let before = vertices.len();
        for t in ts {
            let i = vertices.partition_point(|&d| d < t);
            if (i > 0 && t - vertices[i - 1] < ON) || (i < vertices.len() && vertices[i] - t < ON) {
                continue;
            }
            vertices.insert(i, t);
        }
        self.vertices += vertices.len() - before;
        if self.vertices > 131072 {
            return Err("AddVert: numwverts == MAXWVERTS".into());
        }
        Ok(())
    }

    fn repair(&mut self, points: &mut Winding) -> Result<()> {
        let mut i = 0;
        while i < points.len() {
            let j = (i + 1) % points.len();
            let (line, [lo, hi]) = self.find(points[i], points[j])?;
            let k = line.distances.partition_point(|&d| d < lo + ON);
            if let Some(&t) = line.distances.get(k).filter(|&&t| t < hi - ON) {
                points.insert(j, add(line.origin, scale(line.dir, t)));
                // A split on the closing edge rotates the winding.
                if j == 0 {
                    i = 0;
                }
            } else {
                i += 1;
            }
        }
        Ok(())
    }
}

fn cut_size(p: &mut [V]) -> Result<usize> {
    for _ in 0..p.len() {
        let n = p.len();
        let dir = unit(sub(p[1], p[0]));
        let first = (1..n - 1)
            .find(|&i| !(0.9999..=1.00001).contains(&dot(unit(sub(p[i + 1], p[i])), dir)))
            .unwrap_or(n - 1);
        if first + 2 >= MAX_POINTS {
            p.rotate_left(1);
            continue;
        }
        if n - first <= MAX_POINTS {
            return Ok(first + 2);
        }
        let dir = unit(sub(p[n - 1], p[0]));
        let last = (1..n)
            .rev()
            .find(|&i| !(0.9999..=1.00001).contains(&dot(unit(sub(p[i - 1], p[i])), dir)))
            .unwrap_or(0);
        if last + 2 < MAX_POINTS && n - last <= MAX_POINTS {
            return Ok(last + 2);
        }
        return Ok(MAX_POINTS);
    }
    Err("SplitFaceForTjunc: degenerate winding".into())
}

pub fn fix(tree: &mut Tree, bounds: Bounds, skip: bool, verbose: bool) -> Result<()> {
    if verbose {
        println!("---- tjunc ----");
    }
    if skip {
        return Ok(());
    }
    let mut lines = Lines::new(bounds);
    for face in &tree.faces {
        for (p, q) in edges(&face.points) {
            lines.add(p, q)?;
        }
    }
    if verbose {
        println!(
            "{} world edges  {} edge points",
            lines.count, lines.vertices
        );
    }
    let before = tree.faces.len();
    let mut added = 0;
    for cell in &mut tree.cells {
        if cell.contents != 0 {
            continue;
        }
        for id in mem::take(&mut cell.faces) {
            let points = &mut tree.faces[id].points;
            let n = points.len();
            lines.repair(points)?;
            added += points.len() - n;
            let mut chain = None;
            while tree.faces[id].points.len() > MAX_POINTS {
                let face = &mut tree.faces[id];
                let split = cut_size(&mut face.points)?;
                let part = Polygon {
                    original: chain,
                    points: face.points[..split].to_vec(),
                    ..*face
                };
                face.points.drain(1..split - 1);
                let index = tree.faces.len();
                tree.faces.push(part);
                cell.faces.push(index);
                chain = Some(index);
            }
            tree.faces[id].original = chain;
            cell.faces.push(id);
        }
        cell.faces.reverse();
    }
    if verbose {
        println!("{added} edges added by tjunctions");
        println!("{} faces added by tjunctions", tree.faces.len() - before);
    }
    Ok(())
}
