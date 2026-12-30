// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// HexenWorld packed projectile readers from cl_hw_projectiles.inc.
#![deny(unsafe_op_in_unsafe_fn)]

const CAPACITY: usize = 32;

#[repr(C)]
#[derive(Default)]
struct PackedModels {
    raven: i32,
    ravenshot: i32,
    ball: i32,
    star: i32,
}

// Match the server's names, not renderer substitutions. Keep the first
// matching slot just as the old per-frame name searches did.
fn index_models(names: &[[u8; 64]]) -> PackedModels {
    let mut slots = PackedModels::default();
    for (i, field) in names.iter().enumerate().skip(1) {
        let name = field.split(|&c| c == 0).next().unwrap_or_default();
        let slot = if name.eq_ignore_ascii_case(b"models/ravproj.mdl") {
            &mut slots.raven
        } else if name.eq_ignore_ascii_case(b"models/vindsht1.mdl") {
            &mut slots.ravenshot
        } else if name.eq_ignore_ascii_case(b"models/ball.mdl") {
            &mut slots.ball
        } else if name.eq_ignore_ascii_case(b"models/newmmis.mdl") {
            &mut slots.star
        } else {
            continue;
        };
        if *slot == 0 { *slot = i as i32; }
    }
    slots
}

#[no_mangle]
unsafe extern "C" fn HWCL_IndexPackedModels(names: *const [u8; 64], count: i32) -> PackedModels {
    // The client owns a zero-initialized name table, with count bounded
    // by the precache reader. No reference survives model installation.
    index_models(unsafe { core::slice::from_raw_parts(names, count as usize) })
}

#[repr(C)]
struct Raven {
    origin: [f32; 3],
    angles: [f32; 3],
    frame: i32,
    model: i32,
}

#[repr(C)]
struct Missile {
    origin: [f32; 3],
    kind: i32,
}

type Model = *mut core::ffi::c_void;

#[repr(C)]
struct Pooled {
    origin: [f32; 3],
    nails: i32,
    kind: i32,
    model: Model,
}

// Slide indices refer to the original message, including missing models.
// Missiles come first even though the renderer draws ravens first.
fn build_pool(
    out: &mut [core::mem::MaybeUninit<Pooled>],
    missiles: &[Missile], missile_models: &[Model; 2],
    ravens: &[Raven], raven_models: &[Model; 2],
) {
    let (first, rest) = out.split_at_mut(missiles.len());
    for (slot, m) in first.iter_mut().zip(missiles) {
        slot.write(Pooled {
            origin: m.origin, nails: 0, kind: m.kind,
            model: missile_models[usize::from(m.kind != 1)],
        });
    }
    for (slot, r) in rest.iter_mut().zip(ravens) {
        slot.write(Pooled {
            origin: r.origin, nails: 1, kind: r.model,
            model: raven_models[r.model as usize],
        });
    }
}

#[no_mangle]
unsafe extern "C" fn HWCL_BuildMuzzlePool(
    out: *mut core::mem::MaybeUninit<Pooled>,
    missiles: *const Missile, nm: i32, missile_models: *const [Model; 2],
    ravens: *const Raven, nr: i32, raven_models: *const [Model; 2],
) {
    // The decoder bounds each initialized prefix at CAPACITY and raven
    // groups at 0/1. C supplies distinct stack output for both prefixes
    // and two pairs of opaque model pointers. No callback or retention.
    unsafe {
        build_pool(
            core::slice::from_raw_parts_mut(out, (nm + nr) as usize),
            core::slice::from_raw_parts(missiles, nm as usize), &*missile_models,
            core::slice::from_raw_parts(ravens, nr as usize), &*raven_models,
        );
    }
}

mod wire {
    #![forbid(unsafe_code)]
    use super::{Missile, Raven, CAPACITY};

    fn origin([a, b, c, d, e]: [u8; 5]) -> [f32; 3] {
        let xy = u32::from_le_bytes([a, b, c, 0]);
        let z = u16::from_le_bytes([d, e]) as u32;
        [xy, xy >> 12, z].map(|v| ((v & 4095) as i32 * 2 - 4096) as f32)
    }

    pub(super) fn missile(bits: [u8; 5], _: i32) -> Missile {
        Missile { origin: origin(bits), kind: (bits[4] >> 4).into() }
    }

    pub(super) fn raven([a, b, c, d, e, f]: [u8; 6], model: i32) -> Raven {
        let (yaw, frame) = if model == 0 {
            (f32::from(f & 31) * (360.0 / 32.0), i32::from(f >> 5))
        } else {
            (f32::from(f) * (360.0 / 256.0), 0)
        };
        Raven {
            origin: origin([a, b, c, d, e]),
            angles: [f32::from(e >> 4) * (360.0 / 16.0), yaw, 0.0],
            frame,
            model,
        }
    }

    // Stage only wire bytes that fit. Even a full pool must consume every
    // group, and a short second group must not publish the first one.
    pub(super) fn append<T, const N: usize>(
        pool: &mut [T; CAPACITY], used: i32, groups: i32, failed: bool,
        mut read: impl FnMut() -> Option<u8>, decode: impl Fn([u8; N], i32) -> T,
    ) -> i32 {
        let mut staged = [([0u8; N], 0); CAPACITY];
        let mut count = 0;
        let room = if failed { 0 } else { CAPACITY - used as usize };
        let mut free = staged.iter_mut().take(room);
        for model in 0..groups {
            let Some(n) = read() else { return used };
            for _ in 0..n {
                let mut bits = [0; N];
                for b in &mut bits {
                    let Some(value) = read() else { return used };
                    *b = value;
                }
                if let Some(slot) = free.next() {
                    *slot = (bits, model);
                    count += 1;
                }
            }
        }
        for (slot, &(bits, group)) in pool.iter_mut().skip(used as usize).zip(staged.iter().take(count)) {
            *slot = decode(bits, group);
        }
        used + count as i32
    }
}

extern "C" {
    fn MSG_ReadByte() -> i32;
    static mut msg_badread: i32;
}

// The client thread owns the frame pool (used in 0..=32) and the active
// reader. MSG_ReadByte never calls back or accesses the presentation pool.
// A prior sticky error still drains the record but must suppress publication.
unsafe fn parse<T, const N: usize>(
    pool: *mut [T; CAPACITY], used: i32, groups: i32, decode: impl Fn([u8; N], i32) -> T,
) -> i32 {
    let pool = unsafe { &mut *pool };
    let failed = unsafe { msg_badread } != 0;
    wire::append(pool, used, groups, failed, || u8::try_from(unsafe { MSG_ReadByte() }).ok(), decode)
}

#[no_mangle]
unsafe extern "C" fn HWCL_ReadPackedRavens(pool: *mut [Raven; CAPACITY], used: i32) -> i32 {
    unsafe { parse(pool, used, 2, wire::raven) }
}

#[no_mangle]
unsafe extern "C" fn HWCL_ReadPackedMissiles(pool: *mut [Missile; CAPACITY], used: i32) -> i32 {
    unsafe { parse(pool, used, 1, wire::missile) }
}
