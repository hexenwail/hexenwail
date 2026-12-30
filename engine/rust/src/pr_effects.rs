// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Class, effect and inventory builtins. Entity resolution, userinfo updates
//! and multicast dispatch stay in C: they can cancel the VM invocation.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;
use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_ulong};

use crate::pr_builtins::{VM_CacheSlot, VM_Ceil};

// Hexen II keeps the original float even when the console command truncates it.
// HexenWorld's edict is a float too, but its client field is an int.
#[no_mangle]
pub extern "C" fn VM_HWClass(class: f32, siege_mode: i32, siege_fields: i32) -> f32 {
    rules::class(class, siege_mode, siege_fields)
}

/// # Safety
/// `msg` must be a live, exclusively writable reliable datagram.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteClass(msg: *mut SizeBufC, slot: i32, class: i32, level: f32) {
    let packed = rules::pack_class(class, level);
    // SAFETY: append the three bytes separately to the caller's datagram.
    unsafe {
        MSG_WriteByte(msg, 74); // svc_updatepclass
        MSG_WriteByte(msg, slot);
        MSG_WriteByte(msg, packed);
    }
}

/// # Safety
/// `msg` must be a live, exclusively writable reliable datagram.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteSiegeTeam(msg: *mut SizeBufC, slot: i32, team: i32) {
    // SAFETY: append the opcode to the caller's datagram.
    unsafe { MSG_WriteByte(msg, 77) }; // svc_updatesiegeteam
    // SAFETY: the datagram remains live for both payload writes.
    unsafe {
        MSG_WriteByte(msg, slot);
        MSG_WriteByte(msg, team);
    }
}

/// # Safety
/// `clients` spans `count` records with the given C stride and offsets.
/// Each has an aligned integer state and, when connected, a live writable
/// sizebuf at `message`. The array must stay allocated across all writes.
#[no_mangle]
pub unsafe extern "C" fn VM_UpdateSiegeInfo(
    clients: *mut u8,
    count: usize,
    stride: usize,
    state: usize,
    connected: i32,
    message: usize,
    time: f32,
    frags: f32,
) {
    // SAFETY: the libm adapters take only scalars and accept all QC values.
    let (time, frags) = unsafe { (VM_Ceil(time), VM_Ceil(frags)) };
    let (time, frags) = (cvt_c(time), cvt_c(frags));
    for i in 0..count {
        // SAFETY: the bounded index and host stride select a client record.
        let client = unsafe { clients.add(i * stride) };
        // SAFETY: C passes offsetof(client_t, state) and checks its width.
        if unsafe { *client.add(state).cast::<i32>() } < connected {
            continue;
        }
        // SAFETY: the connected client's embedded message is writable.
        // Keep only raw addresses between writes, including on rollover.
        unsafe {
            let msg = client.add(message).cast::<SizeBufC>();
            MSG_WriteByte(msg, 76); // svc_updatesiegeinfo
            MSG_WriteByte(msg, time);
            MSG_WriteByte(msg, frags);
        }
    }
}

/// The slot type is an int in both engines, but the union and stride differ.
/// Validate the float before truncation (including NaN and negative fractions).
///
/// # Safety
/// `slots` spans `count` records; `stride` and `kind` locate their aligned
/// integer type fields, writable for an end request. Non-null `expected`
/// points to a readable QC word.
#[no_mangle]
pub unsafe extern "C" fn VM_EffectSlot(
    raw: f32,
    count: i32,
    slots: *mut u8,
    stride: usize,
    kind: usize,
    expected: *const f32,
    end: i32,
) -> i32 {
    let Some(index) = rules::slot(raw, count) else { return -1 };
    // SAFETY: the validated index and C offsets select this slot's type.
    let slot_type = unsafe { slots.add(index * stride + kind).cast::<i32>() };
    // SAFETY: `expected` is read only for an occupied slot and if supplied.
    let current = unsafe { *slot_type };
    if current == 0 || (!expected.is_null() && current != cvt_c(unsafe { *expected })) {
        return -1;
    }
    if end != 0 {
        // SAFETY: an end request owns the matching slot.
        unsafe { *slot_type = 0; }
    }
    index as i32
}

type Vec3 = [f32; 3];

/// # Safety
/// `msg` must be the host's writable multicast or reliable datagram.
#[no_mangle]
pub unsafe extern "C" fn VM_EndEffect(msg: *mut SizeBufC, opcode: i32, index: i32) {
    // SAFETY: C supplies the target-specific opcode and live sizebuf.
    unsafe { MSG_WriteByte(msg, opcode) };
    // SAFETY: the sizebuf stays live for the separate index field.
    unsafe { MSG_WriteByte(msg, index) };
}

/// # Safety
/// `v` points to a readable vector separate from the writable `msg`.
unsafe fn coords(msg: *mut SizeBufC, v: *const Vec3) {
    for i in 0..3 {
        // SAFETY: `i` selects one of the three live components.
        unsafe { MSG_WriteCoord(msg, (*v)[i]) };
    }
}

/// # Safety
/// `origin` and `velocity` are writable missile vectors, `position` and
/// `direction` readable VM vectors, all outside the writable multicast.
#[no_mangle]
pub unsafe extern "C" fn VM_TurnEffect(
    msg: *mut SizeBufC,
    index: i32,
    time: f32,
    origin: *mut Vec3,
    velocity: *mut Vec3,
    position: *const Vec3,
    direction: *const Vec3,
) {
    // SAFETY: assign the caller's vectors in order without borrowing either
    // across the first (potentially overflowing) packet write.
    unsafe {
        *origin = *position;
        *velocity = *direction;
    }
    // SAFETY: append to the live multicast; input vectors remain readable.
    unsafe {
        MSG_WriteByte(msg, 62); // svc_turn_effect
        MSG_WriteByte(msg, index);
        MSG_WriteFloat(msg, time);
        coords(msg, position);
        coords(msg, direction);
    }
}

// HexenWorld's struct EffectT offsets, from pr_cmds.c. In particular, the
// packed command reserves three bolt bits, not just the five stock bolts.
#[repr(C)]
pub struct EffectFields {
    owner: usize,
    material: usize,
    state: usize,
    active: usize,
    turned: usize,
    vel: usize,
    origin: usize,
    missile_angle: usize,
    missile_origin: usize,
}

const SCARAB: i32 = 49;
const SHEEP: i32 = 44;
const XBOW: i32 = 52;
const DRILLA: i32 = 54;

/// Keep the individual message writes interleaved with state changes: a
/// sizebuf can overflow at any field. Even unrecognised effects send a header.
///
/// # Safety
/// `slot` is a writable HW EffectT described by the constant C offsets
/// `f`, including storage for all eight encoded bolt indices. `parm2`
/// addresses the contiguous QC slots 2..=5. These and the writable
/// multicast `msg` are disjoint and live through every wire write.
#[no_mangle]
pub unsafe extern "C" fn VM_UpdateEffect(
    msg: *mut SizeBufC,
    index: i32,
    f: &EffectFields,
    slot: *mut u8,
    kind: i32,
    parm2: *const Vec3,
) -> i32 {
    // SAFETY: the multicast is writable even for unknown effect types.
    unsafe {
        MSG_WriteByte(msg, 63); // svc_update_effect
        MSG_WriteByte(msg, index);
        MSG_WriteByte(msg, kind);
    }

    // SAFETY: all word reads below use the first lane of slots 2..=4.
    // Re-read at each use rather than holding a VM slice over wire writes.
    let word = |n: usize| unsafe { (*parm2.add(n))[0] };
    let int = |offset| slot.wrapping_add(offset).cast::<i32>();
    let vector = |offset| slot.wrapping_add(offset).cast::<Vec3>();
    match kind {
        SCARAB => {
            // The state uses raw QC bits. Return to C *after* storing them:
            // NUM_FOR_EDICT can fail, leaving the header but no entity short.
            let (owner, material, state) = rules::scarab(word(0));
            // SAFETY: C supplies aligned integer offsets in the Chain arm.
            unsafe {
                *int(f.owner) = owner;
                *int(f.material) = material;
                *int(f.state) = state;
            }
            return 1;
        }
        SHEEP | XBOW => {
            let cmd = cvt_c(word(0));
            // SAFETY: append the command before mutating any bolt fields.
            unsafe { MSG_WriteByte(msg, cmd) };
            let bolt = rules::bolt(cmd);
            if bolt.remove {
                // SAFETY: `active` names the mask and the index is in 0..8.
                unsafe { *int(f.active) &= !(1 << bolt.index) };
                // SAFETY: the multicast remains live for the impact distance.
                unsafe { MSG_WriteCoord(msg, word(1)) };
            } else {
                // SAFETY: C checks space for all eight encoded velocities.
                unsafe { *vector(f.vel).add(bolt.index) = [word(1), word(2), 0.0] };
                // SAFETY: append angles separately, before turning the bolt.
                unsafe {
                    MSG_WriteAngle(msg, word(1));
                    MSG_WriteAngle(msg, word(2));
                }
                if bolt.turn {
                    // SAFETY: the host checks the eight origin offsets too.
                    // The complete new origin is in the fourth supplied slot.
                    unsafe {
                        *int(f.turned) |= 1 << bolt.index;
                        let origin = vector(f.origin).add(bolt.index);
                        *origin = *parm2.add(3);
                        coords(msg, origin);
                    }
                }
            }
        }
        DRILLA => {
            let cmd = cvt_c(word(0));
            // SAFETY: the command is the next byte in the live multicast.
            unsafe { MSG_WriteByte(msg, cmd) };
            if cmd == 0 {
                // SAFETY: QC slot 3 holds the hit position, 4 the material.
                unsafe {
                    coords(msg, parm2.add(1));
                    MSG_WriteByte(msg, cvt_c(word(2)));
                }
            } else {
                let angle = vector(f.missile_angle);
                // SAFETY: update two lanes of the Missile angle, each just
                // before its wire write. The third lane is left untouched.
                unsafe {
                    (*angle)[0] = word(1);
                    MSG_WriteAngle(msg, word(1));
                    (*angle)[1] = word(2);
                    MSG_WriteAngle(msg, word(2));
                }
                let origin = vector(f.missile_origin);
                // SAFETY: copy QC slot 5 into the writable Missile origin
                // before appending its coordinates to the distinct sizebuf.
                unsafe {
                    *origin = *parm2.add(3);
                    coords(msg, origin);
                }
            }
        }
        _ => {}
    }
    0
}

/// # Safety
/// `msg` is the writable multicast resumed after C resolved the edict.
#[no_mangle]
pub unsafe extern "C" fn VM_EffectEntity(msg: *mut SizeBufC, entity: i32) {
    // SAFETY: append only the final short to the supplied multicast.
    unsafe { MSG_WriteShort(msg, entity) };
}

/// # Safety
/// For an in-range index the selected objective word must be writable.
#[no_mangle]
pub unsafe extern "C" fn VM_UpdateObjective(
    index: u32,
    mode: u32,
    low: *mut u32,
    high: *mut u32,
) -> i32 {
    let mask = match index {
        0..=31 => low,
        32..=63 => high,
        _ => return 0,
    };
    // SAFETY: only borrow the selected word, after the range check.
    rules::objective(unsafe { &mut *mask }, index, mode);
    1
}

/// # Safety
/// `0 <= first <= count`; `names` spans `count` pointers and `name` and
/// all non-null entries searched are readable, NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn VM_EffectPrecache(
    name: *const c_char,
    names: *const *const c_char,
    first: i32,
    count: i32,
) -> i32 {
    // SAFETY: the suffix is in bounds and the lookup stops at its first hole.
    let index = first + unsafe { VM_CacheSlot(names.add(first as usize), count - first, name) };
    // SAFETY: the full-table sentinel is excluded before indexing.
    if index < count && !unsafe { *names.add(index as usize) }.is_null() {
        index
    } else {
        -1
    }
}

/// # Safety
/// `text` must point to a readable, NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn VM_StrHash(mut text: *const c_char) -> f32 {
    let bytes = core::iter::from_fn(|| {
        // SAFETY: walk one C char at a time, stopping at the first NUL.
        let byte = unsafe { *text };
        if byte == 0 { return None; }
        text = text.wrapping_add(1);
        Some(byte)
    });
    rules::hash(bytes)
}

/// First free or matching definition wins, even if a later entry matches.
/// A full table silently ignores new IDs; replacement never grows the count.
///
/// # Safety
/// `items` spans `capacity` records with distinct writable integer IDs
/// described by the C layout. `count` is a separate writable counter.
#[no_mangle]
pub unsafe extern "C" fn VM_RegisterExItem(
    items: *mut u8,
    stride: usize,
    id_offset: usize,
    capacity: i32,
    count: *mut i32,
    item: f32,
) -> i32 {
    let ids = (0..capacity).map(|i| {
        // SAFETY: the host stride and offset select disjoint aligned IDs.
        unsafe { &mut *items.add(i as usize * stride + id_offset).cast::<i32>() }
    });
    // SAFETY: the count is separate from every ID yielded by the iterator.
    rules::register(ids, unsafe { &mut *count }, cvt_c(item))
}

mod rules {
    #![forbid(unsafe_code)]

    use super::{c_char, c_ulong, cvt_c};

    pub(super) fn class(class: f32, siege_mode: i32, siege_fields: i32) -> f32 {
        if class > 5.0 && (siege_mode == 0 || siege_fields == 0) { 1.0 } else { class }
    }

    pub(super) fn pack_class(class: i32, level: f32) -> i32 {
        (class << 5) | (cvt_c(level) & 31)
    }

    pub(super) fn slot(raw: f32, count: i32) -> Option<usize> {
        (raw >= 0.0 && raw < count as f32).then_some(raw as usize)
    }

    pub(super) fn scarab(word: f32) -> (i32, i32, i32) {
        let packed = word.to_bits() as i32;
        let owner = packed & 0x0fff;
        (owner, packed >> 12, if owner == 0 { 2 } else { 1 })
    }

    pub(super) struct Bolt {
        pub index: usize,
        pub remove: bool,
        pub turn: bool,
    }

    pub(super) fn bolt(cmd: i32) -> Bolt {
        Bolt {
            index: ((cmd >> 4) & 7) as usize,
            remove: cmd & 1 != 0,
            turn: cmd & 128 != 0,
        }
    }

    pub(super) fn objective(mask: &mut u32, index: u32, mode: u32) {
        let bit = 1 << (index & 31);
        // FORCE_ON suppresses clearing; FORCE_OFF suppresses setting.
        let inhibit = if *mask & bit != 0 { 1 } else { 2 };
        if mode & inhibit == 0 {
            *mask ^= bit;
        }
    }

    pub(super) fn hash(bytes: impl Iterator<Item = c_char>) -> f32 {
        // djb2 uses the target's plain char promotion and unsigned long width.
        bytes.fold(5381 as c_ulong, |hash, byte| {
            hash.wrapping_mul(33).wrapping_add(byte as c_ulong)
        }) as f32
    }

    pub(super) fn register<'a>(
        ids: impl Iterator<Item = &'a mut i32>, count: &mut i32, wanted: i32,
    ) -> i32 {
        for (i, id) in ids.enumerate() {
            if *id == 0 {
                *id = wanted;
                *count += 1;
                return i as i32;
            }
            if *id == wanted {
                return i as i32;
            }
        }
        -1
    }
}
