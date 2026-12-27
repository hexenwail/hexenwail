// SPDX-License-Identifier: GPL-2.0-or-later
// DMA mixer and frame transfer (snd_mix.c, snd_pan_math.h).
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Both sound effects and music have already been resampled to the device
// rate. All cursors here count frames, not bytes or interleaved samples.

use crate::snd_types::{
    Channel, Dma, SamplePair, Sfx, MAX_CHANNELS, MAX_RAW_SAMPLES, SND_EXTRA_CHANNELS,
    SND_MAX_OUTPUT_CHANNELS,
};
use core::{ptr, slice};

const BLOCK: usize = 2048;

struct Mixer {
    front: [SamplePair; BLOCK],
    extra: [[i32; SND_EXTRA_CHANNELS]; BLOCK],
    scale: [i32; 32],
    intensity: f32,
    alpha: f32,
    accum: [f32; SND_MAX_OUTPUT_CHANNELS],
}

struct PaintJob {
    channels: *mut [Channel; MAX_CHANNELS],
    raw: *const [SamplePair; MAX_RAW_SAMPLES],
    time: *mut i32,
    dma: Dma,
    rawend: i32,
    total: i32,
    endtime: i32,
    end: i32,
    gain: i32,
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

extern "C" {
    fn exp(x: f64) -> f64;
    fn log(x: f64) -> f64;
}

fn init_scale(mix: &mut Mixer, volume: f32) {
    // Only the row gain is needed. Multiplying a sign-extended sample by
    // that *integer* is exact, including the truncation before the product.
    for (i, gain) in mix.scale.iter_mut().enumerate() {
        *gain = ((i * 8 * 256) as f32 * volume) as i32;
    }
}

unsafe fn set_water(mix: &mut Mixer, target: f32, waterfx: f32, dt: f64) {
    let target = target * waterfx.clamp(0.0, 2.0);
    let old = f64::from(mix.intensity);
    mix.intensity = if mix.intensity < target {
        ((old + dt * 4.0) as f32).min(target)
    } else if mix.intensity > target {
        ((old - dt * 4.0) as f32).max(target)
    } else {
        return;
    };
    mix.alpha = exp(-f64::from(mix.intensity) * log(12.0)) as f32;
}

// Keep the SSE2 hot loops on both x86 ABIs. Every load and store can be
// unaligned; the scalar tail below also handles large combined static gains.
#[cfg(target_feature = "sse2")]
mod sse2 {
    use super::SamplePair;
    #[cfg(target_arch = "x86")]
    use core::arch::x86::*;
    #[cfg(target_arch = "x86_64")]
    use core::arch::x86_64::*;

    #[inline]
    unsafe fn add(dst: *mut __m128i, v: __m128i) {
        _mm_storeu_si128(dst, _mm_add_epi32(_mm_loadu_si128(dst), v));
    }

    #[inline]
    unsafe fn mix4(dst: *mut __m128i, src: __m128i, lg: __m128i, rg: __m128i) {
        let left = _mm_madd_epi16(src, lg);
        let right = _mm_madd_epi16(src, rg);
        add(dst, _mm_unpacklo_epi32(left, right));
        add(dst.add(1), _mm_unpackhi_epi32(left, right));
    }

    #[inline]
    pub(super) unsafe fn paint<T>(dst: &mut [SamplePair], src: &[T], l: i32, r: i32) -> usize {
        let mut i = 0;
        if core::mem::size_of::<T>() == 1 && ((l | r) as u32) < (1 << 23) {
            // pmaddwd: sample * low byte + (sample << 8) * high part.
            let lg = _mm_set1_epi32((l & 255) | (l >> 8 << 16));
            let rg = _mm_set1_epi32((r & 255) | (r >> 8 << 16));
            while i + 8 <= src.len() {
                let samples = _mm_loadl_epi64(src.as_ptr().add(i).cast());
                let hi = _mm_unpacklo_epi8(_mm_setzero_si128(), samples);
                let lo = _mm_srai_epi16(hi, 8);
                let out = dst.as_mut_ptr().add(i).cast::<__m128i>();
                mix4(out, _mm_unpacklo_epi16(lo, hi), lg, rg);
                mix4(out.add(2), _mm_unpackhi_epi16(lo, hi), lg, rg);
                i += 8;
            }
        } else if core::mem::size_of::<T>() == 2 && (l | r) as u32 <= 32767 {
            // High halves of both gains are zero. Use pmaddwd for exact
            // signed products without decomposing a widening multiply.
            let lg = _mm_set1_epi32(l);
            let rg = _mm_set1_epi32(r);
            while i + 4 <= src.len() {
                let mono = _mm_loadl_epi64(src.as_ptr().add(i).cast());
                let pairs = _mm_unpacklo_epi16(mono, mono);
                mix4(dst.as_mut_ptr().add(i).cast(), pairs, lg, rg);
                i += 4;
            }
        }
        i
    }
}

impl Mixer {
    fn clear(&mut self, raw: &[SamplePair; MAX_RAW_SAMPLES], start: i32, end: i32, rawend: i32, extra: usize) {
        let n = (end - start) as usize;
        let music = (rawend.min(end) - start).max(0) as usize;
        if music != 0 {
            let slot = start as usize & (MAX_RAW_SAMPLES - 1);
            let first = music.min(MAX_RAW_SAMPLES - slot);
            self.front[..first].copy_from_slice(&raw[slot..slot + first]);
            self.front[first..music].copy_from_slice(&raw[..music - first]);
        }
        self.front[music..n].fill(SamplePair::default());
        if extra != 0 {
            self.extra[..n].fill([0; SND_EXTRA_CHANNELS]);
        }
    }

    fn add<T: Copy + Into<i32>>(&mut self, src: &[T], ch: &Channel, gain: i32, extra: usize) {
        let scale = |vol: i32| {
            if core::mem::size_of::<T>() == 1 {
                self.scale[(vol.clamp(0, 255) >> 3) as usize]
            } else {
                vol.wrapping_mul(gain) >> 8
            }
        };
        let l = scale(ch.leftvol);
        let r = scale(ch.rightvol);
        if l != 0 || r != 0 {
            let dst = &mut self.front[..src.len()];
            #[cfg(target_feature = "sse2")]
            let i = unsafe { sse2::paint(dst, src, l, r) };
            #[cfg(not(target_feature = "sse2"))]
            let i = 0;
            for (out, &sample) in dst[i..].iter_mut().zip(&src[i..]) {
                let x = sample.into();
                out.left = out.left.wrapping_add(x.wrapping_mul(l));
                out.right = out.right.wrapping_add(x.wrapping_mul(r));
            }
        }
        // Most positioned sounds reach only one or two speakers.
        for (k, &vol) in ch.extravol[..extra].iter().enumerate() {
            let g = scale(vol);
            if g != 0 {
                for (out, &sample) in self.extra.iter_mut().zip(src) {
                    out[k] = out[k].wrapping_add(sample.into().wrapping_mul(g));
                }
            }
        }
    }

    unsafe fn paint(&mut self, ch: &mut Channel, cache: *const Cache, job: &PaintJob, extra: usize) {
        let data = cache.add(1);
        let sound = &*cache;
        let mut time = *job.time;
        while time < job.end {
            let count = job.end.min(ch.end) - time;
            if count > 0 {
                // A looping channel starts each span at paintbuffer[0], not
                // time-start. This overlap is audible in the original mixer.
                let pos = ch.pos as usize;
                if sound.width == 1 {
                    ch.leftvol = ch.leftvol.min(255);
                    ch.rightvol = ch.rightvol.min(255);
                    let pcm = slice::from_raw_parts(data.cast::<i8>().add(pos), count as usize);
                    self.add(pcm, ch, job.gain, extra);
                } else {
                    let pcm = slice::from_raw_parts(data.cast::<i16>().add(pos), count as usize);
                    self.add(pcm, ch, job.gain, extra);
                }
                ch.pos += count;
                time += count;
            }
            if time >= ch.end {
                if sound.loopstart < 0 {
                    ch.sfx = ptr::null_mut();
                    break;
                }
                ch.pos = sound.loopstart;
                ch.end = time + (sound.length - ch.pos);
            }
        }
    }

    fn filter(&mut self, n: usize, extra: usize) {
        let (front, tail) = self.accum.split_at_mut(2);
        if self.intensity == 0.0 {
            let last = self.front[n - 1];
            front[0] = last.left as f32;
            front[1] = last.right as f32;
            for (acc, &x) in tail.iter_mut().zip(&self.extra[n - 1][..extra]) {
                *acc = x as f32;
            }
            return;
        }
        let alpha = self.alpha;
        for pair in &mut self.front[..n] {
            front[0] += alpha * (pair.left as f32 - front[0]);
            front[1] += alpha * (pair.right as f32 - front[1]);
            pair.left = front[0] as i32;
            pair.right = front[1] as i32;
        }
        if extra != 0 {
            for frame in &mut self.extra[..n] {
                for (acc, x) in tail[..extra].iter_mut().zip(frame) {
                    *acc += alpha * (*x as f32 - *acc);
                    *x = *acc as i32;
                }
            }
        }
    }

    // Specialize the linear spans so stereo needs no extra-buffer reads and
    // LLVM can pack saturated 16-bit pairs. A 5.1 frame has no padding.
    unsafe fn write<const N: usize, T>(&self, job: &PaintJob, n: usize, encode: impl Fn(i32) -> T) {
        let frames = job.dma.samples as usize / N;
        let start = *job.time as usize;
        let mut slot = start & (frames - 1);
        // ALSA can negotiate a non-power-of-two ring. Stereo S16 masks the
        // absolute time at each ring wrap. Mono and 8-bit instead mask after
        // each increment: only the low run of one bits can count upwards.
        let incremental = N == 1 || (N == 2 && core::mem::size_of::<T>() == 1);
        let period = frames & frames.wrapping_neg();
        let mut first = 0;
        while first < n {
            let span = if incremental {
                period - (slot & (period - 1))
            } else {
                frames - slot
            };
            let stop = n.min(first + span);
            let mut out = job.dma.buffer.cast::<T>().add(slot * N);
            for i in first..stop {
                out.write_unaligned(encode(self.front[i].left));
                if N > 1 {
                    out.add(1).write_unaligned(encode(self.front[i].right));
                }
                for k in 2..N {
                    out.add(k).write_unaligned(encode(self.extra[i][k - 2]));
                }
                out = out.add(N);
            }
            slot = if incremental { slot + span } else { start + stop } & (frames - 1);
            first = stop;
        }
    }

    unsafe fn transfer<const N: usize>(&self, job: &PaintJob, n: usize) {
        let pcm16 = |x: i32| (x >> 8).clamp(-32768, 32767) as i16;
        if job.dma.samplebits == 16 {
            self.write::<N, _>(job, n, pcm16);
        } else {
            let bias = if job.dma.signed8 != 0 { 0 } else { 128 };
            self.write::<N, _>(job, n, |x| ((pcm16(x) >> 8) as u8) ^ bias);
        }
    }
}

// Loading can relocate cache blocks or leave via Host_Error. Keep only raw
// pointers to engine storage across the call, and consume each native mono
// cache before asking for the next one. No guard or allocation needs cleanup.
unsafe fn paint_channels(
    mix: *mut Mixer,
    job: &mut PaintJob,
    mut load: impl FnMut(*mut Sfx, i32) -> *const Cache,
) {
    let extra = (job.dma.channels - 2).max(0) as usize;
    while *job.time < job.endtime {
        let start = *job.time;
        job.end = start + (job.endtime - start).min(BLOCK as i32);
        (*mix).clear(&*job.raw, start, job.end, job.rawend, extra);
        for i in 0..job.total as usize {
            let ch = &(*job.channels)[i];
            if !ch.sfx.is_null() && (ch.leftvol != 0 || ch.rightvol != 0
                || ch.extravol[..extra].iter().any(|&v| v != 0))
            {
                let cache = load(ch.sfx, start);
                if !cache.is_null() {
                    (*mix).paint(&mut (*job.channels)[i], cache, job, extra);
                }
            }
        }
        let mix = &mut *mix;
        let n = (job.end - start) as usize;
        mix.filter(n, extra);
        match job.dma.channels {
            1 => mix.transfer::<1>(job, n),
            2 => mix.transfer::<2>(job, n),
            4 => mix.transfer::<4>(job, n),
            6 => mix.transfer::<6>(job, n),
            8 => mix.transfer::<8>(job, n),
            _ => unreachable!(),
        }
        *job.time = job.end;
    }
}

#[cfg(feature = "snd_mix")]
mod engine {
    use super::*;
    use crate::cvar::CvarC;

    extern "C" {
        static mut shm: *mut Dma;
        static mut snd_channels: [Channel; MAX_CHANNELS];
        static mut s_rawsamples: [SamplePair; MAX_RAW_SAMPLES];
        static mut paintedtime: i32;
        static mut s_rawend: i32;
        static mut total_channels: i32;
        static mut sfxvolume: CvarC;
        static mut snd_waterfx: CvarC;
        static mut host_frametime: f64;
    }

    extern "C-unwind" {
        fn S_LoadSound(sfx: *mut Sfx) -> *const Cache;
    }

    // Main thread only; retain filter history between updates and keep the
    // block-sized scratch buffers off the stack, including on the web.
    static mut MIXER: Mixer = unsafe { core::mem::zeroed() };

    #[no_mangle]
    pub unsafe extern "C" fn SND_InitScaletable() {
        init_scale(&mut *(&raw mut MIXER), sfxvolume.value);
    }

    #[no_mangle]
    pub unsafe extern "C" fn S_SetUnderwaterIntensity(target: f32) {
        set_water(&mut *(&raw mut MIXER), target, snd_waterfx.value, host_frametime);
    }

    #[no_mangle]
    pub unsafe extern "C-unwind" fn S_PaintChannels(endtime: i32) {
        // S_Update_ holds the driver's buffer lock until Submit.
        let mut job = PaintJob {
            channels: &raw mut snd_channels,
            raw: &raw const s_rawsamples,
            time: &raw mut paintedtime,
            dma: ptr::read_volatile(shm),
            rawend: s_rawend,
            total: total_channels,
            endtime,
            end: 0,
            gain: (sfxvolume.value * 256.0) as i32,
        };
        paint_channels(&raw mut MIXER, &mut job, |sfx, _| S_LoadSound(sfx));
    }

    // Native differential also compares the fixed-point sums before clipping.
    #[cfg(test)]
    #[no_mangle]
    pub unsafe extern "C" fn hw_snd_test_front() -> *const SamplePair {
        (&raw const MIXER.front).cast()
    }
}
