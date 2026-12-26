// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

/// Hexen II fire lights get a fixed tint rather than a texture sample.
pub fn fire_colour(class: &[u8]) -> Option<[i32; 3]> {
    let fire = class.get(..11).is_some_and(|s| {
        s.eq_ignore_ascii_case(b"light_flame") || s.eq_ignore_ascii_case(b"light_torch")
    }) || class.eq_ignore_ascii_case(b"light_gem")
        || class.eq_ignore_ascii_case(b"light_candle")
        || class.eq_ignore_ascii_case(b"light_lantern");
    fire.then_some([255, 128, 64])
}
