// SPDX-License-Identifier: GPL-2.0-or-later
// DMA mixer and frame transfer (snd_mix.c, snd_pan_math.h).
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Both sound effects and music have already been resampled to the device
// rate. All cursors here count frames, not bytes or interleaved samples.

use crate::snd_types::{
    Cache, Channel, Dma, SamplePair, Sfx, MAX_CHANNELS, MAX_RAW_SAMPLES, SND_EXTRA_CHANNELS,
    SND_MAX_OUTPUT_CHANNELS,
};
use core::ptr;

// Both the mixer and the playback-only client can link a host effect loader.
#[cfg(any(feature = "snd_mix", feature = "playback_client"))]
extern "C-unwind" {
    /// # Safety
    /// Pass a live effect on the engine thread with no channel or payload
    /// borrows across the call. A non-null result is a cache header followed
    /// by mono PCM, valid only until the next cache relocation or eviction.
    pub(crate) fn S_LoadSound(sfx: *mut Sfx) -> *mut Cache;
}

const BLOCK: usize = 2048;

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

// The standalone replay includes this file at crate scope, so the lint
// boundaries live on inline modules rather than in a file-level attribute.
#[forbid(unsafe_code)]
mod algorithm {
    use super::*;
    use core::mem::MaybeUninit;

    pub(super) struct Mixer {
        pub(super) front: [SamplePair; BLOCK],
        pub(super) extra: [[i32; SND_EXTRA_CHANNELS]; BLOCK],
        scale: [i32; 32],
        intensity: f32,
        alpha: f32,
        accum: [f32; SND_MAX_OUTPUT_CHANNELS],
    }

    pub(super) struct Block {
        pub(super) start: i32,
        pub(super) end: i32,
        pub(super) extra: usize,
        pub(super) gain: i32,
    }

    impl Block {
        pub(super) fn active(&self, ch: &Channel) -> bool {
            let extra = self.extra;
            !ch.sfx.is_null() && (ch.leftvol != 0 || ch.rightvol != 0
                || ch.extravol[..extra].iter().any(|&v| v != 0))
        }
    }

    pub(super) fn init_scale(mix: &mut Mixer, volume: f32) {
        // Only the row gain is needed. Multiplying a sign-extended sample by
        // that *integer* is exact, including the truncation before the product.
        for (i, gain) in mix.scale.iter_mut().enumerate() {
            *gain = ((i * 8 * 256) as f32 * volume) as i32;
        }
    }

    pub(super) fn set_water(mix: &mut Mixer, target: f32, waterfx: f32, dt: f64) {
        let target = target * waterfx.clamp(0.0, 2.0);
        let old = f64::from(mix.intensity);
        mix.intensity = if mix.intensity < target {
            ((old + dt * 4.0) as f32).min(target)
        } else if mix.intensity > target {
            ((old - dt * 4.0) as f32).max(target)
        } else {
            return;
        };
        mix.alpha = adapter::exp(-f64::from(mix.intensity) * adapter::log(12.0)) as f32;
    }

    pub(super) trait Sample: Copy + Into<i32> {
        #[cfg(target_feature = "sse2")]
        fn paint_front(dst: &mut [SamplePair], src: &[Self], l: i32, r: i32) -> usize;
    }

    #[cfg(not(target_feature = "sse2"))]
    impl<T: Copy + Into<i32>> Sample for T {}

    impl Mixer {
        #[cfg(feature = "snd_mix")]
        pub(super) const ZERO: Self = Self {
            front: [SamplePair { left: 0, right: 0 }; BLOCK],
            extra: [[0; SND_EXTRA_CHANNELS]; BLOCK],
            scale: [0; 32],
            intensity: 0.0,
            alpha: 0.0,
            accum: [0.0; SND_MAX_OUTPUT_CHANNELS],
        };

        pub(super) fn clear(&mut self, raw: &[SamplePair; MAX_RAW_SAMPLES], block: &Block, rawend: i32) {
            let Block { start, end, extra, .. } = *block;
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

        fn add<T: Sample>(&mut self, src: &[T], ch: &Channel, gain: i32, extra: usize) {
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
                let i = T::paint_front(dst, src, l, r);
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

        pub(super) fn paint<T: Sample>(&mut self, ch: &mut Channel, pcm: &[T], loopstart: i32, block: &Block) {
            let mut time = block.start;
            while time < block.end {
                let count = block.end.min(ch.end) - time;
                if count > 0 {
                    // A looping channel starts each span at paintbuffer[0], not
                    // time-start. This overlap is audible in the original mixer.
                    let pos = ch.pos as usize;
                    if core::mem::size_of::<T>() == 1 {
                        ch.leftvol = ch.leftvol.min(255);
                        ch.rightvol = ch.rightvol.min(255);
                    }
                    self.add(&pcm[pos..pos + count as usize], ch, block.gain, block.extra);
                    ch.pos += count;
                    time += count;
                }
                if time >= ch.end {
                    if loopstart < 0 {
                        ch.sfx = ptr::null_mut();
                        break;
                    }
                    ch.pos = loopstart;
                    ch.end = time + (pcm.len() as i32 - ch.pos);
                }
            }
        }

        pub(super) fn filter(&mut self, n: usize, extra: usize) {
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
        pub(super) fn write<const N: usize, T>(
            &self, first: usize, dst: &mut [[MaybeUninit<T>; N]], encode: impl Fn(i32) -> T,
        ) {
            for (i, out) in (first..).zip(dst) {
                out[0].write(encode(self.front[i].left));
                if N > 1 {
                    out[1].write(encode(self.front[i].right));
                }
                for k in 2..N {
                    out[k].write(encode(self.extra[i][k - 2]));
                }
            }
        }
    }

    pub(super) fn pcm16(x: i32) -> i16 {
        (x >> 8).clamp(-32768, 32767) as i16
    }

    pub(super) fn encode8(signed8: i32) -> impl Fn(i32) -> u8 {
        let bias = if signed8 != 0 { 0 } else { 128 };
        move |x| ((pcm16(x) >> 8) as u8) ^ bias
    }

    pub(super) fn spans<const N: usize>(
        start: usize, n: usize, frames: usize, wide: bool, mut emit: impl FnMut(usize, usize, usize),
    ) {
        let mut slot = start & (frames - 1);
        // ALSA can negotiate a non-power-of-two ring. Stereo S16 masks the
        // absolute time at each ring wrap. Mono and 8-bit instead mask after
        // each increment: only the low run of one bits can count upwards.
        let incremental = N == 1 || (N == 2 && !wide);
        let period = frames & frames.wrapping_neg();
        let mut first = 0;
        while first < n {
            let span = if incremental {
                period - (slot & (period - 1))
            } else {
                frames - slot
            };
            let stop = n.min(first + span);
            emit(slot, first, stop - first);
            slot = if incremental { slot + span } else { start + stop } & (frames - 1);
            first = stop;
        }
    }
}

use algorithm::Mixer;
#[cfg(any(test, feature = "snd_mix"))]
use algorithm::{init_scale, set_water};

// Keep the SSE2 hot loops on both x86 ABIs. Only signed i8/i16 slices can
// reach the vector loads. Larger combined static gains use the scalar loop.
#[cfg(target_feature = "sse2")]
#[deny(unsafe_op_in_unsafe_fn)]
mod sse2 {
    use super::{algorithm::Sample, SamplePair};
    #[cfg(target_arch = "x86")]
    use core::arch::x86::*;
    #[cfg(target_arch = "x86_64")]
    use core::arch::x86_64::*;

    #[inline]
    fn mix4(dst: &mut [SamplePair], src: __m128i, lg: __m128i, rg: __m128i) {
        let out = dst[..4].as_mut_ptr().cast::<__m128i>();
        // SAFETY: this module is compiled only for SSE2 targets.
        let (lo, hi) = unsafe {
            let left = _mm_madd_epi16(src, lg);
            let right = _mm_madd_epi16(src, rg);
            (_mm_unpacklo_epi32(left, right), _mm_unpackhi_epi32(left, right))
        };
        // SAFETY: four repr(C) i32 pairs are exactly two initialized vectors,
        // exclusively borrowed above. Neither load nor store needs alignment.
        unsafe {
            _mm_storeu_si128(out, _mm_add_epi32(_mm_loadu_si128(out), lo));
            let next = out.add(1);
            _mm_storeu_si128(next, _mm_add_epi32(_mm_loadu_si128(next), hi));
        }
    }

    impl Sample for i8 {
        #[inline]
        fn paint_front(dst: &mut [SamplePair], src: &[Self], l: i32, r: i32) -> usize {
            if (l | r) as u32 >= (1 << 23) {
                return 0;
            }
            // pmaddwd: sample * low byte + (sample << 8) * high part.
            // SAFETY: SSE2 is enabled; these operations only broadcast gains.
            let gain = |g: i32| unsafe { _mm_set1_epi32((g & 255) | (g >> 8 << 16)) };
            let (lg, rg) = (gain(l), gain(r));
            let mut i = 0;
            for (samples, out) in src.chunks_exact(8).zip(dst.chunks_exact_mut(8)) {
                // SAFETY: loadl reads exactly eight unaligned bytes from this
                // complete chunk. The remaining operations are SSE2 shuffles.
                let (a, b) = unsafe {
                    let samples = _mm_loadl_epi64(samples.as_ptr().cast());
                    let hi = _mm_unpacklo_epi8(_mm_setzero_si128(), samples);
                    let lo = _mm_srai_epi16(hi, 8);
                    (_mm_unpacklo_epi16(lo, hi), _mm_unpackhi_epi16(lo, hi))
                };
                mix4(out, a, lg, rg);
                mix4(&mut out[4..], b, lg, rg);
                i += 8;
            }
            i
        }
    }

    impl Sample for i16 {
        #[inline]
        fn paint_front(dst: &mut [SamplePair], src: &[Self], l: i32, r: i32) -> usize {
            if (l | r) as u32 > 32767 {
                return 0;
            }
            // High halves of both gains are zero. Use pmaddwd for exact
            // signed products without decomposing a widening multiply.
            // SAFETY: SSE2 is enabled; these operations only broadcast gains.
            let (lg, rg) = unsafe { (_mm_set1_epi32(l), _mm_set1_epi32(r)) };
            let mut i = 0;
            for (samples, out) in src.chunks_exact(4).zip(dst.chunks_exact_mut(4)) {
                // SAFETY: each chunk contains four initialized i16s, exactly
                // the eight bytes read by the unaligned SSE2 load.
                let pairs = unsafe {
                    let mono = _mm_loadl_epi64(samples.as_ptr().cast());
                    _mm_unpacklo_epi16(mono, mono)
                };
                mix4(out, pairs, lg, rg);
                i += 4;
            }
            i
        }
    }
}

#[deny(unsafe_op_in_unsafe_fn)]
mod adapter {
    use super::*;
    use algorithm::{encode8, pcm16, spans, Block};
    use core::{mem::MaybeUninit, slice};

    pub(super) use crate::libm_math::exp;

    pub(super) use crate::libm_math::log;

    impl Mixer {
        /// # Safety
        /// `time` must be readable. DMA must describe at least one frame of N
        /// interleaved channels in one live allocation; each output span must
        /// be exclusively writable and disjoint from the mixer and job.
        pub(super) unsafe fn transfer<const N: usize>(&self, job: &PaintJob, n: usize) {
            // SAFETY: the frame clock is readable throughout this transfer.
            let start = unsafe { *job.time } as usize;
            let frames = job.dma.samples as usize / N;
            let wide = job.dma.samplebits == 16;
            spans::<N>(start, n, frames, wide, |slot, first, len| {
                // Borrow only the current linear span. Both encodings have
                // byte alignment and never read the previous DMA contents.
                if wide {
                    let ring = job.dma.buffer.cast::<[MaybeUninit<[u8; 2]>; N]>();
                    // SAFETY: spans stops at or before the ring end, and the
                    // driver grants exclusive access to these len S16 frames.
                    let out = unsafe { slice::from_raw_parts_mut(ring.add(slot), len) };
                    self.write(first, out, |x| pcm16(x).to_ne_bytes());
                } else {
                    let ring = job.dma.buffer.cast::<[MaybeUninit<u8>; N]>();
                    // SAFETY: same span bound, with N bytes per frame here.
                    let out = unsafe { slice::from_raw_parts_mut(ring.add(slot), len) };
                    self.write(first, out, encode8(job.dma.signed8));
                }
            });
        }
    }

    /// # Safety
    /// `mix`, `channels`, `time` and `raw` must point to disjoint, initialized
    /// storage, exclusively accessible between loader calls. `total` must fit
    /// the channel array. DMA must satisfy `transfer` for its channel count.
    /// `load` receives live effect handles and returns null or an aligned Cache
    /// followed in the same allocation by `length` initialized mono samples
    /// (native i8 or i16), stable and separate from mixer state until next load.
    pub(super) unsafe fn paint_channels(
        mix: *mut Mixer,
        job: &mut PaintJob,
        mut load: impl FnMut(*mut Sfx, i32) -> *const Cache,
    ) {
        let extra = (job.dma.channels - 2).max(0) as usize;
        loop {
            // SAFETY: job.time names the live engine frame clock.
            let start = unsafe { *job.time };
            if start >= job.endtime {
                return;
            }
            job.end = start + (job.endtime - start).min(BLOCK as i32);
            let block = Block { start, end: job.end, extra, gain: job.gain };
            // SAFETY: the music ring is initialized and disjoint from scratch.
            let (mixer, raw) = unsafe { (&mut *mix, &*job.raw) };
            mixer.clear(raw, &block, job.rawend);
            for i in 0..job.total as usize {
                // SAFETY: i is within the initialized channel array. This
                // shared borrow ends before load can call back into the engine.
                let ch = unsafe { &(*job.channels)[i] };
                if !block.active(ch) {
                    continue;
                }
                // Loading can relocate caches or leave via Host_Error. Keep
                // only raw engine pointers across the call, with no guards.
                let cache = load(ch.sfx, start);
                if cache.is_null() {
                    continue;
                }
                // SAFETY: load returned a live header; reacquire the disjoint
                // mixer and channel only until this cache has been consumed.
                let (sound, mixer, ch) = unsafe { (&*cache, &mut *mix, &mut (*job.channels)[i]) };
                let len = sound.length as usize;
                let data = cache.wrapping_add(1);
                if sound.width == 1 {
                    // SAFETY: the cache contains len initialized signed bytes.
                    let pcm = unsafe { slice::from_raw_parts(data.cast::<i8>(), len) };
                    mixer.paint(ch, pcm, sound.loopstart, &block);
                } else {
                    // SAFETY: the i32-aligned header ends on an i16 boundary
                    // and the loader supplied len native-endian shorts there.
                    let pcm = unsafe { slice::from_raw_parts(data.cast::<i16>(), len) };
                    mixer.paint(ch, pcm, sound.loopstart, &block);
                }
            }
            // SAFETY: all cache and channel borrows have ended; the mixer
            // stays exclusive through filter and transfer, with no callbacks.
            let mixer = unsafe { &mut *mix };
            let n = (job.end - start) as usize;
            mixer.filter(n, extra);
            // SAFETY: dispatch matches the driver's interleaved frame width;
            // the clock and output spans remain accessible until submission.
            unsafe {
                match job.dma.channels {
                    1 => mixer.transfer::<1>(job, n),
                    2 => mixer.transfer::<2>(job, n),
                    4 => mixer.transfer::<4>(job, n),
                    6 => mixer.transfer::<6>(job, n),
                    8 => mixer.transfer::<8>(job, n),
                    _ => unreachable!(),
                }
            }
            // SAFETY: the clock is writable and separate from DMA storage.
            unsafe { *job.time = job.end };
        }
    }
}

#[cfg(any(test, feature = "snd_mix"))]
use adapter::paint_channels;

#[cfg(feature = "snd_mix")]
#[deny(unsafe_op_in_unsafe_fn)]
mod engine {
    use super::*;
    use crate::snd_types::dma::{paintedtime, s_rawend, shm};
    #[cfg(feature = "playback_client")]
    use crate::snd_playback::dma_client::{
        s_rawsamples, sfxvolume, snd_channels, snd_waterfx, total_channels,
    };
    #[cfg(not(feature = "playback_client"))]
    use crate::cvar::CvarC;

    #[cfg(not(feature = "playback_client"))]
    extern "C" {
        static mut snd_channels: [Channel; MAX_CHANNELS];
        static mut s_rawsamples: [SamplePair; MAX_RAW_SAMPLES];
        static mut total_channels: i32;
        static mut sfxvolume: CvarC;
        static mut snd_waterfx: CvarC;
    }
    use crate::libc_ffi::host_frametime;

    // Main thread only; retain filter history between updates and keep the
    // block-sized scratch buffers off the stack, including on the web.
    static mut MIXER: Mixer = Mixer::ZERO;

    /// # Safety
    /// Run on the engine thread with exclusive mixer access and a live volume cvar.
    #[no_mangle]
    pub unsafe extern "C" fn SND_InitScaletable() {
        // SAFETY: the mixer is idle and the engine owns the initialized cvar.
        let (mix, volume) = unsafe { (&mut *(&raw mut MIXER), sfxvolume.value) };
        init_scale(mix, volume);
    }

    /// # Safety
    /// Run on the engine thread with exclusive mixer access and initialized
    /// water and frame timing globals.
    #[no_mangle]
    pub unsafe extern "C" fn S_SetUnderwaterIntensity(target: f32) {
        // SAFETY: only the main thread accesses the mixer and these globals.
        let (mix, fx, dt) = unsafe { (&mut *(&raw mut MIXER), snd_waterfx.value, host_frametime) };
        set_water(mix, target, fx, dt);
    }

    /// # Safety
    /// Run on the engine thread with initialized, exclusively owned mixer,
    /// channel, raw music and clock state. Active handles must be loadable.
    /// Hold the driver's lock through submission; `shm` must describe a live
    /// writable ring of 8- or 16-bit samples with 1, 2, 4, 6 or 8 channels.
    #[no_mangle]
    pub unsafe extern "C-unwind" fn S_PaintChannels(endtime: i32) {
        // SAFETY: the driver keeps its descriptor live under the buffer lock.
        let dma = unsafe { ptr::read_volatile(shm) };
        // SAFETY: the audio update owns these initialized main-thread globals.
        let (rawend, total, volume) = unsafe { (s_rawend, total_channels, sfxvolume.value) };
        let mut job = PaintJob {
            channels: &raw mut snd_channels,
            raw: &raw const s_rawsamples,
            time: &raw mut paintedtime,
            dma,
            rawend,
            total,
            endtime,
            end: 0,
            gain: (volume * 256.0) as i32,
        };
        // SAFETY: the engine arrays and clock are disjoint from scratch and
        // the locked ring. Active channels carry live handles; S_LoadSound
        // returns null or a native mono cache usable until the next load.
        unsafe { paint_channels(&raw mut MIXER, &mut job, |sfx, _| S_LoadSound(sfx)) };
    }

    /// Native differential also compares the fixed-point sums before clipping.
    ///
    /// # Safety
    /// Read only the last painted block, on the mixer thread, before repainting.
    #[cfg(test)]
    #[no_mangle]
    pub unsafe extern "C" fn hw_snd_test_front() -> *const SamplePair {
        // SAFETY: project the static's front array without creating a reference.
        unsafe { (&raw const MIXER.front).cast() }
    }
}
