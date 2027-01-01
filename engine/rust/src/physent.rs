// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld collision entities from engine/hexenworld/shared/pmove.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;
use crate::msg_io::UsercmdC;

use crate::Vec3;

pub(crate) const MAX_PHYSENTS: usize = 64;
pub(crate) const COLLISION_REACH: f32 = 256.0;

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Physent {
    pub(crate) origin: [f32; 3],
    pub(crate) model: *const u8,
    pub(crate) mins: [f32; 3],
    pub(crate) maxs: [f32; 3],
    pub(crate) angles: [f32; 3],
    pub(crate) info: c_int,
}

#[repr(C)]
pub(super) struct PlayerMoveState {
    pub(super) sequence: c_int,
    pub(super) origin: Vec3,
    pub(super) angles: Vec3,
    pub(super) velocity: Vec3,
    pub(super) oldbuttons: c_int,
    pub(super) waterjumptime: f32,
    pub(super) teleport_time: f32,
    pub(super) dead: c_int,
    pub(super) spectator: c_int,
    pub(super) hasted: f32,
    pub(super) movetype: c_int,
    pub(super) crouched: c_int,
    pub(super) numphysent: c_int,
    pub(super) physents: [Physent; MAX_PHYSENTS],
    pub(super) cmd: UsercmdC,
    pub(super) numtouch: c_int,
    pub(super) touchindex: [c_int; MAX_PHYSENTS],
}
