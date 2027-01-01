// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// H2 stream identities after HW wire translation, shared with generated beams.

// The wire decoder and HW map cache fill the same ordered model slots.
pub(crate) type Layers<T> = [T; 4];
pub(crate) type Models = Layers<*mut u8>;

pub(crate) const ATTACHED: i32 = 16;
pub(crate) const SMALL: i32 = 24;
pub(crate) const CHAIN: i32 = 25;
pub(crate) const SUNSTAFF1: i32 = 26;
pub(crate) const SUNSTAFF2: i32 = 27;
pub(crate) const LIGHTNING: i32 = 28;
pub(crate) const COLOR: i32 = 29;
pub(crate) const ICE: i32 = 30;
pub(crate) const GAZE: i32 = 31;
pub(crate) const FAMINE: i32 = 32;
pub(crate) const CHAIN_MODEL: &core::ffi::CStr = c"models/stchain.mdl";
