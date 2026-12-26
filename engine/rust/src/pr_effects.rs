// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Class, effect and inventory builtins. Entity resolution, userinfo updates
//! and multicast dispatch stay in C: they can cancel the VM invocation.

use crate::c_cast::cvt_c;
use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_ulong};

use crate::pr_builtins::{VM_CacheSlot, VM_Ceil};

// Hexen II keeps the original float even when the console command truncates it.
// HexenWorld's edict is a float too, but its client field is an int.
#[no_mangle]
pub extern "C" fn VM_HWClass(class: f32, siege_mode: i32, siege_fields: i32) -> f32 {
    if class > 5.0 && (siege_mode == 0 || siege_fields == 0) {
        1.0
    } else {
        class
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteClass(msg: *mut SizeBufC, slot: i32, class: i32, level: f32) {
    MSG_WriteByte(msg, 74); // svc_updatepclass
    MSG_WriteByte(msg, slot);
    MSG_WriteByte(msg, (class << 5) | (cvt_c(level) & 31));
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteSiegeTeam(msg: *mut SizeBufC, slot: i32, team: i32) {
    MSG_WriteByte(msg, 77); // svc_updatesiegeteam
    MSG_WriteByte(msg, slot);
    MSG_WriteByte(msg, team);
}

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
    let time = cvt_c(VM_Ceil(time));
    let frags = cvt_c(VM_Ceil(frags));
    for i in 0..count {
        let client = clients.add(i * stride);
        if *client.add(state).cast::<i32>() < connected {
            continue;
        }
        let msg = client.add(message).cast::<SizeBufC>();
        MSG_WriteByte(msg, 76); // svc_updatesiegeinfo
        MSG_WriteByte(msg, time);
        MSG_WriteByte(msg, frags);
    }
}

/// The slot type is an int in both engines, but the union and stride differ.
/// Validate the float before truncation (including NaN and negative fractions).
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
    if !(raw >= 0.0 && raw < count as f32) {
        return -1;
    }
    let index = raw as usize;
    let slot_type = slots.add(index * stride + kind).cast::<i32>();
    if *slot_type == 0 || (!expected.is_null() && *slot_type != cvt_c(*expected)) {
        return -1;
    }
    if end != 0 {
        *slot_type = 0;
    }
    index as i32
}

type Vec3 = [f32; 3];

#[no_mangle]
pub unsafe extern "C" fn VM_EndEffect(msg: *mut SizeBufC, opcode: i32, index: i32) {
    // svc_end_effect has different numbers in H2 and HW.
    MSG_WriteByte(msg, opcode);
    MSG_WriteByte(msg, index);
}

unsafe fn coords(msg: *mut SizeBufC, v: *const Vec3) {
    for i in 0..3 {
        MSG_WriteCoord(msg, (*v)[i]);
    }
}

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
    *origin = *position;
    *velocity = *direction;
    MSG_WriteByte(msg, 62); // svc_turn_effect
    MSG_WriteByte(msg, index);
    MSG_WriteFloat(msg, time);
    coords(msg, position);
    coords(msg, direction);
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
#[no_mangle]
pub unsafe extern "C" fn VM_UpdateEffect(
    msg: *mut SizeBufC,
    index: i32,
    f: &EffectFields,
    slot: *mut u8,
    kind: i32,
    parm2: *const Vec3,
) -> i32 {
    MSG_WriteByte(msg, 63); // svc_update_effect
    MSG_WriteByte(msg, index);
    MSG_WriteByte(msg, kind);

    let word = |n: usize| (*parm2.add(n))[0];
    let int = |offset| slot.add(offset).cast::<i32>();
    let vector = |offset| slot.add(offset).cast::<Vec3>();
    match kind {
        SCARAB => {
            // The state uses raw QC bits. Return to C *after* storing them:
            // NUM_FOR_EDICT can fail, leaving the header but no entity short.
            let packed = word(0).to_bits() as i32;
            let owner = packed & 0x0fff;
            *int(f.owner) = owner;
            *int(f.material) = packed >> 12;
            *int(f.state) = if owner == 0 { 2 } else { 1 };
            return 1;
        }
        SHEEP | XBOW => {
            let cmd = cvt_c(word(0));
            MSG_WriteByte(msg, cmd);
            let bolt = ((cmd >> 4) & 7) as usize;
            if cmd & 1 != 0 {
                *int(f.active) &= !(1 << bolt);
                MSG_WriteCoord(msg, word(1));
            } else {
                *vector(f.vel).add(bolt) = [word(1), word(2), 0.0];
                MSG_WriteAngle(msg, word(1));
                MSG_WriteAngle(msg, word(2));
                if cmd & 128 != 0 {
                    *int(f.turned) |= 1 << bolt;
                    let origin = vector(f.origin).add(bolt);
                    *origin = *parm2.add(3);
                    coords(msg, origin);
                }
            }
        }
        DRILLA => {
            let cmd = cvt_c(word(0));
            MSG_WriteByte(msg, cmd);
            if cmd == 0 {
                coords(msg, parm2.add(1));
                MSG_WriteByte(msg, cvt_c(word(2)));
            } else {
                let angle = vector(f.missile_angle);
                (*angle)[0] = word(1);
                MSG_WriteAngle(msg, word(1));
                (*angle)[1] = word(2);
                MSG_WriteAngle(msg, word(2));
                let origin = vector(f.missile_origin);
                *origin = *parm2.add(3);
                coords(msg, origin);
            }
        }
        _ => {}
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn VM_EffectEntity(msg: *mut SizeBufC, entity: i32) {
    MSG_WriteShort(msg, entity);
}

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
    let bit = 1 << (index & 31);
    // FORCE_ON suppresses clearing, FORCE_OFF suppresses setting. Both
    // together leave the selected bit alone regardless of its initial state.
    let inhibit = if *mask & bit != 0 { 1 } else { 2 };
    if mode & inhibit == 0 {
        *mask ^= bit;
    }
    1
}

#[no_mangle]
pub unsafe extern "C" fn VM_EffectPrecache(
    name: *const c_char,
    names: *const *const c_char,
    first: i32,
    count: i32,
) -> i32 {
    let index = first + VM_CacheSlot(names.add(first as usize), count - first, name);
    if index < count && !(*names.add(index as usize)).is_null() {
        index
    } else {
        -1
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_StrHash(mut text: *const c_char) -> f32 {
    // djb2 wraps at the target's unsigned long width. Plain char need not
    // be unsigned, so high bytes must go through the target's char promotion.
    let mut hash: c_ulong = 5381;
    while *text != 0 {
        hash = hash.wrapping_mul(33).wrapping_add(*text as c_ulong);
        text = text.add(1);
    }
    hash as f32
}

/// First free or matching definition wins, even if a later entry matches.
/// A full table silently ignores new IDs; replacement never grows the count.
#[no_mangle]
pub unsafe extern "C" fn VM_RegisterExItem(
    items: *mut u8,
    stride: usize,
    id_offset: usize,
    capacity: i32,
    count: *mut i32,
    item: f32,
) -> i32 {
    let wanted = cvt_c(item);
    for i in 0..capacity {
        let id = items.add(i as usize * stride + id_offset).cast::<i32>();
        if *id == 0 {
            *id = wanted;
            *count += 1;
            return i;
        }
        if *id == wanted {
            return i;
        }
    }
    -1
}
