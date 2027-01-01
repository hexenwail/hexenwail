// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

const MASK: i32 = 15;

// H2 prints and sends the signed high part of the whole cvar or query
// response, even when the value doesn't fit in a byte.
pub(crate) fn raw_components(packed: i32) -> (i32, i32) {
    (packed >> 4, packed & MASK)
}

// HW connect/setinfo and H2 palette diagnostics use just the two nibbles.
pub(crate) fn color_components(packed: i32) -> (i32, i32) {
    let (top, bottom) = raw_components(packed);
    (top & MASK, bottom)
}

// Both callers validate before packing: HW selects palette ramps, while
// the color command accepts a wider range.
pub(crate) fn pack(top: i32, bottom: i32) -> i32 {
    (top << 4) | bottom
}

pub(crate) fn from_command(first: i32, second: Option<i32>) -> i32 {
    let component = |n: i32| (n & MASK).min(13);
    let top = component(first);
    pack(top, second.map_or(top, component))
}

pub(crate) fn team(packed: i32) -> f32 {
    let (_, bottom) = raw_components(packed);
    (bottom + 1) as f32
}
