// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld user and console command field access.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each command module supplies its own target layout. Read host_client,
// sv_player and sv.edicts through their live pointers, not a cached snapshot.

use core::ffi::c_int;

use super::facts;

#[inline(always)]
pub(super) unsafe fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.wrapping_add(offset).cast::<T>()
}

#[inline(always)]
pub(super) unsafe fn int_of(base: *mut u8, offset: usize) -> c_int {
    *at::<c_int>(base, offset)
}

#[inline(always)]
pub(super) unsafe fn host() -> *mut u8 {
    *facts().host_client
}

#[inline(always)]
pub(super) unsafe fn player() -> *mut u8 {
    *facts().sv_player
}

#[inline(always)]
pub(super) unsafe fn client(i: c_int) -> *mut u8 {
    let f = facts();
    f.clients.wrapping_add(i as usize * f.client_size)
}

#[inline(always)]
pub(super) unsafe fn edict_of(cl: *mut u8) -> *mut u8 {
    *at::<*mut u8>(cl, facts().edict)
}

/// EDICT_TO_PROG: the byte offset from sv.edicts, as the C's int.
#[inline(always)]
pub(super) unsafe fn edict_to_prog(e: *mut u8) -> c_int {
    (e as isize).wrapping_sub(*facts().edicts as isize) as c_int
}
