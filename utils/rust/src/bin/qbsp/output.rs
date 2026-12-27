// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::geom::*;
use super::tree::Tree;
use super::Result;
use hexen_tools::bsp::*;
use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{self, BufWriter, Write};
use std::path::Path;

fn add_plane(bsp: &mut Bsp, plane: Plane) -> Result<i32> {
    if bsp.planes.len() == MAX_PLANES {
        return Err("numplanes == MAX_MAP_PLANES".into());
    }
    let id = bsp.planes.len() as i32;
    bsp.planes.push(plane);
    Ok(id)
}

// Each model starts with an independent plane mapping. Clip planes are
// deduplicated against the draw planes only after the hull text round trip.
fn write_planes(tree: &Tree, planes: &[Cut], bsp: &mut Bsp) -> Result<Vec<i32>> {
    let mut mapping = vec![-1; planes.len()];
    for c in &tree.cells {
        if c.contents != 0 || mapping[c.plane] >= 0 {
            continue;
        }
        let p = planes[c.plane];
        mapping[c.plane] = add_plane(
            bsp,
            Plane {
                normal: p.normal.map(|x| x as f32),
                dist: p.dist as f32,
                kind: p.kind() as i32,
            },
        )?;
    }
    Ok(mapping)
}

fn clip(tree: &Tree, mapping: &[i32], bsp: &mut Bsp, model: &mut Model, hull: usize) -> Result<()> {
    let mut next = bsp.clipnodes.len() as i32;
    model.headnode[hull] = next;
    let indices: Vec<_> = tree
        .cells
        .iter()
        .map(|c| {
            if c.contents != 0 {
                return c.contents;
            }
            next += 1;
            next - 1
        })
        .collect();
    for cell in &tree.cells {
        if cell.contents != 0 {
            continue;
        }
        if bsp.clipnodes.len() == 65535 {
            return Err("numclipnodes == MAX_MAP_CLIPNODES".into());
        }
        let children = cell.children.map(|id| {
            let n = indices[id];
            if bsp.bsp2 {
                n
            } else {
                n as i16 as i32
            }
        });
        bsp.clipnodes.push(ClipNode {
            planenum: mapping[cell.plane],
            children,
        });
    }
    Ok(())
}

struct Edges {
    vertices: Vec<Vec<(V, u32)>>,
    // A linked list of outgoing edges per vertex. Zero is the reserved
    // edge and terminates a list. Both tables are local to this model.
    first_vertex: u32,
    first_edge: usize,
    outgoing: Vec<usize>,
    links: Vec<(usize, i32)>,
}

impl Edges {
    fn vertex(&mut self, bsp: &mut Bsp, point: V) -> Result<u32> {
        let point = point.map(snap);
        let hash = 0.004 * (point[0] + 8000.0) * 64.0 + 0.004 * (point[1] + 8000.0);
        let bucket = &mut self.vertices[(hash as isize as usize).min(4095)];
        if let Some(&(_, id)) = bucket
            .iter()
            .rev()
            .find(|(p, _)| (0..3).all(|i| (p[i] - point[i]).abs() < ON))
        {
            return Ok(id);
        }
        let id = bsp.vertices.len() as u32;
        if id == 65535 {
            return Err("GetVertex: MAX_MAP_VERTS".into());
        }
        bucket.push((point, id));
        self.outgoing.push(0);
        bsp.vertices.push(point.map(|x| x as f32));
        Ok(id)
    }

    fn edge(&mut self, bsp: &mut Bsp, a: u32, b: u32, contents: i32) -> Result<i32> {
        // Oppositely directed faces of the same contents can share an
        // edge exactly once. Match the oldest candidate at four-way seams.
        let mut i = self.outgoing[(b - self.first_vertex) as usize];
        let mut matched = 0;
        while i != 0 {
            let (next, front) = self.links[i - self.first_edge];
            if front == contents && bsp.edges[i][1] == a {
                matched = i;
            }
            i = next;
        }
        if matched != 0 {
            self.links[matched - self.first_edge].1 = 0;
            return Ok(-(matched as i32));
        }
        if bsp.edges.len() == 256000 {
            return Err("numedges == MAX_MAP_EDGES".into());
        }
        let id = bsp.edges.len();
        bsp.edges.push([a, b]);
        let head = &mut self.outgoing[(a - self.first_vertex) as usize];
        self.links.push((*head, contents));
        *head = id;
        Ok(id as i32)
    }
}

fn draw(
    tree: &Tree,
    mapping: &[i32],
    bsp: &mut Bsp,
    model: &mut Model,
    verbose: bool,
) -> Result<()> {
    if verbose {
        println!("----- MakeFaceEdges -----");
    }
    let mut table = Edges {
        vertices: vec![Vec::new(); 4096],
        first_vertex: bsp.vertices.len() as u32,
        first_edge: bsp.edges.len(),
        outgoing: Vec::new(),
        links: Vec::new(),
    };
    let mut output = vec![0; tree.faces.len()];
    let first_edge = bsp.edges.len();
    let first_surfedge = bsp.surfedges.len();
    let first_leaf = bsp.leaves.len();
    let initial = bsp.nodes.len();
    model.headnode[0] = initial as i32;
    model.firstface = bsp.faces.len() as i32;
    let mut indices = Vec::with_capacity(tree.cells.len());
    for (i, cell) in tree.cells.iter().enumerate() {
        let mins = cell.bounds.min.map(|x| x as f32);
        let maxs = cell.bounds.max.map(|x| x as f32);
        if cell.contents == SOLID && i != 0 {
            indices.push(-1);
        } else if cell.contents != 0 {
            if bsp.leaves.len() == 65535 {
                return Err("numleafs == MAX_MAP_LEAFS".into());
            }
            indices.push(-1 - bsp.leaves.len() as i32);
            let first = bsp.marksurfaces.len();
            for &id in &cell.faces {
                // All marked faces belong to ancestors and already have
                // output numbers, including the T-junction fragment chain.
                let mut current = Some(id);
                while let Some(idx) = current {
                    if bsp.marksurfaces.len() == 65535 {
                        return Err("nummarksurfaces == MAX_MAP_MARKSURFACES".into());
                    }
                    bsp.marksurfaces.push(output[idx]);
                    current = tree.faces[idx].original;
                }
            }
            bsp.leaves.push(Leaf {
                contents: cell.contents,
                mins,
                maxs,
                visofs: -1,
                firstmarksurface: first as u32,
                nummarksurfaces: (bsp.marksurfaces.len() - first) as u32,
                ..Leaf::default()
            });
        } else {
            if bsp.nodes.len() == 32767 {
                return Err("numnodes == MAX_MAP_NODES".into());
            }
            indices.push(bsp.nodes.len() as i32);
            let planenum = mapping[cell.plane];
            bsp.nodes.push(Node {
                mins,
                maxs,
                planenum,
                firstface: bsp.faces.len() as u32,
                numfaces: cell.faces.len() as u32,
                ..Node::default()
            });
            for &id in &cell.faces {
                let face = &tree.faces[id];
                let n = face.points.len();
                if n > MAX_EDGES {
                    return Err(format!("FindFaceEdges: {n} points"));
                }
                if bsp.faces.len() == 65535 {
                    return Err("MAX_MAP_FACES".into());
                }
                if bsp.surfedges.len() + n > 512000 {
                    return Err("numsurfedges == MAX_MAP_SURFEDGES".into());
                }
                output[id] = bsp.faces.len() as u32;
                bsp.faces.push(Face {
                    planenum,
                    side: face.side as i32,
                    texinfo: face.tex as i32,
                    firstedge: bsp.surfedges.len() as i32,
                    numedges: n as i32,
                    styles: [255; 4],
                    lightofs: -1,
                });
                let first = table.vertex(bsp, face.points[0])?;
                let mut a = first;
                for j in 1..=n {
                    let b = if j == n {
                        first
                    } else {
                        table.vertex(bsp, face.points[j])?
                    };
                    let edge = table.edge(bsp, a, b, face.contents[0])?;
                    bsp.surfedges.push(edge);
                    a = b;
                }
            }
        }
    }
    for (node, cell) in bsp.nodes[initial..]
        .iter_mut()
        .zip(tree.cells.iter().filter(|c| c.contents == 0))
    {
        node.children = cell.children.map(|id| indices[id]);
    }
    model.numfaces = bsp.faces.len() as i32 - model.firstface;
    model.visleafs = (bsp.leaves.len() - first_leaf) as i32;
    model.mins = tree.cells[0].bounds.min.map(|x| (x + 24.0 + 1.0) as f32);
    model.maxs = tree.cells[0].bounds.max.map(|x| (x - 24.0 - 1.0) as f32);
    if verbose {
        println!("---- GrowRegions ----\n{:5} regions", model.numfaces);
        println!(
            "{:5} real marksurfaces",
            bsp.surfedges.len() - first_surfedge
        );
        println!("{:5} real edges", bsp.edges.len() - first_edge);
    }
    Ok(())
}

pub fn model(tree: &Tree, planes: &[Cut], bsp: &mut Bsp, hull: usize, verbose: bool) -> Result<()> {
    if bsp.models.len() == 256 {
        return Err("nummodels == MAX_MAP_MODELS".into());
    }
    let mapping = write_planes(tree, planes, bsp)?;
    let mut model = Model::default();
    if hull != 0 {
        clip(tree, &mapping, bsp, &mut model, hull)?;
    } else {
        draw(tree, &mapping, bsp, &mut model, verbose)?;
    }
    bsp.models.push(model);
    Ok(())
}

fn write_clip(bsp: &Bsp, hull: usize, mut out: BufWriter<File>) -> io::Result<()> {
    writeln!(out, "{}", bsp.models.len())?;
    for model in &bsp.models {
        writeln!(out, "{}", model.headnode[hull])?;
    }
    writeln!(out, "\n{}", bsp.clipnodes.len())?;
    for (i, c) in bsp.clipnodes.iter().enumerate() {
        let p = bsp.planes[c.planenum as usize];
        let [x, y, z] = p.normal;
        let [a, b] = c.children;
        writeln!(
            out,
            "{i:5} : {x:.6} {y:.6} {z:.6} {:.6} : {a:5} {b:5}",
            p.dist
        )?;
    }
    out.flush()
}

pub fn write_hull(bsp: &Bsp, hull: usize, path: &Path, verbose: bool) -> Result<()> {
    if verbose {
        super::print_path("---- WriteClipHull ----\nWriting ", path);
    }
    let out = File::create(path).map_err(|_| super::path_error("Couldn't open ", path, ""))?;
    write_clip(bsp, hull, BufWriter::new(out)).map_err(|e| e.to_string())
}

// ReadClipHull uses exact single-precision equality. Treat signed zeros
// as equal for lookup while retaining the first plane's original bits.
fn plane_key(p: Plane) -> ([u32; 4], i32) {
    let [x, y, z] = p.normal;
    (
        [x, y, z, p.dist].map(|x| if x == 0.0 { 0 } else { x.to_bits() }),
        p.kind,
    )
}

pub fn read_hulls(bsp: &mut Bsp, opts: &super::Options) -> Result<()> {
    let mut indices = HashMap::new();
    for (i, &p) in bsp.planes.iter().enumerate() {
        indices.entry(plane_key(p)).or_insert(i as i32);
    }
    for hull in 1..=5 {
        read_hull(bsp, hull, &opts.hull_file(hull), &mut indices)?;
    }
    Ok(())
}

fn read_hull(
    bsp: &mut Bsp,
    hull: usize,
    path: &Path,
    indices: &mut HashMap<([u32; 4], i32), i32>,
) -> Result<()> {
    let data = fs::read_to_string(path).map_err(|e| {
        let prefix = if e.kind() == io::ErrorKind::InvalidData {
            "Error parsing "
        } else {
            "Couldn't open "
        };
        super::path_error(prefix, path, "")
    })?;
    // Colons are literal separators, not necessarily whitespace-delimited.
    let mut fields = data.split(':').map(str::split_ascii_whitespace);
    let mut leading = fields.next().unwrap();
    let error = || super::path_error("Error parsing ", path, "");
    let name = if bsp.bsp2 {
        "ReadClipHull2"
    } else {
        "ReadClipHull"
    };
    let mut next = || leading.next().ok_or_else(error);
    let models: i32 = next()?.parse().map_err(|_| error())?;
    if models != bsp.models.len() as i32 {
        return Err(format!(
            "{name}: hull had {models} models, base had {}",
            bsp.models.len()
        ));
    }
    let base = bsp.clipnodes.len() as i32;
    for model in &mut bsp.models {
        let head: i32 = next()?.parse().map_err(|_| error())?;
        model.headnode[hull] = base.wrapping_add(head);
    }
    let nodes: i32 = next()?.parse().map_err(|_| error())?;
    for _ in 0..nodes {
        if bsp.clipnodes.len() == 65535 {
            return Err(format!("{name}: MAX_MAP_CLIPNODES"));
        }
        leading
            .next()
            .ok_or_else(error)?
            .parse::<i32>()
            .map_err(|_| error())?;
        if leading.next().is_some() {
            return Err(error());
        }
        let mut coords = fields.next().ok_or_else(error)?;
        let mut float = || {
            coords
                .next()
                .ok_or_else(error)?
                .parse::<f32>()
                .map_err(|_| error())
        };
        let normal = [float()?, float()?, float()?];
        let dist = float()?;
        if coords.next().is_some() {
            return Err(error());
        }
        leading = fields.next().ok_or_else(error)?;
        let mut children = [0; 2];
        for child in &mut children {
            let index: i32 = leading
                .next()
                .ok_or_else(error)?
                .parse()
                .map_err(|_| error())?;
            *child = if index >= 0 {
                index.wrapping_add(base)
            } else {
                index
            };
            if !bsp.bsp2 {
                *child = *child as i16 as i32;
            }
        }
        if normal.contains(&-1.0) {
            return Err("PlaneTypeForNormal: not a canonical vector".into());
        }
        let kind = Cut {
            normal: normal.map(f64::from),
            dist: dist as f64,
        }
        .kind() as i32;
        let plane = Plane { normal, dist, kind };
        let key = plane_key(plane);
        let planenum = if let Some(&id) = indices.get(&key) {
            id
        } else {
            let id = add_plane(bsp, plane)?;
            indices.insert(key, id);
            id
        };
        bsp.clipnodes.push(ClipNode { planenum, children });
    }
    Ok(())
}
