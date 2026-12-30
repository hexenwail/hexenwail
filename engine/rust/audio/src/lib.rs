// SPDX-License-Identifier: GPL-2.0-or-later
// Streaming sound codec interface, from engine/h2shared/snd_wave.c.
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_op_in_unsafe_fn)]

// Keep a single archive and a single panic runtime in a sound-enabled client.
use core::ffi::{c_char, c_int, c_void};
use core::ptr;
pub use engine_rs::*;
use quakefs::{FSHandleC, FS_fread, FS_ftell};
#[cfg(feature = "mixer")]
mod effects;
#[cfg(feature = "ffmpeg")]
mod ffmpeg;
#[cfg(feature = "fluidsynth")]
mod fluid;
#[cfg(any(feature = "fluidsynth", all(windows,feature = "winmm")))]
mod midi;
#[cfg(feature = "winmm")]
mod sequence;
#[cfg(all(windows,feature = "winmm"))]
mod winmm;
#[cfg(any(feature = "fluidsynth", feature = "timidity"))]
mod soundfont;
#[cfg(feature = "timidity")]
mod timidity;
#[cfg(feature = "opus")]
mod opus;
mod registry;
mod stream;
#[cfg(any(feature = "xmp", feature = "timidity"))]
mod tracker;
#[cfg(feature = "xmp")]
mod xmp;
#[cfg(feature = "umx")]
mod umx;
use registry::S_CodecUtilClose;
use stream::Audio;

// snd_codec.h and snd_codeci.h. The codec list owns the next link; each
// stream owns its decoder and the filesystem handle until S_CodecUtilClose.
#[repr(C)]
struct Info {
    rate: c_int,
    bits: c_int,
    width: c_int,
    channels: c_int,
    samples: c_int,
    blocksize: c_int,
    size: c_int,
    dataofs: c_int,
}

#[repr(C)]
struct Stream {
    fh: FSHandleC,
    pak: c_int,
    name: [c_char; 64],
    info: Info,
    status: c_int,
    codec: *mut Codec,
    looping: c_int,
    private: *mut c_void,
}

#[repr(C)]
pub struct Codec {
    kind: u32,
    initialized: c_int,
    ext: *const c_char,
    initialize: extern "C" fn() -> c_int,
    shutdown: extern "C" fn(),
    open: unsafe extern "C" fn(*mut Stream) -> c_int,
    read: unsafe extern "C" fn(*mut Stream, c_int, *mut c_void) -> c_int,
    rewind: unsafe extern "C" fn(*mut Stream) -> c_int,
    jump: Option<unsafe extern "C" fn(*mut Stream, c_int) -> c_int>,
    close: unsafe extern "C" fn(*mut Stream),
    next: *mut Codec,
}

extern "C" {
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
}

/// # Safety
/// `s` is an exclusive, zero-initialized registry stream with an open VFS
/// window, a terminated name and no decoder yet. The host serializes opens.
unsafe fn open(s: *mut Stream, format: &str) -> c_int {
    // Keep the VFS window: an embedded UMX track may begin part way through
    // a PAK member. Symphonia owns the data, never the engine's FILE handle.
    // SAFETY: the registry lends the whole stream until this callback returns.
    let stream = unsafe { &mut *s };
    let fh = &mut stream.fh;
    // SAFETY: the registry owns the live file or inflated member.
    let pos = unsafe { FS_ftell(fh) };
    if pos < 0 || pos >= fh.length {
        return 0;
    }
    let len = (fh.length - pos) as usize;
    let mut input = Vec::<u8>::new();
    if input.try_reserve_exact(len).is_err()
        // SAFETY: successful reserve provides len writable bytes disjoint from fh.
        || unsafe { FS_fread(input.as_mut_ptr().cast(), 1, len, fh) } != len
    {
        // SAFETY: the stream's name is terminated and matches the single %s.
        unsafe { CON_Printf(0, c"Failed to read %s\n".as_ptr(), stream.name.as_ptr()) };
        return 0;
    }
    // SAFETY: the byte-sized read initialized exactly len bytes.
    unsafe { input.set_len(len) };
    let Some(audio) = Audio::open(input, format) else {
        // SAFETY: the stream's name is terminated and matches the single %s.
        unsafe { CON_Printf(0, c"Unsupported audio in %s\n".as_ptr(), stream.name.as_ptr()) };
        return 0;
    };
    stream.info.rate = audio.rate;
    stream.info.channels = audio.channels;
    stream.info.bits = 16;
    stream.info.width = 2;
    stream.private = Box::into_raw(Box::new(audio)).cast();
    1
}

/// # Safety
/// `s` must satisfy the registry open contract of [`open`].
unsafe extern "C" fn open_wave(s: *mut Stream) -> c_int {
    // SAFETY: the WAV callback receives the unopened registry stream.
    unsafe { open(s, "wav") }
}
#[cfg(feature = "vorbis")]
/// # Safety
/// `s` must satisfy the registry open contract of [`open`].
unsafe extern "C" fn open_vorbis(s: *mut Stream) -> c_int {
    // SAFETY: the Vorbis callback receives the unopened registry stream.
    unsafe { open(s, "ogg") }
}
#[cfg(feature = "flac")]
/// # Safety
/// `s` must satisfy the registry open contract of [`open`].
unsafe extern "C" fn open_flac(s: *mut Stream) -> c_int {
    // SAFETY: the FLAC callback receives the unopened registry stream.
    unsafe { open(s, "flac") }
}
#[cfg(feature = "mp3")]
/// # Safety
/// `s` must satisfy the registry open contract of [`open`].
unsafe extern "C" fn open_mpeg(s: *mut Stream) -> c_int {
    // SAFETY: the MPEG callback receives the unopened registry stream.
    unsafe { open(s, "mp3") }
}

impl Audio {
    /// # Safety
    /// `out` must provide `bytes` writable bytes, disjoint from this decoder.
    pub unsafe fn read(&mut self, out: *mut u8, bytes: usize) -> usize {
        self.read_frames(bytes, |offset, pcm| {
            // SAFETY: read_frames emits initialized, disjoint whole frames
            // within bytes. Copy as bytes: the mixer need not align out to i16.
            unsafe {
                ptr::copy_nonoverlapping(
                    pcm.as_ptr().cast::<u8>(),
                    out.add(offset),
                    core::mem::size_of_val(pcm),
                )
            };
        })
    }
}

/// # Safety
/// `s` is an exclusive stream opened here; for positive `bytes`, `out`
/// must be writable for that many bytes and disjoint from the stream.
unsafe extern "C" fn read(s: *mut Stream, bytes: c_int, out: *mut c_void) -> c_int {
    if bytes <= 0 {
        return 0;
    }
    // SAFETY: open installed a boxed Audio; the stream has not been closed.
    let audio = unsafe { &mut *(*s).private.cast::<Audio>() };
    // SAFETY: the caller reserves this positive byte count for the decoder.
    unsafe { audio.read(out.cast(), bytes as usize) as c_int }
}

/// # Safety
/// `s` is an exclusive, still-open stream using this decoder.
unsafe extern "C" fn rewind(s: *mut Stream) -> c_int {
    // SAFETY: open installed this box and close has not consumed it.
    let audio = unsafe { &mut *(*s).private.cast::<Audio>() };
    if audio.rewind() {
        0
    } else {
        -1
    }
}

/// # Safety
/// The caller transfers the last live reference to a stream opened here,
/// including its boxed decoder and registry-owned file and zone allocation.
unsafe extern "C" fn close(mut s: *mut Stream) {
    // SAFETY: take the unique pointer installed by Box::into_raw in open.
    let private = unsafe { (*s).private };
    // SAFETY: no outstanding decoder borrows remain and this is the only drop.
    drop(unsafe { Box::from_raw(private.cast::<Audio>()) });
    // SAFETY: the stream is still exclusive; release its file and allocation
    // through a local slot that remains valid after the allocation is freed.
    unsafe {
        (*s).private = ptr::null_mut();
        S_CodecUtilClose(&mut s);
    }
}
extern "C" fn initialize() -> c_int {
    1
}
extern "C" fn shutdown() {}
const fn codec(
    kind: u32,
    ext: &'static core::ffi::CStr,
    open: unsafe extern "C" fn(*mut Stream) -> c_int,
) -> Codec {
    Codec {
        kind,
        initialized: 1,
        ext: ext.as_ptr(),
        initialize,
        shutdown,
        open,
        read,
        rewind,
        jump: None,
        close,
        next: ptr::null_mut(),
    }
}
#[no_mangle]
pub static mut wav_codec: Codec = codec(1 << 3, c"wav", open_wave);
#[cfg(feature = "vorbis")]
#[no_mangle]
pub static mut vorbis_codec: Codec = codec(1 << 5, c"ogg", open_vorbis);
#[cfg(feature = "mp3")]
#[no_mangle]
pub static mut mp3_codec: Codec = codec(1 << 4, c"mp3", open_mpeg);
#[cfg(feature = "flac")]
#[no_mangle]
pub static mut flac_codec: Codec = codec(1 << 2, c"flac", open_flac);
