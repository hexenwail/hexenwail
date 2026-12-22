// SPDX-License-Identifier: GPL-2.0-or-later
//
// Edict field access from Hexen II's sv_main.c and HexenWorld's sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each writer supplies its own facts(). Members are byte offsets from
// entvars_t, never absolute edict offsets or progs offsets in floats.

use core::ffi::c_int;

#[inline(always)]
pub(super) unsafe fn vp(ent: *mut u8, member: usize) -> *mut f32 {
    ent.add(super::facts().edict_v + member).cast::<f32>()
}

#[inline(always)]
pub(super) unsafe fn vf(ent: *mut u8, member: usize) -> f32 {
    *vp(ent, member)
}

#[inline(always)]
pub(super) unsafe fn vi(ent: *mut u8, member: usize) -> c_int {
    *vp(ent, member).cast::<c_int>()
}
