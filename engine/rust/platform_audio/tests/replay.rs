// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[cfg(feature = "platform_alsa")]
#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src"]
mod engine {
    pub mod platform_audio;
    pub mod snd_playback;
    pub mod snd_types;
}
pub use engine::snd_types;
use engine::{platform_audio::*, snd_playback};
use snd_types::Dma;
use std::sync::Mutex;

// The drivers, descriptor, command line and fake devices are process globals.
static AUDIO: Mutex<()> = Mutex::new(());
const FIXTURE: &str = include_str!("fixtures/audio.txt");

extern "C" {
    fn replay_devices(buffer: *mut u8, size: usize) -> i32;
    fn request_audio(rate: i32, channels: i32, bits: i32);
    fn pump_audio(bytes: i32) -> *const u8;
    #[cfg(feature = "platform_alsa")]
    fn S_ALSA_Init(dma: *mut Dma) -> i32;
    #[cfg(feature = "platform_alsa")]
    fn S_ALSA_Shutdown();
}

#[test]
fn replay_devices_and_failures() {
    let _lock = AUDIO.lock().unwrap();
    let mut capture = vec![0; FIXTURE.len() + 1];
    let len = unsafe { replay_devices(capture.as_mut_ptr(), capture.len()) };
    assert!(len >= 0, "failed to capture audio records");
    let mut actual = std::str::from_utf8(&capture[..len as usize]).unwrap().split_inclusive('\n');
    let mut sdl = [0; 2];
    let mut alsa = [0; 2];
    let (mut painted, mut missing) = (0, 0);
    for (i, record) in FIXTURE.split_inclusive('\n').enumerate() {
        let mut fields = record.split_ascii_whitespace();
        let kind = fields.next().unwrap();
        let mut number = || fields.next().unwrap().parse::<i32>().unwrap();
        let input = std::array::from_fn::<_, 12, _>(|_| number());
        let ok = input[11] as usize;
        match kind {
            "sdl" => {
                sdl[ok] += 1;
                painted += input[10];
            }
            "alsa" => {
                alsa[ok] += 1;
                if input[5] != 0 {
                    missing += 1;
                    assert_eq!(input[5], missing);
                    assert_eq!(input[10], missing, "lookup after missing symbol");
                }
                if !cfg!(feature = "platform_alsa") { continue; }
            }
            _ => panic!("unknown audio record {record}"),
        }
        assert_eq!(actual.next(), Some(record), "audio.txt:{}", i + 1);
    }
    assert_eq!(actual.next(), None);
    assert!(sdl[0] >= 7 && sdl[1] >= 342 && painted >= 21);
    assert!(alsa[0] >= 45 && alsa[1] >= 17 && missing >= 28);
}

#[test]
fn callback_wraps_in_whole_frames() {
    let _lock = AUDIO.lock().unwrap();
    for channels in [1, 2, 4, 6, 8] {
        for bits in [8, 16] {
            let width = bits / 8;
            let mut dma = Dma::default();
            unsafe {
                request_audio(48000, channels, bits);
                assert_eq!(S_SDL_Init(&raw mut dma), 1);
            }
            assert_eq!((dma.channels, dma.samples, dma.samplebits), (channels, 32768 * channels, bits));
            // Install a tiny guarded ring in the published descriptor. The real
            // callback must handle more than one lap, even for unaligned PCM.
            let original = dma;
            dma.samples = 8 * channels;
            let size = (dma.samples * width) as usize;
            for offset in [0, 1, 3, 15] {
                let mut storage = vec![0xa5; size + 32];
                for (i, sample) in storage[offset..offset + size].iter_mut().enumerate() {
                    *sample = (37 * i + 11) as u8;
                }
                let before = storage.clone();
                dma.buffer = storage[offset..].as_mut_ptr();
                for start in 0..=8 {
                    for frames in [1, 2, 7, 8, 9, 16, 25] {
                        dma.samplepos = start * channels;
                        let bytes = frames * channels * width;
                        let pcm = unsafe { std::slice::from_raw_parts(pump_audio(bytes), bytes as usize) };
                        for (i, &byte) in pcm.iter().enumerate() {
                            let source = (start * channels * width) as usize + i;
                            assert_eq!(byte, before[offset + source % size]);
                        }
                        // At an exact end the historic 16-bit cursor reports
                        // one past the last sample until the next callback.
                        let end = (start + frames) % 8;
                        let cursor = if end == 0 && bits == 16 { 8 } else { end };
                        assert_eq!(dma.samplepos, cursor * channels);
                        assert_eq!(storage, before);
                    }
                }
            }
            dma = original;
            unsafe { S_SDL_Shutdown() };
            assert!(dma.buffer.is_null());
        }
    }
}

#[cfg(feature = "platform_alsa")]
#[test]
fn pcm_buffer_nearest_to_150ms() {
    let _lock = AUDIO.lock().unwrap();
    // Include both sides of each midpoint between adjacent powers of two.
    let edges = (10..=14).flat_map(|shift| {
        let midpoint = 10 << shift;
        [midpoint - 1, midpoint, midpoint + 1]
    });
    for rate in (8000..=192000).step_by(997).chain(edges) {
        let target = rate * 3 / 20;
        let frames = (9..=16).rev().map(|shift| 1_i32 << shift)
            .min_by_key(|n| (n - target).abs()).unwrap();
        for channels in [1, 2, 4, 6, 8] {
            let mut dma = Dma::default();
            unsafe {
                request_audio(rate, channels, 16);
                assert_eq!(S_ALSA_Init(&raw mut dma), 1);
            }
            let active = channels.min(2);
            assert_eq!((dma.speed, dma.channels, dma.samples), (rate, active, frames * active));
            assert_eq!(dma.samplepos, 37 * active);
            unsafe { S_ALSA_Shutdown() };
            assert!(dma.buffer.is_null());
        }
    }
}
