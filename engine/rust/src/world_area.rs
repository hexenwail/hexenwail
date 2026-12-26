// SPDX-License-Identifier: GPL-2.0-or-later
//
// The area tree shared by world linking, swept traces and HexenWorld replay.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;

use crate::link_ops::LinkC;
use crate::world_hull::facts;

// h2shared/world.h; checked by world_link's ABI probes.
pub(crate) const AREA_NODES: usize = 32;

#[repr(C)]
pub(crate) struct AreaNode {
    pub axis: c_int,
    pub dist: f32,
    pub children: [*mut AreaNode; 2],
    pub trigger_edicts: LinkC,
    pub solid_edicts: LinkC,
}

extern "C" {
    static mut sv_areanodes: [AreaNode; AREA_NODES];
}

#[inline(always)]
pub(crate) unsafe fn areanodes() -> *mut AreaNode {
    (&raw mut sv_areanodes).cast::<AreaNode>()
}

/// `EDICT_FROM_AREA(l)`: the edict whose `area` member `l` is.
#[inline(always)]
pub(crate) unsafe fn edict_from_area(l: *mut LinkC) -> *mut u8 {
    l.cast::<u8>().wrapping_sub(facts().edict_area)
}
