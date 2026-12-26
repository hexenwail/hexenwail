// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the client movement of engine/hexen2/sv_phys.c and
// engine/hexenworld/server/sv_phys.c: Hexen II's SV_CheckStuck,
// SV_CheckWater, SV_WallFriction, SV_TryUnstick, SV_WalkMove and
// SV_Physics_Client, and HexenWorld's SV_Physics_Client.  The third
// sv_phys.c slice of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Hexen II moves players on the server: SV_Physics_Client runs the
// PlayerPreThink/PostThink pair around one movetype's move, and for
// MOVETYPE_WALK that is SV_WalkMove -- a slide (SV_FlyMove), and if it hit
// a step, the same move again from a step up, kept only if it lands on good
// ground.  HexenWorld moves players on the client (pmove), so all of that is
// `#if 0' in its server; what it keeps is a short SV_Physics_Client that
// sweeps the server's view of a player from oldorigin to origin and runs
// the touch.  The two share no code, and each protocol's arm is its own
// (world_trace_hw).  The C originals moved verbatim into
// engine/rust/sv_phys/tests/.
//
// The isolated walk harness supplies toss. With the movetype slice linked,
// propagate nested think/touch failures directly, without a C round trip.
//
// FLOAT ARITHMETIC
//
// As in sv_phys.rs: IEEE semantics of the C source, double where the C mixes
// in a double -- host_frametime, the literals 0.5, 0.1, 0.03125 and 0.7, and
// fabs (a double function) -- rounded back where the C stores to a float.

use crate::sv_phys::{copy3, pf};
use crate::world_hull::{facts, v};
#[cfg(feature = "world_trace_hw")]
use crate::sv_phys::impact;
#[cfg(feature = "world_trace_hw")]
use crate::world_move::SV_Move;
#[cfg(not(feature = "world_trace_hw"))]
use crate::c_cast::cvt_c;
#[cfg(not(feature = "world_trace_hw"))]
use crate::world_hull::{edict_to_prog, flags};
#[cfg(not(feature = "world_trace_hw"))]
use crate::world_link::{execute, link_edict};
use crate::world_link::VmResult;
#[cfg(not(feature = "world_trace_hw"))]
use core::ffi::c_int;

#[cfg(not(feature = "world_trace_hw"))]
use crate::movement::{basis, dot, water::{self, Probe}, GROUND_NORMAL_Z, STEP_SIZE};
#[cfg(not(feature = "world_trace_hw"))]
use crate::sv_phys::{
    fly_move, ma_frametime, push_entity, run_think, vi, Phys_HostFrametime, SV_AddGravity,
    SV_CheckVelocity, SV_FlyExtras,
};
#[cfg(not(feature = "world_trace_hw"))]
use crate::world_move::SV_PointContents;
#[cfg(not(feature = "world_trace_hw"))]
use crate::world_move::SV_TestEntityPosition;
#[cfg(not(feature = "world_trace_hw"))]
use crate::world_trace::Trace;
#[cfg(not(feature = "world_trace_hw"))]
use core::ffi::{c_char, c_uint};

/// printsys.h's _PRINT_DEVEL: Con_DPrintf.
#[cfg(not(feature = "world_trace_hw"))]
const PRINT_DEVEL: c_uint = 2;

#[cfg(not(feature = "world_trace_hw"))]
extern "C" {
    fn Phys_SvPlayer() -> *mut u8;
    fn Phys_NoStep() -> c_int;
    fn Phys_ClientActive(num: c_int) -> c_int;
    fn Phys_PlayerPreThink() -> c_int;
    fn Phys_PlayerPostThink() -> c_int;

    fn World_SvTime() -> f64;
    fn World_GlobalSelf() -> *mut c_int;
    fn World_GlobalTime() -> *mut f32;

    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn fabs(x: f64) -> f64;

    #[cfg(not(feature = "sv_phys_move"))]
    fn SV_Physics_Toss(ent: *mut u8);
}

/// `static void SV_CheckStuck (edict_t *ent)`: a big hack to try and fix
/// the rare case of getting stuck in the world clipping hull.
#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_CheckStuck, Phys_TryCheckStuck, check_stuck(ent: *mut u8));
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn check_stuck(ent: *mut u8) -> VmResult<()> {
    let f = facts();
    let p = pf();
    let origin = v(ent, f.v_origin);
    let oldorigin = v(ent, p.v_oldorigin);

    if SV_TestEntityPosition(ent).is_null() {
        copy3(oldorigin, origin);
        return Ok(());
    }

    let mut org = [0.0f32; 3];
    copy3(org.as_mut_ptr(), origin);
    copy3(origin, oldorigin);
    if SV_TestEntityPosition(ent).is_null() {
        CON_Printf(PRINT_DEVEL, c"moved back Unstuck.\n".as_ptr());
        link_edict(ent, 1)?;
        return Ok(());
    }

    for z in 0..18 {
        for i in -1..=1 {
            for j in -1..=1 {
                *origin.add(0) = org[0] + i as f32;
                *origin.add(1) = org[1] + j as f32;
                *origin.add(2) = org[2] + z as f32;
                if SV_TestEntityPosition(ent).is_null() {
                    CON_Printf(PRINT_DEVEL, c"scooted Unstuck.\n".as_ptr());
                    link_edict(ent, 1)?;
                    return Ok(());
                }
            }
        }
    }

    copy3(origin, org.as_ptr());
    // `if (ent->v.oldorigin != ent->v.origin)' compares the two arrays'
    // addresses, which always differ: the C always prints here.
    CON_Printf(PRINT_DEVEL, c"player is stuck.\n".as_ptr());
    Ok(())
}

/// `static qboolean SV_CheckWater (edict_t *ent)`.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn SV_CheckWater(ent: *mut u8) -> c_int {
    let f = facts();
    let p = pf();
    let origin = v(ent, f.v_origin);
    let mut point = *origin.cast::<[f32; 3]>();
    let (level, kind) = water::depth(|probe| {
        point[2] = match probe {
            Probe::Feet => *origin.add(2) + *v(ent, f.v_mins).add(2) + 1.0,
            Probe::Waist => {
                // Sum the hull bounds in float before the double midpoint.
                let span = *v(ent, f.v_mins).add(2) + *v(ent, f.v_maxs).add(2);
                (*origin.add(2) as f64 + span as f64 * 0.5) as f32
            }
            Probe::Eyes => *origin.add(2) + *v(ent, f.v_view_ofs).add(2),
        };
        SV_PointContents(point.as_mut_ptr())
    });
    *v(ent, p.v_waterlevel) = level as f32;
    *v(ent, p.v_watertype) = kind as f32;
    (level > 1) as c_int
}

/// `static void SV_WallFriction (edict_t *ent, trace_t *trace)`.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn SV_WallFriction(ent: *mut u8, trace: *const Trace) {
    let p = pf();
    let velocity = v(ent, p.v_velocity);
    let normal = (*trace).plane.normal;
    let (forward, _, _) = basis(*v(ent, p.v_v_angle).cast::<[f32; 3]>());
    let mut d = dot(normal, forward);

    // `d += 0.5', a double
    d = (d as f64 + 0.5) as f32;
    if d >= 0.0 {
        return;
    }

    // cut the tangential velocity
    let i = dot(normal, *velocity.cast::<[f32; 3]>());
    let mut into = [0.0f32; 3];
    let mut side = [0.0f32; 3];
    for k in 0..3 {
        into[k] = normal[k] * i;
    }
    for k in 0..3 {
        side[k] = *velocity.add(k) - into[k];
    }

    *velocity.add(0) = side[0] * (1.0 + d);
    *velocity.add(1) = side[1] * (1.0 + d);
}

/// `static int SV_TryUnstick (edict_t *ent, vec3_t oldvel)`: the player has
/// come to a dead stop, possibly due to the limited float precision at some
/// angle joins in the BSP hull; try pushing one pixel in each direction.
#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_TryUnstick, Phys_TryUnstick, try_unstick(ent: *mut u8, oldvel: *const f32) -> c_int);
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn try_unstick(ent: *mut u8, oldvel: *const f32) -> VmResult<c_int> {
    let f = facts();
    let p = pf();
    let origin = v(ent, f.v_origin);
    let velocity = v(ent, p.v_velocity);
    let mut oldorg = [0.0f32; 3];
    let mut dir = [0.0f32; 3];
    let mut steptrace: Trace = core::mem::zeroed();
    copy3(oldorg.as_mut_ptr(), origin);

    for i in 0..8 {
        // try pushing a little in an axial direction
        let (x, y) = match i {
            0 => (2.0, 0.0),
            1 => (0.0, 2.0),
            2 => (-2.0, 0.0),
            3 => (0.0, -2.0),
            4 => (2.0, 2.0),
            5 => (-2.0, 2.0),
            6 => (2.0, -2.0),
            _ => (-2.0, -2.0),
        };
        dir[0] = x;
        dir[1] = y;

        push_entity(ent, dir.as_ptr())?;

        // retry the original move
        *velocity.add(0) = *oldvel.add(0);
        *velocity.add(1) = *oldvel.add(1);
        *velocity.add(2) = 0.0;
        // `SV_FlyMove (ent, 0.1, &steptrace)': the double 0.1 as the float
        // parameter
        let clip = fly_move(ent, 0.1f64 as f32, &mut steptrace)?;

        if fabs((oldorg[1] - *origin.add(1)) as f64) > 4.0 || fabs((oldorg[0] - *origin.add(0)) as f64) > 4.0 {
            return Ok(clip);
        }

        // go back to the original pos and try again
        copy3(origin, oldorg.as_ptr());
    }

    for k in 0..3 {
        *velocity.add(k) = 0.0;
    }
    Ok(7) // still not moving
}

/// `static void SV_WalkMove (edict_t *ent)`: only used by players.
#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_WalkMove, Phys_TryWalkMove, walk_move(ent: *mut u8));
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn walk_move(ent: *mut u8) -> VmResult<()> {
    let f = facts();
    let p = pf();
    let origin = v(ent, f.v_origin);
    let velocity = v(ent, p.v_velocity);
    let mut oldorg = [0.0f32; 3];
    let mut oldvel = [0.0f32; 3];
    let mut nosteporg = [0.0f32; 3];
    let mut nostepvel = [0.0f32; 3];
    // One steptrace for both SV_FlyMove calls, as in the C: each stores into
    // it only when it hits a vertical wall, and SV_WallFriction reads
    // whichever stored last.  When neither stored, yet the final clip has
    // bit 2 -- both calls returned 3 (allsolid) or 7 (the crease), or
    // SV_TryUnstick's clip carries it -- the C reads its uninitialised stack
    // trace_t: undefined behaviour, stack garbage in the engine, possibly a
    // NaN normal that poisons the velocity.  Here it is zero: a zero normal
    // makes SV_WallFriction's d 0.5, so it returns before writing anything.
    // The harness builds the C reference with -ftrivial-auto-var-init=zero,
    // which gives the C the same zeros.
    let mut steptrace: Trace = core::mem::zeroed();

    // do a regular slide move unless it looks like you ran into a step
    let oldonground = flags(ent) & f.fl_onground;
    *v(ent, f.v_flags) = (flags(ent) & !f.fl_onground) as f32;

    copy3(oldorg.as_mut_ptr(), origin);
    copy3(oldvel.as_mut_ptr(), velocity);

    let mut clip = fly_move(ent, Phys_HostFrametime() as f32, &mut steptrace)?;

    if (clip & 2) == 0 {
        return Ok(()); // move didn't block on a step
    }

    if oldonground == 0 && *v(ent, p.v_waterlevel) == 0.0 {
        return Ok(()); // don't stair up while jumping
    }

    if *v(ent, f.v_movetype) != p.movetype_walk as f32 {
        return Ok(()); // gibbed by a trigger
    }

    if Phys_NoStep() != 0 {
        return Ok(());
    }

    // sv_player's flags, not ent's, as in the C
    if (flags(Phys_SvPlayer()) & p.fl_waterjump) != 0 {
        return Ok(());
    }

    copy3(nosteporg.as_mut_ptr(), origin);
    copy3(nostepvel.as_mut_ptr(), velocity);

    // try moving up and forward to go up a step
    copy3(origin, oldorg.as_ptr()); // back to start pos

    let mut upmove = [0.0f32; 3];
    let mut downmove = [0.0f32; 3];
    upmove[2] = STEP_SIZE;
    // `-STEPSIZE + oldvel[2]*host_frametime', in double
    downmove[2] = (-STEP_SIZE as f64 + oldvel[2] as f64 * Phys_HostFrametime()) as f32;

    // move up
    push_entity(ent, upmove.as_ptr())?; // FIXME: don't link?

    // move forward
    *velocity.add(0) = oldvel[0];
    *velocity.add(1) = oldvel[1];
    *velocity.add(2) = 0.0;
    clip = fly_move(ent, Phys_HostFrametime() as f32, &mut steptrace)?;

    // check for stuckness, possibly due to the limited precision of floats
    // in the clipping hulls
    if clip != 0
        && fabs((oldorg[1] - *origin.add(1)) as f64) < 0.03125
        && fabs((oldorg[0] - *origin.add(0)) as f64) < 0.03125
    {
        // stepping up didn't make any progress
        clip = try_unstick(ent, oldvel.as_ptr())?;
    }

    // extra friction based on view angle
    if (clip & 2) != 0 {
        SV_WallFriction(ent, &steptrace);
    }

    // move down
    let downtrace = push_entity(ent, downmove.as_ptr())?; // FIXME: don't link?

    if downtrace.plane.normal[2] as f64 > GROUND_NORMAL_Z {
        if *v(ent, f.v_solid) == f.solid_bsp as f32 {
            *v(ent, f.v_flags) = (flags(ent) | f.fl_onground) as f32;
            *vi(ent, f.v_groundentity) = edict_to_prog(downtrace.ent.cast::<u8>());
        }
    } else {
        // if the push down didn't end up on good ground, use the move
        // without the step up.  This happens near wall / slope combinations,
        // and can cause the player to hop up higher on a slope too steep to
        // climb
        copy3(origin, nosteporg.as_ptr());
        copy3(velocity, nostepvel.as_ptr());
    }
    Ok(())
}

/// `static void SV_Physics_Client (edict_t *ent, int num)`, Hexen II's:
/// player character actions.
#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_Physics_Client, Phys_TryPhysics_Client, physics_client(ent: *mut u8, num: c_int));
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn physics_client(ent: *mut u8, num: c_int) -> VmResult<()> {
    let f = facts();
    let p = pf();

    if Phys_ClientActive(num) == 0 {
        return Ok(()); // unconnected slot
    }

    // call standard client pre-think
    *World_GlobalTime() = World_SvTime() as f32;
    *World_GlobalSelf() = edict_to_prog(ent);
    execute(Phys_PlayerPreThink(), c"PlayerPreThink".as_ptr())?;

    // do a move
    SV_CheckVelocity(ent);

    // decide which move function to call
    let movetype = cvt_c(*v(ent, f.v_movetype));
    if movetype == p.movetype_none {
        if run_think(ent)? == 0 {
            return Ok(());
        }
    } else if movetype == p.movetype_walk {
        if run_think(ent)? == 0 {
            return Ok(());
        }
        if SV_CheckWater(ent) == 0 && (flags(ent) & p.fl_waterjump) == 0 {
            SV_AddGravity(ent);
        }
        check_stuck(ent)?;
        walk_move(ent)?;
    } else if movetype == p.movetype_toss || movetype == p.movetype_bounce {
        #[cfg(feature = "sv_phys_move")]
        crate::sv_phys_move::physics_toss(ent)?;
        #[cfg(not(feature = "sv_phys_move"))]
        SV_Physics_Toss(ent);
    } else if movetype == p.movetype_fly || movetype == p.movetype_swim {
        if run_think(ent)? == 0 {
            return Ok(());
        }
        SV_CheckWater(ent);
        fly_move(ent, Phys_HostFrametime() as f32, core::ptr::null_mut())?;
        SV_FlyExtras(ent, Phys_HostFrametime() as f32, core::ptr::null_mut()); // Hover & friction
    } else if movetype == p.movetype_noclip {
        if run_think(ent)? == 0 {
            return Ok(());
        }
        ma_frametime(v(ent, f.v_origin), v(ent, p.v_velocity));
    } else {
        Sys_Error(c"%s: bad movetype %i".as_ptr(), c"SV_Physics_Client".as_ptr(), movetype);
    }

    // call standard player post-think
    link_edict(ent, 1)?;

    *World_GlobalTime() = World_SvTime() as f32;
    *World_GlobalSelf() = edict_to_prog(ent);
    execute(Phys_PlayerPostThink(), c"PlayerPostThink".as_ptr())?;
    Ok(())
}

/// `void SV_Physics_Client (edict_t *ent)`, HexenWorld's (the `#else' of
/// its `#if 0'): the server's sweep of a client-moved player.
#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_Physics_Client, Phys_TryPhysics_ClientHw, physics_client_hw(ent: *mut u8));
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn physics_client_hw(ent: *mut u8) -> VmResult<()> {
    let f = facts();
    let p = pf();
    let oldorigin = v(ent, p.v_oldorigin);
    let origin = v(ent, f.v_origin);
    let mins = v(ent, f.v_mins);
    let maxs = v(ent, f.v_maxs);

    let trace = SV_Move(oldorigin, mins, maxs, origin, f.move_nomonsters, ent);

    if trace.fraction < 1.0 {
        return Ok(());
    }

    let trace = SV_Move(oldorigin, mins, maxs, origin, 0, ent);

    if *v(ent, f.v_movetype) != p.movetype_bounce as f32 || (trace.allsolid == 0 && trace.startsolid == 0) {
        copy3(origin, trace.endpos.as_ptr());
    } else {
        // `trace.fraction = 0;' on a local the C then drops
        return Ok(());
    }

    if !trace.ent.is_null() {
        impact(ent, trace.ent.cast::<u8>())?;
    }
    Ok(())
}
