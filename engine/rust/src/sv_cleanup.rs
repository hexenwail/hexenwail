// SPDX-License-Identifier: GPL-2.0-or-later
// SV_CleanupEnts from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;

/// Skip the world, but visit every other slot, including free edicts.
/// The VM controls the byte stride. Only HW has a one-frame weapon sound.
///
/// # Safety
/// `edicts` covers `count` slots of `stride` bytes at the active VM layout.
/// `fields` must return aligned, exclusively writable pointers to initialized
/// effects and (if present) sound in that slot, without relocating the arena.
pub(crate) unsafe fn clear_transients<T>(
    edicts: *mut T,
    count: i32,
    stride: usize,
    muzzleflash: i32,
    fields: impl Fn(*mut T) -> (*mut f32, Option<*mut f32>),
) {
    for i in 1..count {
        // SAFETY: The loop visits only allocated, non-world slots.
        let (effects, sound) = fields(unsafe { edicts.byte_add(i as usize * stride) });
        // SAFETY: The projection selects this slot's live float fields.
        unsafe { *effects = (cvt_c(*effects) & !muzzleflash) as f32 };
        if let Some(sound) = sound {
            // SAFETY: A present sound pointer has the same write guarantee.
            unsafe { *sound = 0.0 };
        }
    }
}
