// SPDX-License-Identifier: GPL-2.0-or-later
// libxmp output format from engine/h2shared/snd_xmp.c.
// Copyright (C) 2016 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

pub struct Format {
    pub rate: i32,
    pub channels: i32,
    pub flags: i32,
}

// The mixer places music on the front pair. Advertising the surround
// device count for a stereo stream causes BGM_UpdateStream to stall (#22).
pub fn format(speed: i32, channels: i32, bits: i32, version: u32) -> Format {
    const MONO: i32 = 4;
    const UNSIGNED_8: i32 = 1 | 2;
    let max = if version >= 0x040700 { 768000 } else { 49170 };
    let rate = match speed {
        ..4000 => 11025,
        rate if rate > max => 44100,
        rate => rate,
    };
    let channels = channels.min(2);
    let mut flags = 0;
    if channels == 1 {
        flags |= MONO;
    }
    if bits == 8 {
        flags |= UNSIGNED_8;
    }
    Format {
        rate,
        channels,
        flags,
    }
}
