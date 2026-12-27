// SPDX-License-Identifier: GPL-2.0-or-later
//
// SC1 artifact counts from Hexen II sv_main.c and HexenWorld sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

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
