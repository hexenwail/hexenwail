// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::msg_io::{write_angle, MSG_WriteByte, MSG_WriteFloat, MSG_WriteString};
use crate::sizebuf::SizeBufC;
use crate::svc_ops::{SVC_LIGHTSTYLE, SVC_SETANGLE, SVC_SIGNONNUM, SVC_TIME};
use core::ffi::c_char;

/// # Safety
/// The buffer must remain writable through both fields and the clock read.
pub(crate) unsafe fn write_time(msg: *mut SizeBufC, clock: impl FnOnce() -> f64) {
    // SAFETY: the opcode can trigger overflow handling. Sample the live
    // server clock afterwards, before reserving the float.
    unsafe {
        MSG_WriteByte(msg, SVC_TIME);
        MSG_WriteFloat(msg, clock() as f32);
    }
}

/// Write an absolute view using the host's selected codec. Signon overrides
/// the roll; live corrections read it from the player just like pitch and yaw.
///
/// # Safety
/// The message must stay writable and the player's angles readable through
/// the separate writes, including any overflow callbacks.
pub(crate) unsafe fn write_setangle(
    msg: *mut SizeBufC,
    angles: *const [f32; 3],
    roll_override: Option<f32>,
    wide: bool,
) {
    // SAFETY: each write can reenter the host. Read only the next component
    // from the live edict and retain no reference across a write.
    unsafe {
        MSG_WriteByte(msg, SVC_SETANGLE);
        write_angle(msg, (*angles)[0], wide);
        write_angle(msg, (*angles)[1], wide);
        write_angle(msg, roll_override.unwrap_or_else(|| (*angles)[2]), wide);
    }
}

/// # Safety
/// The reliable buffer must remain writable for both individual writes.
pub(crate) unsafe fn write_stage(msg: *mut SizeBufC, stage: i32) {
    // SAFETY: preserve the separate opcode and stage reservations.
    unsafe { crate::sv_stats::write_prefix(|| msg, SVC_SIGNONNUM, || stage) };
}

/// Send every slot, including unused styles. H2 keeps its selected message;
/// HW resolves the current client's channel separately for each field.
///
/// # Safety
/// Each `out` result must be writable for that message operation. `styles`
/// must cover `count` slots, each null or a live C string when sent.
pub(crate) unsafe fn lightstyles(
    out: impl Fn() -> *mut SizeBufC,
    styles: *const *const c_char,
    count: usize,
) {
    for i in 0..count {
        // SAFETY: read the bounded slot only after the two byte writes;
        // MSG_WriteString consumes a null pointer as an empty string.
        unsafe {
            crate::sv_stats::write_prefix(&out, SVC_LIGHTSTYLE, || i as i32);
            MSG_WriteString(out(), *styles.add(i));
        }
    }
}

/// game_defs.h: total secrets, total monsters, secrets found, monsters killed.
/// Only the long-stat opcode differs between H2 and HW.
///
/// # Safety
/// Each `out` result must be writable for its field, including across `read`
/// for the value. The VM bindings must be readable at that point.
#[cfg(any(
    feature = "sv_ucmd_hw",
    feature = "host_spawn_replay",
    all(feature = "engine_storage", feature = "sv_main_init")
))]
pub(crate) unsafe fn level_stats<T>(
    out: impl Fn() -> *mut SizeBufC,
    opcode: i32,
    globals: [T; 4],
    read: impl Fn(T) -> f32,
) {
    use crate::c_cast::cvt_c;
    const STAT_TOTALSECRETS: i32 = 11;
    for (index, global) in (STAT_TOTALSECRETS..).zip(globals) {
        // SAFETY: write_long resolves each field separately and defers the
        // VM read until the opcode and index are already on the stream.
        unsafe { crate::sv_stats::write_long(&out, opcode, index, || cvt_c(read(global))) };
    }
}
