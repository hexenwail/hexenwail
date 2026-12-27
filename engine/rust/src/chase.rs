// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hexen II chase camera.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::Cmd_AddCommand;
use crate::cvar::{CvarC, Cvar_RegisterVariable, Cvar_Set};
use crate::mathlib::Vec3;
use crate::movement::{advance, basis, dot};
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

unsafe extern "C" fn down() {
    if chase_active.integer == 0 {
        HELD = true;
        Cvar_Set(chase_active.name, c"1".as_ptr());
    }
}

unsafe extern "C" fn up() {
    if HELD {
        HELD = false;
        Cvar_Set(chase_active.name, c"0".as_ptr());
    }
}

unsafe extern "C" fn toggle() {
    // A deliberate toggle also cancels a stuck peek after losing focus.
    HELD = false;
    let value = if chase_active.integer != 0 { c"0" } else { c"1" };
    Cvar_Set(chase_active.name, value.as_ptr());
}

#[no_mangle]
pub unsafe extern "C" fn Chase_Init() {
    Cvar_RegisterVariable(&raw mut BACK);
    Cvar_RegisterVariable(&raw mut UP);
    Cvar_RegisterVariable(&raw mut RIGHT);
    Cvar_RegisterVariable(&raw mut chase_active);
    Cmd_AddCommand(c"+chase".as_ptr(), Some(down));
    Cmd_AddCommand(c"-chase".as_ptr(), Some(up));
    Cmd_AddCommand(c"togglechase".as_ptr(), Some(toggle));
}

unsafe fn trace(world: *mut Hull, start: &mut Vec3, mut end: Vec3) -> Vec3 {
    // Unlike a movement sweep, a miss must leave endpos at the world origin.
    let mut hit: Trace = core::mem::zeroed();
    SV_RecursiveHullCheck(world, 0, 0.0, 1.0, start.as_mut_ptr(), end.as_mut_ptr(), &mut hit);
    hit.endpos
}

// mathlib.h's VectorLengthFast uses Q_sqrt's unsigned exponent approximation.
fn length_fast(v: Vec3) -> f32 {
    let bits = dot(v, v).to_bits().wrapping_sub(1 << 23);
    f32::from_bits((bits >> 1) + (1 << 29))
}

/// Move the rendered eye and return its new pitch. The player's aim, not the
/// renderer's bobbed view angles, determines the camera axes and sight line.
#[no_mangle]
pub unsafe extern "C" fn Chase_Update(world: *mut Hull, angles: &Vec3, origin: &mut Vec3) -> f32 {
    let (forward, right, _) = basis(*angles);
    let dest = [
        origin[0] - forward[0] * BACK.value - right[0] * RIGHT.value,
        origin[1] - forward[1] * BACK.value - right[1] * RIGHT.value,
        origin[2] + UP.value,
    ];

    let end = advance(*origin, 4096.0, forward);
    let target = trace(world, origin, end);
    let delta = core::array::from_fn(|i| target[i] - origin[i]);
    let mut distance = dot(delta, forward);
    if distance < 1.0 {
        distance = 1.0;
    }
    let pitch = -atan((delta[2] / distance) as f64) / core::f64::consts::PI * 180.0;

    let stop = trace(world, origin, dest);
    *origin = if length_fast(stop).abs() >= DIST_EPSILON as f32 {
        advance(stop, 8.0, forward)
    } else {
        dest
    };
    pitch as f32
}
