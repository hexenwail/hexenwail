// SPDX-License-Identifier: GPL-2.0-or-later
// DMA corpus from snd_mix/tests/driver.c.
// Copyright (C) 2026 Hexenwail contributors.
#[path = "../../src/snd_types.rs"]
mod snd_types;
include!("../../src/snd_mix.rs");
use std::fmt::Write;
const OFFSET: u64 = 14695981039346656037;
#[derive(Default)]
struct Trace {
    sum: u64,
    lines: String,
}
impl Trace {
    fn bytes(&mut self, data: &[u8]) {
        for &b in data {
            self.sum = (self.sum ^ b as u64).wrapping_mul(1099511628211);
        }
    }
    fn int(&mut self, v: i32) {
        self.bytes(&v.to_ne_bytes());
    }
    fn checkpoint(&mut self, name: &str) {
        writeln!(self.lines, "{name} {:016x}", self.sum).unwrap();
        self.sum = OFFSET;
    }
}
struct Rng(u32);
impl Rng {
    fn next(&mut self, lo: i32, hi: i32) -> i32 {
        self.0 = self.0.wrapping_mul(1664525).wrapping_add(1013904223);
        lo + ((self.0 >> 8) % (hi - lo + 1) as u32) as i32
    }
    fn gain(&mut self) -> i32 {
        if self.next(0, 3) != 0 {
            self.next(0, 300)
        } else {
            0
        }
    }
    fn volume(&mut self) -> f32 {
        0.25 + self.next(0, 75) as f32 / 100.
    }
    fn sound(&mut self, width: i32, len: i32, loops: bool) -> Sound {
        let mut s = Sound {
            header: Cache {
                length: len,
                loopstart: if loops { self.next(0, len - 1) } else { -1 },
                width,
                speed: 11025,
                stereo: 0,
            },
            pcm: [0; 6000],
        };
        for chunk in s.pcm[..(width * len) as usize].chunks_exact_mut(width as usize) {
            if width == 1 {
                chunk[0] = self.next(0, 255) as u8;
            } else {
                chunk.copy_from_slice(&(self.next(-32768, 32767) as i16).to_ne_bytes());
            }
        }
        s
    }
}
#[repr(C)]
struct Sound {
    header: Cache,
    pcm: [u8; 6000],
}
struct Run {
    mixer: Mixer,
    dma: Dma,
    time: i32,
    volume: f32,
    total: usize,
    rawend: i32,
    channels: [Channel; MAX_CHANNELS],
    raw: [SamplePair; MAX_RAW_SAMPLES],
    ring: [i16; 4096 * 8],
    sounds: [Sound; 8],
    ids: [u8; 9],
    rng: Rng,
    trace: Trace,
}
impl Run {
    fn id(&self, i: usize) -> *mut Sfx {
        self.ids.as_ptr().wrapping_add(i).cast_mut().cast()
    }
    fn index(&self, p: *mut Sfx) -> i32 {
        if p.is_null() {
            return -1;
        }
        let i = (p as usize)
            .checked_sub(self.ids.as_ptr() as usize)
            .unwrap();
        assert!(i < 9);
        i as i32
    }
    fn volume(&mut self, v: f32) {
        self.volume = v;
        unsafe { hw_snd_mix_scale(&mut self.mixer, v) }
    }
    fn water(&mut self, target: f32, fx: f32, dt: f64) {
        unsafe { hw_snd_mix_water(&mut self.mixer, target, fx, dt) }
    }
    fn paint(&mut self, endtime: i32) {
        let mut job = PaintJob {
            channels: &raw mut self.channels,
            raw: &raw const self.raw,
            time: &raw mut self.time,
            dma: self.dma,
            rawend: self.rawend,
            total: self.total as i32,
            endtime,
            volume: self.volume,
            next: 0,
            end: 0,
            gain: 0,
        };
        job.dma.buffer = self.ring.as_mut_ptr().cast();
        let mut cache = ptr::null();
        loop {
            let p = unsafe { hw_snd_mix_next(&mut self.mixer, &mut job, cache) };
            if p.is_null() {
                break;
            }
            let i = self.index(p);
            self.trace.int(i);
            self.trace.int(self.time);
            cache = self
                .sounds
                .get(i as usize)
                .map_or(ptr::null(), |s| &raw const s.header);
        }
    }
    fn snapshot(&mut self) {
        self.trace.int(self.time);
        self.trace.int(self.total as i32);
        for c in &self.channels[..self.total] {
            self.trace.int(self.index(c.sfx));
            for x in [c.pos, c.end, c.leftvol, c.rightvol]
                .into_iter()
                .chain(c.extravol)
            {
                self.trace.int(x);
            }
        }
        for s in &self.ring {
            self.trace.bytes(&s.to_ne_bytes());
        }
        self.trace.checkpoint("dma");
    }
    fn silence(&mut self) {
        self.channels.fill(Channel::default());
        self.total = 0;
        self.rawend = 0;
        self.time = 0;
        self.water(0., 1., 0.5);
        self.paint(1);
    }
    fn setup(&mut self, n: i32, fmt: i32) {
        self.dma = Dma {
            samples: 4096 * n,
            channels: n,
            samplebits: if fmt == 0 { 16 } else { 8 },
            signed8: (fmt == 2) as i32,
            speed: 11025,
            submission_chunk: 1,
            ..Default::default()
        };
        self.ring.fill(0x5a5a);
        self.silence();
    }
    fn random(&mut self, seed: u32) {
        self.rng = Rng(seed);
        self.ring.fill(0x5a5a);
        let v = self.rng.volume();
        self.volume(v);
        for i in 0..8 {
            let loops = self.rng.next(0, 1) != 0;
            let len = self.rng.next(50, 3000);
            self.sounds[i] = self.rng.sound(i as i32 % 2 + 1, len, loops);
        }
        self.time = 4096 - 700 + self.rng.next(0, 100);
        self.total = 64;
        for i in 0..self.total {
            for g in &mut self.channels[i].extravol {
                *g = if self.rng.next(0, 1) != 0 {
                    self.rng.next(1, 300)
                } else {
                    0
                };
            }
            if self.rng.next(0, 5) == 0 {
                continue;
            }
            let idx = self.rng.next(0, 7) as usize;
            self.channels[i].sfx = self.id(idx);
            let c = &mut self.channels[i];
            let len = self.sounds[idx].header.length;
            c.pos = self.rng.next(0, len - 1);
            c.end = self.time + len - c.pos;
            c.leftvol = self.rng.gain();
            c.rightvol = self.rng.gain();
        }
        for s in &mut self.raw {
            s.left = self.rng.next(-40000, 40000) * 256;
            s.right = self.rng.next(-40000, 40000) * 256;
        }
        self.rawend = if self.rng.next(0, 3) != 0 {
            self.time + self.rng.next(0, 3000)
        } else {
            0
        };
        for _ in 0..self.rng.next(0, 2) * 2 {
            self.water(1., 1., 0.1);
        }
        for step in 0..10 {
            if step == 5 {
                let v = self.rng.volume();
                self.volume(v);
            }
            let count = self.rng.next(1, 2600);
            self.paint(self.time + count);
            self.snapshot();
        }
        self.silence();
        self.volume(1.);
        self.total = 1;
        for gain in [32767, 32768] {
            self.channels[0] = Channel {
                sfx: self.id(1),
                pos: 1,
                end: self.time + 11,
                leftvol: gain,
                rightvol: 173,
                ..Default::default()
            };
            self.paint(self.time + 11);
            self.snapshot();
            for pair in &self.mixer.front[..11] {
                self.trace.int(pair.left);
                self.trace.int(pair.right);
            }
            self.trace.checkpoint("wide");
        }
    }
    fn stream(&mut self, rate: i32) {
        self.dma.speed = rate;
        self.time = MAX_RAW_SAMPLES as i32 - 9;
        self.rawend = self.time + 2179;
        for (i, s) in self.raw.iter_mut().enumerate() {
            s.left = i as i32 * 1337;
            s.right = i as i32 * -299;
        }
        self.total = 5;
        for i in 0..4 {
            let len = 513 + i as i32 * 13;
            let mut s = self.rng.sound(i as i32 % 2 + 1, len, false);
            s.header.speed = rate;
            s.header.loopstart = if i == 2 { -1 } else { 29 };
            self.sounds[i] = s;
            self.channels[i] = Channel {
                sfx: self.id(i),
                leftvol: if i == 3 { 0 } else { 355 },
                rightvol: if i == 3 { 0 } else { 151 },
                extravol: [251, 255, 7, 19, 29, 281],
                end: self.time + if i == 0 { len } else { -3 },
                ..Default::default()
            };
        }
        self.channels[4] = Channel {
            sfx: self.id(8),
            leftvol: 127,
            pos: 7,
            end: self.time + 84,
            ..Default::default()
        };
        self.paint(self.time - 1);
        self.paint(self.time);
        for step in 0..6 {
            self.volume(if step == 2 { 0. } else { 0.734375 });
            self.water(
                if step == 0 || step == 4 { 0. } else { 1. },
                if step == 5 { -1. } else { 3. },
                if step == 1 || step == 4 { 0.013 } else { 0.5 },
            );
            self.paint(self.time + if step == 0 { 11 } else { rate / 40 });
            self.snapshot();
        }
    }
    fn alsa(&mut self) {
        self.dma.samples = 3000 * self.dma.channels;
        self.time = 2998;
        self.rawend = self.time + 1089;
        for i in self.time..self.rawend {
            self.raw[i as usize] = SamplePair {
                left: i * 421,
                right: -i * 1331,
            };
        }
        self.paint(self.rawend);
        self.snapshot();
    }
}
#[test]
fn replay_dma() {
    // Match the zero-initialized, static C scratch and DMA storage.
    let mut r = Run {
        mixer: unsafe { std::mem::zeroed() },
        dma: Dma::default(),
        time: 0,
        volume: 0.7,
        total: 0,
        rawend: 0,
        channels: [Channel::default(); MAX_CHANNELS],
        raw: [SamplePair::default(); MAX_RAW_SAMPLES],
        ring: [0; 4096 * 8],
        sounds: unsafe { std::mem::zeroed() },
        ids: [0; 9],
        rng: Rng(1),
        trace: Trace {
            sum: OFFSET,
            lines: String::new(),
        },
    };
    for n in [1, 2, 4, 6, 8] {
        for fmt in 0..3 {
            for seed in [1, 7, 42, 1999, 31337, 65535] {
                r.setup(n, fmt);
                r.random(seed);
            }
            for rate in [
                44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000, 37891, 192000,
            ] {
                r.setup(n, fmt);
                r.stream(rate);
            }
            if n <= 2 {
                r.setup(n, fmt);
                r.alsa();
            }
        }
    }
    let expected = include_str!("fixtures/mix.txt");
    assert_eq!(expected.lines().count(), 2166);
    assert_eq!(r.trace.lines.lines().count(), 2166);
    for (i, (got, want)) in r.trace.lines.lines().zip(expected.lines()).enumerate() {
        assert_eq!(got, want, "mixer record {}", i + 1);
    }
}
#[test]
fn speaker_clipping() {
    let mut mix: Mixer = unsafe { std::mem::zeroed() };
    for n in [1, 2, 4, 6, 8] {
        for x in [-10_000_000, -8388608, -256, 0, 256, 8388352, 10_000_000] {
            mix.front[0] = SamplePair { left: x, right: x };
            mix.extra[0].fill(x);
            let mut out = [123i16; 16];
            let mut job: PaintJob = unsafe { std::mem::zeroed() };
            let mut time = 1;
            job.time = &mut time;
            job.dma = Dma {
                channels: n,
                samples: n * 2,
                samplebits: 16,
                buffer: out.as_mut_ptr().cast(),
                ..Default::default()
            };
            unsafe {
                match n {
                    1 => mix.transfer::<1>(&job, 1),
                    2 => mix.transfer::<2>(&job, 1),
                    4 => mix.transfer::<4>(&job, 1),
                    6 => mix.transfer::<6>(&job, 1),
                    8 => mix.transfer::<8>(&job, 1),
                    _ => unreachable!(),
                }
            }
            for (i, s) in out.into_iter().enumerate() {
                assert_eq!(
                    s,
                    if (n..2 * n).contains(&(i as i32)) {
                        (x / 256).clamp(-32768, 32767) as i16
                    } else {
                        123
                    }
                );
            }
        }
    }
}
