// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II server settings from hexen2/sv_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;

// Host cvars are shared with the console and can change during a callback.
extern "C" {
    pub static mut coop: CvarC;
    pub static mut deathmatch: CvarC;
}

// Isolated replays supply per-case objects. Production registers these same
// addresses with the console and exposes them to the remaining C callers.
#[cfg(feature = "engine_storage")]
mod storage {
    use super::CvarC;
    use crate::cvar::{CVAR_ARCHIVE, CVAR_ROM};

    #[no_mangle]
    pub static mut sv_sound_distance: CvarC = CvarC::new(c"sv_sound_distance", c"800", 0);
    #[no_mangle]
    pub static mut sv_update_player: CvarC = CvarC::new(c"sv_update_player", c"1", CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut sv_update_monsters: CvarC =
        CvarC::new(c"sv_update_monsters", c"1", CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut sv_update_missiles: CvarC =
        CvarC::new(c"sv_update_missiles", c"1", CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut sv_update_misc: CvarC = CvarC::new(c"sv_update_misc", c"1", CVAR_ARCHIVE);

    // Prefer nearby, large entities when the packet fills. Zero restores edict order.
    #[no_mangle]
    pub static mut sv_netsort: CvarC = CvarC::new(c"sv_netsort", c"1", 0);

    // Read-only HexenC engine probe. SV_Init stamps the build number.
    #[no_mangle]
    pub static mut hexenwail_version: CvarC = CvarC::new(c"hexenwail", c"0", CVAR_ROM);
    #[no_mangle]
    pub static mut max_edicts: CvarC = CvarC::new(c"max_edicts", c"16384", 0);

    // Zero uses the protocol limit. Never persist a per-link packet cap.
    #[no_mangle]
    pub static mut sv_maxdatagram: CvarC = CvarC::new(c"sv_maxdatagram", c"0", 0);

    // Compatibility query only; cheat commands still enforce their own gates.
    #[no_mangle]
    pub static mut sv_cheats: CvarC = CvarC::new(c"sv_cheats", c"0", 0);
    #[no_mangle]
    pub static mut sv_ce_scale: CvarC = CvarC::new(c"sv_ce_scale", c"0", CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut sv_ce_max_size: CvarC = CvarC::new(c"sv_ce_max_size", c"0", CVAR_ARCHIVE);

    #[no_mangle]
    pub static mut sv_kingofhill: i32 = 0;
    #[no_mangle]
    pub static mut info_mask: u32 = 0;
    #[no_mangle]
    pub static mut info_mask2: u32 = 0;
    #[no_mangle]
    pub static mut sv_datagram_dropped: i32 = 0;
}

#[cfg(feature = "engine_storage")]
pub use storage::*;

#[cfg(not(feature = "engine_storage"))]
extern "C" {
    pub static mut max_edicts: CvarC;
    pub static mut sv_cheats: CvarC;
    pub static mut hexenwail_version: CvarC;
    pub static mut sv_sound_distance: CvarC;
    pub static mut sv_ce_scale: CvarC;
    pub static mut sv_ce_max_size: CvarC;
    pub static mut sv_update_player: CvarC;
    pub static mut sv_update_monsters: CvarC;
    pub static mut sv_update_missiles: CvarC;
    pub static mut sv_update_misc: CvarC;
    pub static mut sv_netsort: CvarC;
    pub static mut sv_maxdatagram: CvarC;
    pub static mut sv_kingofhill: i32;
    pub static mut info_mask: u32;
    pub static mut info_mask2: u32;
    pub static mut sv_datagram_dropped: i32;
}
