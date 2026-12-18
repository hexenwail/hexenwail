// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld player collision queries, from engine/hexenworld/shared/pmovetst.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The movement target supplies the command, player bounds and physents.
// Queries are single-threaded and non-reentrant: only the reusable six-plane
// box is ours. BSP storage is borrowed from each model during a query.

use core::ffi::{c_char, c_int, c_uint};
use core::mem::{align_of, offset_of, size_of};

use crate::mathlib::{AngleVectors, MPlane, Vec3};
use crate::world_trace::{Hull, MClipNode, TracePlane};

pub(super) const CONTENTS_EMPTY: c_int = -1;
pub(super) const CONTENTS_SOLID: c_int = -2;
const DIST_EPSILON: f64 = 0.03125;
const PRINT_DEVEL: c_uint = 2;

#[repr(C)]
pub(super) struct Physent {
    origin: Vec3,
    pub(super) model: *const u8,
    mins: Vec3,
    maxs: Vec3,
    angles: Vec3,
    pub(super) info: c_int,
}

// pmtrace_t is returned by value. Unlike world_trace::Trace, ent is the
// physent array index, not an edict pointer (nor the physent's info field).
#[repr(C)]
pub struct PmTrace {
    pub(super) allsolid: c_int,
    pub(super) startsolid: c_int,
    inopen: c_int,
    inwater: c_int,
    pub(super) fraction: f32,
    pub(super) endpos: Vec3,
    pub(super) plane: TracePlane,
    pub(super) ent: c_int,
}

extern "C" {
    // pmovetst_target.c, compiled against the target's own headers.
    static PM_Physents: *const Physent;
    static PM_NumPhysent: *const c_int;
    static PM_Crouched: *const c_int;
    static PM_ModelHulls: usize;

    pub(super) static mut player_mins: Vec3;
    static mut player_maxs: Vec3;
    static mut player_maxs_crouch: Vec3;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

static mut BOX_NODES: [MClipNode; 6] = [const { MClipNode { planenum: 0, children: [0; 2] } }; 6];
static mut BOX_PLANES: [MPlane; 6] = [const {
    MPlane { normal: [0.0; 3], dist: 0.0, r#type: 0, signbits: 0, pad: [0; 2] }
}; 6];
static mut BOX_HULL: Hull = Hull {
    clipnodes: (&raw mut BOX_NODES).cast(),
    planes: (&raw mut BOX_PLANES).cast(),
    firstclipnode: 0,
    lastclipnode: 5,
    clip_mins: [0.0; 3],
    clip_maxs: [0.0; 3],
};

#[no_mangle]
pub unsafe extern "C" fn PM_InitBoxHull() {
    for i in 0..6 {
        let side = i & 1;
        BOX_NODES[i].planenum = i as c_int;
        BOX_NODES[i].children[side] = CONTENTS_EMPTY;
        BOX_NODES[i].children[side ^ 1] = if i == 5 { CONTENTS_SOLID } else { (i + 1) as c_int };
        BOX_PLANES[i].r#type = (i / 2) as u8;
        BOX_PLANES[i].normal[i / 2] = 1.0;
    }
}

unsafe fn hull_for_box(pe: &Physent, crouched: bool) -> *const Hull {
    let maxs = if crouched { player_maxs_crouch } else { player_maxs };
    for i in 0..3 {
        BOX_PLANES[2 * i].dist = pe.maxs[i] - player_mins[i];
        BOX_PLANES[2 * i + 1].dist = pe.mins[i] - maxs[i];
    }
    &raw const BOX_HULL
}

unsafe fn model_hull(pe: &Physent, index: usize) -> *const Hull {
    pe.model.add(PM_ModelHulls).cast::<Hull>().add(index)
}

#[inline]
pub(super) fn dot(a: Vec3, b: Vec3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

#[inline]
fn distance(plane: &MPlane, point: Vec3) -> f32 {
    // pmovetst uses DotProduct (single), not world.c's DotProductDBL.
    let axis = plane.r#type as usize;
    if axis < 3 {
        point[axis] - plane.dist
    } else {
        dot(plane.normal, point) - plane.dist
    }
}

#[inline]
unsafe fn split(hull: &Hull, num: c_int, caller: *const c_char) -> (&MClipNode, &MPlane) {
    if num < hull.firstclipnode || num > hull.lastclipnode {
        Sys_Error(c"%s: bad node number".as_ptr(), caller);
    }
    let node = &*hull.clipnodes.add(num as usize);
    (node, &*hull.planes.add(node.planenum as usize))
}

#[inline]
unsafe fn contents(hull: *const Hull, mut num: c_int, point: *const Vec3, caller: *const c_char) -> c_int {
    while num >= 0 {
        let (node, plane) = split(&*hull, num, caller);
        num = node.children[(distance(plane, *point) < 0.0) as usize];
    }
    num
}

#[no_mangle]
pub unsafe extern "C" fn PM_HullPointContents(hull: *const Hull, num: c_int, p: *const f32) -> c_int {
    contents(hull, num, p.cast(), c"PM_HullPointContents".as_ptr())
}

#[no_mangle]
pub unsafe extern "C" fn PM_PointContents(p: *const f32) -> c_int {
    let hull = model_hull(&*PM_Physents, 0);
    contents(hull, (*hull).firstclipnode, p.cast(), c"PM_PointContents".as_ptr())
}

// Only a split's near half needs a stack frame. Continue through the far
// half with the new origin and fraction after checking its first contents.
unsafe fn recursive_hull_check(
    hull: &Hull,
    mut num: c_int,
    mut p1f: f32,
    p2f: f32,
    mut p1: Vec3,
    p2: Vec3,
    trace: &mut PmTrace,
) -> bool {
    while num >= 0 {
        let (node, plane) = split(hull, num, c"PM_RecursiveHullCheck".as_ptr());
        let t1 = distance(plane, p1);
        let t2 = distance(plane, p2);
        if t1 >= 0.0 && t2 >= 0.0 {
            num = node.children[0];
            continue;
        }
        if t1 < 0.0 && t2 < 0.0 {
            num = node.children[1];
            continue;
        }

        // DIST_EPSILON promotes the numerator and division to double, but
        // t1-t2 is still evaluated in float. Round before interpolating.
        let side = (t1 < 0.0) as usize;
        let bias = if side == 1 { DIST_EPSILON } else { -DIST_EPSILON };
        let mut frac = (((t1 as f64 + bias) / (t1 - t2) as f64) as f32).clamp(0.0, 1.0);
        let midpoint = |f: f32| {
            let mid = core::array::from_fn(|i| p1[i] + f * (p2[i] - p1[i]));
            (p1f + (p2f - p1f) * f, mid)
        };
        let (mut midf, mut mid) = midpoint(frac);
        if !recursive_hull_check(hull, node.children[side], p1f, midf, p1, mid, trace) {
            return false;
        }
        num = node.children[side ^ 1];
        if PM_HullPointContents(hull, num, mid.as_ptr()) != CONTENTS_SOLID {
            p1f = midf;
            p1 = mid;
            continue;
        }
        if trace.allsolid != 0 {
            return false;
        }

        trace.plane = if side == 0 {
            TracePlane { normal: plane.normal, dist: plane.dist }
        } else {
            TracePlane { normal: plane.normal.map(|x| -x), dist: -plane.dist }
        };
        while PM_HullPointContents(hull, hull.firstclipnode, mid.as_ptr()) == CONTENTS_SOLID {
            frac = (frac as f64 - 0.1) as f32;
            // As in world_trace, don't spin forever if a NaN never backs out.
            if !(frac >= 0.0) {
                CON_Printf(PRINT_DEVEL, c"backup past 0\n".as_ptr());
                break;
            }
            (midf, mid) = midpoint(frac);
        }
        trace.fraction = midf;
        trace.endpos = mid;
        return false;
    }

    if num == CONTENTS_SOLID {
        trace.startsolid = 1;
    } else {
        trace.allsolid = 0;
        if num == CONTENTS_EMPTY {
            trace.inopen = 1;
        } else {
            trace.inwater = 1;
        }
    }
    true
}

unsafe fn rotate_pair(angles: Vec3, a: &mut Vec3, b: &mut Vec3) {
    let mut forward = [0.0; 3];
    let mut right = [0.0; 3];
    let mut up = [0.0; 3];
    AngleVectors(angles.as_ptr(), forward.as_mut_ptr(), right.as_mut_ptr(), up.as_mut_ptr());
    for v in [a, b] {
        *v = [dot(*v, forward), -dot(*v, right), dot(*v, up)];
    }
}

#[no_mangle]
pub unsafe extern "C" fn PM_PlayerMove(start: *const f32, end: *const f32) -> PmTrace {
    let start = *start.cast::<Vec3>();
    let end = *end.cast::<Vec3>();
    let mut total = PmTrace {
        allsolid: 0,
        startsolid: 0,
        inopen: 0,
        inwater: 0,
        fraction: 1.0,
        endpos: end,
        plane: TracePlane { normal: [0.0; 3], dist: 0.0 },
        ent: -1,
    };
    let crouched = *PM_Crouched != 0;
    for i in 0..*PM_NumPhysent {
        let pe = &*PM_Physents.add(i as usize);
        // The old beast-speed branch is commented out in pmovetst.c. Even
        // at hasted == 1.666, only crouched changes hulls or player bounds.
        let hull = if pe.model.is_null() {
            &*hull_for_box(pe, crouched)
        } else {
            &*model_hull(pe, if crouched { 3 } else { 1 })
        };
        let mut from = core::array::from_fn(|j| start[j] - pe.origin[j]);
        let mut to = core::array::from_fn(|j| end[j] - pe.origin[j]);
        let rotated = !pe.model.is_null() && pe.angles.iter().any(|a| a.abs() > 1.0);
        if rotated {
            rotate_pair(pe.angles, &mut from, &mut to);
        }
        let z = hull.clip_mins[2];
        from[2] -= z;
        to[2] -= z;

        // C seeds endpos from the *world* endpoint, including for starts
        // in solid. Only an impact replaces it with a local midpoint.
        let mut trace = PmTrace {
            allsolid: 1,
            startsolid: 0,
            inopen: 0,
            inwater: 0,
            fraction: 1.0,
            endpos: [end[0], end[1], end[2] - z],
            plane: TracePlane { normal: [0.0; 3], dist: 0.0 },
            ent: i,
        };
        recursive_hull_check(hull, hull.firstclipnode, 0.0, 1.0, from, to, &mut trace);
        trace.endpos[2] += z;
        if rotated && trace.fraction != 1.0 {
            rotate_pair(pe.angles.map(|x| -x), &mut trace.endpos, &mut trace.plane.normal);
        }
        if trace.allsolid != 0 {
            trace.startsolid = 1;
        }
        if trace.startsolid != 0 {
            trace.fraction = 0.0;
        }
        // A tie belongs to the first physent, even at fraction zero.
        if trace.fraction < total.fraction {
            for j in 0..3 {
                trace.endpos[j] += pe.origin[j];
            }
            total = trace;
        }
    }
    total
}

#[no_mangle]
pub unsafe extern "C" fn PM_TestPlayerPosition(pos: *const f32) -> c_int {
    let trace = PM_PlayerMove(pos, pos);
    (trace.allsolid == 0 && trace.startsolid == 0) as c_int
}

// Compared to the target headers by pmovetst/tests/diff_harness.c.
macro_rules! layout {
    ($ty:ty, $size:ident, $align:ident, $($field:ident => $offset:ident),+) => {
        #[no_mangle]
        pub extern "C" fn $size() -> usize { size_of::<$ty>() }
        #[no_mangle]
        pub extern "C" fn $align() -> usize { align_of::<$ty>() }
        $(
            #[no_mangle]
            pub extern "C" fn $offset() -> usize { offset_of!($ty, $field) }
        )+
    };
}
#[cfg(feature = "pmove")]
pub(super) use layout;

layout!(Physent, PMPhysent_sizeof, PMPhysent_alignof,
    origin => PMPhysent_offsetof_origin, model => PMPhysent_offsetof_model,
    mins => PMPhysent_offsetof_mins, maxs => PMPhysent_offsetof_maxs,
    angles => PMPhysent_offsetof_angles, info => PMPhysent_offsetof_info);
layout!(TracePlane, PMPlane_sizeof, PMPlane_alignof,
    normal => PMPlane_offsetof_normal, dist => PMPlane_offsetof_dist);
layout!(PmTrace, PMTrace_sizeof, PMTrace_alignof,
    allsolid => PMTrace_offsetof_allsolid, startsolid => PMTrace_offsetof_startsolid,
    inopen => PMTrace_offsetof_inopen, inwater => PMTrace_offsetof_inwater,
    fraction => PMTrace_offsetof_fraction, endpos => PMTrace_offsetof_endpos,
    plane => PMTrace_offsetof_plane, ent => PMTrace_offsetof_ent);
