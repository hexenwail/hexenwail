// SPDX-License-Identifier: GPL-2.0-or-later
// Ogg/Opus streaming via libopusfile, from engine/h2shared/snd_opus.c.
// Copyright (C) 2012-2013 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::{CON_Printf, Codec, S_CodecUtilClose, Stream};
use core::{
    ffi::{c_int, c_long, c_void},
    ptr,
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
unsafe extern "C" fn fetch(f: *mut FSHandleC, buf: *mut u8, size: c_int) -> c_int {
    if size < 0 {
        return -1;
    }
    let n = FS_fread(buf.cast(), 1, size as usize, f);
    if n == 0 && FS_ferror(f) != 0 {
        -1
    } else {
        n as c_int
    }
}
unsafe extern "C" fn seek(f: *mut FSHandleC, offset: i64, whence: c_int) -> c_int {
    let Ok(offset) = c_long::try_from(offset) else {
        return -1;
    };
    FS_fseek(f, offset, whence)
}
unsafe extern "C" fn tell(f: *mut FSHandleC) -> i64 {
    FS_ftell(f) as i64
}
// The registry closes the VFS handle after op_free, including on failed open.
static CALLBACKS: Callbacks = Callbacks {
    read: fetch,
    seek,
    tell,
    close: None,
};

unsafe extern "C" fn open(s: *mut Stream) -> c_int {
    let mut error = 0;
    let file = op_open_callbacks(&raw mut (*s).fh, &CALLBACKS, ptr::null(), 0, &mut error);
    let name = (*s).name.as_ptr();
    if file.is_null() {
        CON_Printf(
            0,
            c"%s is not a valid Opus file (error %i).\n".as_ptr(),
            name,
            error,
        );
        return 0;
    }
    let head = op_head(file, -1);
    if op_seekable(file) == 0 {
        CON_Printf(0, c"Opus stream %s not seekable.\n".as_ptr(), name);
    } else if head.is_null() {
        CON_Printf(
            0,
            c"Unable to get stream information for %s.\n".as_ptr(),
            name,
        );
    } else if (*head).streams != 1 {
        CON_Printf(
            0,
            c"More than one (%d) stream in %s\n".as_ptr(),
            (*head).streams,
            name,
        );
    } else if !(1..=2).contains(&(*head).channels) {
        CON_Printf(
            0,
            c"Unsupported number of channels %d in %s\n".as_ptr(),
            (*head).channels,
            name,
        );
    } else {
        (*s).private = file;
        // input_rate is informational. Opus always delivers 48 kHz PCM.
        (*s).info.rate = 48000;
        (*s).info.channels = (*head).channels;
        (*s).info.bits = 16;
        (*s).info.width = 2;
        return 1;
    }
    op_free(file);
    0
}
unsafe extern "C" fn read(s: *mut Stream, bytes: c_int, buf: *mut c_void) -> c_int {
    let channels = (*s).info.channels;
    let mut samples = 0;
    // op_read accepts a sample count, but returns frames per channel.
    while bytes / 2 - samples >= channels {
        let n = op_read(
            (*s).private,
            buf.cast::<i16>().add(samples as usize),
            bytes / 2 - samples,
            ptr::null_mut(),
        );
        if n < 0 {
            return n;
        }
        if n == 0 {
            break;
        }
        samples += n * channels;
    }
    samples * 2
}
unsafe extern "C" fn rewind(s: *mut Stream) -> c_int {
    op_pcm_seek((*s).private, 0)
}
unsafe extern "C" fn close(mut s: *mut Stream) {
    op_free((*s).private);
    S_CodecUtilClose(&mut s);
}
pub(super) static mut OPUS: Codec = Codec {
    read,
    rewind,
    close,
    ..super::codec(1 << 6, c"opus", open)
};
