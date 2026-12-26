// SPDX-License-Identifier: GPL-2.0-or-later
// BSP29 and BSP2 records from common/bspfile.h and utils/common/bspfile.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#[derive(Default, Debug, Clone)]
pub struct Bsp {
    pub bsp2: bool,
    pub models: Vec<Model>,
    pub planes: Vec<Plane>,
    pub vertices: Vec<[f32; 3]>,
    pub nodes: Vec<Node>,
    pub texinfo: Vec<TexInfo>,
    pub faces: Vec<Face>,
    pub clipnodes: Vec<ClipNode>,
    pub leaves: Vec<Leaf>,
    pub marksurfaces: Vec<u32>,
    pub edges: Vec<[u32; 2]>,
    pub surfedges: Vec<i32>,
    pub entities: Vec<u8>,
    pub textures: Vec<u8>,
    pub lighting: Vec<u8>,
    pub visibility: Vec<u8>,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct Plane {
    pub normal: [f32; 3],
    pub dist: f32,
    pub kind: i32,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct Model {
    pub mins: [f32; 3],
    pub maxs: [f32; 3],
    pub origin: [f32; 3],
    pub headnode: [i32; 8],
    pub visleafs: i32,
    pub firstface: i32,
    pub numfaces: i32,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct Node {
    pub planenum: i32,
    pub children: [i32; 2],
    pub mins: [f32; 3],
    pub maxs: [f32; 3],
    pub firstface: u32,
    pub numfaces: u32,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct ClipNode {
    pub planenum: i32,
    pub children: [i32; 2],
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct TexInfo {
    pub vecs: [[f32; 4]; 2],
    pub miptex: i32,
    pub flags: i32,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct Face {
    pub planenum: i32,
    pub side: i32,
    pub firstedge: i32,
    pub numedges: i32,
    pub texinfo: i32,
    pub styles: [u8; 4],
    pub lightofs: i32,
}

#[derive(Default, Debug, Clone, Copy, PartialEq)]
pub struct Leaf {
    pub contents: i32,
    pub visofs: i32,
    pub mins: [f32; 3],
    pub maxs: [f32; 3],
    pub firstmarksurface: u32,
    pub nummarksurfaces: u32,
    pub ambient_level: [u8; 4],
}

use std::{fs, path::Path};

const BSP2: i32 = i32::from_le_bytes(*b"BSP2");
const HEADER: usize = 4 + 15 * 8;
// Header index order: BSP29 stride, BSP2 stride, hard limit and diagnostic name.
const LUMPS: [(usize, usize, usize, &str); 15] = [
    (1, 1, 81920, "entdatasize"),
    (20, 20, 16384, "numplanes"),
    (1, 1, 2097152, "texdatasize"),
    (12, 12, 65535, "numvertexes"),
    (1, 1, 1048576, "visdatasize"),
    (24, 44, 32767, "numnodes"),
    (40, 40, 4096, "numtexinfo"),
    (20, 28, 65535, "numfaces"),
    (1, 1, 1048576, "lightdatasize"),
    (8, 12, 65535, "numclipnodes"),
    (28, 44, 65535, "numleafs"),
    (2, 4, 65535, "nummarksurfaces"),
    (4, 8, 256000, "numedges"),
    (4, 4, 512000, "numsurfedges"),
    (80, 80, 256, "nummodels"),
];

// Fixed-size records are decoded only after validation of all directory entries.
struct Reader<'a> {
    bytes: &'a [u8],
    wide: bool,
}
impl Reader<'_> {
    fn take<const N: usize>(&mut self) -> [u8; N] {
        let (head, tail) = self.bytes.split_at(N);
        self.bytes = tail;
        head.try_into().unwrap()
    }
    fn int(&mut self) -> i32 {
        i32::from_le_bytes(self.take())
    }
    fn float(&mut self) -> f32 {
        f32::from_le_bytes(self.take())
    }
    fn index(&mut self) -> i32 {
        if self.wide {
            self.int()
        } else {
            i16::from_le_bytes(self.take()).into()
        }
    }
    fn unsigned(&mut self) -> u32 {
        if self.wide {
            u32::from_le_bytes(self.take())
        } else {
            u16::from_le_bytes(self.take()).into()
        }
    }
    fn bound(&mut self) -> f32 {
        if self.wide {
            self.float()
        } else {
            self.index() as f32
        }
    }
}
struct Writer {
    bytes: Vec<u8>,
    wide: bool,
}
impl Writer {
    fn start(&mut self, i: usize, count: usize) -> Result<(), String> {
        let (narrow, wide, limit, name) = LUMPS[i];
        if count > limit {
            return Err(format!(
                "{name} = {count} exceeds hardcoded limit of {limit}"
            ));
        }
        let len = count * if self.wide { wide } else { narrow };
        let pos = self.bytes.len().next_multiple_of(4);
        self.bytes.resize(pos, 0);
        self.bytes.reserve(len);
        self.bytes[4 + i * 8..8 + i * 8].copy_from_slice(&(pos as i32).to_le_bytes());
        self.bytes[8 + i * 8..12 + i * 8].copy_from_slice(&(len as i32).to_le_bytes());
        Ok(())
    }
    fn int(&mut self, v: i32) {
        self.bytes.extend(v.to_le_bytes());
    }
    fn float(&mut self, v: f32) {
        self.bytes.extend(v.to_le_bytes());
    }
    fn index(&mut self, v: i32) {
        if self.wide {
            self.int(v);
        } else {
            self.bytes.extend((v as i16).to_le_bytes());
        }
    }
    fn unsigned(&mut self, v: u32) {
        if self.wide {
            self.bytes.extend(v.to_le_bytes());
        } else {
            self.bytes.extend((v as u16).to_le_bytes());
        }
    }
    fn bound(&mut self, v: f32) {
        if self.wide {
            self.float(v);
        } else {
            self.index(v as i32);
        }
    }
}
fn validate_textures(textures: &[u8]) -> Result<(), String> {
    if textures.is_empty() {
        return Ok(());
    }
    let len = textures.len();
    let count = i32::from_le_bytes(
        *textures
            .first_chunk()
            .ok_or("Incomplete texture directory")?,
    );
    if count < 0 || count as usize > len / 4 - 1 {
        return Err(format!(
            "Invalid texture directory: {count} entries in {len} bytes"
        ));
    }
    Ok(())
}

impl Bsp {
    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let path = path.as_ref();
        let data = fs::read(path).map_err(|e| crate::open_error(path, &e))?;
        Self::decode(&data, &path.to_string_lossy())
    }
    pub fn decode(data: &[u8], name: &str) -> Result<Self, String> {
        if data.len() < HEADER {
            return Err(format!("{name}: incomplete BSP header"));
        }
        let mut header = Reader {
            bytes: data,
            wide: false,
        };
        let bsp2 = match header.int() {
            29 => false,
            BSP2 => true,
            v => return Err(format!("{name} has unsupported version {v}")),
        };
        let mut lumps = [&[][..]; 15];
        for (i, lump) in lumps.iter_mut().enumerate() {
            let pos = header.int() as usize;
            let len = header.int() as usize;
            *lump = data
                .get(pos..)
                .and_then(|rest| rest.get(..len))
                .ok_or_else(|| format!("{name}: lump {i} outside BSP file"))?;
        }
        let mut strides = [0; 15];
        for i in [14, 3, 1, 10, 5, 6, 9, 7, 11, 13, 12, 2, 4, 8, 0] {
            let (small, large, limit, label) = LUMPS[i];
            let size = if bsp2 { large } else { small };
            strides[i] = size;
            if lumps[i].len() % size != 0 {
                return Err("CopyLump: odd lump size".into());
            }
            let n = lumps[i].len() / size;
            if n > limit {
                return Err(format!(
                    "CopyLump: {label} = {n} exceeds hardcoded limit of {limit}"
                ));
            }
        }
        validate_textures(lumps[2])?;
        let records = |i: usize| {
            lumps[i]
                .chunks_exact(strides[i])
                .map(|bytes| Reader { bytes, wide: bsp2 })
        };
        Ok(Self {
            bsp2,
            entities: lumps[0].to_vec(),
            planes: records(1)
                .map(|mut r| Plane {
                    normal: std::array::from_fn(|_| r.float()),
                    dist: r.float(),
                    kind: r.int(),
                })
                .collect(),
            textures: lumps[2].to_vec(),
            vertices: records(3)
                .map(|mut r| std::array::from_fn(|_| r.float()))
                .collect(),
            visibility: lumps[4].to_vec(),
            nodes: records(5)
                .map(|mut r| Node {
                    planenum: r.int(),
                    children: std::array::from_fn(|_| r.index()),
                    mins: std::array::from_fn(|_| r.bound()),
                    maxs: std::array::from_fn(|_| r.bound()),
                    firstface: r.unsigned(),
                    numfaces: r.unsigned(),
                })
                .collect(),
            texinfo: records(6)
                .map(|mut r| TexInfo {
                    vecs: std::array::from_fn(|_| std::array::from_fn(|_| r.float())),
                    miptex: r.int(),
                    flags: r.int(),
                })
                .collect(),
            faces: records(7)
                .map(|mut r| Face {
                    planenum: r.index(),
                    side: r.index(),
                    firstedge: r.int(),
                    numedges: r.index(),
                    texinfo: r.index(),
                    styles: r.take(),
                    lightofs: r.int(),
                })
                .collect(),
            lighting: lumps[8].to_vec(),
            clipnodes: records(9)
                .map(|mut r| ClipNode {
                    planenum: r.int(),
                    children: std::array::from_fn(|_| r.index()),
                })
                .collect(),
            leaves: records(10)
                .map(|mut r| Leaf {
                    contents: r.int(),
                    visofs: r.int(),
                    mins: std::array::from_fn(|_| r.bound()),
                    maxs: std::array::from_fn(|_| r.bound()),
                    firstmarksurface: r.unsigned(),
                    nummarksurfaces: r.unsigned(),
                    ambient_level: r.take(),
                })
                .collect(),
            marksurfaces: records(11).map(|mut r| r.unsigned()).collect(),
            edges: records(12)
                .map(|mut r| std::array::from_fn(|_| r.unsigned()))
                .collect(),
            surfedges: records(13).map(|mut r| r.int()).collect(),
            models: records(14)
                .map(|mut r| Model {
                    mins: std::array::from_fn(|_| r.float()),
                    maxs: std::array::from_fn(|_| r.float()),
                    origin: std::array::from_fn(|_| r.float()),
                    headnode: std::array::from_fn(|_| r.int()),
                    visleafs: r.int(),
                    firstface: r.int(),
                    numfaces: r.int(),
                })
                .collect(),
        })
    }
    pub fn write(&self, path: impl AsRef<Path>) -> Result<(), String> {
        fs::write(path.as_ref(), self.encode()?)
            .map_err(|e| format!("Error writing {}: {e}", path.as_ref().display()))
    }
    // The C writer rounds the output byte count up, retaining up to three
    // bytes of previous lump contents when a tool shortens a buffer in place.
    pub fn write_with_padding(
        &self,
        path: impl AsRef<Path>,
        old_entities: &[u8],
        old_lighting: &[u8],
        old_visibility: &[u8],
    ) -> Result<(), String> {
        let mut bytes = self.encode()?;
        for (i, old, n) in [
            (0, old_entities, self.entities.len()),
            (8, old_lighting, self.lighting.len()),
            (4, old_visibility, self.visibility.len()),
        ] {
            let end = old.len().min(n.next_multiple_of(4));
            if end > n {
                let offset =
                    u32::from_le_bytes(bytes[4 + i * 8..8 + i * 8].try_into().unwrap()) as usize;
                bytes[offset + n..offset + end].copy_from_slice(&old[n..end]);
            }
        }
        fs::write(path.as_ref(), bytes)
            .map_err(|e| format!("Error writing {}: {e}", path.as_ref().display()))
    }
    pub fn encode(&self) -> Result<Vec<u8>, String> {
        validate_textures(&self.textures)?;
        let mut w = Writer {
            bytes: vec![0; HEADER],
            wide: self.bsp2,
        };
        w.bytes[..4].copy_from_slice(&if self.bsp2 { BSP2 } else { 29 }.to_le_bytes());
        // Preserve the toolchain's physical lump order, not header order.
        w.start(1, self.planes.len())?;
        for item in &self.planes {
            for v in item.normal {
                w.float(v);
            }
            w.float(item.dist);
            w.int(item.kind);
        }
        w.start(10, self.leaves.len())?;
        for item in &self.leaves {
            w.int(item.contents);
            w.int(item.visofs);
            for v in item.mins {
                w.bound(v);
            }
            for v in item.maxs {
                w.bound(v);
            }
            w.unsigned(item.firstmarksurface);
            w.unsigned(item.nummarksurfaces);
            w.bytes.extend(item.ambient_level);
        }
        w.start(3, self.vertices.len())?;
        for item in &self.vertices {
            for v in *item {
                w.float(v);
            }
        }
        w.start(5, self.nodes.len())?;
        for item in &self.nodes {
            w.int(item.planenum);
            for v in item.children {
                w.index(v);
            }
            for v in item.mins {
                w.bound(v);
            }
            for v in item.maxs {
                w.bound(v);
            }
            w.unsigned(item.firstface);
            w.unsigned(item.numfaces);
        }
        w.start(6, self.texinfo.len())?;
        for item in &self.texinfo {
            for axis in item.vecs {
                for v in axis {
                    w.float(v);
                }
            }
            w.int(item.miptex);
            w.int(item.flags);
        }
        w.start(7, self.faces.len())?;
        for item in &self.faces {
            w.index(item.planenum);
            w.index(item.side);
            w.int(item.firstedge);
            w.index(item.numedges);
            w.index(item.texinfo);
            w.bytes.extend(item.styles);
            w.int(item.lightofs);
        }
        w.start(9, self.clipnodes.len())?;
        for item in &self.clipnodes {
            w.int(item.planenum);
            for v in item.children {
                w.index(v);
            }
        }
        w.start(11, self.marksurfaces.len())?;
        for item in &self.marksurfaces {
            w.unsigned(*item);
        }
        w.start(13, self.surfedges.len())?;
        for item in &self.surfedges {
            w.int(*item);
        }
        w.start(12, self.edges.len())?;
        for item in &self.edges {
            for v in *item {
                w.unsigned(v);
            }
        }
        w.start(14, self.models.len())?;
        for item in &self.models {
            for v in item.mins {
                w.float(v);
            }
            for v in item.maxs {
                w.float(v);
            }
            for v in item.origin {
                w.float(v);
            }
            for v in item.headnode {
                w.int(v);
            }
            w.int(item.visleafs);
            w.int(item.firstface);
            w.int(item.numfaces);
        }
        w.start(8, self.lighting.len())?;
        w.bytes.extend_from_slice(&self.lighting);
        w.start(4, self.visibility.len())?;
        w.bytes.extend_from_slice(&self.visibility);
        w.start(0, self.entities.len())?;
        w.bytes.extend_from_slice(&self.entities);
        w.start(2, self.textures.len())?;
        w.bytes.extend_from_slice(&self.textures);
        w.bytes.resize(w.bytes.len().next_multiple_of(4), 0);
        Ok(w.bytes)
    }
    pub fn texture_name(&self, miptex: i32) -> Option<&[u8]> {
        let index = usize::try_from(miptex).ok()?;
        let word = |i: usize| {
            Some(i32::from_le_bytes(
                self.textures.get(i..i + 4)?.try_into().ok()?,
            ))
        };
        if miptex >= word(0)? {
            return None;
        }
        let offset = usize::try_from(word(4 + index * 4)?).ok()?;
        let field = self.textures.get(offset..offset + 16)?;
        Some(field.split(|&b| b == 0).next().unwrap())
    }
    pub fn face_vertices(&self, face: &Face) -> Result<Vec<[f64; 3]>, String> {
        let edges = self
            .surfedges
            .get(face.firstedge as usize..)
            .and_then(|s| s.get(..face.numedges as usize))
            .ok_or("invalid face edge range")?;
        edges
            .iter()
            .map(|&e| {
                let edge = self
                    .edges
                    .get(e.unsigned_abs() as usize)
                    .ok_or("invalid edge")?;
                let vertex = self
                    .vertices
                    .get(edge[usize::from(e < 0)] as usize)
                    .ok_or("invalid vertex")?;
                Ok(vertex.map(f64::from))
            })
            .collect()
    }
    pub fn print_sizes(&self) {
        for (i, count) in [
            (1, self.planes.len()),
            (3, self.vertices.len()),
            (5, self.nodes.len()),
            (6, self.texinfo.len()),
            (7, self.faces.len()),
            (9, self.clipnodes.len()),
            (10, self.leaves.len()),
            (11, self.marksurfaces.len()),
            (13, self.surfedges.len()),
            (12, self.edges.len()),
        ] {
            let (small, large, _, label) = LUMPS[i];
            let bytes = count * if self.bsp2 { large } else { small };
            println!("{count:5} {:12} {bytes:6}", &label[3..]);
        }
        let count = self
            .textures
            .get(..4)
            .map(|v| i32::from_le_bytes(v.try_into().unwrap()))
            .unwrap_or(0);
        println!("{count:5} textures     {:6}", self.textures.len());
        println!("      lightdata    {:6}", self.lighting.len());
        println!("      visdata      {:6}", self.visibility.len());
        println!("      entdata      {:6}", self.entities.len());
    }
}
