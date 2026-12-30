// SPDX-License-Identifier: GPL-2.0-or-later
// Ogg/Opus streaming via libopusfile, from engine/h2shared/snd_opus.c.
// Copyright (C) 2012-2013 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{CON_Printf, Codec, S_CodecUtilClose, Stream};
use core::{
    ffi::{c_int, c_long, c_void},
    mem::MaybeUninit,
    ptr, slice,
};
use engine_rs::quakefs::{FSHandleC, FS_ferror, FS_fread, FS_fseek, FS_ftell};

// OpusHead, up to the last field needed by our mono/stereo mixer.
#[repr(C)]
struct Head {
    version: c_int,
    channels: c_int,
    pre_skip: u32,
    input_rate: u32,
    output_gain: c_int,
    mapping_family: c_int,
    streams: c_int,
}
#[repr(C)]
struct Callbacks {
    read: unsafe extern "C" fn(*mut FSHandleC, *mut u8, c_int) -> c_int,
    seek: unsafe extern "C" fn(*mut FSHandleC, i64, c_int) -> c_int,
    tell: unsafe extern "C" fn(*mut FSHandleC) -> i64,
    close: Option<unsafe extern "C" fn(*mut FSHandleC) -> c_int>,
}
extern "C" {
    fn op_open_callbacks(
        source: *mut FSHandleC,
        cb: *const Callbacks,
        initial: *const u8,
        len: usize,
        error: *mut c_int,
    ) -> *mut c_void;
    fn op_seekable(file: *const c_void) -> c_int;
    fn op_head(file: *const c_void, index: c_int) -> *const Head;
    fn op_read(file: *mut c_void, out: *mut i16, capacity: c_int, link: *mut c_int) -> c_int;
    fn op_pcm_seek(file: *mut c_void, frame: i64) -> c_int;
    fn op_free(file: *mut c_void);
}

mod decode {
    #![forbid(unsafe_code)]

    use super::super::Info;
    use super::{Head, MaybeUninit};

    pub(super) enum Error {
        NotSeekable,
        MissingHead,
        Streams(i32),
        Channels(i32),
    }

    pub(super) fn format(seekable: bool, head: Option<&Head>, info: &mut Info) -> Result<(), Error> {
        if !seekable {
            return Err(Error::NotSeekable);
        }
        let head = head.ok_or(Error::MissingHead)?;
        if head.streams != 1 {
            return Err(Error::Streams(head.streams));
        }
        if !(1..=2).contains(&head.channels) {
            return Err(Error::Channels(head.channels));
        }
        // input_rate is informational. Opus always delivers 48 kHz PCM.
        info.rate = 48000;
        info.channels = head.channels;
        info.bits = 16;
        info.width = 2;
        Ok(())
    }

    // op_read accepts a sample count, but returns frames per channel.
    pub(super) fn read(
        out: &mut [MaybeUninit<i16>],
        channels: i32,
        mut next: impl FnMut(&mut [MaybeUninit<i16>]) -> i32,
    ) -> i32 {
        let mut samples = 0;
        while out.len() as i32 - samples >= channels {
            let frames = next(&mut out[samples as usize..]);
            if frames < 0 {
                return frames;
            }
            if frames == 0 {
                break;
            }
            samples += frames * channels;
        }
        samples * 2
    }
}

/// # Safety
/// libopusfile must pass the live, exclusive source and a buffer writable
/// for `size` bytes when nonnegative.
unsafe extern "C" fn fetch(f: *mut FSHandleC, buf: *mut u8, size: c_int) -> c_int {
    if size < 0 {
        return -1;
    }
    // SAFETY: The callback lends both buffers for this synchronous VFS read.
    let n = unsafe { FS_fread(buf.cast(), 1, size as usize, f) };
    // SAFETY: The source remains open until after op_free.
    if n == 0 && unsafe { FS_ferror(f) } != 0 {
        -1
    } else {
        n as c_int
    }
}
/// # Safety
/// `f` must be the exclusive open source supplied to op_open_callbacks.
unsafe extern "C" fn seek(f: *mut FSHandleC, offset: i64, whence: c_int) -> c_int {
    let Ok(offset) = c_long::try_from(offset) else {
        return -1;
    };
    // SAFETY: The callback holds the source and the offset fits the VFS ABI.
    unsafe { FS_fseek(f, offset, whence) }
}
/// # Safety
/// `f` must be the live source supplied to op_open_callbacks.
unsafe extern "C" fn tell(f: *mut FSHandleC) -> i64 {
    // SAFETY: The registry outlives libopusfile's access to the source.
    unsafe { FS_ftell(f) as i64 }
}
// The registry closes the VFS handle after op_free, including on failed open.
static CALLBACKS: Callbacks = Callbacks {
    read: fetch,
    seek,
    tell,
    close: None,
};

/// # Safety
/// `s` must be a fresh exclusive registry stream with a terminated name.
/// Its file must stay open at this address through op_free.
unsafe extern "C" fn open(s: *mut Stream) -> c_int {
    use decode::Error;
    let mut error = 0;
    // SAFETY: The registry pins fh; callbacks are static and never close it.
    // No initial data is supplied and error is writable for this call.
    let file = unsafe {
        op_open_callbacks(&raw mut (*s).fh, &CALLBACKS, ptr::null(), 0, &mut error)
    };
    // SAFETY: The registry name is terminated and disjoint from fh.
    let name = unsafe { (*s).name.as_ptr() };
    if file.is_null() {
        // SAFETY: The live name and integer match the diagnostic format.
        unsafe {
            CON_Printf(
                0,
                c"%s is not a valid Opus file (error %i).\n".as_ptr(),
                name,
                error,
            );
        }
        return 0;
    }
    // SAFETY: Successful open owns file. The current link's nullable head
    // borrows its repr(C) prefix until decoding, seeking or freeing file.
    let (head, seekable) = unsafe { (op_head(file, -1).as_ref(), op_seekable(file) != 0) };
    // SAFETY: Only this callback initializes the stream's metadata.
    let info = unsafe { &mut (*s).info };
    let Err(reason) = decode::format(seekable, head, info) else {
        // SAFETY: Transfer the sole op_free obligation to the stream.
        unsafe { (*s).private = file };
        return 1;
    };
    // SAFETY: The name and any integer match each variadic format. No
    // metadata borrow survives this point and file was not published.
    unsafe {
        match reason {
            Error::NotSeekable => {
                CON_Printf(0, c"Opus stream %s not seekable.\n".as_ptr(), name)
            }
            Error::MissingHead => CON_Printf(
                0,
                c"Unable to get stream information for %s.\n".as_ptr(),
                name,
            ),
            Error::Streams(n) => {
                CON_Printf(0, c"More than one (%d) stream in %s\n".as_ptr(), n, name)
            }
            Error::Channels(n) => CON_Printf(
                0,
                c"Unsupported number of channels %d in %s\n".as_ptr(),
                n,
                name,
            ),
        }
        op_free(file);
    }
    0
}
/// # Safety
/// `s` must be an exclusive open Opus stream. For positive requests `buf`
/// must be disjoint, i16-aligned and writable for `bytes` bytes.
unsafe extern "C" fn read(s: *mut Stream, bytes: c_int, buf: *mut c_void) -> c_int {
    // SAFETY: Successful open installed both the handle and the mono/stereo count.
    let (file, channels) = unsafe { ((*s).private, (*s).info.channels) };
    if bytes / 2 < channels {
        return 0;
    }
    // SAFETY: Only whole samples fit; the caller need not initialize them.
    let out = unsafe {
        slice::from_raw_parts_mut(buf.cast::<MaybeUninit<i16>>(), (bytes / 2) as usize)
    };
    decode::read(out, channels, |dest| {
        // SAFETY: The exclusive suffix is bounded by the original i32 request.
        // op_read writes at most this many samples; the link index is optional.
        unsafe { op_read(file, dest.as_mut_ptr().cast(), dest.len() as i32, ptr::null_mut()) }
    })
}
/// # Safety
/// `s` must be an exclusive open Opus stream.
unsafe extern "C" fn rewind(s: *mut Stream) -> c_int {
    // SAFETY: Open verified seekability; PCM frame zero restarts this file.
    unsafe { op_pcm_seek((*s).private, 0) }
}
/// # Safety
/// `s` must transfer sole ownership of a successfully opened Opus stream.
unsafe extern "C" fn close(mut s: *mut Stream) {
    // SAFETY: Release the decoder before its borrowed callback source.
    unsafe { op_free((*s).private) };
    // SAFETY: No callback can access the registry stream after op_free.
    unsafe { S_CodecUtilClose(&mut s) };
}
pub(super) static mut OPUS: Codec = Codec {
    read,
    rewind,
    close,
    ..super::codec(1 << 6, c"opus", open)
};
