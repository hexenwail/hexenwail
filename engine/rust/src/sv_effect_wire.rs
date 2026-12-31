// SPDX-License-Identifier: GPL-2.0-or-later
//
// Common svc_start_effect fields from Hexen II and HexenWorld's sv_effect.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each server includes this module against its own EffectT field offsets.
// The caller selects the packet by its own CE_* numbers and owns delivery.
// Keep the individual MSG writes in order: even overflow in mid-vector is
// observable in the destination sizebuf.

#![deny(unsafe_op_in_unsafe_fn)]

use core::{ffi::c_int, marker::PhantomData, ptr};

use super::facts;
use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::SizeBufC;

pub(super) type Vec3 = [f32; 3];

/// sv_effect_target.h's sv_effect_runtime_t, shared by both server adapters.
#[repr(C)]
pub(super) struct Runtime {
    effects: *mut u8,
    effect_size: usize,
    pub(super) time: *const f64,
    pub(super) globals: *const *mut f32,
    pub(super) ce_scale: *const f32,
    pub(super) edict_origin: usize,
    start_effect: c_int,
}

/// Only the target's const offsetof table supplies fields. The marker retains
/// the member type (including array extent) without changing the C size_t ABI.
#[repr(transparent)]
#[derive(Clone, Copy)]
pub(super) struct Field<T>(usize, PhantomData<T>);

/// Offsets supplied by each target's sv_effect_fields_t, in declaration order.
#[repr(C)]
pub(super) struct Fields {
    pub(super) kind: Field<c_int>,
    pub(super) expire_time: Field<f32>,
    pub(super) rain_min_org: Field<Vec3>,
    pub(super) rain_max_org: Field<Vec3>,
    pub(super) rain_e_size: Field<Vec3>,
    pub(super) rain_dir: Field<Vec3>,
    pub(super) rain_next_time: Field<f32>,
    pub(super) rain_wait: Field<f32>,
    pub(super) rain_color: Field<c_int>,
    pub(super) rain_count: Field<c_int>,
    pub(super) fountain_pos: Field<Vec3>,
    pub(super) fountain_angle: Field<Vec3>,
    pub(super) fountain_movedir: Field<Vec3>,
    pub(super) fountain_color: Field<c_int>,
    pub(super) fountain_cnt: Field<c_int>,
    pub(super) quake_origin: Field<Vec3>,
    pub(super) quake_radius: Field<f32>,
    pub(super) smoke_origin: Field<Vec3>,
    pub(super) smoke_velocity: Field<Vec3>,
    pub(super) smoke_framelength: Field<f32>,
    pub(super) smoke_frame: Field<f32>,
    pub(super) flash_origin: Field<Vec3>,
    pub(super) rd_origin: Field<Vec3>,
    pub(super) teleporter_origin: Field<Vec3>,
    pub(super) teleporter_velocity: Field<Vec3>,
    pub(super) teleporter_skinnum: Field<f32>,
    pub(super) missile_origin: Field<Vec3>,
    pub(super) missile_velocity: Field<Vec3>,
    pub(super) missile_angle: Field<Vec3>,
    pub(super) missile_avelocity: Field<Vec3>,
}

impl<T, const N: usize> Field<[T; N]> {
    #[inline(always)]
    pub(super) fn element(self, i: usize) -> Field<T> {
        assert!(i < N);
        Field(self.0 + i * core::mem::size_of::<T>(), PhantomData)
    }
}

/// Raw handles, not references into server storage: a message write can
/// reenter C. Reads copy individual values at their original use sites.
#[derive(Clone, Copy)]
pub(super) struct Effect(*mut u8);

impl Effect {
    pub(super) fn ptr<T>(self, field: Field<T>) -> *mut T {
        self.0.wrapping_add(field.0).cast()
    }

    pub(super) fn get<T: Copy>(self, field: Field<T>) -> T {
        // SAFETY: slot() guarantees initialized storage, Field the bounds and
        // alignment. Only numeric members (all bit patterns valid) are mapped.
        unsafe { self.ptr(field).read() }
    }

    pub(super) fn set<T: Copy>(self, field: Field<T>, value: T) {
        // SAFETY: the live slot is writable and Field identifies a T within it.
        unsafe { self.ptr(field).write(value) }
    }

    pub(super) fn clear(self) {
        // SAFETY: slot() covers one complete EffectT, including the union.
        unsafe { ptr::write_bytes(self.0, 0, facts().runtime.effect_size) }
    }
}

#[derive(Clone, Copy)]
pub(super) struct Table(*mut u8);

impl Table {
    // Both adapters check MAX_EFFECTS against the full byte index range.
    pub(super) const CAPACITY: c_int = u8::MAX as c_int + 1;

    /// # Safety
    /// The server thread serializes access to the initialized, writable
    /// MAX_EFFECTS table for the lifetime of this handle and its slots.
    pub(super) unsafe fn new() -> Self {
        Self(facts().runtime.effects)
    }

    pub(super) fn clear(self) {
        let stride = facts().runtime.effect_size;
        // SAFETY: the target exports the slot stride and checks the array bound.
        unsafe { ptr::write_bytes(self.0, 0, Self::CAPACITY as usize * stride) }
    }

    /// # Safety
    /// idx is in 0..MAX_EFFECTS.
    pub(super) unsafe fn slot(self, idx: c_int) -> Effect {
        let offset = idx as usize * facts().runtime.effect_size;
        // SAFETY: the checked index and target stride select one whole slot.
        Effect(unsafe { self.0.add(offset) })
    }

    pub(super) fn get(self, idx: c_int) -> Option<Effect> {
        if !(0..Self::CAPACITY).contains(&idx) {
            return None;
        }
        // SAFETY: both bounds checked above, including for savegame indices.
        Some(unsafe { self.slot(idx) })
    }

    pub(super) fn iter(self) -> impl Iterator<Item = (c_int, Effect)> {
        // SAFETY: the range enumerates exactly the target table.
        (0..Self::CAPACITY).map(move |idx| (idx, unsafe { self.slot(idx) }))
    }

    /// Saves and client updates include expired slots until they are reused.
    /// Read each kind lazily: an earlier send can reenter the server.
    pub(super) fn occupied(self) -> impl Iterator<Item = (c_int, Effect, c_int)> {
        self.iter().filter_map(|(idx, e)| {
            let kind = e.get(facts().fields.kind);
            (kind != 0).then_some((idx, e, kind))
        })
    }
}

#[derive(Clone, Copy)]
pub(super) struct Message(*mut SizeBufC);

impl Message {
    /// # Safety
    /// msg and its writable backing storage must remain a live engine sizebuf
    /// for all uses, including after overflow callbacks. No concurrent access.
    pub(super) unsafe fn new(msg: *mut SizeBufC) -> Self {
        Self(msg)
    }

    pub(super) fn byte(self, v: c_int) {
        // SAFETY: new supplies the destination for one MSG write.
        unsafe { MSG_WriteByte(self.0, v) }
    }

    pub(super) fn short(self, v: c_int) {
        // SAFETY: new supplies the destination for one MSG write.
        unsafe { MSG_WriteShort(self.0, v) }
    }

    pub(super) fn float(self, v: f32) {
        // SAFETY: new supplies the destination for one MSG write.
        unsafe { MSG_WriteFloat(self.0, v) }
    }

    pub(super) fn angle(self, v: f32) {
        // SAFETY: new supplies the destination for one MSG write.
        unsafe { MSG_WriteAngle(self.0, v) }
    }

    fn coord(self, v: f32) {
        // SAFETY: new supplies the destination for one MSG write.
        unsafe { MSG_WriteCoord(self.0, v) }
    }
}

#[forbid(unsafe_code)]
mod encode {
    use super::super::*;
    use super::Fields;

    impl Fields {
        /// Effects whose entire payload is one position, from QC through save and send.
        pub(in super::super) fn point_origin(&self, kind: c_int) -> Option<Field<Vec3>> {
            match kind {
                explosion!() => Some(self.smoke_origin),
                flash!() => Some(self.flash_origin),
                CE_RIDER_DEATH => Some(self.rd_origin),
                CE_TELEPORTERPUFFS => Some(self.teleporter_origin),
                _ => None,
            }
        }
    }

    impl Effect {
        /// None broadcasts. H2 scales the distance; HW uses only the origin for PVS.
        pub(in super::super) fn common_range(self, kind: c_int) -> Result<Option<(Vec3, f32)>, EffectStatus> {
            let f = &facts().fields;
            let origin = |field, distance| Some((self.get(field), distance));
            Ok(match kind {
                CE_RAIN | CE_FOUNTAIN | CE_RIDER_DEATH => None,
                CE_QUAKE => origin(f.quake_origin, 700.0),
                smoke!() | explosion!() | flash!() => origin(f.smoke_origin, 250.0),
                CE_TELEPORTERPUFFS | CE_TELEPORTERBODY => origin(f.teleporter_origin, 350.0),
                CE_BONESHARD | CE_BONESHRAPNEL => origin(f.missile_origin, 600.0),
                _ => return Err(EffectStatus::BadSend),
            })
        }
    }

    impl Message {
        pub(in super::super) fn coords(self, v: Vec3) {
            for value in v {
                self.coord(value);
            }
        }

        pub(in super::super) fn floats(self, v: Vec3) {
            for value in v {
                self.float(value);
            }
        }

        pub(in super::super) fn encode(self, idx: c_int, e: Effect) -> EffectStatus {
            let f = &facts().fields;
            let kind = e.get(f.kind);
            self.byte(facts().runtime.start_effect);
            self.byte(idx);
            self.byte(kind);

            // H2 rereads the slot after the header; HW keeps the original kind.
            #[cfg(feature = "sv_effect_h2")]
            let kind = e.get(f.kind);
            match kind {
                CE_RAIN => self.rain(e),
                CE_FOUNTAIN => self.fountain(e),
                CE_QUAKE => self.quake(e),
                smoke!() => self.smoke(e),
                CE_TELEPORTERBODY => {
                    self.motion(e, f.teleporter_origin, f.teleporter_velocity);
                    self.float(e.get(f.teleporter_skinnum));
                }
                CE_BONESHRAPNEL | OTHER_SPINNING_MISSILE => self.spinning_missile(e),
                _ => match f.point_origin(kind) {
                    Some(origin) => self.coords(e.get(origin)),
                    None => return logic::variant_payload(self, e, kind),
                },
            }
            EffectStatus::Ok
        }

        fn rain(self, e: Effect) {
            let f = &facts().fields;
            self.coords(e.get(f.rain_min_org));
            self.coords(e.get(f.rain_max_org));
            self.coords(e.get(f.rain_e_size));
            self.coords(e.get(f.rain_dir));
            self.short(e.get(f.rain_color));
            self.short(e.get(f.rain_count));
            self.float(e.get(f.rain_wait));
        }

        fn fountain(self, e: Effect) {
            let f = &facts().fields;
            self.coords(e.get(f.fountain_pos));
            for angle in e.get(f.fountain_angle) {
                // Each write can reenter the engine; check the live protocol per angle.
                #[cfg(feature = "sv_effect_h2")]
                if js_protocol19() {
                    self.float(angle);
                    continue;
                }
                self.angle(angle);
            }
            self.coords(e.get(f.fountain_movedir));
            self.short(e.get(f.fountain_color));
            self.byte(e.get(f.fountain_cnt));
        }

        fn quake(self, e: Effect) {
            let f = &facts().fields;
            self.coords(e.get(f.quake_origin));
            self.float(e.get(f.quake_radius));
        }

        /// Teleporter bodies, smoke, missiles and HW tripmines all start this way.
        pub(in super::super) fn motion(self, e: Effect, origin: Field<Vec3>, velocity: Field<Vec3>) {
            self.coords(e.get(origin));
            self.floats(e.get(velocity));
        }

        fn smoke(self, e: Effect) {
            let f = &facts().fields;
            self.motion(e, f.smoke_origin, f.smoke_velocity);
            self.float(e.get(f.smoke_framelength));
            #[cfg(feature = "sv_effect_h2")]
            if protocol() > facts().raven_111 {
                self.float(e.get(f.smoke_frame));
            }
        }

        fn spinning_missile(self, e: Effect) {
            let f = &facts().fields;
            self.motion(e, f.missile_origin, f.missile_velocity);
            self.floats(e.get(f.missile_angle));
            self.floats(e.get(f.missile_avelocity));
        }
    }
}
