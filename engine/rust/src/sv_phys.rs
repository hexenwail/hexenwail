// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the base helpers of engine/hexen2/sv_phys.c and
// engine/hexenworld/server/sv_phys.c: SV_CheckVelocity, SV_RunThink,
// SV_Impact, ClipVelocity, SV_FlyMove, SV_FlyExtras, SV_AddGravity and
// SV_PushEntity.  The first sv_phys.c slice of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// These are what every movetype's physics is built from: bound a velocity,
// run a think, run two entities' touch functions, slide a velocity off a
// plane, slide a box along up to four planes (SV_FlyMove), hover, fall, and
// push an entity through the world (SV_PushEntity). The C references in
// engine/rust/sv_phys/tests/ include the allsolid flight fix (#1323).
//
// THE TWO C ORIGINALS
//
// In Hexen II these were static; HexenWorld already exported five of them
// (sv_user.c runs SV_RunThink for clients).  They differ three ways, each
// selected by world_trace_hw as for the world.c ports:
//
//   * SV_CheckVelocity's NaN reports: Con_DPrintf in Hexen II, Con_Printf in
//     HexenWorld;
//   * SV_FlyMove's fatal `!trace.ent': Sys_Error, HexenWorld's SV_Error;
//   * SV_AddGravity: Hexen II takes the entity's own `gravity' field (1 when
//     absent or 0) times sv_gravity; HexenWorld takes a scale argument times
//     movevars.gravity.
//
// SV_RunThink is written differently in the two but decides the same way.
// HexenWorld's SV_FlyExtras is under `#if 0` with its one caller, so only
// Hexen II's is ported.
//
// LAYOUTS AND C STATE
//
// The entity layout comes through world_target.c, as for the world.c ports,
// plus engine/rust/phys_target.c for physics fields such as velocity,
// nextthink, think and hoverz. Read the movement settings by value.
//
// FLOAT ARITHMETIC
//
// The contract is the C source's IEEE semantics (world_trace.rs).  Where the
// C mixes a float with a double -- sv.time and host_frametime are double,
// and the literals `.1', `0.7' and STOP_EPSILON are double -- the
// arithmetic here is done in f64 at the same points and rounded back where
// the C stores to a float.  IS_NAN is mathlib.h's bit test, which is true
// for infinities too.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_int, c_uint};

use crate::cvar::movement::sv_maxvelocity;
#[cfg(not(feature = "world_trace_hw"))]
use crate::cvar::movement::sv_gravity;
#[cfg(feature = "world_trace_hw")]
use crate::movement::hw::movevars;

use crate::mathlib::Vec3;
use crate::movement::clip_component;
use crate::world_hull::{edict_to_prog, facts, flags, v, PROG_WORLD};
use crate::world_link::{execute, link_edict, VmResult};
use crate::world_move::SV_Move;
use crate::world_trace::Trace;

// The engine and registered cvar list share these objects for the process
// lifetime. Isolated physics hosts provide independent, per-case storage.
#[cfg(feature = "engine_storage")]
pub(crate) mod settings {
    use crate::cvar::CvarC;

    use crate::shared_consts::CVAR_ADVERTISED as ADVERTISED;
    const H2_FLAGS: u32 = if cfg!(feature = "world_trace_hw") { 0 } else { ADVERTISED };

    macro_rules! setting {
        ($name:ident, $value:literal, $flags:expr) => {
            #[no_mangle]
            pub(crate) static mut $name: CvarC = CvarC::new(
                // Both pieces are literals, with exactly one trailing NUL.
                match core::ffi::CStr::from_bytes_with_nul(concat!(stringify!($name), "\0").as_bytes()) {
                    Ok(name) => name,
                    Err(_) => panic!("invalid cvar name"),
                },
                $value,
                $flags,
            );
        };
    }

    setting!(sv_maxvelocity, c"2000", 0);
    setting!(sv_stopspeed, c"100", 0);
    setting!(sv_flypitch, c"20", 0);
    setting!(sv_walkpitch, c"0", 0);
    setting!(sv_gravity, c"800", H2_FLAGS);
    setting!(sv_friction, c"4", H2_FLAGS);

    #[cfg(feature = "world_trace_hw")]
    pub(crate) mod hw {
        use super::*;
        setting!(sv_maxspeed, c"360", ADVERTISED);
        setting!(sv_spectatormaxspeed, c"500", 0);
        setting!(sv_accelerate, c"10", 0);
        setting!(sv_airaccelerate, c"0.7", 0);
        setting!(sv_wateraccelerate, c"10", 0);
        setting!(sv_waterfriction, c"1", 0);
    }

    #[cfg(not(feature = "world_trace_hw"))]
    pub(crate) mod h2 {
        use super::*;
        setting!(sv_nostep, c"0", 0);
        setting!(sv_gameplayfix_elevators, c"1", 1); // CVAR_ARCHIVE
        setting!(sv_freezenonclients, c"0", 0);
    }
}

/// engine/rust/phys_target.h's `phys_target_facts_t`.
#[repr(C)]
pub struct PhysTargetFacts {
    pub v_velocity: usize,
    pub v_nextthink: usize,
    pub v_think: usize,
    pub v_hoverz: usize,
    pub solid_phase: c_int,
    pub movetype_walk: c_int,
    pub movetype_flymissile: c_int,
    pub movetype_bounce: c_int,
    pub movetype_bouncemissile: c_int,
    pub movetype_swim: c_int,
    pub v_ltime: usize,
    pub v_avelocity: usize,
    pub v_watertype: usize,
    pub v_blocked: usize,
    pub movetype_none: c_int,
    pub movetype_noclip: c_int,
    pub movetype_follow: c_int,
    pub max_edicts: c_int,
    pub v_oldorigin: usize,
    pub v_waterlevel: usize,
    pub v_v_angle: usize,
    pub fl_waterjump: c_int,
    pub movetype_step: c_int,
    pub movetype_toss: c_int,
    pub movetype_fly: c_int,
    pub v_movechain: usize,
    pub v_chainmoved: usize,
    pub v_lastruntime: usize,
    pub edict_spawnwalk: usize,
    pub fl_movechain_angle: c_int,
    pub movetype_pushpull: c_int,
    pub max_clients: c_int,
    pub v_frame: usize,
    pub edict_sendinterval: usize,
}

#[no_mangle]
pub extern "C" fn PhysTargetFacts_sizeof() -> usize {
    core::mem::size_of::<PhysTargetFacts>()
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_v_hoverz() -> usize {
    core::mem::offset_of!(PhysTargetFacts, v_hoverz)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_movetype_swim() -> usize {
    core::mem::offset_of!(PhysTargetFacts, movetype_swim)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_v_blocked() -> usize {
    core::mem::offset_of!(PhysTargetFacts, v_blocked)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_max_edicts() -> usize {
    core::mem::offset_of!(PhysTargetFacts, max_edicts)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_v_v_angle() -> usize {
    core::mem::offset_of!(PhysTargetFacts, v_v_angle)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_movetype_fly() -> usize {
    core::mem::offset_of!(PhysTargetFacts, movetype_fly)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_edict_spawnwalk() -> usize {
    core::mem::offset_of!(PhysTargetFacts, edict_spawnwalk)
}
#[no_mangle]
pub extern "C" fn PhysTargetFacts_offsetof_max_clients() -> usize {
    core::mem::offset_of!(PhysTargetFacts, max_clients)
}

/// printsys.h: Hexen II's NaN reports are Con_DPrintf (_PRINT_DEVEL),
/// HexenWorld's Con_Printf (_PRINT_NORMAL).
#[cfg(not(feature = "world_trace_hw"))]
const NAN_PRINT: c_uint = 2;
#[cfg(feature = "world_trace_hw")]
const NAN_PRINT: c_uint = 0;

// Physics runs on the server thread with the matching target tables and
// initialized world, progs and cvars. Edict *slots* persist across callbacks;
// their contents (including free, touch and velocity) need not.
mod motion {
    #![forbid(unsafe_code)]

    use super::{c_int, PhysTargetFacts, Trace, Vec3, VmResult};
    use crate::movement::{dot, length_f32, Slide, GROUND_NORMAL_Z};
    use crate::world_hull::WorldTargetFacts;

    // mathlib.h's IS_NAN includes infinities.
    pub(super) fn is_nan(x: f32) -> bool {
        const NANMASK: u32 = 255 << 23;
        (x.to_bits() & NANMASK) == NANMASK
    }

    pub(super) fn limit(velocity: Vec3, maximum: f32) -> Option<Vec3> {
        let w = length_f32(velocity);
        if w > maximum {
            let scale = maximum / w;
            Some(velocity.map(|x| x * scale))
        } else {
            None
        }
    }

    #[cfg(any(feature = "sv_phys_move", all(feature = "sv_phys_walk", not(feature = "world_trace_hw"))))]
    pub(super) fn advance(a: f32, b: f32, dt: f64) -> f32 {
        (a as f64 + dt * b as f64) as f32
    }

    pub(super) fn due(thinktime: f32, now: f64, dt: f64) -> Option<f32> {
        if thinktime <= 0.0 || thinktime as f64 > now + dt {
            None
        } else if (thinktime as f64) < now {
            // A trigger with a local time can start in the past.
            Some(now as f32)
        } else {
            Some(thinktime)
        }
    }

    #[cfg(feature = "sv_main_ents")]
    pub(super) fn send_interval(thinktime: f32, next: f32, changed: bool) -> bool {
        let interval = (next - thinktime) * 255.0;
        changed && next > 0.0 && (0.0..255.5).contains(&interval)
            && !(24.5..26.5).contains(&interval)
    }

    pub(super) fn clip(input: Vec3, normal: Vec3, overbounce: f32) -> (c_int, f32) {
        let mut blocked = 0;
        if normal[2] > 0.0 {
            blocked |= 1;
        }
        if normal[2] == 0.0 {
            blocked |= 2;
        }
        (blocked, dot(input, normal) * overbounce)
    }

    // The adapter applies each trace to the world. Only values from before
    // and after impact enter the multi-plane slide; no edict borrows survive.
    pub(super) enum Bump {
        Trapped,
        Complete,
        Hit {
            fraction: f32,
            normal: Vec3,
            original: Option<Vec3>,
            live: Option<Vec3>,
        },
    }

    pub(super) fn floor(z: f32) -> bool {
        z as f64 > GROUND_NORMAL_Z
    }

    pub(super) fn fly(
        time: f32,
        primal: Vec3,
        mut bump: impl FnMut(&Slide, Vec3) -> VmResult<Bump>,
        mut set_velocity: impl FnMut(Vec3),
    ) -> VmResult<c_int> {
        let mut slide = Slide::new(time);
        let mut blocked = 0;
        let mut original_velocity = primal;
        let mut velocity = primal;
        for _ in 0..Slide::BUMPS {
            if velocity == [0.0; 3] {
                break;
            }
            match bump(&slide, velocity)? {
                Bump::Trapped => {
                    set_velocity([0.0; 3]);
                    return Ok(3);
                }
                Bump::Complete => break,
                Bump::Hit { fraction, normal, original, live } => {
                    if let Some(v) = original {
                        original_velocity = v;
                    }
                    if floor(normal[2]) {
                        blocked |= 1;
                    }
                    if normal[2] == 0.0 {
                        blocked |= 2;
                    }
                    let Some(live) = live else { break }; // removed by impact
                    let Some(next) = slide.clip(fraction, normal, original_velocity, Some(&live)) else {
                        set_velocity([0.0; 3]);
                        return Ok(7);
                    };
                    // Stop dead rather than oscillate in sloping corners.
                    if dot(next, primal) <= 0.0 {
                        set_velocity([0.0; 3]);
                        break;
                    }
                    velocity = next;
                    set_velocity(next);
                }
            }
        }
        Ok(blocked)
    }

    #[cfg(not(feature = "world_trace_hw"))]
    pub(super) fn hover(mut vz: f32, mut hoverz: f32, player_z: impl FnOnce() -> f32) -> (f32, f32) {
        const HOVERINC: f32 = 0.4;
        if vz <= 6.0 && vz >= -6.0 {
            vz += hoverz;
            if vz >= 6.0 {
                hoverz = -HOVERINC;
                vz += hoverz;
            } else if vz <= -6.0 {
                hoverz = HOVERINC;
                vz += hoverz;
            }
        } else {
            vz = (vz as f64 - player_z() as f64 * 0.1) as f32;
        }
        (vz, hoverz)
    }

    pub(super) fn gravity(vz: f32, scale: f32, gravity: f32, dt: f64) -> f32 {
        // A float product, then double.
        (vz as f64 - (scale * gravity) as f64 * dt) as f32
    }

    pub(super) fn push(
        f: &WorldTargetFacts, p: &PhysTargetFacts, origin: Vec3, push: Vec3, mt: f32, solid: f32,
    ) -> (Vec3, c_int) {
        let mode = if mt == p.movetype_flymissile as f32 || mt == p.movetype_bouncemissile as f32 {
            f.move_missile
        } else if solid == f.solid_trigger as f32 || solid == f.solid_not as f32 {
            f.move_nomonsters // only clip against bmodels
        } else if mt == p.movetype_swim as f32 {
            f.move_water
        } else {
            0
        };
        (core::array::from_fn(|i| origin[i] + push[i]), mode)
    }

    pub(super) enum Push { Stay, Stop, Phase, Move }

    pub(super) fn resolve(
        p: &PhysTargetFacts, trace: &Trace, mt: f32, solid: f32,
        monster: impl FnOnce() -> bool, can_phase: impl FnOnce() -> bool,
    ) -> Push {
        if solid == p.solid_phase as f32 {
            if can_phase() { Push::Phase } else { Push::Move }
        } else if trace.allsolid != 0 && (mt == p.movetype_fly as f32 || mt == p.movetype_swim as f32)
            && monster()
        {
            Push::Stay
        } else if mt == p.movetype_bounce as f32 && (trace.allsolid != 0 || trace.startsolid != 0) {
            Push::Stop
        } else {
            Push::Move
        }
    }
}

extern "C" {
    static Phys_TargetFacts: PhysTargetFacts;
    #[cfg(all(feature = "sv_phys_push", not(feature = "world_trace_hw")))]
    pub(crate) fn Phys_MaxClients() -> c_int;
}

use crate::libc_ffi::{host_frametime, CON_Printf, PR_GetString};
#[cfg(not(feature = "world_trace_hw"))]
use crate::libc_ffi::{sv_player, GetEdictFieldValue, Sys_Error};
use crate::libc_ffi::{World_GlobalOther, World_GlobalSelf, World_GlobalTime, World_SvTime};

#[cfg(feature = "world_trace_hw")]
use crate::libc_ffi::SV_Error;

/// # Safety
/// The host must supply the immutable table for this target's ABI.
#[inline(always)]
pub(crate) unsafe fn pf() -> &'static PhysTargetFacts {
    // SAFETY: phys_target.c defines a process-lifetime const table.
    unsafe { &Phys_TargetFacts }
}

/// # Safety
/// `ent` must be an allocated edict and `member` an in-bounds int field offset.
#[inline(always)]
pub(crate) unsafe fn vi(ent: *mut u8, member: usize) -> *mut c_int {
    // SAFETY: the caller supplies a target entvars offset in this slot.
    unsafe { v(ent, member) }.cast::<c_int>()
}

/// # Safety
/// `ent` must point at an initialized slot in the target edict array.
#[inline(always)]
pub(crate) unsafe fn free(ent: *mut u8) -> bool {
    // SAFETY: edict_free locates the slot's aligned qboolean.
    unsafe { *ent.add(facts().edict_free).cast::<c_int>() != 0 }
}

// The pusher and client adapters keep their own handles and callback
// contracts. Share only live, by-value accesses, never a borrow of entvars.
#[cfg(any(feature = "sv_phys_push", feature = "sv_phys_walk"))]
pub(crate) mod slot {
    use super::*;

    #[derive(Clone, Copy)]
    pub(crate) struct Slot(*mut u8);

    impl Slot {
        /// # Safety
        /// The server thread must own this initialized, writable edict and
        /// keep its slot and target layout valid for every use, including
        /// after callbacks that can replace the contents.
        pub(crate) unsafe fn new(ent: *mut u8) -> Self {
            Self(ent)
        }

        pub(crate) fn movetype(self) -> f32 {
            // SAFETY: movetype is an initialized target float in this slot.
            unsafe { *v(self.0, facts().v_movetype) }
        }

        pub(crate) fn set_origin(self, origin: Vec3) {
            // SAFETY: origin is an aligned, writable three-float vector.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() = origin }
        }
    }

    // The standalone HW client sweep only needs movetype and set_origin.
    #[cfg(any(feature = "sv_phys_push", not(feature = "world_trace_hw")))]
    impl Slot {
        pub(crate) fn origin(self) -> Vec3 {
            // SAFETY: the target supplies an aligned origin vector.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() }
        }

        pub(crate) fn velocity(self) -> Vec3 {
            // SAFETY: velocity is an initialized vector in the same slot.
            unsafe { *v(self.0, pf().v_velocity).cast::<Vec3>() }
        }

        pub(crate) fn solid(self) -> f32 {
            // SAFETY: solid is a target float, reloaded after any touches.
            unsafe { *v(self.0, facts().v_solid) }
        }

        pub(crate) fn flags(self) -> c_int {
            // SAFETY: read through the target's float-to-int conversion.
            unsafe { flags(self.0) }
        }

        pub(crate) fn set_flags(self, bits: c_int) {
            // SAFETY: the server stores the flags in a writable float.
            unsafe { *v(self.0, facts().v_flags) = bits as f32 }
        }

        pub(crate) fn clear_ground(self) -> bool {
            // SAFETY: the target supplies the server's immutable flag mask.
            let onground = unsafe { facts().fl_onground };
            let bits = self.flags();
            self.set_flags(bits & !onground);
            bits & onground != 0
        }

        pub(crate) fn frame_time(self) -> f64 {
            // SAFETY: the server thread owns the current frame clock.
            unsafe { host_frametime }
        }
    }
}

/// VectorCopy writes each component before reading the next, even for overlap.
///
/// # Safety
/// `src` and `dst` must respectively allow three aligned float reads and writes.
#[inline(always)]
pub(crate) unsafe fn copy3(dst: *mut f32, src: *const f32) {
    for i in 0..3 {
        // SAFETY: both spans cover i; no references even for partial overlap.
        unsafe { *dst.add(i) = *src.add(i) };
    }
}

/// VectorMA with host_frametime promotes the arithmetic to double.
///
/// # Safety
/// `a` must be a writable initialized vec3, `b` a readable vec3, and the
/// host frame clock must be initialized on the calling server thread.
#[cfg(any(feature = "sv_phys_move", all(feature = "sv_phys_walk", not(feature = "world_trace_hw"))))]
#[inline(always)]
pub(crate) unsafe fn ma_frametime(a: *mut f32, b: *const f32) {
    // SAFETY: the host clock is stable for this vector operation.
    let dt = unsafe { host_frametime };
    for i in 0..3 {
        // SAFETY: component-wise accesses retain VectorMA's overlap order.
        unsafe { *a.add(i) = motion::advance(*a.add(i), *b.add(i), dt) };
    }
}

/// `void SV_CheckVelocity (edict_t *ent)`.
///
/// # Safety
/// On the server thread, `ent` must be a writable edict with a valid
/// classname in the current progs string table.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckVelocity(ent: *mut u8) {
    // SAFETY: both fields are complete target vec3s in this slot.
    let (f, velocity, origin) = unsafe {
        let f = facts();
        (f, v(ent, pf().v_velocity), v(ent, f.v_origin))
    };
    for i in 0..3 {
        for (field, message) in [
            (velocity, c"Got a NaN velocity on %s\n"),
            (origin, c"Got a NaN origin on %s\n"),
        ] {
            // SAFETY: i is in the vec3 and the slot stays allocated through printing.
            if motion::is_nan(unsafe { *field.add(i) }) {
                // SAFETY: both formats require exactly one progs string.
                unsafe {
                    CON_Printf(NAN_PRINT, message.as_ptr(), PR_GetString(*vi(ent, f.v_classname)));
                    *field.add(i) = 0.0;
                }
            }
        }
    }
    let velocity = velocity.cast::<Vec3>();
    // SAFETY: read the slot afresh after diagnostics, with the host cvar live.
    let limited = unsafe { motion::limit(*velocity, sv_maxvelocity.value) };
    if let Some(value) = limited {
        // SAFETY: this vec3 is writable by the server thread.
        unsafe { *velocity = value };
    }
}

crate::vm_export!(SV_RunThink, Phys_TryRunThink, run_think(ent: *mut u8) -> c_int);

/// `qboolean SV_RunThink (edict_t *ent)`.  Returns false if the entity
/// removed itself.
///
/// # Safety
/// The current server must own `ent` and the VM globals. The slot must
/// remain allocated even if think frees or reuses it.
pub(crate) unsafe fn run_think(ent: *mut u8) -> VmResult<c_int> {
    // SAFETY: read the scheduled time and server clocks before invoking the VM.
    let (p, nextthink, due) = unsafe {
        let p = pf();
        let next = v(ent, p.v_nextthink);
        (p, next, motion::due(*next, World_SvTime(), host_frametime))
    };
    let Some(thinktime) = due else { return Ok(1) };
    #[cfg(feature = "sv_main_ents")]
    // SAFETY: only a target with the sendinterval field uses this protocol.
    let old_frame = if p.edict_sendinterval != 0 && unsafe { crate::sv_main_sound::js_protocol19() } {
        // SAFETY: this target also provides the frame field.
        Some(unsafe { *v(ent, p.v_frame) })
    } else {
        None
    };
    // SAFETY: globals and edict belong to the current VM. Publish before
    // executing, retaining no references to them through the callback.
    let think = unsafe {
        *nextthink = 0.0;
        *World_GlobalTime() = thinktime;
        *World_GlobalSelf() = edict_to_prog(ent);
        *World_GlobalOther() = PROG_WORLD;
        *vi(ent, p.v_think)
    };
    // SAFETY: the function number and diagnostic name are for this VM.
    unsafe { execute(think, c"think in SV_RunThink".as_ptr()) }?;
    // SAFETY: even a removed slot retains its edict header.
    let live = unsafe { !free(ent) };

    // Decide eligibility at think time, not packet time: a conventional
    // 100 ms think may have only a few milliseconds left by then.
    #[cfg(feature = "sv_main_ents")]
    if let Some(frame) = old_frame {
        // SAFETY: the guarded target offset is present; inspect current fields
        // only when the callback left the slot occupied.
        let send = live && unsafe {
            let changed = *v(ent, facts().v_movetype) == p.movetype_step as f32
                || *v(ent, p.v_frame) != frame;
            motion::send_interval(thinktime, *nextthink, changed)
        };
        // SAFETY: sendinterval is part of the persistent slot header.
        unsafe { *ent.add(p.edict_sendinterval).cast::<c_int>() = send as c_int };
    }

    Ok(live as c_int)
}

crate::vm_export!(SV_Impact, Phys_TryImpact, impact(e1: *mut u8, e2: *mut u8));

/// `void SV_Impact (edict_t *e1, edict_t *e2)`: two entities have touched,
/// so run their touch functions.
///
/// # Safety
/// Both slots must belong to the running server and persist through touch
/// callbacks; the VM may mutate either slot and its own globals.
pub(crate) unsafe fn impact(e1: *mut u8, e2: *mut u8) -> VmResult<()> {
    // SAFETY: save values, not references into the running VM.
    let (f, old_self, old_other) = unsafe {
        let saved = (facts(), *World_GlobalSelf(), *World_GlobalOther());
        *World_GlobalTime() = World_SvTime() as f32;
        saved
    };
    for (ent, other) in [(e1, e2), (e2, e1)] {
        // SAFETY: re-read the slot after any preceding callback, which can
        // remove either entity or replace its touch function.
        let touch = unsafe { *vi(ent, f.v_touch) };
        // SAFETY: solid is a float field in the same persistent slot.
        if touch != 0 && unsafe { *v(ent, f.v_solid) } != f.solid_not as f32 {
            // SAFETY: publish this pair's VM offsets without borrowing globals
            // through execution. Cancellation keeps the diagnostic context.
            unsafe {
                *World_GlobalSelf() = edict_to_prog(ent);
                *World_GlobalOther() = edict_to_prog(other);
                execute(touch, c"touch".as_ptr())?;
            }
        }
    }
    // SAFETY: restore through the current VM global pointers.
    unsafe {
        *World_GlobalSelf() = old_self;
        *World_GlobalOther() = old_other;
    }
    Ok(())
}

/// `int ClipVelocity (vec3_t in, vec3_t normal, vec3_t out, float
/// overbounce)`: slide off of the impacting object; returns the blocked
/// flags (1 = floor, 2 = step / wall).
///
/// # Safety
/// `in_` and `normal` must be readable vec3s and `out` a writable vec3.
/// Overlap is allowed, including in-place clipping.
#[no_mangle]
pub unsafe extern "C" fn ClipVelocity(in_: *const f32, normal: *const f32, out: *mut f32, overbounce: f32) -> c_int {
    // SAFETY: both complete vectors are readable before any output.
    let (blocked, backoff) = unsafe { motion::clip(*in_.cast(), *normal.cast(), overbounce) };
    for i in 0..3 {
        // SAFETY: re-read each input at i before the store for partial overlap.
        unsafe { *out.add(i) = clip_component(*in_.add(i), *normal.add(i), backoff) };
    }

    blocked
}

/// `SV_FlyMove`'s fatal, by the target's error function.
///
/// # Safety
/// The current host's fatal error handler must be installed.
#[cold]
unsafe fn no_trace_ent() -> ! {
    #[cfg(not(feature = "world_trace_hw"))]
    // SAFETY: the only conversion consumes the static NUL-terminated name.
    unsafe { Sys_Error(c"%s: !trace.ent".as_ptr(), c"SV_FlyMove".as_ptr()) }
    #[cfg(feature = "world_trace_hw")]
    // SAFETY: the HW handler has the same varargs contract.
    unsafe { SV_Error(c"%s: !trace.ent".as_ptr(), c"SV_FlyMove".as_ptr()) }
}

crate::vm_export!(SV_FlyMove, Phys_TryFlyMove, fly_move(ent: *mut u8, time: f32, steptrace: *mut Trace) -> c_int);

/// `int SV_FlyMove (edict_t *ent, float time, trace_t *steptrace)`: the
/// basic solid body movement clip that slides along multiple planes.
/// Returns the clipflags if the velocity was modified (hit something
/// solid): 1 = floor, 2 = wall / step, 4 = dead stop.  If steptrace is not
/// NULL, the trace of any vertical wall hit is stored there.
///
/// # Safety
/// `ent` must be a persistent writable slot in the active collision world.
/// `steptrace`, if non-null, must allow aligned Trace writes through all
/// bumps, including after VM callbacks.
pub(crate) unsafe fn fly_move(ent: *mut u8, time: f32, steptrace: *mut Trace) -> VmResult<c_int> {
    use motion::Bump;

    // SAFETY: both vec3 fields are in the supplied slot. Keep raw pointers
    // only, since movement and impact can mutate the slot.
    let (f, velocity, origin) = unsafe {
        let f = facts();
        (f, v(ent, pf().v_velocity).cast::<Vec3>(), v(ent, f.v_origin).cast::<Vec3>())
    };
    // SAFETY: the velocity field is initialized on entry.
    let primal = unsafe { *velocity };
    motion::fly(time, primal, |slide, current| {
        // SAFETY: each bump starts in the same allocated slot, with live bounds.
        let end = slide.endpoint(unsafe { *origin }, current);
        // SAFETY: the world and mover are current; end is local to this trace.
        let trace = unsafe {
            SV_Move(origin.cast(), v(ent, f.v_mins), v(ent, f.v_maxs), end.as_ptr(), 0, ent)
        };
        if trace.allsolid != 0 {
            return Ok(Bump::Trapped);
        }
        let original = if trace.fraction > 0.0 {
            // SAFETY: commit the covered distance before any touch callback.
            unsafe {
                *origin = trace.endpos;
                Some(*velocity)
            }
        } else {
            None
        };
        if trace.fraction == 1.0 {
            return Ok(Bump::Complete);
        }
        if trace.ent.is_null() {
            // SAFETY: a running server has its fatal handler installed.
            unsafe { no_trace_ent() };
        }
        let tent = trace.ent.cast::<u8>();
        let normal = trace.plane.normal;
        // SAFETY: a non-null trace hit is a slot in this same world.
        if motion::floor(normal[2]) && unsafe { *v(tent, f.v_solid) } == f.solid_bsp as f32 {
            // SAFETY: record the hit's offset in the mover before impact.
            unsafe {
                *v(ent, f.v_flags) = (flags(ent) | f.fl_onground) as f32;
                *vi(ent, f.v_groundentity) = edict_to_prog(tent);
            }
        }
        if normal[2] == 0.0 && !steptrace.is_null() {
            // SAFETY: the caller's output cannot overlap the local trace.
            unsafe { core::ptr::copy_nonoverlapping(&trace, steptrace, 1) };
        }
        // SAFETY: both slots persist. A touch can free the mover or replace
        // its velocity, so check the header before reading it again.
        let live = unsafe {
            impact(ent, tent)?;
            if free(ent) { None } else { Some(*velocity) }
        };
        Ok(Bump::Hit { fraction: trace.fraction, normal, original, live })
    }, |next| {
        // SAFETY: the slide never publishes a velocity for a freed mover.
        unsafe { *velocity = next };
    })
}

/// `static void SV_FlyExtras (edict_t *ent, float time, trace_t
/// *steptrace)`: hover, and friction on vertical progress.  Hexen II's
/// alone: HexenWorld's is under `#if 0`, as is its one caller,
/// SV_Physics_Client.
///
/// # Safety
/// The server must own a writable `ent` and, when applying friction,
/// provide a readable `sv_player` edict.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn SV_FlyExtras(ent: *mut u8, _time: f32, _steptrace: *mut Trace) {
    // SAFETY: all three fields belong to this writable player slot.
    let (p, vz, hoverz) = unsafe {
        let (f, p) = (facts(), pf());
        *v(ent, f.v_flags) = (flags(ent) | f.fl_onground) as f32;
        (p, v(ent, p.v_velocity).add(2), v(ent, p.v_hoverz))
    };
    // SAFETY: read the player only on the friction path; it may be ent.
    let updated = motion::hover(unsafe { *vz }, unsafe { *hoverz }, || unsafe {
        *v(sv_player.cast(), p.v_velocity).add(2)
    });
    // SAFETY: vz and hoverz are distinct float fields.
    unsafe { (*vz, *hoverz) = updated };
}

/// `void SV_AddGravity (edict_t *ent)`.
///
/// # Safety
/// `ent` must be writable in the running server with matching progs fields.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn SV_AddGravity(ent: *mut u8) {
    // SAFETY: lookup returns null or an eval_t in the active edict.
    let val = unsafe { GetEdictFieldValue(ent, c"gravity".as_ptr()) };
    // SAFETY: eval_t stores its float at offset zero.
    let scale = if val.is_null() { 0.0 } else { unsafe { *val } };
    // SAFETY: the caller supplies the active mover and server clocks.
    unsafe { add_gravity(ent, if scale == 0.0 { 1.0 } else { scale }) };
}

/// `void SV_AddGravity (edict_t *ent, float scale)`.
///
/// # Safety
/// `ent` must be writable on the server thread with movevars initialized.
#[cfg(feature = "world_trace_hw")]
#[no_mangle]
pub unsafe extern "C" fn SV_AddGravity(ent: *mut u8, scale: f32) {
    // SAFETY: this target supplies the scale directly.
    unsafe { add_gravity(ent, scale) };
}

/// # Safety
/// The server thread must have registered H2's cvars or loaded HW's map settings.
#[inline]
pub(crate) unsafe fn world_gravity() -> f32 {
    #[cfg(not(feature = "world_trace_hw"))]
    // SAFETY: the server owns the live registry node.
    unsafe { sv_gravity.value }
    #[cfg(feature = "world_trace_hw")]
    // SAFETY: SV_SetMoveVars populated this map snapshot before physics.
    unsafe { movevars.gravity }
}

/// # Safety
/// The server must own `ent` and have initialized gravity and frame time.
unsafe fn add_gravity(ent: *mut u8, scale: f32) {
    // SAFETY: v_velocity spans three writable floats in the current slot.
    let vz = unsafe { v(ent, pf().v_velocity).add(2) };
    // SAFETY: the server owns the settings and clock throughout this update.
    unsafe { *vz = motion::gravity(*vz, scale, world_gravity(), host_frametime) };
}

crate::vm_export!(SV_PushEntity, Phys_TryPushEntity, push_entity(ent: *mut u8, push: *const f32) -> Trace);

/// `trace_t SV_PushEntity (edict_t *ent, vec3_t push)`.  Does not change
/// the entity's velocity at all.
///
/// # Safety
/// `ent` must be a writable slot in the running world, resident through
/// link and impact callbacks. `push` must be a readable vec3 on entry.
pub(crate) unsafe fn push_entity(ent: *mut u8, push: *const f32) -> VmResult<Trace> {
    use motion::Push;

    // SAFETY: field addresses are from this mover's persistent edict slot.
    let (f, p, origin, mins, maxs) = unsafe {
        let f = facts();
        (f, pf(), v(ent, f.v_origin), v(ent, f.v_mins), v(ent, f.v_maxs))
    };
    // SAFETY: both input vectors and the mover's scalar fields are readable.
    let (end, mode) = unsafe {
        motion::push(f, p, *origin.cast(), *push.cast(), *v(ent, f.v_movetype), *v(ent, f.v_solid))
    };
    // SAFETY: bounds and start are in the active world, end is local.
    let mut trace = unsafe { SV_Move(origin, mins, maxs, end.as_ptr(), mode, ent) };
    let tent = trace.ent.cast::<u8>();
    // SAFETY: re-read solid and movetype from the mover after the move.
    let (mt, solid) = unsafe { (*v(ent, f.v_movetype), *v(ent, f.v_solid)) };
    let action = motion::resolve(p, &trace, mt, solid,
        // SAFETY: the mover is still resident.
        || unsafe { flags(ent) & f.fl_monster != 0 },
        // SAFETY: only a non-null hit identifies a slot. Phase through
        // monsters and players, not all FL_CLIENT entities (some rotate).
        || !tent.is_null() && unsafe {
            flags(tent) & f.fl_monster != 0 || *v(tent, f.v_movetype) == p.movetype_walk as f32
        },
    );
    match action {
        Push::Stay => {
            // SAFETY: trapped monsters still link and impact at their actual
            // location, not the requested endpoint (#1323).
            trace.endpos = unsafe { *origin.cast() };
        }
        Push::Stop => {
            trace.fraction = 0.0;
            return Ok(trace);
        }
        Push::Phase | Push::Move => {
            if matches!(action, Push::Phase) {
                let impact_pos = trace.endpos;
                // SAFETY: the first trace hit a monster or player. Retrace
                // through it, but run touch at the first impact position.
                unsafe {
                    trace = SV_Move(origin, mins, maxs, end.as_ptr(), f.move_phase, ent);
                    *origin.cast::<Vec3>() = impact_pos;
                    impact(ent, tent)?;
                }
            }
            // SAFETY: the slot remains writable even after a phased impact.
            unsafe { copy3(origin, trace.endpos.as_ptr()) };
        }
    }
    // SAFETY: link the current slot; no edict references cross trigger calls.
    unsafe { link_edict(ent, 1) }?;
    if !trace.ent.is_null() {
        // SAFETY: the final trace's hit slot also persists across relinking.
        unsafe { impact(ent, trace.ent.cast::<u8>()) }?;
    }
    Ok(trace)
}
