// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
mod abi {
    include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
}
use abi::*;
use shared_consts::MAX_VISEDICTS;

// Replay the native sweep without linking C. Include the production module at
// this level so the tests can populate its private, offset-driven ABI records.
#[path = "../../src/brush_types.rs"]
pub mod brush_types;
#[path = "../../src/cl_visible.rs"]
mod cl_visible;
include!("../../src/render_vis.rs");

use std::{cell::Cell, mem::{offset_of, size_of, zeroed}};

const N: usize = 256;
const FACES: usize = 2 * (N - 1);
const ENTITIES: usize = 32;
const OFFSET: u64 = 14695981039346656037;

struct Sweep {
    seed: u32,
    digest: u64,
    records: std::str::Lines<'static>,
}

impl Sweep {
    fn random(&mut self) -> usize {
        self.seed = self.seed.wrapping_mul(1664525).wrapping_add(1013904223);
        (self.seed >> 8) as usize
    }

    fn word(&mut self, value: i32) {
        for byte in value.to_le_bytes() {
            self.digest = (self.digest ^ byte as u64).wrapping_mul(1099511628211);
        }
    }

    fn vector(&mut self, normal: Vec3, dist: f32) {
        for x in normal.into_iter().chain([dist]) {
            self.word(x.to_bits() as i32);
        }
    }

    fn planes(&mut self, planes: &[Plane; 4]) {
        for p in planes {
            self.vector(p.normal, p.dist);
            for byte in [p.kind, p.signbits, p.pad[0], p.pad[1]] {
                self.word(byte as i32);
            }
        }
    }

    fn record(&mut self, kind: &str, end: usize, total: usize) {
        if end % 16 == 0 || end == total {
            let actual = format!("{kind} {end} {:016x}", self.digest);
            assert_eq!(self.records.next(), Some(actual.as_str()));
            self.digest = OFFSET;
        }
    }
}

// Pointers into the caller's stack arrays. Keep the cross-linked storage out
// of &mut Tree: borrowing the state between sweeps must not invalidate links.
struct Tree {
    nodes: *mut Node,
    leaves: *mut Leaf,
    planes: *mut Plane,
    frame: i32,
    previous: i32,
}

impl Tree {
    unsafe fn setup(&mut self, sweep: &mut Sweep) {
        let nodes = self.nodes;
        let leaves = self.leaves;
        for i in 1..N {
            let plane = &mut *self.planes.add(i);
            plane.kind = (i % 6) as u8;
            plane.normal = [0.75, -0.5, 0.0];
            plane.signbits = 2;
            plane.dist = (i % 5) as f32 - 2.0;
            let node = &mut *nodes.add(i);
            node.plane = plane;
            if i != 1 { node.parent = nodes.wrapping_add(i / 2); }
            node.surfaces = [2 * (i as u32 - 1), 2];
            node.bounds = [-64., -64., -64., 64., 64., 64.];
            node.children = array::from_fn(|j| {
                let c = 2 * i + j;
                if c < N { nodes.wrapping_add(c) } else { leaves.wrapping_add(c - N + 1).cast() }
            });
        }
        for i in 0..N {
            let leaf = &mut *leaves.add(i + 1);
            leaf.contents = if i == 3 { -2 } else if i % 13 == 0 { -6 } else { -1 };
            leaf.parent = nodes.wrapping_add((i + N) / 2);
            for j in 0..3 {
                leaf.bounds[j] = (sweep.random() % 113) as f32 - 56.0;
                leaf.bounds[j + 3] = leaf.bounds[j] + 8.0;
            }
        }
    }
}

#[repr(C, align(4))]
struct Row {
    bytes: [u8; N / 8 + 1],
    eye: *mut Leaf,
    calls: i32,
}

unsafe extern "C" fn pvs(leaf: *mut Leaf, world: *mut c_void) -> *const u8 {
    let row = &mut *world.cast::<Row>();
    assert_eq!(row.eye, leaf);
    row.calls += 1;
    row.bytes.as_ptr().add(1)
}

unsafe fn marking(s: &mut Sweep, tree: &mut Tree, gl: bool) {
    let leaves = tree.leaves;
    let mut row: Row = zeroed();
    let mut cache: Cache = zeroed();
    let mut mask = [0u32; N / 32 + 1];
    let mut last = ptr::null_mut();
    let mut previous = false;
    let mut frame = 0;
    let mut stamps = [0; N + 33];
    let mut parents = [0; N];
    for t in 0..360 {
        let count = t.min(N);
        let old = if t <= N || t % 19 == 0 { ptr::null_mut() } else { last };
        row.eye = leaves.add(if t <= N { 1 } else { 1 + t / 11 });
        row.calls = 0;
        let novis = if t % 7 < 3 { 0 } else { -2 };
        let sky = (t / 5 % 2) as i32;
        let clip = if t % 4 < 2 { 30.0 } else { 512.0 };
        let origin = [(t % 3) as f32, 0.0, 0.0];
        let mirror = gl && t % 31 == 0;
        let water = gl && t % 13 == 0;
        for b in &mut row.bytes[1..] { *b = s.random() as u8; }
        let input = row.bytes;
        RenderVis_MarkLeaves((&raw mut row).cast(), leaves, count as i32, row.eye, old, novis,
            mirror as i32, water as i32, &mut tree.previous, &mut tree.frame, pvs);
        assert_eq!(row.bytes, input);

        // Independent oracle: decode one PVS bit per leaf, then aggregate the
        // binary heap bottom-up instead of walking parent links from set bits.
        let refresh = !mirror && !water && (old.is_null() || previous != (novis != 0)
            || (novis == 0 && old != row.eye));
        if refresh {
            frame += 1;
            previous = novis != 0;
            for i in 0..count {
                if previous || input[1 + i / 8] & (1 << (i % 8)) != 0 {
                    stamps[i + 1] = frame;
                }
            }
            for i in (1..N).rev() {
                let child = |j: usize| if j < N { parents[j] } else { stamps[j - N + 1] };
                if child(2 * i) == frame || child(2 * i + 1) == frame { parents[i] = frame; }
            }
        }
        assert_eq!(row.calls, (refresh && novis == 0) as i32);
        assert_eq!(tree.frame, frame);
        s.word(row.calls);
        s.word(tree.frame);
        for (i, stamp) in stamps.iter().enumerate() {
            let leaf = &*leaves.add(i);
            assert_eq!(leaf.visframe, *stamp);
            s.word(leaf.visframe);
        }
        for (i, stamp) in parents.iter().enumerate() {
            let node = &*tree.nodes.add(i);
            assert_eq!(node.visframe, *stamp);
            s.word(node.visframe);
        }
        if gl {
            RenderVis_Mask(&mut cache, leaves, count as i32, &(*tree.nodes.add(1)).bounds,
                &origin, clip, tree.frame, novis, sky, last, mask.as_mut_ptr());
            for &word in &mask[..=count / 32] { s.word(word as i32); }
            for field in [cache.visframe, cache.novis, cache.oldsky, cache.whole_world] {
                s.word(field);
            }
            s.vector(cache.origin, cache.clip_sq);
        }
        last = row.eye;
        s.record("mark", t + 1, 360);
    }
    RenderVis_InitEfrags(leaves, N as i32 - 1);
    for i in 0..N + 33 { s.word(!(*leaves.add(i)).efrags.is_null() as i32); }
    s.record("init", 1, 1);
}

// Classify non-axial planes by all eight corners, independent of signbits.
fn corners(min: Vec3, max: Vec3, p: &Plane) -> i32 {
    let mut sides = 0;
    for bits in 0..8 {
        let mut projection = 0.0;
        for j in 0..3 {
            projection += p.normal[j] * if bits & (1 << j) == 0 { min[j] } else { max[j] };
        }
        sides |= if projection >= p.dist { 1 } else { 2 };
    }
    sides
}

unsafe extern "C" fn box_side(min: *mut f32, max: *mut f32, p: *mut Plane) -> i32 {
    corners(*min.cast(), *max.cast(), &*p)
}

struct View {
    planes: [Plane; 4],
    clips: [ClipPlane; 4],
    storage: *mut i32,
    indexes: [*mut i32; 4],
}

unsafe fn frustum(s: &mut Sweep, tree: &mut Tree, view: &mut View, gl: bool) {
    let forward = [0., 1., 0.];
    let right = [1., 0., 0.];
    let up = [0., 0., 1.];
    if gl {
        for t in 0..1024 {
            let pass = RenderVis_WorldPass(t & 1, t & 2, t & 4, (t & 8) as u32,
                t & 16, t & 32, t & 64, if t & 128 != 0 { 0 } else { -1 },
                if t & 256 != 0 { 1.0 } else { 0.5 }, t & 512);
            s.word(pass);
            s.record("pass", t as usize + 1, 1024);
        }
    } else {
        for i in 1..N { (*tree.nodes.add(i)).visframe = tree.frame; }
    }
    for t in 0..1024 {
        let mut b = [0.0; 6];
        let mut origin = [0.0; 3];
        for j in 0..3 {
            b[j] = (s.random() % 23) as f32 - 11.0;
            b[j + 3] = b[j] + (t % 7) as f32;
            origin[j] = (s.random() % 16) as f32 - 8.0;
        }
        if gl {
            let x = if t % 3 == 0 { 90.0 } else { (45 + s.random() % 100) as f32 };
            let y = (40 + s.random() % 70) as f32;
            RenderVis_BuildFrustum(&origin, &forward, &right, &up, x, y, view.planes.as_mut_ptr());
            s.planes(&view.planes);
            let min = b[..3].try_into().unwrap();
            let max = b[3..].try_into().unwrap();
            let cull = RenderVis_CullBox(&view.planes, &min, &max);
            assert_eq!(cull != 0, view.planes.iter().any(|p| corners(min, max, p) == 2));
            s.word(cull);
        } else {
            RenderVis_ScreenEdges(0.25 + (t % 7) as f32 / 12.0, 0.33,
                0.8 + (t % 45) as f32 / 17.0, 1.1, view.planes.as_mut_ptr());
            s.planes(&view.planes);
            RenderVis_TransformFrustum(&view.planes, &origin, &forward, &right, &up,
                view.clips.as_mut_ptr());
            for clip in &view.clips {
                s.vector(clip.normal, clip.dist);
                assert!(clip.next.is_null() && clip.edges == [0; 4]);
            }
            RenderVis_FrustumIndexes(view.clips.as_ptr(), view.storage, view.indexes.as_mut_ptr());
            for i in 0..24 { s.word(*view.storage.add(i)); }
            for i in 0..4 { assert_eq!(view.indexes[i], view.storage.add(6 * i)); }
            s.word(RenderVis_Bmodel(view.clips.as_ptr(), view.indexes.as_ptr().cast(),
                &b, &[(t % 2) as f32, 0., 0.], &[0.; 3], (t % 9) as f32));
            let root = tree.nodes.add(1);
            let top = RenderVis_TopNode(root, tree.frame, b.as_mut_ptr(), box_side);
            s.word(if top.is_null() { 0 } else if (*top).contents < 0 {
                N as i32 + top.cast::<Leaf>().offset_from(tree.leaves) as i32
            } else { top.offset_from(tree.nodes) as i32 });
        }
        s.record("frustum", t + 1, 1024);
    }
}

// Exercise the borrowed offset ABI with compact records here. adapter.c also
// runs these cases with the actual GL, GLES and websoft layouts and callbacks.
#[repr(C)]
struct Face {
    stamp: i32,
    flags: i32,
    info: *const *mut u8,
    next: *mut Face,
    id: i32,
}

#[repr(C)]
struct Entity {
    model: *const i32,
    stamp: i32,
}

#[derive(Default)]
struct Trace {
    calls: Vec<[i32; 4]>,
    key: i32,
    count: i32,
    fail: bool,
}

// The native callbacks have no context parameter. Only expose the stack
// record for the duration of the synchronous walk on this thread.
thread_local! { static CURRENT: Cell<*mut Trace> = const { Cell::new(ptr::null_mut()) }; }

unsafe extern "C" fn rebuild(face: *mut u8) -> i32 {
    let trace = CURRENT.get();
    (*trace).calls.push([(*face.cast::<Face>()).id, 0, 0, (*trace).count]);
    (!(*trace).fail) as i32
}

unsafe extern "C" fn render(face: *mut u8, flags: i32) {
    let trace = CURRENT.get();
    (*trace).calls.push([(*face.cast::<Face>()).id, flags, (*trace).key, (*trace).count]);
}

unsafe fn walks(s: &mut Sweep, tree: &mut Tree, view: &mut View, gl: bool,
                fragments: &mut [Efrag; N]) {
    let mut models = [0, 1, 2];
    let mut objects: [Entity; ENTITIES] = zeroed();
    let mut faces: [Face; FACES] = zeroed();
    let mut marks = [[ptr::null_mut(); 16]; N];
    let mut heads = [ptr::null_mut::<Face>(); 4];
    let head_ptr = heads.as_mut_ptr();
    let slots: [*mut u8; 4] = array::from_fn(|i| head_ptr.add(i).cast());
    let mut visible = vec![ptr::null_mut(); MAX_VISEDICTS];
    let mut trace = Trace::default();
    let kinds = models.as_mut_ptr();
    for (i, obj) in objects.iter_mut().enumerate() {
        obj.model = kinds.add(i % 3);
    }
    for (i, face) in faces.iter_mut().enumerate() {
        face.id = i as i32;
        face.flags = if i % 2 == 1 { 2 } else { 0 };
        face.info = &slots[i / 2 % 4];
        if gl && i % 7 == 0 { face.flags |= 0x10; }
        if gl && i % 11 == 0 { face.flags |= 0x200; }
    }
    let entities = objects.as_mut_ptr();
    let surfaces = faces.as_mut_ptr();
    let links = fragments.as_mut_ptr();
    for i in 0..N {
        let leaf = &mut *tree.leaves.add(i + 1);
        (*links.add(i)).entity = entities.add(i % ENTITIES).cast();
        leaf.efrags = links.add(i).cast();
        leaf.count = 16;
        for (depth, pair) in marks[i].chunks_exact_mut(2).enumerate() {
            let parent = (i + N) >> (depth + 1);
            let front = surfaces.add((parent - 1) * 2);
            pair[0] = front.cast();
            pair[1] = front.add(1).cast();
        }
        leaf.marks = marks[i].as_mut_ptr();
    }
    let mut eye = [0.0; 3];
    let mut modelorg = eye;
    for t in 0..250 + if gl { 2 } else { 1 } {
        let failure = t >= 250;
        let frame = (t + 1).min(250) as i32;
        let reset = if failure { 0 } else { t };
        if !failure {
            for x in &mut eye { *x = (s.random() % 13) as f32 - 6.0; }
            modelorg = eye;
            modelorg[1] = (*tree.planes.add(1)).dist + ((t % 9) as f32 - 4.0) * 0.005;
            for i in 1..=N {
                (*tree.leaves.add(i)).visframe = if s.random() % 5 != 0 { tree.frame } else { 0 };
                if i < N {
                    (*tree.nodes.add(i)).visframe = if i < 5 || s.random() % 7 != 0 { tree.frame } else { 0 };
                }
            }
            if !gl {
                for (i, p) in view.clips.iter_mut().enumerate() {
                    p.dist = if t % (i + 2) != 0 { -100.0 } else { -12.0 };
                }
            }
        } else if t == 250 {
            for p in &mut view.planes { p.dist = -256.0; }
            for p in &mut view.clips { p.dist = -256.0; }
            let leaves = tree.leaves;
            let mut row = Row { bytes: [255; N / 8 + 1], eye: leaves.add(1), calls: 0 };
            RenderVis_MarkLeaves((&raw mut row).cast(), leaves, N as i32, row.eye, ptr::null_mut(),
                0, 0, 0, &mut tree.previous, &mut tree.frame, pvs);
        }
        *kinds = if t == 250 { 74 } else { 0 };
        let first = if reset % 17 == 1 { visible.len() - 1 } else { 0 };
        for i in 0..ENTITIES {
            (*entities.add(i)).stamp = if (i + reset) % 11 == 0 { frame } else { 0 };
        }
        for i in 1..=N { (*tree.leaves.add(i)).key = -1; }
        for i in 0..FACES {
            (*surfaces.add(i)).stamp = 0;
            (*surfaces.add(i)).next = ptr::null_mut();
        }
        for i in 0..4 { *head_ptr.add(i) = ptr::null_mut(); }
        trace.count = first as i32;
        trace.key = 51;
        trace.fail = t == 251;
        trace.calls.clear();
        let world = World {
            surfaces: surfaces.cast(), stride: size_of::<Face>(),
            flags: offset_of!(Face, flags), model: offset_of!(Entity, model),
            stamp: offset_of!(Entity, stamp), kind: 0, visible: visible.as_mut_ptr(),
            count: &raw mut trace.count, capacity: visible.len() as i32,
            frame, visframe: tree.frame, oldsky: (failure || t % 2 == 1) as i32,
            eye: &eye, modelorg: &modelorg,
            farclip: if failure { 512.0 } else if t % 3 != 0 { 200.0 } else { 26.0 },
        };
        let root = tree.nodes.add(1);
        let mirror = !failure && t % 3 == 1;
        let mut bad = 0;
        CURRENT.set(&raw mut trace);
        let status = if gl {
            let backend = Gl {
                texinfo: offset_of!(Face, info), texture: 0, surface_chain: offset_of!(Face, next),
                texture_chain: 0, textures: slots.as_ptr(), mirror: mirror as i32,
                mirror_index: if mirror { (t % 4) as i32 } else { -1 },
                rebuild: Some(rebuild), covered: ptr::null(), keep_stamps: 0,
            };
            RenderVis_WalkGL(&world, root, &view.planes, &backend, &mut bad)
        } else {
            RenderVis_WalkSoft(&world, root, view.clips.as_ptr(), view.indexes.as_ptr().cast(),
                (failure || t % 4 < 2) as i32, if !failure && t % 5 == 0 { 2 } else { 1 },
                &raw mut trace.key, render, &mut bad)
        };
        CURRENT.set(ptr::null_mut());
        if failure {
            let code = t - 249;
            assert_eq!(status, code as i32);
            if code == 1 { assert_eq!(bad, 74); }
            s.word(status);
            s.word(trace.calls.len() as i32);
            s.word(trace.count);
            s.record("failure", code, code);
            continue;
        }
        assert_eq!(status, 0);
        s.word(trace.calls.len() as i32);
        for call in &trace.calls { for &value in call { s.word(value); } }
        let link = |p: *mut Face| if p.is_null() { 0 } else { (*p).id + 1 };
        for face in &faces {
            s.word(face.stamp);
            if gl { s.word(link(face.next)); }
        }
        let seen = &visible[first..trace.count as usize];
        s.word(seen.len() as i32);
        for (i, &p) in seen.iter().enumerate() {
            assert!(!seen[..i].contains(&p));
            assert_eq!((*p.cast::<Entity>()).stamp, frame);
            s.word(p.cast::<Entity>().offset_from(entities) as i32);
        }
        for i in 1..=N { s.word((*tree.leaves.add(i)).key); }
        for obj in &objects { s.word(obj.stamp); }
        if gl {
            // The chains are the reversed callback trace by texture, except
            // that mirror faces are rebuilt but not inserted.
            for (i, &head) in heads.iter().enumerate() {
                s.word(link(head));
                let mut next = head;
                for &[id, ..] in trace.calls.iter().rev() {
                    if id as usize / 2 % 4 == i && !(mirror && t % 4 == i) {
                        assert_eq!(next, surfaces.add(id as usize));
                        next = (*next).next;
                    }
                }
                assert!(next.is_null());
            }
        } else {
            assert!(trace.calls.windows(2).all(|pair| pair[0][2] < pair[1][2]));
            s.word(trace.key);
        }
        s.record("walk", t + 1, 250);
    }
}

fn replay(gl: bool, fixture: &'static str, count: usize) {
    assert_eq!(fixture.lines().count(), count);
    let mut s = Sweep { seed: 0x5ab056, digest: OFFSET, records: fixture.lines() };
    // All these native records contain only numbers and nullable raw pointers.
    unsafe {
        let mut nodes: [Node; N] = zeroed();
        let mut leaves: [Leaf; N + 33] = zeroed();
        let mut planes: [Plane; N] = zeroed();
        let mut tree = Tree {
            nodes: nodes.as_mut_ptr(), leaves: leaves.as_mut_ptr(),
            planes: planes.as_mut_ptr(), frame: 0, previous: 0,
        };
        let mut storage = [0; 24];
        let mut view = View {
            planes: zeroed(), clips: zeroed(), storage: storage.as_mut_ptr(), indexes: zeroed(),
        };
        let mut fragments: [Efrag; N] = zeroed();
        tree.setup(&mut s);
        let links = fragments.as_mut_ptr();
        for i in 0..N { (*tree.leaves.add(i + 1)).efrags = links.add(i).cast(); }
        marking(&mut s, &mut tree, gl);
        frustum(&mut s, &mut tree, &mut view, gl);
        walks(&mut s, &mut tree, &mut view, gl, &mut fragments);
    }
    assert_eq!(s.records.next(), None);
}

#[test]
fn gl_and_gles_visibility() {
    replay(true, include_str!("fixtures/gl.txt"), 170);
}

#[test]
fn moving_in_one_pvs_can_restore_and_remove_distant_leaves() {
    unsafe {
        let mut leaves: [Leaf; 4] = zeroed();
        for (leaf, x) in leaves[1..].iter_mut().zip([0., 10., 12.]) {
            leaf.visframe = 1;
            leaf.bounds = [x, 0., 0., x, 0., 0.];
        }
        leaves[3].contents = SKY;
        let mut cache: Cache = zeroed();
        let mut mask = 0;
        let root = [-1000., -1000., -1000., 1000., 1000., 1000.];
        let mut last = ptr::null();
        let mut view = |x, far, sky| {
            RenderVis_Mask(&mut cache, leaves.as_ptr(), 3, &root, &[x, 0., 0.],
                far, 1, 0, sky, last, &mut mask);
            last = &leaves[1];
            mask
        };
        assert_eq!(view(0., 5., 0), 2);
        assert_eq!(view(1., 5., 0), 2);
        assert_eq!(view(1., 9., 0), 6); // exact contact
        assert_eq!(view(2., 10., 0), 6);
        assert_eq!(view(2., 10., 1), 14);
        assert_eq!(view(3., 10., 1), 14);
        assert_eq!(view(1., 10., 1), 6);
        assert_eq!(view(0., 9., 1), 2);
    }
}

#[test]
fn gl_contact_and_sibling_planes() {
    let mut planes: [Plane; 4] = unsafe { zeroed() };
    planes[0].normal = [-1., 0., 0.];
    planes[0].signbits = 1;
    planes[1].normal = [0., 1., 0.];
    let gl: Gl = unsafe { zeroed() };
    let hw = unsafe { Hardware::new(&gl, &planes) };
    let clip = |lo: Vec3, hi: Vec3, mask| {
        let bounds = [lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]];
        let expected = gl_clip::<true>(&planes, &lo, &hi, mask);
        assert_eq!(unsafe { hw.clip(&bounds, mask) }, expected);
        expected
    };
    let parent = clip([-3., -2., 0.], [0., 2., 0.], 15);
    assert_eq!(parent, 2);
    assert_eq!(clip([-2., 0., 0.], [-1., 2., 0.], parent), 0);
    assert_eq!(clip([-2., -2., 0.], [-1., 0., 0.], parent), 2);
    assert_eq!(clip([-2., -2., 0.], [-1., -1., 0.], parent), FULLY_CLIPPED);
}

#[test]
fn indirect_coverage_keeps_uncovered_chain_order() {
    unsafe {
        let mut head: *mut Face = ptr::null_mut();
        let texture = (&raw mut head).cast::<u8>();
        let mut faces: [Face; 3] = zeroed();
        for face in &mut faces {
            face.stamp = 1;
            face.info = &texture;
        }
        let mut w: World = zeroed();
        let first = faces.as_mut_ptr();
        w.surfaces = first.cast();
        w.stride = size_of::<Face>();
        w.flags = offset_of!(Face, flags);
        w.frame = 1;
        let mut node: Node = zeroed();
        node.surfaces = [0, 3];
        let covered = [0u8, 1, 0];
        let mut gl = Gl {
            texinfo: offset_of!(Face, info), texture: 0, surface_chain: offset_of!(Face, next),
            texture_chain: 0, textures: ptr::null(), mirror: 0, mirror_index: -1,
            rebuild: None, covered: covered.as_ptr(), keep_stamps: 0,
        };
        let planes = zeroed();
        for fallback in [false, true] {
            head = ptr::null_mut();
            if fallback { gl.covered = ptr::null(); }
            let hw = Hardware::new(&gl, &planes);
            assert!(hw.faces(&w, &node, 1., 0).is_ok());
            assert_eq!(head, first.add(2));
            if fallback {
                assert_eq!((*head).next, first.add(1));
                head = (*head).next;
            }
            assert_eq!((*head).next, first);
            assert!((*first).next.is_null());
        }
    }
}

#[test]
fn opaque_leaf_keeps_entities_and_restores_marks_for_other_passes() {
    unsafe {
        let mut face: Face = zeroed();
        let mut mark = (&raw mut face).cast();
        let mut entity = Entity { model: &2, stamp: 0 };
        let mut fragment: Efrag = zeroed();
        fragment.entity = (&raw mut entity).cast();
        let mut leaf: Leaf = zeroed();
        leaf.contents = -1;
        leaf.marks = &raw mut mark;
        leaf.count = 1;
        leaf.efrags = (&raw mut fragment).cast();
        let mut visible = ptr::null_mut();
        let mut count = 0;
        let mut w: World = zeroed();
        w.eye = &[0.; 3];
        w.visible = &raw mut visible;
        w.count = &raw mut count;
        w.capacity = 1;
        w.stamp = offset_of!(Entity, stamp);
        // A full pass must not mark this entity seen. Retry the same leaf
        // with room in the same frame, then check duplicate suppression.
        w.frame = 1;
        count = 1;
        assert!(w.leaf(&raw mut leaf, false).is_ok());
        assert_eq!((count, entity.stamp, visible), (1, 0, ptr::null_mut()));
        count = 0;
        assert!(w.leaf(&raw mut leaf, false).is_ok());
        assert_eq!((count, entity.stamp, visible), (1, w.frame, fragment.entity));
        count = 0;
        assert!(w.leaf(&raw mut leaf, false).is_ok());
        assert_eq!(count, 0);
        let mut gl: Gl = zeroed();
        let planes = zeroed();
        let mut bad = 0;
        // Successful indirect draw, showtris/reflection, failed dispatch,
        // then a mixed leaf that still needs the CPU walk.
        for (key, covered, keep, stamped) in [
            (1, true, 0, false), (1, true, 1, true), (1, false, 0, true), (0, true, 0, true),
        ] {
            w.frame += 1;
            count = 0;
            leaf.key = key;
            gl.covered = if covered { &1 } else { ptr::null() };
            gl.keep_stamps = keep;
            assert_eq!(RenderVis_WalkGL(&w, (&raw mut leaf).cast(), &planes, &gl, &mut bad), 0);
            assert_eq!(face.stamp == w.frame, stamped);
            assert_eq!(count, 1);
            assert_eq!(visible, fragment.entity);
            assert_eq!(entity.stamp, w.frame);
        }
    }
}

#[test]
fn websoft_visibility() {
    replay(false, include_str!("fixtures/websoft.txt"), 105);
}

#[test]
fn deep_walk_restores_sibling_clips_and_keys() {
    // A hidden world must still order every visible leaf. Descend through
    // alternating sides, then unwind past both frustum and range rejects.
    unsafe {
        let mut nodes: [Node; N] = zeroed();
        let mut leaves: [Leaf; N + 1] = zeroed();
        let mut planes: [Plane; N] = zeroed();
        let root = nodes.as_mut_ptr();
        for leaf in &mut leaves {
            leaf.contents = -1;
            leaf.key = -1;
        }
        let far = leaves.as_mut_ptr();
        for i in 0..N {
            let node = root.add(i);
            // As in CL_BrushNodes, every internal child has one parent.
            if i != 0 { (*node).parent = root.add(i - 1); }
            let side = i & 1;
            planes[i].dist = side as f32;
            (*node).plane = &mut planes[i];
            (*node).bounds = [-3., -3., -3., 3., 3., 3.];
            (*node).surfaces = [0, 1];
            (*node).children[side] = if i + 1 < N { node.add(1) } else { far.add(N).cast() };
            (*node).children[side ^ 1] = far.add(i).cast();
            let x = match i % 3 { 0 => -0.75, 1 => 2., _ => 0. };
            (*far.add(i)).bounds = [x, 0., 0., x, 0., 0.];
        }
        let eye = [0.; 3];
        let mut world: World = zeroed();
        world.eye = &eye;
        world.modelorg = &eye;
        world.farclip = 1.;
        let mut clips: [ClipPlane; 4] = zeroed();
        for p in &mut clips { p.dist = -0.5; }
        clips[0].normal = [1., 0., 0.];
        let mut indexes = [ptr::null_mut(); 4];
        let mut storage = [0; 24];
        RenderVis_FrustumIndexes(clips.as_ptr(), storage.as_mut_ptr(), indexes.as_mut_ptr());
        let mut key = 0;
        let mut bad = 0;
        assert_eq!(RenderVis_WalkSoft(&world, root, clips.as_ptr(), indexes.as_ptr().cast(),
            0, 1, &mut key, render, &mut bad), 0);
        assert_eq!(leaves[N].key, 0);
        let mut expected = 1;
        for i in (0..N).rev() {
            expected += 1; // nonempty splitter
            if i % 3 == 2 {
                assert_eq!(leaves[i].key, expected);
                expected += 1;
            } else {
                assert_eq!(leaves[i].key, -1);
            }
        }
        assert_eq!(key, expected);
    }
}
