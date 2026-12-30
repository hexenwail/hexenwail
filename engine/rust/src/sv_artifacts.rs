// SPDX-License-Identifier: GPL-2.0-or-later
//
// Inventory deltas from Hexen II sv_main.c and HexenWorld sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::msg_io::MSG_WriteByte;
use crate::sizebuf::SizeBufC;

// Each bit announces one nonzero byte, least significant byte first.
#[forbid(unsafe_code)]
pub(crate) fn presence(mask: i32) -> i32 {
    let mut bits = 0;
    for (i, byte) in mask.to_le_bytes().into_iter().enumerate() {
        if byte != 0 {
            bits |= 1 << i;
        }
    }
    bits
}

#[forbid(unsafe_code)]
fn mask_bytes(emit: &mut impl FnMut(i32), mask: i32) {
    for byte in mask.to_le_bytes() {
        if byte != 0 {
            emit(i32::from(byte));
        }
    }
}

#[forbid(unsafe_code)]
fn masks(msg: &mut impl FnMut(i32), sc1: i32, sc2: i32) {
    msg(presence(sc1) | (presence(sc2) << 4));
    mask_bytes(msg, sc1);
    mask_bytes(msg, sc2);
}

/// # Safety
/// `msg` must be a live, exclusively writable engine sizebuf with storage
/// and overflow policy valid for all the emitted bytes.
#[cfg(feature = "sv_main_datagram")]
pub(crate) unsafe fn write_mask_bytes(msg: *mut SizeBufC, mask: i32) {
    // SAFETY: the caller provides the sizebuf for the whole synchronous walk.
    mask_bytes(&mut |byte| unsafe { MSG_WriteByte(msg, byte) }, mask);
}

/// # Safety
/// Same buffer contract as `write_mask_bytes`, including the presence byte.
pub(crate) unsafe fn write_masks(msg: *mut SizeBufC, sc1: i32, sc2: i32) {
    // SAFETY: no buffer reference is held over a message write.
    masks(&mut |byte| unsafe { MSG_WriteByte(msg, byte) }, sc1, sc2);
}

// Compare before converting to wire values. In particular, the int fields
// (camera and puzzle string IDs) must never pass through a float comparison.
#[forbid(unsafe_code)]
#[inline]
pub(crate) fn mark<T: PartialEq>(mask: &mut i32, bit: i32, current: T, old: T) {
    if current != old {
        *mask |= bit;
    }
}

// The visitor rows below expand inside each host's adapter. They deliberately
// require the caller's unsafe block for field reads and message writes.
// Both passes walk the same runs in wire order. Each row gives the HW bit,
// mask, H2 bit index, H2 member, HW offset name, storage type and encoding.
// The gaps are local: H2 weapon vs HW teleport, and H2 haste/tome timers.
macro_rules! stats {
    ($visit:ident, $sc1:ident) => {
        $visit!(sc1_health, $sc1, 0, health, v_health, f32, short);
        $visit!(sc1_level, $sc1, 1, level, v_level, f32, byte);
        $visit!(sc1_intelligence, $sc1, 2, intelligence, v_intelligence, f32, byte);
        $visit!(sc1_wisdom, $sc1, 3, wisdom, v_wisdom, f32, byte);
        $visit!(sc1_strength, $sc1, 4, strength, v_strength, f32, byte);
        $visit!(sc1_dexterity, $sc1, 5, dexterity, v_dexterity, f32, byte);
    };
}

macro_rules! mana_experience {
    ($visit:ident, $sc1:ident) => {
        $visit!(sc1_bluemana, $sc1, 7, bluemana, v_bluemana, f32, byte);
        $visit!(sc1_greenmana, $sc1, 8, greenmana, v_greenmana, f32, byte);
        $visit!(sc1_experience, $sc1, 9, experience, v_experience, f32, long);
    };
}

// Wire order, not struct order. Only H2 needs the extended inventory item ID.
macro_rules! artifact_counts {
    ($visit:ident) => {
        $visit!(sc1_cnt_torch, cnt_torch, 1);
        $visit!(sc1_cnt_h_boost, cnt_h_boost, 2);
        $visit!(sc1_cnt_sh_boost, cnt_sh_boost, 3);
        $visit!(sc1_cnt_mana_boost, cnt_mana_boost, 4);
        $visit!(sc1_cnt_teleport, cnt_teleport, 5);
        $visit!(sc1_cnt_tome, cnt_tome, 6);
        $visit!(sc1_cnt_summon, cnt_summon, 7);
        $visit!(sc1_cnt_invisibility, cnt_invisibility, 8);
        $visit!(sc1_cnt_glyph, cnt_glyph, 9);
        $visit!(sc1_cnt_haste, cnt_haste, 10);
        $visit!(sc1_cnt_blast, cnt_blast, 11);
        $visit!(sc1_cnt_polymorph, cnt_polymorph, 12);
        $visit!(sc1_cnt_flight, cnt_flight, 13);
        $visit!(sc1_cnt_cubeofforce, cnt_cubeofforce, 14);
        $visit!(sc1_cnt_invincibility, cnt_invincibility, 15);
    };
}

// Artifact and ring status are floats on H2's wire and bytes on HW's.
macro_rules! equipment {
    ($visit:ident, $sc1:ident, $sc2:ident, $status:ident) => {
        $visit!(sc1_artifact_active, $sc1, 25, artifact_active, v_artifact_active, f32, $status);
        $visit!(sc1_artifact_low, $sc1, 26, artifact_low, v_artifact_low, f32, $status);
        $visit!(sc1_movetype, $sc1, 27, movetype, v_movetype, f32, byte);
        $visit!(sc1_cameramode, $sc1, 28, cameramode, v_cameramode, i32, camera);
        $visit!(sc1_hasted, $sc1, 29, hasted, v_hasted, f32, float);
        $visit!(sc1_inventory, $sc1, 30, inventory, v_inventory, f32, byte);
        $visit!(sc1_rings_active, $sc1, 31, rings_active, v_rings_active, f32, $status);
        $visit!(sc2_rings_low, $sc2, 0, rings_low, v_rings_low, f32, $status);
        $visit!(sc2_amulet, $sc2, 1, armor_amulet, v_armor_amulet, f32, byte);
        $visit!(sc2_bracer, $sc2, 2, armor_bracer, v_armor_bracer, f32, byte);
        $visit!(sc2_breastplate, $sc2, 3, armor_breastplate, v_armor_breastplate, f32, byte);
        $visit!(sc2_helmet, $sc2, 4, armor_helmet, v_armor_helmet, f32, byte);
        $visit!(sc2_flight_t, $sc2, 5, ring_flight, v_ring_flight, f32, byte);
        $visit!(sc2_water_t, $sc2, 6, ring_water, v_ring_water, f32, byte);
        $visit!(sc2_turning_t, $sc2, 7, ring_turning, v_ring_turning, f32, byte);
        $visit!(sc2_regen_t, $sc2, 8, ring_regeneration, v_ring_regeneration, f32, byte);
    };
}

macro_rules! puzzles_and_limits {
    ($visit:ident, $sc2:ident) => {
        $visit!(sc2_puzzle1, $sc2, 11, puzzle_inv1, v_puzzle_inv1, i32, puzzle);
        $visit!(sc2_puzzle2, $sc2, 12, puzzle_inv2, v_puzzle_inv2, i32, puzzle);
        $visit!(sc2_puzzle3, $sc2, 13, puzzle_inv3, v_puzzle_inv3, i32, puzzle);
        $visit!(sc2_puzzle4, $sc2, 14, puzzle_inv4, v_puzzle_inv4, i32, puzzle);
        $visit!(sc2_puzzle5, $sc2, 15, puzzle_inv5, v_puzzle_inv5, i32, puzzle);
        $visit!(sc2_puzzle6, $sc2, 16, puzzle_inv6, v_puzzle_inv6, i32, puzzle);
        $visit!(sc2_puzzle7, $sc2, 17, puzzle_inv7, v_puzzle_inv7, i32, puzzle);
        $visit!(sc2_puzzle8, $sc2, 18, puzzle_inv8, v_puzzle_inv8, i32, puzzle);
        $visit!(sc2_maxhealth, $sc2, 19, max_health, v_max_health, f32, short);
        $visit!(sc2_maxmana, $sc2, 20, max_mana, v_max_mana, f32, byte);
        $visit!(sc2_flags, $sc2, 21, flags, v_flags, f32, float);
    };
}

// Invoked only after testing the bit, including the PR_GetString lookup.
macro_rules! write_field {
    (byte, $msg:expr, $value:expr) => { MSG_WriteByte($msg, cvt_c($value)) };
    (short, $msg:expr, $value:expr) => { MSG_WriteShort($msg, cvt_c($value)) };
    (long, $msg:expr, $value:expr) => { MSG_WriteLong($msg, cvt_c($value)) };
    (float, $msg:expr, $value:expr) => { MSG_WriteFloat($msg, $value) };
    (camera, $msg:expr, $value:expr) => { MSG_WriteByte($msg, $value) };
    (puzzle, $msg:expr, $value:expr) => { MSG_WriteString($msg, PR_GetString($value)) };
}

pub(crate) use {artifact_counts, equipment, mana_experience, puzzles_and_limits, stats, write_field};
