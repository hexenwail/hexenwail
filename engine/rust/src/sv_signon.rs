// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;
use crate::msg_io::{MSG_WriteByte, MSG_WriteString};
use crate::sizebuf::SizeBufC;
use crate::svc_ops::SVC_LIGHTSTYLE;
use core::ffi::c_char;

/// Send every slot, including unused styles. H2 keeps its selected message;
/// HW resolves the current client's channel separately for each field.
///
/// # Safety
/// Each `out` result must be writable for that message operation. `styles`
/// must cover `count` slots, each null or a live C string when sent.
pub(crate) unsafe fn lightstyles(
    out: impl Fn() -> *mut SizeBufC,
    styles: *const *const c_char,
    count: i32,
) {
    for i in 0..count {
        // SAFETY: read the bounded slot only after the two byte writes;
        // MSG_WriteString consumes a null pointer as an empty string.
        unsafe {
            MSG_WriteByte(out(), SVC_LIGHTSTYLE);
            MSG_WriteByte(out(), i);
            MSG_WriteString(out(), *styles.add(i as usize));
        }
    }
}

/// game_defs.h: total secrets, total monsters, secrets found, monsters killed.
/// Only the long-stat opcode differs between H2 and HW.
///
/// # Safety
/// Each `out` result must be writable for its field, including across `read`
/// for the value. The VM bindings must be readable at that point.
pub(crate) unsafe fn level_stats<T>(
    out: impl Fn() -> *mut SizeBufC,
    opcode: i32,
    globals: [T; 4],
    read: impl Fn(T) -> f32,
) {
    const STAT_TOTALSECRETS: i32 = 11;
    for (index, global) in (STAT_TOTALSECRETS..).zip(globals) {
        // SAFETY: write_long resolves each field separately and defers the
        // VM read until the opcode and index are already on the stream.
        unsafe { crate::sv_stats::write_long(&out, opcode, index, || cvt_c(read(global))) };
    }
}
