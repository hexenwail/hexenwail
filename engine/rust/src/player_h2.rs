// SPDX-License-Identifier: GPL-2.0-or-later
// Player state shared by the Hexen II input and movement paths (sv_user.c).
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::edict_h2::Edict;

#[no_mangle]
pub static mut sv_player: *mut Edict = core::ptr::null_mut();

#[cfg(any(feature = "h2ded_target", all(feature = "engine_storage", feature = "sv_main_init")))]
pub use crate::cvar::roll::{cl_rollangle, cl_rollspeed};

// Standalone H2 client replays provide the view cvars in C.
#[cfg(not(any(feature = "h2ded_target", all(feature = "engine_storage", feature = "sv_main_init"))))]
extern "C" {
    pub static mut cl_rollspeed: crate::cvar::CvarC;
    pub static mut cl_rollangle: crate::cvar::CvarC;
}
