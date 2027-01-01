// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II mod settings from engine/h2shared/pr_edict.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2027 Hexenwail contributors.

use crate::cvar::{CvarC, Cvar_RegisterVariable, CVAR_ARCHIVE};

// PR_LatchGamecode snapshots the preference at the start of a campaign.
#[no_mangle]
pub static mut sv_gamecode: CvarC = CvarC::new(c"sv_gamecode", c"1", CVAR_ARCHIVE);

// Mods read these by name. PR_Init registers nomonsters separately, before
// the entity trace commands. Only the saved slots survive a config reload.
#[no_mangle]
pub static mut nomonsters: CvarC = CvarC::new(c"nomonsters", c"0", 0);
#[no_mangle]
pub static mut gamecfg: CvarC = CvarC::new(c"gamecfg", c"0", 0);
#[no_mangle]
pub static mut savedgamecfg: CvarC = CvarC::new(c"savedgamecfg", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut scratch1: CvarC = CvarC::new(c"scratch1", c"0", 0);
#[no_mangle]
pub static mut scratch2: CvarC = CvarC::new(c"scratch2", c"0", 0);
#[no_mangle]
pub static mut scratch3: CvarC = CvarC::new(c"scratch3", c"0", 0);
#[no_mangle]
pub static mut scratch4: CvarC = CvarC::new(c"scratch4", c"0", 0);
#[no_mangle]
pub static mut saved1: CvarC = CvarC::new(c"saved1", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut saved2: CvarC = CvarC::new(c"saved2", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut saved3: CvarC = CvarC::new(c"saved3", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut saved4: CvarC = CvarC::new(c"saved4", c"0", CVAR_ARCHIVE);

/// # Safety
/// Call once from PR_Init on the host thread with the cvar registry live.
#[no_mangle]
pub unsafe extern "C" fn PR_RegisterGameCvars() {
    // SAFETY: The registry links these writable static nodes by address.
    // Prepending in PR_Init order preserves enumeration and config output.
    unsafe {
        Cvar_RegisterVariable(&raw mut gamecfg);
        Cvar_RegisterVariable(&raw mut savedgamecfg);
        Cvar_RegisterVariable(&raw mut scratch1);
        Cvar_RegisterVariable(&raw mut scratch2);
        Cvar_RegisterVariable(&raw mut scratch3);
        Cvar_RegisterVariable(&raw mut scratch4);
        Cvar_RegisterVariable(&raw mut saved1);
        Cvar_RegisterVariable(&raw mut saved2);
        Cvar_RegisterVariable(&raw mut saved3);
        Cvar_RegisterVariable(&raw mut saved4);
    }
}
