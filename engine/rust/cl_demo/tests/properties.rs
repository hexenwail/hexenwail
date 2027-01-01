// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use super::*;

#[test]
fn keyframe_diagnostics() {
    let mut text = [0xff; 96];
    let max = core::ffi::c_ulong::MAX;
    key_error(&mut text, Failure::ShortDecode(usize::MAX - 1, usize::MAX));
    assert_eq!(CStr::from_bytes_until_nul(&text).unwrap().to_bytes(),
        format!("DemoKey_Decode: keyframe decoded to {} of {max} bytes", max - 1).as_bytes());
    key_error(&mut text, Failure::Layout(0, 123));
    assert_eq!(CStr::from_bytes_until_nul(&text).unwrap(), c"CL_DemoKey_Restore: keyframe read 0 of 123 bytes");
}

#[test]
fn transport_clock() {
    for flags in 0..64 {
        let playback = flags & 1;
        let timed = (flags >> 1) & 1;
        let signon = if flags & 4 != 0 { 4 } else { 3 };
        let paused = (flags >> 3) & 1;
        let slow = (flags >> 4) & 1;
        let delta = if flags & 32 != 0 { 0.016 } else { 0.375 };
        for base in [0.0, 0.125, 1.0, 2.5, 16.0] {
            for dir in -1..=1 {
                let mut clock = Clock {
                    time: 8.0, mtime: 8.0, realtime: 123.456, speed: 0.5, start_time: 0.0,
                    frame: 101, last_frame: 99, start_frame: 100, signon, playback, timedemo: timed,
                };
                let seek = advance(&mut clock, delta, base, paused, dir, slow);
                let speed = match (playback, dir, paused) {
                    (0, _, _) => 1.0,
                    (_, 0, 1) => 0.0,
                    (_, 0, _) => base,
                    _ => dir as f32 * if base == 0.0 { 5.0 } else { base * 5.0 },
                } / if playback != 0 && slow != 0 { 4.0 } else { 1.0 };
                assert_eq!(clock.time, 8.0 + f64::from(speed) * delta);
                assert_eq!(clock.speed, if playback == 0 { 0.5 } else { speed });
                assert_eq!(seek, i32::from(speed < 0.0 && signon == 4 && timed == 0));
                if playback != 0 {
                    assert_eq!(clock.due(), signon < 4 || timed != 0 || speed > 0.0);
                    if signon == 4 && timed != 0 {
                        assert_eq!(clock.start_time, clock.realtime as f32);
                        assert!(!clock.due());
                    }
                }
            }
        }
    }
}

#[test]
fn wire_bits_and_short_angles() {
    let mut seed = 0x4a17_26f5u32;
    for i in 0..1024 {
        let bits: [u32; 3] = std::array::from_fn(|_| {
            seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
            seed
        });
        let angles = bits.map(f32::from_bits);
        let len = (seed & 0xffff) as i32;
        let mut buf = [0xa5; 32];
        let start = i % 8 + 1;
        unsafe { write_header(buf.as_mut_ptr().add(start), len, &angles) };
        assert_eq!(angles.map(f32::to_bits), bits);
        let mut expected = [0xa5; 32];
        for (word, value) in [len as u32, bits[0], bits[1], bits[2]].into_iter().enumerate() {
            for b in 0..4 {
                expected[start + 4 * word + b] = (value >> (8 * b)) as u8;
            }
        }
        assert_eq!(buf, expected);
        // Unlike the C first word, the Rust one has a defined initial value.
        // Each short item replaces only the bytes actually supplied by FS.
        for cut in 0..=12 {
            let mut views = [[1.25, 3.5, -7.75], [0.0; 3]];
            let old = views[0];
            let mut file: quakefs::FSHandleC = unsafe { std::mem::zeroed() };
            file.length = cut;
            file.data = buf[start + 4..].as_mut_ptr();
            unsafe { read_angles(&mut file, &mut views); }
            assert_eq!(file.pos, cut);
            let mut prior = old[0].to_le_bytes();
            for j in 0..3 {
                let n = (cut as usize).saturating_sub(j * 4).min(4);
                prior[..n].copy_from_slice(&bits[j].to_le_bytes()[..n]);
                assert_eq!(views[0][j].to_le_bytes(), prior);
            }
            assert_eq!(views[1], old);
        }
    }
}

#[test]
fn sparse_rewind_index() {
    // A local history avoids racing the global demo state in the native test.
    let mut history = History { keys: [Key::EMPTY; MAX_KEYS], count: 0, interval: 1.0, scratch: Buffer::EMPTY };
    fn image(t: usize) -> [u8; 72] {
        let mut bytes = [0; 72];
        bytes[1..9].copy_from_slice(&(t as u64).to_le_bytes());
        bytes[9 + t % 15] = 0xff;
        bytes
    }
    for t in 1..=1025usize {
        // The first frame stays anchored while the distance between retained
        // keys doubles at 257, 513, 1025. Construct the regular grid directly.
        let stride = ((t - 1) / 256 + 1).next_power_of_two();
        if (t - 1) % stride != 0 { continue; }
        let image = &image(t)[..24 + t % 47];
        let mut packed = Buffer::EMPTY;
        assert!(packed.encode(image));
        history.push(Key { time: t as f64, offset: (t * 31) as c_long, packed, raw_size: image.len() });
        assert_eq!(history.interval as usize, stride);
    }
    let stride = 8;
    for half in -10i32..=2060 {
        let target = f64::from(half) / 2.0;
        let expected = 1 + ((half / 2).clamp(1, 1025) - 1) as usize / stride * stride;
        let key = history.rewind(target).unwrap().unwrap();
        assert_eq!(key.target, target.max(1.0));
        assert_eq!(key.offset as usize, expected * 31);
        assert_eq!(key.raw, &image(expected)[..24 + expected % 47]);
    }
    history.clear();
    assert!(history.rewind(0.0).unwrap().is_none());
    assert_eq!(history.interval, 1.0);
    unsafe { free(history.scratch.data.cast()) };
}
