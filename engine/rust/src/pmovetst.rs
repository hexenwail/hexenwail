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

use core::ffi::{c_char, c_int, CStr};
use core::mem::{align_of, offset_of, size_of};

use crate::mathlib::{MPlane, Vec3};
use crate::movement::{dot, rotate_pair, rotated};
use crate::world_trace::{contents, hull_check, BoxHull, Hull, HullQuery, Trace, TracePlane};
#[cfg(feature = "pmove")]
pub(super) use crate::world_trace::{CONTENTS_EMPTY, CONTENTS_SOLID};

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
pub type PmTrace = Trace<c_int>;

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
}

static mut BOX: BoxHull = BoxHull::EMPTY;
static mut BOX_HULL: Hull = unsafe { BoxHull::hull(&raw mut BOX) };

#[no_mangle]
pub unsafe extern "C" fn PM_InitBoxHull() {
    BoxHull::init(&raw mut BOX);
}

unsafe fn hull_for_box(pe: &Physent, crouched: bool) -> *const Hull {
    let maxs = if crouched { player_maxs_crouch } else { player_maxs };
    BoxHull::expand(&raw mut BOX, pe.mins, pe.maxs, player_mins, maxs);
    &raw const BOX_HULL
}

unsafe fn model_hull(pe: &Physent, index: usize) -> *const Hull {
    pe.model.add(PM_ModelHulls).cast::<Hull>().add(index)
}

struct Player;

impl HullQuery for Player {
    type Entity = c_int;
    const POINT: &'static CStr = c"PM_HullPointContents";
    const TRACE: &'static CStr = c"PM_RecursiveHullCheck";

    unsafe fn bad_node(func: *const c_char) -> ! {
        // Even hwsv uses Sys_Error for prediction's collision queries.
        Sys_Error(c"%s: bad node number".as_ptr(), func);
    }

    #[inline]
    fn oblique(plane: &MPlane, p: &Vec3) -> f32 {
        // pmovetst uses DotProduct (single), not world.c's DotProductDBL.
        dot(plane.normal, *p) - plane.dist
    }
}

#[no_mangle]
pub unsafe extern "C" fn PM_HullPointContents(hull: *const Hull, num: c_int, p: *const f32) -> c_int {
    contents::<Player>(hull, num, p, Player::POINT)
}

#[no_mangle]
pub unsafe extern "C" fn PM_PointContents(p: *const f32) -> c_int {
    let hull = model_hull(&*PM_Physents, 0);
    contents::<Player>(hull, (*hull).firstclipnode, p, c"PM_PointContents")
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
        let rotated = !pe.model.is_null() && rotated(pe.angles);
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
        hull_check::<Player>(hull, hull.firstclipnode, 0.0, 1.0, from.as_ptr(), to.as_ptr(), &mut trace);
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
