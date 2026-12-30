// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spawn precaching from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use super::Mod_ForName;

/// Slot zero is a shared, non-null empty string, not the end of either list.
///
/// # Safety
/// Supply the writable first sound slot and first two model slots. The
/// strings must remain valid as long as these precaches are published.
pub(super) unsafe fn seed(
    sounds: *mut *const c_char,
    names: *mut *const c_char,
    dummy: *const c_char,
    world_name: *const c_char,
) {
    // SAFETY: the caller reserves both slot-zero entries.
    unsafe {
        *sounds = dummy;
        *names = dummy;
    }
    // SAFETY: the model list also has a world slot.
    unsafe { *names.add(1) = world_name };
}

// Re-read the world count after each load; a host callback can change it.
#[forbid(unsafe_code)]
fn inline_slots(max_models: usize, count: impl Fn() -> c_int, load: impl Fn(usize, usize)) {
    let mut i: c_int = 1;
    while i < count() {
        let slot = 1 + i as usize;
        assert!(slot < max_models);
        load(i as usize, slot);
        i += 1;
    }
}

/// Both servers publish the world pointer in slot 1, but at different stages
/// of loading. Inline models start with "*1" in slot 2 on both.
///
/// # Safety
/// Both arrays must have `max_models` writable slots throughout loading.
/// `local_name` must supply stable C strings for indices below that bound.
pub(super) unsafe fn load_inline(
    names: *mut *const c_char,
    models: *mut *mut u8,
    max_models: usize,
    local_name: impl Fn(usize) -> *const c_char,
    count: impl Fn() -> c_int,
) {
    inline_slots(max_models, count, |i, slot| {
        let name = local_name(i);
        // SAFETY: inline_slots checked both indices. Publish the stable name
        // first and keep no array borrow across the loader.
        unsafe { *names.add(slot) = name };
        // SAFETY: the caller guarantees both the C string and slot survive the call.
        unsafe { *models.add(slot) = Mod_ForName(name, 0); }
    });
}
