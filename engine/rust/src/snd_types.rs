// SPDX-License-Identifier: GPL-2.0-or-later
// Shared mixer/playback ABI from engine/h2shared/q_sound.h and snd_pan_math.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

pub const MAX_CHANNELS: usize = 2048;
pub const MAX_RAW_SAMPLES: usize = 8192;
pub const SND_MAX_OUTPUT_CHANNELS: usize = 8;
pub const SND_EXTRA_CHANNELS: usize = SND_MAX_OUTPUT_CHANNELS - 2;

pub type Sfx = core::ffi::c_void;

// Only the effect loader and the playback client need the contents of sfx_t.
// The mixer and playback policy also build without the zone allocator.
#[cfg(feature = "zone")]
#[repr(C)]
pub struct Effect {
    pub name: [core::ffi::c_char; 64],
    pub cache: crate::zone::CacheUserC,
}

// q_sound.h sfxcache_t up to the variable-length, native-endian PCM payload.
#[repr(C)]
pub struct Cache {
    pub length: i32,
    pub loopstart: i32,
    pub speed: i32,
    pub width: i32,
    pub stereo: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct SamplePair {
    pub left: i32,
    pub right: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Dma {
    pub channels: i32,
    pub samples: i32,
    pub submission_chunk: i32,
    pub samplepos: i32,
    pub samplebits: i32,
    pub signed8: i32,
    pub speed: i32,
    pub buffer: *mut u8,
}

// The device publishes one descriptor; the engine thread owns both frame
// cursors. Standalone mixer, driver and codec hosts provide the same slots.
pub mod dma {
    #[cfg(feature = "playback_client")]
    pub use crate::snd_playback::dma_client::{paintedtime, s_rawend, shm};

    #[cfg(not(feature = "playback_client"))]
    extern "C" {
        pub static mut shm: *mut super::Dma;
        pub static mut paintedtime: i32;
        pub static mut s_rawend: i32;
    }
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Channel {
    pub sfx: *mut Sfx,
    pub leftvol: i32,
    pub rightvol: i32,
    pub end: i32,
    pub pos: i32,
    pub entnum: i32,
    pub entchannel: i32,
    pub origin: [f32; 3],
    pub dist_mult: f32,
    pub master_vol: i32,
    pub extravol: [i32; SND_EXTRA_CHANNELS],
}
