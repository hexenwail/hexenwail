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

#![deny(unsafe_op_in_unsafe_fn)]

use crate::mathlib::Vec3;
use crate::sv_phys::pf;
use crate::world_hull::{facts, v};
#[cfg(feature = "world_trace_hw")]
use crate::sv_phys::impact;
#[cfg(feature = "world_trace_hw")]
use crate::world_move::SV_Move;
use crate::world_trace::Trace;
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
use crate::sv_phys::PhysTargetFacts;
#[cfg(not(feature = "world_trace_hw"))]
use core::ffi::{c_char, c_uint};

/// printsys.h's _PRINT_DEVEL: Con_DPrintf.
#[cfg(not(feature = "world_trace_hw"))]
use crate::print_flags::PRINT_DEVEL;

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

    #[cfg(not(feature = "sv_phys_move"))]
    fn SV_Physics_Toss(ent: *mut u8);
}

// Only the adapter can construct a player. It names a slot, not a borrow of
// its contents: a touch/think can change any field before the next access.
#[cfg(not(feature = "world_trace_hw"))]
mod engine {
    use super::*;

    #[derive(Clone, Copy)]
    pub(super) struct Player(*mut u8);

    // The hit pointer is only consumed by ground_on, never supplied by
    // the movement logic or exposed as a reference to a VM slot.
    pub(super) struct Contact {
        pub(super) normal_z: f32,
        ent: *mut u8,
    }

    impl Player {
        /// # Safety
        /// The server thread owns the initialized world, VM and player slot.
        /// Its storage and target layouts stay valid through nested callbacks.
        pub(super) unsafe fn new(ent: *mut u8) -> Self {
            Self(ent)
        }

        pub(super) fn layout(self) -> &'static PhysTargetFacts {
            // SAFETY: the target's immutable table is installed for the server.
            unsafe { pf() }
        }

        pub(super) fn origin(self) -> Vec3 {
            // SAFETY: the slot contains the target's aligned origin vector.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() }
        }

        pub(super) fn set_origin(self, origin: Vec3) {
            // SAFETY: only the server thread writes this slot.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() = origin }
        }

        pub(super) fn old_origin(self) -> Vec3 {
            // SAFETY: oldorigin is another initialized vector in the same slot.
            unsafe { *v(self.0, pf().v_oldorigin).cast::<Vec3>() }
        }

        pub(super) fn save_origin(self, origin: Vec3) {
            // SAFETY: oldorigin is writable for the server thread.
            unsafe { *v(self.0, pf().v_oldorigin).cast::<Vec3>() = origin }
        }

        pub(super) fn velocity(self) -> Vec3 {
            // SAFETY: velocity is an initialized player vector.
            unsafe { *v(self.0, pf().v_velocity).cast::<Vec3>() }
        }

        pub(super) fn set_velocity(self, velocity: Vec3) {
            // SAFETY: write just the player's three velocity components.
            unsafe { *v(self.0, pf().v_velocity).cast::<Vec3>() = velocity }
        }

        pub(super) fn view_angles(self) -> Vec3 {
            // SAFETY: v_angle is an initialized player vector.
            unsafe { *v(self.0, pf().v_v_angle).cast::<Vec3>() }
        }

        pub(super) fn movetype(self) -> f32 {
            // SAFETY: the slot's movetype is a target float.
            unsafe { *v(self.0, facts().v_movetype) }
        }

        pub(super) fn clear_ground(self) -> bool {
            // SAFETY: the flags field belongs to the player; no callback
            // intervenes between the load and store.
            let (bits, onground, field) = unsafe {
                (flags(self.0), facts().fl_onground, v(self.0, facts().v_flags))
            };
            // SAFETY: field still identifies the writable flags above.
            unsafe { *field = (bits & !onground) as f32 };
            bits & onground != 0
        }

        pub(super) fn waterlevel(self) -> f32 {
            // SAFETY: waterlevel is a float in the player's slot.
            unsafe { *v(self.0, pf().v_waterlevel) }
        }

        pub(super) fn waterjump(self) -> bool {
            // SAFETY: read the current flags, including changes by think.
            let bits = unsafe { flags(self.0) };
            bits & self.layout().fl_waterjump != 0
        }

        pub(super) fn no_step(self) -> bool {
            // SAFETY: the server exposes the current cvar and sv_player.
            // The latter is deliberately not necessarily this player.
            unsafe { Phys_NoStep() != 0 || flags(Phys_SvPlayer()) & pf().fl_waterjump != 0 }
        }

        pub(super) fn frame_time(self) -> f64 {
            // SAFETY: the server thread owns the current frame.
            unsafe { Phys_HostFrametime() }
        }

        pub(super) fn stuck(self) -> bool {
            // SAFETY: collision data and the player slot are live.
            let hit = unsafe { SV_TestEntityPosition(self.0) };
            !hit.is_null()
        }

        pub(super) fn report(self, message: &'static core::ffi::CStr) {
            // SAFETY: fixed format, one terminated string argument.
            unsafe { CON_Printf(PRINT_DEVEL, c"%s".as_ptr(), message.as_ptr()) }
        }

        pub(super) fn link(self) -> VmResult<()> {
            // SAFETY: the slot is linkable and no field is borrowed on touch.
            unsafe { link_edict(self.0, 1) }
        }

        pub(super) fn check_water(self) -> c_int {
            // SAFETY: only the vectors' Z components are needed; point
            // contents queries the world without running the VM.
            let (mins, maxs, eyes) = unsafe {
                let f = facts();
                (*v(self.0, f.v_mins).add(2), *v(self.0, f.v_maxs).add(2), *v(self.0, f.v_view_ofs).add(2))
            };
            let (level, kind) = super::walk::depth(self.origin(), mins, maxs, eyes, |mut point| {
                // SAFETY: point is a complete local vector for this query.
                unsafe { SV_PointContents(point.as_mut_ptr()) }
            });
            // SAFETY: both water fields are writable target floats.
            unsafe {
                *v(self.0, pf().v_waterlevel) = level as f32;
                *v(self.0, pf().v_watertype) = kind as f32;
            }
            (level > 1) as c_int
        }

        pub(super) fn push(self, delta: Vec3) -> VmResult<Contact> {
            // SAFETY: delta stays live through the call. No reference to the
            // player is held over the resulting touch or impact.
            let trace = unsafe { push_entity(self.0, delta.as_ptr())? };
            Ok(Contact { normal_z: trace.plane.normal[2], ent: trace.ent.cast() })
        }

        pub(super) fn slide(self, time: f32, wall: &mut Trace) -> VmResult<c_int> {
            // SAFETY: wall is caller-local output, distinct from the slot.
            unsafe { fly_move(self.0, time, wall) }
        }

        pub(super) fn ground_on(self, hit: Contact) {
            // SAFETY: query the live solid after push (including any touches).
            let (f, solid) = unsafe { (facts(), *v(self.0, facts().v_solid)) };
            if solid == f.solid_bsp as f32 {
                // SAFETY: the trace supplies the world hit slot; flags and
                // groundentity are separate writable fields in the player.
                unsafe {
                    *v(self.0, f.v_flags) = (flags(self.0) | f.fl_onground) as f32;
                    *vi(self.0, f.v_groundentity) = edict_to_prog(hit.ent);
                }
            }
        }

        pub(super) fn player_think(self, pre: bool) -> VmResult<()> {
            // SAFETY: the active VM owns these globals and supplies both
            // function numbers. Publish the current time and self each time.
            unsafe {
                *World_GlobalTime() = World_SvTime() as f32;
                *World_GlobalSelf() = edict_to_prog(self.0);
            }
            let (function, name) = if pre {
                // SAFETY: server's active pre-think function number.
                (unsafe { Phys_PlayerPreThink() }, c"PlayerPreThink")
            } else {
                // SAFETY: server's active post-think function number.
                (unsafe { Phys_PlayerPostThink() }, c"PlayerPostThink")
            };
            // SAFETY: name is terminated and no VM data is borrowed.
            unsafe { execute(function, name.as_ptr()) }
        }

        pub(super) fn check_velocity(self) {
            // SAFETY: player and server limits are initialized.
            unsafe { SV_CheckVelocity(self.0) }
        }

        pub(super) fn think(self) -> VmResult<c_int> {
            // SAFETY: the VM can update the slot without aliasing Rust data.
            unsafe { run_think(self.0) }
        }

        pub(super) fn gravity(self) {
            // SAFETY: player and gravity settings belong to this frame.
            unsafe { SV_AddGravity(self.0) }
        }

        pub(super) fn toss(self) -> VmResult<()> {
            #[cfg(feature = "sv_phys_move")]
            // SAFETY: the server owns the slot through any nested impact.
            unsafe { crate::sv_phys_move::physics_toss(self.0)? };
            #[cfg(not(feature = "sv_phys_move"))]
            // SAFETY: the standalone harness supplies the same slot ABI.
            unsafe { SV_Physics_Toss(self.0) };
            Ok(())
        }

        pub(super) fn fly(self) -> VmResult<()> {
            // SAFETY: null declines optional wall output; the slot survives
            // callbacks. Resample frame time for hover and friction.
            unsafe { fly_move(self.0, Phys_HostFrametime() as f32, core::ptr::null_mut())? };
            // SAFETY: same slot, no borrowed state from fly_move.
            unsafe { SV_FlyExtras(self.0, Phys_HostFrametime() as f32, core::ptr::null_mut()) };
            Ok(())
        }

        pub(super) fn noclip(self) {
            // SAFETY: distinct writable origin and readable velocity vectors.
            unsafe { ma_frametime(v(self.0, facts().v_origin), v(self.0, pf().v_velocity)) }
        }

        pub(super) fn bad_movetype(self, movetype: c_int) -> ! {
            // SAFETY: arguments match the terminated format's %s and %i.
            unsafe { Sys_Error(c"%s: bad movetype %i".as_ptr(), c"SV_Physics_Client".as_ptr(), movetype) }
        }
    }
}

#[cfg(not(feature = "world_trace_hw"))]
use engine::Player;

#[cfg(not(feature = "world_trace_hw"))]
mod walk {
    #![forbid(unsafe_code)]

    use super::*;

    pub(super) fn depth(
        origin: Vec3, mins: f32, maxs: f32, eyes: f32, mut contents: impl FnMut(Vec3) -> c_int,
    ) -> (c_int, c_int) {
        water::depth(|probe| {
            let z = match probe {
                Probe::Feet => origin[2] + mins + 1.0,
                // Sum in float before the double midpoint.
                Probe::Waist => (origin[2] as f64 + (mins + maxs) as f64 * 0.5) as f32,
                Probe::Eyes => origin[2] + eyes,
            };
            contents([origin[0], origin[1], z])
        })
    }

    // The C reuses one trace across both slides, only changing it on a
    // vertical wall. Start with a zero normal like the harness so an
    // allsolid/crease result with no wall cannot apply spurious friction.
    fn wall_trace() -> Trace {
        let mut trace = Trace::sweep([0.0; 3], core::ptr::null_mut());
        trace.allsolid = 0;
        trace.fraction = 0.0;
        trace
    }

    impl Player {
        pub(super) fn check_stuck(self) -> VmResult<()> {
            if !self.stuck() {
                self.save_origin(self.origin());
                return Ok(());
            }
            let org = self.origin();
            self.set_origin(self.old_origin());
            if !self.stuck() {
                self.report(c"moved back Unstuck.\n");
                return self.link();
            }
            for z in 0..18 {
                for i in -1..=1 {
                    for j in -1..=1 {
                        self.set_origin([org[0] + i as f32, org[1] + j as f32, org[2] + z as f32]);
                        if !self.stuck() {
                            self.report(c"scooted Unstuck.\n");
                            return self.link();
                        }
                    }
                }
            }
            self.set_origin(org);
            // C compares the addresses of two distinct arrays, so always prints.
            self.report(c"player is stuck.\n");
            Ok(())
        }

        pub(super) fn wall_friction(self, normal: Vec3) {
            let (forward, _, _) = basis(self.view_angles());
            let d = (dot(normal, forward) as f64 + 0.5) as f32;
            if d >= 0.0 {
                return;
            }
            let mut velocity = self.velocity();
            let into = dot(normal, velocity);
            for k in 0..2 {
                velocity[k] = (velocity[k] - normal[k] * into) * (1.0 + d);
            }
            self.set_velocity(velocity);
        }

        pub(super) fn try_unstick(self, old_velocity: impl Fn() -> [f32; 2]) -> VmResult<c_int> {
            let oldorg = self.origin();
            let mut steptrace = wall_trace();
            for [x, y] in [
                [2.0, 0.0], [0.0, 2.0], [-2.0, 0.0], [0.0, -2.0],
                [2.0, 2.0], [-2.0, 2.0], [2.0, -2.0], [-2.0, -2.0],
            ] {
                self.push([x, y, 0.0])?;
                let [vx, vy] = old_velocity();
                self.set_velocity([vx, vy, 0.0]);
                let clip = self.slide(0.1f64 as f32, &mut steptrace)?;
                let origin = self.origin();
                if ((oldorg[1] - origin[1]) as f64).abs() > 4.0
                    || ((oldorg[0] - origin[0]) as f64).abs() > 4.0
                {
                    return Ok(clip);
                }
                self.set_origin(oldorg);
            }
            self.set_velocity([0.0; 3]);
            Ok(7)
        }

        pub(super) fn walk(self) -> VmResult<()> {
            let mut steptrace = wall_trace();
            let grounded = self.clear_ground();
            let oldorg = self.origin();
            let oldvel = self.velocity();
            let mut clip = self.slide(self.frame_time() as f32, &mut steptrace)?;
            if clip & 2 == 0 || (!grounded && self.waterlevel() == 0.0)
                || self.movetype() != self.layout().movetype_walk as f32 || self.no_step()
            {
                return Ok(());
            }

            let nosteporg = self.origin();
            let nostepvel = self.velocity();
            self.set_origin(oldorg);
            let down = (-STEP_SIZE as f64 + oldvel[2] as f64 * self.frame_time()) as f32;
            self.push([0.0, 0.0, STEP_SIZE])?;
            self.set_velocity([oldvel[0], oldvel[1], 0.0]);
            clip = self.slide(self.frame_time() as f32, &mut steptrace)?;
            if clip != 0 {
                let origin = self.origin();
                if ((oldorg[1] - origin[1]) as f64).abs() < 0.03125
                    && ((oldorg[0] - origin[0]) as f64).abs() < 0.03125
                {
                    clip = self.try_unstick(|| [oldvel[0], oldvel[1]])?;
                }
            }
            if clip & 2 != 0 {
                self.wall_friction(steptrace.plane.normal);
            }
            let hit = self.push([0.0, 0.0, down])?;
            if hit.normal_z as f64 > GROUND_NORMAL_Z {
                self.ground_on(hit);
            } else {
                // A wall/slope combination can otherwise hop up a steep slope.
                self.set_origin(nosteporg);
                self.set_velocity(nostepvel);
            }
            Ok(())
        }

        pub(super) fn client(self) -> VmResult<()> {
            self.player_think(true)?;
            self.check_velocity();
            let p = self.layout();
            let mt = cvt_c(self.movetype());
            if mt == p.movetype_toss || mt == p.movetype_bounce {
                self.toss()?;
            } else {
                let fly = mt == p.movetype_fly || mt == p.movetype_swim;
                if mt != p.movetype_none && mt != p.movetype_walk && !fly && mt != p.movetype_noclip {
                    self.bad_movetype(mt);
                }
                if self.think()? == 0 {
                    return Ok(());
                }
                if mt == p.movetype_walk {
                    if self.check_water() == 0 && !self.waterjump() {
                        self.gravity();
                    }
                    self.check_stuck()?;
                    self.walk()?;
                } else if fly {
                    self.check_water();
                    self.fly()?;
                } else if mt == p.movetype_noclip {
                    self.noclip();
                }
            }
            self.link()?;
            self.player_think(false)
        }
    }
}

#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_CheckStuck, Phys_TryCheckStuck, check_stuck(ent: *mut u8));
/// # Safety
/// `ent` must be a writable player slot in the active server world and
/// remain allocated through the link's trigger callbacks.
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn check_stuck(ent: *mut u8) -> VmResult<()> {
    // SAFETY: caller supplies the server-owned player slot.
    let player = unsafe { Player::new(ent) };
    player.check_stuck()
}

/// # Safety
/// `ent` must be an initialized writable player in the active world on
/// the server thread.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn SV_CheckWater(ent: *mut u8) -> c_int {
    // SAFETY: caller supplies the server-owned player slot.
    let player = unsafe { Player::new(ent) };
    player.check_water()
}

/// # Safety
/// `ent` must be a writable server player; `trace` must point to a readable
/// aligned trace with an initialized plane normal.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn SV_WallFriction(ent: *mut u8, trace: *const Trace) {
    // SAFETY: snapshot the caller's normal before changing the player.
    let (player, normal) = unsafe { (Player::new(ent), (*trace).plane.normal) };
    player.wall_friction(normal);
}

#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_TryUnstick, Phys_TryUnstick, try_unstick(ent: *mut u8, oldvel: *const f32) -> c_int);
/// # Safety
/// The server owns `ent` and its world throughout all touches. `oldvel`
/// must retain two readable aligned floats through each attempt.
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn try_unstick(ent: *mut u8, oldvel: *const f32) -> VmResult<c_int> {
    // SAFETY: caller supplies the server-owned player slot.
    let player = unsafe { Player::new(ent) };
    player.try_unstick(|| {
        // SAFETY: read the two caller-provided components after each push.
        unsafe { *oldvel.cast::<[f32; 2]>() }
    })
}

#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_WalkMove, Phys_TryWalkMove, walk_move(ent: *mut u8));
/// # Safety
/// The server thread must own the initialized world, `ent` and sv_player;
/// their slots must remain allocated across touches and impacts.
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn walk_move(ent: *mut u8) -> VmResult<()> {
    // SAFETY: caller supplies the server-owned player slot.
    let player = unsafe { Player::new(ent) };
    player.walk()
}

#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_Physics_Client, Phys_TryPhysics_Client, physics_client(ent: *mut u8, num: c_int));
/// # Safety
/// `num` must index a server client. For an active client `ent` and
/// sv_player must be initialized and usable throughout VM callbacks, on
/// the server thread with live collision and VM storage.
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn physics_client(ent: *mut u8, num: c_int) -> VmResult<()> {
    // SAFETY: num is a valid client index.
    if unsafe { Phys_ClientActive(num) } == 0 {
        return Ok(());
    }
    // SAFETY: the active client has a live, writable slot.
    let player = unsafe { Player::new(ent) };
    player.client()
}

#[cfg(feature = "world_trace_hw")]
mod sweep {
    #![forbid(unsafe_code)]

    use super::Trace;

    pub(super) fn client(mut sweep: impl FnMut(bool) -> Trace, bouncing: impl FnOnce() -> bool) -> Option<Trace> {
        let trace = sweep(true);
        if trace.fraction < 1.0 {
            return None;
        }
        let trace = sweep(false);
        if bouncing() && (trace.allsolid != 0 || trace.startsolid != 0) {
            return None;
        }
        Some(trace)
    }
}

#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_Physics_Client, Phys_TryPhysics_ClientHw, physics_client_hw(ent: *mut u8));
/// # Safety
/// `ent` is a writable server player in the live world. The server thread
/// owns the edict arena and VM throughout the sweep and impact callbacks.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn physics_client_hw(ent: *mut u8) -> VmResult<()> {
    // SAFETY: immutable target offsets describe this server's player slot.
    let (f, p) = unsafe { (facts(), pf()) };
    let sweep = |ignore_monsters| {
        let mode = if ignore_monsters { f.move_nomonsters } else { 0 };
        // SAFETY: all four vectors belong to the live player. SV_Move
        // reads their addresses only for this call.
        unsafe {
            SV_Move(
                v(ent, p.v_oldorigin), v(ent, f.v_mins), v(ent, f.v_maxs),
                v(ent, f.v_origin), mode, ent,
            )
        }
    };
    let bouncing = || {
        // SAFETY: reload the player's float movetype after both sweeps.
        unsafe { *v(ent, f.v_movetype) == p.movetype_bounce as f32 }
    };
    if let Some(trace) = sweep::client(sweep, bouncing) {
        // SAFETY: the player's origin is writable and the result is local.
        unsafe { *v(ent, f.v_origin).cast::<Vec3>() = trace.endpos };
        if !trace.ent.is_null() {
            // SAFETY: non-null SV_Move hits identify live world slots.
            unsafe { impact(ent, trace.ent.cast::<u8>())? };
        }
    }
    Ok(())
}
