// SPDX-License-Identifier: GPL-2.0-or-later
// BSP visibility, frustum clipping and world submission for GL, GLES and software.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// Safety: the renderer supplies a loaded client BSP, live view state and native
// offsets from render_vis.h. Node and leaf share the prefix through parent;
// only inspect the rest after checking contents. Surface, entity and clip-plane
// links may alias and are mutated during submission, so keep them as pointers.
// The only callbacks read a cached PVS, rasterize one face or update its atlas
// tile. Report fatal diagnostics to C after unwinding the walk normally.

use crate::brush_types::{Leaf, Node, Plane};
use core::{array, ffi::c_void, ptr};

type Vec3 = [f32; 3];
type Bounds = [f32; 6];
const SOLID: i32 = -2;
const SKY: i32 = -6;
const PLANEBACK: i32 = 2;
const DRAWTURB: i32 = 0x10;
const UNDERWATER: i32 = 0x200;
const FULLY_CLIPPED: i32 = 16;
const EPSILON: f64 = 0.01;

// A software submodel needs clipping at its first visible splitter, or
// just the ordering key of the single visible leaf containing the box.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_TopNode(
    mut node: *mut Node, visframe: i32, bounds: *mut f32,
    box_side: unsafe extern "C" fn(*mut f32, *mut f32, *mut Plane) -> i32,
) -> *mut Node {
    while (*node).visframe == visframe && (*node).contents != SOLID {
        if (*node).contents < 0 { return node; }
        let p = (*node).plane;
        let axis = (*p).kind as usize;
        let sides = if axis < 3 {
            if (*p).dist <= *bounds.add(axis) { 1 }
            else if (*p).dist >= *bounds.add(axis + 3) { 2 }
            else { 3 }
        } else {
            box_side(bounds, bounds.add(3), p)
        };
        if sides == 3 { return node; }
        node = (*node).children[(sides & 1 == 0) as usize];
    }
    ptr::null_mut()
}

extern "C" {
    fn sin(x: f64) -> f64;
    fn cos(x: f64) -> f64;
    fn sqrt(x: f64) -> f64;
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_InitEfrags(leaves: *mut Leaf, count: i32) {
    // A reused world still points into the fragment pool CL_ClearState recycled.
    for i in 1..=count {
        (*leaves.add(i as usize)).efrags = ptr::null_mut();
    }
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_MarkLeaves(
    world: *mut c_void, leaves: *mut Leaf, count: i32, eye: *mut Leaf, old: *mut Leaf,
    novis: i32, mirror: i32, water: i32, previous: &mut i32, stamp: &mut i32,
    row: unsafe extern "C" fn(*mut Leaf, *mut c_void) -> *const u8,
) {
    // Reflections reuse the main view. A map change clears old, even when
    // r_novis stays set; a stationary camera can change PVS mode in place.
    let all = novis != 0;
    if mirror != 0 || water != 0 || (!old.is_null() && (*previous != 0) == all && (all || old == eye)) {
        return;
    }
    *previous = all as i32;
    *stamp = stamp.wrapping_add(1);
    let vis = if all { ptr::null() } else { row(eye, world) };
    let mut base = 0;
    while base < count {
        let left = count - base;
        let mut bits = u32::MAX;
        if !vis.is_null() {
            let p = vis.add(base as usize / 8);
            bits = if left >= 32 {
                u32::from_le(p.cast::<u32>().read_unaligned())
            } else {
                let mut tail = 0;
                for j in 0..(left + 7) / 8 {
                    tail |= (*p.add(j as usize) as u32) << (j * 8);
                }
                tail
            };
        }
        if left < 32 {
            bits &= (1 << left) - 1;
        }
        while bits != 0 {
            // PVS bit 0 names leaf 1; leaf 0 is solid.
            let leaf = leaves.add(base as usize + bits.trailing_zeros() as usize + 1);
            (*leaf).visframe = *stamp;
            let mut node = (*leaf).parent;
            while !node.is_null() && (*node).visframe != *stamp {
                (*node).visframe = *stamp;
                node = (*node).parent;
            }
            bits &= bits - 1;
        }
        base += 32;
    }
}

#[inline]
fn dot(a: Vec3, b: Vec3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

#[inline]
fn beyond(b: &Bounds, eye: Vec3, clip_sq: f32) -> bool {
    // A subtree may reach the eye even when its centre is far away.
    let d = array::from_fn(|i| {
        eye[i] - if eye[i] < b[i] { b[i] } else if eye[i] > b[i + 3] { b[i + 3] } else { eye[i] }
    });
    dot(d, d) > clip_sq
}

#[inline]
fn in_range(bounds: &Bounds, eye: Vec3, clip_sq: f32) -> bool {
    let farthest = array::from_fn(|i| (eye[i] - bounds[i]).max(bounds[i + 3] - eye[i]));
    dot(farthest, farthest) <= clip_sq
}

#[repr(C)]
pub struct Cache {
    visframe: i32,
    novis: i32,
    oldsky: i32,
    whole_world: i32,
    origin: Vec3,
    clip_sq: f32,
    pvs_bounds: Bounds,
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_Mask(
    cache: &mut Cache, leaves: *const Leaf, count: i32, root: &Bounds, eye: &Vec3,
    farclip: f32, visframe: i32, novis: i32, oldsky: i32, last: *const Leaf, mask: *mut u32,
) {
    let oldsky = (oldsky != 0) as i32;
    let same = !last.is_null() && cache.visframe == visframe && cache.oldsky == oldsky;
    let clip_sq = farclip * farclip;
    if same && clip_sq == cache.clip_sq && *eye == cache.origin {
        return;
    }
    let whole = in_range(root, *eye, clip_sq);
    // On a large map the visible leaves alone can still fit. Both views
    // must contain the full set: a previously clipped mask can lack bits
    // even when the new eye is close enough to see every leaf.
    let reuse = same
        && (cache.whole_world != 0 || in_range(&cache.pvs_bounds, cache.origin, cache.clip_sq))
        && (whole || in_range(&cache.pvs_bounds, *eye, clip_sq));
    cache.origin = *eye;
    cache.clip_sq = clip_sq;
    cache.whole_world = whole as i32;
    if reuse {
        return;
    }
    // Defer the union until movement forces a second scan of the same
    // PVS. Cuts, stationary views and small worlds never pay to build it.
    if !same {
        cache.pvs_bounds = [f32::INFINITY, f32::INFINITY, f32::INFINITY,
                            f32::NEG_INFINITY, f32::NEG_INFINITY, f32::NEG_INFINITY];
    }
    let collect = same && cache.pvs_bounds[0] > cache.pvs_bounds[3];
    // Unlike the compressed PVS, the compute shader indexes by leaf number.
    ptr::write_bytes(mask, 0, count as usize / 32 + 1);
    for i in 1..=count as usize {
        let leaf = &*leaves.add(i);
        if leaf.visframe != visframe || (oldsky == 0 && leaf.contents == SKY) {
            continue;
        }
        if collect {
            // Include out-of-range leaves and both endpoints of each axis.
            for corner in leaf.bounds.chunks_exact(3) {
                for axis in 0..3 {
                    cache.pvs_bounds[axis] = cache.pvs_bounds[axis].min(corner[axis]);
                    cache.pvs_bounds[axis + 3] = cache.pvs_bounds[axis + 3].max(corner[axis]);
                }
            }
        }
        if whole || !beyond(&leaf.bounds, *eye, clip_sq) {
            *mask.add(i >> 5) |= 1 << (i & 31);
        }
    }
    cache.visframe = visframe;
    cache.oldsky = oldsky;
    cache.novis = (novis != 0) as i32;
}

#[no_mangle]
pub extern "C" fn RenderVis_WorldPass(
    available: i32, enabled: i32, atlas: i32, texture: u32, draw: i32, mirror: i32,
    water: i32, mirror_index: i32, alpha: f32, cull: i32,
) -> i32 {
    if mirror != 0 || water != 0 {
        return 0; // Do not replace or invalidate the main view's Hi-Z history.
    }
    // The compute path needs atlas UVs and leaves backface rejection to
    // the rasterizer. With culling off a mirror wall's back covers the view.
    if available != 0 && enabled != 0 && atlas != 0 && texture != 0 && draw != 0
        && !(mirror_index >= 0 && alpha != 1.0 && cull == 0)
    { 1 } else { 2 }
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_BuildFrustum(
    origin: &Vec3, forward: &Vec3, right: &Vec3, up: &Vec3, x: f32, y: f32, out: *mut Plane,
) {
    // Preserve the 90-degree shortcut (including unnormalised planes),
    // and the float degree arithmetic before the double libm calls.
    let pair = |angle: f32| {
        let rad = angle as f64 * core::f64::consts::PI / 180.0;
        (cos(rad) as f32, sin(rad) as f32)
    };
    let [h, v] = if x == 90.0 { [(1.0, 1.0); 2] }
        else { [pair(x * 0.5 - 90.0), pair(90.0 - y * 0.5)] };
    for (i, (side, (a, b))) in [(right, h), (right, h), (up, v), (up, v)].into_iter().enumerate() {
        let b = if i & 1 == 0 { b } else { -b };
        let normal = array::from_fn(|j| a * forward[j] + b * side[j]);
        let p = out.add(i);
        (*p).normal = normal;
        (*p).dist = dot(*origin, normal);
        (*p).kind = 5;
        (*p).signbits = (normal[0] < 0.0) as u8 | (((normal[1] < 0.0) as u8) << 1)
            | (((normal[2] < 0.0) as u8) << 2);
    }
}

#[inline]
fn gl_clip<const SUBTREE: bool>(planes: &[Plane; 4], mins: &Vec3, maxs: &Vec3, mut mask: i32) -> i32 {
    for (i, p) in planes.iter().enumerate() {
        if mask & (1 << i) == 0 { continue; }
        let corner = |bits: u8| {
            let v = array::from_fn(|j| if bits & (1 << j) != 0 { mins[j] } else { maxs[j] });
            dot(p.normal, v)
        };
        // GL keeps contact. If even the near corner is inside, neither
        // child needs this plane. Entity boxes only test the far corner.
        if corner(p.signbits) < p.dist { return FULLY_CLIPPED; }
        if SUBTREE && corner(!p.signbits) >= p.dist { mask &= !(1 << i); }
    }
    mask
}

#[no_mangle]
pub extern "C" fn RenderVis_CullBox(planes: &[Plane; 4], mins: &Vec3, maxs: &Vec3) -> i32 {
    (gl_clip::<false>(planes, mins, maxs, 15) == FULLY_CLIPPED) as i32
}

#[repr(C)]
pub struct ClipPlane {
    normal: Vec3,
    dist: f32,
    next: *mut ClipPlane,
    edges: [u8; 4],
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_ScreenEdges(x: f32, y: f32, width: f32, height: f32, out: *mut Plane) {
    let slopes = [
        -1.0 / (x * width) as f64, 1.0 / ((1.0 - x as f64) * width as f64),
        -1.0 / (y * height) as f64, 1.0 / ((1.0 - y as f64) * height as f64),
    ];
    for (i, slope) in slopes.into_iter().enumerate() {
        let mut n = [0.0, 0.0, 1.0];
        n[i / 2] = slope as f32;
        let length = sqrt(dot(n, n) as f64) as f32;
        let scale = (1.0 / length as f64) as f32;
        (*out.add(i)).normal = n.map(|v| v * scale);
        (*out.add(i)).kind = 5;
    }
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_TransformFrustum(
    edges: &[Plane; 4], eye: &Vec3, forward: &Vec3, right: &Vec3, up: &Vec3, out: *mut ClipPlane,
) {
    for (i, plane) in edges.iter().enumerate() {
        let [x, y, z] = plane.normal;
        let n = array::from_fn(|j| -x * right[j] + y * up[j] + z * forward[j]);
        (*out.add(i)).normal = n;
        (*out.add(i)).dist = dot(*eye, n);
    }
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_FrustumIndexes(planes: *const ClipPlane, storage: *mut i32, indexes: *mut *mut i32) {
    for i in 0..4 {
        let p = storage.add(6 * i);
        for j in 0..3 {
            let neg = (*planes.add(i)).normal[j] < 0.0;
            *p.add(j) = if neg { j } else { j + 3 } as i32;
            *p.add(j + 3) = if neg { j + 3 } else { j } as i32;
        }
        *indexes.add(i) = p;
    }
}

#[inline]
unsafe fn soft_clip<const BRUSH: bool>(
    planes: *const ClipPlane, indexes: *const *const i32, bounds: &Bounds, mut flags: i32,
) -> i32 {
    for i in 0..4 {
        if flags & (1 << i) == 0 { continue; }
        let plane = &*planes.add(i);
        let index = *indexes.add(i);
        let distance = |offset| {
            let v = array::from_fn(|j| *bounds.as_ptr().add(*index.add(offset + j) as usize));
            dot(v, plane.normal) as f64 - plane.dist as f64
        };
        if distance(0) <= 0.0 { return FULLY_CLIPPED; }
        let d = distance(3);
        // A brush touching the plane still needs clipping. For a world
        // subtree contact at the nearest corner clears the plane instead.
        if if BRUSH { !(d <= 0.0) } else { d >= 0.0 } {
            flags &= !(1 << i);
        }
    }
    flags
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_Bmodel(
    planes: *const ClipPlane, indexes: *const *const i32, bounds: &Bounds, angles: &Vec3,
    origin: &Vec3, radius: f32,
) -> i32 {
    if *angles == [0.0; 3] {
        return soft_clip::<true>(planes, indexes, bounds, 15);
    }
    let mut flags = 0;
    for i in 0..4 {
        let p = &*planes.add(i);
        let d = dot(*origin, p.normal) as f64 - p.dist as f64;
        if d <= -(radius as f64) { return FULLY_CLIPPED; }
        if d <= radius as f64 { flags |= 1 << i; }
    }
    flags
}

#[repr(C)]
pub struct World {
    surfaces: *mut u8,
    stride: usize,
    flags: usize,
    model: usize,
    stamp: usize,
    kind: usize,
    visible: *mut *mut u8,
    count: *mut i32,
    capacity: i32,
    frame: i32,
    visframe: i32,
    oldsky: i32,
    eye: *const Vec3,
    modelorg: *const Vec3,
    farclip: f32,
}

#[repr(C)]
struct Efrag {
    leaf: *mut Leaf,
    next: *mut Efrag,
    entity: *mut u8,
    entnext: *mut Efrag,
}

enum Error {
    Entity(i32),
    Lightmap,
}

type Status = Result<(), Error>;

unsafe fn report(status: Status, bad: *mut i32) -> i32 {
    match status {
        Ok(()) => 0,
        Err(Error::Entity(kind)) => { *bad = kind; 1 }
        Err(Error::Lightmap) => 2,
    }
}

impl World {
    #[inline]
    unsafe fn leaf(&self, leaf: *mut Leaf, draw: bool) -> Status {
        // Sky drops marks, not entities. A face shared with a playable leaf
        // is still marked when that leaf is visited.
        if draw && ((*leaf).contents != SKY || self.oldsky != 0) {
            for i in 0..(*leaf).count {
                let surface = *(*leaf).marks.add(i as usize);
                *surface.cast::<i32>() = self.frame;
            }
        }
        let mut link = (*leaf).efrags.cast::<Efrag>();
        while !link.is_null() {
            let entity = (*link).entity;
            let model = *entity.add(self.model).cast::<*const u8>();
            let kind = *model.add(self.kind).cast::<i32>();
            if !(0..=2).contains(&kind) { return Err(Error::Entity(kind)); }
            let stamp = entity.add(self.stamp).cast::<i32>();
            if *stamp != self.frame && *self.count < self.capacity {
                *self.visible.add(*self.count as usize) = entity;
                *self.count += 1;
                *stamp = self.frame;
            }
            link = (*link).next;
        }
        Ok(())
    }
}

// Monomorphize the two walks: there is no renderer switch, FFI recursion,
// queue or per-node allocation. Only visible faces reach the native backend.
trait Backend {
    fn skip_opaque_marks(&self) -> bool { false }
    unsafe fn clip(&self, bounds: &Bounds, flags: i32) -> i32;
    unsafe fn advance(&self, leaf: *mut Leaf);
    unsafe fn faces(&self, w: &World, node: *const Node, d: f32, flags: i32) -> Status;
}

// Descend near first and save only the state needed for the faces and
// far child. Recurse once per full block rather than per splitter, so deep
// maps neither need a heap allocation nor lose subtrees at a depth limit.
const PLANES: i32 = 15;
const RANGE: i32 = 32;

unsafe fn walk<B: Backend>(
    w: &World, renderer: &B, mut node: *mut Node, mut mask: i32, draw: bool,
) -> Status {
    let mut pending = [(ptr::null_mut::<Node>(), 0.0, 0); 64];
    let mut depth = 0;
    let clip_sq = w.farclip * w.farclip;
    let skip_opaque = renderer.skip_opaque_marks();
    loop {
        while (*node).contents != SOLID && (*node).visframe == w.visframe {
            let flags = renderer.clip(&(*node).bounds, mask & PLANES);
            if flags == FULLY_CLIPPED { break; }
            let mut range = mask & RANGE;
            if range != 0 {
                if beyond(&(*node).bounds, *w.eye, clip_sq) { break; }
                if (*node).contents >= 0 && in_range(&(*node).bounds, *w.eye, clip_sq) {
                    range = 0; // The entire subtree lies within the far sphere.
                }
            }
            if (*node).contents < 0 {
                // GL's leaf key is set only when every mark is covered.
                // Entity collection still runs, including on sky leaves.
                let mark = draw && !(skip_opaque && (*node.cast::<Leaf>()).key != 0);
                w.leaf(node.cast(), mark)?;
                renderer.advance(node.cast());
                break;
            }
            #[cfg(target_feature = "sse2")]
            sse2::prefetch(w, node, draw && !skip_opaque);
            let p = &*(*node).plane;
            let d = match p.kind {
                0..=2 => (*w.modelorg)[p.kind as usize],
                _ => dot(*w.modelorg, p.normal),
            } - p.dist;
            mask = flags | range;
            pending[depth] = (node, d, mask);
            depth += 1;
            node = (*node).children[(!(d >= 0.0)) as usize];
            if depth == pending.len() {
                walk(w, renderer, node, mask, draw)?;
                break;
            }
        }
        if depth == 0 { return Ok(()); }
        depth -= 1;
        let (parent, d, saved) = pending[depth];
        mask = saved;
        if (*parent).surfaces[1] != 0 {
            if draw { renderer.faces(w, parent, d, mask & PLANES)?; }
            renderer.advance(ptr::null_mut());
        }
        node = (*parent).children[(d >= 0.0) as usize];
    }
}

#[repr(C)]
pub struct Gl {
    texinfo: usize,
    texture: usize,
    surface_chain: usize,
    texture_chain: usize,
    textures: *const *mut u8,
    mirror: i32,
    mirror_index: i32,
    rebuild: Option<unsafe extern "C" fn(*mut u8) -> i32>,
    covered: *const u8,
    keep_stamps: i32,
}

#[cfg(target_feature = "sse2")]
mod sse2 {
    use super::{array, Bounds, Node, Plane, World, FULLY_CLIPPED};
    #[cfg(target_arch = "x86")]
    use core::arch::x86::*;
    #[cfg(target_arch = "x86_64")]
    use core::arch::x86_64::*;

    #[inline]
    pub(super) unsafe fn prefetch(w: &World, node: *const Node, draw: bool) {
        // Both child headers are next in the walk, regardless of plane side.
        for child in (*node).children {
            _mm_prefetch(child.cast(), _MM_HINT_T0);
        }
        let [first, count] = (*node).surfaces;
        if draw && count != 0 {
            _mm_prefetch(w.surfaces.add(first as usize * w.stride).cast(), _MM_HINT_T0);
        }
    }

    // One plane per lane. Use signbits, not an inferred centre/radius,
    // so even exact contacts match the scalar corner tests in gl_clip.
    pub(super) struct Planes {
        normal: [__m128; 3],
        swap: [__m128; 3],
        dist: __m128,
    }

    impl Planes {
        pub(super) unsafe fn new(p: &[Plane; 4]) -> Self {
            Self {
                normal: array::from_fn(|i| _mm_setr_ps(
                    p[0].normal[i], p[1].normal[i], p[2].normal[i], p[3].normal[i],
                )),
                swap: array::from_fn(|i| {
                    let sign = |j: usize| -(((p[j].signbits >> i) & 1) as i32);
                    _mm_castsi128_ps(_mm_setr_epi32(sign(0), sign(1), sign(2), sign(3)))
                }),
                dist: _mm_setr_ps(p[0].dist, p[1].dist, p[2].dist, p[3].dist),
            }
        }

        #[inline]
        pub(super) unsafe fn clip(&self, b: &Bounds, mask: i32) -> i32 {
            let corners = |i: usize| {
                let lo = _mm_mul_ps(self.normal[i], _mm_set1_ps(b[i]));
                let hi = _mm_mul_ps(self.normal[i], _mm_set1_ps(b[i + 3]));
                let swap = _mm_and_ps(self.swap[i], _mm_xor_ps(lo, hi));
                (_mm_xor_ps(hi, swap), _mm_xor_ps(lo, swap))
            };
            let (x, u) = corners(0);
            let (y, v) = corners(1);
            let (z, w) = corners(2);
            let far = _mm_add_ps(_mm_add_ps(x, y), z);
            if _mm_movemask_ps(_mm_cmplt_ps(far, self.dist)) & mask != 0 {
                return FULLY_CLIPPED;
            }
            let near = _mm_add_ps(_mm_add_ps(u, v), w);
            mask & !_mm_movemask_ps(_mm_cmpge_ps(near, self.dist))
        }
    }
}

struct Hardware<'a> {
    gl: &'a Gl,
    #[cfg(target_feature = "sse2")]
    planes: sse2::Planes,
    #[cfg(not(target_feature = "sse2"))]
    planes: &'a [Plane; 4],
}

impl<'a> Hardware<'a> {
    unsafe fn new(gl: &'a Gl, planes: &'a [Plane; 4]) -> Self {
        #[cfg(target_feature = "sse2")]
        let planes = sse2::Planes::new(planes);
        Self { gl, planes }
    }
}

impl Backend for Hardware<'_> {
    #[inline]
    fn skip_opaque_marks(&self) -> bool {
        !self.gl.covered.is_null() && self.gl.keep_stamps == 0
    }

    #[inline]
    unsafe fn clip(&self, bounds: &Bounds, flags: i32) -> i32 {
        if flags == 0 { return 0; }
        #[cfg(target_feature = "sse2")]
        { self.planes.clip(bounds, flags) }
        #[cfg(not(target_feature = "sse2"))]
        {
            let mins = &*bounds.as_ptr().cast();
            let maxs = &*bounds.as_ptr().add(3).cast();
            gl_clip::<true>(self.planes, mins, maxs, flags)
        }
    }

    #[inline]
    unsafe fn advance(&self, _: *mut Leaf) {}

    #[inline]
    unsafe fn faces(&self, w: &World, node: *const Node, d: f32, _: i32) -> Status {
        let gl = self.gl;
        let [first, count] = (*node).surfaces;
        for i in first..first + count {
            // Only a successful indirect pass may supply coverage.
            if !gl.covered.is_null() && *gl.covered.add(i as usize) != 0 { continue; }
            let s = w.surfaces.add(i as usize * w.stride);
            if *s.cast::<i32>() != w.frame { continue; }
            let flags = *s.add(w.flags).cast::<i32>();
            // Keep liquids two-sided, even at a coplanar waterline.
            if flags & (UNDERWATER | DRAWTURB) == 0 && (d < 0.0) != (flags & PLANEBACK != 0) {
                continue;
            }
            // Rebuild before atlas upload, even for excluded mirror faces.
            if let Some(rebuild) = gl.rebuild {
                if rebuild(s) == 0 { return Err(Error::Lightmap); }
            }
            let info = *s.add(gl.texinfo).cast::<*const u8>();
            let texture = *info.add(gl.texture).cast::<*mut u8>();
            if gl.mirror == 0 || texture != *gl.textures.add(gl.mirror_index as usize) {
                let head = texture.add(gl.texture_chain).cast::<*mut u8>();
                *s.add(gl.surface_chain).cast::<*mut u8>() = *head;
                *head = s;
            }
        }
        Ok(())
    }
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_WalkGL(
    w: &World, root: *mut Node, planes: &[Plane; 4], gl: &Gl, bad: *mut i32,
) -> i32 {
    // Hiding the world suppresses the draw, never the walk or its chains.
    report(walk(w, &Hardware::new(gl, planes), root, PLANES | RANGE, true), bad)
}

struct Software {
    planes: *const ClipPlane,
    indexes: *const *const i32,
    key: *mut i32,
    render: unsafe extern "C" fn(*mut u8, i32),
}

impl Backend for Software {
    #[inline]
    unsafe fn clip(&self, bounds: &Bounds, flags: i32) -> i32 {
        if flags == 0 { 0 } else { soft_clip::<false>(self.planes, self.indexes, bounds, flags) }
    }

    #[inline]
    unsafe fn advance(&self, leaf: *mut Leaf) {
        // Even a hidden world advances the keys of leaves and nonempty nodes.
        if !leaf.is_null() { (*leaf).key = *self.key; }
        *self.key = (*self.key).wrapping_add(1);
    }

    #[inline]
    unsafe fn faces(&self, w: &World, node: *const Node, d: f32, flags: i32) -> Status {
        let side = if (d as f64) < -EPSILON { PLANEBACK }
            else if d as f64 > EPSILON { 0 } else { return Ok(()); };
        let [first, count] = (*node).surfaces;
        for i in first..first + count {
            let s = w.surfaces.add(i as usize * w.stride);
            if *s.add(w.flags).cast::<i32>() & PLANEBACK == side && *s.cast::<i32>() == w.frame {
                (self.render)(s, flags);
            }
        }
        Ok(())
    }
}

#[no_mangle]
pub unsafe extern "C" fn RenderVis_WalkSoft(
    w: &World, root: *mut Node, planes: *const ClipPlane, indexes: *const *const i32,
    draw: i32, clients: i32, key: *mut i32, render: unsafe extern "C" fn(*mut u8, i32), bad: *mut i32,
) -> i32 {
    let soft = Software { planes, indexes, key, render };
    report(walk(w, &soft, root, PLANES | RANGE, draw != 0 || clients > 1), bad)
}
