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
    use crate::server_client_h2::map::Effect;

    #[repr(C)]
    struct Fields {
        smoke: usize,
        flash: usize,
        teleporter: usize,
        missile: usize,
        chain: usize,
        star: usize,
        outer: usize,
        inner: usize,
        bolts: usize,
        bow: usize,
        count: usize,
        chunks: usize,
    }
    extern "C" {
        static cl_effect_fields: Fields;
    }

    // The client and server use the same EffectT storage. Only read the
    // fields belonging to the active union arm, by native compiler offsets.
    unsafe fn member<T>(effect: &Effect, offset: usize) -> &T {
        &*ptr::from_ref(effect).cast::<u8>().add(offset).cast::<T>()
    }

    unsafe fn missiles(effect: &Effect) -> &[i32] {
        let f = &cl_effect_fields;
        match effect.kind {
            40 | 41 | 67 | 68 | 72 | 73 => core::slice::from_ref(member(effect, f.missile)),
            65 | 71 => {
                // MSG_ReadByte returns -1 for a truncated bolt count.
                let bolts = *member::<i32>(effect, f.bolts);
                &member::<[i32; 5]>(effect, f.bow)[..bolts.max(0) as usize]
            }
            _ => &[],
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_EffectMissileEntity(index: i32, part: i32) -> *mut RenderEntity {
        let Some(effect) = (&*(&raw const cl.effects)).get(index as usize) else {
            return ptr::null_mut();
        };
        let Some(&i) = missiles(effect).get(part as usize) else {
            return ptr::null_mut();
        };
        (&mut *(&raw mut EffectEntities))
            .get_mut(i as usize)
            .map_or(ptr::null_mut(), ptr::from_mut)
    }

    unsafe fn free(index: usize) {
        let e = &mut cl.effects[index];
        let f = &cl_effect_fields;
        let used = &mut *(&raw mut cl_effect_used);
        // Ownership differs from rendering: a teleporter body has only
        // one entity, for example, while a puff effect has eight.
        match e.kind {
            4..=9 | 11 | 15..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                release(used, *member(e, f.smoke))
            }
            10 | 12..=14 => release(used, *member(e, f.flash)),
            38 | 39 => {
                let count = if e.kind == 38 { 8 } else { 1 };
                for &i in &member::<[i32; 16]>(e, f.teleporter)[..count] {
                    release(used, i);
                }
            }
            55 => {
                let count = *member::<u8>(e, f.count) as usize;
                for &i in &member::<[i32; 16]>(e, f.chunks)[..count] {
                    release(used, i);
                }
            }
            63 | 64 => {
                for offset in [f.star, f.outer, f.inner] {
                    release(used, *member(e, offset));
                }
            }
            66 | 69 | 70 => release(used, *member(e, f.chain)),
            _ => {
                for &i in missiles(e) {
                    release(used, i);
                }
            }
        }
        ptr::write_bytes(e, 0, 1);
        cl.active_effects[index / 32] &= !(1 << (index % 32));
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_FreeEffect(index: i32) {
        free(index as usize);
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_StartEffect(index: i32, kind: i32) {
        let index = index as usize;
        if cl.effects[index].kind != 0 {
            free(index);
        }
        cl.effects[index].kind = kind;
        cl.active_effects[index / 32] |= 1 << (index % 32);
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_EndEffect() {
        let index = crate::msg_io::MSG_ReadByte();
        if index >= 0 {
            free(index as usize);
        }
    }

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
