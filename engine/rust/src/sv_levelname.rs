// SPDX-License-Identifier: GPL-2.0-or-later
//
// World titles from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use super::{Host_GetString, PR_GetString};
use crate::c_cast::cvt_c;

// A valid message is one-based in strings.txt. Don't touch the count for
// a nonpositive message or read the fallback field for a valid title.
#[forbid(unsafe_code)]
fn title(message: f32, count: impl FnOnce() -> c_int) -> Option<c_int> {
    let idx = cvt_c(message);
    (idx > 0 && idx <= count()).then_some(idx)
}

/// # Safety
/// Run on the host thread with live string tables. `count` must report the
/// host table's size and `netname` must supply a valid VM string index.
pub(super) unsafe fn resolve(
    message: f32,
    count: impl FnOnce() -> c_int,
    netname: impl FnOnce() -> c_int,
) -> *const c_char {
    if let Some(idx) = title(message, count) {
        // SAFETY: The one-based index was checked against the live table.
        return unsafe { Host_GetString(idx - 1) };
    }
    let fallback = netname();
    // SAFETY: The world supplies a VM string index, not a host table index.
    unsafe { PR_GetString(fallback) }
}
