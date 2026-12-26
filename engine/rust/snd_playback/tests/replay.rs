// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[path = "../../src"]
mod engine {
    pub mod snd_playback;
    pub mod snd_types;
    mod strlcat;
    mod strlcpy;
}
use engine::{snd_playback::*, snd_types};
use snd_types::{Dma, SamplePair, MAX_RAW_SAMPLES};
use std::ffi::CStr;

const FIXTURE: &str = include_str!("fixtures/playback.txt");

extern "C" {
    fn playback_trace(buffer: *mut u8, size: usize) -> i32;
}

// The client's driver, cache, and codec callbacks run the real playback and
// music modules above. Only this test touches the process-global client state.
#[test]
fn replay_client() {
    let mut trace = vec![0; FIXTURE.len() + 1];
    let len = unsafe { playback_trace(trace.as_mut_ptr(), trace.len()) };
    assert!(len >= 0, "could not capture playback trace");
    let actual = std::str::from_utf8(&trace[..len as usize]).unwrap();
    let mut records = actual.split_inclusive('\n');
    let mut counts = std::collections::BTreeMap::new();
    for (i, line) in FIXTURE.split_inclusive('\n').enumerate() {
        assert_eq!(records.next(), Some(line), "playback.txt:{}", i + 1);
        *counts.entry(line.split_whitespace().next().unwrap()).or_insert(0) += 1;
    }
    assert_eq!(records.next(), None);
    for (kind, floor) in [
        ("format", 10), ("active", 4), ("accept", 2), ("reject", 4), ("null", 1),
        ("print", 194), ("rumble", 8), ("load", 13), ("channels", 42), ("leaf", 35),
        ("underwater", 35), ("paint", 42), ("position", 42), ("clear", 3), ("lock", 51),
        ("submit", 51), ("block", 1), ("nested", 1), ("unblock", 1), ("raw", 24),
        ("register", 1), ("command", 7), ("disc", 15), ("stop", 59), ("probe", 574),
        ("open", 47), ("close", 45), ("midi", 13), ("loop", 6), ("paused", 17),
        ("read", 51), ("seek", 4), ("filled", 17),
    ] {
        assert!(counts[kind] >= floor, "too few {kind} records");
    }
}

fn digest(ring: &[SamplePair]) -> u64 {
    let mut hash = 14695981039346656037_u64;
    for sample in ring {
        for n in [sample.left, sample.right] {
            for byte in n.to_ne_bytes() {
                hash = (hash ^ u64::from(byte)).wrapping_mul(1099511628211);
            }
        }
    }
    hash
}

#[test]
fn replay_unaligned_pcm() {
    const FRAMES: usize = 8219;
    const PAINTED: i32 = 8192 - 7;
    const POISON: i32 = i32::from_ne_bytes([0xa5; 4]);
    let input: Vec<_> = (0..2 * FRAMES)
        .flat_map(|i| ((i * 13717 + 32767) as i16).to_ne_bytes())
        .collect();
    let mut storage = vec![0xcd; input.len() + 32];
    for line in FIXTURE.lines().filter_map(|s| s.strip_prefix("raw ")) {
        let mut words = line.split_whitespace();
        let mut number = || words.next().unwrap().parse::<i32>().unwrap();
        let (rate, width, channels, expected_end) = (number(), number(), number(), number());
        let hash = u64::from_str_radix(words.next().unwrap(), 16).unwrap();
        let initial = if matches!(rate, 44100 | 384000) { 0 } else { PAINTED + 2 };
        let start = initial.max(PAINTED);
        let frames = expected_end - start;
        let source = |n: i32| (n as f32 * (rate as f32 / 44100.0)) as usize;
        assert!(source(frames - 1) < FRAMES && source(frames) >= FRAMES);
        for offset in [0, 1, 3, 15] {
            storage.fill(0xcd);
            storage[offset..offset + input.len()].copy_from_slice(&input);
            let mut ring = [SamplePair { left: POISON, right: POISON }; MAX_RAW_SAMPLES];
            let mut end = initial;
            let supported = unsafe {
                hw_snd_raw(&mut ring, &mut end, PAINTED, 44100, FRAMES as i32, rate,
                           width, channels, storage[offset..].as_ptr(), 0.347)
            };
            assert_eq!(supported, i32::from(channels <= 2));
            assert_eq!(end, expected_end, "{line} at offset {offset}");
            assert_eq!(digest(&ring), hash, "{line} at offset {offset}");
            assert_eq!(&storage[offset..offset + input.len()], input.as_slice());
            assert!(storage[..offset].iter().chain(&storage[offset + input.len()..]).all(|&b| b == 0xcd));

            // Invert the ring: for each output slot, find its last writer.
            // Unlike the streaming converter this visits each slot only once.
            for (slot, sample) in ring.iter().enumerate() {
                let n = frames - 1 - (end - 1 - slot as i32).rem_euclid(8192);
                let value = |lane: i32| {
                    if n < 0 { return POISON; }
                    if channels > 2 { return 0; }
                    let pos = source(n) * channels as usize + lane as usize;
                    let pcm = if width == 1 {
                        (i32::from(input[pos]) - 128) * 256
                    } else {
                        i16::from_ne_bytes(input[2 * pos..2 * pos + 2].try_into().unwrap()) as i32
                    };
                    pcm * 88 // floor(0.347 * 256)
                };
                assert_eq!((sample.left, sample.right), (value(0), value(channels - 1)),
                           "{line} slot {slot} offset {offset}");
            }
        }
    }
}

#[test]
fn dma_timeline() {
    // Supply absolute sample times, not a second wrap-counting clock.
    for channels in [1, 2, 4, 6, 8] {
        for frames in [64, 255, 1024] {
            let samples = frames * channels;
            // C initialises both integer clock fields to zero.
            let mut clock: Clock = unsafe { std::mem::zeroed() };
            let (mut sound, mut painted, mut end) = (0, 0, 0);
            for time in (0..8 * samples).step_by(37) {
                let ahead = [0.0, 0.001, 0.125][time as usize % 3];
                let now = time / channels;
                let previous = painted;
                let reset = hw_snd_schedule(&mut clock, samples, channels, 48000, time % samples,
                                            ahead, &mut sound, &mut painted, &mut end);
                let lead = [0, 48, 6000][time as usize % 3];
                assert_eq!((reset, sound, painted, end),
                           (0, now, previous.max(now), now + lead.min(frames)));
                painted = painted.max(end);
            }
        }
    }
    for sequence in 0..256 {
        let (mut depth, mut expected) = (0, 0_i32);
        for i in 0..8 {
            let block = (sequence >> i) & 1;
            let idle = expected == 0;
            expected = (expected + 2 * block - 1).max(0);
            let transition = hw_snd_block(&mut depth, block);
            assert_eq!((depth, transition), (expected, i32::from(idle != (expected == 0))));
        }
    }
}

#[test]
fn device_formats() {
    for (arg, rate) in [("7999", 0), ("8000", 8000), (" +9200", 9200), ("96000 ", 0),
                        ("192000", 192000), ("192001", 0), ("-48000", 0), ("", 0)] {
        let bytes = format!("x{arg}\0");
        assert_eq!(unsafe { hw_snd_rate(bytes.as_ptr().add(1).cast()) }, rate);
    }
    for n in -1..=10 {
        let layouts = [2, 4, 6, 8];
        assert_eq!(SND_ValidChannelRequest(n), i32::from(layouts.contains(&n)));
        let name = unsafe { CStr::from_ptr(SND_ChannelLayoutName(n)) };
        assert_eq!(name == c"unsupported", n != 1 && !layouts.contains(&n));
        for device in -1..=10 {
            let expected = if n > 2 && device > 0 && device < n {
                layouts.into_iter().filter(|&k| k <= device).max().unwrap_or(2)
            } else { n };
            assert_eq!(SND_NegotiateChannels(n, device), expected);
        }
    }
    for (samplebits, signed8, silence) in [(16, 0, 0), (8, 1, 0), (8, 0, 128)] {
        let mut bytes = [0x51; 80];
        let dma = Dma { samplebits, signed8, samples: 37, buffer: bytes[3..].as_mut_ptr(),
                        ..Dma::default() };
        let mut end = 999;
        unsafe { hw_snd_clear(&dma, &mut end) };
        assert_eq!(end, 0);
        let written = 3..3 + 37 * samplebits as usize / 8;
        for (i, byte) in bytes.into_iter().enumerate() {
            assert_eq!(byte, if written.contains(&i) { silence } else { 0x51 });
        }
    }
}
