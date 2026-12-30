// SPDX-License-Identifier: GPL-2.0-or-later
//
// Edict field access from Hexen II's sv_main.c and HexenWorld's sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each writer supplies its own facts(). Members are byte offsets from
// entvars_t, never absolute edict offsets or progs offsets in floats.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;

/// # Safety
/// `ent` is a live edict and `member` a byte offset within this target's
/// entvars. The caller must use the actual field type when dereferencing.
#[inline(always)]
pub(super) unsafe fn vp(ent: *mut u8, member: usize) -> *mut f32 {
    // SAFETY: the world layout and member describe the same edict allocation.
    unsafe { ent.add(super::facts().edict_v + member).cast::<f32>() }
}

/// # Safety
/// `vp`'s contract applies; the field is a readable, aligned float.
#[inline(always)]
pub(crate) unsafe fn vf(ent: *mut u8, member: usize) -> f32 {
    // SAFETY: the caller selected a live float field.
    unsafe { *vp(ent, member) }
}

/// # Safety
/// `vp`'s contract applies; the field is a readable, aligned C int.
#[inline(always)]
pub(super) unsafe fn vi(ent: *mut u8, member: usize) -> c_int {
    // SAFETY: cast the address back to its actual field type before reading.
    unsafe { *vp(ent, member).cast::<c_int>() }
}
