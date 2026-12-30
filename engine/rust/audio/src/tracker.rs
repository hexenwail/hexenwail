// SPDX-License-Identifier: GPL-2.0-or-later
// Output formats from engine/h2shared/snd_xmp.c and snd_timidity.c.
// Copyright (C) 2016 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2010-2026 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

// The surround harness appends C entry points outside this safe module.
#[forbid(unsafe_code)]
mod output {
    // The mixer places music on the front pair. Advertising the surround
    // device count for a stereo stream causes BGM_UpdateStream to stall (#22).
    fn music_channels(channels: i32) -> i32 {
        channels.min(2)
    }

    #[cfg(feature = "xmp")]
    pub struct Format {
        pub rate: i32,
        pub channels: i32,
        pub flags: i32,
    }

    #[cfg(feature = "xmp")]
    pub fn format(speed: i32, channels: i32, bits: i32, version: u32) -> Format {
        const MONO: i32 = 4;
        const UNSIGNED_8: i32 = 1 | 2;
        let max = if version >= 0x040700 { 768000 } else { 49170 };
        let rate = match speed {
            ..4000 => 11025,
            rate if rate > max => 44100,
            rate => rate,
        };
        let channels = music_channels(channels);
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

    #[cfg(feature = "timidity")]
    pub const MIDI_BUFFER_SIZE: usize = 4096;

    // libs/timidity/timidity.h: buffer_size is in sample frames, not bytes.
    #[cfg(feature = "timidity")]
    #[repr(C)]
    pub struct MidSongOptions {
        pub rate: i32,
        format: u16,
        pub channels: u8,
        _pad: u8,
        buffer_size: u16,
        _reserved: u16,
    }

    #[cfg(feature = "timidity")]
    impl MidSongOptions {
        pub fn new(rate: i32, channels: i32, bits: i32) -> Self {
            let channels = music_channels(channels) as u8;
            let width = bits / 8;
            let format = if width == 1 {
                0x0008 // MID_AUDIO_U8
            } else if cfg!(target_endian = "big") {
                0x9010 // MID_AUDIO_S16MSB
            } else {
                0x8010 // MID_AUDIO_S16LSB
            };
            Self {
                rate,
                format,
                channels,
                _pad: 0,
                buffer_size: (MIDI_BUFFER_SIZE / (width as usize * channels as usize)) as u16,
                _reserved: 0,
            }
        }
    }
}

pub use output::*;
