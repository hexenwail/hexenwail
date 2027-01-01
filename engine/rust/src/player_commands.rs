// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

#[cfg(any(feature = "sv_main_init", feature = "sv_ucmd_hw", not(feature = "sv_ccmds_hw")))]
pub(crate) fn already_dead(health: f32, deadflag: f32) -> bool {
    const DEAD_NO: f32 = 0.0;
    health <= 0.0 && deadflag != DEAD_NO
}

#[cfg(any(feature = "sv_main_init", feature = "sv_ccmds_hw"))]
pub(crate) mod cheats {
    use core::ffi::CStr;

    // Report the bit that survived storage in a QC float, not the integer XOR.
    // H2 and HW differ in how they convert out-of-range floats.
    pub(crate) fn toggle_flag(flags: &mut f32, mask: i32, cast: impl Fn(f32) -> i32) -> bool {
        *flags = (cast(*flags) ^ mask) as f32;
        cast(*flags) & mask != 0
    }

    pub(crate) fn god(flags: &mut f32, cast: impl Fn(f32) -> i32) -> &'static CStr {
        let on = toggle_flag(flags, crate::world_consts::FL_GODMODE, cast);
        if on { c"godmode ON\n" } else { c"godmode OFF\n" }
    }

    pub(crate) fn noclip(movetype: &mut f32) -> &'static CStr {
        use crate::movetypes::qc::{NOCLIP, WALK};
        let on = *movetype != NOCLIP;
        *movetype = if on { NOCLIP } else { WALK };
        if on { c"noclip ON\n" } else { c"noclip OFF\n" }
    }

    // Touch only the requested field. H2 parses the amount only for health;
    // HW already read it after selecting the player by userid.
    pub(crate) fn give<'a>(
        key: u8,
        cast: impl FnOnce(f32) -> i32,
        items: impl FnOnce() -> &'a mut f32,
        give_health: impl FnOnce(),
    ) {
        const IT_SHOTGUN: i32 = 1;
        match key {
            b'2'..=b'9' => {
                let mask = IT_SHOTGUN << (key - b'2');
                let items = items();
                *items = (cast(*items) | mask) as f32;
            }
            b'h' => give_health(),
            _ => {} // Includes Quake's unused ammo keys.
        }
    }
}
