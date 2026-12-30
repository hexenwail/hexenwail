// SPDX-License-Identifier: GPL-2.0-or-later
//
// Model lookup from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use super::strcmp;

#[forbid(unsafe_code)]
fn find(empty: bool, mut entries: impl Iterator<Item = (c_int, bool)>) -> Option<c_int> {
    if empty {
        return Some(0);
    }
    entries.find_map(|(index, matches)| matches.then_some(index))
}

/// Null and empty names are valid requests for slot zero. Only an absent
/// nonempty name goes through the host's warning or fatal error path.
///
/// # Safety
/// Non-null names must be readable C strings. For nonempty input, `precache`
/// must be readable up to its first null or `max_models` entries, whichever
/// comes first. No other thread may mutate the list or strings during lookup.
pub(super) unsafe fn lookup(name: *const c_char, precache: *const *const c_char, max_models: c_int) -> Option<c_int> {
    // SAFETY: only non-null names are inspected. Empty requests never pull an entry.
    let empty = name.is_null() || unsafe { *name == 0 };
    find(empty, (0..max_models).map_while(|i| {
        // SAFETY: the range bounds i and map_while stops at the first null.
        let entry = unsafe { *precache.add(i as usize) };
        if entry.is_null() {
            return None;
        }
        // SAFETY: this closure runs only for nonempty input and live entries.
        Some((i, unsafe { strcmp(entry, name) == 0 }))
    }))
}
