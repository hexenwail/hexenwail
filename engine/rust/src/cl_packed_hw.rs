// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// HexenWorld packed projectile readers from cl_hw_projectiles.inc.
#![deny(unsafe_op_in_unsafe_fn)]

use crate::entity_update::hw::{MAX_PACKED_PROJECTILES as CAPACITY, MISSILE_ICE_MACE};
use crate::shared_consts::{H2_MAX_MODELS, MAX_QPATH};

// MAX_MODELS x MAX_QPATH. Slot zero is reserved; duplicate paths use
// the first precache entry even if its model has not loaded yet.
fn index_models(names: &[[u8; MAX_QPATH]; H2_MAX_MODELS], count: i32, slots: &mut [i32; 4]) {
    const PATHS: [&[u8]; 4] = [
        b"models/ravproj.mdl", b"models/vindsht1.mdl",
        b"models/ball.mdl", b"models/newmmis.mdl",
    ];
    *slots = [0; 4];
    for (index, name) in names[..count as usize].iter().enumerate().skip(1) {
        for (slot, path) in slots.iter_mut().zip(PATHS) {
            if *slot == 0 && name[path.len()] == 0 && name[..path.len()].eq_ignore_ascii_case(path) {
                *slot = index as i32;
                break;
            }
        }
    }
}

// A chunk changes indices; a download can change pointers without a new chunk.
#[export_name = "HWCL_ResolvePackedModels"]
extern "C" fn resolve_models(
    names: &[[u8; MAX_QPATH]; H2_MAX_MODELS], count: i32, precache: &[Model; H2_MAX_MODELS],
    dirty: &mut i32, slots: &mut [i32; 4],
    ravens: &mut core::mem::MaybeUninit<[Model; 2]>,
    missiles: &mut core::mem::MaybeUninit<[Model; 2]>,
) {
    if *dirty != 0 {
        index_models(names, count, slots);
        *dirty = 0;
    }
    let model = |index: i32| {
        if index == 0 { core::ptr::null_mut() } else { precache[index as usize] }
    };
    ravens.write([model(slots[0]), model(slots[1])]);
    missiles.write([model(slots[2]), model(slots[3])]);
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

use crate::ModelPtr as Model;

impl Missile {
    pub(crate) fn is_star(&self) -> bool {
        // Unknown kinds draw as stars too.
        self.kind != MISSILE_ICE_MACE
    }
}

pub(crate) enum Flyer<'a> {
    Raven(&'a Raven),
    Missile(&'a Missile),
}

// Visit in draw order, but assign missile-first tracker slots before any
// missing models are skipped. Each slot in 0..missiles.len()+ravens.len()
// occurs exactly once, including when either pool is empty.
pub(crate) fn flyers<'a>(
    missiles: &'a [Missile], missile_models: &'a [Model; 2],
    ravens: &'a [Raven], raven_models: &'a [Model; 2],
) -> impl Iterator<Item = (usize, Flyer<'a>, Model)> + 'a {
    let offset = missiles.len();
    ravens.iter().enumerate().map(move |(i, r)| {
        (offset + i, Flyer::Raven(r), raven_models[r.model as usize])
    }).chain(missiles.iter().enumerate().map(move |(i, m)| {
        (i, Flyer::Missile(m), missile_models[m.is_star() as usize])
    }))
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
// Return -1 only for an already handed-off message; zero is a fresh empty pool.
#[export_name = "HWCL_PreparePackedFrame"]
extern "C" fn prepare_frame(
    spin: &mut [f32; 3], dt: f64, serial: u32, handed: &mut u32,
    out: &mut [core::mem::MaybeUninit<Pooled>; CAPACITY * 2],
    missiles: &[Missile; CAPACITY], missile_count: i32, missile_models: &[Model; 2],
    ravens: &[Raven; CAPACITY], raven_count: i32, raven_models: &[Model; 2],
) -> i32 {
    spin[1] = (f64::from(spin[1]) + dt * 300.0) as f32;
    spin[2] = (f64::from(spin[2]) + dt * 400.0) as f32;
    if *handed == serial { return -1; }
    *handed = serial;

    for (slot, flyer, model) in flyers(
        &missiles[..missile_count as usize], missile_models,
        &ravens[..raven_count as usize], raven_models,
    ) {
        let (origin, nails, kind) = match flyer {
            Flyer::Missile(m) => (m.origin, 0, m.kind),
            Flyer::Raven(r) => (r.origin, 1, r.model),
        };
        out[slot].write(Pooled { origin, nails, kind, model });
    }
    missile_count + raven_count
}

mod wire {
    #![forbid(unsafe_code)]
    use super::{Missile, Raven, CAPACITY};
    use crate::entity_update::hw::{PackedRaven, PackedXyz};

    fn origin([a, b, c, d, e]: PackedXyz) -> [f32; 3] {
        let xy = u32::from_le_bytes([a, b, c, 0]);
        let z = u16::from_le_bytes([d, e]) as u32;
        [xy, xy >> 12, z].map(|v| ((v & 4095) as i32 * 2 - 4096) as f32)
    }

    pub(super) fn missile(bits: PackedXyz, _: i32) -> Missile {
        Missile { origin: origin(bits), kind: (bits[4] >> 4).into() }
    }

    pub(super) fn raven([a, b, c, d, e, f]: PackedRaven, model: i32) -> Raven {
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

use crate::msg_io::{msg_badread, MSG_ReadByte};

// The client thread owns the frame pool (used in 0..=32) and the active
// reader. MSG_ReadByte never calls back or accesses the presentation pool.
// A prior sticky error still drains the record but must suppress publication.
unsafe fn parse<T, const N: usize>(
    pool: &mut [T; CAPACITY], used: &mut i32, groups: i32, decode: impl Fn([u8; N], i32) -> T,
) {
    let failed = unsafe { msg_badread } != 0;
    *used = wire::append(pool, *used, groups, failed, || u8::try_from(unsafe { MSG_ReadByte() }).ok(), decode);
}

/// # Safety
/// Own the selected MSG reader on the client thread as for `MSG_ReadChar`
/// through both raven groups. Supply an exclusive initialized 32-raven pool
/// and separate count in 0..=32, disjoint from the reader and packet.
#[no_mangle]
pub(crate) unsafe extern "C" fn HWCL_ReadPackedRavens(pool: &mut [Raven; CAPACITY], used: &mut i32) {
    // SAFETY: Both groups use the same exclusive cursor; byte reads cannot
    // reenter the client or access the borrowed pool and count.
    unsafe { parse(pool, used, 2, wire::raven) }
}

/// # Safety
/// Own the selected MSG reader on the client thread as for `MSG_ReadChar`
/// through the missile group. Supply an exclusive initialized 32-missile
/// pool and separate count in 0..=32, disjoint from the reader and packet.
#[no_mangle]
pub(crate) unsafe extern "C" fn HWCL_ReadPackedMissiles(pool: &mut [Missile; CAPACITY], used: &mut i32) {
    // SAFETY: The bounded byte reader drains this group synchronously
    // without callbacks or access to the borrowed pool and count.
    unsafe { parse(pool, used, 1, wire::missile) }
}
