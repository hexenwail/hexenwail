// SPDX-License-Identifier: GPL-2.0-or-later
// Streaming sound codec interface, from engine/h2shared/snd_wave.c.
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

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

unsafe fn open(s: *mut Stream, format: &str) -> c_int {
    // Keep the VFS window: an embedded UMX track may begin part way through
    // a PAK member. Symphonia owns the data, never the engine's FILE handle.
    let fh = &raw mut (*s).fh;
    let pos = FS_ftell(fh);
    if pos < 0 || pos >= (*fh).length {
        return 0;
    }
    let len = ((*fh).length - pos) as usize;
    let mut input = Vec::<u8>::new();
    if input.try_reserve_exact(len).is_err()
        || FS_fread(input.as_mut_ptr().cast(), 1, len, fh) != len
    {
        CON_Printf(0, c"Failed to read %s\n".as_ptr(), (*s).name.as_ptr());
        return 0;
    }
    input.set_len(len);
    let Some(audio) = Audio::open(input, format) else {
        CON_Printf(0, c"Unsupported audio in %s\n".as_ptr(), (*s).name.as_ptr());
        return 0;
    };
    (*s).info.rate = audio.rate;
    (*s).info.channels = audio.channels;
    (*s).info.bits = 16;
    (*s).info.width = 2;
    (*s).private = Box::into_raw(Box::new(audio)).cast();
    1
}

unsafe extern "C" fn open_wave(s: *mut Stream) -> c_int {
    open(s, "wav")
}
#[cfg(feature = "vorbis")]
unsafe extern "C" fn open_vorbis(s: *mut Stream) -> c_int {
    open(s, "ogg")
}
#[cfg(feature = "flac")]
unsafe extern "C" fn open_flac(s: *mut Stream) -> c_int {
    open(s, "flac")
}
#[cfg(feature = "mp3")]
unsafe extern "C" fn open_mpeg(s: *mut Stream) -> c_int {
    open(s, "mp3")
}

unsafe extern "C" fn read(s: *mut Stream, bytes: c_int, out: *mut c_void) -> c_int {
    if bytes <= 0 {
        return 0;
    }
    let audio = &mut *(*s).private.cast::<Audio>();
    audio.read(out.cast(), bytes as usize) as c_int
}
unsafe extern "C" fn rewind(s: *mut Stream) -> c_int {
    let audio = &mut *(*s).private.cast::<Audio>();
    if audio.rewind() {
        0
    } else {
        -1
    }
}
unsafe extern "C" fn close(mut s: *mut Stream) {
    drop(Box::from_raw((*s).private.cast::<Audio>()));
    (*s).private = ptr::null_mut();
    S_CodecUtilClose(&mut s);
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
