// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Class, effect and inventory builtins. C owns entity/string resolution,
//! diagnostics and message writes, including failures partway through a send.

use crate::c_cast::cvt_c;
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
pub extern "C" fn VM_ClassByte(class: i32, level: f32) -> i32 {
    (class << 5) | (cvt_c(level) & 31)
}

#[no_mangle]
pub extern "C" fn VM_SiegeLimit(limit: f32) -> i32 {
    cvt_c(unsafe { VM_Ceil(limit) })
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
pub unsafe extern "C" fn VM_TurnEffect(
    origin: *mut Vec3,
    velocity: *mut Vec3,
    position: *const Vec3,
    direction: *const Vec3,
) {
    *origin = *position;
    *velocity = *direction;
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

#[repr(C)]
pub union EffectValue {
    byte: i32,
    scalar: f32,
    position: *const Vec3,
}

const DONE: i32 = 0;
const BYTE: i32 = 1;
const ENTITY: i32 = 2;
const ANGLE: i32 = 3;
const COORD: i32 = 4;
const POSITION: i32 = 5;

const SCARAB: i32 = 49;
const SHEEP: i32 = 44;
const XBOW: i32 = 52;
const DRILLA: i32 = 54;

/// One payload write at a time so a failed entity lookup or message overflow
/// observes exactly the mutations which preceded it. The three-byte header is
/// unconditional, even for an effect with no payload.
#[no_mangle]
pub unsafe extern "C" fn VM_EffectWrite(
    f: &EffectFields,
    slot: *mut u8,
    kind: i32,
    parm2: *const Vec3,
    step: i32,
    out: *mut EffectValue,
) -> i32 {
    let word = |n: usize| (*parm2.add(n))[0];
    let int = |offset| slot.add(offset).cast::<i32>();
    let vector = |offset| slot.add(offset).cast::<Vec3>();
    match kind {
        SCARAB if step == 0 => {
            // Raw edict offset, *not* the entity number sent by C.
            let packed = word(0).to_bits() as i32;
            let owner = packed & 0x0fff;
            *int(f.owner) = owner;
            *int(f.material) = packed >> 12;
            *int(f.state) = if owner == 0 { 2 } else { 1 };
            ENTITY
        }
        SHEEP | XBOW | DRILLA => {
            let cmd = cvt_c(word(0));
            let drill = kind == DRILLA;
            let bolt = ((cmd >> 4) & 7) as usize;
            match step {
                0 => {
                    (*out).byte = cmd;
                    BYTE
                }
                1 if drill && cmd == 0 => {
                    (*out).position = parm2.add(1);
                    POSITION
                }
                2 if drill && cmd == 0 => {
                    (*out).byte = cvt_c(word(2));
                    BYTE
                }
                1 if !drill && cmd & 1 != 0 => {
                    *int(f.active) &= !(1 << bolt);
                    (*out).scalar = word(1);
                    COORD
                }
                _ if (drill && cmd == 0) || (!drill && cmd & 1 != 0) => DONE,
                1 | 2 => {
                    let angle = word(step as usize);
                    if drill {
                        (*vector(f.missile_angle))[step as usize - 1] = angle;
                    } else if step == 1 {
                        *vector(f.vel).add(bolt) = [angle, word(2), 0.0];
                    }
                    (*out).scalar = angle;
                    ANGLE
                }
                3 if drill || cmd & 128 != 0 => {
                    let origin = if drill {
                        vector(f.missile_origin)
                    } else {
                        *int(f.turned) |= 1 << bolt;
                        vector(f.origin).add(bolt)
                    };
                    *origin = *parm2.add(3);
                    (*out).position = origin;
                    POSITION
                }
                _ => DONE,
            }
        }
        _ => DONE,
    }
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
