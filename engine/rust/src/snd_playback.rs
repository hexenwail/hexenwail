// SPDX-License-Identifier: GPL-2.0-or-later
// Playback policy from engine/h2shared/snd_dma.c, snd_pan_math.h and snd_sys.h.
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2007-2012  O.Sezer
// Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The platform backends own the device; C owns the cvars and fixed channel
// storage (snd_playback.h). Entries borrow them only during the call. The
// client performs effect loading, BSP queries and painting after playback
// policy returns, so they may re-enter without aliasing these borrows.

use crate::snd_types::*;
use core::{ffi::c_char, ptr, slice};

mod music;

const AMBIENTS: usize = 4;
const STATIC: usize = AMBIENTS + 128;
type Channels = [Channel; MAX_CHANNELS];
type Vector = [f32; 3];

extern "C" {
    fn sqrt(d: f64) -> f64;
    fn atan2(y: f64, x: f64) -> f64;
    fn cos(t: f64) -> f64;
    fn sin(t: f64) -> f64;
    fn rand() -> i32;
    fn strtol(value: *const c_char, end: *mut *mut c_char, base: i32) -> core::ffi::c_long;
    fn atoi(value: *const c_char) -> i32;
}

// platform_audio links the registered list. The client performs Init and
// feeds back failure; selection itself never calls into a driver.
#[repr(C)]
pub struct Driver {
    pub(crate) init: Option<unsafe extern "C" fn(*mut Dma) -> i32>,
    pub(crate) shutdown: Option<unsafe extern "C" fn()>,
    pub(crate) position: Option<unsafe extern "C" fn() -> i32>,
    pub(crate) lock: Option<unsafe extern "C" fn()>,
    pub(crate) submit: Option<unsafe extern "C" fn()>,
    pub(crate) block: Option<unsafe extern "C" fn()>,
    pub(crate) unblock: Option<unsafe extern "C" fn()>,
    pub(crate) name: *const c_char,
    pub(crate) id: i32,
    pub(crate) preferred: i32,
    pub(crate) next: *mut Driver,
}

#[no_mangle]
pub unsafe extern "C" fn hw_snd_driver(first: *mut Driver, failed: i32) -> *mut Driver {
    if failed != 0 {
        // An explicit choice and the null sink both end the search.
        if (*first).preferred != 0 || (*first).id == 0 { return ptr::null_mut(); }
        return (*first).next;
    }
    let mut driver = first;
    while !driver.is_null() {
        if (*driver).preferred != 0 { return driver; }
        driver = (*driver).next;
    }
    first
}

#[no_mangle]
pub unsafe extern "C" fn hw_snd_rate(value: *const c_char) -> i32 {
    let mut end = ptr::null_mut();
    let rate = strtol(value, &mut end, 10);
    if *end == 0 && (8000..=192000).contains(&rate) { rate as i32 } else { 0 }
}

#[repr(C)]
pub struct Options {
    rate: i32,
    bits: i32,
    channels: i32,
    requested: i32,
}

#[no_mangle]
pub unsafe extern "C" fn hw_snd_options(options: &mut Options, rates: *const i32, count: i32,
    legacy: *const c_char, mix: *const c_char, bits: *const c_char, channels: *const c_char,
    mono: i32) -> i32 {
    let mut warnings = 0;
    // -sndspeed only accepts the historical rates. -mixspeed accepts any
    // rate in the device range and takes precedence over both other sources.
    if !legacy.is_null() {
        let rate = hw_snd_rate(legacy);
        if slice::from_raw_parts(rates, count as usize).contains(&rate) {
            options.rate = rate;
        } else { warnings |= 1; }
    }
    if !mix.is_null() {
        let rate = hw_snd_rate(mix);
        if rate != 0 { options.rate = rate; } else { warnings |= 2; }
    }
    if !bits.is_null() {
        let bits = atoi(bits);
        if matches!(bits, 8 | 16) { options.bits = bits; }
    }
    if !channels.is_null() {
        options.requested = atoi(channels);
        if SND_ValidChannelRequest(options.requested) != 0 {
            options.channels = options.requested;
        } else { warnings |= 4; }
    }
    if mono != 0 { options.channels = 1; }
    warnings
}

#[repr(C)]
pub struct Listener<'a> {
    channels: i32,
    view: i32,
    origin: &'a Vector,
    forward: &'a Vector,
    right: &'a Vector,
}

#[repr(C)]
pub struct StaticCache {
    // Mixer clamping and duplicate combining both destroy gains; cache each
    // source separately and remember the earliest loop owning its position.
    owner: [u16; MAX_CHANNELS],
    gains: [[i32; SND_MAX_OUTPUT_CHANNELS]; MAX_CHANNELS],
    end: i32,
    channels: i32,
    view: i32,
}

#[repr(C)]
pub struct Clock {
    buffers: i32,
    previous: i32,
}

#[no_mangle]
pub extern "C" fn SND_ValidChannelRequest(n: i32) -> i32 {
    matches!(n, 2 | 4 | 6 | 8) as i32
}

#[no_mangle]
pub extern "C" fn SND_ChannelLayoutName(n: i32) -> *const c_char {
    match n {
        1 => c"mono",
        2 => c"stereo",
        4 => c"4.0 quad",
        6 => c"5.1 surround",
        8 => c"7.1 surround",
        _ => c"unsupported",
    }.as_ptr()
}

#[no_mangle]
pub extern "C" fn SND_NegotiateChannels(request: i32, device: i32) -> i32 {
    if request <= 2 || device <= 0 || device >= request {
        request
    } else {
        (device & !1).clamp(2, 8)
    }
}

fn dot(a: &Vector, b: &Vector) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

// ITU-R BS.775 azimuths in increasing order, paired with SDL output slots.
// LFE (slot 3 for 5.1/7.1) deliberately has no positional gain.
fn pan(n: i32, right: f32, forward: f32, volume: f32) -> [i32; 8] {
    use core::f64::consts::{PI, FRAC_PI_2};
    let ring: &[(i32, usize)] = match n {
        4 => &[(-135, 2), (-45, 0), (45, 1), (135, 3)],
        6 => &[(-110, 4), (-30, 0), (0, 2), (30, 1), (110, 5)],
        _ => &[(-150, 4), (-90, 6), (-30, 0), (0, 2), (30, 1), (90, 7), (150, 5)],
    };
    let mut gains = [0; 8];
    let azimuth = unsafe { atan2(right as f64, forward as f64) } * (180.0 / PI);
    for (i, &(start, a)) in ring.iter().enumerate() {
        let (end, b) = ring.get(i + 1).copied().unwrap_or((ring[0].0 + 360, ring[0].1));
        let span = (end - start) as f64;
        let mut offset = azimuth - start as f64;
        if offset < 0.0 { offset += 360.0; }
        if offset <= span {
            // Constant power, scaled to match stereo's two centre gains.
            let t = offset / span * FRAC_PI_2;
            let gain = |g: f64| ((volume * g as f32 * core::f32::consts::SQRT_2) as i32).max(0);
            gains[a] = gain(unsafe { cos(t) });
            gains[b] = gain(unsafe { sin(t) });
            break;
        }
    }
    gains
}

#[no_mangle]
pub extern "C" fn hw_snd_spatialize(ch: &mut Channel, listener: &Listener) {
    if ch.entnum == listener.view {
        ch.leftvol = ch.master_vol;
        ch.rightvol = ch.master_vol;
        ch.extravol.fill(0);
        return;
    }
    let mut v: Vector = core::array::from_fn(|i| ch.origin[i] - listener.origin[i]);
    // Preserve VectorNormalize and the C double-expression rounding points.
    let length = unsafe { sqrt(dot(&v, &v) as f64) } as f32;
    let scale = 1.0 - (length * ch.dist_mult) as f64;
    let surround = listener.channels > 2;
    let volume = ch.master_vol as f32 * scale as f32;
    if surround && volume <= 0.0 {
        ch.leftvol = 0;
        ch.rightvol = 0;
        ch.extravol.fill(0);
        return;
    }
    if length != 0.0 {
        let inverse = (1.0 / length as f64) as f32;
        for x in &mut v { *x *= inverse; }
    }
    let right = dot(listener.right, &v);
    if surround {
        let gains = pan(listener.channels, right, dot(listener.forward, &v), volume);
        ch.leftvol = gains[0];
        ch.rightvol = gains[1];
        ch.extravol.copy_from_slice(&gains[2..]);
    } else {
        let balance = if listener.channels == 1 { 0.0 } else { right as f64 };
        let gain = |side: f32| ((ch.master_vol as f32 * (scale * side as f64) as f32) as i32).max(0);
        ch.leftvol = gain((1.0 - balance) as f32);
        ch.rightvol = gain((1.0 + balance) as f32);
    }
}

fn pick(channels: &mut Channels, painted: i32, view: i32, entity: i32, slot: i32) -> Option<&mut Channel> {
    let mut best = None;
    let mut life = i32::MAX;
    for ch in &mut channels[AMBIENTS..STATIC] {
        if slot != 0 && ch.entnum == entity && (slot == -1 || ch.entchannel == slot) {
            return Some(ch);
        }
        if ch.entnum == view && entity != view && !ch.sfx.is_null() { continue; }
        let remaining = ch.end.wrapping_sub(painted);
        if remaining < life {
            life = remaining;
            best = Some(ch);
        }
    }
    best
}

#[no_mangle]
pub extern "C" fn hw_snd_pick(channels: &mut Channels, painted: i32, view: i32, entity: i32, slot: i32) -> *mut Channel {
    let Some(ch) = pick(channels, painted, view, entity, slot) else { return ptr::null_mut() };
    ch.sfx = ptr::null_mut();
    ch
}

#[no_mangle]
pub extern "C" fn hw_snd_start(channels: &mut Channels, listener: &Listener, painted: i32,
    entity: i32, slot: i32, origin: &Vector, volume: f32, attenuation: f32) -> *mut Channel {
    let Some(ch) = pick(channels, painted, listener.view, entity, slot) else { return ptr::null_mut() };
    let attenuation = if attenuation == 4.0 { 1.0 } else { attenuation };
    *ch = Channel {
        origin: *origin,
        dist_mult: (attenuation as f64 / 1000.0) as f32,
        master_vol: (volume * 255.0) as i32,
        entnum: entity,
        entchannel: slot,
        ..Channel::default()
    };
    // Keep even initially silent channels: the listener may teleport to them.
    hw_snd_spatialize(ch, listener);
    ch
}

#[no_mangle]
pub unsafe extern "C" fn hw_snd_loaded(channels: *mut Channels, target: *mut Channel, sfx: *mut Sfx,
    length: i32, painted: i32, speed: i32) {
    // The target was cleared before loading, so it cannot match itself here.
    let duplicate = (&*channels)[AMBIENTS..STATIC].iter().any(|ch| ch.sfx == sfx && ch.pos == 0);
    let limit = (speed / 10).min(length);
    let skip = if duplicate && limit > 0 { rand() % limit } else { 0 };
    (*target).sfx = sfx;
    (*target).pos = skip;
    (*target).end = painted.wrapping_add(length).wrapping_sub(skip);
}

#[no_mangle]
pub extern "C" fn hw_snd_stop(channels: &mut Channels, entity: i32, slot: i32) {
    for ch in &mut channels[AMBIENTS..STATIC] {
        if ch.entnum == entity && (slot == 0 || ch.entchannel == slot) {
            ch.end = 0;
            ch.sfx = ptr::null_mut();
            if slot != 0 { return; }
        }
    }
}

#[no_mangle]
pub extern "C" fn hw_snd_position(channels: &mut Channels, entity: i32, slot: i32, origin: &Vector) {
    for ch in &mut channels[AMBIENTS..STATIC] {
        if ch.entnum == entity && ch.entchannel == slot {
            ch.origin = *origin;
            return;
        }
    }
}

#[no_mangle]
pub extern "C" fn hw_snd_reset(channels: &mut Channels, cache: &mut StaticCache) -> i32 {
    channels.fill(Channel::default());
    cache.end = 0;
    STATIC as i32
}

#[no_mangle]
pub extern "C" fn hw_snd_reserve(cache: &mut StaticCache, count: &mut i32) -> i32 {
    let index = *count;
    if index == MAX_CHANNELS as i32 { return -1; }
    // Failed loads and non-looped samples still consume their reserved slot.
    cache.owner[index as usize] = STATIC as u16;
    *count += 1;
    index
}

#[no_mangle]
pub extern "C" fn hw_snd_static(ch: &mut Channel, listener: &Listener, sfx: *mut Sfx,
    length: i32, loopstart: i32, painted: i32, origin: &Vector, volume: f32, attenuation: f32) -> i32 {
    if loopstart == -1 { return 0; }
    ch.sfx = sfx;
    ch.origin = *origin;
    ch.master_vol = volume as i32;
    ch.dist_mult = ((attenuation / 64.0) as f64 / 1000.0) as f32;
    ch.end = painted.wrapping_add(length);
    hw_snd_spatialize(ch, listener);
    1
}

#[no_mangle]
pub extern "C" fn hw_snd_ambient(channels: &mut Channels, sounds: &[*mut Sfx; AMBIENTS],
    levels: Option<&[u8; AMBIENTS]>, contents: i32, level: f32, elapsed: f64, fade: f32) -> f32 {
    let step = (elapsed * fade as f64) as i32;
    for i in 0..AMBIENTS {
        let ch = &mut channels[i];
        let Some(levels) = levels else { ch.sfx = ptr::null_mut(); continue; };
        ch.sfx = sounds[i];
        let target = (level * levels[i] as f32) as i32;
        let target = if target < 8 { 0 } else { target };
        if ch.master_vol < target {
            ch.master_vol = ch.master_vol.wrapping_add(step).min(target);
        } else if ch.master_vol > target {
            ch.master_vol = ch.master_vol.wrapping_sub(step).max(target);
        }
        ch.leftvol = ch.master_vol;
        ch.rightvol = ch.master_vol;
    }
    if matches!(contents, -5..=-3) { 1.0 } else { 0.0 }
}

#[no_mangle]
pub extern "C" fn hw_snd_listener(cache: &mut StaticCache, old: &Listener,
    origin: &Vector, forward: &Vector, right: &Vector) -> i32 {
    let repeat = old.channels == cache.channels && old.view == cache.view && old.origin == origin
        && old.right == right && (old.channels <= 2 || old.forward == forward);
    cache.channels = old.channels;
    cache.view = old.view;
    repeat as i32
}

fn audible(ch: &Channel, extra: usize) -> bool {
    ch.leftvol != 0 || ch.rightvol != 0 || ch.extravol[..extra].iter().any(|&v| v != 0)
}

#[no_mangle]
pub extern "C" fn hw_snd_update(channels: &mut Channels, count: i32, listener: &Listener,
    cache: &mut StaticCache, reuse: i32, show: i32) -> i32 {
    let extra = (listener.channels - 2).max(0) as usize;
    for i in AMBIENTS..count as usize {
        let ch = &mut channels[i];
        if ch.sfx.is_null() { continue; }
        if i < STATIC {
            hw_snd_spatialize(ch, listener);
            continue;
        }
        let saved = &mut cache.gains[i];
        if reuse != 0 && i < cache.end as usize {
            ch.leftvol = saved[0];
            ch.rightvol = saved[1];
            ch.extravol[..extra].copy_from_slice(&saved[2..2 + extra]);
        } else {
            hw_snd_spatialize(ch, listener);
            if reuse != 0 {
                saved[0] = ch.leftvol;
                saved[1] = ch.rightvol;
                saved[2..2 + extra].copy_from_slice(&ch.extravol[..extra]);
            }
        }
        if !audible(ch, extra) { continue; }
        // Static channels only disappear. If an owner retired, scan forward
        // until the first match (possibly silent, at latest the source itself).
        let sound = ch.sfx;
        let mut owner = cache.owner[i] as usize;
        while channels[owner].sfx != sound { owner += 1; }
        cache.owner[i] = owner as u16;
        if owner != i {
            let (earlier, rest) = channels.split_at_mut(i);
            let dst = &mut earlier[owner];
            let src = &mut rest[0];
            dst.leftvol = dst.leftvol.wrapping_add(core::mem::take(&mut src.leftvol));
            dst.rightvol = dst.rightvol.wrapping_add(core::mem::take(&mut src.rightvol));
            for k in 0..extra {
                dst.extravol[k] = dst.extravol[k].wrapping_add(core::mem::take(&mut src.extravol[k]));
            }
        }
    }
    cache.end = if reuse != 0 { count } else { 0 };
    if show == 0 { return 0; }
    channels[..count as usize].iter().filter(|ch| !ch.sfx.is_null() && audible(ch, extra)).count() as i32
}

#[no_mangle]
pub unsafe extern "C" fn hw_snd_clear(dma: *const Dma, end: &mut i32) {
    let buffer = (&raw const (*dma).buffer).read_volatile();
    if buffer.is_null() { return; }
    let bits = (&raw const (*dma).samplebits).read_volatile();
    let signed8 = (&raw const (*dma).signed8).read_volatile();
    let samples = (&raw const (*dma).samples).read_volatile();
    *end = 0;
    let silence = if bits == 8 && signed8 == 0 { 128 } else { 0 };
    ptr::write_bytes(buffer, silence, samples as usize * (bits as usize / 8));
}

#[no_mangle]
pub extern "C" fn hw_snd_schedule(clock: &mut Clock, samples: i32, channels: i32, speed: i32,
    position: i32, ahead: f32, sound: &mut i32, painted: &mut i32, end: &mut i32) -> i32 {
    // The device reports interleaved samples; the global clocks count frames.
    let frames = samples / channels;
    let wrap = position < clock.previous;
    let reset = wrap && *painted > 0x40000000;
    if reset {
        clock.buffers = 0;
        *painted = frames;
    } else if wrap {
        clock.buffers += 1;
    }
    clock.previous = position;
    *sound = clock.buffers * frames + position / channels;
    *painted = (*painted).max(*sound);
    let lead = (ahead * speed as f32) as i64 as u32;
    *end = (*sound as u32).wrapping_add(lead).min((*sound + frames) as u32) as i32;
    reset as i32
}

#[no_mangle]
pub extern "C" fn hw_snd_block(depth: &mut i32, block: i32) -> i32 {
    if block != 0 {
        *depth += 1;
        (*depth == 1) as i32
    } else if *depth != 0 {
        *depth -= 1;
        (*depth == 0) as i32
    } else { 0 }
}

// Native PCM stays on contiguous, vectorizable spans (including unaligned
// signed 16-bit input); resampling uses the original f32 nearest-sample clock.
unsafe fn pcm<const WIDTH: usize, const N: usize>(out: &mut [SamplePair; MAX_RAW_SAMPLES], end: &mut i32,
    data: *const u8, frames: usize, gain: i32, scale: f32) {
    if frames == 0 { return; }
    // Byte-array frames have alignment one. This keeps all per-lane offsets
    // constant and allows vectorization without alignment or bounds tests.
    let input = slice::from_raw_parts(data.cast::<[[u8; WIDTH]; N]>(), frames);
    let sample = |bytes: &[u8; WIDTH]| {
        let value = if WIDTH == 1 { (bytes[0] as i32 - 128) << 8 }
            else { i16::from_ne_bytes([bytes[0], bytes[1]]) as i32 };
        value.wrapping_mul(gain)
    };
    let frame = |src: &[[u8; WIDTH]; N]| SamplePair {
        left: sample(&src[0]), right: sample(&src[N - 1])
    };
    let mut i = 0;
    if scale == 1.0 {
        while i < frames {
            let slot = *end as usize & (MAX_RAW_SAMPLES - 1);
            let span = (MAX_RAW_SAMPLES - slot).min(frames - i);
            for (dest, src) in out[slot..slot + span].iter_mut().zip(&input[i..i + span]) {
                *dest = frame(src);
            }
            i += span;
            *end = end.wrapping_add(span as i32);
        }
    } else {
        loop {
            let src = (i as f32 * scale) as usize;
            if src >= frames { break; }
            out[*end as usize & (MAX_RAW_SAMPLES - 1)] = frame(&input[src]);
            *end = end.wrapping_add(1);
            i += 1;
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn hw_snd_raw(out: &mut [SamplePair; MAX_RAW_SAMPLES], end: &mut i32,
    painted: i32, speed: i32, samples: i32, rate: i32, width: i32, channels: i32,
    data: *const u8, volume: f32) -> i32 {
    *end = (*end).max(painted);
    let gain = (256.0 * volume) as i32;
    let scale = rate as f32 / speed as f32;
    let frames = samples.max(0) as usize;
    match (width, channels) {
        (1, 1) => pcm::<1, 1>(out, end, data, frames, gain, scale),
        (1, 2) => pcm::<1, 2>(out, end, data, frames, gain, scale),
        (2, 1) => pcm::<2, 1>(out, end, data, frames, gain, scale),
        (2, 2) => pcm::<2, 2>(out, end, data, frames, gain, scale),
        _ => {
            // A future unsupported codec must still advance the fill loop.
            let mut i = 0;
            while ((i as f32 * scale) as usize) < frames {
                out[*end as usize & (MAX_RAW_SAMPLES - 1)] = SamplePair::default();
                *end = end.wrapping_add(1);
                i += 1;
            }
            return 0;
        }
    }
    1
}
