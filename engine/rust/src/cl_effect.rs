// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Persistent renderer entities from hexen2/cl_effect.c. A single effect can
// own several slots, so this is independent of the client's active effects.

type Slots = [u32; 8];

// Choose the lowest unused index, not the most recently released one. Only
// occupied bits need to travel with a rewind; the count was redundant.
fn reserve(used: &mut Slots) -> Option<usize> {
    for (i, word) in used.iter_mut().enumerate() {
        if *word != u32::MAX {
            let bit = word.trailing_ones();
            *word |= 1 << bit;
            return Some(i * 32 + bit as usize);
        }
    }
    None
}

fn release(used: &mut Slots, index: i32) {
    // Some effects have optional children or fail partway through creation.
    if let Some(word) = used.get_mut(index as usize / 32) {
        *word &= !(1 << (index & 31));
    }
}

#[cfg(feature = "engine_storage")]
mod live {
    use super::*;
    use crate::cl_storage::{cl, cl_numvisedicts, cl_visedicts, RenderEntity};
    use core::{mem::zeroed, ptr};

    #[no_mangle]
    static mut EffectEntities: [RenderEntity; 256] = unsafe { zeroed() };
    #[no_mangle]
    static mut cl_effect_used: Slots = [0; 8];

    #[no_mangle]
    pub unsafe extern "C" fn CL_ClearEffects() {
        ptr::write_bytes(&raw mut cl.effects, 0, 1);
        cl.active_effects = [0; 8];
        cl_effect_used = [0; 8];
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_NewEffectEntity(colormap: *mut u8) -> i32 {
        if cl_numvisedicts as usize == (&*(&raw const cl_visedicts)).len() {
            return -1;
        }
        let Some(i) = reserve(&mut *(&raw mut cl_effect_used)) else {
            return -1;
        };
        let e = &raw mut EffectEntities[i];
        ptr::write_bytes(e, 0, 1);
        (*e).colormap = colormap;
        i as i32
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_FreeEffectEntity(index: i32) {
        release(&mut *(&raw mut cl_effect_used), index);
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_LinkEffectEntity(entity: *mut RenderEntity) {
        if let Some(slot) = (&mut *(&raw mut cl_visedicts)).get_mut(cl_numvisedicts as usize) {
            *slot = entity;
            cl_numvisedicts += 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn effect_slot_reuse_and_rewind() {
        let mut used = [0; 8];
        for i in 0..256 {
            assert_eq!(reserve(&mut used), Some(i));
        }
        release(&mut used, -1);
        release(&mut used, 256);
        assert_eq!(reserve(&mut used), None);
        for i in [32, 31, 255, 31] {
            release(&mut used, i);
        }
        let saved = used;
        for i in [31, 32, 255] {
            assert_eq!(reserve(&mut used), Some(i));
        }
        assert_eq!(reserve(&mut used), None);
        used = saved;
        assert_eq!(reserve(&mut used), Some(31));
        assert_eq!(reserve(&mut used), Some(32));
    }
}
