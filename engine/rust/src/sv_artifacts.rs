// SPDX-License-Identifier: GPL-2.0-or-later
//
// Inventory deltas from Hexen II sv_main.c and HexenWorld sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::inventory_bits::{mask_slots, MASK_BYTES};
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
fn mask_bytes(emit: &mut impl FnMut(i32), mask: i32, header: i32) {
    let bytes = mask.to_le_bytes();
    for i in mask_slots(header) {
        emit(i32::from(bytes[i]));
    }
}

#[forbid(unsafe_code)]
fn masks(msg: &mut impl FnMut(i32), sc1: i32, sc2: i32) {
    let first = presence(sc1);
    let second = presence(sc2);
    msg(first | (second << MASK_BYTES));
    mask_bytes(msg, sc1, first);
    mask_bytes(msg, sc2, second);
}

/// # Safety
/// `msg` must be a live, exclusively writable engine sizebuf with storage
/// and overflow policy valid for all the emitted bytes.
#[cfg(feature = "sv_main_datagram")]
pub(crate) unsafe fn write_mask_bytes(msg: *mut SizeBufC, mask: i32, header: i32) {
    // SAFETY: the caller provides the sizebuf for the whole synchronous walk.
    mask_bytes(&mut |byte| unsafe { MSG_WriteByte(msg, byte) }, mask, header);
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
// Both passes walk the same runs in wire order. Each row gives the bit,
// mask, H2 member, HW offset name, storage type and encoding.
// The gaps are local: H2 weapon vs HW teleport, and H2 haste/tome timers.
macro_rules! stats {
    ($visit:ident, $sc1:ident) => {
        $visit!(SC1_HEALTH, $sc1, health, v_health, f32, short);
        $visit!(SC1_LEVEL, $sc1, level, v_level, f32, byte);
        $visit!(SC1_INTELLIGENCE, $sc1, intelligence, v_intelligence, f32, byte);
        $visit!(SC1_WISDOM, $sc1, wisdom, v_wisdom, f32, byte);
        $visit!(SC1_STRENGTH, $sc1, strength, v_strength, f32, byte);
        $visit!(SC1_DEXTERITY, $sc1, dexterity, v_dexterity, f32, byte);
    };
}

macro_rules! mana_experience {
    ($visit:ident, $sc1:ident) => {
        $visit!(SC1_BLUEMANA, $sc1, bluemana, v_bluemana, f32, byte);
        $visit!(SC1_GREENMANA, $sc1, greenmana, v_greenmana, f32, byte);
        $visit!(SC1_EXPERIENCE, $sc1, experience, v_experience, f32, long);
    };
}

// Counts share the same field name and byte encoding on both servers.
macro_rules! artifact_counts {
    ($visit:ident) => {
        $visit!(SC1_CNT_TORCH, cnt_torch);
        $visit!(SC1_CNT_H_BOOST, cnt_h_boost);
        $visit!(SC1_CNT_SH_BOOST, cnt_sh_boost);
        $visit!(SC1_CNT_MANA_BOOST, cnt_mana_boost);
        $visit!(SC1_CNT_TELEPORT, cnt_teleport);
        $visit!(SC1_CNT_TOME, cnt_tome);
        $visit!(SC1_CNT_SUMMON, cnt_summon);
        $visit!(SC1_CNT_INVISIBILITY, cnt_invisibility);
        $visit!(SC1_CNT_GLYPH, cnt_glyph);
        $visit!(SC1_CNT_HASTE, cnt_haste);
        $visit!(SC1_CNT_BLAST, cnt_blast);
        $visit!(SC1_CNT_POLYMORPH, cnt_polymorph);
        $visit!(SC1_CNT_FLIGHT, cnt_flight);
        $visit!(SC1_CNT_CUBEOFFORCE, cnt_cubeofforce);
        $visit!(SC1_CNT_INVINCIBILITY, cnt_invincibility);
    };
}

// Artifact and ring status are floats on H2's wire and bytes on HW's.
macro_rules! equipment {
    ($visit:ident, $sc1:ident, $sc2:ident, $status:ident) => {
        $visit!(SC1_ARTIFACT_ACTIVE, $sc1, artifact_active, v_artifact_active, f32, $status);
        $visit!(SC1_ARTIFACT_LOW, $sc1, artifact_low, v_artifact_low, f32, $status);
        $visit!(SC1_MOVETYPE, $sc1, movetype, v_movetype, f32, byte);
        $visit!(SC1_CAMERAMODE, $sc1, cameramode, v_cameramode, i32, camera);
        $visit!(SC1_HASTED, $sc1, hasted, v_hasted, f32, float);
        $visit!(SC1_INVENTORY, $sc1, inventory, v_inventory, f32, byte);
        $visit!(SC1_RINGS_ACTIVE, $sc1, rings_active, v_rings_active, f32, $status);
        $visit!(SC2_RINGS_LOW, $sc2, rings_low, v_rings_low, f32, $status);
        $visit!(SC2_AMULET, $sc2, armor_amulet, v_armor_amulet, f32, byte);
        $visit!(SC2_BRACER, $sc2, armor_bracer, v_armor_bracer, f32, byte);
        $visit!(SC2_BREASTPLATE, $sc2, armor_breastplate, v_armor_breastplate, f32, byte);
        $visit!(SC2_HELMET, $sc2, armor_helmet, v_armor_helmet, f32, byte);
        $visit!(SC2_FLIGHT_T, $sc2, ring_flight, v_ring_flight, f32, byte);
        $visit!(SC2_WATER_T, $sc2, ring_water, v_ring_water, f32, byte);
        $visit!(SC2_TURNING_T, $sc2, ring_turning, v_ring_turning, f32, byte);
        $visit!(SC2_REGEN_T, $sc2, ring_regeneration, v_ring_regeneration, f32, byte);
    };
}

macro_rules! puzzles_and_limits {
    ($visit:ident, $sc2:ident) => {
        $visit!(SC2_PUZZLE1, $sc2, puzzle_inv1, v_puzzle_inv1, i32, puzzle);
        $visit!(SC2_PUZZLE2, $sc2, puzzle_inv2, v_puzzle_inv2, i32, puzzle);
        $visit!(SC2_PUZZLE3, $sc2, puzzle_inv3, v_puzzle_inv3, i32, puzzle);
        $visit!(SC2_PUZZLE4, $sc2, puzzle_inv4, v_puzzle_inv4, i32, puzzle);
        $visit!(SC2_PUZZLE5, $sc2, puzzle_inv5, v_puzzle_inv5, i32, puzzle);
        $visit!(SC2_PUZZLE6, $sc2, puzzle_inv6, v_puzzle_inv6, i32, puzzle);
        $visit!(SC2_PUZZLE7, $sc2, puzzle_inv7, v_puzzle_inv7, i32, puzzle);
        $visit!(SC2_PUZZLE8, $sc2, puzzle_inv8, v_puzzle_inv8, i32, puzzle);
        $visit!(SC2_MAXHEALTH, $sc2, max_health, v_max_health, f32, short);
        $visit!(SC2_MAXMANA, $sc2, max_mana, v_max_mana, f32, byte);
        $visit!(SC2_FLAGS, $sc2, flags, v_flags, f32, float);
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
