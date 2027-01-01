// SPDX-License-Identifier: GPL-2.0-or-later
//
// Server effect IDs and families from Hexen II and HexenWorld's effects.h
// and sv_effect.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::c_int;

// Only 1..=41 have the same numbers on both servers.
pub(super) const CE_RAIN: c_int = 1;
pub(super) const CE_FOUNTAIN: c_int = 2;
pub(super) const CE_QUAKE: c_int = 3;
pub(super) const CE_WHITE_SMOKE: c_int = 4;
pub(super) const CE_BLUESPARK: c_int = 5;
pub(super) const CE_YELLOWSPARK: c_int = 6;
pub(super) const CE_SM_CIRCLE_EXP: c_int = 7;
pub(super) const CE_BG_CIRCLE_EXP: c_int = 8;
pub(super) const CE_SM_WHITE_FLASH: c_int = 9;
pub(super) const CE_WHITE_FLASH: c_int = 10;
pub(super) const CE_YELLOWRED_FLASH: c_int = 11;
pub(super) const CE_BLUE_FLASH: c_int = 12;
pub(super) const CE_SM_BLUE_FLASH: c_int = 13;
pub(super) const CE_RED_FLASH: c_int = 14;
pub(super) const CE_SM_EXPLOSION: c_int = 15;
pub(super) const CE_LG_EXPLOSION: c_int = 16;
pub(super) const CE_FLOOR_EXPLOSION: c_int = 17;
pub(super) const CE_RIDER_DEATH: c_int = 18;
pub(super) const CE_BLUE_EXPLOSION: c_int = 19;
pub(super) const CE_GREEN_SMOKE: c_int = 20;
pub(super) const CE_GREY_SMOKE: c_int = 21;
pub(super) const CE_RED_SMOKE: c_int = 22;
pub(super) const CE_SLOW_WHITE_SMOKE: c_int = 23;
pub(super) const CE_REDSPARK: c_int = 24;
pub(super) const CE_GREENSPARK: c_int = 25;
pub(super) const CE_TELESMK1: c_int = 26;
pub(super) const CE_TELESMK2: c_int = 27;
pub(super) const CE_ICEHIT: c_int = 28;
pub(super) const CE_MEDUSA_HIT: c_int = 29;
pub(super) const CE_MEZZO_REFLECT: c_int = 30;
pub(super) const CE_FLOOR_EXPLOSION2: c_int = 31;
pub(super) const CE_XBOW_EXPLOSION: c_int = 32;
pub(super) const CE_NEW_EXPLOSION: c_int = 33;
pub(super) const CE_MAGIC_MISSILE_EXPLOSION: c_int = 34;
pub(super) const CE_GHOST: c_int = 35;
pub(super) const CE_BONE_EXPLOSION: c_int = 36;
pub(super) const CE_REDCLOUD: c_int = 37;
pub(super) const CE_TELEPORTERPUFFS: c_int = 38;
pub(super) const CE_TELEPORTERBODY: c_int = 39;
pub(super) const CE_BONESHARD: c_int = 40;
pub(super) const CE_BONESHRAPNEL: c_int = 41;

#[path = "effect_ids.rs"]
mod ids;

// Both servers select their own mission-pack numbers at compile time.
// Only shared effects use this conversion, never HW-only renderer aliases.
const fn mission_id(hw: c_int) -> c_int {
    if cfg!(feature = "sv_effect_hw") { hw } else { ids::client_id(hw) }
}

pub(super) const CE_FLAMESTREAM: c_int = mission_id(74);
pub(super) const CE_BLDRN_EXPL: c_int = mission_id(57);
pub(super) const CE_ACID_MUZZFL: c_int = mission_id(58);
pub(super) const CE_ACID_HIT: c_int = mission_id(59);
pub(super) const CE_FIREWALL_SMALL: c_int = mission_id(60);
pub(super) const CE_FIREWALL_MEDIUM: c_int = mission_id(61);
pub(super) const CE_FIREWALL_LARGE: c_int = mission_id(62);
pub(super) const CE_LBALL_EXPL: c_int = mission_id(63);
pub(super) const CE_ACID_SPLAT: c_int = mission_id(64);
pub(super) const CE_ACID_EXPL: c_int = mission_id(65);
pub(super) const CE_FBOOM: c_int = mission_id(66);
pub(super) const CE_BOMB: c_int = mission_id(67);
pub(super) const CE_BRN_BOUNCE: c_int = mission_id(68);
pub(super) const CE_LSHOCK: c_int = mission_id(69);
pub(super) const CE_FLAMEWALL: c_int = mission_id(70);
pub(super) const CE_FLAMEWALL2: c_int = mission_id(71);
pub(super) const CE_FLOOR_EXPLOSION3: c_int = mission_id(72);
pub(super) const CE_ONFIRE: c_int = mission_id(73);

/// QC supplies the frame length. HW adds its ripple to this group.
macro_rules! common_smoke_qc {
    () => {
        CE_WHITE_SMOKE
            | CE_GREEN_SMOKE
            | CE_GREY_SMOKE
            | CE_RED_SMOKE
            | CE_SLOW_WHITE_SMOKE
            | CE_TELESMK1
            | CE_TELESMK2
            | CE_GHOST
            | CE_REDCLOUD
    };
}

/// QC supplies the frame instead; the frame length is fixed at 0.05.
macro_rules! smoke_mp {
    () => {
        CE_ACID_MUZZFL | CE_FLAMESTREAM | CE_FLAMEWALL | CE_FLAMEWALL2 | CE_ONFIRE
    };
}

/// Wire and save use both groups from the server's SV_ParseEffect.
macro_rules! smoke {
    () => {
        smoke_qc!() | smoke_mp!()
    };
}

/// Sprite explosions and sparks use Smoke.origin, even the two named flashes.
macro_rules! explosion {
    () => {
        CE_SM_WHITE_FLASH
            | CE_YELLOWRED_FLASH
            | CE_BLUESPARK
            | CE_YELLOWSPARK
            | CE_SM_CIRCLE_EXP
            | CE_BG_CIRCLE_EXP
            | CE_SM_EXPLOSION
            | CE_LG_EXPLOSION
            | CE_FLOOR_EXPLOSION
            | CE_BLUE_EXPLOSION
            | CE_REDSPARK
            | CE_GREENSPARK
            | CE_ICEHIT
            | CE_MEDUSA_HIT
            | CE_MEZZO_REFLECT
            | CE_FLOOR_EXPLOSION2
            | CE_XBOW_EXPLOSION
            | CE_NEW_EXPLOSION
            | CE_MAGIC_MISSILE_EXPLOSION
            | CE_BONE_EXPLOSION
            | CE_BLDRN_EXPL
            | CE_ACID_HIT
            | CE_ACID_SPLAT
            | CE_ACID_EXPL
            | CE_LBALL_EXPL
            | CE_FIREWALL_SMALL
            | CE_FIREWALL_MEDIUM
            | CE_FIREWALL_LARGE
            | CE_FBOOM
            | CE_BOMB
            | CE_BRN_BOUNCE
            | CE_LSHOCK
            | EXTRA_EXPLOSION
    };
}

/// Flashes use Flash.origin.
macro_rules! common_flash {
    () => {
        CE_WHITE_FLASH | CE_BLUE_FLASH | CE_SM_BLUE_FLASH | CE_RED_FLASH
    };
}

// HW tests CE_FLOOR_EXPLOSION3 for visibility but has no payload for it.
#[cfg(feature = "sv_effect_h2")]
pub(super) const EXTRA_EXPLOSION: c_int = CE_FLOOR_EXPLOSION3;
#[cfg(feature = "sv_effect_hw")]
pub(super) const EXTRA_EXPLOSION: c_int = super::CE_SM_EXPLOSION2;

// HW sends BONESHARD as a simple missile and gives its spin layout to BONEBALL.
#[cfg(feature = "sv_effect_h2")]
macro_rules! spinning_missile {
    () => { CE_BONESHRAPNEL | CE_BONESHARD };
}
#[cfg(feature = "sv_effect_hw")]
macro_rules! spinning_missile {
    () => { CE_BONESHRAPNEL | CE_HWBONEBALL };
}

// All missiles share motion and expiry. Only the spinning subset appends
// angle and angular velocity to its wire and save records.
#[cfg(feature = "sv_effect_h2")]
pub(super) use spinning_missile as missile;
#[cfg(feature = "sv_effect_hw")]
macro_rules! missile {
    () => {
        spinning_missile!() | CE_BONESHARD | CE_HWRAVENSTAFF | CE_HWMISSILESTAR
            | CE_HWEIDOLONSTAR | CE_HWRAVENPOWER
    };
}
#[cfg(feature = "sv_effect_hw")]
pub(super) use missile;

#[cfg(feature = "sv_effect_hw")]
macro_rules! smoke_qc {
    () => { common_smoke_qc!() | CE_RIPPLE };
}
#[cfg(feature = "sv_effect_hw")]
macro_rules! flash {
    () => { common_flash!() | CE_HWSPLITFLASH };
}

#[cfg(feature = "sv_effect_h2")]
pub(super) use {common_flash as flash, common_smoke_qc as smoke_qc};
#[cfg(feature = "sv_effect_hw")]
pub(super) use {common_flash, common_smoke_qc, flash, smoke_qc};
pub(super) use {explosion, smoke, smoke_mp, spinning_missile};
