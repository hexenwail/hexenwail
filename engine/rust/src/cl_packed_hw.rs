// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// HexenWorld packed projectile readers from cl_hw_projectiles.inc.
#![deny(unsafe_op_in_unsafe_fn)]

pub(crate) const CAPACITY: usize = 32;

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
pub(crate) struct Raven {
    pub(crate) origin: [f32; 3],
    pub(crate) angles: [f32; 3],
    pub(crate) frame: i32,
    pub(crate) model: i32,
}

#[repr(C)]
pub(crate) struct Missile {
    pub(crate) origin: [f32; 3],
    pub(crate) kind: i32,
}

type Model = *mut u8;

impl Raven {
    pub(crate) fn render_model(&self, models: &[Model; 2]) -> Model {
        models[self.model as usize]
    }
}

impl Missile {
    pub(crate) fn is_star(&self) -> bool {
        // Only type 1 is the ice-mace ball.
        self.kind != 1
    }

    pub(crate) fn render_model(&self, models: &[Model; 2]) -> Model {
        models[self.is_star() as usize]
    }
}

#[repr(C)]
struct Pooled {
    origin: [f32; 3],
    nails: i32,
    kind: i32,
    model: Model,
}

// Packed projectiles live for one server message, not one render frame.
// Retire both pools even if the new message contains no projectile records.
#[export_name = "HWCL_BeginPackedMessage"]
extern "C" fn begin_message(ravens: &mut i32, missiles: &mut i32, serial: &mut u32) {
    *ravens = 0;
    *missiles = 0;
    *serial = serial.wrapping_add(1);
}

// Spin follows render time, but muzzle tracking consumes each message once,
// including empty messages that retire the previous pool.
#[export_name = "HWCL_AdvancePackedFrame"]
extern "C" fn advance_frame(spin: &mut [f32; 3], dt: f64, serial: u32, handed: &mut u32) -> i32 {
    spin[1] = (f64::from(spin[1]) + dt * 300.0) as f32;
    spin[2] = (f64::from(spin[2]) + dt * 400.0) as f32;
    (core::mem::replace(handed, serial) != serial) as i32
}

// Slide indices follow message order, not draw order. Missing models
// still occupy their original slots even though rendering skips them.
#[export_name = "HWCL_ProjectPool"]
extern "C" fn project_pool(
    out: &mut [core::mem::MaybeUninit<Pooled>; CAPACITY * 2],
    missiles: &[Missile; CAPACITY], missile_count: i32, missile_models: &[Model; 2],
    ravens: &[Raven; CAPACITY], raven_count: i32, raven_models: &[Model; 2],
) -> i32 {
    let mut n = 0;
    for missile in &missiles[..missile_count as usize] {
        out[n].write(Pooled {
            origin: missile.origin, nails: 0, kind: missile.kind,
            model: missile.render_model(missile_models),
        });
        n += 1;
    }
    for raven in &ravens[..raven_count as usize] {
        out[n].write(Pooled {
            origin: raven.origin, nails: 1, kind: raven.model,
            model: raven.render_model(raven_models),
        });
        n += 1;
    }
    n as i32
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
    pool: &mut [T; CAPACITY], used: &mut i32, groups: i32, decode: impl Fn([u8; N], i32) -> T,
) {
    let failed = unsafe { msg_badread } != 0;
    *used = wire::append(pool, *used, groups, failed, || u8::try_from(unsafe { MSG_ReadByte() }).ok(), decode);
}

#[no_mangle]
unsafe extern "C" fn HWCL_ReadPackedRavens(pool: &mut [Raven; CAPACITY], used: &mut i32) {
    unsafe { parse(pool, used, 2, wire::raven) }
}

#[no_mangle]
unsafe extern "C" fn HWCL_ReadPackedMissiles(pool: &mut [Missile; CAPACITY], used: &mut i32) {
    unsafe { parse(pool, used, 1, wire::missile) }
}
