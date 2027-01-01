// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

#[cfg(any(feature = "sv_main_init", feature = "sv_ucmd_hw", not(feature = "sv_ccmds_hw")))]
pub(crate) fn already_dead(health: f32, deadflag: f32, dead_no: f32) -> bool {
    health <= 0.0 && deadflag != dead_no
}

#[cfg(any(feature = "sv_main_init", feature = "sv_ccmds_hw"))]
pub(crate) mod cheats {
    // Report the bit that survived storage in a QC float, not the integer XOR.
    // H2 and HW differ in how they convert out-of-range floats.
    pub(crate) fn toggle_flag(flags: &mut f32, mask: i32, cast: impl Fn(f32) -> i32) -> bool {
        *flags = (cast(*flags) ^ mask) as f32;
        cast(*flags) & mask != 0
    }

    pub(crate) fn noclip(movetype: &mut f32) -> bool {
        use crate::movetypes::qc::{NOCLIP, WALK};
        let on = *movetype != NOCLIP;
        *movetype = if on { NOCLIP } else { WALK };
        on
    }

    pub(crate) enum Give {
        Item(i32),
        Health,
        Ignore,
    }

    pub(crate) fn give(key: u8, first_weapon: i32) -> Give {
        match key {
            b'2'..=b'9' => Give::Item(first_weapon << (key - b'2')),
            b'h' => Give::Health,
            _ => Give::Ignore, // Includes Quake's unused ammo keys.
        }
    }
}
