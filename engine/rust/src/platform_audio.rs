// SPDX-License-Identifier: GPL-2.0-or-later
// Driver registry and SDL3 audio backend, from h2shared/snd_sys.c and snd_sdl.c.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2007-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// snd_dma owns the descriptor. Exactly one driver publishes it via shm and
// owns the backing store until shutdown: a calloc ring for SDL (including
// Web Audio), or the device's interleaved mapping for ALSA. Only the SDL
// callback runs off the engine thread. SDL holds the stream lock there; the
// mixer holds the same lock between LockBuffer and Submit. Destroy joins
// outstanding callbacks before the ring is detached and freed.

use crate::snd_playback::{Driver, SND_ChannelLayoutName, SND_NegotiateChannels, SND_ValidChannelRequest};
use crate::snd_types::Dma;
use core::ffi::{c_char, c_void, CStr};
use core::ptr::{self, null, null_mut};

type Text = *const c_char;
type Handle = *mut c_void;

extern "C" {
    static mut shm: *mut Dma;
    static mut desired_speed: i32;
    static mut desired_bits: i32;
    static mut desired_channels: i32;
    static safemode: i32;
    fn COM_CheckParm(name: Text) -> i32;
    fn CON_Printf(flags: u32, fmt: Text, ...);
}

macro_rules! print {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(0, $fmt.as_ptr(), $($arg),*) };
}

unsafe extern "C" fn null_init(_: *mut Dma) -> i32 {
    print!(c"Audio: no sound driver could start\n");
    shm = null_mut();
    0
}

unsafe extern "C" fn null_position() -> i32 { 0 }
unsafe extern "C" fn null_action() {}

static mut NULL_DRIVER: Driver = Driver {
    init: Some(null_init),
    shutdown: Some(null_action),
    position: Some(null_position),
    lock: Some(null_action),
    submit: Some(null_action),
    block: Some(null_action),
    unblock: Some(null_action),
    name: c"NULL".as_ptr(),
    id: 0,
    preferred: 0,
    next: null_mut(),
};

#[no_mangle]
pub static mut snddrv_sdl: Driver = Driver {
    init: Some(S_SDL_Init),
    shutdown: Some(S_SDL_Shutdown),
    position: Some(S_SDL_GetDMAPos),
    lock: Some(S_SDL_LockBuffer),
    submit: Some(S_SDL_Submit),
    block: Some(S_SDL_BlockSound),
    unblock: Some(S_SDL_UnblockSound),
    name: c"SDL".as_ptr(),
    id: 2,
    preferred: 0,
    next: null_mut(),
};

#[cfg(feature = "platform_alsa")]
#[no_mangle]
pub static mut snddrv_alsa: Driver = Driver {
    init: Some(alsa::S_ALSA_Init),
    shutdown: Some(alsa::S_ALSA_Shutdown),
    position: Some(alsa::S_ALSA_GetDMAPos),
    lock: Some(alsa::S_ALSA_LockBuffer),
    submit: Some(alsa::S_ALSA_Submit),
    block: Some(alsa::S_ALSA_BlockSound),
    unblock: Some(alsa::S_ALSA_UnblockSound),
    name: c"ALSA".as_ptr(),
    id: 1,
    preferred: 0,
    next: null_mut(),
};

// Before registration even a client without a device has a valid sink.
// All sound-enabled targets have SDL; ALSA is the optional second choice.
static mut FIRST: *mut Driver = &raw mut NULL_DRIVER;

#[no_mangle]
pub unsafe extern "C" fn S_DriversInit() {
    if FIRST != &raw mut NULL_DRIVER { return; }
    NULL_DRIVER.preferred = (safemode != 0 || COM_CheckParm(c"-nosound".as_ptr()) != 0
        || COM_CheckParm(c"-s".as_ptr()) != 0) as i32;
    #[cfg(feature = "platform_alsa")]
    {
        snddrv_alsa.preferred = (COM_CheckParm(c"-sndalsa".as_ptr()) != 0) as i32;
        snddrv_alsa.next = FIRST;
        FIRST = &raw mut snddrv_alsa;
    }
    snddrv_sdl.preferred = (COM_CheckParm(c"-sndsdl".as_ptr()) != 0) as i32;
    snddrv_sdl.next = FIRST;
    FIRST = &raw mut snddrv_sdl;
}

#[no_mangle]
pub unsafe extern "C" fn S_GetDriverList(out: *mut *mut Driver) {
    *out = FIRST;
}

#[no_mangle]
pub unsafe extern "C" fn S_GetNullDriver(out: *mut *mut Driver) {
    *out = &raw mut NULL_DRIVER;
}

unsafe fn install(dma: *mut Dma, channels: i32, bits: i32, rate: i32, frames: i32) {
    ptr::write_bytes(dma, 0, 1);
    (*dma).channels = channels;
    (*dma).samples = frames * channels;
    (*dma).submission_chunk = 1;
    (*dma).samplebits = bits;
    (*dma).speed = rate;
    shm = dma;
}

unsafe fn detach() {
    (*shm).buffer = null_mut();
    shm = null_mut();
}

#[cfg(feature = "platform_alsa")]
mod alsa;

// Con_Diagf(SND): keep the backend in the interactive sound report,
// suppress the notify overlay, and only emit to the developer console.
const SND_DIAGNOSTIC: u32 = (3 << 8) | 4 | 8 | 2;
const DEFAULT_SPEED: i32 = 44100;

const INIT_AUDIO: u32 = 0x10;
const DEFAULT_PLAYBACK: u32 = u32::MAX;
const U8: u32 = 0x0008;
const S8: u32 = 0x8008;
const S16: u32 = if cfg!(target_endian = "little") { 0x8010 } else { 0x9010 };

#[repr(C)]
#[derive(Copy, Clone, Default)]
struct Spec {
    format: u32,
    channels: i32,
    freq: i32,
}

type Callback = unsafe extern "C" fn(Handle, Handle, i32, i32);
extern "C" {
    fn calloc(count: usize, size: usize) -> Handle;
    fn free(p: Handle);
    fn SDL_InitSubSystem(flags: u32) -> bool;
    fn SDL_QuitSubSystem(flags: u32);
    fn SDL_GetError() -> Text;
    fn SDL_GetCurrentAudioDriver() -> Text;
    fn SDL_OpenAudioDeviceStream(id: u32, spec: *const Spec, cb: Callback, data: Handle) -> Handle;
    fn SDL_GetAudioStreamFormat(stream: Handle, src: *mut Spec, dst: *mut Spec) -> bool;
    fn SDL_SetAudioStreamFormat(stream: Handle, src: *const Spec, dst: *const Spec) -> bool;
    fn SDL_GetAudioStreamDevice(stream: Handle) -> u32;
    fn SDL_GetAudioDeviceFormat(id: u32, spec: *mut Spec, frames: *mut i32) -> bool;
    fn SDL_PutAudioStreamData(stream: Handle, buf: *const c_void, bytes: i32) -> bool;
    fn SDL_DestroyAudioStream(stream: Handle);
    fn SDL_LockAudioStream(stream: Handle) -> bool;
    fn SDL_UnlockAudioStream(stream: Handle) -> bool;
    fn SDL_PauseAudioStreamDevice(stream: Handle) -> bool;
    fn SDL_ResumeAudioStreamDevice(stream: Handle) -> bool;
}

static mut STREAM: Handle = null_mut();

// Round ten callbacks up to a power of two in frames, not mono samples:
// the 5.1 ring also needs to wrap at a whole frame.
fn ring_frames(rate: i32) -> i32 {
    let callback: u32 = match rate {
        ..=11025 => 256,
        ..=22050 => 512,
        ..=44100 => 1024,
        ..=56000 => 2048,
        _ => 4096,
    };
    (callback * 10).next_power_of_two() as i32
}

fn driver_name(driver: &CStr) -> &CStr {
    match driver.to_bytes() {
        b"pipewire" => c"PipeWire",
        b"pulseaudio" => c"PulseAudio",
        b"alsa" => c"ALSA",
        b"wasapi" => c"WASAPI",
        b"coreaudio" => c"Core Audio",
        b"emscripten" => c"Web Audio",
        _ => driver,
    }
}

// SDL copies each submitted span before returning. Feed whole-frame spans
// directly, including across a ring boundary; no allocation on the audio thread.
unsafe extern "C" fn paint(_: Handle, stream: Handle, mut bytes: i32, _: i32) {
    let dma = shm;
    if dma.is_null() {
        // A whole number of frames for every format, including 5.1.
        static SILENCE: [u8; 6144] = [0; 6144];
        while bytes > 0 {
            let n = bytes.min(SILENCE.len() as i32);
            SDL_PutAudioStreamData(stream, SILENCE.as_ptr().cast(), n);
            bytes -= n;
        }
        return;
    }
    let width = (*dma).samplebits / 8;
    let size = (*dma).samples * width;
    let mut offset = (*dma).samplepos * width;
    if offset >= size { offset = 0; }
    while bytes > 0 {
        let n = bytes.min(size - offset);
        SDL_PutAudioStreamData(stream, (*dma).buffer.add(offset as usize).cast(), n);
        offset += n;
        bytes -= n;
        if bytes > 0 { offset = 0; }
    }
    // Preserve the original comparison against *bytes*: at the exact end
    // 16-bit reports samples until the next request, while 8-bit reports 0.
    let position = offset / width;
    (*dma).samplepos = if position >= size { 0 } else { position };
}

unsafe fn stream_format(stream: Handle) -> Option<(Spec, i32)> {
    let mut spec = Spec::default();
    if !SDL_GetAudioStreamFormat(stream, &mut spec, null_mut()) {
        print!(c"Couldn't query audio stream format: %s\n", SDL_GetError());
        return None;
    }
    // SDL converts to the physical device's layout. A successful open alone
    // doesn't tell us whether the rear speakers exist.
    if spec.channels > 2 {
        let mut device = Spec::default();
        if !SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &mut device, null_mut()) {
            device.channels = 0;
        }
        let channels = SND_NegotiateChannels(spec.channels, device.channels);
        if channels != spec.channels {
            let want = Spec { channels, ..spec };
            if SDL_SetAudioStreamFormat(stream, &want, null()) {
                print!(c"SDL audio: device has %d channels, mixing %s instead of %s\n",
                    device.channels, SND_ChannelLayoutName(channels), SND_ChannelLayoutName(spec.channels));
                spec = want;
            } else {
                print!(c"SDL audio: device has %d channels, could not switch to %d (%s); SDL will downmix\n",
                    device.channels, channels, SDL_GetError());
            }
        }
    }
    if spec.channels != 1 && SND_ValidChannelRequest(spec.channels) == 0 {
        print!(c"Unsupported channel count received (%d)\n", spec.channels);
        return None;
    }
    let bits = match spec.format {
        U8 | S8 => 8,
        S16 => 16,
        _ => {
            print!(c"Unsupported audio format received (%u)\n", spec.format);
            return None;
        }
    };
    Some((spec, bits))
}

#[no_mangle]
pub unsafe extern "C" fn S_SDL_Init(dma: *mut Dma) -> i32 {
    if !SDL_InitSubSystem(INIT_AUDIO) {
        print!(c"Couldn't init SDL audio: %s\n", SDL_GetError());
        return 0;
    }
    let mut request = Spec {
        freq: desired_speed,
        format: if desired_bits == 16 { S16 } else { U8 },
        channels: desired_channels,
    };
    let open = |spec: &Spec| SDL_OpenAudioDeviceStream(DEFAULT_PLAYBACK, spec, paint, null_mut());
    let mut stream = open(&request);
    if stream.is_null() && request.freq != DEFAULT_SPEED {
        print!(c"SDL audio: couldn't open %d Hz (%s), trying %d Hz\n",
            request.freq, SDL_GetError(), DEFAULT_SPEED);
        request.freq = DEFAULT_SPEED;
        stream = open(&request);
    }
    if stream.is_null() {
        print!(c"Couldn't open SDL audio: %s\n", SDL_GetError());
        SDL_QuitSubSystem(INIT_AUDIO);
        return 0;
    }
    let Some((spec, bits)) = stream_format(stream) else {
        SDL_DestroyAudioStream(stream);
        SDL_QuitSubSystem(INIT_AUDIO);
        return 0;
    };
    install(dma, spec.channels, bits, spec.freq, ring_frames(spec.freq));
    (*dma).signed8 = (spec.format == S8) as i32;
    if spec.freq != desired_speed {
        print!(c"Warning: Rate set (%d) didn't match requested rate (%d)!\n", spec.freq, desired_speed);
    }
    (*dma).buffer = calloc(1, ((*dma).samples * (bits / 8)) as usize).cast();
    if (*dma).buffer.is_null() {
        SDL_DestroyAudioStream(stream);
        SDL_QuitSubSystem(INIT_AUDIO);
        shm = null_mut();
        print!(c"Failed allocating memory for SDL audio\n");
        return 0;
    }
    let driver = SDL_GetCurrentAudioDriver();
    let reported = if driver.is_null() { c"unknown".as_ptr() } else { driver };
    CON_Printf(SND_DIAGNOSTIC, c"Audio backend: SDL (driver: %s)\n".as_ptr(), reported);
    if driver.is_null() {
        snddrv_sdl.name = c"SDL".as_ptr();
    } else {
        snddrv_sdl.name = driver_name(CStr::from_ptr(driver)).as_ptr();
    }
    STREAM = stream;
    SDL_ResumeAudioStreamDevice(stream);
    1
}

#[no_mangle]
pub unsafe extern "C" fn S_SDL_GetDMAPos() -> i32 { (*shm).samplepos }

#[no_mangle]
pub unsafe extern "C" fn S_SDL_Shutdown() {
    if !shm.is_null() {
        CON_Printf(2, c"Shutting down SDL audio\n".as_ptr());
        SDL_DestroyAudioStream(STREAM);
        STREAM = null_mut();
        snddrv_sdl.name = c"SDL".as_ptr();
        SDL_QuitSubSystem(INIT_AUDIO);
        free((*shm).buffer.cast());
        detach();
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_SDL_LockBuffer() {
    if !STREAM.is_null() { SDL_LockAudioStream(STREAM); }
}
#[no_mangle]
pub unsafe extern "C" fn S_SDL_Submit() {
    if !STREAM.is_null() { SDL_UnlockAudioStream(STREAM); }
}
#[no_mangle]
pub unsafe extern "C" fn S_SDL_BlockSound() {
    if !STREAM.is_null() { SDL_PauseAudioStreamDevice(STREAM); }
}
#[no_mangle]
pub unsafe extern "C" fn S_SDL_UnblockSound() {
    if !STREAM.is_null() { SDL_ResumeAudioStreamDevice(STREAM); }
}
