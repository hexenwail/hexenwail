// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Hexen II and HexenWorld effects.h number the mission pack differently.

#![forbid(unsafe_code)]

// The integrated client uses H2 numbers, then appends HW-only renderers.
// IDs 50 and 51 alias existing renderers rather than taking new slots.
pub(super) const fn client_id(wire: i32) -> i32 {
    match wire {
        1..=41 => wire,
        42..=49 => wire + 21,
        50 => 15, // small explosion
        51 => 13, // small blue flash
        52..=56 => wire + 19,
        57..=66 => wire - 12,
        67..=73 => wire - 11, // skip H2's CE_CHUNK
        74 => 42, // HW moved CE_FLAMESTREAM to the end
        _ => 0,
    }
}
