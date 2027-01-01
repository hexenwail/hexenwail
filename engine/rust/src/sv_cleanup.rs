// SPDX-License-Identifier: GPL-2.0-or-later
// SV_CleanupEnts from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;
use crate::libc_ffi::pr_edict_size;
use crate::ptr_at;
use crate::world_consts::EF_MUZZLEFLASH;

/// Skip the world, but visit every other slot, including free edicts.
/// The VM controls the byte stride. Only HW has a one-frame weapon sound.
///
/// # Safety
/// The server thread owns `count` edicts at the live `pr_edict_size` stride.
/// The byte offsets name aligned, writable float fields in every slot;
/// effects must be initialized, including in free slots.
pub(crate) unsafe fn clear_transients(
    edicts: *mut u8,
    count: i32,
    effects_offset: usize,
    wpn_sound_offset: Option<usize>,
) {
    // SAFETY: The live VM fixes the stride for this entire pass.
    let stride = unsafe { pr_edict_size as usize };
    for i in 1..count {
        let ent = edicts.wrapping_add(i as usize * stride);
        let effects = ptr_at::<f32>(ent, effects_offset);
        // SAFETY: The slot is in the arena and its effects field is initialized.
        unsafe { *effects = (cvt_c(*effects) & !EF_MUZZLEFLASH) as f32 };
        if let Some(offset) = wpn_sound_offset {
            // SAFETY: Only HW supplies this writable field in the same slot.
            unsafe { *ptr_at::<f32>(ent, offset) = 0.0 };
        }
    }
}
