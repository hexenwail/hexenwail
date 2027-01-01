// SPDX-License-Identifier: GPL-2.0-or-later
// Effect cache and load-time resampler from engine/h2shared/snd_mem.c.
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::CON_Printf;
use engine_rs::{
    cvar::CvarC,
    quakefs::{fs_filesize, FS_LoadStackFile, FS_OpenPakFileFromPathID},
    snd_types::{Cache, Dma, Effect, Sfx},
    zone::{Cache_Alloc, Cache_Check, Hunk_TempAlloc},
};
use std::{
    ffi::{c_void, CStr},
    mem::MaybeUninit,
    ptr, slice,
};

extern "C" {
    static shm: *const Dma;
    static loadas8bit: CvarC;
    static snd_resample: CvarC;
    static snd_filterquality: CvarC;
    fn fread(buf: *mut c_void, size: usize, n: usize, file: *mut c_void) -> usize;
    fn fclose(file: *mut c_void) -> i32;
}

type Result<T> = std::result::Result<T, &'static CStr>;

#[forbid(unsafe_code)]
mod resample {
    use super::{Cache, Result};
    use engine_rs::zone::CacheSystemC;
    use std::{f64::consts::PI, ffi::CStr, io::Cursor, mem::size_of};

    pub(super) struct Sample<'a> {
        pcm: &'a [u8],
        width: usize,
        rate: i32,
        start: i32,
    }
    // riff owns chunk traversal, including odd-byte padding. Borrow data directly
    // from the stack/temp hunk: a second PCM allocation would evict cached sounds.
    pub(super) fn sample(bytes: &[u8]) -> Result<Sample<'_>> {
        let bad = c"missing RIFF/WAVE chunks";
        let mut reader = Cursor::new(bytes);
        let root = riff::Chunk::read(&mut reader, 0).map_err(|_| bad)?;
        if root.id() != riff::RIFF_ID
            || root.len() < 4
            || root.len() as u64 + 8 > bytes.len() as u64
            || root.read_type(&mut reader).map_err(|_| bad)?.value != *b"WAVE"
        {
            return Err(bad);
        }
        let mut fmt = None;
        let mut pcm = None;
        let mut start = None;
        let mut marker = None;
        for chunk in root.iter(&mut reader) {
            let Ok(chunk) = chunk else { break };
            let pos = chunk.offset() as usize + 8;
            let Some(body) = bytes
                .get(pos..)
                .and_then(|rest| rest.get(..chunk.len() as usize))
            else {
                break;
            };
            match &chunk.id().value {
                b"fmt " if fmt.is_none() => fmt = Some(body),
                b"data" if pcm.is_none() => pcm = Some(body),
                // Cool Edit: first cue's sample offset, then the associated
                // LIST/ltxt 'mark' length. Both may follow the data chunk.
                b"cue " if start.is_none() && body.len() >= 28 => {
                    start = Some(i32::from_le_bytes(body[24..28].try_into().unwrap()))
                }
                b"LIST" if start.is_some() && marker.is_none() => marker = Some(body),
                _ => (),
            }
        }
        let fmt = fmt.ok_or(c"is missing fmt chunk")?;
        if fmt.len() < 16 {
            return Err(c"has short fmt chunk");
        }
        if fmt[..2] != [1, 0] {
            return Err(c"is not Microsoft PCM format");
        }
        if fmt[2..4] != [1, 0] {
            return Err(c"is a stereo sample");
        }
        let rate = i32::from_le_bytes(fmt[4..8].try_into().unwrap());
        if rate < 1000 {
            return Err(c"has invalid sample rate");
        }
        let width = match &fmt[14..16] {
            [8, 0] => 1,
            [16, 0] => 2,
            _ => return Err(c"is not 8 or 16 bit"),
        };
        let pcm = pcm.ok_or(c"is missing data chunk")?;
        let mut n = pcm.len() / width;
        if n == 0 {
            return Err(c"has zero samples");
        }
        let start = start.filter(|&s| (s as usize) < n).unwrap_or(-1);
        if let Some(mark) = marker.filter(|m| start >= 0 && m.get(20..24) == Some(b"mark")) {
            let length = i32::from_le_bytes(mark[16..20].try_into().unwrap());
            if length > 0 && length as usize <= n - start as usize {
                n = start as usize + length as usize;
            }
        }
        Ok(Sample {
            pcm: &pcm[..n * width],
            width,
            rate,
            start,
        })
    }

    const PHASES: usize = 128;
    const TAPS: usize = 16;
    pub(super) struct Bank {
        scale: f32,
        taps: usize,
        rows: [[f32; TAPS]; PHASES],
    }
    impl Bank {
        pub(super) const EMPTY: Self = Self {
            scale: 0.,
            taps: 0,
            rows: [[0.; TAPS]; PHASES],
        };
        // Blackman-windowed sinc, cutoff at the lower Nyquist. At quality 5
        // this measured 30.28 dB vs 10.66 dB for point sampling on pak0's
        // 285 8-bit mono effects against the 128-tap reference.
        fn prepare(&mut self, scale: f32, quality: i32) {
            let taps = 6 + 2 * quality.clamp(1, 5) as usize;
            if self.scale == scale && self.taps == taps {
                return;
            }
            self.taps = taps;
            self.scale = scale;
            let cutoff = 1. / scale.max(1.) as f64;
            for (p, row) in self.rows.iter_mut().enumerate() {
                let row = &mut row[..taps];
                let mut sum = 0.;
                for (t, k) in row.iter_mut().enumerate() {
                    let x = t as f64 - (taps / 2 - 1) as f64 - p as f64 / PHASES as f64;
                    let angle = 2. * PI * ((x + taps as f64 / 2.) / taps as f64).clamp(0., 1.);
                    let window = 0.42 - 0.5 * angle.cos() + 0.08 * (2. * angle).cos();
                    let z = x * cutoff;
                    let sinc = if z.abs() < 1e-12 {
                        1.
                    } else {
                        (PI * z).sin() / (PI * z)
                    };
                    let v = cutoff * sinc * window;
                    *k = v as f32;
                    sum += v;
                }
                for k in row {
                    *k = (*k as f64 / sum) as f32;
                }
            }
        }
    }

    impl Sample<'_> {
        fn frame(&self, i: usize) -> i32 {
            let i = i.min(self.pcm.len() / self.width - 1);
            if self.width == 1 {
                (self.pcm[i] as i32 - 128) << 8
            } else {
                i16::from_le_bytes([self.pcm[i * 2], self.pcm[i * 2 + 1]]) as i32
            }
        }
        pub(super) fn plan(&self, speed: i32, narrow: bool, quality: Option<i32>) -> Result<Plan> {
            let scale = self.rate as f32 / speed as f32;
            let filter = quality.filter(|_| scale != 1.);
            let width = if narrow {
                1
            } else if filter.is_some() {
                2
            } else {
                self.width
            };
            let n = (self.pcm.len() / self.width) as f32 / scale;
            if n < 1. {
                return Err(c"has zero samples");
            }
            // Include the trailing C data[1] and padding, zone header and alignment.
            let limit = i32::MAX as usize - size_of::<Cache>() - 4 - size_of::<CacheSystemC>() - 15;
            if n as usize > limit / width {
                return Err(c"is too large to resample");
            }
            let length = n as i32;
            let start = (self.start as f32 / scale) as i32;
            // Independent truncation can leave no samples after the loop point.
            let loopstart = if self.start >= 0 && start < length {
                start
            } else {
                -1
            };
            Ok(Plan {
                header: Cache {
                    length,
                    loopstart,
                    speed,
                    width: width as i32,
                    stereo: 0,
                },
                scale,
                filter,
            })
        }
    }
    pub(super) struct Plan {
        pub(super) header: Cache,
        scale: f32,
        filter: Option<i32>,
    }
    impl Plan {
        pub(super) fn storage(&self) -> (usize, i32) {
            // plan checked the full allocation including cache header and alignment.
            let bytes = self.header.length as usize * self.header.width as usize;
            (bytes, (size_of::<Cache>() + 4 + bytes) as i32)
        }

        // The cache payload can be uninitialized; write each byte without ever
        // reading it. Tests can use the same renderer with ordinary byte slices.
        pub(super) fn render<T>(&self, src: &Sample, bank: &mut Bank, out: &mut [T], byte: impl Fn(u8) -> T) {
            let width = self.header.width as usize;
            if self.scale == 1. && width == 1 && src.width == 1 && out.len() <= src.pcm.len() {
                for (dst, &s) in out.iter_mut().zip(src.pcm) {
                    *dst = byte(s ^ 128);
                }
                return;
            }
            if let Some(q) = self.filter {
                bank.prepare(self.scale, q)
            }
            // Keep legacy 8-bit fractional stepping, but don't wrap after 8M samples.
            let step = (self.scale * 256.) as u64;
            for (i, dst) in out.chunks_exact_mut(width).enumerate() {
                let value = if self.filter.is_some() {
                    let pos = i as f64 * self.scale as f64;
                    let row = &bank.rows[(pos.fract() * PHASES as f64) as usize];
                    let mut acc = 0f32;
                    for (t, &k) in row[..bank.taps].iter().enumerate() {
                        acc +=
                            k * src.frame((pos as usize + t).saturating_sub(bank.taps / 2 - 1)) as f32;
                    }
                    ((acc as f64 + 0.5).floor() as i32).clamp(-32768, 32767)
                } else {
                    src.frame(((i as u64 * step) >> 8) as usize)
                };
                if width == 2 {
                    let [a, b] = (value as i16).to_ne_bytes();
                    dst[0] = byte(a);
                    dst[1] = byte(b);
                } else {
                    let bias = if self.filter.is_some() { 128 } else { 0 };
                    dst[0] = byte(((value + bias) >> 8).min(127) as u8);
                }
            }
        }
    }

    // Private names distinguish Quake from Hexen II files at identical paths.
    pub(super) fn lookup<T>(name: &CStr, mut load: impl FnMut(&CStr, Option<u32>) -> Option<T>) -> Option<T> {
        let bytes = name.to_bytes();
        let private = bytes.strip_prefix(b"quake:");
        let file = private.unwrap_or(bytes);
        let mut buf = [0u8; 64 + 6];
        buf[..6].copy_from_slice(b"sound/");
        buf[6..6 + file.len()].copy_from_slice(file);
        let path = CStr::from_bytes_until_nul(&buf).unwrap();
        private
            .and_then(|_| load(path, Some(0)))
            .or_else(|| load(path, None))
    }

    #[cfg(test)]
    mod tests {
        use super::*;

        fn wave(start: i32, len: i32) -> Vec<u8> {
            let mut bytes = b"RIFF\0\0\0\0WAVE".to_vec();
            let mut chunk = |tag: &[u8], data: &[u8]| {
                bytes.extend(tag);
                bytes.extend((data.len() as u32).to_le_bytes());
                bytes.extend(data);
                if data.len() % 2 != 0 {
                    bytes.push(0)
                }
            };
            chunk(
                b"fmt ",
                &[1, 0, 1, 0, 0x11, 0x2b, 0, 0, 0x11, 0x2b, 0, 0, 1, 0, 8, 0],
            );
            chunk(b"data", &[0, 64, 128, 192, 255]);
            let mut cue = [0; 28];
            cue[0] = 1;
            cue[24..].copy_from_slice(&start.to_le_bytes());
            chunk(b"cue ", &cue);
            let mut list = [0; 24];
            list[16..20].copy_from_slice(&len.to_le_bytes());
            list[20..].copy_from_slice(b"mark");
            chunk(b"LIST", &list);
            let n = bytes.len() as u32 - 8;
            bytes[4..8].copy_from_slice(&n.to_le_bytes());
            bytes
        }
        #[test]
        fn loops_and_mixer_progress() {
            let bytes = wave(1, 2);
            let s = sample(&bytes).unwrap();
            assert_eq!(s.pcm, &[0, 64, 128]);
            let plan = s.plan(22050, false, None).unwrap();
            assert_eq!(plan.header.loopstart, 2);
            let mut bank = Bank::EMPTY;
            let mut out = [0u8; 6];
            plan.render(&s, &mut bank, &mut out, std::convert::identity);
            assert_eq!(out, [128, 128, 192, 192, 0, 0]);
            for (start, len, expected) in [(4, 2, 4), (5, 1, -1), (-2, 9, -1), (1, i32::MAX, 1)] {
                let bytes = wave(start, len);
                let s = sample(&bytes).unwrap();
                assert_eq!((s.start, s.pcm.len()), (expected, 5));
            }
            let bytes = wave(4, 1);
            let mut sample = sample(&bytes).unwrap();
            sample.rate = 11024;
            let plan = sample.plan(5512, false, None).unwrap();
            assert_eq!((plan.header.length, plan.header.loopstart), (2, -1));
        }
        #[test]
        fn rejects_invalid_chunks() {
            let mut bytes = wave(0, 0);
            for n in 0..bytes.len() {
                assert!(sample(&bytes[..n]).is_err())
            }
            for i in [16, 20, 22, 24, 34, 40] {
                let old = bytes[i..i + 4].to_vec();
                bytes[i..i + 4].fill(255);
                assert!(sample(&bytes).is_err());
                bytes[i..i + 4].copy_from_slice(&old);
            }
        }
        #[test]
        fn filter_gain_width_and_endpoints() {
            let mut bank = Bank::EMPTY;
            let s = Sample {
                pcm: &[255; 11],
                rate: 11025,
                width: 1,
                start: -1,
            };
            for quality in 1..=5 {
                for (speed, width) in [(11025, 1), (44100, 2), (8000, 2)] {
                    for narrow in [true, false] {
                        let plan = s.plan(speed, narrow, Some(quality)).unwrap();
                        assert_eq!(plan.header.width, if narrow { 1 } else { width });
                        let mut out = vec![0u8; (plan.header.length * plan.header.width) as usize];
                        plan.render(&s, &mut bank, &mut out, std::convert::identity);
                        if plan.header.width == 1 {
                            assert!(out.iter().all(|&x| x == 127))
                        } else {
                            assert!(out.chunks_exact(2).all(|x| x == 32512i16.to_ne_bytes()))
                        }
                    }
                }
            }
            let s = Sample {
                pcm: &[0, 128, 255, 127],
                rate: 8000,
                width: 2,
                start: -1,
            };
            let mut out = [0u8; 2];
            s.plan(8000, true, None)
                .unwrap()
                .render(&s, &mut bank, &mut out, std::convert::identity);
            assert_eq!(out, [128, 127]);
        }
        #[test]
        fn crossover_lookup() {
            for (name, quake, expected) in [
                (c"quake:misc/secret.wav", true, 1),
                (c"misc/secret.wav", true, 2),
                (c"quake:misc/secret.wav", false, 2),
            ] {
                let found = lookup(name, |path, id| {
                    assert_eq!(path, c"sound/misc/secret.wav");
                    match id {
                        Some(0) => quake.then_some(1),
                        None => Some(2),
                        _ => panic!(),
                    }
                });
                assert_eq!(found, Some(expected));
            }
        }
    }
}

use resample::{lookup, sample, Bank};

/// # Safety
/// The host must have exclusive access to the VFS and temp hunk. Consume a
/// returned pointer before the next temp allocation or hunk reset.
unsafe fn quake_sample(path: &CStr, id: u32) -> Option<*mut u8> {
    let mut file = ptr::null_mut();
    // SAFETY: path is terminated and file is a writable local output slot.
    let n = unsafe { FS_OpenPakFileFromPathID(path.as_ptr(), &mut file, id) };
    if file.is_null() {
        return None;
    }
    let data = if (0..i32::MAX as _).contains(&n) {
        // SAFETY: n + 1 fits the hunk's signed size; no temp data is borrowed.
        let buf = unsafe { Hunk_TempAlloc(n as i32 + 1) };
        // SAFETY: file is open and a non-null buffer has room for n bytes.
        (!buf.is_null() && unsafe { fread(buf, 1, n as usize, file) } == n as usize)
            .then_some(buf.cast())
    } else {
        None
    };
    // SAFETY: FS_OpenPakFileFromPathID returned a fresh, non-null FILE.
    unsafe { fclose(file) };
    data
}

/// # Safety
/// The host serializes loading with DMA and VFS/hunk access. The effect
/// has an empty, exclusive cache slot disjoint from its borrowed name;
/// the current device and sound cvars must remain live throughout.
unsafe fn load(s: *mut Effect, name: &CStr) -> Result<*mut Cache> {
    let mut stack = [MaybeUninit::<u8>::uninit(); 1024];
    let data = lookup(name, |path, id| {
        if let Some(id) = id {
            // SAFETY: no earlier lookup result is live; success ends lookup.
            return unsafe { quake_sample(path, id) };
        }
        // SAFETY: the terminated path and writable stack area live through
        // loading. Larger files use the exclusive temp hunk instead.
        let p = unsafe {
            FS_LoadStackFile(
                path.as_ptr(),
                stack.as_mut_ptr().cast(),
                stack.len() as _,
                ptr::null_mut(),
            )
        };
        (!p.is_null()).then_some(p)
    })
    .ok_or(c"could not be loaded")?;
    // SAFETY: the successful read initialized fs_filesize bytes. No further
    // VFS or temp allocation occurs before render finishes borrowing them.
    let bytes = unsafe { slice::from_raw_parts(data, fs_filesize as usize) };
    let src = sample(bytes)?;
    // SAFETY: the host holds the DMA lock and serializes sound cvar updates.
    let (speed, narrow, quality) = unsafe {
        (
            (*shm).speed,
            loadas8bit.integer != 0,
            (snd_resample.integer != 0).then_some(snd_filterquality.integer),
        )
    };
    let plan = src.plan(speed, narrow, quality)?;
    let (len, size) = plan.storage();
    // SAFETY: this effect's empty cache slot is exclusive and separate from
    // name. Cache allocation cannot evict the active temp hunk or stack.
    let cache = unsafe { Cache_Alloc(&raw mut (*s).cache, size, name.as_ptr()) }.cast::<Cache>();
    if !cache.is_null() {
        // SAFETY: effect loads are serialized on the host while DMA is locked.
        static mut BANK: Bank = Bank::EMPTY;
        let bank = unsafe { &mut *(&raw mut BANK) };
        // SAFETY: the aligned cache allocation has a header then at least len
        // exclusive bytes. Cache_Alloc initializes no part of the PCM payload.
        let out = unsafe { slice::from_raw_parts_mut(cache.add(1).cast::<MaybeUninit<u8>>(), len) };
        plan.render(&src, bank, out, MaybeUninit::new);
        // SAFETY: no mixer reads the cache until its header and PCM are ready.
        unsafe { cache.write(plan.header) };
    }
    Ok(cache)
}

/// # Safety
/// On the host with DMA locked, pass a live effect with a terminated name
/// and initialized cache slot, with exclusive use of the VFS and temp hunk.
/// The returned cache pointer expires on eviction or relocation.
#[no_mangle]
unsafe extern "C-unwind" fn S_LoadSound(s: *mut Sfx) -> *mut Cache {
    let s = s.cast::<Effect>();
    // SAFETY: the effect's cache slot is live and the host owns the LRU.
    let cached = unsafe { Cache_Check(&raw mut (*s).cache) };
    if !cached.is_null() {
        return cached.cast();
    }
    // SAFETY: the effect's inline name is terminated and the cache is disjoint.
    let name = unsafe { CStr::from_ptr((*s).name.as_ptr()) };
    // SAFETY: Cache_Check missed; exclusive loading may fill the empty slot.
    match unsafe { load(s, name) } {
        Ok(cache) => cache,
        Err(reason) => {
            // SAFETY: name and the static diagnostic are terminated %s arguments.
            unsafe { CON_Printf(0, c"%s %s\n".as_ptr(), name.as_ptr(), reason.as_ptr()) };
            ptr::null_mut()
        }
    }
}
