// SPDX-License-Identifier: GPL-2.0-or-later
// Streaming music registry and file ownership, from engine/h2shared/snd_codec.c.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2005 Stuart Dalton <badcdev@gmail.com>
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::{CON_Printf, Codec, Stream};
use core::{
    ffi::{c_char, c_int, c_void},
    mem::{size_of, MaybeUninit},
    ptr,
};
use engine_rs::{
    quakefs::{FS_OpenFileHandle, FS_fclose},
    strlcpy::q_strlcpy,
    zone::{Z_Free, Z_Malloc},
};

extern "C" {
    fn COM_FileGetExtension(path: *const c_char) -> *const c_char;
    fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
    fn q_snprintf(buf: *mut c_char, len: usize, fmt: *const c_char, ...) -> c_int;
    #[cfg(feature = "vorbis")]
    static mut vorbis_codec: Codec;
    #[cfg(feature = "opus")]
    static mut opus_codec: Codec;
    #[cfg(feature = "xmp")]
    static mut xmp_codec: Codec;
    #[cfg(feature = "timidity")]
    static mut timidity_codec: Codec;
    #[cfg(feature = "ffmpeg")]
    static mut ffmpeg_m4a_codec: Codec;
    #[cfg(feature = "ffmpeg")]
    static mut ffmpeg_aac_codec: Codec;
    #[cfg(feature = "ffmpeg")]
    static mut ffmpeg_ac3_codec: Codec;
    #[cfg(feature = "ffmpeg")]
    static mut ffmpeg_wma_codec: Codec;
}

// The mixer never touches the registry. Init, open and shutdown run on the
// host thread; decoder callbacks may update their own initialized field.
static mut HEAD: *mut Codec = ptr::null_mut();

unsafe fn codecs() -> impl Iterator<Item = *mut Codec> {
    let mut codec = HEAD;
    core::iter::from_fn(move || {
        if codec.is_null() {
            return None;
        }
        let current = codec;
        codec = (*current).next;
        Some(current)
    })
}

#[no_mangle]
unsafe extern "C" fn S_CodecInit() {
    // Prepend in reverse preference order, including the four FFmpeg
    // extensions that intentionally share one type identifier.
    HEAD = ptr::null_mut();
    for codec in [
        #[cfg(feature = "ffmpeg")]
        &raw mut ffmpeg_wma_codec,
        #[cfg(feature = "ffmpeg")]
        &raw mut ffmpeg_ac3_codec,
        #[cfg(feature = "ffmpeg")]
        &raw mut ffmpeg_aac_codec,
        #[cfg(feature = "ffmpeg")]
        &raw mut ffmpeg_m4a_codec,
        &raw mut super::wav_codec,
        #[cfg(feature = "flac")]
        &raw mut super::flac_codec,
        #[cfg(feature = "mp3")]
        &raw mut super::mp3_codec,
        #[cfg(feature = "vorbis")]
        &raw mut vorbis_codec,
        #[cfg(feature = "opus")]
        &raw mut opus_codec,
        #[cfg(feature = "umx")]
        &raw mut super::umx::UMX,
        #[cfg(feature = "xmp")]
        &raw mut xmp_codec,
        #[cfg(feature = "timidity")]
        &raw mut timidity_codec,
    ] {
        (*codec).next = HEAD;
        HEAD = codec;
    }
    for codec in codecs() {
        ((*codec).initialize)();
    }
}

#[no_mangle]
unsafe extern "C" fn S_CodecShutdown() {
    for codec in codecs() {
        ((*codec).shutdown)();
    }
    HEAD = ptr::null_mut();
}

unsafe fn find(kind: u32) -> Option<*mut Codec> {
    codecs().find(|&c| (*c).kind == kind)
}

#[no_mangle]
unsafe extern "C" fn S_CodecIsAvailable(kind: u32) -> c_int {
    find(kind).map_or(-1, |c| (*c).initialized)
}

unsafe fn open(name: *const c_char, codec: *mut Codec, looping: c_int) -> *mut Stream {
    let mut fh = MaybeUninit::uninit();
    if FS_OpenFileHandle(name, fh.as_mut_ptr(), ptr::null_mut()) < 0 {
        CON_Printf(2, c"Couldn't open %s\n".as_ptr(), name);
        return ptr::null_mut();
    }
    // Z_MAINZONE zero-fills the stream. The selected decoder owns it only
    // after successful open; UMX can change the codec during this call.
    let mut s = Z_Malloc(size_of::<Stream>() as c_int, 1).cast::<Stream>();
    (*s).codec = codec;
    (*s).looping = looping;
    (*s).fh = fh.assume_init();
    (*s).pak = (*s).fh.pak;
    q_strlcpy((*s).name.as_mut_ptr(), name, 64);
    if ((*codec).open)(s) != 0 {
        (*s).status = 2;
    } else {
        S_CodecUtilClose(&mut s);
    }
    s
}

#[no_mangle]
unsafe extern "C" fn S_CodecOpenStreamType(
    name: *const c_char,
    kind: u32,
    looping: c_int,
) -> *mut Stream {
    if let Some(codec) = find(kind) {
        return open(name, codec, looping);
    }
    let msg = if kind == 0 {
        c"Bad type for %s\n"
    } else {
        c"Unknown type for %s\n"
    };
    CON_Printf(0, msg.as_ptr(), name);
    ptr::null_mut()
}

#[no_mangle]
unsafe extern "C" fn S_CodecOpenStreamExt(name: *const c_char, looping: c_int) -> *mut Stream {
    let ext = COM_FileGetExtension(name);
    if *ext == 0 {
        CON_Printf(0, c"No extension for %s\n".as_ptr(), name);
    } else if let Some(codec) = codecs().find(|&c| q_strcasecmp(ext, (*c).ext) == 0) {
        return open(name, codec, looping);
    } else {
        CON_Printf(0, c"Unknown extension for %s\n".as_ptr(), name);
    }
    ptr::null_mut()
}

#[no_mangle]
unsafe extern "C" fn S_CodecOpenStreamAny(name: *const c_char, looping: c_int) -> *mut Stream {
    if *COM_FileGetExtension(name) != 0 {
        return S_CodecOpenStreamExt(name, looping);
    }
    let mut path = [0; 64];
    for codec in codecs() {
        q_snprintf(
            path.as_mut_ptr(),
            path.len(),
            c"%s.%s".as_ptr(),
            name,
            (*codec).ext,
        );
        let s = open(path.as_ptr(), codec, looping);
        if !s.is_null() {
            return s;
        }
    }
    ptr::null_mut()
}

#[cfg(feature = "umx")]
pub(super) unsafe fn forward(s: *mut Stream, kind: u32) -> c_int {
    let Some(codec) = find(kind) else {
        return 0;
    };
    (*s).codec = codec;
    ((*codec).open)(s)
}

#[no_mangle]
unsafe extern "C" fn S_CodecCloseStream(s: *mut Stream) {
    (*s).status = -1;
    ((*(*s).codec).close)(s);
}
#[no_mangle]
unsafe extern "C" fn S_CodecRewindStream(s: *mut Stream) -> c_int {
    ((*(*s).codec).rewind)(s)
}
#[no_mangle]
unsafe extern "C" fn S_CodecJumpToOrder(s: *mut Stream, to: c_int) -> c_int {
    (*(*s).codec).jump.map_or(-1, |jump| jump(s, to))
}
#[no_mangle]
unsafe extern "C" fn S_CodecReadStream(s: *mut Stream, bytes: c_int, out: *mut c_void) -> c_int {
    ((*(*s).codec).read)(s, bytes, out)
}
#[no_mangle]
pub(super) unsafe extern "C" fn S_CodecUtilClose(slot: *mut *mut Stream) {
    // A deflated PK3 member owns memory instead of a FILE.
    FS_fclose(&raw mut (**slot).fh);
    Z_Free((*slot).cast());
    *slot = ptr::null_mut();
}
