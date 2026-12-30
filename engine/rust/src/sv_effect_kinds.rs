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

// Only 1..=41 have the same numbers. The patterns below also use mission
// pack names, which resolve to each server's own constants at the match.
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
macro_rules! common_explosion {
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
    };
}

/// Flashes use Flash.origin.
macro_rules! common_flash {
    () => {
        CE_WHITE_FLASH | CE_BLUE_FLASH | CE_SM_BLUE_FLASH | CE_RED_FLASH
    };
}

pub(super) use {common_explosion, common_flash, common_smoke_qc, smoke, smoke_mp};
