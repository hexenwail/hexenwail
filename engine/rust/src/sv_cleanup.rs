// SPDX-License-Identifier: GPL-2.0-or-later
// SV_CleanupEnts from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::c_cast::cvt_c;

/// Skip the world, but visit every other slot, including free edicts.
/// The VM controls the byte stride. Only HW has a one-frame weapon sound.
pub(crate) unsafe fn clear_transients<T>(
    edicts: *mut T,
    count: i32,
    stride: usize,
    muzzleflash: i32,
    fields: impl Fn(*mut T) -> (*mut f32, Option<*mut f32>),
) {
    for i in 1..count {
        let (effects, sound) = fields(edicts.byte_add(i as usize * stride));
        *effects = (cvt_c(*effects) & !muzzleflash) as f32;
        if let Some(sound) = sound {
            *sound = 0.0;
        }
    }
}
