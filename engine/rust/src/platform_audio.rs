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
// The unlocked sound-info command reads the cursor atomically; that value
// is diagnostic only. It does not publish the ring contents to the mixer.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::snd_playback::{Driver, SND_ChannelLayoutName, SND_NegotiateChannels, SND_ValidChannelRequest};
use crate::snd_types::Dma;
use core::ffi::{c_char, c_void, CStr};
use core::ptr::{self, null, null_mut};
use core::sync::atomic::{AtomicI32, Ordering};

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

// Like CON_Printf, this requires an unsafe call site: in particular, %s
// arguments must point at live C strings until the console returns.
macro_rules! print {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(0, $fmt.as_ptr(), $($arg),*) };
}

/// # Safety
/// Run on the engine thread with the console live and no active driver.
unsafe extern "C" fn null_init(_: *mut Dma) -> i32 {
    // SAFETY: The console takes a literal with no variadic arguments.
    unsafe { print!(c"Audio: no sound driver could start\n"); }
    // SAFETY: No driver or callback owns the descriptor.
    unsafe { shm = null_mut(); }
    0
}

extern "C" fn null_position() -> i32 { 0 }
extern "C" fn null_action() {}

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

/// # Safety
/// Register on the engine thread after argument setup, before driver traversal.
#[no_mangle]
pub unsafe extern "C" fn S_DriversInit() {
    // SAFETY: Only engine-thread registration changes the list head.
    if unsafe { FIRST } != &raw mut NULL_DRIVER { return; }
    // SAFETY: The initialized command line and literal names outlive the queries.
    let disabled = unsafe {
        safemode != 0 || COM_CheckParm(c"-nosound".as_ptr()) != 0
            || COM_CheckParm(c"-s".as_ptr()) != 0
    };
    // SAFETY: The engine has exclusive access to these static nodes until
    // registration finishes. Each next pointer names the previous list head.
    unsafe { NULL_DRIVER.preferred = disabled as i32; }
    #[cfg(feature = "platform_alsa")]
    // SAFETY: The argument name is static; this thread exclusively links
    // the ALSA node ahead of the null sink.
    unsafe {
        snddrv_alsa.preferred = (COM_CheckParm(c"-sndalsa".as_ptr()) != 0) as i32;
        snddrv_alsa.next = FIRST;
        FIRST = &raw mut snddrv_alsa;
    }
    // SAFETY: Same exclusive list construction and command-line lifetime.
    unsafe {
        snddrv_sdl.preferred = (COM_CheckParm(c"-sndsdl".as_ptr()) != 0) as i32;
        snddrv_sdl.next = FIRST;
        FIRST = &raw mut snddrv_sdl;
    }
}

/// # Safety
/// `out` must be a writable driver-pointer slot on the engine thread,
/// disjoint from the registry.
#[no_mangle]
pub unsafe extern "C" fn S_GetDriverList(out: *mut *mut Driver) {
    // SAFETY: Registration cannot race this read; the nodes have static storage.
    let first = unsafe { FIRST };
    // SAFETY: The caller supplies one aligned writable pointer slot.
    unsafe { out.write(first); }
}

/// # Safety
/// `out` must be a writable driver-pointer slot disjoint from the registry.
#[no_mangle]
pub unsafe extern "C" fn S_GetNullDriver(out: *mut *mut Driver) {
    let sink = &raw mut NULL_DRIVER;
    // SAFETY: The caller supplies one aligned writable pointer slot.
    unsafe { out.write(sink); }
}

/// # Safety
/// The engine lends one aligned, writable descriptor through shutdown.
/// No other driver or callback may be active while it is initialized.
unsafe fn install(dma: *mut Dma, channels: i32, bits: i32, rate: i32, frames: i32) {
    // SAFETY: Zero is valid for all fields, including the null buffer. Clear
    // padding as well, before borrowing the now initialized descriptor.
    let descriptor = unsafe {
        ptr::write_bytes(dma, 0, 1);
        &mut *dma
    };
    buffer::configure(descriptor, channels, bits, rate, frames);
    // SAFETY: Engine-thread publication precedes resume or the first mmap.
    unsafe { shm = dma; }
}

/// # Safety
/// The calling driver must still own the published descriptor exclusively;
/// all users of its backing store, including callbacks, must have stopped.
unsafe fn detach() {
    // SAFETY: The descriptor remains writable even after the ring is released.
    let dma = unsafe { &mut *shm };
    dma.buffer = null_mut();
    // SAFETY: No callback or other driver can observe this transition.
    unsafe { shm = null_mut(); }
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

mod buffer {
    #![forbid(unsafe_code)]

    use super::Dma;

    pub(super) fn configure(dma: &mut Dma, channels: i32, bits: i32, rate: i32, frames: i32) {
        dma.channels = channels;
        dma.samples = frames * channels;
        dma.submission_chunk = 1;
        dma.samplebits = bits;
        dma.speed = rate;
    }

    // Round ten callbacks up to a power of two in frames, not mono samples:
    // the 5.1 ring also needs to wrap at a whole frame.
    pub(super) fn ring_frames(rate: i32) -> i32 {
        let callback: u32 = match rate {
            ..=11025 => 256,
            ..=22050 => 512,
            ..=44100 => 1024,
            ..=56000 => 2048,
            _ => 4096,
        };
        (callback * 10).next_power_of_two() as i32
    }

    pub(super) fn byte_len(samples: i32, bits: i32) -> usize {
        (samples * (bits / 8)) as usize
    }

    // SDL requests whole frames. A slice per contiguous span also handles
    // unaligned 16-bit rings and requests that cross several boundaries.
    pub(super) fn feed(ring: &[u8], bits: i32, start: i32, mut bytes: i32,
                       mut put: impl FnMut(&[u8])) -> i32 {
        let width = bits / 8;
        let size = ring.len() as i32;
        let mut offset = start * width;
        if offset >= size { offset = 0; }
        while bytes > 0 {
            let n = bytes.min(size - offset);
            put(&ring[offset as usize..(offset + n) as usize]);
            offset += n;
            bytes -= n;
            if bytes > 0 { offset = 0; }
        }
        // Preserve the original comparison against *bytes*: at the exact end
        // 16-bit reports samples until the next request, while 8-bit reports 0.
        let position = offset / width;
        if position >= size { 0 } else { position }
    }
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

/// # Safety
/// SDL calls with the live playback stream locked. While `shm` is non-null,
/// its format, backing store and length must match the installed ring; the
/// cursor must be in 0..=samples. No mixer may write until the callback ends.
unsafe extern "C" fn paint(_: Handle, stream: Handle, bytes: i32, _: i32) {
    let put = |span: &[u8]| {
        // SAFETY: SDL copies the span before returning. Its length is bounded
        // by the i32 request and the lock keeps this stream alive.
        unsafe { SDL_PutAudioStreamData(stream, span.as_ptr().cast(), span.len() as i32); }
    };
    // SAFETY: Resume publishes shm to this callback; destroy joins it before
    // the engine can replace or detach the descriptor.
    let dma = unsafe { shm };
    if dma.is_null() {
        // A whole number of frames for every format, including 5.1.
        static SILENCE: [u8; 6144] = [0; 6144];
        buffer::feed(&SILENCE, 8, 0, bytes, put);
        return;
    }
    // SAFETY: These fields are immutable during playback. The cursor is a
    // naturally aligned i32 shared with the unlocked diagnostic reader.
    let (data, samples, bits, cursor) = unsafe {
        ((*dma).buffer, (*dma).samples, (*dma).samplebits,
         AtomicI32::from_ptr(&raw mut (*dma).samplepos))
    };
    // SAFETY: The initialized ring has exactly this many bytes, is never
    // freed before destroy returns and cannot be painted under our lock.
    let ring = unsafe { core::slice::from_raw_parts(data, buffer::byte_len(samples, bits)) };
    let position = buffer::feed(ring, bits, cursor.load(Ordering::Relaxed), bytes, put);
    cursor.store(position, Ordering::Relaxed);
}

/// # Safety
/// `stream` must be a live, still-paused SDL playback stream owned by the
/// engine thread. The engine console must be available for diagnostics.
unsafe fn stream_format(stream: Handle) -> Option<(Spec, i32)> {
    let mut spec = Spec::default();
    // SAFETY: SDL writes the source spec to our local; no destination query.
    if !unsafe { SDL_GetAudioStreamFormat(stream, &mut spec, null_mut()) } {
        // SAFETY: SDL_GetError returns a thread-local C string for immediate use.
        unsafe { print!(c"Couldn't query audio stream format: %s\n", SDL_GetError()); }
        return None;
    }
    // SDL converts to the physical device's layout. A successful open alone
    // doesn't tell us whether the rear speakers exist.
    if spec.channels > 2 {
        let mut device = Spec::default();
        // SAFETY: The open stream supplies the ID; device is a writable spec.
        if !unsafe { SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &mut device, null_mut()) } {
            device.channels = 0;
        }
        let channels = SND_NegotiateChannels(spec.channels, device.channels);
        if channels != spec.channels {
            let want = Spec { channels, ..spec };
            // SAFETY: SDL copies the requested source format synchronously.
            if unsafe { SDL_SetAudioStreamFormat(stream, &want, null()) } {
                // SAFETY: Both layout names are static C strings; %d takes i32.
                unsafe {
                    print!(c"SDL audio: device has %d channels, mixing %s instead of %s\n",
                        device.channels, SND_ChannelLayoutName(channels), SND_ChannelLayoutName(spec.channels));
                }
                spec = want;
            } else {
                // SAFETY: Both counts are i32 and the SDL error is still live.
                unsafe {
                    print!(c"SDL audio: device has %d channels, could not switch to %d (%s); SDL will downmix\n",
                        device.channels, channels, SDL_GetError());
                }
            }
        }
    }
    if spec.channels != 1 && SND_ValidChannelRequest(spec.channels) == 0 {
        // SAFETY: The channel count matches the literal's %d.
        unsafe { print!(c"Unsupported channel count received (%d)\n", spec.channels); }
        return None;
    }
    let bits = match spec.format {
        U8 | S8 => 8,
        S16 => 16,
        _ => {
            // SAFETY: The SDL format is a u32 for %u.
            unsafe { print!(c"Unsupported audio format received (%u)\n", spec.format); }
            return None;
        }
    };
    Some((spec, bits))
}

/// # Safety
/// Call on the engine thread with initialized settings and console, no
/// active driver, and an aligned writable `dma` that lives through shutdown.
/// Once started, only touch the ring between LockBuffer and Submit; leave
/// the descriptor to the driver and read its cursor atomically or locked.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_Init(dma: *mut Dma) -> i32 {
    // SAFETY: Engine-thread initialization of the SDL audio subsystem only.
    if !unsafe { SDL_InitSubSystem(INIT_AUDIO) } {
        // SAFETY: The SDL error string remains valid for this console call.
        unsafe { print!(c"Couldn't init SDL audio: %s\n", SDL_GetError()); }
        return 0;
    }
    // SAFETY: Engine-thread settings cannot change during initialization.
    let (speed, bits, channels) = unsafe { (desired_speed, desired_bits, desired_channels) };
    let mut request = Spec {
        freq: speed,
        format: if bits == 16 { S16 } else { U8 },
        channels,
    };
    // SAFETY: SDL copies spec, starts paused and calls paint with its stream
    // locked. The callback uses no userdata, and is joined before teardown.
    let open = |spec: &Spec| unsafe {
        SDL_OpenAudioDeviceStream(DEFAULT_PLAYBACK, spec, paint, null_mut())
    };
    let mut stream = open(&request);
    if stream.is_null() && request.freq != DEFAULT_SPEED {
        // SAFETY: Both rates are i32 and SDL's error string is still live.
        unsafe {
            print!(c"SDL audio: couldn't open %d Hz (%s), trying %d Hz\n",
                request.freq, SDL_GetError(), DEFAULT_SPEED);
        }
        request.freq = DEFAULT_SPEED;
        stream = open(&request);
    }
    if stream.is_null() {
        // SAFETY: Read the error before balancing Init; no stream was opened.
        unsafe {
            print!(c"Couldn't open SDL audio: %s\n", SDL_GetError());
            SDL_QuitSubSystem(INIT_AUDIO);
        }
        return 0;
    }
    // SAFETY: A successful open returned an owned stream, still paused.
    let Some((spec, bits)) = (unsafe { stream_format(stream) }) else {
        // SAFETY: Release that stream before balancing the subsystem reference.
        unsafe {
            SDL_DestroyAudioStream(stream);
            SDL_QuitSubSystem(INIT_AUDIO);
        }
        return 0;
    };
    let frames = buffer::ring_frames(spec.freq);
    // SAFETY: The caller's descriptor is exclusive until resume. The validated
    // format has at most eight channels, two bytes per sample and 65536 frames.
    let samples = unsafe {
        install(dma, spec.channels, bits, spec.freq, frames);
        (*dma).signed8 = (spec.format == S8) as i32;
        (*dma).samples
    };
    if spec.freq != speed {
        // SAFETY: Both rate arguments are i32.
        unsafe { print!(c"Warning: Rate set (%d) didn't match requested rate (%d)!\n", spec.freq, speed); }
    }
    // SAFETY: The bounded size fits usize; keep the allocation paired with
    // free in shutdown. The paused stream cannot yet read the descriptor.
    let ring = unsafe { calloc(1, buffer::byte_len(samples, bits)) };
    if ring.is_null() {
        // SAFETY: Initialization still owns the stream and descriptor; no
        // callback has run. Unpublish before returning failure to the mixer.
        unsafe {
            SDL_DestroyAudioStream(stream);
            SDL_QuitSubSystem(INIT_AUDIO);
            shm = null_mut();
            print!(c"Failed allocating memory for SDL audio\n");
        }
        return 0;
    }
    // SAFETY: Install the initialized allocation before any callback.
    unsafe { (*dma).buffer = ring.cast(); }
    // SAFETY: The audio subsystem is initialized and retains this name
    // until shutdown, when the driver table is reset before SDL quits.
    let driver = unsafe { SDL_GetCurrentAudioDriver() };
    let reported = if driver.is_null() { c"unknown".as_ptr() } else { driver };
    // SAFETY: reported always points to a live C string.
    unsafe { CON_Printf(SND_DIAGNOSTIC, c"Audio backend: SDL (driver: %s)\n".as_ptr(), reported); }
    let name = if driver.is_null() {
        c"SDL".as_ptr()
    } else {
        // SAFETY: Non-null SDL driver names are NUL-terminated.
        driver_name(unsafe { CStr::from_ptr(driver) }).as_ptr()
    };
    // SAFETY: The engine exclusively owns the registry and stream slot.
    // Everything paint can access is initialized before resume.
    unsafe {
        snddrv_sdl.name = name;
        STREAM = stream;
        SDL_ResumeAudioStreamDevice(stream);
    }
    1
}

/// # Safety
/// Run on the engine thread while SDL owns a published descriptor.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_GetDMAPos() -> i32 {
    // SAFETY: The live descriptor's aligned cursor is shared with paint.
    let cursor = unsafe { AtomicI32::from_ptr(&raw mut (*shm).samplepos) };
    cursor.load(Ordering::Relaxed)
}

/// # Safety
/// Run on the engine thread with no mixer lock held and no driver active
/// other than SDL. Keep the descriptor alive until this returns.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_Shutdown() {
    // SAFETY: Only the engine changes the published pointer.
    let dma = unsafe { shm };
    if dma.is_null() { return; }
    // SAFETY: The non-null descriptor identifies our live unlocked stream.
    // Destroy waits out any callback before the subsystem and name go away.
    unsafe {
        CON_Printf(2, c"Shutting down SDL audio\n".as_ptr());
        SDL_DestroyAudioStream(STREAM);
        STREAM = null_mut();
        snddrv_sdl.name = c"SDL".as_ptr();
        SDL_QuitSubSystem(INIT_AUDIO);
    }
    // SAFETY: No remaining user can access the owned calloc allocation.
    unsafe {
        free((*dma).buffer.cast());
        detach();
    }
}

/// # Safety
/// Run on the engine thread. Pair each lock of a live stream with Submit
/// before shutdown; the stream lock excludes the playback callback.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_LockBuffer() {
    // SAFETY: Only this thread installs and destroys the stream.
    let stream = unsafe { STREAM };
    if !stream.is_null() {
        // SAFETY: Non-null denotes a live initialized stream.
        unsafe { SDL_LockAudioStream(stream); }
    }
}

/// # Safety
/// Run on the engine thread, after LockBuffer and after ending all mixer
/// borrows of the ring when the stream is live.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_Submit() {
    // SAFETY: Only this thread installs and destroys the stream.
    let stream = unsafe { STREAM };
    if !stream.is_null() {
        // SAFETY: Caller holds the matching lock and has finished painting.
        unsafe { SDL_UnlockAudioStream(stream); }
    }
}

/// # Safety
/// Run on the engine thread, serialized with SDL init and shutdown.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_BlockSound() {
    // SAFETY: Only this thread installs and destroys the stream.
    let stream = unsafe { STREAM };
    if !stream.is_null() {
        // SAFETY: The device belongs to this live playback stream.
        unsafe { SDL_PauseAudioStreamDevice(stream); }
    }
}

/// # Safety
/// Run on the engine thread, serialized with SDL init and shutdown.
#[no_mangle]
pub unsafe extern "C" fn S_SDL_UnblockSound() {
    // SAFETY: Only this thread installs and destroys the stream.
    let stream = unsafe { STREAM };
    if !stream.is_null() {
        // SAFETY: A published stream still owns its initialized ring.
        unsafe { SDL_ResumeAudioStreamDevice(stream); }
    }
}
