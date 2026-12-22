// SPDX-License-Identifier: GPL-2.0-or-later
//
// Common svc_start_effect fields from Hexen II and HexenWorld's sv_effect.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each server includes this module against its own EffectT field offsets.
// The caller selects the packet by its own CE_* numbers and owns delivery.
// Keep the individual MSG writes in order: even overflow in mid-vector is
// observable in the destination sizebuf.

use core::ffi::c_int;

use super::facts;
use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::SizeBufC;

pub(super) type Vec3 = [f32; 3];

#[inline(always)]
pub(super) unsafe fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.add(offset).cast::<T>()
}

#[inline(always)]
pub(super) unsafe fn vec3(e: *mut u8, offset: usize) -> Vec3 {
    *at::<Vec3>(e, offset)
}

pub(super) unsafe fn header(msg: *mut SizeBufC, opcode: c_int, idx: c_int, kind: c_int) {
    MSG_WriteByte(msg, opcode);
    MSG_WriteByte(msg, idx);
    MSG_WriteByte(msg, kind);
}

pub(super) unsafe fn coords(msg: *mut SizeBufC, v: Vec3) {
    for value in v {
        MSG_WriteCoord(msg, value);
    }
}

pub(super) unsafe fn floats(msg: *mut SizeBufC, v: Vec3) {
    for value in v {
        MSG_WriteFloat(msg, value);
    }
}

pub(super) unsafe fn rain(msg: *mut SizeBufC, e: *mut u8) {
    let f = facts();
    coords(msg, vec3(e, f.rain_min_org));
    coords(msg, vec3(e, f.rain_max_org));
    coords(msg, vec3(e, f.rain_e_size));
    coords(msg, vec3(e, f.rain_dir));
    MSG_WriteShort(msg, *at::<c_int>(e, f.rain_color));
    MSG_WriteShort(msg, *at::<c_int>(e, f.rain_count));
    MSG_WriteFloat(msg, *at::<f32>(e, f.rain_wait));
}

pub(super) unsafe fn fountain(msg: *mut SizeBufC, e: *mut u8, write_angle: impl Fn(f32)) {
    let f = facts();
    coords(msg, vec3(e, f.fountain_pos));
    for angle in vec3(e, f.fountain_angle) {
        write_angle(angle);
    }
    coords(msg, vec3(e, f.fountain_movedir));
    MSG_WriteShort(msg, *at::<c_int>(e, f.fountain_color));
    MSG_WriteByte(msg, *at::<c_int>(e, f.fountain_cnt));
}

pub(super) unsafe fn quake(msg: *mut SizeBufC, e: *mut u8) {
    let f = facts();
    coords(msg, vec3(e, f.quake_origin));
    MSG_WriteFloat(msg, *at::<f32>(e, f.quake_radius));
}

/// Teleporter bodies, smoke, missiles and HW tripmines all start this way.
pub(super) unsafe fn motion(msg: *mut SizeBufC, e: *mut u8, origin: usize, velocity: usize) {
    coords(msg, vec3(e, origin));
    floats(msg, vec3(e, velocity));
}

/// Only the H2 caller can append a frame after the frame length.
pub(super) unsafe fn smoke(msg: *mut SizeBufC, e: *mut u8) {
    let f = facts();
    motion(msg, e, f.smoke_origin, f.smoke_velocity);
    MSG_WriteFloat(msg, *at::<f32>(e, f.smoke_framelength));
}

/// CE_BONESHARD has this tail in H2, but not in HW.
pub(super) unsafe fn spinning_missile(msg: *mut SizeBufC, e: *mut u8) {
    let f = facts();
    motion(msg, e, f.missile_origin, f.missile_velocity);
    floats(msg, vec3(e, f.missile_angle));
    floats(msg, vec3(e, f.missile_avelocity));
}
