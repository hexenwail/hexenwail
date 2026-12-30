// SPDX-License-Identifier: GPL-2.0-or-later
// Player button fields from Hexen II and HexenWorld's sv_user.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::c_int;

pub(super) struct Buttons(pub c_int);

impl Buttons {
    pub fn attack(&self) -> f32 {
        (self.0 & 1) as f32
    }

    pub fn jump(&self) -> f32 {
        ((self.0 >> 1) & 1) as f32
    }

    // Each host supplies its own conversion of the QuakeC float to an int.
    pub fn flags2(&self, old: c_int, mask: c_int, force_crouch: bool) -> f32 {
        let crouch = self.0 & 4 != 0 || force_crouch;
        (if crouch { old | mask } else { old & !mask }) as f32
    }
}
