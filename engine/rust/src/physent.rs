// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld collision entities from engine/hexenworld/shared/pmove.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;

pub(crate) const MAX_PHYSENTS: usize = 64;

#[repr(C)]
pub(crate) struct Physent {
    pub(crate) origin: [f32; 3],
    pub(crate) model: *const u8,
    pub(crate) mins: [f32; 3],
    pub(crate) maxs: [f32; 3],
    pub(crate) angles: [f32; 3],
    pub(crate) info: c_int,
}
