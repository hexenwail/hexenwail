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
use core::mem::MaybeUninit;
use core::{ptr, slice};
use crate::brush_types::{Leaf, Node, Plane};
use crate::bspx::FaceLight;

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
/// # Safety
/// For a complete header, data supplies the first 124 bytes of the len-byte
/// file. h and steps are separate writable storage for one header and LUMPS
/// steps, outside the file; neither needs to be initialized.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushPlan(
    data: *const u8, len: c_long, allow_bsp2: i32, h: *mut Header, steps: *mut Step,
) -> i32 {
    if len < 124 { return -1; }
    // SAFETY: the length check covers the entire fixed-width header.
    let bytes = unsafe { slice::from_raw_parts(data, 124) };
    // SAFETY: C reserves distinct stack slots, initially uninitialized.
    let h = unsafe { &mut *h.cast::<MaybeUninit<Header>>() };
    // SAFETY: both supported headers have exactly LUMPS steps.
    let steps = unsafe { &mut *steps.cast::<[MaybeUninit<Step>; LUMPS]>() };
    plan(bytes, len, allow_bsp2, h, steps)
}

#[forbid(unsafe_code)]
fn plan(
    bytes: &[u8], len: c_long, allow_bsp2: i32,
    h: &mut MaybeUninit<Header>, steps: &mut [MaybeUninit<Step>; LUMPS],
) -> i32 {
    let version = int(bytes, 0);
    let h = h.write(Header {
        version,
        lumps: core::array::from_fn(|i| pair(bytes, 4 + 8 * i, true)),
    });
    let wide = version == BSP2 && allow_bsp2 != 0;
    if version != 29 && !wide { return -2; }
    for (i, &[start, size]) in h.lumps.iter().enumerate() {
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
        let len = h.lumps[lump][1];
        let count = if len % stride == 0 { len / stride } else { -1 };
        steps[j].write(Step { lump: lump as i32, count, stride });
    }
    0
}

#[repr(C)]
pub struct Edge {
    v: [u32; 2],
    cached: u32,
}
// C allocates count records using the corresponding native sizeof. The
// extra edge and plane slots are intentionally left at the hunk's zeroes.
/// # Safety
/// step is a validated, nonnegative array step; data covers its disk
/// records. out is a separate, aligned native array for step.count records
/// of the selected kind. For MARKS, surfaces spans nfaces surface_size-byte
/// records and remains live as long as the resulting marks.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushArray(
    step: &Step, data: *const u8, out: *mut c_void, surfaces: *mut u8, surface_size: usize, nfaces: i32,
) -> i32 {
    let width = step.stride as usize;
    // SAFETY: the accepted step's product is the checked lump length.
    let records = unsafe { slice::from_raw_parts(data, step.count as usize * width) };
    match step.lump as usize {
        VERTICES => for (i, p) in records.chunks_exact(12).enumerate() {
            // SAFETY: each 12-byte input maps to one allocated vertex.
            unsafe { out.cast::<[f32; 3]>().add(i).write(vec3(p, 0)) };
        },
        EDGES => for (i, p) in records.chunks_exact(width).enumerate() {
            // SAFETY: both disk widths map to the same native edge; keep
            // the hunk's cached field and extra slot untouched.
            unsafe { (*out.cast::<Edge>().add(i)).v = unsigned_pair(p, 0, width == 8) };
        },
        SURFEDGES => for (i, p) in records.chunks_exact(4).enumerate() {
            // SAFETY: the surfedge array holds one integer per word.
            unsafe { out.cast::<i32>().add(i).write(int(p, 0)) };
        },
        PLANES => for (i, p) in records.chunks_exact(20).enumerate() {
            let normal = vec3(p, 0);
            let mut signbits = 0;
            for (axis, &x) in normal.iter().enumerate() {
                if x < 0.0 { signbits |= 1 << axis; }
            }
            let plane = Plane {
                normal, dist: float(p, 12), kind: int(p, 16) as u8, signbits, pad: [0; 2],
            };
            // SAFETY: only initialize the first step.count plane slots.
            unsafe { out.cast::<Plane>().add(i).write(plane) };
        },
        MARKS => for (i, p) in records.chunks_exact(width).enumerate() {
            let index = if width == 4 { int(p, 0) } else { short(p, 0) as u16 as i32 };
            if !(0..nfaces).contains(&index) { return 0; }
            let surface = surfaces.wrapping_add(index as usize * surface_size);
            // SAFETY: each mark has one pointer slot; index is in nfaces.
            unsafe { out.cast::<*mut u8>().add(i).write(surface) };
        },
        _ => return 0,
    }
    1
}

fn length(v: &[f32]) -> f32 {
    let squared = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    // SAFETY: C libm sqrt takes any double by value.
    unsafe { sqrt(squared as f64) as f32 }
}

/// # Safety
/// data is one 40-byte texinfo record. Non-null textures has count readable
/// entries. vecs, texture, flags and non-null mipadjust are separate writable
/// outputs disjoint from inputs; vecs is initialized by the hunk.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushTexinfo(
    data: *const u8, vecs: &mut [[f32; 4]; 2], mipadjust: *mut f32,
    textures: *const *mut c_void, count: i32, missing: *mut c_void,
    texture: *mut *mut c_void, flags: *mut i32,
) -> i32 {
    // SAFETY: texinfo has the same width in both disk formats.
    let p = unsafe { slice::from_raw_parts(data, 40) };
    for (i, row) in vecs.iter_mut().enumerate() {
        *row = core::array::from_fn(|j| float(p, 16 * i + 4 * j));
    }
    if !mipadjust.is_null() {
        let avg = ((length(&vecs[0]) + length(&vecs[1])) / 2.0) as f64;
        let scale = if avg < 0.32 { 4.0 } else if avg < 0.49 { 3.0 } else if avg < 0.99 { 2.0 } else { 1.0 };
        // SAFETY: a non-null adjustment selects the software output slot.
        unsafe { mipadjust.write(scale) };
    }
    if !textures.is_null() {
        let index = int(p, 32);
        if !(0..count).contains(&index) { return 0; }
        // SAFETY: index lies in the supplied texture table.
        let t = unsafe { *textures.add(index as usize) };
        if !t.is_null() {
            // SAFETY: the separate texture and flags fields are writable.
            unsafe {
                texture.write(t);
                flags.write(int(p, 36));
            }
            return 1;
        }
    }
    // SAFETY: the same output slots are present on the fallback path.
    unsafe {
        texture.write(missing);
        flags.write(0);
    }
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

/// # Safety
/// data contains one planned 20- or 28-byte face, and out is a separate
/// writable native face descriptor.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushFace(
    data: *const u8, stride: i32, nplanes: i32, ntexinfo: i32, out: *mut Face,
) -> i32 {
    let wide = stride == 28;
    // SAFETY: stride is the selected disk face width.
    let p = unsafe { slice::from_raw_parts(data, stride as usize) };
    let [plane, side] = pair(p, 0, wide);
    let first = int(p, if wide { 8 } else { 4 });
    let [count, texinfo] = pair(p, if wide { 12 } else { 8 }, wide);
    if !(0..nplanes).contains(&plane) || !(0..ntexinfo).contains(&texinfo) { return 0; }
    let face = Face {
        plane, flags: if side != 0 { 2 } else { 0 }, // SURF_PLANEBACK
        first, count, texinfo,
        styles: core::array::from_fn(|i| p[p.len() - 8 + i]),
        lightofs: int(p, p.len() - 4),
    };
    // SAFETY: the caller allocated one descriptor for this face.
    unsafe { out.write(face) };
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
    #[forbid(unsafe_code)]
    fn measure(
        surfedges: &[i32], edges: &[Edge], vertices: &[[f32; 3]], vecs: &[[f32; 4]; 2],
    ) -> Result<Self, i32> {
        let mut b = Self { min: [9999999.0; 2], max: [-9999999.0; 2] };
        for &e in surfedges {
            let edge = edges.get(e.unsigned_abs() as usize).ok_or(-2)?;
            // Liquid rim classification uses both endpoints, not just the first.
            if edge.v.iter().any(|&v| v as usize >= vertices.len()) { return Err(-3); }
            let v = vertices[edge.v[(e < 0) as usize] as usize];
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
            // SAFETY: libm accepts any double. Round outwards before scaling.
            let (lo, hi) = unsafe {
                (floor(self.min[i] as f64 / unit) * unit, ceil(self.max[i] as f64 / unit) * unit)
            };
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

// GL's msurflm_t. The software renderer uses the original grid and
// BSPX_MonoSamples, never a shifted or decoupled grid.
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
        // SAFETY: libm sqrt accepts any double; the range check rejects NaNs.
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
/// # Safety
/// winding's three arrays are initialized and readable for their respective
/// nonnegative counts. vecs and non-null override_lm are readable. All
/// outputs are distinct and outside those inputs; referenced outputs are
/// initialized. A non-null lm can hold one native GL lightmap.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushLighting(
    winding: &Winding, first: i32, count: i32, vecs: &[[f32; 4]; 2], flags: i32, limit: i32,
    mins: &mut [i32; 2], extents: &mut [i32; 2], override_lm: *const FaceLight, lm: *mut Lightmap,
    styles: &mut [u8; 4], lightofs: &mut i64,
) -> i32 {
    if count == 0 || !span(first, count, winding.nsurfedges) { return -1; }
    // SAFETY: the face interval is within the loaded surfedge table.
    let surfedges = unsafe { slice::from_raw_parts(winding.surfedges.add(first as usize), count as usize) };
    // SAFETY: the winding carries the native edge and vertex allocations
    // and counts, not file-controlled indices into them.
    let edges = unsafe { slice::from_raw_parts(winding.edges, winding.nedges as usize) };
    // SAFETY: vertices covers the full initialized vertex lump.
    let vertices = unsafe { slice::from_raw_parts(winding.vertices, winding.nvertices as usize) };
    let b = match Bounds::measure(surfedges, edges, vertices, vecs) {
        Ok(b) => b,
        Err(code) => return code,
    };
    let special = flags & 1 != 0; // TEX_SPECIAL
    let fits = |size: &[i32; 2], shift: i32| special || size.iter().all(|&s| (s >> shift) + 1 <= limit);
    // SAFETY: only GL passes a non-null, decoded override for this face.
    if let Some(f) = unsafe { override_lm.as_ref() } {
        let kind = match f.shift {
            -1 if !lm.is_null() && b.grid(4, mins, extents) => {
                // The texture extents bound the face for dynamic lights only.
                if let Some(geometry) = decoupled(f, limit) {
                    // SAFETY: the guard selected a writable GL slot.
                    unsafe { lm.write(geometry) };
                    2
                } else { 3 }
            }
            4 if b.grid(4, mins, extents) && fits(extents, 4) => 0,
            0..=8 if !lm.is_null() && b.grid(f.shift, mins, extents) && fits(extents, f.shift) => {
                let geometry = Lightmap {
                    size: extents.map(|s| (s >> f.shift) + 1),
                    shift: f.shift, ..Lightmap::default()
                };
                // SAFETY: the shifted-grid arm also requires a GL slot.
                unsafe { lm.write(geometry) };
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
/// # Safety
/// data contains a complete 36-byte record header, left counts bytes
/// after it, and name is a live C string.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushVisHeader(data: *const u8, left: c_long, name: *const c_char) -> i32 {
    // SAFETY: C read the whole header before passing the remaining length.
    let p = unsafe { slice::from_raw_parts(data, 36) };
    let len = int(p, 32);
    if len <= 0 || len as c_long > left { return 0; }
    let n = p[..31].iter().position(|&b| b == 0).unwrap_or(31);
    // SAFETY: the caller supplies a terminated map name.
    let name = unsafe { CStr::from_ptr(name) };
    if p[..n].eq_ignore_ascii_case(name.to_bytes()) { len } else { -len }
}

#[no_mangle]
pub extern "C" fn CL_BrushVisLength(data: &[u8; 4], left: i32, leaves: i32) -> i32 {
    let n = i32::from_le_bytes(*data);
    let reserve = if leaves == 0 { 4 } else { 0 };
    if n <= 0 || n > left - 4 - reserve || (leaves != 0 && n % 28 != 0) { 0 } else { n }
}

/// # Safety
/// data spans count planned leaf records (28 or 44 bytes). out is a
/// separate zeroed hunk of count leaves. vis and marks are the live vislen
/// bytes and nmarks pointers, respectively. If underwater is nonzero each
/// mark targets a surface with an exclusively writable, initialized i32 at
/// flags_offset; these fields are disjoint from the arrays.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushLeaves(
    data: *const u8, count: i32, stride: i32, out: *mut Leaf, vis: *mut u8, vislen: i32,
    marks: *mut *mut u8, nmarks: i32, flags_offset: usize, underwater: i32,
) -> i32 {
    let w = stride as usize;
    // SAFETY: the accepted lump or sidecar bounded the record product.
    let bytes = unsafe { slice::from_raw_parts(data, count as usize * w) };
    // SAFETY: C allocates and clears all count native leaves.
    let leaves = unsafe { slice::from_raw_parts_mut(out, count as usize) };
    for (leaf, p) in leaves.iter_mut().zip(bytes.chunks_exact(w)) {
        let [contents, offset] = pair(p, 0, true);
        let wide = w == 44;
        let [first, n] = unsigned_pair(p, if wide { 32 } else { 20 }, wide);
        // Unvised compilers may leave the offset at zero with no lump.
        let no_vis = offset == -1 || (vislen == 0 && offset == 0);
        if contents >= 0 || !span(first as i32, n as i32, nmarks)
            || (!no_vis && !(0..vislen).contains(&offset)) { return 0; }
        leaf.contents = contents;
        leaf.bounds = bounds(p, 8, wide);
        leaf.vis = if no_vis { ptr::null_mut() } else { vis.wrapping_add(offset as usize) };
        leaf.marks = marks.wrapping_add(first as usize);
        leaf.count = n as i32;
        leaf.ambient.copy_from_slice(&p[w - 4..]);
    }
    // A failed sidecar must not leave any underwater flags behind.
    if underwater != 0 {
        for leaf in leaves {
            if leaf.contents != -1 && leaf.count != 0 {
                // SAFETY: the entire mark span was checked against nmarks.
                let surfaces = unsafe { slice::from_raw_parts(leaf.marks, leaf.count as usize) };
                for &s in surfaces {
                    // SAFETY: C supplies the native flags offset; marks were
                    // validated against the surface array by CL_BrushArray.
                    unsafe { *s.add(flags_offset).cast::<i32>() |= underwater };
                }
            }
        }
    }
    1
}

// ENABLE_BSP2 changes the in-memory clipnode width, even for a v29 disk BSP.
#[repr(C)]
struct Clip<T> {
    plane: i32,
    children: [T; 2],
}

enum Clips<'a> {
    Wide(&'a mut [MaybeUninit<Clip<i32>>]),
    Narrow(&'a mut [MaybeUninit<Clip<i16>>]),
}

/// # Safety
/// out exclusively supplies count native mclipnode_t slots. wide selects
/// the actual native layout; these slots may be uninitialized.
unsafe fn clips<'a>(out: *mut i32, wide: bool, count: usize) -> Clips<'a> {
    if wide {
        // SAFETY: BSP2 builds allocate three i32s per native node.
        Clips::Wide(unsafe { slice::from_raw_parts_mut(out.cast(), count) })
    } else {
        // SAFETY: classic builds allocate an i32 and two i16s per node.
        Clips::Narrow(unsafe { slice::from_raw_parts_mut(out.cast(), count) })
    }
}

#[forbid(unsafe_code)]
impl Clips<'_> {
    fn write(&mut self, i: usize, plane: i32, children: [i32; 2]) {
        match self {
            Self::Wide(out) => { out[i].write(Clip { plane, children }); }
            Self::Narrow(out) => { out[i].write(Clip { plane, children: children.map(|x| x as i16) }); }
        }
    }
}

/// # Safety
/// step is a validated clipnode step. data covers its complete records and
/// out is a separate array of step.count native nodes selected by wide_out.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushClips(
    data: *const u8, step: &Step, out: *mut i32, wide_out: i32, nplanes: i32,
) -> i32 {
    let w = step.stride as usize;
    // SAFETY: the plan checked the disk width and complete lump size.
    let bytes = unsafe { slice::from_raw_parts(data, step.count as usize * w) };
    // SAFETY: C selects the native width independently from the file.
    let mut out = unsafe { clips(out, wide_out != 0, step.count as usize) };
    for (i, p) in bytes.chunks_exact(w).enumerate() {
        let plane = int(p, 0);
        let children = pair(p, 4, w == 12);
        if !(0..nplanes).contains(&plane) || children.iter().any(|&c| c >= step.count) { return 0; }
        out.write(i, plane, children);
    }
    1
}

/// # Safety
/// step selects the complete node lump at data. nodes is a zeroed hunk
/// of step.count nodes and hull0 has the same number of wide_out-selected
/// native clips. planes and leaves are the loaded arrays of nplanes and
/// nleaves elements. Arrays are separate; nodes, leaves and hull0 are
/// exclusive. Keep the linked arrays live together.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushNodes(
    data: *const u8, step: &Step, nodes: *mut Node, planes: *mut Plane, nplanes: i32,
    leaves: *mut Leaf, nleaves: i32, nfaces: i32, hull0: *mut i32, wide_out: i32,
) -> i32 {
    let w = step.stride as usize;
    let wide = w == 44;
    if step.count == 0 { return 0; }
    // SAFETY: the plan bounded the disk records and their total length.
    let bytes = unsafe { slice::from_raw_parts(data, step.count as usize * w) };
    // SAFETY: the caller supplied a native point-hull slot per disk node.
    let mut hull = unsafe { clips(hull0, wide_out != 0, step.count as usize) };
    // SAFETY: nodes and leaves are distinct initialized hunk arrays.
    let tree = unsafe { slice::from_raw_parts_mut(nodes, step.count as usize) };
    // SAFETY: nleaves is the actual loaded count, including sidecar leaves.
    let leafs = unsafe { slice::from_raw_parts_mut(leaves, nleaves as usize) };
    for (i, p) in bytes.chunks_exact(w).enumerate() {
        let plane = int(p, 0);
        let faces = unsigned_pair(p, if wide { 36 } else { 20 }, wide);
        if !(0..nplanes).contains(&plane) || !span(faces[0] as i32, faces[1] as i32, nfaces) { return 0; }
        let node = &mut tree[i];
        node.bounds = bounds(p, if wide { 12 } else { 8 }, wide);
        node.surfaces = faces;
        node.plane = planes.wrapping_add(plane as usize);
        let mut children = pair(p, 4, wide);
        for (j, child) in children.iter_mut().enumerate() {
            if *child >= step.count || *child < -nleaves { return 0; }
            node.children[j] = if *child >= 0 {
                nodes.wrapping_add(*child as usize)
            } else {
                let index = (!*child) as usize;
                *child = leafs[index].contents; // point hull uses contents, not leaf numbers
                leaves.wrapping_add(index).cast()
            };
        }
        hull.write(i, plane, children);
    }
    parents(tree, leafs, nodes, bytes, w)
}

// Traverse the checked disk indices, not the mixed node/leaf pointers.
// During loading contents holds a parent index and visframe is the child
// cursor, then the visited marker. A node can only be entered once: two
// children and one ascent per node bound the walk without a depth stack.
#[forbid(unsafe_code)]
fn parents(tree: &mut [Node], leaves: &mut [Leaf], base: *mut Node, bytes: &[u8], w: usize) -> i32 {
    let mut i = 0;
    for _ in 0..tree.len() * 3 {
        let j = tree[i].visframe as usize;
        if j == 2 {
            if i == 0 {
                for node in tree {
                    node.visframe = 0;
                    node.contents = 0;
                }
                return 1;
            }
            i = tree[i].contents as usize;
            continue;
        }
        tree[i].visframe += 1;
        let start = i * w + 4;
        let child = if w == 44 { int(bytes, start + j * 4) } else { short(bytes, start + j * 2) };
        let parent = base.wrapping_add(i);
        if child < 0 {
            // Shared solid leaves keep their last parent, as in Mod_SetParent.
            leaves[(!child) as usize].parent = parent;
        } else {
            let next = child as usize;
            if tree[next].visframe != 0 { return 0; }
            tree[next].parent = parent;
            tree[next].contents = i as i32;
            i = next;
        }
    }
    0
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
/// # Safety
/// data supplies the complete len-byte submodel lump; counts are the
/// nonnegative sizes of the loaded arrays.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushModelStride(
    data: *const u8, len: i32, nfaces: i32, nleaves: i32, nnodes: i32, nclips: i32,
) -> i32 {
    if len % 80 != 0 { return if len % 64 == 0 { 64 } else { 0 }; }
    if len % 64 != 0 { return 80; }
    // SAFETY: the entire ambiguous lump is live during both inspections.
    let records = unsafe { slice::from_raw_parts(data, len as usize) };
    let plausible = |w| records.chunks_exact(w).all(|p| {
        (0..9).all(|j| float(p, 4 * j).abs() < 1e9)
            && (-1 - nleaves..nnodes).contains(&int(p, 36))
            && (1..=if w == 64 { 2 } else { 5 }).all(|j| (-15..nclips).contains(&int(p, 36 + 4 * j)))
            && (0..=nleaves).contains(&int(p, w - 12))
            && span(int(p, w - 8), int(p, w - 4), nfaces)
    });
    if !plausible(80) && plausible(64) { 64 } else { 80 }
}

/// # Safety
/// data supplies count records at the selected 64- or 80-byte stride,
/// and out is disjoint writable storage for count native models.
#[no_mangle]
pub unsafe extern "C" fn CL_BrushModels(
    data: *const u8, count: i32, stride: i32, out: *mut Model, nnodes: i32, nfaces: i32, nleaves: i32,
) -> i32 {
    let w = stride as usize;
    // SAFETY: the selected stride divides the checked submodel lump.
    let bytes = unsafe { slice::from_raw_parts(data, count as usize * w) };
    // SAFETY: C allocates one possibly uninitialized model per record.
    let out = unsafe { slice::from_raw_parts_mut(out.cast::<MaybeUninit<Model>>(), count as usize) };
    for (i, p) in bytes.chunks_exact(w).enumerate() {
        let heads = core::array::from_fn(|j| int(p, 36 + 4 * if w == 64 { j.min(1) } else { j }));
        if i == 0 && !(0..nnodes).contains(&heads[0]) { return -1; }
        let [first, count] = pair(p, w - 8, true);
        let visleafs = int(p, w - 12);
        if !span(first, count, nfaces) || !(0..=nleaves).contains(&visleafs) { return 0; }
        out[i].write(Model {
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

/// # Safety
/// hulls exclusively supplies eight initialized hulls disjoint from model.
/// planes and clips identify the corresponding native tables, which must
/// remain live while C uses the resulting hulls.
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
