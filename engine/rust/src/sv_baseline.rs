// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entity baselines from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;

use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord, MSG_WriteShort};
use crate::sizebuf::SizeBufC;

use crate::c_cast::cvt_c;
use crate::sv_appearance::{light_byte, percent_byte};

/// World and player baselines exist even without a model. Only players
/// get a nonzero colormap, which also selects the host's player model.
#[cfg(any(feature = "sv_main_connect", feature = "sv_spawn_hw"))]
pub(super) fn colormap(number: c_int, max_clients: c_int, model: impl FnOnce() -> f32) -> Option<c_int> {
    if number > max_clients && model() == 0.0 {
        return None;
    }
    Some(if number <= max_clients { number } else { 0 })
}

// HW keeps full ints until the write; H2 narrows them when storing the
// baseline. HW also reads appearance only after model resolution succeeds.
pub(super) fn frame_skin(frame: f32, skin: f32) -> [c_int; 2] {
    [cvt_c(frame), cvt_c(skin)]
}

pub(super) fn appearance(scale: f32, flags: f32, light: f32) -> [c_int; 3] {
    [percent_byte(scale), cvt_c(flags), light_byte(light)]
}

/// Read back the stored fields after the host reserves or flushes signon space.
///
/// # Safety
/// `msg` must be an initialized, writable signon buffer. `origin` and `angles`
/// must each point to three readable floats throughout all writes, including
/// `write_angle`, which must preserve the buffer and edict allocation.
#[cfg(any(feature = "sv_main_connect", feature = "sv_spawn_hw"))]
pub(super) unsafe fn write(
    msg: *mut SizeBufC,
    number: c_int,
    model: c_int,
    fields: [c_int; 6],
    origin: *const f32,
    angles: *const f32,
    write_angle: impl Fn(f32),
) {
    // SAFETY: The caller supplies the live signon buffer and both vectors.
    unsafe {
        MSG_WriteByte(msg, crate::svc_ops::SVC_SPAWNBASELINE);
        MSG_WriteShort(msg, number);
        write_payload(msg, model, fields, origin, angles, write_angle);
    }
}

/// Baselines and static entities share everything after their distinct headers.
/// Keep each field a separate write: a sizebuf can overflow between fields.
///
/// # Safety
/// `msg` must be writable and separate from the two readable three-float
/// vectors. All three must stay live through each `write_angle` call.
pub(super) unsafe fn write_payload(
    msg: *mut SizeBufC,
    model: c_int,
    fields: [c_int; 6],
    origin: *const f32,
    angles: *const f32,
    write_angle: impl Fn(f32),
) {
    // SAFETY: The caller supplies the live signon buffer.
    unsafe { MSG_WriteShort(msg, model) };
    for value in fields {
        // SAFETY: Same signon buffer; each field is one protocol byte.
        unsafe { MSG_WriteByte(msg, value) };
    }
    for i in 0..3 {
        // SAFETY: Both vec3s outlive these writes. Read each component at
        // its turn without holding a borrow across the host angle writer.
        unsafe { MSG_WriteCoord(msg, *origin.add(i)) };
        // SAFETY: i is still within the three stored angles.
        write_angle(unsafe { *angles.add(i) });
    }
}
