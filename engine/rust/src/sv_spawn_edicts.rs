// SPDX-License-Identifier: GPL-2.0-or-later
//
// SV_SpawnServer's edict setup, shared by Hexen II (sv_main.c) and
// HexenWorld (sv_init.c). Each parent supplies its own C layout facts.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{facts, EDICT_NUM, PR_SetEngineString};
use core::ffi::{c_char, c_float, c_int};

/// Reserve world, player and temporary slots before looking up any edict.
/// H2 reads the live client limit and array; HW has a fixed set of slots.
pub(super) unsafe fn reserve_clients(
    num_edicts: *mut c_int,
    temp_edicts: c_int,
    maxclients: impl Fn() -> c_int,
    client: impl Fn(c_int) -> *mut u8,
    reset: impl Fn(*mut u8),
) {
    let f = facts();
    *num_edicts = maxclients().wrapping_add(1).wrapping_add(temp_edicts);
    let mut i = 0;
    while i < maxclients() {
        let ent = EDICT_NUM(i + 1);
        let cl = client(i);
        *cl.add(f.client_edict).cast::<*mut u8>() = ent;
        reset(cl);
        i += 1;
    }
}

/// H2's v_* offsets are relative to ent->v; HW's are relative to ent.
/// The caller passes the corresponding base, after any host-specific clear.
pub(super) unsafe fn init_world(free: *mut c_int, base: *mut u8, model_name: *const c_char) {
    let f = facts();
    *free = 0;
    *base.add(f.v_model).cast::<c_int>() = PR_SetEngineString(model_name);
    *base.add(f.v_modelindex).cast::<c_float>() = 1.0;
    *base.add(f.v_solid).cast::<c_float>() = f.solid_bsp as c_float;
    *base.add(f.v_movetype).cast::<c_float>() = f.movetype_push as c_float;
}
