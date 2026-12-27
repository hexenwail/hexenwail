// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld player collision queries, from engine/hexenworld/shared/pmovetst.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The engine and the isolated C movement caller share one playermove_t layout.
// Queries are single-threaded and non-reentrant. Only the reusable six-plane
// box is local; BSP storage is borrowed from each model during a query.

use core::ffi::{c_char, c_int, CStr};
use core::mem::{align_of, offset_of, size_of};

use crate::mathlib::{MPlane, Vec3};
use crate::movement::{dot, local_segment, trace_angles};
use crate::msg_io::UsercmdC;
use crate::world_hull::facts;
use crate::world_trace::{contents, hull_check, BoxHull, Hull, HullQuery, Trace, TracePlane};

#[repr(C)]
pub(super) struct Physent {
    pub(super) origin: Vec3,
    pub(super) model: *const u8,
    pub(super) mins: Vec3,
    pub(super) maxs: Vec3,
    pub(super) angles: Vec3,
    pub(super) info: c_int,
}

pub(super) const MAX_PHYSENTS: usize = 64;

#[repr(C)]
pub(super) struct PlayerMoveState {
    sequence: c_int,
    pub(super) origin: Vec3,
    pub(super) angles: Vec3,
    pub(super) velocity: Vec3,
    pub(super) oldbuttons: c_int,
    pub(super) waterjumptime: f32,
    pub(super) teleport_time: f32,
    pub(super) dead: c_int,
    pub(super) spectator: c_int,
    pub(super) hasted: f32,
    pub(super) movetype: c_int,
    pub(super) crouched: c_int,
    pub(super) numphysent: c_int,
    pub(super) physents: [Physent; MAX_PHYSENTS],
    pub(super) cmd: UsercmdC,
    pub(super) numtouch: c_int,
    pub(super) touchindex: [c_int; MAX_PHYSENTS],
}

// pmtrace_t is returned by value. Unlike world_trace::Trace, ent is the
// physent array index, not an edict pointer (nor the physent's info field).
pub type PmTrace = Trace<c_int>;

#[cfg(all(feature = "pmove", feature = "engine_storage"))]
pub(super) use crate::pmove::storage::{player_maxs, player_maxs_crouch, player_mins, pmove};
#[cfg(not(all(feature = "pmove", feature = "engine_storage")))]
extern "C" {
    pub(super) static mut pmove: PlayerMoveState;
    pub(super) static mut player_mins: Vec3;
    static mut player_maxs: Vec3;
    static mut player_maxs_crouch: Vec3;
}

extern "C" {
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
    pe.model.add(facts().model_hulls).cast::<Hull>().add(index)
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
    let hull = model_hull(&pmove.physents[0], 0);
    contents::<Player>(hull, (*hull).firstclipnode, p, c"PM_PointContents")
}

#[no_mangle]
pub unsafe extern "C" fn PM_PlayerMove(start: *const f32, end: *const f32) -> PmTrace {
    let start = *start.cast::<Vec3>();
    let end = *end.cast::<Vec3>();
    let mut total = PmTrace::sweep(end, -1);
    total.allsolid = 0;
    let crouched = pmove.crouched != 0;
    for i in 0..pmove.numphysent {
        let pe = &pmove.physents[i as usize];
        // The old beast-speed branch is commented out in pmovetst.c. Even
        // at hasted == 1.666, only crouched changes hulls or player bounds.
        let hull = if pe.model.is_null() {
            &*hull_for_box(pe, crouched)
        } else {
            &*model_hull(pe, if crouched { 3 } else { 1 })
        };
        let angles = if pe.model.is_null() { None } else { trace_angles(pe.angles) };
        let (mut from, mut to) = local_segment(start, end, pe.origin, angles);
        let z = hull.clip_mins[2];
        from[2] -= z;
        to[2] -= z;

        // C seeds endpos from the *world* endpoint, including for starts
        // in solid. Only an impact replaces it with a local midpoint.
        let mut trace = PmTrace::sweep([end[0], end[1], end[2] - z], i);
        hull_check::<Player>(hull, hull.firstclipnode, 0.0, 1.0, from.as_ptr(), to.as_ptr(), &mut trace);
        trace.endpos[2] += z;
        trace.rotate_impact(angles);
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

// Both movement replays compare this layout with the target headers.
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

// The movement replay checks both targets, including msg_io's UsercmdC.
layout!(PlayerMoveState, PMPlayerMove_sizeof, PMPlayerMove_alignof,
    sequence => PMPlayerMove_offsetof_sequence, origin => PMPlayerMove_offsetof_origin,
    angles => PMPlayerMove_offsetof_angles, velocity => PMPlayerMove_offsetof_velocity,
    oldbuttons => PMPlayerMove_offsetof_oldbuttons, waterjumptime => PMPlayerMove_offsetof_waterjumptime,
    teleport_time => PMPlayerMove_offsetof_teleport_time, dead => PMPlayerMove_offsetof_dead,
    spectator => PMPlayerMove_offsetof_spectator, hasted => PMPlayerMove_offsetof_hasted,
    movetype => PMPlayerMove_offsetof_movetype, crouched => PMPlayerMove_offsetof_crouched,
    numphysent => PMPlayerMove_offsetof_numphysent, physents => PMPlayerMove_offsetof_physents,
    cmd => PMPlayerMove_offsetof_cmd, numtouch => PMPlayerMove_offsetof_numtouch,
    touchindex => PMPlayerMove_offsetof_touchindex);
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
