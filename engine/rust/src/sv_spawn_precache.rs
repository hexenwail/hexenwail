// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spawn precaching from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use super::{facts, Mod_ForName};

// Slot zero is a shared, non-null empty string, not the end of either list.
pub(super) unsafe fn seed(
    sounds: *mut *const c_char,
    names: *mut *const c_char,
    dummy: *const c_char,
    world_name: *const c_char,
) {
    *sounds = dummy;
    *names = dummy;
    *names.add(1) = world_name;
}

// Both servers publish the world pointer in slot 1, but at different stages
// of loading. Inline models start with "*1" in slot 2 on both.
pub(super) unsafe fn load_inline(
    names: *mut *const c_char,
    models: *mut *mut u8,
    localmodels: *const c_char,
    count: impl Fn() -> c_int,
) {
    let f = facts();
    let max_models = f.max_models as usize;
    let mut i: c_int = 1;
    while i < count() {
        let slot = 1 + i as usize;
        assert!(slot < max_models);
        let name = localmodels.add(i as usize * f.localmodel_size);
        *names.add(slot) = name;
        *models.add(slot) = Mod_ForName(name, 0);
        i += 1;
    }
}
