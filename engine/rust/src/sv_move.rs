// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the monster movement of engine/hexen2/sv_move.c and
// engine/hexenworld/server/sv_move.c: SV_CheckBottom, SV_movestep (with
// set_move_trace), SV_StepDirection, SV_FixCheckBottom, SV_NewChaseDir,
// SV_CloseEnough and the movetogoal builtin SV_MoveToGoal.  #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Monsters walk by asking SV_movestep for one step: a straight move for
// fliers and swimmers, a step-up-then-down trace for walkers, then
// SV_CheckBottom to refuse a step that leaves a corner over a ledge.
// SV_MoveToGoal and SV_NewChaseDir are the QuakeC movetogoal builtin's chase
// logic over them. The C references in engine/rust/sv_move/tests/ include
// the allsolid flight fix (#1323).
//
// THE DIAGNOSTICS STAY C
//
// sv_debugmovestep (#282) -- the cvar, its change callback, and the three
// helpers that log a refused step, dump nearby movers and log every
// SV_CheckBottom exit -- stays in sv_move.c, unchanged except that the
// helpers are no longer static.  They are variadic or format through
// q_vsnprintf, and Rust can call a C-variadic function but not define one.
// The port calls them at exactly the points the C did, with the same
// arguments (floats promoted to double, as C's varargs promote them), so a
// diagnostic run reads the same.  engine/tests/sv_checkbottom_test.c now pins
// the moved C original's shape; the differential harness holds this module
// to it, log lines included.  The one exception is the two SV_movestep
// allsolid refusals, which additionally log the stepped foot position and
// dump nearby movers (#278, diagnostics only); the frozen fixtures carry
// the identical lines, see their headers — that lockstep edit to frozen
// fixtures needs a maintainer ruling before landing.
//
// THE TWO C ORIGINALS
//
// They differ in behaviour four ways, each selected by world_trace_hw as for
// world.c's ports:
//
//   * SV_movestep's flier test: Hexen II also requires !FL_HUNTFACE and
//     !FL_NOZ, HexenWorld tests FL_SWIM|FL_FLY alone;
//   * SV_movestep's swimmer: Hexen II checks the water before the move and
//     refuses one that would leave it, HexenWorld checks the trace's end;
//   * SV_StepDirection: Hexen II passes FL_SET_TRACE through to SV_movestep,
//     HexenWorld never sets the trace globals;
//   * SV_MoveToGoal: Hexen II clears trace_plane_normal, writes a return
//     value on every path and draws rand() after the step; HexenWorld writes
//     none, and draws rand() first, short-circuiting the step.
//
// SV_CheckBottom differs only in a commented-out block (#278), which neither
// compiles.
//
// FLOAT TO INT AND MATH
//
// `(int)` casts go through c_cast.rs's cvt_c, the target's own
// conversion.  cos, sin and rand are the C library's, called as the C calls
// them: the crate is no_std with no libm of its own, and the libm and rand()
// the engine links are the ones these results must match.
//
// The contract is the C source's IEEE semantics, as for world.c's ports
// (world_trace.rs).  The engine built that C with -ffast-math, under which
// GCC folds SV_StepDirection's `yaw * M_PI * 2 / 360` into one multiply by
// 2*pi/360; this port, like the plain C, multiplies then divides, so a step
// vector can differ from an old binary's by an ulp.  The retail-map run in
// the PR found no observable difference.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, CStr};

use crate::mathlib::anglemod;
use crate::c_cast::cvt_c;
use crate::movement::STEP_SIZE;
use crate::world_hull::{edict_to_prog, facts, flags, prog_to_edict, v, WorldTargetFacts, World_SvEdicts};
use crate::world_link::{link_edict, VmResult};
use crate::world_move::{world_hull, SV_Move, SV_PointContents};
use crate::world_trace::{solid_corners, Trace, CONTENTS_EMPTY};

#[cfg(not(feature = "world_trace_hw"))]
#[path = "sv_pursuit.rs"]
mod pursuit;

const DI_NODIR: f32 = -1.0;
/// `YAW`, mathlib.h.
const YAW: usize = 1;
/// `M_PI`, as the C's double literal.
const M_PI: f64 = core::f64::consts::PI;
/// common/pr_comp.h.
const OFS_RETURN: usize = 1;
const OFS_PARM0: usize = 4;

/// world_target.h's `world_trace_globals_t`.
#[repr(C)]
struct TraceGlobals {
    allsolid: *mut f32,
    startsolid: *mut f32,
    fraction: *mut f32,
    inwater: *mut f32,
    inopen: *mut f32,
    endpos: *mut f32,
    plane_normal: *mut f32,
    plane_dist: *mut f32,
    ent: *mut c_int,
}

extern "C" {
    static pr_globals: *mut f32;

    fn World_GlobalSelf() -> *mut c_int;
    fn World_TraceGlobals(out: *mut TraceGlobals);

    // sv_move.c's diagnostics (see the header)
    fn SV_DebugMoveStep_Log(ent: *const u8, trace: *const Trace, fmt: *const c_char, ...);
    fn SV_DebugMoveStep_DumpMovers(foot: *const f32);
    fn SV_DebugMoveStep_Call(ent: *const u8, mins: *const f32, maxs: *const f32, ok: c_int, why: *const c_char) -> c_int;

    fn PF_changeyaw();
    fn rand() -> c_int;
    fn cos(x: f64) -> f64;
    fn sin(x: f64) -> f64;
}

/// `vec3_origin`: always zero, and only ever read through these calls.
static ZERO: [f32; 3] = [0.0; 3];

type Point = [f32; 3];

// Keep field pointers, global writes and the C calls here. An Actor is a
// server slot, NOT a borrow of its contents: a touch may free or reuse it.
mod server {
    use super::*;

    #[derive(Clone, Copy)]
    pub(super) struct Actor(*mut u8);

    impl Actor {
        /// # Safety
        /// Run on the server thread with the VM, world and edict arena
        /// installed. The slot and any referenced slots used for movement
        /// must stay allocated through successful callbacks. On callback
        /// failure propagate the error without accessing server state.
        pub(super) unsafe fn new(ent: *mut u8) -> Self {
            Self(ent)
        }

        pub(super) fn layout(&self) -> &WorldTargetFacts {
            // SAFETY: Actor construction requires the linked target layout.
            unsafe { facts() }
        }

        pub(super) fn flags(self) -> c_int {
            // SAFETY: Read the current value, including any changes by touches.
            unsafe { flags(self.0) }
        }

        pub(super) fn set_flags(self, value: c_int) {
            let field = self.layout().v_flags;
            // SAFETY: A scalar field of the installed slot.
            unsafe { *v(self.0, field) = value as f32 };
        }

        pub(super) fn origin(self) -> Point {
            // SAFETY: Copy the live vec3; no field borrow escapes.
            unsafe { *v(self.0, self.layout().v_origin).cast::<Point>() }
        }

        pub(super) fn set_origin(self, point: Point) {
            // SAFETY: The server owns this slot's three origin components.
            unsafe { *v(self.0, self.layout().v_origin).cast::<Point>() = point };
        }

        pub(super) fn bounds(self) -> (Point, Point) {
            let f = self.layout();
            // SAFETY: Both absolute bounds are vec3s in this slot.
            unsafe { (*v(self.0, f.v_absmin).cast::<Point>(), *v(self.0, f.v_absmax).cast::<Point>()) }
        }

        pub(super) fn enemy(self) -> Option<Self> {
            // SAFETY: v_enemy stores a VM byte offset in the current arena.
            let enemy = unsafe { prog_to_edict(*v(self.0, self.layout().v_enemy).cast::<c_int>()) };
            // SAFETY: Slot zero is the sentinel, not a target.
            (enemy != unsafe { World_SvEdicts() }).then_some(Self(enemy))
        }

        pub(super) fn goal(self) -> Self {
            // SAFETY: The VM supplies a goalentity byte offset, not a float.
            Self(unsafe { prog_to_edict(*v(self.0, self.layout().v_goalentity).cast::<c_int>()) })
        }

        pub(super) fn land(self, trace: &Trace) {
            let field = self.layout().v_groundentity;
            // SAFETY: Store the traced slot's VM offset in an entity field.
            unsafe { *v(self.0, field).cast::<c_int>() = edict_to_prog(trace.ent.cast()) };
        }

        pub(super) fn ideal_yaw(self) -> f32 {
            // SAFETY: Scalar entvar in the current slot.
            unsafe { *v(self.0, self.layout().v_ideal_yaw) }
        }

        pub(super) fn set_ideal_yaw(self, yaw: f32) {
            // SAFETY: Scalar entvar in the current slot.
            unsafe { *v(self.0, self.layout().v_ideal_yaw) = yaw };
        }

        pub(super) fn turn(self, yaw: f32) {
            self.set_ideal_yaw(yaw);
            // SAFETY: The VM has self installed; changeyaw turns self.
            unsafe { PF_changeyaw() };
        }

        pub(super) fn facing(self) -> f32 {
            // SAFETY: YAW indexes the slot's three angles.
            unsafe { *v(self.0, self.layout().v_angles).add(YAW) }
        }

        pub(super) fn link(self) -> VmResult<()> {
            // SAFETY: Only a slot address crosses this reentrant call.
            unsafe { link_edict(self.0, 1) }
        }

        pub(super) fn supported(self) -> bool {
            // SAFETY: The active slot and world satisfy CheckBottom's contract.
            unsafe { SV_CheckBottom(self.0) != 0 }
        }

        pub(super) fn corners_over_solid(self, mins: &Point, maxs: &Point) -> bool {
            // SAFETY: The world's point hull is stable during the BSP walk.
            unsafe { solid_corners(world_hull(0), mins, maxs) }
        }

        pub(super) fn trace_down(self, mut start: Point, mut stop: Point) -> Trace {
            // SAFETY: The slot is live. Temporarily request point-hull
            // selection; SV_Move does not link or run touch callbacks.
            let hull = unsafe { v(self.0, self.layout().v_hull) };
            let saved = unsafe { hull.replace(0.0) };
            // SAFETY: All vectors are live and SV_Move reads bounds only.
            let trace = unsafe {
                SV_Move(start.as_mut_ptr(), ZERO.as_ptr().cast_mut(), ZERO.as_ptr().cast_mut(),
                        stop.as_mut_ptr(), 1, self.0)
            };
            // SAFETY: Restore the same slot before any diagnostic or link.
            unsafe { *hull = saved };
            trace
        }

        pub(super) fn sweep(self, mut start: Point, mut end: Point) -> Trace {
            let f = self.layout();
            // SAFETY: The slot supplies the two bounds. The endpoints are
            // stack vectors, and the non-linking trace retains no pointers.
            unsafe {
                SV_Move(start.as_mut_ptr(), v(self.0, f.v_mins), v(self.0, f.v_maxs),
                        end.as_mut_ptr(), 0, self.0)
            }
        }

        pub(super) fn empty(self, mut point: Point) -> bool {
            // SAFETY: The installed world and this local vec3 are readable.
            unsafe { SV_PointContents(point.as_mut_ptr()) == CONTENTS_EMPTY }
        }

        pub(super) fn publish(self, trace: &Trace) {
            let g = self.trace_globals();
            // SAFETY: World_TraceGlobals supplied writable scalar and vec3
            // destinations. The trace is local, disjoint from VM storage.
            unsafe {
                *g.allsolid = trace.allsolid as f32;
                *g.startsolid = trace.startsolid as f32;
                *g.fraction = trace.fraction;
                *g.inwater = trace.inwater as f32;
                *g.inopen = trace.inopen as f32;
                *g.endpos.cast::<Point>() = trace.endpos;
                *g.plane_normal.cast::<Point>() = trace.plane.normal;
                *g.plane_dist = trace.plane.dist;
            }
            // SAFETY: A missing hit maps to the world's edict.
            unsafe {
                let hit = if trace.ent.is_null() { World_SvEdicts() } else { trace.ent.cast() };
                *g.ent = edict_to_prog(hit);
            }
        }

        fn trace_globals(self) -> TraceGlobals {
            let mut g = core::mem::MaybeUninit::<TraceGlobals>::uninit();
            // SAFETY: The installed VM writes every field before returning.
            unsafe { World_TraceGlobals(g.as_mut_ptr()) };
            unsafe { g.assume_init() }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn reset_plane(self) {
            let g = self.trace_globals();
            // SAFETY: The current VM's normal occupies three floats.
            unsafe { *g.plane_normal.cast::<Point>() = [0.0; 3] };
        }

        pub(super) fn result(self, value: f32) {
            // SAFETY: Fetch the current VM globals after any callbacks.
            unsafe { *pr_globals.add(OFS_RETURN) = value };
        }

        pub(super) fn no_midpoint(self, start: Point) {
            // SAFETY: Conversion-free message with no trace, then a local vec3.
            unsafe {
                SV_DebugMoveStep_Log(self.0, core::ptr::null(), c"CheckBottom: midpoint trace had no ground within 2*STEPSIZE down".as_ptr());
                SV_DebugMoveStep_DumpMovers(start.as_ptr());
            }
        }

        pub(super) fn bad_corner(self, trace: &Trace, start: Point, mid: f32, x: c_int, y: c_int) {
            let why = if trace.fraction == 1.0 { c"off edge" } else { c"drop > STEPSIZE" };
            // SAFETY: Two ints, one string and two promoted doubles; stack
            // trace and foot position are consumed before return.
            unsafe {
                SV_DebugMoveStep_Log(self.0, trace,
                    c"CheckBottom: corner (x=%d,y=%d) %s (mid=%.1f corner_z=%.1f)".as_ptr(),
                    x, y, why.as_ptr(), mid as f64, trace.endpos[2] as f64);
                SV_DebugMoveStep_DumpMovers(start.as_ptr());
            }
        }

        pub(super) fn blocked(self, trace: &Trace, swim: bool) {
            let fmt = if swim { c"swim monster left water (frac=%.2f)" } else { c"flier blocked (frac=%.2f)" };
            // SAFETY: Both formats consume one promoted double.
            unsafe { SV_DebugMoveStep_Log(self.0, trace, fmt.as_ptr(), trace.fraction as f64) };
        }

        pub(super) fn solid(self, trace: &Trace, motion: Point, foot: Point, retry: bool) {
            let [a, b, c] = motion.map(f64::from);
            let [x, y, z] = foot.map(f64::from);
            if retry {
                let why = if trace.allsolid != 0 { c"allsolid" } else { c"startsolid" };
                // SAFETY: One string and six promoted doubles.
                unsafe {
                    SV_DebugMoveStep_Log(self.0, trace,
                        c"step-down still %s after retry (move=%.0f %.0f %.0f) foot=%.0f %.0f %.0f".as_ptr(),
                        why.as_ptr(), a, b, c, x, y, z);
                }
            } else {
                // SAFETY: Six promoted doubles.
                unsafe {
                    SV_DebugMoveStep_Log(self.0, trace,
                        c"step-down trace allsolid (move=%.0f %.0f %.0f) foot=%.0f %.0f %.0f".as_ptr(),
                        a, b, c, x, y, z);
                }
            }
            // SAFETY: The foot vector is local and read synchronously.
            unsafe { SV_DebugMoveStep_DumpMovers(foot.as_ptr()) };
        }

        pub(super) fn ledge(self, trace: &Trace, motion: Point) {
            let [x, y, z] = motion.map(f64::from);
            // SAFETY: The format consumes three promoted doubles.
            unsafe {
                SV_DebugMoveStep_Log(self.0, trace,
                    c"walked off edge: no ground within 2*STEPSIZE down (move=%.0f %.0f %.0f)".as_ptr(), x, y, z);
            }
        }

        pub(super) fn unsupported(self, trace: &Trace) {
            // SAFETY: No conversions, and the trace remains live.
            unsafe { SV_DebugMoveStep_Log(self.0, trace, c"CheckBottom failed at landing pos (groundent above)".as_ptr()) };
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn floor(self) -> c_int {
            // SAFETY: Groundentity is a VM byte offset.
            unsafe { *v(self.0, self.layout().v_groundentity).cast::<c_int>() }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn set_floor(self, floor: c_int) {
            // SAFETY: Restore the saved VM offset to the same slot.
            unsafe { *v(self.0, self.layout().v_groundentity).cast::<c_int>() = floor };
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn foot_offset(self) -> f32 {
            // SAFETY: mins is a three-component entvar.
            unsafe { *v(self.0, self.layout().v_mins).add(2) }
        }
    }

    pub(super) fn debug_bottom(actor: Actor, mins: &Point, maxs: &Point, ok: c_int, why: &CStr) -> c_int {
        // SAFETY: Diagnostics consume these vectors and string synchronously.
        unsafe { SV_DebugMoveStep_Call(actor.0, mins.as_ptr(), maxs.as_ptr(), ok, why.as_ptr()) }
    }

    pub(super) fn random() -> c_int {
        // SAFETY: As in C, the server thread owns the rand sequence.
        unsafe { rand() }
    }

    pub(super) fn wrap(angle: f32) -> f32 {
        // SAFETY: Scalar-only engine math.
        unsafe { anglemod(angle) }
    }

    pub(super) fn trig(angle: f64) -> (f64, f64) {
        // SAFETY: Scalar libm calls with the engine's double ABI.
        unsafe { (cos(angle), sin(angle)) }
    }
}

use server::Actor;

/// `qboolean SV_CheckBottom (edict_t *ent)`.
///
/// # Safety
/// The server thread must supply a live, writable edict with its own
/// initialized bounds and an installed world, area tree and VM.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckBottom(ent: *mut u8) -> c_int {
    // SAFETY: The engine supplies the current slot and loaded world.
    let actor = unsafe { Actor::new(ent) };
    let f = actor.layout();
    let mut mins = [0.0f32; 3];
    let mut maxs = [0.0f32; 3];

    // The corner box is the entity's own bbox.  Hexen II's original carries
    // a commented-out block that would replace it with a world clip hull's
    // fixed box; it was live here for six months and is wrong (#278).  The
    // account is the comment on that block in sv_move_h2.c, and
    // engine/tests/sv_checkbottom_test.c fails if it comes back, here or there.
    // SAFETY: These three fields are vec3s in the current edict. Copy
    // before any trace, without retaining references into server storage.
    unsafe {
        let origin = v(ent, f.v_origin);
        for i in 0..3 {
            mins[i] = *origin.add(i) + *v(ent, f.v_mins).add(i);
        }
        for i in 0..3 {
            maxs[i] = *origin.add(i) + *v(ent, f.v_maxs).add(i);
        }
    }

    use server::debug_bottom as SV_DebugMoveStep_Call;
    if actor.corners_over_solid(&mins, &maxs) {
        return SV_DebugMoveStep_Call(actor, &mins, &maxs, 1, c"all corners over solid");
    }
    match steps::bottom(actor, mins, maxs) {
        steps::Support::NoMidpoint => {
            return SV_DebugMoveStep_Call(actor, &mins, &maxs, 0, c"midpoint has no ground");
        }
        steps::Support::Corner(off) => {
            let why = if off { c"a corner is off an edge" } else { c"a corner drops > STEPSIZE" };
            return SV_DebugMoveStep_Call(actor, &mins, &maxs, 0, why);
        }
        steps::Support::Ground => {}
    }
    SV_DebugMoveStep_Call(actor, &mins, &maxs, 1, c"traced, corners within STEPSIZE")
}

mod steps {
    #![forbid(unsafe_code)]

    use super::{Actor, Point, VmResult, DI_NODIR, M_PI, STEP_SIZE, c_int, cvt_c};
    use super::server::{random, trig, wrap};

    pub(super) enum Support {
        Ground,
        NoMidpoint,
        Corner(bool),
    }

    pub(super) fn bottom(actor: Actor, mins: Point, maxs: Point) -> Support {
        let down = |start: Point| {
            let mut stop = start;
            stop[2] -= 2.0 * STEP_SIZE;
            actor.trace_down(start, stop)
        };
        let center = |i: usize| ((mins[i] + maxs[i]) as f64 * 0.5) as f32;
        let start = [center(0), center(1), mins[2]];
        let trace = down(start);
        if trace.fraction == 1.0 {
            actor.no_midpoint(start);
            return Support::NoMidpoint;
        }
        let mid = trace.endpos[2];
        for x in 0..2 {
            for y in 0..2 {
                let start = [
                    if x != 0 { maxs[0] } else { mins[0] },
                    if y != 0 { maxs[1] } else { mins[1] },
                    mins[2],
                ];
                let trace = down(start);
                if trace.fraction == 1.0 || mid - trace.endpos[2] > STEP_SIZE {
                    actor.bad_corner(&trace, start, mid, x, y);
                    return Support::Corner(trace.fraction == 1.0);
                }
            }
        }
        Support::Ground
    }

    fn flight(actor: Actor, motion: Point, relink: bool, noenemy: bool, publish: bool) -> VmResult<c_int> {
        let f = actor.layout();
        let mut first = true;
        loop {
            let origin = actor.origin();
            let mut neworg = core::array::from_fn(|i| origin[i] + motion[i]);
            let enemy = if noenemy { None } else { actor.enemy() };
            if first {
                if let Some(enemy) = enemy {
                    // H2's flier test has already excluded FL_HUNTFACE.
                    let dz = origin[2] - enemy.origin()[2];
                    if dz > 40.0 {
                        neworg[2] -= 8.0;
                    } else if dz < 30.0 {
                        neworg[2] += 8.0;
                    }
                }
            }

            #[cfg(not(feature = "world_trace_hw"))]
            let flatten = actor.flags() & f.fl_swim != 0 && actor.empty(neworg);
            #[cfg(not(feature = "world_trace_hw"))]
            if flatten {
                neworg[2] = origin[2];
            }
            let trace = actor.sweep(origin, neworg);
            if publish {
                actor.publish(&trace);
            }
            #[cfg(not(feature = "world_trace_hw"))]
            if flatten && (trace.fraction < 1.0 || actor.empty(trace.endpos)) {
                actor.blocked(&trace, true);
                return Ok(0);
            }

            // A wholly solid sweep can still have its initial fraction 1.
            // Allow escaping a starting overlap, never moving through it.
            if trace.fraction == 1.0 && trace.allsolid == 0 {
                #[cfg(feature = "world_trace_hw")]
                if actor.flags() & f.fl_swim != 0 && actor.empty(trace.endpos) {
                    actor.blocked(&trace, true);
                    return Ok(0);
                }
                actor.set_origin(trace.endpos);
                if relink {
                    actor.link()?;
                }
                return Ok(1);
            }
            if !first || enemy.is_none() {
                actor.blocked(&trace, false);
                return Ok(0);
            }
            first = false;
        }
    }

    pub(super) fn try_step(actor: Actor, motion: Point, relink: bool, noenemy: bool, publish: bool) -> VmResult<c_int> {
        let f = actor.layout();
        let flags = actor.flags();
        let flier = flags & (f.fl_swim | f.fl_fly) != 0;
        #[cfg(not(feature = "world_trace_hw"))]
        let flier = flier && flags & (f.fl_huntface | f.fl_noz) == 0;
        if flier {
            return flight(actor, motion, relink, noenemy, publish);
        }

        // Push down from one step above the desired position.
        let oldorg = actor.origin();
        let desired: Point = core::array::from_fn(|i| oldorg[i] + motion[i]);
        let mut start = desired;
        start[2] += STEP_SIZE;
        let mut end = start;
        end[2] -= 2.0 * STEP_SIZE;
        let sweep = |start| {
            let trace = actor.sweep(start, end);
            if publish {
                actor.publish(&trace);
            }
            trace
        };
        let mut trace = sweep(start);
        if trace.allsolid != 0 {
            actor.solid(&trace, motion, start, false);
            return Ok(0);
        }
        if trace.startsolid != 0 {
            start[2] -= STEP_SIZE;
            trace = sweep(start);
            if trace.allsolid != 0 || trace.startsolid != 0 {
                actor.solid(&trace, motion, start, true);
                return Ok(0);
            }
        }
        if trace.fraction == 1.0 {
            if actor.flags() & f.fl_partialground != 0 {
                // The ground was pulled out. Fall, then clear onground
                // on the current occupant, not on a pre-touch snapshot.
                actor.set_origin(desired);
                if relink {
                    actor.link()?;
                }
                actor.set_flags(actor.flags() & !actor.layout().fl_onground);
                return Ok(1);
            }
            actor.ledge(&trace, motion);
            return Ok(0);
        }

        actor.set_origin(trace.endpos);
        if !actor.supported() {
            if actor.flags() & f.fl_partialground != 0 {
                if relink {
                    actor.link()?;
                }
                return Ok(1);
            }
            actor.unsupported(&trace);
            actor.set_origin(oldorg);
            return Ok(0);
        }
        let flags = actor.flags();
        if flags & f.fl_partialground != 0 {
            actor.set_flags(flags & !f.fl_partialground);
        }
        actor.land(&trace);
        if relink {
            actor.link()?;
        }
        Ok(1)
    }

    fn step_direction(actor: Actor, yaw: f32, dist: f32) -> VmResult<bool> {
        actor.turn(yaw);
        // The C rounds the angle to float before passing it to libm.
        let yaw = ((yaw as f64 * M_PI * 2.0) / 360.0) as f32;
        let (cos, sin) = trig(yaw as f64);
        let motion = [(cos * dist as f64) as f32, (sin * dist as f64) as f32, 0.0];
        let old = actor.origin();
        #[cfg(not(feature = "world_trace_hw"))]
        let publish = actor.flags() & actor.layout().fl_set_trace != 0;
        #[cfg(feature = "world_trace_hw")]
        let publish = false;
        let moved = try_step(actor, motion, false, false, publish)? != 0;
        if moved {
            let delta = actor.facing() - actor.ideal_yaw();
            if delta > 45.0 && delta < 315.0 {
                actor.set_origin(old); // not turned far enough
            }
        }
        actor.link()?;
        Ok(moved)
    }

    fn new_chase_dir(actor: Actor, enemy: Actor, dist: f32) -> VmResult<()> {
        // Preserve C's wrapping imul for an out-of-range ideal yaw.
        let olddir = wrap(cvt_c(actor.ideal_yaw() / 45.0).wrapping_mul(45) as f32);
        let turnaround = wrap(olddir - 180.0);
        let from = actor.origin();
        let to = enemy.origin();
        let deltax = to[0] - from[0];
        let deltay = to[1] - from[1];
        let mut x = if deltax > 10.0 { 0.0 } else if deltax < -10.0 { 180.0 } else { DI_NODIR };
        let mut y = if deltay < -10.0 { 270.0 } else if deltay > 10.0 { 90.0 } else { DI_NODIR };
        let step = |dir| step_direction(actor, dir, dist);
        if x != DI_NODIR && y != DI_NODIR {
            let direct = if x == 0.0 {
                if y == 90.0 { 45.0 } else { 315.0 }
            } else if y == 90.0 {
                135.0
            } else {
                215.0
            };
            if direct != turnaround && step(direct)? {
                return Ok(());
            }
        }
        if ((random() & 3) & 1) != 0 || cvt_c(deltay).wrapping_abs() > cvt_c(deltax).wrapping_abs() {
            core::mem::swap(&mut x, &mut y);
        }
        for dir in [x, y] {
            if dir != DI_NODIR && dir != turnaround && step(dir)? {
                return Ok(());
            }
        }
        if olddir != DI_NODIR && step(olddir)? {
            return Ok(());
        }
        let forward = random() & 1 != 0;
        for i in 0..8 {
            let dir = (if forward { i } else { 7 - i }) as f32 * 45.0;
            if dir != turnaround && step(dir)? {
                return Ok(());
            }
        }
        if turnaround != DI_NODIR && step(turnaround)? {
            return Ok(());
        }
        actor.set_ideal_yaw(olddir);
        if !actor.supported() {
            actor.set_flags(actor.flags() | actor.layout().fl_partialground);
        }
        Ok(())
    }

    pub(super) fn close_enough(actor: Actor, goal: Actor, dist: f32) -> bool {
        let (mins, maxs) = actor.bounds();
        let (lo, hi) = goal.bounds();
        for i in 0..3 {
            if lo[i] > maxs[i] + dist || hi[i] < mins[i] - dist {
                return false;
            }
        }
        true
    }

    pub(super) fn to_goal(actor: Actor, dist: f32) -> VmResult<()> {
        let f = actor.layout();
        let goal = actor.goal();
        #[cfg(not(feature = "world_trace_hw"))]
        actor.reset_plane();
        if actor.flags() & (f.fl_onground | f.fl_fly | f.fl_swim) == 0 {
            actor.result(0.0);
            return Ok(());
        }
        if actor.enemy().is_some() && close_enough(actor, goal, dist) {
            #[cfg(not(feature = "world_trace_hw"))]
            actor.result(0.0);
            return Ok(());
        }
        // Keep the two engines' distinct short-circuit and rand order.
        #[cfg(not(feature = "world_trace_hw"))]
        {
            let moved = step_direction(actor, actor.ideal_yaw(), dist)?;
            if !moved || (random() & 3) == 1 {
                new_chase_dir(actor, goal, dist)?;
            }
            actor.result(if moved { 1.0 } else { 0.0 });
        }
        #[cfg(feature = "world_trace_hw")]
        if (random() & 3) == 1 || !step_direction(actor, actor.ideal_yaw(), dist)? {
            new_chase_dir(actor, goal, dist)?;
        }
        Ok(())
    }
}

crate::vm_export!(SV_movestep, Move_TryStep, move_step(ent: *mut u8, move_: *mut f32, relink: c_int, noenemy: c_int, set_trace: c_int) -> c_int);

/// # Safety
/// `ent` must be an installed server slot with valid movement references
/// and `move_` a readable displacement vec3. Keep the world, edict arena
/// and VM installed through successful callbacks. Propagate link failures.
pub(crate) unsafe fn move_step(ent: *mut u8, move_: *mut f32, relink: c_int, noenemy: c_int, set_trace: c_int) -> VmResult<c_int> {
    // SAFETY: The caller supplies the current slot and three floats.
    let (actor, motion) = unsafe { (Actor::new(ent), *move_.cast::<Point>()) };
    steps::try_step(actor, motion, relink != 0, noenemy != 0, set_trace != 0)
}

crate::vm_export!(SV_MoveToGoal, Move_TryMoveToGoal, move_to_goal());

/// # Safety
/// Invoke as the movetogoal builtin on the server thread, with self,
/// parameter zero and the referenced edict slots installed. The world and
/// arena must remain live on successful returns from touch callbacks.
unsafe fn move_to_goal() -> VmResult<()> {
    // SAFETY: The VM supplies self as an edict byte offset and a float
    // argument. No borrow of either global survives a movement callback.
    let actor = unsafe { Actor::new(prog_to_edict(*World_GlobalSelf())) };
    let dist = unsafe { *pr_globals.add(OFS_PARM0) };
    steps::to_goal(actor, dist)
}
