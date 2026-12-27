// SPDX-License-Identifier: GPL-2.0-or-later
//
// SV_SpawnServer's edict setup, shared by Hexen II (sv_main.c) and
// HexenWorld (sv_init.c). The world uses the same QuakeC values in both.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{EDICT_NUM, PR_SetEngineString};
use core::ffi::{c_char, c_float, c_int};

/// Reserve world, player and temporary slots before looking up any edict.
/// H2 reads the live client limit and array; HW has a fixed set of slots.
pub(super) unsafe fn reserve_clients(
    num_edicts: *mut c_int,
    temp_edicts: c_int,
    maxclients: impl Fn() -> c_int,
    assign: impl Fn(c_int, *mut u8),
) {
    *num_edicts = maxclients().wrapping_add(1).wrapping_add(temp_edicts);
    let mut i = 0;
    while i < maxclients() {
        let ent = EDICT_NUM(i + 1);
        assign(i, ent);
        i += 1;
    }
}

/// Only the caller knows the target's edict layout and whether to clear VM extensions.
pub(super) unsafe fn init_world(
    free: *mut c_int,
    model: *mut c_int,
    modelindex: *mut c_float,
    solid: *mut c_float,
    movetype: *mut c_float,
    model_name: *const c_char,
) {
    const SOLID_BSP: c_float = 4.0;
    const MOVETYPE_PUSH: c_float = 7.0;
    *free = 0;
    *model = PR_SetEngineString(model_name);
    *modelindex = 1.0;
    *solid = SOLID_BSP;
    *movetype = MOVETYPE_PUSH;
}
