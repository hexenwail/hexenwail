// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the pushers of engine/hexen2/sv_phys.c and
// engine/hexenworld/server/sv_phys.c: SV_PushMove (and HexenWorld's SV_Push,
// which its SV_PushMove calls), SV_PushRotate and SV_Physics_Pusher.  The
// second sv_phys.c slice of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// A pusher is a MOVETYPE_PUSH brush -- a door, a plat, a train, a rotating
// bridge.  It moves (or turns) by its velocity over the frame, carries what
// stands on it, shoves what it now overlaps, and if something will not
// move it puts everything back and runs its `blocked' function.  The C
// originals moved verbatim into engine/rust/sv_phys/tests/.
//
// THE TWO C ORIGINALS
//
// They differ more here than anywhere so far, each selected by world_trace_hw:
//
//   * SV_PushMove: Hexen II's pushes each entity through SV_PushEntity and
//     carries two Hexenwail changes -- a liquid pusher (watertype set) skips
//     the collision pass (Inky), and sv_gameplayfix_elevators lifts a rider
//     blocked by the platform it stands on by DIST_EPSILON (uhexen2-a5nn.7),
//     logged at map_checks or developer level.  HexenWorld's moves the
//     pusher through SV_Push, Quake's older test-and-nudge, which only
//     HexenWorld has.
//   * SV_PushRotate: while pushing, Hexen II restores the pusher's own solid
//     (uhexen2-3aus); HexenWorld writes SOLID_BSP back.
//   * SV_Physics_Pusher: HexenWorld names the think "think in
//     SV_Physics_Pusher", not "... SV_RunThink", and when the think has moved
//     the pusher more than 1/64, puts it back and SV_Push-es it there.
//
// The C's "slave" list is never populated (the fill loop is commented
// out), so only the pusher itself participates in carrying and rollback.
//
// THE MOVED LISTS
//
// Hexen II's moved_edict/moved_from are static (uhexen2-gyul: 32000 entries
// would not fit a stack frame); HexenWorld's SV_Push and SV_PushRotate keep
// theirs on the stack, at its MAX_EDICTS of 768.  Here each function has its
// own static list, which behaves the same: none of these is re-entered
// (QuakeC runs inside them, but no builtin reaches the physics), and each
// list is written before it is read.  Its size is the target's MAX_EDICTS,
// checked against phys_target.c's on every call.
//
// FLOAT ARITHMETIC
//
// As in sv_phys.rs: IEEE semantics of the C source, double where the C mixes
// in a double (host_frametime, sv.time, DIST_EPSILON, the 1.0/64 snap).

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};
#[cfg(not(feature = "world_trace_hw"))]
use core::ffi::c_uint;

use crate::mathlib::Vec3;
#[cfg(feature = "world_trace_hw")]
use crate::movement::length_f32;
use crate::movement::rotation;
use crate::sv_phys::{copy3, free, pf, push_entity, vi, PhysTargetFacts, Phys_HostFrametime};
use crate::world_hull::{edict_to_prog, facts, flags, prog_to_edict, v, WorldTargetFacts, World_SvEdicts};
use crate::world_link::{execute, link_edict, VmResult};
use crate::world_move::SV_TestEntityPosition;

/// The target's MAX_EDICTS (quakedef.h), which sizes the moved lists.
#[cfg(not(feature = "world_trace_hw"))]
const MAX_EDICTS: usize = 32000;
#[cfg(feature = "world_trace_hw")]
const MAX_EDICTS: usize = 768;

/// `YAW`, mathlib.h.
const YAW: usize = 1;
/// quakedef.h's `#define DIST_EPSILON (0.03125)`, a double.
#[cfg(not(feature = "world_trace_hw"))]
const DIST_EPSILON: f64 = 0.03125;

extern "C" {
    fn Phys_EdictSize() -> c_int;
    fn Phys_NumEdicts() -> c_int;

    fn World_SvTime() -> f64;
    fn World_GlobalSelf() -> *mut c_int;
    fn World_GlobalOther() -> *mut c_int;
    fn World_GlobalTime() -> *mut f32;

}
use crate::libc_ffi::abort;

#[cfg(not(feature = "world_trace_hw"))]
extern "C" {
    fn Phys_MaxClients() -> c_int;
    fn Phys_MapChecks() -> c_int;
    fn Phys_Elevators() -> f32;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn PR_GetString(num: c_int) -> *const c_char;
    fn NUM_FOR_EDICT(e: *mut u8) -> c_int;
}

/// A moved list: who was moved, and where from.
struct Moved {
    edict: [*mut u8; MAX_EDICTS],
    from: [[f32; 3]; MAX_EDICTS],
}

impl Moved {
    const fn new() -> Self {
        Moved { edict: [core::ptr::null_mut(); MAX_EDICTS], from: [[0.0; 3]; MAX_EDICTS] }
    }
}

/// One list per function, so no two can share one (see the header).
#[cfg(not(feature = "world_trace_hw"))]
static mut PUSHMOVE_MOVED: Moved = Moved::new();
static mut PUSHROTATE_MOVED: Moved = Moved::new();
#[cfg(feature = "world_trace_hw")]
static mut PUSH_MOVED: Moved = Moved::new();

/// `NEXT_EDICT(e)`.
///
/// # Safety
/// `e` must name an edict in the current contiguous server arena. The
/// target stride must advance within it or to its one-past address.
#[inline(always)]
pub(crate) unsafe fn next_edict(e: *mut u8) -> *mut u8 {
    // SAFETY: the server exports its current edict stride.
    let stride = unsafe { Phys_EdictSize() } as usize;
    // SAFETY: the caller guarantees space for this stride.
    unsafe { e.add(stride) }
}

// Edicts are handles to slots, not references to their contents. The server
// keeps the arena in place even when QuakeC frees or reuses a slot. Only
// layout tables, never edicts or moved lists, are borrowed across callbacks.
mod engine {
    use super::*;

    #[derive(Clone, Copy, PartialEq, Eq)]
    pub(super) struct Edict(*mut u8);

    pub(super) struct Journal {
        storage: *mut Moved,
        len: usize,
    }

    impl Journal {
        pub(super) fn record(&mut self, ent: Edict, origin: Vec3) {
            // SAFETY: this non-reentrant move owns the selected static.
            // Both array accesses are checked, and the borrow ends here.
            let list = unsafe { &mut *self.storage };
            list.edict[self.len] = ent.0;
            list.from[self.len] = origin;
            self.len += 1;
        }

        pub(super) fn entries(self) -> impl Iterator<Item = (Edict, Vec3)> {
            (0..self.len).map(move |i| {
                // SAFETY: record initialized this prefix with arena slots.
                // Copy one entry out before any link can call back.
                let list = unsafe { &*self.storage };
                (Edict(list.edict[i]), list.from[i])
            })
        }
    }

    impl Edict {
        /// # Safety
        /// The server thread must own the active VM, collision data and a
        /// writable pusher in the current arena. All slots and the target
        /// layout must remain allocated across callbacks. The same pusher
        /// routine must not be re-entered while its moved list is in use.
        pub(super) unsafe fn new(pusher: *mut u8) -> Self {
            Self(pusher)
        }

        pub(super) fn layout(self) -> (&'static WorldTargetFacts, &'static PhysTargetFacts) {
            // SAFETY: the target's tables are immutable for the process.
            unsafe { (facts(), pf()) }
        }

        pub(super) fn journal(self, rotating: bool) -> Journal {
            if self.layout().1.max_edicts as usize != MAX_EDICTS {
                // SAFETY: the target and moved-list capacities must match.
                unsafe { abort() }
            }
            let storage = if rotating {
                &raw mut PUSHROTATE_MOVED
            } else {
                #[cfg(not(feature = "world_trace_hw"))]
                let list = &raw mut PUSHMOVE_MOVED;
                #[cfg(feature = "world_trace_hw")]
                let list = &raw mut PUSH_MOVED;
                list
            };
            Journal { storage, len: 0 }
        }

        pub(super) fn entities(self) -> impl Iterator<Item = (c_int, Self)> {
            // SAFETY: the active arena starts with world slot zero.
            let mut current = unsafe { World_SvEdicts() };
            let mut index = 0;
            core::iter::from_fn(move || {
                // SAFETY: re-read the active count after every callback;
                // a trigger can spawn another entity during the walk.
                if index + 1 >= unsafe { Phys_NumEdicts() } {
                    return None;
                }
                index += 1;
                // SAFETY: the next slot is inside the active arena prefix.
                current = unsafe { next_edict(current) };
                Some((index, Self(current)))
            })
        }

        pub(super) fn free(self) -> bool {
            // SAFETY: even a freed slot retains its header.
            unsafe { free(self.0) }
        }

        pub(super) fn frame_time(self) -> f64 {
            // SAFETY: the server owns the current frame.
            unsafe { Phys_HostFrametime() }
        }

        pub(super) fn time(self) -> f32 {
            // SAFETY: ltime is a float in the pusher's slot.
            unsafe { *v(self.0, pf().v_ltime) }
        }

        pub(super) fn set_time(self, time: f32) {
            // SAFETY: the server has exclusive access to the slot.
            unsafe { *v(self.0, pf().v_ltime) = time }
        }

        pub(super) fn next_think(self) -> f32 {
            // SAFETY: nextthink is an initialized target float.
            unsafe { *v(self.0, pf().v_nextthink) }
        }

        pub(super) fn velocity(self) -> Vec3 {
            // SAFETY: velocity is an aligned vector at this target offset.
            unsafe { *v(self.0, pf().v_velocity).cast::<Vec3>() }
        }

        pub(super) fn angular_velocity(self) -> Vec3 {
            // SAFETY: avelocity is an aligned vector at this target offset.
            unsafe { *v(self.0, pf().v_avelocity).cast::<Vec3>() }
        }

        pub(super) fn origin(self) -> Vec3 {
            // SAFETY: the slot contains an aligned origin vector.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() }
        }

        pub(super) fn set_origin(self, origin: Vec3) {
            // SAFETY: the origin vector is writable on the server thread.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() = origin }
        }

        pub(super) fn angles(self) -> Vec3 {
            // SAFETY: angles is a three-float field of the slot.
            unsafe { *v(self.0, facts().v_angles).cast::<Vec3>() }
        }

        pub(super) fn set_angles(self, angles: Vec3) {
            // SAFETY: the angles vector is writable on the server thread.
            unsafe { *v(self.0, facts().v_angles).cast::<Vec3>() = angles }
        }

        pub(super) fn turn(self, amove: Vec3) {
            let check = self.0;
            let (f, _) = self.layout();
            // SAFETY: YAW selects component one of the current angles. Read
            // it after push_entity, which may have run an impact callback.
            unsafe { *v(check, f.v_angles).add(YAW) += amove[YAW] }
        }

        pub(super) fn undo_yaw(self, yaw: f32) {
            // SAFETY: YAW is inside this slot's writable angles vector.
            unsafe { *v(self.0, facts().v_angles).add(YAW) -= yaw }
        }

        pub(super) fn bounds(self) -> (Vec3, Vec3) {
            let (f, _) = self.layout();
            // SAFETY: the target supplies both absolute bounding vectors.
            unsafe { (*v(self.0, f.v_absmin).cast::<Vec3>(), *v(self.0, f.v_absmax).cast::<Vec3>()) }
        }

        pub(super) fn width_limits(self) -> (f32, f32) {
            let (f, _) = self.layout();
            // SAFETY: read only the X component of each local bound.
            unsafe { (*v(self.0, f.v_mins), *v(self.0, f.v_maxs)) }
        }

        pub(super) fn flatten(self) {
            let (f, _) = self.layout();
            // SAFETY: mins and maxs are distinct writable vectors. Keep
            // mins.z when flattening the corpse, as in the C.
            unsafe {
                let mins = v(self.0, f.v_mins);
                *mins.add(0) = 0.0;
                *mins.add(1) = 0.0;
                copy3(v(self.0, f.v_maxs), mins);
            }
        }

        pub(super) fn movetype(self) -> f32 {
            // SAFETY: the slot's movetype is a target float.
            unsafe { *v(self.0, facts().v_movetype) }
        }

        pub(super) fn solid(self) -> f32 {
            // SAFETY: solid is an initialized float in the slot.
            unsafe { *v(self.0, facts().v_solid) }
        }

        pub(super) fn set_solid(self, solid: f32) {
            // SAFETY: only the server thread updates the slot's solidity.
            unsafe { *v(self.0, facts().v_solid) = solid }
        }

        pub(super) fn flags(self) -> c_int {
            // SAFETY: flags is read through the target's float conversion.
            unsafe { flags(self.0) }
        }

        pub(super) fn set_flags(self, flags: c_int) {
            // SAFETY: the target stores flags in a writable float.
            unsafe { *v(self.0, facts().v_flags) = flags as f32 }
        }

        pub(super) fn on(self, pusher: Self) -> bool {
            // SAFETY: groundentity holds a VM byte offset. Its translation
            // is compared by address only, never dereferenced.
            let ground = unsafe { prog_to_edict(*vi(self.0, facts().v_groundentity)) };
            ground == pusher.0
        }

        pub(super) fn blocker(self) -> Option<Self> {
            // SAFETY: the live collision query returns null or a slot in
            // this same arena. No field remains borrowed during the query.
            let hit = unsafe { SV_TestEntityPosition(self.0) };
            (!hit.is_null()).then_some(Self(hit))
        }

        pub(super) fn link(self, touch: bool) -> VmResult<()> {
            // SAFETY: this arena slot can be linked; callbacks own the VM
            // exclusively and cannot invalidate the arena allocation.
            unsafe { link_edict(self.0, touch as c_int) }
        }

        pub(super) fn push_entity(self, delta: Vec3) -> VmResult<()> {
            // SAFETY: delta is local and readable throughout the call. No
            // borrowed field or moved-list entry crosses a touch or impact.
            unsafe { push_entity(self.0, delta.as_ptr())? };
            Ok(())
        }

        pub(super) fn blocked(self, other: Self) -> VmResult<()> {
            let (pusher, check) = (self.0, other.0);
            // SAFETY: blocked is the pusher's VM function number.
            let blocked = unsafe { *vi(pusher, pf().v_blocked) };
            if blocked != 0 {
                // SAFETY: these writable globals belong to the active VM;
                // both slots are in its arena and the label is terminated.
                unsafe {
                    *World_GlobalSelf() = edict_to_prog(pusher);
                    *World_GlobalOther() = edict_to_prog(check);
                    execute(blocked, c"blocked".as_ptr())?;
                }
            }
            Ok(())
        }

        pub(super) fn think(self) -> VmResult<()> {
            let (_, p) = self.layout();
            #[cfg(not(feature = "world_trace_hw"))]
            let name = c"think in SV_RunThink";
            #[cfg(feature = "world_trace_hw")]
            let name = c"think in SV_Physics_Pusher";
            // SAFETY: initialize VM globals from the live server and read
            // the current function number before calling into QuakeC.
            let function = unsafe {
                *v(self.0, p.v_nextthink) = 0.0;
                *World_GlobalTime() = World_SvTime() as f32;
                *World_GlobalSelf() = edict_to_prog(self.0);
                *World_GlobalOther() = edict_to_prog(World_SvEdicts());
                *vi(self.0, p.v_think)
            };
            // SAFETY: the label is terminated and no slot is borrowed.
            unsafe { execute(function, name.as_ptr()) }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn water_type(self) -> f32 {
            // SAFETY: watertype is a float in the pusher slot.
            unsafe { *v(self.0, pf().v_watertype) }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn elevators(self) -> f32 {
            // SAFETY: server cvars are initialized for this frame.
            unsafe { Phys_Elevators() }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn max_clients(self) -> c_int {
            // SAFETY: the active server owns the client limits.
            unsafe { Phys_MaxClients() }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn report_lift(self, rider: Self) {
            let (f, _) = self.layout();
            // SAFETY: the server supplies its current map diagnostics flag.
            let flags = if unsafe { Phys_MapChecks() } != 0 { 0 } else { 2 };
            // SAFETY: the two class strings are VM strings and both edict
            // numbers are valid for this arena; types match %s and %d.
            unsafe {
                CON_Printf(
                    flags,
                    c"sv_gameplayfix_elevators nudged %s #%d above %s #%d\n".as_ptr(),
                    PR_GetString(*vi(rider.0, f.v_classname)),
                    NUM_FOR_EDICT(rider.0),
                    PR_GetString(*vi(self.0, f.v_classname)),
                    NUM_FOR_EDICT(self.0),
                );
            }
        }
    }
}

use engine::{Edict, Journal};

mod motion {
    #![forbid(unsafe_code)]

    use super::*;

    fn add(a: Vec3, b: Vec3) -> Vec3 {
        core::array::from_fn(|i| a[i] + b[i])
    }

    fn sub(a: Vec3, b: Vec3) -> Vec3 {
        core::array::from_fn(|i| a[i] - b[i])
    }

    struct Bounds {
        mins: Vec3,
        maxs: Vec3,
    }

    impl Bounds {
        fn destination(pusher: Edict, delta: Vec3) -> Self {
            let (mins, maxs) = pusher.bounds();
            Self { mins: add(mins, delta), maxs: add(maxs, delta) }
        }

        fn overlaps(&self, check: Edict) -> bool {
            let (lo, hi) = check.bounds();
            // Keep the C's separating comparisons even for unordered floats.
            !(lo[0] >= self.maxs[0] || lo[1] >= self.maxs[1] || lo[2] >= self.maxs[2]
                || hi[0] <= self.mins[0] || hi[1] <= self.mins[1] || hi[2] <= self.mins[2])
        }
    }

    impl Edict {
        fn candidates(self, rotating: bool) -> impl Iterator<Item = (c_int, Self)> {
            let (f, p) = self.layout();
            self.entities().filter(move |&(_, check)| {
                if check.free() {
                    return false;
                }
                let mt = check.movetype();
                mt != f.movetype_push as f32 && mt != p.movetype_none as f32
                    && (!rotating || mt != p.movetype_follow as f32)
                    && mt != p.movetype_noclip as f32
            })
        }

        fn riding(self, pusher: Self) -> bool {
            self.flags() & self.layout().0.fl_onground != 0 && self.on(pusher)
        }

        fn unground_nonplayer(self) {
            let (f, p) = self.layout();
            if self.movetype() != p.movetype_walk as f32 {
                self.set_flags(self.flags() & !f.fl_onground);
            }
        }

        fn passable(self) -> bool {
            let (min, max) = self.width_limits();
            if min == max {
                return true;
            }
            let (f, _) = self.layout();
            let solid = self.solid();
            if solid == f.solid_not as f32 || solid == f.solid_trigger as f32 {
                self.flatten();
                return true;
            }
            false
        }

        fn carry(self, check: Self, delta: Vec3, turn: Option<Vec3>) -> VmResult<()> {
            let (f, _) = self.layout();
            // Hexen II restores the pusher's own solid (uhexen2-3aus).
            #[cfg(not(feature = "world_trace_hw"))]
            let restore = self.solid();
            #[cfg(feature = "world_trace_hw")]
            let restore = f.solid_bsp as f32;
            self.set_solid(f.solid_not as f32);
            check.push_entity(delta)?;
            if let Some(amove) = turn {
                check.turn(amove);
            }
            self.set_solid(restore);
            Ok(())
        }

        fn rollback(
            self, check: Self, origin: Vec3, turn: Option<(Vec3, f32)>, time: Option<f32>, moved: Journal,
        ) -> VmResult<()> {
            self.set_origin(origin);
            if let Some((angles, _)) = turn {
                self.set_angles(angles);
            }
            self.link(false)?;
            if let Some(dt) = time {
                self.set_time(self.time() - dt);
            }
            self.blocked(check)?;
            // Restore in encounter order, after the blocked callback. Even
            // the blocker can be in this list, requiring a second relink.
            for (ent, from) in moved.entries() {
                ent.set_origin(from);
                if let Some((_, yaw)) = turn {
                    ent.undo_yaw(yaw);
                }
                ent.link(false)?;
            }
            Ok(())
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn push_move(self, movetime: f32, update_time: bool) -> VmResult<()> {
            let mut moved = self.journal(false);
            let velocity = self.velocity();
            if velocity == [0.0; 3] {
                if update_time {
                    self.set_time(self.time() + movetime);
                }
                return Ok(());
            }
            let delta = velocity.map(|v| v * movetime);
            let bounds = Bounds::destination(self, delta);
            let origin = self.origin();
            self.set_origin(add(origin, delta));
            if update_time {
                self.set_time(self.time() + movetime);
            }
            self.link(false)?;
            if self.water_type() != 0.0 {
                return Ok(()); // rising water/lava does not push
            }

            for (e, check) in self.candidates(false) {
                let riding = check.riding(self);
                if !riding && (!bounds.overlaps(check) || check.blocker().is_none()) {
                    continue;
                }
                check.unground_nonplayer();
                let from = check.origin();
                moved.record(check, from);
                self.carry(check, delta, None)?;
                let Some(block) = check.blocker() else { continue };
                if check.passable() {
                    continue;
                }

                let elevators = self.elevators();
                if riding && block == self
                    && (elevators >= 2.0 || (elevators != 0.0 && e <= self.max_clients()))
                {
                    let mut lifted = check.origin();
                    lifted[2] = (lifted[2] as f64 + DIST_EPSILON) as f32;
                    check.set_origin(lifted);
                    if check.blocker().is_none() {
                        self.report_lift(check);
                        continue;
                    }
                }
                check.set_origin(from);
                check.link(true)?;
                return self.rollback(check, origin, None, update_time.then_some(movetime), moved);
            }
            Ok(())
        }

        #[cfg(feature = "world_trace_hw")]
        pub(super) fn push(self, delta: impl Fn() -> Vec3) -> VmResult<c_int> {
            let mut moved = self.journal(false);
            let (f, _) = self.layout();
            let bounds = Bounds::destination(self, delta());
            let origin = self.origin();
            self.set_origin(add(origin, delta()));
            self.link(false)?;
            for (_, check) in self.candidates(false) {
                self.set_solid(f.solid_not as f32);
                let block = check.blocker();
                self.set_solid(f.solid_bsp as f32);
                if block.is_some() {
                    continue;
                }
                if !check.riding(self) && (!bounds.overlaps(check) || check.blocker().is_none()) {
                    continue;
                }
                let from = check.origin();
                check.set_origin(add(from, delta()));
                if check.blocker().is_none() {
                    moved.record(check, from);
                    check.link(false)?;
                    continue;
                }
                // Subtract, don't assign `from`: the float round trip is
                // observable even when leaving the entity in its old spot.
                check.set_origin(sub(check.origin(), delta()));
                if check.blocker().is_none() {
                    continue;
                }
                moved.record(check, from);
                if check.passable() {
                    check.link(false)?;
                    continue;
                }
                self.rollback(check, origin, None, None, moved)?;
                return Ok(0);
            }
            Ok(1)
        }

        #[cfg(feature = "world_trace_hw")]
        pub(super) fn push_move(self, movetime: f32, update_time: bool) -> VmResult<()> {
            let velocity = self.velocity();
            if velocity != [0.0; 3] {
                let delta = velocity.map(|v| v * movetime);
                if self.push(|| delta)? == 0 {
                    return Ok(());
                }
            }
            if update_time {
                self.set_time(self.time() + movetime);
            }
            Ok(())
        }

        fn try_turn(
            self, check: Self, move3: Vec3, mut org: Vec3, amove: Vec3, movetime: f32,
        ) -> VmResult<bool> {
            let mut testmove = [0.0; 3];
            for t in 0..13 {
                // The C skips undo after "try none". Every actual push uses
                // move3, not testmove: the latter only affects the next undo.
                if t != 0 && t != 4 {
                    check.set_origin(sub(check.origin(), testmove));
                }
                testmove = match t {
                    0 => move3,
                    1 => [move3[0], move3[1], 0.0],
                    2 => [0.0, 0.0, move3[2]],
                    3 => [0.0; 3],
                    4 => [move3[0] * -1.0, move3[1] * -1.0, move3[2]],
                    5 => [move3[0], move3[1], move3[2] * -1.0],
                    6 => move3.map(|x| x * -1.0),
                    7 => move3.map(|x| x * 2.0),
                    8 => {
                        org = org.map(|x| x * movetime);
                        org
                    }
                    9 => [0.0, 0.0, org[2] * 3.0],
                    10 => [org[0] * 2.0, org[1] * 2.0, 0.0],
                    11 => [org[0] * -2.0, org[1] * -2.0, org[2]],
                    _ => [org[0], org[1], org[2] * -3.0],
                };
                if t != 3 {
                    self.carry(check, move3, Some(amove))?;
                }
                if check.blocker().is_none() {
                    return Ok(true);
                }
            }
            Ok(false)
        }

        pub(super) fn push_rotate(self, movetime: f32) -> VmResult<()> {
            let mut moved = self.journal(true);
            let amove = self.angular_velocity().map(|v| v * movetime);
            let delta = self.velocity().map(|v| v * movetime);
            let bounds = Bounds::destination(self, delta);
            let rotate = rotation(amove.map(|angle| -angle));
            let origin = self.origin();
            let angles = self.angles();
            self.set_origin(add(origin, delta));
            self.set_angles(add(angles, amove));
            self.set_time(self.time() + movetime);
            self.link(false)?;

            for (_, check) in self.candidates(true) {
                if !check.riding(self) && (!bounds.overlaps(check) || check.blocker().is_none()) {
                    continue;
                }
                check.unground_nonplayer();
                let from = check.origin();
                moved.record(check, from);
                check.set_origin(add(from, delta));
                // Models have their origin at the bottom. Rotate about the
                // absolute bounds' midpoint and the pusher's live origin.
                let (mins, maxs) = check.bounds();
                let center = add(mins, maxs).map(|v| v / 2.0);
                let org = sub(center, self.origin());
                check.set_origin(sub(check.origin(), delta));
                let move3 = add(delta, sub(rotate(org), org));
                if self.try_turn(check, move3, org, amove, movetime)? || check.passable() {
                    continue;
                }
                check.set_origin(from);
                check.link(true)?;
                return self.rollback(check, origin, Some((angles, amove[YAW])), Some(movetime), moved);
            }
            Ok(())
        }

        pub(super) fn physics(self) -> VmResult<()> {
            let oldltime = self.time();
            let thinktime = self.next_think();
            let frame = self.frame_time();
            let movetime = if (thinktime as f64) < oldltime as f64 + frame {
                let m = thinktime - oldltime;
                if m < 0.0 { 0.0 } else { m }
            } else {
                frame as f32
            };
            if movetime != 0.0 {
                if self.angular_velocity() != [0.0; 3] {
                    self.push_rotate(movetime)?;
                } else {
                    self.push_move(movetime, true)?;
                }
            }
            // A blocked move may have unwound ltime.
            if thinktime > oldltime && thinktime <= self.time() {
                #[cfg(feature = "world_trace_hw")]
                let oldorg = self.origin();
                self.think()?;
                if self.free() {
                    return Ok(());
                }
                #[cfg(feature = "world_trace_hw")]
                {
                    let delta = sub(self.origin(), oldorg);
                    if length_f32(delta) as f64 > 1.0 / 64.0 {
                        self.set_origin(oldorg);
                        self.push(|| delta)?;
                    }
                }
            }
            Ok(())
        }
    }
}

#[cfg(not(feature = "world_trace_hw"))]
crate::vm_export!(SV_PushMove, Phys_TryPushMove, push_move(pusher: *mut u8, movetime: f32, update_time: c_int));
/// # Safety
/// `pusher` must satisfy [`physics_pusher`]'s arena, VM and non-reentry
/// requirements for a linear move.
#[cfg(not(feature = "world_trace_hw"))]
pub(crate) unsafe fn push_move(pusher: *mut u8, movetime: f32, update_time: c_int) -> VmResult<()> {
    // SAFETY: caller grants the active pusher and its moved list.
    let ent = unsafe { Edict::new(pusher) };
    ent.push_move(movetime, update_time != 0)
}

#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_Push, Phys_TryPush, push(pusher: *mut u8, move_: *const f32) -> c_int);
/// # Safety
/// `pusher` must satisfy [`physics_pusher`]'s requirements. `move_` must
/// name three aligned, readable floats throughout the push.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn push(pusher: *mut u8, move_: *const f32) -> VmResult<c_int> {
    // SAFETY: caller grants the active pusher and its moved list.
    let ent = unsafe { Edict::new(pusher) };
    ent.push(|| {
        // SAFETY: reload the caller's vector without borrowing it over links.
        unsafe { *move_.cast::<Vec3>() }
    })
}

#[cfg(feature = "world_trace_hw")]
crate::vm_export!(SV_PushMove, Phys_TryPushMoveHw, push_move_hw(pusher: *mut u8, movetime: f32, update_time: c_int));
/// # Safety
/// `pusher` must satisfy [`physics_pusher`]'s arena, VM and non-reentry
/// requirements for a linear move.
#[cfg(feature = "world_trace_hw")]
pub(crate) unsafe fn push_move_hw(pusher: *mut u8, movetime: f32, update_time: c_int) -> VmResult<()> {
    // SAFETY: caller grants the active pusher and its moved list.
    let ent = unsafe { Edict::new(pusher) };
    ent.push_move(movetime, update_time != 0)
}

crate::vm_export!(SV_PushRotate, Phys_TryPushRotate, push_rotate(pusher: *mut u8, movetime: f32));
/// # Safety
/// `pusher` must satisfy [`physics_pusher`]'s arena, VM and non-reentry
/// requirements for a rotating move.
pub(crate) unsafe fn push_rotate(pusher: *mut u8, movetime: f32) -> VmResult<()> {
    // SAFETY: caller grants the active pusher and its moved list.
    let ent = unsafe { Edict::new(pusher) };
    ent.push_rotate(movetime)
}

crate::vm_export!(SV_Physics_Pusher, Phys_TryPhysics_Pusher, physics_pusher(ent: *mut u8));
/// # Safety
/// The server thread must exclusively own the live VM, world and writable
/// pusher `ent`. The arena must have the target layout, stride and capacity
/// and stay allocated across callbacks. Callbacks may change slot contents
/// and the active count but must not re-enter a move using its static list.
pub(crate) unsafe fn physics_pusher(ent: *mut u8) -> VmResult<()> {
    // SAFETY: caller grants the active pusher and its moved lists.
    let ent = unsafe { Edict::new(ent) };
    ent.physics()
}
