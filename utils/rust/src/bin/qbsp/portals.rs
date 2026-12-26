// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::geom::*;
use super::map::Entity;
use super::tree::Tree;
use super::Result;
use std::array::from_fn;
use std::fs::File;
use std::io::{self, BufWriter, Write};
use std::mem;
use std::path::Path;

struct Portal {
    plane: usize,
    nodes: [usize; 2],
    points: Winding,
}

impl Portal {
    fn other(&self, node: usize) -> usize {
        self.nodes[usize::from(self.nodes[0] == node)]
    }

    fn visible(&self, tree: &Tree, water: bool) -> bool {
        let [a, b] = self
            .nodes
            .map(|n| tree.cells.get(n).map_or(SOLID, |c| c.contents));
        (a != SOLID && a == b) || (water && matches!([a, b], [WATER, EMPTY] | [EMPTY, WATER]))
    }

    fn write(&self, out: &mut impl Write, planes: &[Cut], numbers: &[usize]) -> io::Result<()> {
        let p = &self.points;
        let mut sides = self.nodes.map(|i| numbers[i]);
        // Match VIS's interpretation of planes near an axis changeover.
        let normal = unit(cross(sub(p[0], p[1]), sub(p[2], p[1])));
        if dot(planes[self.plane].normal, normal) < 0.99 {
            sides.reverse();
        }
        write!(out, "{} {} {} ", p.len(), sides[0], sides[1])?;
        for point in p {
            write!(out, "(")?;
            for &x in point {
                let rounded = (x + 0.49).floor();
                if (x - rounded).abs() < EQUAL {
                    write!(out, "{} ", rounded as i32)?;
                } else {
                    write!(out, "{x:.6} ")?;
                }
            }
            write!(out, ") ")?;
        }
        writeln!(out)
    }
}

// An extra adjacency list represents the solid exterior. Every portal is
// linked into both lists; last appended is the first visited in each list.
pub struct Portals {
    portals: Vec<Portal>,
    links: Vec<Vec<usize>>,
}

impl Portals {
    fn attach(&mut self, slot: Option<usize>, portal: Portal) {
        let id = slot.unwrap_or(self.portals.len());
        for n in portal.nodes {
            self.links[n].push(id);
        }
        if slot.is_some() {
            self.portals[id] = portal;
        } else {
            self.portals.push(portal);
        }
    }

    pub fn build(tree: &Tree, planes: &mut Vec<Cut>, verbose: bool) -> Result<Self> {
        if verbose {
            println!("----- portalize ----");
        }
        let outside = tree.cells.len();
        let mut graph = Self {
            portals: Vec::new(),
            links: vec![Vec::new(); outside + 1],
        };
        let bounds = tree.cells[0].bounds;
        let walls: [Cut; 6] = from_fn(|n| {
            let i = n % 3;
            if n < 3 {
                Cut {
                    normal: axis(i, 1.0),
                    dist: bounds.min[i],
                }
            } else {
                Cut {
                    normal: axis(i, -1.0),
                    dist: -bounds.max[i],
                }
            }
        });
        for i in [0, 3, 1, 4, 2, 5] {
            let (plane, side) = walls[i].intern(planes)?;
            let nodes = if side == 0 {
                [0, outside]
            } else {
                [outside, 0]
            };
            let mut points = walls[i].base();
            for (j, wall) in walls.iter().enumerate() {
                if i != j {
                    points = wall.clip(points, true)?;
                }
            }
            graph.attach(
                None,
                Portal {
                    plane,
                    nodes,
                    points,
                },
            );
        }
        for (i, cell) in tree.cells.iter().enumerate() {
            if cell.contents != 0 {
                continue;
            }
            let split = planes[cell.plane];
            let links = mem::take(&mut graph.links[i]);
            let mut points = split.base();
            for &id in links.iter().rev() {
                let p = &graph.portals[id];
                let cut = planes[p.plane];
                let cut = if p.nodes[0] == i { cut } else { cut.flip() };
                points = cut.clip(points, true)?;
                if points.is_empty() {
                    println!("WARNING: CutNodePortals_r: new portal was clipped away");
                    break;
                }
            }
            if !points.is_empty() {
                graph.attach(
                    None,
                    Portal {
                        plane: cell.plane,
                        nodes: cell.children,
                        points,
                    },
                );
            }
            for id in links.into_iter().rev() {
                let portal = &mut graph.portals[id];
                let plane = portal.plane;
                let mut nodes = portal.nodes;
                let side = usize::from(nodes[1] == i);
                let neighbors = &mut graph.links[nodes[1 - side]];
                let at = neighbors
                    .iter()
                    .position(|&n| n == id)
                    .ok_or("RemovePortalFromNode: portal not in leaf")?;
                neighbors.remove(at);
                let pieces = split.divide(mem::take(&mut portal.points), true, false)?;
                let mut slot = Some(id);
                for (points, child) in pieces.into_iter().zip(cell.children) {
                    if points.is_empty() {
                        continue;
                    }
                    nodes[side] = child;
                    graph.attach(
                        slot.take(),
                        Portal {
                            plane,
                            nodes,
                            points,
                        },
                    );
                }
            }
        }
        Ok(graph)
    }

    pub fn write(&self, tree: &Tree, planes: &[Cut], water: bool, path: &Path) -> Result<()> {
        let mut count = 0;
        let mut numbers = vec![0; tree.cells.len()];
        for (i, cell) in tree.cells.iter().enumerate() {
            if cell.contents != 0 && cell.contents != SOLID {
                numbers[i] = count;
                count += 1;
            }
        }
        let total = self
            .portals
            .iter()
            .filter(|p| p.visible(tree, water))
            .count();
        super::print_path("writing ", path);
        let file = File::create(path).map_err(|_| super::path_error("Error opening ", path, ""))?;
        let mut out = BufWriter::new(file);
        writeln!(out, "PRT1\n{count}\n{total}").map_err(|e| e.to_string())?;
        for (i, links) in self.links.iter().enumerate() {
            for &id in links.iter().rev() {
                let portal = &self.portals[id];
                if portal.nodes[0] == i && portal.visible(tree, water) {
                    if portal.points.len() < 3 {
                        return Err("PlaneFromWinding: degenerate winding".into());
                    }
                    portal
                        .write(&mut out, planes, &numbers)
                        .map_err(|e| e.to_string())?;
                }
            }
        }
        out.flush().map_err(|e| e.to_string())
    }

    fn leak_trail(
        &self,
        mut node: usize,
        via: &[Option<usize>],
        mut out: BufWriter<File>,
    ) -> io::Result<()> {
        let mut prev = None;
        for _ in 0..4000 {
            let Some(id) = via[node] else {
                break;
            };
            let portal = &self.portals[id];
            node = portal.other(node);
            let points = &portal.points;
            let mut p = points[0];
            for &q in &points[1..] {
                p = scale(add(p, q), 0.5);
            }
            if let Some(last) = prev.replace(p) {
                let delta = sub(last, p);
                let step = scale(unit(delta), 2.0);
                let mut len = length(delta) as f32;
                while len > 2.0 {
                    writeln!(out, "{:.6} {:.6} {:.6}", p[0], p[1], p[2])?;
                    p = add(p, step);
                    len -= 2.0;
                }
            }
        }
        out.flush()
    }

    pub fn fill(
        &self,
        tree: &mut Tree,
        planes: &[Cut],
        entities: &[Entity],
        hull: usize,
        path: &Path,
        verbose: bool,
    ) -> Result<bool> {
        if verbose {
            println!("----- FillOutside ----");
        }
        let outside = tree.cells.len();
        let mut occupied = vec![0; outside];
        for (i, entity) in entities.iter().enumerate().skip(1) {
            let p = entity.origin;
            if equal(p, [0.0; 3]) {
                continue;
            }
            let mut node = 0;
            while tree.cells[node].contents == 0 {
                let cell = &tree.cells[node];
                node = cell.children[usize::from(planes[cell.plane].distance(p) <= 0.0)];
            }
            if tree.cells[node].contents != SOLID {
                occupied[node] = i;
            }
        }
        if occupied.iter().all(|&n| n == 0) {
            println!("Hullnum {hull}: No entities in empty space -- no filling performed");
            return Ok(false);
        }
        let leak = if hull == 0 {
            let file =
                File::create(path).map_err(|_| super::path_error("Couldn't open ", path, "\n"))?;
            Some(BufWriter::new(file))
        } else {
            None
        };
        let &first = self.links[outside]
            .last()
            .ok_or("FillOutside: no outside portals")?;
        let mut stack = vec![(self.portals[first].other(outside), None)];
        let mut seen = vec![false; outside];
        let mut via = vec![None; outside];
        // Defer changing contents until the search succeeds. The visited set
        // is exactly what a second identical flood would turn to solid.
        while let Some((i, entry)) = stack.pop() {
            let contents = tree.cells[i].contents;
            if contents == SOLID || seen[i] {
                continue;
            }
            seen[i] = true;
            via[i] = entry;
            if occupied[i] != 0 && contents != SKY {
                if let Some(out) = leak {
                    self.leak_trail(i, &via, out).map_err(|e| e.to_string())?;
                }
                if verbose {
                    let [x, y, z] = entities[occupied[i]].origin;
                    println!("!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!");
                    println!(
                        "reached occupant at: ({x:4.0},{y:4.0},{z:4.0})\nno filling performed"
                    );
                    super::print_path("leak file written to ", path);
                    println!("!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!");
                }
                return Ok(false);
            }
            for &id in &self.links[i] {
                let other = self.portals[id].other(i);
                if other != outside
                    && !seen[other]
                    && (contents != SKY || tree.cells[other].contents == SKY)
                {
                    stack.push((other, Some(id)));
                }
            }
        }
        let mut count = 0;
        for (cell, filled) in tree.cells.iter().zip(seen) {
            if filled {
                count += 1;
            }
            if filled || cell.contents == SOLID {
                for &face in &cell.faces {
                    tree.faces[face].points.clear();
                }
            }
        }
        if verbose {
            println!("{:4} outleafs", 2 * count);
        }
        Ok(true)
    }
}
