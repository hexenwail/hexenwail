// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld user and console command field access.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each command module supplies its own target layout. Read host_client,
// sv_player and sv.edicts through their live pointers, not a cached snapshot.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;

use super::facts;

// Address calculation alone does not promise a valid field.
#[inline(always)]
pub(super) fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.wrapping_add(offset).cast::<T>()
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
    // SAFETY: the immutable table points to the server's host_client slot.
    unsafe { *facts().host_client }
}

/// # Safety
/// Read on the server thread only. Reacquire after callbacks can switch players.
#[inline(always)]
pub(super) unsafe fn player() -> *mut u8 {
    // SAFETY: the immutable table points to the server's sv_player slot.
    unsafe { *facts().sv_player }
}

#[inline(always)]
pub(super) fn client(i: c_int) -> *mut u8 {
    let f = facts();
    f.clients.wrapping_add((i as usize).wrapping_mul(f.client_size))
}

/// # Safety
/// `cl` must point to a live client_t with an initialized edict pointer.
#[inline(always)]
pub(super) unsafe fn edict_of(cl: *mut u8) -> *mut u8 {
    // SAFETY: this target supplies the pointer field's offset in client_t.
    unsafe { *at::<*mut u8>(cl, facts().edict) }
}

/// EDICT_TO_PROG: the byte offset from sv.edicts, as the C's int.
///
/// # Safety
/// Run on the server thread with the current level's edict base installed.
#[inline(always)]
pub(super) unsafe fn edict_to_prog(e: *mut u8) -> c_int {
    // SAFETY: read the current sv.edicts slot, not an earlier level's base.
    let base = unsafe { *facts().edicts };
    (e as isize).wrapping_sub(base as isize) as c_int
}
