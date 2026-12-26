// SPDX-License-Identifier: GPL-2.0-or-later
// BSP brush loading from engine/h2shared/gl_model.c and engine/h2shared/model.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// C executes the plan: the hunk, filesystem, renderer and errors (which can
// longjmp) never run on a Rust stack. Only the identically laid out records
// of the two renderers cross the boundary whole. All disk reads are bytewise;
// in particular a lump need not start at an aligned offset.

use core::ffi::{c_char, c_long, c_void, CStr};
use core::{ptr, slice};

extern "C" {
    fn sqrt(x: f64) -> f64;
    fn floor(x: f64) -> f64;
    fn ceil(x: f64) -> f64;
}

fn short(p: &[u8], i: usize) -> i32 {
    i16::from_le_bytes([p[i], p[i + 1]]) as i32
}
fn int(p: &[u8], i: usize) -> i32 {
    i32::from_le_bytes([p[i], p[i + 1], p[i + 2], p[i + 3]])
}
fn float(p: &[u8], i: usize) -> f32 {
    f32::from_bits(int(p, i) as u32)
}
fn vec3(p: &[u8], i: usize) -> [f32; 3] {
    [float(p, i), float(p, i + 4), float(p, i + 8)]
}
fn pair(p: &[u8], i: usize, wide: bool) -> [i32; 2] {
    if wide { [int(p, i), int(p, i + 4)] } else { [short(p, i), short(p, i + 2)] }
}
fn unsigned_pair(p: &[u8], i: usize, wide: bool) -> [u32; 2] {
    if wide { pair(p, i, true).map(|x| x as u32) }
    else { pair(p, i, false).map(|x| x as u16 as u32) }
}
fn bounds(p: &[u8], i: usize, wide: bool) -> [f32; 6] {
    core::array::from_fn(|j| if wide { float(p, i + j * 4) } else { short(p, i + j * 2) as f32 })
}
fn span(first: i32, n: i32, limit: i32) -> bool {
    first >= 0 && n >= 0 && n <= limit - first
}

// LUMP_* in common/bspfile.h. Vis and leaves are a pair: the sidecar, if
// accepted, replaces both, so the embedded leaf stride is checked only then.
const ENTITIES: usize = 0;
const PLANES: usize = 1;
const TEXTURES: usize = 2;
const VERTICES: usize = 3;
const VIS: usize = 4;
const NODES: usize = 5;
const TEXINFO: usize = 6;
const FACES: usize = 7;
const LIGHTING: usize = 8;
const CLIPS: usize = 9;
const LEAVES: usize = 10;
const MARKS: usize = 11;
const EDGES: usize = 12;
const SURFEDGES: usize = 13;
const MODELS: usize = 14;
const LUMPS: usize = 15;
const BSP2: i32 = i32::from_le_bytes(*b"BSP2");

#[repr(C)]
pub struct Header {
    version: i32,
    lumps: [[i32; 2]; LUMPS],
}

#[repr(C)]
pub struct Step {
    lump: i32,
    count: i32,
    stride: i32,
}

// Positive errors name the offending lump (1 based), negative ones describe
// the header. Never swap in place: subsequent lookups still see the file.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushPlan(
    data: *const u8, len: c_long, allow_bsp2: i32, h: *mut Header, steps: *mut Step,
) -> i32 {
    if len < 124 { return -1; }
    let bytes = slice::from_raw_parts(data, 124);
    let version = int(bytes, 0);
    (*h).version = version;
    let wide = version == BSP2 && allow_bsp2 != 0;
    if version != 29 && !wide { return -2; }
    for i in 0..LUMPS {
        let [start, size] = pair(bytes, 4 + 8 * i, true);
        (*h).lumps[i] = [start, size];
        // Some compilers leave an unused lump's offset beyond EOF.
        if start < 0 || size < 0 || (size != 0 && start as i64 + size as i64 > len as i64) {
            return i as i32 + 1;
        }
    }
    let order = [VERTICES, EDGES, SURFEDGES, TEXTURES, LIGHTING, PLANES, TEXINFO, FACES,
                 MARKS, VIS, LEAVES, NODES, CLIPS, ENTITIES, MODELS];
    for (j, lump) in order.into_iter().enumerate() {
        let stride = match lump {
            VERTICES => 12,
            EDGES => if wide { 8 } else { 4 },
            SURFEDGES => 4,
            PLANES => 20,
            TEXINFO => 40,
            FACES => if wide { 28 } else { 20 },
            MARKS => if wide { 4 } else { 2 },
            LEAVES => if wide { 44 } else { 28 },
            NODES => if wide { 44 } else { 24 },
            CLIPS => if wide { 12 } else { 8 },
            _ => 1, // raw lumps; the submodel layout needs the actual leaf count
        };
        let len = (*h).lumps[lump][1];
        let count = if len % stride == 0 { len / stride } else { -1 };
        steps.add(j).write(Step { lump: lump as i32, count, stride });
    }
    0
}

#[repr(C)]
pub struct Edge {
    v: [u32; 2],
    cached: u32,
}
#[repr(C)]
pub struct Plane {
    normal: [f32; 3],
    dist: f32,
    kind: u8,
    signbits: u8,
    pad: [u8; 2],
}

// C allocates count records using the corresponding native sizeof. The
// extra edge and plane slots are intentionally left at the hunk's zeroes.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushArray(
    step: &Step, data: *const u8, out: *mut c_void, surfaces: *mut u8, surface_size: usize, nfaces: i32,
) -> i32 {
    let width = step.stride as usize;
    let records = slice::from_raw_parts(data, step.count as usize * width);
    match step.lump as usize {
        VERTICES => for (i, p) in records.chunks_exact(12).enumerate() {
            out.cast::<[f32; 3]>().add(i).write(vec3(p, 0));
        },
        EDGES => for (i, p) in records.chunks_exact(width).enumerate() {
            (*out.cast::<Edge>().add(i)).v = unsigned_pair(p, 0, width == 8);
        },
        SURFEDGES => for (i, p) in records.chunks_exact(4).enumerate() {
            out.cast::<i32>().add(i).write(int(p, 0));
        },
        PLANES => for (i, p) in records.chunks_exact(20).enumerate() {
            let normal = vec3(p, 0);
            let mut signbits = 0;
            for (axis, &x) in normal.iter().enumerate() {
                if x < 0.0 { signbits |= 1 << axis; }
            }
            out.cast::<Plane>().add(i).write(Plane {
                normal, dist: float(p, 12), kind: int(p, 16) as u8, signbits, pad: [0; 2],
            });
        },
        MARKS => for (i, p) in records.chunks_exact(width).enumerate() {
            let index = if width == 4 { int(p, 0) } else { short(p, 0) as u16 as i32 };
            if !(0..nfaces).contains(&index) { return 0; }
            out.cast::<*mut u8>().add(i).write(surfaces.add(index as usize * surface_size));
        },
        _ => return 0,
    }
    1
}

fn length(v: &[f32]) -> f32 {
    unsafe { sqrt((v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) as f64) as f32 }
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushTexinfo(
    data: *const u8, vecs: &mut [[f32; 4]; 2], mipadjust: *mut f32,
    textures: *const *mut c_void, count: i32, missing: *mut c_void,
    texture: *mut *mut c_void, flags: *mut i32,
) -> i32 {
    let p = slice::from_raw_parts(data, 40);
    for (i, row) in vecs.iter_mut().enumerate() {
        *row = core::array::from_fn(|j| float(p, 16 * i + 4 * j));
    }
    if !mipadjust.is_null() {
        let avg = ((length(&vecs[0]) + length(&vecs[1])) / 2.0) as f64;
        *mipadjust = if avg < 0.32 { 4.0 } else if avg < 0.49 { 3.0 } else if avg < 0.99 { 2.0 } else { 1.0 };
    }
    if !textures.is_null() {
        let index = int(p, 32);
        if !(0..count).contains(&index) { return 0; }
        let t = *textures.add(index as usize);
        if !t.is_null() {
            *texture = t;
            *flags = int(p, 36);
            return 1;
        }
    }
    *texture = missing;
    *flags = 0;
    1
}

#[repr(C)]
pub struct Face {
    plane: i32,
    flags: i32,
    first: i32,
    count: i32,
    texinfo: i32,
    styles: [u8; 4],
    lightofs: i32,
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushFace(
    data: *const u8, stride: i32, nplanes: i32, ntexinfo: i32, out: *mut Face,
) -> i32 {
    let wide = stride == 28;
    let p = slice::from_raw_parts(data, stride as usize);
    let [plane, side] = pair(p, 0, wide);
    let first = int(p, if wide { 8 } else { 4 });
    let [count, texinfo] = pair(p, if wide { 12 } else { 8 }, wide);
    if !(0..nplanes).contains(&plane) || !(0..ntexinfo).contains(&texinfo) { return 0; }
    out.write(Face {
        plane, flags: if side != 0 { 2 } else { 0 }, // SURF_PLANEBACK
        first, count, texinfo,
        styles: core::array::from_fn(|i| p[p.len() - 8 + i]),
        lightofs: int(p, p.len() - 4),
    });
    1
}

#[repr(C)]
pub struct Winding {
    vertices: *const [f32; 3],
    edges: *const Edge,
    surfedges: *const i32,
    nvertices: i32,
    nedges: i32,
    nsurfedges: i32,
}

// Texture coordinates are evaluated in double, then rounded to float BEFORE
// choosing the grid cells. This is also the layout used by jsh2colour.
struct Bounds {
    min: [f32; 2],
    max: [f32; 2],
}

impl Bounds {
    unsafe fn measure(w: &Winding, first: i32, count: i32, vecs: &[[f32; 4]; 2]) -> Result<Self, i32> {
        if count == 0 || !span(first, count, w.nsurfedges) { return Err(-1); }
        let mut b = Self { min: [9999999.0; 2], max: [-9999999.0; 2] };
        for &e in slice::from_raw_parts(w.surfedges.add(first as usize), count as usize) {
            if e.unsigned_abs() >= w.nedges as u32 { return Err(-2); }
            let edge = &*w.edges.add(e.unsigned_abs() as usize);
            // Liquid rim classification uses both endpoints, not just the first.
            if edge.v.iter().any(|&v| v >= w.nvertices as u32) { return Err(-3); }
            let v = *w.vertices.add(edge.v[(e < 0) as usize] as usize);
            for (i, axis) in vecs.iter().enumerate() {
                let val = (v[0] as f64 * axis[0] as f64 + v[1] as f64 * axis[1] as f64
                    + v[2] as f64 * axis[2] as f64 + axis[3] as f64) as f32;
                if !val.is_finite() { return Err(-4); }
                if val < b.min[i] { b.min[i] = val; }
                if val > b.max[i] { b.max[i] = val; }
            }
        }
        Ok(b)
    }

    fn grid(&self, shift: i32, mins: &mut [i32; 2], extents: &mut [i32; 2]) -> bool {
        let unit = (1 << shift) as f64;
        for i in 0..2 {
            let lo = unsafe { floor(self.min[i] as f64 / unit) } * unit;
            let hi = unsafe { ceil(self.max[i] as f64 / unit) } * unit;
            // A shift-zero grid still needs one more luxel than its extent.
            if lo < i32::MIN as f64 || hi > i32::MAX as f64 || hi - lo >= i32::MAX as f64 {
                return false;
            }
            mins[i] = lo as i32;
            extents[i] = (hi - lo) as i32;
        }
        true
    }
}

// bspx_facelm_t from bspx.h and GL's msurflm_t. The software renderer uses
// the original grid and BSPX_MonoSamples, never a shifted or decoupled grid.
#[repr(C)]
pub struct FaceLight {
    shift: i32,
    lightofs: i64,
    size: [i32; 2],
    vecs: [[f32; 4]; 2],
    hasstyles: i32,
    styles: [u8; 4],
}
#[repr(C)]
#[derive(Default)]
pub struct Lightmap {
    size: [i32; 2],
    shift: i32,
    decoupled: i32,
    vecs: [[f32; 4]; 2],
    unitsper: [f32; 2],
}

fn decoupled(f: &FaceLight, limit: i32) -> Option<Lightmap> {
    if f.lightofs == -1 {
        // Unlit and potentially too wide even at the vanilla scale.
        return Some(Lightmap { size: [1; 2], unitsper: [1.0; 2], decoupled: 1, ..Lightmap::default() });
    }
    let mut lm = Lightmap { size: f.size, vecs: f.vecs, decoupled: 1, ..Lightmap::default() };
    for i in 0..2 {
        let [x, y, z, offset] = f.vecs[i].map(f64::from);
        let len = unsafe { sqrt(x * x + y * y + z * z) };
        if !(1..=limit).contains(&f.size[i]) || !(len > 1e-6 && len < 1e6 && offset.abs() < 1e9) {
            return None;
        }
        lm.unitsper[i] = (1.0 / len) as f32;
    }
    Some(lm)
}

// Returns 0 for the vanilla geometry, 1 for shifted, 2 for independent axes,
// 3 when an unusable override was dropped whole, or a negative error code.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushLighting(
    winding: &Winding, first: i32, count: i32, vecs: &[[f32; 4]; 2], flags: i32, limit: i32,
    mins: &mut [i32; 2], extents: &mut [i32; 2], override_lm: *const FaceLight, lm: *mut Lightmap,
    styles: &mut [u8; 4], lightofs: &mut i64,
) -> i32 {
    let b = match Bounds::measure(winding, first, count, vecs) {
        Ok(b) => b,
        Err(code) => return code,
    };
    let special = flags & 1 != 0; // TEX_SPECIAL
    let fits = |size: &[i32; 2], shift: i32| special || size.iter().all(|&s| (s >> shift) + 1 <= limit);
    if let Some(f) = override_lm.as_ref() {
        let kind = match f.shift {
            -1 if !lm.is_null() && b.grid(4, mins, extents) => {
                // The texture extents bound the face for dynamic lights only.
                if let Some(geometry) = decoupled(f, limit) {
                    lm.write(geometry);
                    2
                } else { 3 }
            }
            4 if b.grid(4, mins, extents) && fits(extents, 4) => 0,
            0..=8 if !lm.is_null() && b.grid(f.shift, mins, extents) && fits(extents, f.shift) => {
                lm.write(Lightmap {
                    size: extents.map(|s| (s >> f.shift) + 1),
                    shift: f.shift, ..Lightmap::default()
                });
                1
            }
            _ => 3,
        };
        if kind != 3 {
            *lightofs = f.lightofs;
            if f.hasstyles != 0 { *styles = f.styles; }
            return kind;
        }
    }
    if !b.grid(4, mins, extents) || !fits(extents, 4) { return -4; }
    if override_lm.is_null() { 0 } else { 3 }
}

// TEX_SPECIAL extents are unbounded. Count in 64 bits, including every style
// up to the terminator, before C forms a pointer into its RGB sample array.
#[no_mangle]
pub extern "C" fn CL_BrushSamples(width: i32, height: i32, styles: &[u8; 4], offset: i64, samples: c_long) -> i32 {
    let maps = styles.iter().take_while(|&&s| s != 255).count() as u64;
    let size = width as u64 * height as u64 * maps;
    (offset >= 0 && offset <= samples as i64 && size <= (samples as i64 - offset) as u64) as i32
}

// .vis records are 32-byte names followed by their payload length. Stop on
// a malformed record instead of seeking into a neighbour or out of a pak.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushVisHeader(data: *const u8, left: c_long, name: *const c_char) -> i32 {
    let p = slice::from_raw_parts(data, 36);
    let len = int(p, 32);
    if len <= 0 || len as c_long > left { return 0; }
    let n = p[..31].iter().position(|&b| b == 0).unwrap_or(31);
    if p[..n].eq_ignore_ascii_case(CStr::from_ptr(name).to_bytes()) { len } else { -len }
}

#[no_mangle]
pub extern "C" fn CL_BrushVisLength(data: &[u8; 4], left: i32, leaves: i32) -> i32 {
    let n = i32::from_le_bytes(*data);
    let reserve = if leaves == 0 { 4 } else { 0 };
    if n <= 0 || n > left - 4 - reserve || (leaves != 0 && n % 28 != 0) { 0 } else { n }
}

#[repr(C)]
pub struct Node {
    contents: i32,
    visframe: i32,
    bounds: [f32; 6],
    parent: *mut Node,
    plane: *mut Plane,
    children: [*mut Node; 2],
    surfaces: [u32; 2],
}
#[repr(C)]
pub struct Leaf {
    contents: i32,
    visframe: i32,
    bounds: [f32; 6],
    parent: *mut Node,
    vis: *mut u8,
    efrags: *mut c_void,
    marks: *mut *mut u8,
    count: i32,
    key: i32,
    ambient: [u8; 4],
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushLeaves(
    data: *const u8, count: i32, stride: i32, out: *mut Leaf, vis: *mut u8, vislen: i32,
    marks: *mut *mut u8, nmarks: i32, flags_offset: usize, underwater: i32,
) -> i32 {
    let w = stride as usize;
    for (i, p) in slice::from_raw_parts(data, count as usize * w).chunks_exact(w).enumerate() {
        let [contents, offset] = pair(p, 0, true);
        let wide = w == 44;
        let [first, n] = unsigned_pair(p, if wide { 32 } else { 20 }, wide);
        // Unvised compilers may leave the offset at zero with no lump.
        let no_vis = offset == -1 || (vislen == 0 && offset == 0);
        if contents >= 0 || !span(first as i32, n as i32, nmarks)
            || (!no_vis && !(0..vislen).contains(&offset)) { return 0; }
        let leaf = out.add(i);
        (*leaf).contents = contents;
        (*leaf).bounds = bounds(p, 8, wide);
        (*leaf).vis = if no_vis { ptr::null_mut() } else { vis.add(offset as usize) };
        (*leaf).marks = marks.add(first as usize);
        (*leaf).count = n as i32;
        (*leaf).ambient.copy_from_slice(&p[w - 4..]);
    }
    // A failed sidecar must not leave any underwater flags behind.
    if underwater != 0 {
        for leaf in slice::from_raw_parts(out, count as usize) {
            if leaf.contents != -1 {
                for &s in slice::from_raw_parts(leaf.marks, leaf.count as usize) {
                    *s.add(flags_offset).cast::<i32>() |= underwater;
                }
            }
        }
    }
    1
}

// ENABLE_BSP2 changes the in-memory clipnode width, even for a v29 disk BSP.
unsafe fn clip(out: *mut i32, wide: bool, i: usize, plane: i32, children: [i32; 2]) {
    if wide {
        out.cast::<[i32; 3]>().add(i).write([plane, children[0], children[1]]);
    } else {
        let p = out.add(i * 2);
        p.write(plane);
        p.add(1).cast::<[i16; 2]>().write(children.map(|x| x as i16));
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushClips(
    data: *const u8, step: &Step, out: *mut i32, wide_out: i32, nplanes: i32,
) -> i32 {
    let w = step.stride as usize;
    for (i, p) in slice::from_raw_parts(data, step.count as usize * w).chunks_exact(w).enumerate() {
        let plane = int(p, 0);
        let children = pair(p, 4, w == 12);
        if !(0..nplanes).contains(&plane) || children.iter().any(|&c| c >= step.count) { return 0; }
        clip(out, wide_out != 0, i, plane, children);
    }
    1
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushNodes(
    data: *const u8, step: &Step, nodes: *mut Node, planes: *mut Plane, nplanes: i32,
    leaves: *mut Leaf, nleaves: i32, nfaces: i32, hull0: *mut i32, wide_out: i32,
) -> i32 {
    let w = step.stride as usize;
    let wide = w == 44;
    if step.count == 0 { return 0; }
    for (i, p) in slice::from_raw_parts(data, step.count as usize * w).chunks_exact(w).enumerate() {
        let plane = int(p, 0);
        let faces = unsigned_pair(p, if wide { 36 } else { 20 }, wide);
        if !(0..nplanes).contains(&plane) || !span(faces[0] as i32, faces[1] as i32, nfaces) { return 0; }
        let node = nodes.add(i);
        (*node).bounds = bounds(p, if wide { 12 } else { 8 }, wide);
        (*node).surfaces = faces;
        (*node).plane = planes.add(plane as usize);
        let mut children = pair(p, 4, wide);
        for (j, child) in children.iter_mut().enumerate() {
            if *child >= step.count || *child < -nleaves { return 0; }
            (*node).children[j] = if *child >= 0 {
                nodes.add(*child as usize)
            } else {
                let leaf = leaves.add((! *child) as usize);
                *child = (*leaf).contents; // point hull uses contents, not leaf numbers
                leaf.cast()
            };
        }
        clip(hull0, wide_out != 0, i, plane, children);
    }
    // Thread the DFS through the parent field. During loading visframe is
    // scratch: child cursor, then visited. This also rejects cycles without
    // letting file-controlled depth consume the native stack. The shared
    // solid leaf keeps the last parent, as in Mod_SetParent.
    let mut node = nodes;
    while !node.is_null() {
        let j = (*node).visframe as usize;
        if j == 2 {
            node = (*node).parent;
            continue;
        }
        (*node).visframe += 1;
        let child = (*node).children[j];
        if *child.cast::<i32>() < 0 {
            (*child.cast::<Leaf>()).parent = node;
        } else {
            if (*child).visframe != 0 { return 0; }
            (*child).parent = node;
            node = child;
        }
    }
    for node in slice::from_raw_parts_mut(nodes, step.count as usize) { node.visframe = 0; }
    1
}

#[repr(C)]
pub struct Model {
    mins: [f32; 3],
    maxs: [f32; 3],
    origin: [f32; 3],
    heads: [i32; 8],
    visleafs: i32,
    first: i32,
    count: i32,
}

// bsp_submodels.h: Quake has four headnodes, Hexen II eight. For a multiple
// of 320 only choose Quake if its records are plausible and Hexen II's aren't.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushModelStride(
    data: *const u8, len: i32, nfaces: i32, nleaves: i32, nnodes: i32, nclips: i32,
) -> i32 {
    if len % 80 != 0 { return if len % 64 == 0 { 64 } else { 0 }; }
    if len % 64 != 0 { return 80; }
    let records = slice::from_raw_parts(data, len as usize);
    let plausible = |w| records.chunks_exact(w).all(|p| {
        (0..9).all(|j| float(p, 4 * j).abs() < 1e9)
            && (-1 - nleaves..nnodes).contains(&int(p, 36))
            && (1..=if w == 64 { 2 } else { 5 }).all(|j| (-15..nclips).contains(&int(p, 36 + 4 * j)))
            && (0..=nleaves).contains(&int(p, w - 12))
            && span(int(p, w - 8), int(p, w - 4), nfaces)
    });
    if !plausible(80) && plausible(64) { 64 } else { 80 }
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushModels(
    data: *const u8, count: i32, stride: i32, out: *mut Model, nnodes: i32, nfaces: i32, nleaves: i32,
) -> i32 {
    let w = stride as usize;
    for (i, p) in slice::from_raw_parts(data, count as usize * w).chunks_exact(w).enumerate() {
        let heads = core::array::from_fn(|j| int(p, 36 + 4 * if w == 64 { j.min(1) } else { j }));
        if i == 0 && !(0..nnodes).contains(&heads[0]) { return -1; }
        let [first, count] = pair(p, w - 8, true);
        let visleafs = int(p, w - 12);
        if !span(first, count, nfaces) || !(0..=nleaves).contains(&visleafs) { return 0; }
        out.add(i).write(Model {
            mins: vec3(p, 0).map(|x| x - 1.0), maxs: vec3(p, 12).map(|x| x + 1.0),
            origin: vec3(p, 24), heads, visleafs, first, count,
        });
    }
    1
}

#[repr(C)]
pub struct Hull {
    clips: *mut c_void,
    planes: *mut Plane,
    first: i32,
    last: i32,
    mins: [f32; 3],
    maxs: [f32; 3],
}

#[no_mangle]
pub unsafe extern "C" fn CL_BrushHulls(
    hulls: &mut [Hull; 8], model: &Model, planes: *mut Plane, clips: *mut c_void,
    nnodes: i32, nclips: i32, quake: i32,
) -> f32 {
    // Hull 0's nodes and hull 4's target-specific bounds were supplied by C.
    let boxes = [
        ([-16., -16., -24.], [16., 16., 32.]),
        ([-24., -24., -20.], [24., 24., 20.]),
        ([-16., -16., -12.], [16., 16., 16.]),
        (hulls[4].mins, hulls[4].maxs),
        ([-48., -48., -50.], [48., 48., 50.]),
    ];
    for (i, hull) in hulls.iter_mut().enumerate() {
        hull.first = model.heads[i];
        hull.last = if i == 0 { nnodes } else { nclips } - 1;
        if i <= 5 { hull.planes = planes; }
        if (1..=5).contains(&i) {
            hull.clips = clips;
            (hull.mins, hull.maxs) = boxes[if quake != 0 { 0 } else { i - 1 }];
        }
    }
    CL_BrushRadius(&model.mins, &model.maxs)
}

#[no_mangle]
pub extern "C" fn CL_BrushRadius(mins: &[f32; 3], maxs: &[f32; 3]) -> f32 {
    let corner: [f32; 3] = core::array::from_fn(|i| {
        let a = mins[i].abs();
        let b = maxs[i].abs();
        if a > b { a } else { b }
    });
    length(&corner)
}
