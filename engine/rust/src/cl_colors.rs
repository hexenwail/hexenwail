// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

// HW connect/setinfo and H2 diagnostics need the raw pair, not palette rows.
pub(crate) fn color_components(packed: i32) -> (i32, i32) {
    ((packed >> 4) & 15, packed & 15)
}
