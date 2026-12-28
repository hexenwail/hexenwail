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
    use crate::msg_io::{MSG_ReadAngle as angle, MSG_ReadByte as byte, MSG_ReadCoord as coord};
    use crate::server_client_h2::map::Effect;
    type Vec3 = [f32; 3];

    #[repr(C)]
    pub struct Xbow {
        origin: [Vec3; 5],
        velocity: Vec3,
        angle: Vec3,
        vel: [Vec3; 5],
        ent: [i32; 5],
        state: [i32; 5],
        gone: [f32; 5],
        time: f32,
        active: i32,
        turned: i32,
        bolts: i32,
        seed: i32,
    }
    const _: () = assert!(core::mem::size_of::<Xbow>() == 224);

    #[repr(C)]
    pub struct Volley {
        origin: Vec3,
        right: Vec3,
        sheep: i32,
    }

    #[no_mangle]
    static mut hw_effect_seed: u32 = 0;
    extern "C" {
        fn AngleVectors(a: *const Vec3, f: *mut Vec3, r: *mut Vec3, u: *mut Vec3);
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_ReadVolley(
        x: &mut Xbow,
        v: *mut Volley,
        sheep: i32,
    ) -> *const core::ffi::c_char {
        let origin = [coord(), coord(), coord()];
        x.angle = [angle(), angle(), 0.0];
        if sheep == 0 {
            x.bolts = byte().min(5);
            x.seed = byte();
        } else {
            x.bolts = 5;
        }
        x.turned = byte() & 31;
        x.active = byte() & 31;
        let mut right = [0.0; 3];
        AngleVectors(&x.angle, &mut x.velocity, &mut right, ptr::null_mut());
        crate::cl_stream::direction(&mut x.velocity);
        hw_effect_seed = x.seed as u32;
        x.ent = [-1; 5];
        v.write(Volley {
            origin,
            right,
            sheep,
        });
        match (sheep, x.bolts) {
            (0, 5) => c"models/flaming.mdl",
            (0, _) => c"models/arrow.mdl",
            _ => c"models/polymrph.spr",
        }
        .as_ptr()
    }

    // Read one bolt at a time. A full pool or a failed model load must
    // stop *before* consuming the next turned bolt's optional coordinates.
    #[no_mangle]
    pub unsafe extern "C" fn CL_ReadBolt(
        x: &mut Xbow,
        v: &Volley,
        index: i32,
        map: *mut u8,
    ) -> *mut RenderEntity {
        let i = index as usize;
        let random = |scale| crate::effect_seed::scaled(&mut *(&raw mut hw_effect_seed), scale);
        x.gone[i] = 1.0 + random(2.0);
        let turned = x.turned & (1 << i) != 0;
        let mut aim = x.velocity;
        if turned {
            x.origin[i] = [coord(), coord(), coord()];
            let angles = [angle(), angle(), 0.0];
            AngleVectors(&angles, &mut aim, ptr::null_mut(), ptr::null_mut());
        } else {
            x.origin[i] = v.origin;
        }
        // VectorScale evaluated its multiplier once per axis. A single
        // speed draw would change both the trajectory and all later bolts.
        x.vel[i] = aim.map(|axis| {
            axis * if v.sheep != 0 {
                700.0
            } else {
                800.0 + random(500.0)
            }
        });
        if !turned {
            let spread = if v.sheep != 0 {
                index * 75 - 150
            } else {
                index * 100 - (x.bolts - 1) * 50
            };
            for axis in 0..3 {
                let mut side = v.right[axis] * spread as f32;
                if v.sheep == 0 {
                    side = (side as f64 * 0.333) as f32;
                    x.origin[i][axis] = (v.origin[axis] as f64 + 0.05 * side as f64) as f32;
                }
                x.vel[i][axis] += side;
            }
        }
        let slot = CL_NewEffectEntity(map);
        x.ent[i] = slot;
        if slot < 0 {
            return ptr::null_mut();
        }
        let entity = &mut EffectEntities[slot as usize];
        entity.origin = x.origin[i];
        entity
    }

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
                let x: &Xbow = member(effect, f.bow);
                &x.ent[..x.bolts.max(0) as usize]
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
