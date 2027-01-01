// SPDX-License-Identifier: GPL-2.0-or-later
//
// Map setup from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_float, c_int};

use super::{q_snprintf, q_strlcpy, Cvar_Set, Cvar_SetValue};
use crate::cvar::game::{coop, skill};

/// H2 resolves coop before teardown; HW does so after world setup, just
/// before copying both game-mode cvars into the new VM.
///
/// # Safety
/// The server thread must own the registered game cvars and their callbacks.
pub(super) unsafe fn resolve_coop() {
    // SAFETY: the caller owns the live cvars; both setter strings are static.
    if unsafe { coop.integer } != 0 {
        // SAFETY: the setter receives two terminated constants.
        unsafe { Cvar_Set(c"deathmatch".as_ptr(), c"0".as_ptr()); }
    }
}

#[forbid(unsafe_code)]
fn clamp_skill(current_skill: &mut c_int, highest: c_int) {
    // EQUIVALENT: `< 1` only adds 0, which would be stored as 0 again.
    if *current_skill < 0 {
        *current_skill = 0;
    }
    if *current_skill > highest {
        *current_skill = highest;
    }
}

/// Publish the clamped latch before the cvar callback observes it.
///
/// # Safety
/// The server thread must own the writable latch and registered skill cvar.
pub(super) unsafe fn latch_skill(current_skill: *mut c_int, highest: c_int) {
    // SAFETY: the short latch borrow ends before invoking the setter.
    unsafe {
        *current_skill = skill.integer;
        clamp_skill(&mut *current_skill, highest);
        Cvar_SetValue(c"skill".as_ptr(), *current_skill as c_float);
    }
}

/// Keep the caller's pointer, not a snapshot: the server name is copied
/// twice, and the BSP path uses the original input, not its truncated copy.
pub(super) struct MapName {
    pub(super) server: *const c_char,
    pub(super) name: *mut c_char,
    pub(super) name_size: usize,
}

impl MapName {
    /// # Safety
    /// After reset, the caller's server and any non-null startspot must be
    /// readable C strings. Both server-owned arrays must have the given sizes.
    pub(super) unsafe fn before_progs(&self, startspot: *const c_char, spot: *mut c_char, spot_size: usize) {
        // SAFETY: use the live caller string and the map name's own bound.
        unsafe { q_strlcpy(self.name, self.server, self.name_size); }
        if !startspot.is_null() {
            // SAFETY: the caller supplies a readable spot and a separate array.
            unsafe { q_strlcpy(spot, startspot, spot_size); }
        }
    }

    /// # Safety
    /// The caller's server string and destination arrays must still be live
    /// after progs and edict setup. `time` is this map's writable clock.
    pub(super) unsafe fn before_world(&self, time: *mut f64, model: *mut c_char, model_size: usize) {
        // SAFETY: publish time before refreshing the name. The format takes
        // the original C string, with an independent bound for the BSP path.
        unsafe {
            *time = 1.0;
            q_strlcpy(self.name, self.server, self.name_size);
            q_snprintf(model, model_size, c"maps/%s.bsp".as_ptr(), self.server);
        }
    }
}
