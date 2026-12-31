// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the movetype dispatch of engine/hexen2/sv_phys.c and
// engine/hexenworld/server/sv_phys.c: SV_Physics_None, SV_Physics_Noclip,
// SV_CheckWaterTransition, SV_Physics_Toss, SV_Physics_Step and SV_Physics,
// and HexenWorld's SV_ProgStartFrame, SV_RunEntity and SV_RunNewmis.  The
// fourth and last sv_phys.c slice of #455. Only the cvars remain there;
// pmove.rs snapshots their values for HexenWorld.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_Physics is the server frame's entity walk: StartFrame, then each live
// entity's movetype physics, then the movechain that drags attached
// entities along.  The C originals moved verbatim into
// engine/rust/sv_phys/tests/.
//
// THE TWO C ORIGINALS
//
// Selected by world_trace_hw as in the earlier slices:
//
//   * SV_Physics: Hexen II's runs the clients through SV_Physics_Client,
//     caps the walk at the clients under sv_freezenonclients, skips an edict
//     spawned during this walk (#138), and advances sv.time by
//     host_frametime.  HexenWorld's is gated by sv_mintic/sv_maxtic on
//     realtime, writes the frametime global, skips the clients (they move
//     from packets), and runs each entity through SV_RunEntity -- once per
//     realtime (lastruntime) -- and then newmis, at host_frametime 0.05.
//   * SV_Physics_None: Hexen II thinks only if it has a think (mod compat);
//     HexenWorld always runs SV_RunThink.
//   * SV_Physics_Toss: HexenWorld clears FL_ONGROUND for an entity moving up
//     before the onground test, and passes SV_AddGravity its 1.0 scale.
//   * SV_Physics_Step: the landing-sound threshold is sv_gravity's in Hexen
//     II, movevars.gravity's in HexenWorld.
//
// SV_CheckWaterTransition's leaving-the-water branch stores the contents in
// waterlevel (`ent->v.waterlevel = cont'), in both; the port keeps it.
//
// FLOAT ARITHMETIC
//
// As in sv_phys.rs: IEEE semantics of the C source, double where the C mixes
// in a double (host_frametime, sv.time, realtime, -0.1 and 0.7, VectorMA and
// VectorScale with host_frametime), rounded back where the C stores a float.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};
use crate::mathlib::Vec3;

use crate::sv_phys::{
    fly_move, free, ma_frametime, pf, push_entity, run_think, vi, ClipVelocity,
    Phys_HostFrametime, SV_AddGravity, SV_CheckVelocity,
};
use crate::sv_phys_push::{next_edict, physics_pusher};
use crate::c_cast::cvt_c;
use crate::sv_phys::PhysTargetFacts;
use crate::world_hull::{edict_to_prog, facts, flags, prog_to_edict, v, World_SvEdicts};
use crate::world_link::{execute, link_edict, VmResult};
use crate::world_move::SV_PointContents;

#[cfg(not(feature = "world_trace_hw"))]
use crate::sv_phys_walk::physics_client;

// Pure movetype decisions and bounded walks. The adapter supplies scalar
// snapshots or opaque slots, never borrows into the edict array or VM.
mod movement {
    #![forbid(unsafe_code)]

    use super::{c_int, cvt_c, PhysTargetFacts, Vec3, VmResult};
    use crate::movement::GROUND_NORMAL_Z;
    use crate::world_hull::WorldTargetFacts;
    use crate::world_trace::{CONTENTS_EMPTY, CONTENTS_WATER};

    pub(super) fn water(previous: f32, cont: c_int) -> (bool, f32, f32) {
        if previous == 0.0 {
            (false, cont as f32, 1.0) // just spawned
        } else if cont <= CONTENTS_WATER {
            (previous == CONTENTS_EMPTY as f32, cont as f32, 1.0)
        } else {
            (previous != CONTENTS_EMPTY as f32, CONTENTS_EMPTY as f32, cont as f32)
        }
    }

    pub(super) fn falls(p: &PhysTargetFacts, mt: f32) -> bool {
        mt != p.movetype_fly as f32 && mt != p.movetype_bouncemissile as f32
            && mt != p.movetype_flymissile as f32 && mt != p.movetype_swim as f32
    }

    pub(super) fn displacement(velocity: Vec3, dt: f64) -> Vec3 {
        velocity.map(|x| (x as f64 * dt) as f32)
    }

    pub(super) fn backoff(p: &PhysTargetFacts, mt: f32, phases: impl FnOnce() -> bool) -> Option<f32> {
        if mt == p.movetype_bounce as f32 {
            Some(1.5)
        } else if mt == p.movetype_bouncemissile as f32 {
            if phases() { None } else { Some(2.0) }
        } else {
            Some(1.0)
        }
    }

    pub(super) fn stops(p: &PhysTargetFacts, mt: f32, normal_z: f32, vz: f32) -> bool {
        normal_z as f64 > GROUND_NORMAL_Z && mt != p.movetype_bouncemissile as f32
            && (vz < 60.0 || mt != p.movetype_bounce as f32)
    }

    pub(super) fn freefall(f: &WorldTargetFacts, flags: c_int) -> bool {
        flags & (f.fl_onground | f.fl_fly | f.fl_swim) == 0
    }

    pub(super) fn hard_landing(vz: f32, gravity: f32) -> bool {
        (vz as f64) < gravity as f64 * -0.1
    }

    pub(super) fn landed(f: &WorldTargetFacts, flags: c_int) -> bool {
        flags & f.fl_onground != 0 && flags & f.fl_monster == 0
    }

    pub(super) enum Kind {
        Push, None, Noclip, Step, Toss,
        #[cfg(feature = "world_trace_hw")]
        Walk,
        #[cfg(feature = "world_trace_hw")]
        Follow,
        Invalid(c_int),
    }

    // 4.5 is invalid in H2 but a step in HW, which switches on a C int.
    pub(super) fn classify(p: &PhysTargetFacts, push: c_int, mt: f32) -> Kind {
        #[cfg(not(feature = "world_trace_hw"))]
        let is = |kind: c_int| mt == kind as f32;
        #[cfg(feature = "world_trace_hw")]
        let mt = cvt_c(mt);
        #[cfg(feature = "world_trace_hw")]
        let is = |kind: c_int| mt == kind;

        if is(push) {
            Kind::Push
        } else if is(p.movetype_none) {
            Kind::None
        } else if is(p.movetype_noclip) {
            Kind::Noclip
        } else if is(p.movetype_step) || is(p.movetype_pushpull) {
            Kind::Step
        } else if is(p.movetype_toss) || is(p.movetype_bounce) || is(p.movetype_bouncemissile)
            || is(p.movetype_fly) || is(p.movetype_flymissile) || is(p.movetype_swim)
        {
            Kind::Toss
        } else {
            #[cfg(not(feature = "world_trace_hw"))]
            { Kind::Invalid(cvt_c(mt)) }
            #[cfg(feature = "world_trace_hw")]
            if is(p.movetype_walk) {
                Kind::Walk
            } else if is(p.movetype_follow) {
                Kind::Follow
            } else {
                Kind::Invalid(mt)
            }
        }
    }

    pub(super) struct Pose {
        pub origin: Vec3,
        pub angles: Vec3,
    }

    pub(super) fn translate(delta: Vec3, value: Vec3) -> Vec3 {
        core::array::from_fn(|i| delta[i] + value[i])
    }

    // The leader's motion is fixed before the first callback. Only that
    // callback's updated link determines the next child.
    pub(super) fn chain<E>(
        mut child: E, old: Pose, new: Pose,
        mut move_child: impl FnMut(E, &Pose, bool) -> VmResult<Option<E>>,
    ) -> VmResult<()> {
        let moved = new.origin != old.origin;
        if !moved && new.angles == old.angles {
            return Ok(());
        }
        let delta = Pose {
            origin: core::array::from_fn(|i| new.origin[i] - old.origin[i]),
            angles: core::array::from_fn(|i| new.angles[i] - old.angles[i]),
        };
        for _ in 0..10 {
            let Some(next) = move_child(child, &delta, moved)? else { break };
            child = next;
        }
        Ok(())
    }

    // H2 fixes the cap at frame entry. HW observes spawns between visits.
    pub(super) fn walk<E>(
        mut ent: E, count: impl Fn() -> c_int, mut visit: impl FnMut(E, c_int) -> VmResult<E>,
    ) -> VmResult<()> {
        let mut i = 0;
        while i < count() {
            ent = visit(ent, i)?;
            i += 1;
        }
        Ok(())
    }

    #[cfg(not(feature = "world_trace_hw"))]
    pub(super) fn cap(frozen: bool, max_clients: c_int, allocated: c_int) -> c_int {
        // Slot 0 is the world; slots 1..=max_clients are players.
        if frozen { allocated.min(max_clients + 1) } else { allocated }
    }

    #[cfg(not(feature = "world_trace_hw"))]
    pub(super) fn next_walk(previous: u32) -> u32 {
        let next = previous.wrapping_add(1);
        if next > 0x7fff_ffff { 1 } else { next }
    }

    #[cfg(not(feature = "world_trace_hw"))]
    pub(super) fn spawned(i: c_int, stamp: c_int, walk: c_int, max_clients: c_int) -> bool {
        stamp == walk && i > max_clients
    }

    #[cfg(feature = "world_trace_hw")]
    pub(super) fn tick(elapsed: f64, min_tic: f32, max_tic: f32) -> Option<f64> {
        if elapsed < min_tic as f64 {
            None
        } else if elapsed > max_tic as f64 {
            Some(max_tic as f64)
        } else {
            Some(elapsed)
        }
    }
}

extern "C" {
    fn Phys_Gravity() -> f32;
    fn Phys_NumEdicts() -> c_int;
    fn Phys_ForceRetouch() -> *mut f32;
    fn Phys_StartFrame() -> c_int;
    fn Phys_WaterSound() -> *const c_char;

    fn World_SvTime() -> f64;
    fn World_GlobalSelf() -> *mut c_int;
    fn World_GlobalOther() -> *mut c_int;
    fn World_GlobalTime() -> *mut f32;

    fn SV_StartSound(entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32);
}

#[cfg(not(feature = "world_trace_hw"))]
extern "C" {
    fn Phys_MaxClients() -> c_int;
    fn Phys_FreezeNonClients() -> c_int;
    fn Phys_PhysicsWalk() -> *mut c_int;
    fn Phys_SvTimePtr() -> *mut f64;
}
use crate::libc_ffi::Sys_Error;

#[cfg(feature = "world_trace_hw")]
extern "C" {
    fn Phys_HostFrametimePtr() -> *mut f64;
    fn Phys_Realtime() -> f64;
    fn Phys_FrameTimeGlobal() -> *mut f32;
    fn Phys_Newmis() -> *mut c_int;
    fn Phys_MinTic() -> f32;
    fn Phys_MaxTic() -> f32;
}
#[cfg(feature = "world_trace_hw")]
use crate::libc_ffi::SV_Error;

// Non-moving objects can only think.
crate::vm_export!(SV_Physics_None, Phys_TryPhysics_None, physics_none(ent: *mut u8));
/// # Safety
/// `ent` must be a writable slot in the running VM, resident through think.
pub(crate) unsafe fn physics_none(ent: *mut u8) -> VmResult<()> {
    // Hexen II guards against a NULL think for mod compatibility.
    #[cfg(not(feature = "world_trace_hw"))]
    // SAFETY: the current target supplies this edict's think field.
    if unsafe { *vi(ent, pf().v_think) } == 0 {
        return Ok(());
    }
    // SAFETY: this slot belongs to the active VM and persists through think.
    unsafe { run_think(ent) }?;
    Ok(())
}

// A moving object that doesn't obey physics.
crate::vm_export!(SV_Physics_Noclip, Phys_TryPhysics_Noclip, physics_noclip(ent: *mut u8));
/// # Safety
/// The running server must own `ent` and keep the slot through callbacks.
pub(crate) unsafe fn physics_noclip(ent: *mut u8) -> VmResult<()> {
    // SAFETY: run think before reading motion; it can remove the mover.
    if unsafe { run_think(ent) }? == 0 {
        return Ok(());
    }
    // SAFETY: all four vectors belong to the surviving slot.
    unsafe {
        let (f, p) = (facts(), pf());
        ma_frametime(v(ent, f.v_angles), v(ent, p.v_avelocity));
        ma_frametime(v(ent, f.v_origin), v(ent, p.v_velocity));
    }
    // SAFETY: no references to the mover cross the link call.
    unsafe { link_edict(ent, 0) }
}

/// `static void SV_CheckWaterTransition (edict_t *ent)`.
///
/// # Safety
/// `ent` must be writable in the active collision world, with the server
/// sound system initialized and its slot resident through sound emission.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckWaterTransition(ent: *mut u8) {
    // SAFETY: origin is a vec3 in this slot; sample contents before reading
    // the current water type as in the server.
    let (p, cont, previous) = unsafe {
        let p = pf();
        let cont = SV_PointContents(v(ent, facts().v_origin));
        (p, cont, *v(ent, p.v_watertype))
    };
    let (sound, kind, level) = movement::water(previous, cont);
    if sound {
        // SAFETY: the target supplies a static sound name for this server.
        unsafe { SV_StartSound(ent, 0, Phys_WaterSound(), 255, 1.0) };
    }
    // SAFETY: both target fields remain writable after the sound.
    unsafe {
        *v(ent, p.v_watertype) = kind;
        *v(ent, p.v_waterlevel) = level;
    }
}

// Toss, bounce and fly movement.
crate::vm_export!(SV_Physics_Toss, Phys_TryPhysics_Toss, physics_toss(ent: *mut u8));
/// # Safety
/// The active server must own `ent` and keep all edict slots allocated
/// through think, link and impact. A phased missile collision must have
/// a hit edict, as required by the C physics code.
pub(crate) unsafe fn physics_toss(ent: *mut u8) -> VmResult<()> {
    // SAFETY: only a surviving slot proceeds to motion.
    if unsafe { run_think(ent) }? == 0 {
        return Ok(());
    }
    // SAFETY: these immutable tables match the live slot's layout.
    let (f, p, velocity) = unsafe {
        let p = pf();
        (facts(), p, v(ent, p.v_velocity))
    };
    #[cfg(feature = "world_trace_hw")]
    // SAFETY: velocity has three components in this slot.
    if unsafe { *velocity.add(2) } > 0.0 {
        // SAFETY: flags is this mover's writable float field.
        unsafe { *v(ent, f.v_flags) = (flags(ent) & !f.fl_onground) as f32 };
    }
    // SAFETY: read flags after HW's upward-motion adjustment.
    if unsafe { flags(ent) } & f.fl_onground != 0 {
        return Ok(());
    }
    // SAFETY: velocity checks may print, so sample movetype afterwards.
    let mt = unsafe {
        SV_CheckVelocity(ent);
        *v(ent, f.v_movetype)
    };
    if movement::falls(p, mt) {
        // SAFETY: gravity operates on the same live server slot.
        unsafe { gravity(ent) };
    }
    // SAFETY: the angles, angular velocity and velocity are complete vec3s.
    let delta = unsafe {
        ma_frametime(v(ent, f.v_angles), v(ent, p.v_avelocity));
        movement::displacement(*velocity.cast(), Phys_HostFrametime())
    };
    // SAFETY: delta lives through the push; callbacks may invalidate contents.
    let trace = unsafe { push_entity(ent, delta.as_ptr()) }?;
    // SAFETY: the slot header persists even after removal.
    if trace.fraction == 1.0 || unsafe { free(ent) } {
        return Ok(());
    }
    // SAFETY: re-read the surviving slot after any impacts.
    let mt = unsafe { *v(ent, f.v_movetype) };
    let tent = trace.ent.cast::<u8>();
    let Some(backoff) = movement::backoff(p, mt, || {
        // SAFETY: only phased bouncing missiles inspect the hit, for which
        // the collision contract supplies a resident edict.
        unsafe {
            *v(ent, f.v_solid) == p.solid_phase as f32
                && (flags(tent) & f.fl_monster != 0 || cvt_c(*v(tent, f.v_movetype)) == p.movetype_walk)
        }
    }) else { return Ok(()) };
    // SAFETY: ClipVelocity accepts in-place vec3 output and invokes no VM.
    let vz = unsafe {
        ClipVelocity(velocity, trace.plane.normal.as_ptr(), velocity, backoff);
        *velocity.add(2)
    };
    if movement::stops(p, mt, trace.plane.normal[2], vz) {
        // SAFETY: commit this slot's landing state and stop both vectors.
        unsafe {
            *v(ent, f.v_flags) = (flags(ent) | f.fl_onground) as f32;
            *vi(ent, f.v_groundentity) = edict_to_prog(tent);
            *velocity.cast::<Vec3>() = [0.0; 3];
            *v(ent, p.v_avelocity).cast::<Vec3>() = [0.0; 3];
        }
    }
    // SAFETY: still in the active world after clipping.
    unsafe { SV_CheckWaterTransition(ent) };
    Ok(())
}

/// # Safety
/// `ent` must be writable on the server thread with gravity initialized.
unsafe fn gravity(ent: *mut u8) {
    #[cfg(not(feature = "world_trace_hw"))]
    // SAFETY: H2 looks up gravity in this slot's progs fields.
    unsafe { SV_AddGravity(ent) };
    #[cfg(feature = "world_trace_hw")]
    // SAFETY: HW uses movevars and the default entity scale.
    unsafe { SV_AddGravity(ent, 1.0) };
}

// Monsters freefall without a ground entity; otherwise they move in steps.
crate::vm_export!(SV_Physics_Step, Phys_TryPhysics_Step, physics_step(ent: *mut u8));
/// # Safety
/// `ent` must be writable in the active server. Its storage must remain
/// initialized even if impact, a trigger, or think frees the slot.
pub(crate) unsafe fn physics_step(ent: *mut u8) -> VmResult<()> {
    // SAFETY: the table matches the current server's edict layout.
    let f = unsafe { facts() };
    // SAFETY: the current slot has readable flags on entry.
    if movement::freefall(f, unsafe { flags(ent) }) {
        // SAFETY: take the speed threshold before gravity and any callbacks.
        let hitsound = unsafe {
            movement::hard_landing(*v(ent, pf().v_velocity).add(2), Phys_Gravity())
        };
        // SAFETY: pass the mover and no steptrace output to the active world.
        unsafe {
            gravity(ent);
            SV_CheckVelocity(ent);
            fly_move(ent, Phys_HostFrametime() as f32, core::ptr::null_mut())?;
        }
        // SAFETY: only slot addresses persist through impacts and triggers.
        unsafe { link_edict(ent, 1) }?;
        // SAFETY: re-sample landing state after relinking.
        if hitsound && movement::landed(f, unsafe { flags(ent) }) {
            // SAFETY: the sound name is static and the entity slot persists.
            unsafe { SV_StartSound(ent, 0, c"fx/thngland.wav".as_ptr(), 255, 1.0) };
        }
    }
    // SAFETY: as in C, the water check uses the slot after think, even
    // when its occupant has been removed.
    unsafe { run_think(ent) }?;
    // SAFETY: the slot's origin and water fields remain initialized.
    unsafe { SV_CheckWaterTransition(ent) };
    Ok(())
}

/// # Safety
/// The slot must have initialized origin and angles in the target layout.
unsafe fn pose(ent: *mut u8) -> movement::Pose {
    // SAFETY: immutable target offsets identify two initialized vec3s.
    let f = unsafe { facts() };
    movement::Pose {
        // SAFETY: copy values without borrowing either field across a callback.
        origin: unsafe { *v(ent, f.v_origin).cast() },
        angles: unsafe { *v(ent, f.v_angles).cast() },
    }
}

/// # Safety
/// `ent` and every non-world movechain offset must identify persistent
/// slots of the current server, including links updated by callbacks.
unsafe fn run_movechain(ent: *mut u8, first: *mut u8, old: movement::Pose) -> VmResult<()> {
    // SAFETY: snapshot the leader only after its physics has completed.
    let (f, p, new) = unsafe { (facts(), pf(), pose(ent)) };
    movement::chain(first, old, new, |child, delta, moved| {
        // SAFETY: the first child and every later link are resident slots.
        if unsafe { free(child) } {
            return Ok(None);
        }
        // SAFETY: update only this child's vectors before calling the VM.
        let chainmoved = unsafe {
            let origin = v(child, f.v_origin).cast::<Vec3>();
            *origin = movement::translate(delta.origin, *origin);
            if flags(child) & p.fl_movechain_angle != 0 {
                let angles = v(child, f.v_angles).cast::<Vec3>();
                *angles = movement::translate(delta.angles, *angles);
            }
            *vi(child, p.v_chainmoved)
        };
        if moved && chainmoved != 0 {
            // SAFETY: the current VM owns these two slots and globals.
            unsafe {
                *World_GlobalSelf() = edict_to_prog(child);
                *World_GlobalOther() = edict_to_prog(ent);
                execute(chainmoved, c"chainmoved".as_ptr())?;
            }
        }
        // SAFETY: follow the post-callback offset; zero denotes the world.
        let offset = unsafe { *vi(child, p.v_movechain) };
        // SAFETY: a nonzero link is an offset into this same array.
        Ok((offset != 0).then(|| unsafe { prog_to_edict(offset) }))
    })
}

/// # Safety
/// The server thread must own the current world and initialized VM globals.
unsafe fn start_frame() -> VmResult<()> {
    // SAFETY: initialize VM globals with the running world's entity and time.
    let start = unsafe {
        let world = edict_to_prog(World_SvEdicts());
        *World_GlobalSelf() = world;
        *World_GlobalOther() = world;
        *World_GlobalTime() = World_SvTime() as f32;
        Phys_StartFrame()
    };
    // SAFETY: use this VM's StartFrame function and a static diagnostic.
    unsafe { execute(start, c"StartFrame".as_ptr()) }
}

/// # Safety
/// The active VM must provide writable force_retouch storage.
unsafe fn finish_retouch() {
    // SAFETY: reacquire the current global after all frame callbacks.
    let retouch = unsafe { Phys_ForceRetouch() };
    // SAFETY: no intervening callbacks can change the pointer.
    if unsafe { *retouch } != 0.0 {
        // SAFETY: the server thread owns this global.
        unsafe { *retouch -= 1.0 };
    }
}

/// # Safety
/// The active server owns `ent` and must keep edict slots and world data
/// resident through the selected physics and VM callbacks.
unsafe fn dispatch_movetype(ent: *mut u8) -> VmResult<()> {
    use movement::Kind;

    // SAFETY: classify the current slot only after any retouch callback.
    let kind = unsafe {
        let f = facts();
        movement::classify(pf(), f.movetype_push, *v(ent, f.v_movetype))
    };
    // SAFETY: each arm forwards the same persistent edict to its server
    // handler. Both fatal formats consume a static name and a C int.
    match kind {
        Kind::Push => unsafe { physics_pusher(ent) },
        Kind::None => unsafe { physics_none(ent) },
        Kind::Noclip => unsafe { physics_noclip(ent) },
        Kind::Step => unsafe { physics_step(ent) },
        Kind::Toss => unsafe { physics_toss(ent) },
        #[cfg(feature = "world_trace_hw")]
        Kind::Walk => unsafe { run_think(ent) }.map(|_| ()),
        #[cfg(feature = "world_trace_hw")]
        Kind::Follow => Ok(()),
        #[cfg(not(feature = "world_trace_hw"))]
        Kind::Invalid(mt) => unsafe {
            Sys_Error(c"%s: bad movetype %i".as_ptr(), c"SV_Physics".as_ptr(), mt)
        },
        #[cfg(feature = "world_trace_hw")]
        Kind::Invalid(mt) => unsafe {
            SV_Error(c"%s: bad movetype %i".as_ptr(), c"SV_RunEntity".as_ptr(), mt)
        },
    }
}

// Snapshot only attached entities. The order relative to trigger callbacks
// matters: H2 snapshots before retouch; HW retouches before SV_RunEntity.
/// # Safety
/// `ent` and its movechain links must remain valid server slots through
/// `run` and the resulting chain callbacks.
unsafe fn with_movechain(ent: *mut u8, run: impl FnOnce() -> VmResult<()>) -> VmResult<()> {
    // SAFETY: zero is the world sentinel; every other offset names a slot.
    let offset = unsafe { *vi(ent, pf().v_movechain) };
    if offset == 0 {
        return run();
    }
    // SAFETY: snapshot only values and the first slot address across `run`.
    let (first, old) = unsafe { (prog_to_edict(offset), pose(ent)) };
    run()?;
    // SAFETY: the slots persist; the chain walk checks each child's header.
    unsafe { run_movechain(ent, first, old) }
}

// `void SV_Physics (void)`, Hexen II's frame walk.
#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_Physics, Phys_TryPhysics, physics_frame());
/// # Safety
/// The server thread must own the frame clock, VM, world, and allocated
/// edict array with valid client bounds. Callbacks may change slot contents
/// but must preserve the array and valid movechain offsets.
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn physics_frame() -> VmResult<()> {
    static mut WALKS: u32 = 0;
    // SAFETY: the caller supplies the current world and initialized VM.
    unsafe { start_frame() }?;
    // SAFETY: snapshot the edict cap after StartFrame; the host reserves
    // the entire array through the walk, even as its occupants change.
    let (p, first, cap) = unsafe {
        (pf(), World_SvEdicts(),
         movement::cap(Phys_FreezeNonClients() != 0, Phys_MaxClients(), Phys_NumEdicts()))
    };
    // SAFETY: only the server thread advances this counter. Zero is reserved
    // for allocations outside a walk (#138).
    unsafe {
        WALKS = movement::next_walk(WALKS);
        *Phys_PhysicsWalk() = WALKS as c_int;
    }
    let result = movement::walk(first, || cap, |ent, i| {
        // SAFETY: the bounded walk reaches only allocated edict headers.
        let skip = unsafe {
            free(ent) || movement::spawned(i, *ent.add(p.edict_spawnwalk).cast::<c_int>(),
                                          *Phys_PhysicsWalk(), Phys_MaxClients())
        };
        if !skip {
            let run = || {
                // SAFETY: H2 retouches after the movechain snapshot. Do not
                // retain global or slot references during the link.
                if unsafe { *Phys_ForceRetouch() } != 0.0 {
                    // SAFETY: the current slot is in this server's array.
                    unsafe { link_edict(ent, 1) }?;
                }
                // SAFETY: re-read the client bound after trigger callbacks.
                if i > 0 && i <= unsafe { Phys_MaxClients() } {
                    // SAFETY: i is an allocated one-based client number.
                    unsafe { physics_client(ent, i) }
                } else {
                    // SAFETY: use the current contents of this non-client slot.
                    unsafe { dispatch_movetype(ent) }
                }
            };
            // SAFETY: attached edicts persist throughout the physics call.
            unsafe { with_movechain(ent, run) }?;
        }
        // SAFETY: the bounded walk advances at most one past the array.
        Ok(unsafe { next_edict(ent) })
    });
    // SAFETY: the frame owns the allocation stamp even on VM cancellation.
    // Leave the diagnostic globals and world changes alone on failure.
    unsafe { *Phys_PhysicsWalk() = 0 };
    result?;
    // SAFETY: still on the owning server thread, with globals live.
    unsafe { finish_retouch() };
    // SAFETY: recheck after callbacks; frozen entities must not age.
    if unsafe { Phys_FreezeNonClients() } == 0 {
        // SAFETY: the server owns both clocks.
        unsafe { *Phys_SvTimePtr() += Phys_HostFrametime() };
    }
    Ok(())
}

// `void SV_ProgStartFrame (void)`, HexenWorld.
#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_ProgStartFrame, Phys_TryProgStartFrame, prog_start_frame());
/// # Safety
/// The calling server thread must own the active VM, globals and world.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn prog_start_frame() -> VmResult<()> {
    // SAFETY: forward the active frame context unchanged.
    unsafe { start_frame() }
}

// `static void SV_RunEntity (edict_t *ent)`, HexenWorld.
#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_RunEntity, Phys_TryRunEntity, run_entity(ent: *mut u8));
/// # Safety
/// `ent` and its movechain must refer to persistent slots on the current
/// server, with the HW clock and VM initialized.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn run_entity(ent: *mut u8) -> VmResult<()> {
    // SAFETY: the HW target includes lastruntime in every initialized slot.
    let (last, now) = unsafe { (v(ent, pf().v_lastruntime), Phys_Realtime() as f32) };
    // SAFETY: compare and stamp before any callback on the server thread.
    if unsafe { *last } == now {
        return Ok(());
    }
    // SAFETY: this slot remains writable until dispatch.
    unsafe { *last = now };
    // SAFETY: dispatch receives the same slot, after the chain snapshot.
    let run = || unsafe { dispatch_movetype(ent) };
    // SAFETY: all linked slots are resident across the callback.
    unsafe { with_movechain(ent, run) }
}

// `void SV_RunNewmis (void)`, HexenWorld.
#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_RunNewmis, Phys_TryRunNewmis, run_newmis());
/// # Safety
/// The active HW VM must supply a writable newmis global containing zero
/// or a valid offset into its persistent edict array.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn run_newmis() -> VmResult<()> {
    // SAFETY: read the current global after the preceding entity's callbacks.
    let (newmis, offset) = unsafe {
        let newmis = Phys_Newmis();
        (newmis, *newmis)
    };
    if offset == 0 {
        return Ok(());
    }
    // SAFETY: the VM owns this missile slot. Consume newmis before dispatch
    // so an additional spawn during the callback is not lost.
    let ent = unsafe {
        let ent = prog_to_edict(offset);
        *Phys_HostFrametimePtr() = 0.05;
        *newmis = 0;
        ent
    };
    // SAFETY: the current missile is a resident entity of this server.
    unsafe { run_entity(ent) }
}

// `void SV_Physics (void)`, HexenWorld.
#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_Physics, Phys_TryPhysicsHw, physics_frame_hw());
/// # Safety
/// The HW server thread must own the frame clocks, world and VM. Edict
/// counts, newmis and chain links must identify allocated slots even when
/// updated by callbacks; the array itself must not relocate during the walk.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn physics_frame_hw() -> VmResult<()> {
    static mut OLD_TIME: f64 = 0.0;
    // SAFETY: OLD_TIME and the server clocks are serialized by the HW host.
    let (now, elapsed, min, max) = unsafe {
        let now = Phys_Realtime();
        (now, now - OLD_TIME, Phys_MinTic(), Phys_MaxTic())
    };
    let Some(dt) = movement::tick(elapsed, min, max) else {
        // SAFETY: even a skipped tick publishes the elapsed host time.
        unsafe { *Phys_HostFrametimePtr() = elapsed };
        return Ok(());
    };
    // SAFETY: commit both host and VM clocks before StartFrame.
    unsafe {
        *Phys_HostFrametimePtr() = dt;
        OLD_TIME = now;
        *Phys_FrameTimeGlobal() = dt as f32;
    }
    // SAFETY: the server owns the initialized frame context.
    unsafe { prog_start_frame() }?;
    // SAFETY: read the world base after StartFrame; HW client slots are fixed.
    let (first, max_clients) = unsafe { (World_SvEdicts(), pf().max_clients) };
    // SAFETY: unlike H2, this count must be re-read after every entity.
    let count = || unsafe { Phys_NumEdicts() };
    movement::walk(first, count, |ent, i| {
        // SAFETY: count includes only initialized slots of the running world.
        if !unsafe { free(ent) } {
            // SAFETY: read the current VM global before the retouch.
            if unsafe { *Phys_ForceRetouch() } != 0.0 {
                // SAFETY: HW retouches even stationary clients before dispatch.
                unsafe { link_edict(ent, 1) }?;
            }
            if i == 0 || i > max_clients {
                // SAFETY: the slot persists across triggers. Clients instead
                // move from packets. Consume the post-dispatch missile global.
                unsafe { run_entity(ent) }?;
                // SAFETY: the VM maintains valid missile offsets.
                unsafe { run_newmis() }?;
            }
        }
        // SAFETY: each visit advances at most one past the allocated array.
        Ok(unsafe { next_edict(ent) })
    })?;
    // SAFETY: the frame completed with this server's globals still live.
    unsafe { finish_retouch() };
    Ok(())
}
