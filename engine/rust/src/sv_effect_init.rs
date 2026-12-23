// SPDX-License-Identifier: GPL-2.0-or-later
//
// Common SV_ParseEffect setup from Hexen II and HexenWorld's sv_effect.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each server supplies its own QuakeC parameter offsets and expiry arithmetic.
// It selects the effect, then publishes the type and return value only after
// the parameters have been accepted.

use core::ffi::{c_double, c_float, c_int};
use core::ptr;

use super::wire::{at, Vec3};
use super::{expire_in, facts, parm, slot};
use crate::c_cast::cvt_c;

/// Returned to sv_effect_target.h, never delivered from a Rust effect frame.
#[must_use]
#[repr(C)]
pub enum EffectStatus {
    Ok,
    Full,
    BadParse,
    BadSend,
    BadMulti,
}

/// HW multieffects write the index to the message before clearing the slot.
pub(super) unsafe fn free_slot(kind: usize, expire_time: usize) -> Option<c_int> {
    let f = facts();
    for idx in 0..f.max_effects {
        let e = slot(idx);
        let expire = *at::<c_float>(e, expire_time);
        if *at::<c_int>(e, kind) == 0 || (expire != 0.0 && expire as c_double <= *f.time) {
            return Some(idx);
        }
    }
    None
}

pub(super) unsafe fn start(kind: usize, expire_time: usize) -> Option<(c_int, *mut u8)> {
    let idx = free_slot(kind, expire_time)?;
    let e = slot(idx);
    ptr::write_bytes(e, 0, facts().effect_size);
    Some((idx, e))
}

#[inline(always)]
pub(super) unsafe fn copy_parm_vec(n: usize, e: *mut u8, member: usize) {
    *at::<Vec3>(e, member) = *parm(n).cast::<Vec3>();
}

pub(super) unsafe fn rain(e: *mut u8) {
    let f = facts();
    copy_parm_vec(1, e, f.rain_min_org);
    copy_parm_vec(2, e, f.rain_max_org);
    copy_parm_vec(3, e, f.rain_e_size);
    copy_parm_vec(4, e, f.rain_dir);
    *at::<c_int>(e, f.rain_color) = cvt_c(*parm(5));
    *at::<c_int>(e, f.rain_count) = cvt_c(*parm(6));
    *at::<c_float>(e, f.rain_wait) = *parm(7);
    *at::<c_float>(e, f.rain_next_time) = 0.0;
}

pub(super) unsafe fn fountain(e: *mut u8) {
    let f = facts();
    copy_parm_vec(1, e, f.fountain_pos);
    copy_parm_vec(2, e, f.fountain_angle);
    copy_parm_vec(3, e, f.fountain_movedir);
    *at::<c_int>(e, f.fountain_color) = cvt_c(*parm(4));
    *at::<c_int>(e, f.fountain_cnt) = cvt_c(*parm(5));
}

pub(super) unsafe fn quake(e: *mut u8) {
    let f = facts();
    copy_parm_vec(1, e, f.quake_origin);
    *at::<c_float>(e, f.quake_radius) = *parm(2);
}

pub(super) unsafe fn motion(e: *mut u8, origin: usize, velocity: usize) {
    copy_parm_vec(1, e, origin);
    copy_parm_vec(2, e, velocity);
}

pub(super) unsafe fn smoke(e: *mut u8) {
    let f = facts();
    motion(e, f.smoke_origin, f.smoke_velocity);
    *at::<c_float>(e, f.smoke_framelength) = *parm(3);
    // The frame is already zero from start().
    expire_in(e, 1.0);
}

pub(super) unsafe fn smoke_mp(e: *mut u8) {
    let f = facts();
    motion(e, f.smoke_origin, f.smoke_velocity);
    *at::<c_float>(e, f.smoke_framelength) = 0.05;
    *at::<c_float>(e, f.smoke_frame) = *parm(3);
    expire_in(e, 1.0);
}

pub(super) unsafe fn puff(e: *mut u8, origin: usize) {
    copy_parm_vec(1, e, origin);
    expire_in(e, 1.0);
}

pub(super) unsafe fn body(e: *mut u8, origin: usize, velocity: usize, skin: usize) {
    motion(e, origin, velocity);
    *at::<c_float>(e, skin) = *parm(3);
    expire_in(e, 1.0);
}

pub(super) unsafe fn spinning_missile(e: *mut u8) {
    let f = facts();
    motion(e, f.missile_origin, f.missile_velocity);
    copy_parm_vec(3, e, f.missile_angle);
    // Stock spin is the velocity (PARM2), not PARM4 (#1201).
    copy_parm_vec(2, e, f.missile_avelocity);
    expire_in(e, 10.0);
}
