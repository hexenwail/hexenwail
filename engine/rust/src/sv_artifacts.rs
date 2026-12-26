// SPDX-License-Identifier: GPL-2.0-or-later
//
// SC1 artifact counts from Hexen II sv_main.c and HexenWorld sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

// Wire order, not struct order. The caller resolves each field and bit
// against its target facts. Only H2 needs the extended inventory item ID.
macro_rules! artifact_counts {
    ($visit:ident) => {
        $visit!(sc1_cnt_torch, v_cnt_torch, 1);
        $visit!(sc1_cnt_h_boost, v_cnt_h_boost, 2);
        $visit!(sc1_cnt_sh_boost, v_cnt_sh_boost, 3);
        $visit!(sc1_cnt_mana_boost, v_cnt_mana_boost, 4);
        $visit!(sc1_cnt_teleport, v_cnt_teleport, 5);
        $visit!(sc1_cnt_tome, v_cnt_tome, 6);
        $visit!(sc1_cnt_summon, v_cnt_summon, 7);
        $visit!(sc1_cnt_invisibility, v_cnt_invisibility, 8);
        $visit!(sc1_cnt_glyph, v_cnt_glyph, 9);
        $visit!(sc1_cnt_haste, v_cnt_haste, 10);
        $visit!(sc1_cnt_blast, v_cnt_blast, 11);
        $visit!(sc1_cnt_polymorph, v_cnt_polymorph, 12);
        $visit!(sc1_cnt_flight, v_cnt_flight, 13);
        $visit!(sc1_cnt_cubeofforce, v_cnt_cubeofforce, 14);
        $visit!(sc1_cnt_invincibility, v_cnt_invincibility, 15);
    };
}

pub(crate) use artifact_counts;
