// SPDX-License-Identifier: GPL-2.0-or-later
//
// Inventory masks and artifact counts from Hexen II sv_main.c and HexenWorld sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::msg_io::MSG_WriteByte;
use crate::sizebuf::SizeBufC;

// Each bit announces one nonzero byte, least significant byte first.
pub(crate) fn presence(mask: i32) -> i32 {
    let mut bits = 0;
    for (i, byte) in mask.to_le_bytes().into_iter().enumerate() {
        if byte != 0 {
            bits |= 1 << i;
        }
    }
    bits
}

pub(crate) unsafe fn write_mask_bytes(msg: *mut SizeBufC, mask: i32) {
    for byte in mask.to_le_bytes() {
        if byte != 0 {
            MSG_WriteByte(msg, i32::from(byte));
        }
    }
}

pub(crate) unsafe fn write_masks(msg: *mut SizeBufC, sc1: i32, sc2: i32) {
    MSG_WriteByte(msg, presence(sc1) | (presence(sc2) << 4));
    write_mask_bytes(msg, sc1);
    write_mask_bytes(msg, sc2);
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

pub(crate) use artifact_counts;
