// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound and model lookup from Hexen II's sv_main.c and HexenWorld's
// sv_send.c and sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};
use core::ops::Range;

use crate::libc_ffi::strcmp;

#[forbid(unsafe_code)]
fn find(slots: Range<c_int>, mut matches: impl FnMut(c_int) -> Option<bool>) -> Option<c_int> {
    for i in slots {
        if matches(i)? {
            return Some(i);
        }
    }
    None
}

/// First exact match before the first null slot. H2 skips sound slot zero;
/// HW searches it, even for an empty sample.
///
/// # Safety
/// `slots` must be a nonnegative range in `precache`, readable through the
/// first null or the end of the range. `name` and each non-null entry must
/// remain valid C strings throughout the search.
pub(super) unsafe fn lookup(
    name: *const c_char, precache: *const *const c_char, slots: Range<c_int>,
) -> Option<c_int> {
    find(slots, |i| {
        // SAFETY: find visits only the supplied slots and stops at a hole.
        let entry = unsafe { *precache.add(i as usize) };
        if entry.is_null() {
            return None;
        }
        // SAFETY: both names are live, terminated strings.
        Some(unsafe { strcmp(entry, name) == 0 })
    })
}

/// Null and empty names are valid requests for slot zero. Only an absent
/// nonempty name goes through the host's warning or fatal error path.
///
/// # Safety
/// Non-null names must be readable C strings. For nonempty input, `precache`
/// must be readable up to its first null or `max_models` entries, whichever
/// comes first. No other thread may mutate the list or strings during lookup.
#[cfg(any(feature = "sv_main_connect", feature = "sv_spawn_hw"))]
pub(super) unsafe fn model(
    name: *const c_char, precache: *const *const c_char, max_models: c_int,
) -> Option<c_int> {
    // SAFETY: only non-null names are inspected.
    if name.is_null() || unsafe { *name == 0 } {
        return Some(0);
    }
    // SAFETY: the name is live and the caller supplies the model table bound.
    unsafe { lookup(name, precache, 0..max_models) }
}
