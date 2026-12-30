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

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, CStr};
use core::mem::{align_of, offset_of, size_of};

use crate::mathlib::{MPlane, Vec3};
use crate::movement::dot;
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
// SAFETY: BOX has a fixed address for the lifetime of the retained hull.
static mut BOX_HULL: Hull = unsafe { BoxHull::hull(&raw mut BOX) };

/// # Safety
/// Run on the engine thread with no prediction queries in progress.
#[no_mangle]
pub unsafe extern "C" fn PM_InitBoxHull() {
    // SAFETY: initialization has exclusive access to the static scratch box.
    unsafe { BoxHull::init(&raw mut BOX) };
}

/// # Safety
/// The caller owns the initialized scratch box until the resulting hull has
/// been traced. Player bounds must remain initialized and stable.
unsafe fn hull_for_box(pe: &Physent, crouched: bool) -> *const Hull {
    // SAFETY: the active prediction query owns BOX and the bounds are stable.
    let maxs = unsafe { if crouched { player_maxs_crouch } else { player_maxs } };
    // SAFETY: BOX is initialized and no earlier trace is using its planes.
    unsafe { BoxHull::expand(&raw mut BOX, pe.mins, pe.maxs, player_mins, maxs) };
    &raw const BOX_HULL
}

/// # Safety
/// `pe.model` must address a live target model with hull `index`.
unsafe fn model_hull(pe: &Physent, index: usize) -> *const Hull {
    // SAFETY: the linked target provides the model layout for this query.
    let offset = unsafe { facts() }.model_hulls;
    // SAFETY: the model's hull array contains the requested entry.
    unsafe { pe.model.add(offset).cast::<Hull>().add(index) }
}

struct Player;

impl HullQuery for Player {
    type Entity = c_int;
    const POINT: &'static CStr = c"PM_HullPointContents";
    const TRACE: &'static CStr = c"PM_RecursiveHullCheck";

    /// # Safety
    /// `func` must name the failing query as a live NUL-terminated string.
    unsafe fn bad_node(func: *const c_char) -> ! {
        // Even hwsv uses Sys_Error for prediction's collision queries.
        // SAFETY: the sole %s argument is the caller's C string.
        unsafe { Sys_Error(c"%s: bad node number".as_ptr(), func) }
    }

    #[forbid(unsafe_code)]
    #[inline]
    fn oblique(plane: &MPlane, p: &Vec3) -> f32 {
        // pmovetst uses DotProduct (single), not world.c's DotProductDBL.
        dot(plane.normal, *p) - plane.dist
    }
}

/// # Safety
/// `p` must point to a readable Vec3. For nonnegative `num`, the hull
/// and its reachable clipnodes and planes must be live and stable.
#[no_mangle]
pub unsafe extern "C" fn PM_HullPointContents(hull: *const Hull, num: c_int, p: *const f32) -> c_int {
    // SAFETY: the caller supplies the point and the reachable BSP storage.
    unsafe { contents::<Player>(hull, num, p, Player::POINT) }
}

/// # Safety
/// `p` must point to a readable Vec3. On the engine thread, physent zero
/// must hold the world model with a live, stable point hull and BSP.
#[no_mangle]
pub unsafe extern "C" fn PM_PointContents(p: *const f32) -> c_int {
    // SAFETY: the world model supplies hull zero throughout this query.
    let hull = unsafe { model_hull(&pmove.physents[0], 0) };
    // SAFETY: start at that hull's root with the caller's readable point.
    unsafe { contents::<Player>(hull, (*hull).firstclipnode, p, c"PM_PointContents") }
}

#[forbid(unsafe_code)]
mod collision {
    use super::{c_int, Physent, PmTrace, Vec3};
    use crate::movement::{local_segment, trace_angles};

    pub(super) fn sweep(
        start: Vec3,
        end: Vec3,
        physents: &[Physent],
        mut clip: impl FnMut(usize, Vec3, Vec3, &mut PmTrace),
    ) -> PmTrace {
        let mut total = PmTrace::sweep(end, -1);
        total.allsolid = 0;
        for (i, pe) in physents.iter().enumerate() {
            let angles = if pe.model.is_null() { None } else { trace_angles(pe.angles) };
            let (from, to) = local_segment(start, end, pe.origin, angles);
            let mut trace = PmTrace::sweep(end, i as c_int);
            clip(i, from, to, &mut trace);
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

    pub(super) fn clip(
        z: f32, mut from: Vec3, mut to: Vec3, trace: &mut PmTrace,
        walk: impl FnOnce(Vec3, Vec3, &mut PmTrace),
    ) {
        from[2] -= z;
        to[2] -= z;
        // C seeds endpos from the *world* endpoint, including for starts
        // in solid. Only an impact replaces it with a local midpoint.
        trace.endpos[2] -= z;
        walk(from, to, trace);
        trace.endpos[2] += z;
    }

    pub(super) fn valid(trace: &PmTrace) -> bool {
        trace.allsolid == 0 && trace.startsolid == 0
    }
}

/// # Safety
/// Both endpoints must point to readable Vec3s. The engine thread must
/// supply stable player bounds, a bounded initialized physent list and
/// live BSPs for all non-null models. No other query may use the scratch
/// box initialized by PM_InitBoxHull until this query returns.
#[no_mangle]
pub unsafe extern "C" fn PM_PlayerMove(start: *const f32, end: *const f32) -> PmTrace {
    // SAFETY: read the two complete triples before any scratch box writes.
    let (start, end) = unsafe { (*start.cast::<Vec3>(), *end.cast::<Vec3>()) };
    // SAFETY: only the collision inputs, not the fields updated by PlayerMove,
    // are shared for this non-reentrant query.
    let (crouched, count, entries) = unsafe {
        (pmove.crouched != 0, pmove.numphysent, &*(&raw const pmove.physents))
    };
    let physents = &entries[..count.max(0) as usize];
    collision::sweep(start, end, physents, |i, from, to, trace| {
        let pe = &physents[i];
        // The old beast-speed branch is commented out in pmovetst.c. Even
        // at hasted == 1.666, only crouched changes hulls or player bounds.
        let hull = if pe.model.is_null() {
            // SAFETY: the previous walk has ended; this query owns BOX.
            unsafe { hull_for_box(pe, crouched) }
        } else {
            // SAFETY: the active physent's model contains both player hulls.
            unsafe { model_hull(pe, if crouched { 3 } else { 1 }) }
        };
        // SAFETY: either backing store stays live and stable for this walk.
        let (z, root) = unsafe { ((*hull).clip_mins[2], (*hull).firstclipnode) };
        collision::clip(z, from, to, trace, |from, to, trace| {
            // SAFETY: the BSP is live, both endpoints are local triples and
            // the walk has exclusive access to this candidate's result.
            unsafe {
                hull_check::<Player>(hull, root, 0.0, 1.0, from.as_ptr(), to.as_ptr(), trace)
            };
        });
    })
}

/// # Safety
/// The same query and storage requirements as PM_PlayerMove apply, with
/// `pos` supplying both endpoints.
#[no_mangle]
pub unsafe extern "C" fn PM_TestPlayerPosition(pos: *const f32) -> c_int {
    // SAFETY: a zero-length sweep may share its two read-only endpoints.
    let trace = unsafe { PM_PlayerMove(pos, pos) };
    collision::valid(&trace) as c_int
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
