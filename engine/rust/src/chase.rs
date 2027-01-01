// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hexen II chase camera.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::Cmd_AddCommand;
use crate::cvar::{CvarC, Cvar_RegisterVariable, Cvar_Set};
use crate::mathlib::Vec3;
use crate::movement::{advance, basis};
use crate::vector::{dot, squared};
use crate::world_trace::{Hull, Trace, DIST_EPSILON, SV_RecursiveHullCheck};

extern "C" {
    fn atan(x: f64) -> f64;
}

static mut BACK: CvarC = CvarC::new(c"chase_back", c"100", 0);
static mut UP: CvarC = CvarC::new(c"chase_up", c"16", 0);
static mut RIGHT: CvarC = CvarC::new(c"chase_right", c"0", 0);
#[no_mangle]
pub static mut chase_active: CvarC = CvarC::new(c"chase_active", c"0", 0);

// One peek owns the mode, not one per binding. A press while already in
// third person must not let the release turn off a toggled camera.
static mut HELD: bool = false;

/// # Safety
/// Called by the client command dispatcher with the chase cvar registered.
unsafe extern "C" fn down() {
    // SAFETY: The command thread owns the cvar and peek latch.
    if unsafe { chase_active.integer == 0 } {
        // SAFETY: Commit the latch before dispatching any cvar callback.
        unsafe { HELD = true };
        // SAFETY: Both strings have static storage, with no live cvar borrow.
        unsafe { Cvar_Set(chase_active.name, c"1".as_ptr()) };
    }
}

/// # Safety
/// Called by the client command dispatcher with the chase cvar registered.
unsafe extern "C" fn up() {
    // SAFETY: The command thread owns the peek latch.
    if unsafe { HELD } {
        // SAFETY: A reentrant command must see the release already consumed.
        unsafe { HELD = false };
        // SAFETY: Both strings have static storage, with no live cvar borrow.
        unsafe { Cvar_Set(chase_active.name, c"0".as_ptr()) };
    }
}

/// # Safety
/// Called by the client command dispatcher with the chase cvar registered.
unsafe extern "C" fn toggle() {
    // A deliberate toggle also cancels a stuck peek after losing focus.
    // SAFETY: The command thread owns both fields; release before Cvar_Set.
    let active = unsafe {
        HELD = false;
        chase_active.integer
    };
    let value = if active != 0 { c"0" } else { c"1" };
    // SAFETY: Both strings outlive the call and any nested command.
    unsafe { Cvar_Set(chase_active.name, value.as_ptr()) };
}

/// # Safety
/// Run once on the client thread after command and cvar initialization.
#[no_mangle]
pub unsafe extern "C" fn Chase_Init() {
    // SAFETY: Each cvar is a distinct, permanent registration record.
    unsafe {
        Cvar_RegisterVariable(&raw mut BACK);
        Cvar_RegisterVariable(&raw mut UP);
        Cvar_RegisterVariable(&raw mut RIGHT);
        Cvar_RegisterVariable(&raw mut chase_active);
    }
    // SAFETY: The command names and handlers live for the entire session.
    unsafe {
        Cmd_AddCommand(c"+chase".as_ptr(), Some(down));
        Cmd_AddCommand(c"-chase".as_ptr(), Some(up));
        Cmd_AddCommand(c"togglechase".as_ptr(), Some(toggle));
    }
}

/// # Safety
/// `world` must be the live immutable world hull, including its clipnodes
/// and all planes referenced by them.
unsafe fn trace(world: *mut Hull, mut start: Vec3, mut end: Vec3) -> Vec3 {
    // Unlike a movement sweep, a miss must leave endpos at the world origin.
    // SAFETY: Trace contains only numbers, arrays of numbers and a raw pointer.
    let mut hit: Trace = unsafe { core::mem::zeroed() };
    // SAFETY: The caller supplies the loaded hull. Both endpoints and the
    // initialized, exclusive result are separate locals for this query.
    unsafe {
        SV_RecursiveHullCheck(world, 0, 0.0, 1.0, start.as_mut_ptr(), end.as_mut_ptr(), &mut hit);
    }
    hit.endpos
}

// mathlib.h's VectorLengthFast uses Q_sqrt's unsigned exponent approximation.
#[forbid(unsafe_code)]
fn length_fast(v: Vec3) -> f32 {
    let bits = squared(v).to_bits().wrapping_sub(1 << 23);
    f32::from_bits((bits >> 1) + (1 << 29))
}

/// Move the rendered eye and return its new pitch. The player's aim, not the
/// renderer's bobbed view angles, determines the camera axes and sight line.
///
/// # Safety
/// The client thread must supply a loaded, immutable point hull with valid
/// clipnodes and planes for both traces. The angle and exclusive eye triples
/// must be live, mutually disjoint and separate from the hull and chase cvars.
#[no_mangle]
pub unsafe extern "C" fn Chase_Update(world: *mut Hull, angles: &Vec3, origin: &mut Vec3) -> f32 {
    // SAFETY: The client owns all three controls; no borrow crosses a trace.
    let offsets = unsafe { [BACK.value, RIGHT.value, UP.value] };
    let start = *origin;
    let (eye, pitch) = camera(start, *angles, offsets, |end| {
        // SAFETY: The world stays loaded and immutable across both queries.
        unsafe { trace(world, start, end) }
    });
    *origin = eye;
    pitch
}

fn arctangent(slope: f64) -> f64 {
    // SAFETY: libm accepts any double, including infinities and NaNs.
    unsafe { atan(slope) }
}

#[forbid(unsafe_code)]
fn camera(
    origin: Vec3, angles: Vec3, [back, side, up]: Vec3, trace: impl Fn(Vec3) -> Vec3,
) -> (Vec3, f32) {
    let (forward, right, _) = basis(angles);
    let dest = [
        origin[0] - forward[0] * back - right[0] * side,
        origin[1] - forward[1] * back - right[1] * side,
        origin[2] + up,
    ];

    let end = advance(origin, 4096.0, forward);
    let target = trace(end);
    let delta = core::array::from_fn(|i| target[i] - origin[i]);
    let mut distance = dot(delta, forward);
    if distance < 1.0 {
        distance = 1.0;
    }
    let pitch = -arctangent((delta[2] / distance) as f64) / core::f64::consts::PI * 180.0;

    let stop = trace(dest);
    let eye = if length_fast(stop).abs() >= DIST_EPSILON as f32 {
        advance(stop, 8.0, forward)
    } else {
        dest
    };
    (eye, pitch as f32)
}
