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
// A signed BSP lump length and the smaller of the two disk node strides
// bound even BSP2 walks. The classic 32767 node limit does not cover BSP2.
const MAX_SPLITTERS: usize = i32::MAX as usize / 24;
const MAX_PVS: usize = 65535; // bsp_vis.h caps the decompressed row.
const MAX_EFRAGS: usize = 32768; // client.h, one pool shared by all leaves

// A software submodel needs clipping at its first visible splitter, or
// just the ordering key of the single visible leaf containing the box.
/// # Safety
/// Supply a loaded BSP root, six readable bounds floats and a box classifier
/// that returns normally without changing the tree or retaining its inputs.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_TopNode(
    mut node: *mut Node, visframe: i32, bounds: *mut f32,
    box_side: unsafe extern "C" fn(*mut f32, *mut f32, *mut Plane) -> i32,
) -> *mut Node {
    for _ in 0..=MAX_SPLITTERS {
        // SAFETY: loaded nodes and leaves share this prefix.
        let (stamp, contents) = unsafe { ((*node).visframe, (*node).contents) };
        if stamp != visframe || contents == SOLID { break; }
        if contents < 0 { return node; }
        // SAFETY: nonnegative contents identify a splitter with a live plane.
        let p = unsafe { (*node).plane };
        // SAFETY: copy fields before the possible C call.
        let (axis, dist) = unsafe { ((*p).kind as usize, (*p).dist) };
        let sides = if axis < 3 {
            // SAFETY: axis and axis+3 index the two ends of the six-float box.
            let (min, max) = unsafe { (*bounds.add(axis), *bounds.add(axis + 3)) };
            if dist <= min { 1 } else if dist >= max { 2 } else { 3 }
        } else {
            // SAFETY: the callback sees two live vec3s and the splitter plane.
            unsafe { box_side(bounds, bounds.add(3), p) }
        };
        if sides == 3 { return node; }
        // SAFETY: the loader validated both child links of this splitter.
        node = unsafe { (*node).children[(sides & 1 == 0) as usize] };
    }
    ptr::null_mut()
}

fn sin(x: f64) -> f64 {
    extern "C" { fn sin(x: f64) -> f64; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { sin(x) }
}

fn cos(x: f64) -> f64 {
    extern "C" { fn cos(x: f64) -> f64; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { cos(x) }
}

fn sqrt(x: f64) -> f64 {
    extern "C" { fn sqrt(x: f64) -> f64; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { sqrt(x) }
}

/// # Safety
/// The render thread owns the leaf array through index `count` inclusive.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_InitEfrags(leaves: *mut Leaf, count: i32) {
    // A reused world still points into the fragment pool CL_ClearState recycled.
    for i in 1..=count {
        // SAFETY: skip the solid leaf and clear only live leaf link fields.
        unsafe { (*leaves.add(i as usize)).efrags = ptr::null_mut() };
    }
}

// Like the light visibility pass, consider leaves beyond the native row
// visible rather than reading past the fixed decompression cache.
#[forbid(unsafe_code)]
fn pvs_word(row: &[u8], base: usize, left: usize) -> u32 {
    if row.is_empty() || base >= MAX_PVS { return u32::MAX; }
    let available = left.min(MAX_PVS - base);
    let bytes = &row[base / 8..];
    if available >= 32 {
        return u32::from_le_bytes(bytes[..4].try_into().unwrap());
    }
    let mut tail = 0;
    for j in 0..(available + 7) / 8 {
        tail |= (bytes[j] as u32) << (j * 8);
    }
    if available < left { tail |= u32::MAX << available; }
    tail
}

/// # Safety
/// Supply a loaded world, live eye, and writable leaves through `count`
/// with valid parent links. `row` must return normally without accessing
/// the stamp slots and yield null or a stable packed row for up to MAX_PVS
/// leaves, disjoint from the modified BSP fields.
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
    // SAFETY: the callback reads a live world and eye and retains no borrow.
    let vis = if all { ptr::null() } else { unsafe { row(eye, world) } };
    let count = count.max(0) as usize;
    let bytes = if vis.is_null() || count == 0 {
        &[][..]
    } else {
        // SAFETY: only borrow the logical row, never cache padding.
        unsafe { core::slice::from_raw_parts(vis, count.min(MAX_PVS).div_ceil(8)) }
    };
    for base in (0..count).step_by(32) {
        let left = count - base;
        let mut bits = pvs_word(bytes, base, left);
        if left < 32 {
            bits &= (1 << left) - 1;
        }
        while bits != 0 {
            // PVS bit 0 names leaf 1; leaf 0 is solid.
            let index = base + bits.trailing_zeros() as usize + 1;
            // SAFETY: the tail mask bounds index to 1..=count.
            let mut node = unsafe {
                let leaf = leaves.add(index);
                (*leaf).visframe = *stamp;
                (*leaf).parent
            };
            for _ in 0..MAX_SPLITTERS {
                if node.is_null() { break; }
                // SAFETY: the loader threaded live splitter ancestors up to
                // a null root. A stamped ancestor ends this branch early.
                unsafe {
                    if (*node).visframe == *stamp { break; }
                    (*node).visframe = *stamp;
                    node = (*node).parent;
                }
            }
            bits &= bits - 1;
        }
    }
}

#[forbid(unsafe_code)]
#[inline]
fn dot(a: Vec3, b: Vec3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

#[forbid(unsafe_code)]
#[inline]
fn beyond(b: &Bounds, eye: Vec3, clip_sq: f32) -> bool {
    // A subtree may reach the eye even when its centre is far away.
    let d = array::from_fn(|i| {
        eye[i] - if eye[i] < b[i] { b[i] } else if eye[i] > b[i + 3] { b[i + 3] } else { eye[i] }
    });
    dot(d, d) > clip_sq
}

#[forbid(unsafe_code)]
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

/// # Safety
/// Provide readable leaves through index `count` and a disjoint writable
/// mask of `count / 32 + 1` words, retained along with this cache on reuse.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_Mask(
    cache: &mut Cache, leaves: *const Leaf, count: i32, root: &Bounds, eye: &Vec3,
    farclip: f32, visframe: i32, novis: i32, oldsky: i32, last: *const Leaf, mask: *mut u32,
) {
    let visible_count = count.max(0) as usize;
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
    let words = visible_count / 32 + 1;
    // SAFETY: the extra word includes the solid-leaf bit. Initialize every
    // output before forming a mutable slice of the previously opaque buffer.
    let mask = unsafe {
        ptr::write_bytes(mask, 0, words);
        core::slice::from_raw_parts_mut(mask, words)
    };
    for i in 1..=visible_count {
        // SAFETY: i names a live leaf, disjoint from the output and cache.
        let leaf = unsafe { &*leaves.add(i) };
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
            mask[i >> 5] |= 1 << (i & 31);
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

/// # Safety
/// `out` must hold four writable planes separate from the input vectors.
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
        let signbits = (normal[0] < 0.0) as u8 | (((normal[1] < 0.0) as u8) << 1)
            | (((normal[2] < 0.0) as u8) << 2);
        // SAFETY: i enumerates four output planes; leave their padding alone.
        unsafe {
            let p = out.add(i);
            (*p).normal = normal;
            (*p).dist = dot(*origin, normal);
            (*p).kind = 5;
            (*p).signbits = signbits;
        }
    }
}

#[forbid(unsafe_code)]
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

/// # Safety
/// `out` must point to four writable software screen-edge planes.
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
        // SAFETY: each slope selects one output; preserve unrelated fields.
        unsafe {
            (*out.add(i)).normal = n.map(|v| v * scale);
            (*out.add(i)).kind = 5;
        }
    }
}

/// # Safety
/// Provide four writable clip planes disjoint from the input arrays.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_TransformFrustum(
    edges: &[Plane; 4], eye: &Vec3, forward: &Vec3, right: &Vec3, up: &Vec3, out: *mut ClipPlane,
) {
    for (i, plane) in edges.iter().enumerate() {
        let [x, y, z] = plane.normal;
        let n = array::from_fn(|j| -x * right[j] + y * up[j] + z * forward[j]);
        // SAFETY: i is bounded by the four input edges. Links remain live.
        unsafe {
            (*out.add(i)).normal = n;
            (*out.add(i)).dist = dot(*eye, n);
        }
    }
}

/// # Safety
/// Provide four readable normals, 24 writable integers and four disjoint
/// writable row pointers. Storage must outlive all uses of those pointers.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_FrustumIndexes(planes: *const ClipPlane, storage: *mut i32, indexes: *mut *mut i32) {
    for i in 0..4 {
        // SAFETY: each plane owns six adjacent indices in the supplied storage.
        let (normal, p) = unsafe { ((*planes.add(i)).normal, storage.add(6 * i)) };
        let mut row = [0; 6];
        for axis in 0..3 {
            let neg = normal[axis] < 0.0;
            row[axis] = if neg { axis } else { axis + 3 } as i32;
            row[axis + 3] = if neg { axis + 3 } else { axis } as i32;
        }
        // SAFETY: initialize the full row before publishing its address.
        unsafe {
            p.cast::<[i32; 6]>().write(row);
            indexes.add(i).write(p);
        }
    }
}

/// # Safety
/// For each enabled flag supply a live clip plane and its corresponding
/// initialized six-element row from `RenderVis_FrustumIndexes`.
#[inline]
unsafe fn soft_clip<const BRUSH: bool>(
    planes: *const ClipPlane, indexes: *const *const i32, bounds: &Bounds, mut flags: i32,
) -> i32 {
    for i in 0..4 {
        if flags & (1 << i) == 0 { continue; }
        // SAFETY: i is an enabled plane, whose row holds six bounds indices.
        let (normal, dist, index) = unsafe {
            let plane = planes.add(i);
            ((*plane).normal, (*plane).dist, &*(*indexes.add(i)).cast::<[i32; 6]>())
        };
        let distance = |offset: usize| {
            let v = array::from_fn(|j| bounds[index[offset + j] as usize]);
            dot(v, normal) as f64 - dist as f64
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

/// # Safety
/// Supply four readable clip planes and, for an unrotated model, the
/// corresponding four live rows produced by `RenderVis_FrustumIndexes`.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_Bmodel(
    planes: *const ClipPlane, indexes: *const *const i32, bounds: &Bounds, angles: &Vec3,
    origin: &Vec3, radius: f32,
) -> i32 {
    if *angles == [0.0; 3] {
        // SAFETY: only this branch requires the caller's corner-index rows.
        return unsafe { soft_clip::<true>(planes, indexes, bounds, 15) };
    }
    let mut flags = 0;
    for i in 0..4 {
        // SAFETY: i selects one of the four initialized plane equations.
        let (normal, dist) = unsafe { ((*planes.add(i)).normal, (*planes.add(i)).dist) };
        let d = dot(*origin, normal) as f64 - dist as f64;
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

/// # Safety
/// For a bad entity `bad` must be writable for one native kind value.
unsafe fn report(status: Status, bad: *mut i32) -> i32 {
    match status {
        Ok(()) => 0,
        Err(Error::Entity(kind)) => {
            // SAFETY: C reads this slot only on the entity-error path.
            unsafe { *bad = kind; }
            1
        }
        Err(Error::Lightmap) => 2,
    }
}

impl World {
    /// # Safety
    /// `leaf` is a live leaf of this world. Marks, efrags, entities, model
    /// offsets and the output list obey the active renderer's native layout.
    #[inline]
    unsafe fn leaf(&self, leaf: *mut Leaf, draw: bool) -> Status {
        // Sky drops marks, not entities. A face shared with a playable leaf
        // is still marked when that leaf is visited.
        // SAFETY: the traversal checked the leaf tag; its mark array and
        // fragment head remain live until the next engine call.
        let (contents, count, marks, mut link) = unsafe {
            ((*leaf).contents, (*leaf).count, (*leaf).marks, (*leaf).efrags.cast::<Efrag>())
        };
        if draw && (contents != SKY || self.oldsky != 0) {
            for i in 0..count {
                // SAFETY: the loader checked the mark span. Each linked
                // surface starts with a writable visframe in both layouts.
                unsafe { *(*marks.add(i as usize)).cast::<i32>() = self.frame };
            }
        }
        for _ in 0..MAX_EFRAGS {
            if link.is_null() { break; }
            // SAFETY: a linked fragment names a live entity and model.
            // VIS_WORLD supplies the matching native field offsets.
            let (entity, kind, stamp, next) = unsafe {
                let entity = (*link).entity;
                let model = *entity.add(self.model).cast::<*const u8>();
                (entity, *model.add(self.kind).cast::<i32>(),
                 entity.add(self.stamp).cast::<i32>(), (*link).next)
            };
            if !(0..=2).contains(&kind) { return Err(Error::Entity(kind)); }
            // SAFETY: the render thread owns the stamp, initialized pointer
            // array and disjoint count. An empty list may have no backing store.
            let seen = unsafe { *stamp };
            if seen != self.frame && self.capacity > 0 {
                unsafe {
                    let list = core::slice::from_raw_parts_mut(self.visible, self.capacity as usize);
                    crate::cl_visible::append(list, &mut *self.count, || {
                        // A rejected entity must remain eligible in another leaf.
                        *stamp = self.frame;
                        entity
                    });
                }
            }
            link = next;
        }
        Ok(())
    }

    /// # Safety
    /// `node` must be an internal splitter with a valid plane. The model
    /// origin remains fixed throughout this world walk.
    #[inline]
    unsafe fn distance(&self, node: *const Node) -> f32 {
        // SAFETY: the loaded splitter owns a plane, not a leaf payload.
        let (p, origin) = unsafe { (&*(*node).plane, &*self.modelorg) };
        let projection = match p.kind {
            0..=2 => origin[p.kind as usize],
            _ => dot(*origin, p.normal),
        };
        projection - p.dist
    }
}

// Monomorphize the two walks: there is no renderer switch, FFI recursion,
// queue or per-node allocation. Only visible faces reach the native backend.
trait Backend {
    fn skip_opaque_marks(&self) -> bool { false }
    /// # Safety
    /// The backend's plane and corner-index storage is live for this step.
    unsafe fn clip(&self, bounds: &Bounds, flags: i32) -> i32;
    /// # Safety
    /// `leaf` is null for a splitter, otherwise a writable leaf; the
    /// software key is a live, exclusive render-thread counter.
    unsafe fn advance(&self, leaf: *mut Leaf);
    /// # Safety
    /// `node` is a live splitter in `w`. Its surface span, field offsets
    /// and backend links are valid, and native callbacks return normally
    /// without invalidating any of the walk's storage.
    unsafe fn faces(&self, w: &World, node: *const Node, d: f32, flags: i32) -> Status;
}

// Descend near first and save only the state needed for faces and the far
// child. Beyond the inline stack, recover pending splitters via the parent
// links checked by CL_BrushNodes. No file-controlled recursion or allocation.
const PLANES: i32 = 15;
const RANGE: i32 = 32;

#[inline]
#[forbid(unsafe_code)]
fn near_side(d: f32) -> usize { (!(d >= 0.0)) as usize }

// A descending path can only discard bits: four planes and the far sphere.
// Thus at most five pending splitters need a distinct inherited mask,
// regardless of the depth of the map.
struct DeepPath {
    top: *mut Node,
    mask: i32,
    changes: [(*mut Node, i32); 5],
    used: usize,
}

#[forbid(unsafe_code)]
impl DeepPath {
    const EMPTY: Self = Self {
        top: ptr::null_mut(), mask: PLANES | RANGE,
        changes: [(ptr::null_mut(), 0); 5], used: 0,
    };

    fn push(&mut self, node: *mut Node, mask: i32) {
        self.top = node;
        if mask != self.mask {
            self.changes[self.used] = (node, self.mask);
            self.used += 1;
            self.mask = mask;
        }
    }

    fn restore(&mut self) -> i32 {
        let mask = self.mask;
        if self.used != 0 && self.changes[self.used - 1].0 == self.top {
            self.used -= 1;
            self.mask = self.changes[self.used].1;
        }
        mask
    }
}

/// # Safety
/// `path.top` is a loaded splitter descending from `floor` with unique
/// parent links up to that splitter, and the model origin is unchanged.
#[cold]
unsafe fn resume_deep(w: &World, path: &mut DeepPath, floor: *mut Node) -> (*mut Node, f32, i32) {
    let node = path.top;
    // SAFETY: the pending stack contains only internal nodes.
    let saved = (node, unsafe { w.distance(node) }, path.restore());
    path.top = ptr::null_mut();
    let mut child = node;
    for _ in 0..MAX_SPLITTERS {
        // SAFETY: only follow internal nodes, never a shared solid leaf.
        let up = unsafe { (*child).parent };
        if up == floor { break; }
        // A far child implies that the parent's faces have already run.
        // SAFETY: up is an internal ancestor with a validated child pair.
        if unsafe { (*up).children[near_side(w.distance(up))] } == child {
            path.top = up;
            break;
        }
        child = up;
    }
    saved
}

/// # Safety
/// The render thread supplies a loaded, parent-threaded BSP and its
/// matching native world and backend. Keep the tree, view, geometry and
/// links live across callbacks, which may mutate stamps and draw chains
/// but must not change the tree, model origin or plane equations.
unsafe fn walk<B: Backend>(
    w: &World, renderer: &B, mut node: *mut Node, mut mask: i32, draw: bool,
) -> Status {
    let mut pending = [(ptr::null_mut::<Node>(), 0.0, 0); 64];
    let mut deep = DeepPath::EMPTY;
    let mut remaining = MAX_SPLITTERS;
    let mut depth = 0;
    let clip_sq = w.farclip * w.farclip;
    let skip_opaque = renderer.skip_opaque_marks();
    loop {
        loop {
            // SAFETY: node is the root or a validated child. Access only
            // fields shared by leaves and splitters before checking the tag.
            let (contents, stamp) = unsafe { ((*node).contents, (*node).visframe) };
            if contents == SOLID || stamp != w.visframe { break; }
            // SAFETY: the bounds are shared-prefix data, and backend clips
            // do not call out or mutate them.
            let bounds = unsafe { &(*node).bounds };
            // SAFETY: the renderer's current plane rows are live.
            let flags = unsafe { renderer.clip(bounds, mask & PLANES) };
            if flags == FULLY_CLIPPED { break; }
            let mut range = mask & RANGE;
            if range != 0 {
                // SAFETY: only visible, range-tested nodes need the live eye.
                let eye = unsafe { *w.eye };
                if beyond(bounds, eye, clip_sq) { break; }
                if contents >= 0 && in_range(bounds, eye, clip_sq) {
                    range = 0; // The entire subtree lies within the far sphere.
                }
            }
            if contents < 0 {
                // GL's leaf key is set only when every mark is covered.
                // Entity collection still runs, including on sky leaves.
                let leaf = node.cast::<Leaf>();
                // SAFETY: the negative contents tag identifies a live leaf.
                let mark = draw && !(skip_opaque && unsafe { (*leaf).key } != 0);
                // SAFETY: this leaf's mark and efrag spans belong to w.
                unsafe { w.leaf(leaf, mark) }?;
                // SAFETY: the software backend can write this leaf's key.
                unsafe { renderer.advance(leaf) };
                break;
            }
            // CL_BrushNodes accepts a tree, never shared internal nodes.
            if remaining == 0 { return Ok(()); }
            remaining -= 1;
            // SAFETY: only splitters have child headers and a face span.
            #[cfg(target_feature = "sse2")]
            unsafe { sse2::prefetch(w, node, draw && !skip_opaque) };
            // SAFETY: the nonnegative tag identifies a splitter plane.
            let d = unsafe { w.distance(node) };
            mask = flags | range;
            if depth == pending.len() {
                deep.push(node, mask);
            } else {
                pending[depth] = (node, d, mask);
                depth += 1;
            }
            // SAFETY: the loaded splitter has two validated child links.
            node = unsafe { (*node).children[near_side(d)] };
        }
        if depth == 0 { return Ok(()); }
        let (parent, d, saved) = if deep.top.is_null() {
            depth -= 1;
            pending[depth]
        } else {
            // SAFETY: overflow is entirely within the near subtree of
            // the last inline splitter, with a unique path back up.
            unsafe { resume_deep(w, &mut deep, pending[depth - 1].0) }
        };
        mask = saved;
        // SAFETY: only live splitters were pushed.
        if unsafe { (*parent).surfaces[1] } != 0 {
            if draw {
                // SAFETY: loader-checked face span, with no tree borrows
                // held during the backend's native callbacks.
                unsafe { renderer.faces(w, parent, d, mask & PLANES) }?;
            }
            // SAFETY: null advances just the software ordering key.
            unsafe { renderer.advance(ptr::null_mut()); }
        }
        // SAFETY: resume the other child of this still-live splitter.
        node = unsafe { (*parent).children[(d >= 0.0) as usize] };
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

    /// # Safety
    /// Supply a live internal node of `w`, with both children and any
    /// nonempty surface span backed by loaded native storage.
    #[inline]
    pub(super) unsafe fn prefetch(w: &World, node: *const Node, draw: bool) {
        // Both child headers are next in the walk, regardless of plane side.
        // SAFETY: node is a splitter, so both children and spans are valid.
        let (children, [first, count]) = unsafe { ((*node).children, (*node).surfaces) };
        for child in children {
            // SAFETY: the child header is live and this module requires SSE2.
            unsafe { _mm_prefetch(child.cast(), _MM_HINT_T0) };
        }
        if draw && count != 0 {
            // SAFETY: the surface span is nonempty and uses w's native stride.
            unsafe { _mm_prefetch(w.surfaces.add(first as usize * w.stride).cast(), _MM_HINT_T0) };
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
        pub(super) fn new(p: &[Plane; 4]) -> Self {
            Self {
                // SAFETY: SSE2 is enabled at compile time; these constructors
                // take scalar values, not aligned vector pointers.
                normal: array::from_fn(|i| unsafe {
                    _mm_setr_ps(p[0].normal[i], p[1].normal[i], p[2].normal[i], p[3].normal[i])
                }),
                swap: array::from_fn(|i| {
                    let sign = |j: usize| -(((p[j].signbits >> i) & 1) as i32);
                    // SAFETY: SSE2 integer lanes reinterpreted as a float mask.
                    unsafe { _mm_castsi128_ps(_mm_setr_epi32(sign(0), sign(1), sign(2), sign(3))) }
                }),
                // SAFETY: scalar lane construction under target_feature=sse2.
                dist: unsafe { _mm_setr_ps(p[0].dist, p[1].dist, p[2].dist, p[3].dist) },
            }
        }

        #[inline]
        pub(super) fn clip(&self, b: &Bounds, mask: i32) -> i32 {
            // SAFETY: only register arithmetic on a compile-time SSE2 target.
            let corners = |i: usize| unsafe {
                let lo = _mm_mul_ps(self.normal[i], _mm_set1_ps(b[i]));
                let hi = _mm_mul_ps(self.normal[i], _mm_set1_ps(b[i + 3]));
                let swap = _mm_and_ps(self.swap[i], _mm_xor_ps(lo, hi));
                (_mm_xor_ps(hi, swap), _mm_xor_ps(lo, swap))
            };
            let (x, u) = corners(0);
            let (y, v) = corners(1);
            let (z, w) = corners(2);
            // SAFETY: SSE2 lane sums and comparisons require no memory access.
            let outside = unsafe {
                let far = _mm_add_ps(_mm_add_ps(x, y), z);
                _mm_movemask_ps(_mm_cmplt_ps(far, self.dist))
            };
            if outside & mask != 0 {
                return FULLY_CLIPPED;
            }
            // SAFETY: same SSE2 operations on the opposite corners.
            let inside = unsafe {
                let near = _mm_add_ps(_mm_add_ps(u, v), w);
                _mm_movemask_ps(_mm_cmpge_ps(near, self.dist))
            };
            mask & !inside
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
    /// # Safety
    /// The native GL descriptor and any active coverage, mirror texture
    /// or rebuild callback must remain valid for the lifetime of this walk.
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
            let mins = bounds[..3].try_into().unwrap();
            let maxs = bounds[3..].try_into().unwrap();
            gl_clip::<true>(self.planes, mins, maxs, flags)
        }
    }

    #[inline]
    unsafe fn advance(&self, _: *mut Leaf) {}

    #[inline]
    unsafe fn faces(&self, w: &World, node: *const Node, d: f32, _: i32) -> Status {
        let gl = self.gl;
        // SAFETY: the caller selected an internal node with a checked span.
        let [first, count] = unsafe { (*node).surfaces };
        for i in first..first + count {
            // Only a successful indirect pass may supply coverage.
            // SAFETY: a supplied coverage map has one byte per world face.
            if !gl.covered.is_null() && unsafe { *gl.covered.add(i as usize) } != 0 { continue; }
            // SAFETY: i belongs to the node's span in the native surface array.
            let s = unsafe { w.surfaces.add(i as usize * w.stride) };
            // SAFETY: visframe is the first int in each surface.
            if unsafe { *s.cast::<i32>() } != w.frame { continue; }
            // SAFETY: VIS_WORLD supplies the active layout's flags offset.
            let flags = unsafe { *s.add(w.flags).cast::<i32>() };
            // Keep liquids two-sided, even at a coplanar waterline.
            if flags & (UNDERWATER | DRAWTURB) == 0 && (d < 0.0) != (flags & PLANEBACK != 0) {
                continue;
            }
            // Rebuild before atlas upload, even for excluded mirror faces.
            if let Some(rebuild) = gl.rebuild {
                // SAFETY: s is live; no surface references cross the call.
                if unsafe { rebuild(s) } == 0 { return Err(Error::Lightmap); }
            }
            // SAFETY: VIS_GL provides native offsets for live texture links.
            let texture = unsafe {
                let info = *s.add(gl.texinfo).cast::<*const u8>();
                *info.add(gl.texture).cast::<*mut u8>()
            };
            // SAFETY: only an active mirror requires a valid mirror index.
            if gl.mirror == 0 || texture != unsafe { *gl.textures.add(gl.mirror_index as usize) } {
                // SAFETY: the render thread owns both mutable chain fields.
                unsafe {
                    let head = texture.add(gl.texture_chain).cast::<*mut u8>();
                    *s.add(gl.surface_chain).cast::<*mut u8>() = *head;
                    *head = s;
                }
            }
        }
        Ok(())
    }
}

/// # Safety
/// Supply a loaded parent-threaded BSP, its live VIS_WORLD and VIS_GL
/// descriptors, and a writable error slot. The render thread owns the
/// stamps, visible list and texture chains. A supplied coverage map covers
/// every surface; an active mirror index names a texture. Rebuild must
/// return normally without invalidating the tree, view or native arrays.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_WalkGL(
    w: &World, root: *mut Node, planes: &[Plane; 4], gl: &Gl, bad: *mut i32,
) -> i32 {
    // Hiding the world suppresses the draw, never the walk or its chains.
    // SAFETY: VIS_GL and its optional data remain live for the synchronous walk.
    let hardware = unsafe { Hardware::new(gl, planes) };
    // SAFETY: the world, tree and backend belong to the same active view.
    let status = unsafe { walk(w, &hardware, root, PLANES | RANGE, true) };
    // SAFETY: the caller supplied storage for a rejected model kind.
    unsafe { report(status, bad) }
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
        if flags == 0 { return 0; }
        // SAFETY: the backend has four live clip planes and matching rows.
        unsafe { soft_clip::<false>(self.planes, self.indexes, bounds, flags) }
    }

    #[inline]
    unsafe fn advance(&self, leaf: *mut Leaf) {
        // Even a hidden world advances the keys of leaves and nonempty nodes.
        // SAFETY: the software counter is initialized and render-thread owned.
        let key = unsafe { *self.key };
        if !leaf.is_null() {
            // SAFETY: only the leaf path supplies a non-null, writable leaf.
            unsafe { (*leaf).key = key };
        }
        // SAFETY: no callbacks or other counter users intervene.
        unsafe { *self.key = key.wrapping_add(1) };
    }

    #[inline]
    unsafe fn faces(&self, w: &World, node: *const Node, d: f32, flags: i32) -> Status {
        let side = if (d as f64) < -EPSILON { PLANEBACK }
            else if d as f64 > EPSILON { 0 } else { return Ok(()); };
        // SAFETY: the caller selected a splitter whose face span is loaded.
        let [first, count] = unsafe { (*node).surfaces };
        for i in first..first + count {
            // SAFETY: i belongs to the loaded span; VIS_WORLD supplies the
            // native stride and flags offset. visframe is the leading int.
            let s = unsafe { w.surfaces.add(i as usize * w.stride) };
            // SAFETY: read only these two fields, not the whole surface.
            let submit = unsafe {
                *s.add(w.flags).cast::<i32>() & PLANEBACK == side && *s.cast::<i32>() == w.frame
            };
            if submit {
                // SAFETY: render receives the live face, without a Rust borrow.
                unsafe { (self.render)(s, flags) };
            }
        }
        Ok(())
    }
}

/// # Safety
/// Supply a loaded parent-threaded BSP and live VIS_WORLD, four clip planes
/// with matching index rows, a writable key and error slot. The render thread
/// owns the visible list, stamps and keys. `render` may edit plane links but
/// must return normally without invalidating storage or changing the view.
#[no_mangle]
pub unsafe extern "C" fn RenderVis_WalkSoft(
    w: &World, root: *mut Node, planes: *const ClipPlane, indexes: *const *const i32,
    draw: i32, clients: i32, key: *mut i32, render: unsafe extern "C" fn(*mut u8, i32), bad: *mut i32,
) -> i32 {
    let soft = Software { planes, indexes, key, render };
    // SAFETY: backend and native tree belong to this same synchronous view.
    let status = unsafe { walk(w, &soft, root, PLANES | RANGE, draw != 0 || clients > 1) };
    // SAFETY: the caller supplied storage for a rejected model kind.
    unsafe { report(status, bad) }
}
