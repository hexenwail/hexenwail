// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld user and console command field access.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each command module supplies its own target layout. Read the shared
// cursors and sv.edicts live, not from a cached snapshot.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_float, c_int};

use super::{facts, Cmd_Argv};
use crate::hw_client_state::CS_SPAWNED;
use crate::libc_ffi::atoi;
use crate::player_hw::{host_client, sv_player};
use crate::shared_consts::HW_MAX_CLIENTS;

// Address calculation alone does not promise a valid field.
pub(super) use crate::ptr_at as at;

/// # Safety
/// The command tokenizer must have an active argument list on this thread.
#[inline(always)]
pub(super) unsafe fn arg_int(n: c_int) -> c_int {
    // SAFETY: Cmd_Argv supplies a terminated string even for a missing argument.
    unsafe { atoi(Cmd_Argv(n)) }
}

/// # Safety
/// `offset` names an initialized, aligned C int in the live object at `base`.
#[inline(always)]
pub(super) unsafe fn int_of(base: *mut u8, offset: usize) -> c_int {
    // SAFETY: the caller supplies the matching target offset and object.
    unsafe { *at::<c_int>(base, offset) }
}

/// # Safety
/// Read on the server thread only. Reacquire after callbacks can switch clients.
#[inline(always)]
pub(super) unsafe fn host() -> *mut u8 {
    // SAFETY: only the server thread accesses this cursor.
    unsafe { host_client }
}

/// # Safety
/// Read on the server thread only. Reacquire after callbacks can switch players.
#[inline(always)]
pub(super) unsafe fn player() -> *mut u8 {
    // SAFETY: only the server thread accesses this cursor.
    unsafe { sv_player }
}

#[inline(always)]
pub(super) fn client(i: c_int) -> *mut u8 {
    let f = facts();
    crate::hw_client_at(f.clients, f.client_size, i as usize)
}

/// # Safety
/// `cl` is a live client slot on the server thread.
#[inline(always)]
pub(super) unsafe fn is_spectator(cl: *mut u8) -> bool {
    // SAFETY: spectator is a target-provided client_t int.
    unsafe { int_of(cl, facts().spectator) != 0 }
}

/// Visit spawned clients in slot order, testing each state after the previous
/// visit's callbacks. The index is the original slot, not a recipient count.
///
/// # Safety
/// The server thread must own the initialized client array throughout the walk.
pub(super) unsafe fn for_each_spawned(mut visit: impl FnMut(c_int, *mut u8)) {
    let f = facts();
    for i in 0..HW_MAX_CLIENTS as c_int {
        let cl = client(i);
        // SAFETY: i selects a complete client_t with an initialized state.
        if unsafe { int_of(cl, f.state_off) } == CS_SPAWNED {
            visit(i, cl);
        }
    }
}

/// # Safety
/// `cl` must point to a live client_t with an initialized edict pointer.
#[inline(always)]
pub(super) unsafe fn edict_of(cl: *mut u8) -> *mut u8 {
    // SAFETY: this target supplies the pointer field's offset in client_t.
    unsafe { *at::<*mut u8>(cl, facts().edict) }
}

/// # Safety
/// The server thread owns the selection globals and `cl` is a live client
/// with an initialized edict pointer.
#[inline(always)]
pub(super) unsafe fn select_client(cl: *mut u8) {
    // SAFETY: install both globals without an intervening callback.
    unsafe {
        host_client = cl;
        sv_player = edict_of(cl);
    }
}

/// # Safety
/// The server owns the mode and current QC global bindings.
#[inline(always)]
pub(super) unsafe fn progs_have_siege() -> bool {
    let f = facts();
    // SAFETY: the server owns the mode and the live binding slot.
    unsafe { crate::hw_score::siege(f.dm_siege, f.g_def_losses) }
}

/// Set up a command callback for the supplied edict, not necessarily sv_player.
///
/// # Safety
/// On the server thread, `edict` belongs to the current level and the
/// program has writable time and self bindings.
#[inline(always)]
pub(super) unsafe fn set_qc_context(edict: *mut u8) {
    let f = facts();
    // SAFETY: resolve the live bindings and edict base anew for each call.
    unsafe {
        **f.g_time = *f.time as c_float;
        **f.g_self = crate::edict_offset(*f.edicts, edict);
    }
}
