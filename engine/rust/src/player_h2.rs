// SPDX-License-Identifier: GPL-2.0-or-later
// Player state shared by the Hexen II input and movement paths (sv_user.c).
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::{cvar::CvarC, edict_h2::Edict};

#[no_mangle]
pub static mut sv_player: *mut Edict = core::ptr::null_mut();

// Through server_t.time only; the rest of sv still belongs to the map host.
#[repr(C)]
pub struct Server {
    pub active: i32,
    pub paused: i32,
    pub loadgame: i32,
    pub time: f64,
}
extern "C" {
    pub static mut sv: Server;
}

#[cfg(not(feature = "h2ded_target"))]
extern "C" {
    pub static mut cl_rollspeed: CvarC;
    pub static mut cl_rollangle: CvarC;
}
#[cfg(feature = "h2ded_target")]
#[no_mangle]
pub static mut cl_rollspeed: CvarC = CvarC::new(c"cl_rollspeed", c"200", 0);
#[cfg(feature = "h2ded_target")]
#[no_mangle]
pub static mut cl_rollangle: CvarC = CvarC::new(c"cl_rollangle", c"2.0", 0);
