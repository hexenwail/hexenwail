// SPDX-License-Identifier: GPL-2.0-or-later
// Tracker streams via libxmp, from engine/h2shared/snd_xmp.c.
// Copyright (C) 2016 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{tracker, CON_Printf, Codec, S_CodecUtilClose, Stream};
use engine_rs::{
    quakefs::{FSHandleC, FS_fread},
    snd_types::Dma,
};
use std::{
    ffi::{c_long, c_void},
    ptr,
};
type Context = *mut c_void;
extern "C" {
    static shm: *const Dma;
    static xmp_vercode: u32;
    fn xmp_create_context() -> Context;
    fn xmp_free_context(c: Context);
    fn xmp_release_module(c: Context);
    fn xmp_start_player(c: Context, rate: i32, format: i32) -> i32;
    fn xmp_end_player(c: Context);
    fn xmp_set_player(c: Context, param: i32, value: i32) -> i32;
    fn xmp_play_buffer(c: Context, data: *mut c_void, len: i32, loops: i32) -> i32;
    fn xmp_set_position(c: Context, order: i32) -> i32;
    fn xmp_seek_time(c: Context, ms: i32) -> i32;
}

mod decode {
    #![forbid(unsafe_code)]

    use super::super::Info;
    use super::tracker;

    #[cfg(feature = "xmp_legacy")]
    pub(super) fn remaining(pos: super::c_long, len: super::c_long) -> Option<usize> {
        (0..len).contains(&pos).then(|| (len - pos) as usize)
    }

    pub(super) fn configure(
        info: &mut Info,
        speed: i32,
        channels: i32,
        bits: i32,
        version: u32,
    ) -> i32 {
        let config = tracker::format(speed, channels, bits, version);
        info.rate = config.rate;
        info.channels = config.channels;
        info.bits = bits;
        info.width = bits / 8;
        config.flags
    }

    pub(super) fn loop_limit(looping: i32) -> i32 {
        // libxmp counts completed loops, with zero meaning no limit.
        i32::from(looping == 0)
    }

    pub(super) fn played(result: i32, bytes: i32) -> i32 {
        match result {
            0 => bytes,
            -1 => 0,
            _ => -1,
        }
    }

    pub(super) fn jumped(result: i32) -> i32 {
        match result {
            -7 | -8 => -1,
            _ => 0,
        }
    }
}

// libxmp 4.5 added callbacks. Keep unsigned long distinct from size_t on Win64.
/// # Safety
/// `c` must be a new, exclusive context and `file` an exclusive open VFS
/// handle for the duration of the synchronous module load.
#[cfg(not(feature = "xmp_legacy"))]
unsafe fn load(c: Context, file: *mut FSHandleC) -> bool {
    use engine_rs::quakefs::{FS_fseek, FS_ftell};
    use std::ffi::c_ulong;
    #[repr(C)]
    struct Callbacks {
        read: unsafe extern "C" fn(*mut c_void, c_ulong, c_ulong, *mut FSHandleC) -> c_ulong,
        seek: unsafe extern "C" fn(*mut FSHandleC, c_long, i32) -> i32,
        tell: unsafe extern "C" fn(*mut FSHandleC) -> c_long,
        close: Option<unsafe extern "C" fn(*mut FSHandleC) -> i32>,
    }
    /// # Safety
    /// libxmp must supply the borrowed file and a separate writable buffer
    /// for `count` elements of `size` bytes.
    unsafe extern "C" fn input(
        p: *mut c_void,
        size: c_ulong,
        count: c_ulong,
        file: *mut FSHandleC,
    ) -> c_ulong {
        // SAFETY: libxmp lends these ranges synchronously; c_ulong fits usize.
        unsafe { FS_fread(p, size as usize, count as usize, file) as c_ulong }
    }
    extern "C" {
        fn xmp_load_module_from_callbacks(c: Context, file: *mut FSHandleC, cb: Callbacks) -> i32;
    }
    let callbacks = Callbacks {
        read: input,
        seek: FS_fseek,
        tell: FS_ftell,
        close: None,
    };
    // SAFETY: The loader borrows file through the matching callback ABI;
    // no close callback means ownership stays with the registry.
    unsafe { xmp_load_module_from_callbacks(c, file, callbacks) >= 0 }
}

/// # Safety
/// `c` must be a new, exclusive context and `file` an exclusive open VFS
/// handle positioned at the module.
#[cfg(feature = "xmp_legacy")]
unsafe fn load(c: Context, file: *mut FSHandleC) -> bool {
    use engine_rs::quakefs::{FS_filelength, FS_ftell};
    extern "C" {
        fn xmp_load_module_from_memory(c: Context, buf: *const u8, len: c_long) -> i32;
    }
    // SAFETY: Both queries borrow the same live file without advancing it.
    let (pos, len) = unsafe { (FS_ftell(file), FS_filelength(file)) };
    let Some(n) = decode::remaining(pos, len) else {
        return false;
    };
    let mut data = Vec::<u8>::new();
    if data.try_reserve_exact(n).is_err() {
        return false;
    }
    // SAFETY: The allocation holds n writable bytes. Reading byte elements
    // ensures success initializes all n, even on a partial VFS read.
    if unsafe { FS_fread(data.as_mut_ptr().cast(), 1, n, file) } != n {
        return false;
    }
    // SAFETY: libxmp borrows the initialized bytes only during load; n is
    // the difference of two ordered, nonnegative c_long values.
    unsafe { xmp_load_module_from_memory(c, data.as_ptr(), n as c_long) >= 0 }
}

/// # Safety
/// `s` must be an exclusive fresh registry stream with a live file and
/// terminated name. The mixer must have published its DMA format.
unsafe extern "C" fn open(s: *mut Stream) -> i32 {
    // SAFETY: The constructor has no arguments and returns a new context or null.
    let c = unsafe { xmp_create_context() };
    if c.is_null() {
        return 0;
    }
    // SAFETY: The new context borrows only fh, until load returns.
    if !unsafe { load(c, &raw mut (*s).fh) } {
        // SAFETY: The name matches %s; failed load leaves no module to release.
        unsafe {
            CON_Printf(2, c"Could not load module %s\n".as_ptr(), (*s).name.as_ptr());
            xmp_free_context(c);
        }
        return 0;
    }
    // SAFETY: Only this callback writes info. Snapshot the published format,
    // without borrowing the DMA buffer itself across player calls.
    let info = unsafe { &mut (*s).info };
    // SAFETY: The host keeps shm live and its format stable during open;
    // xmp_vercode is libxmp's immutable version number.
    let (rate, channels, bits, version) = unsafe {
        ((*shm).speed, (*shm).channels, (*shm).samplebits, xmp_vercode)
    };
    let flags = decode::configure(info, rate, channels, bits, version);
    // SAFETY: The module is loaded but no player has started yet.
    if unsafe { xmp_start_player(c, info.rate, flags) } < 0 {
        // SAFETY: Roll back the loaded module, then its sole context.
        unsafe {
            xmp_release_module(c);
            xmp_free_context(c);
        }
        return 0;
    }
    // SAFETY: Configure the running player before transferring it to s.
    unsafe {
        xmp_set_player(c, 2, 2); // XMP_PLAYER_INTERP, XMP_INTERP_SPLINE
        (*s).private = c;
    }
    1
}
/// # Safety
/// `s` must transfer sole ownership of an open XMP stream.
unsafe extern "C" fn close(mut s: *mut Stream) {
    // SAFETY: Successful open installed a started player. Tear down each
    // layer exactly once in reverse acquisition order.
    let c = unsafe { (*s).private };
    // SAFETY: No playback callback is outstanding; each release leaves
    // the enclosing object live for the next call.
    unsafe {
        xmp_end_player(c);
        xmp_release_module(c);
        xmp_free_context(c);
        S_CodecUtilClose(&mut s);
    }
}
/// # Safety
/// `s` must be an exclusive open XMP stream and `out` a disjoint writable
/// buffer for the nonnegative byte count.
unsafe extern "C" fn read(s: *mut Stream, bytes: i32, out: *mut c_void) -> i32 {
    // SAFETY: The live stream owns its started context and loop preference.
    let (c, looping) = unsafe { ((*s).private, (*s).looping) };
    let limit = decode::loop_limit(looping);
    // SAFETY: The player writes at most bytes to the caller's exclusive output.
    let result = unsafe { xmp_play_buffer(c, out, bytes, limit) };
    if result == -1 {
        // SAFETY: Static terminated diagnostic with no format arguments.
        unsafe { CON_Printf(2, c"XMP EOF\n".as_ptr()) };
    }
    decode::played(result, bytes)
}
/// # Safety
/// `s` must be an exclusive open XMP stream.
unsafe extern "C" fn rewind(s: *mut Stream) -> i32 {
    // SAFETY: Successful open installed a started context, valid for seek.
    let c = unsafe { (*s).private };
    // SAFETY: Time zero is the start of the loaded module.
    let result = unsafe { xmp_seek_time(c, 0) };
    if result < 0 {
        return result;
    }
    // SAFETY: libxmp specifies null and zero length to flush buffered PCM.
    unsafe { xmp_play_buffer(c, ptr::null_mut(), 0, 0) };
    0
}
/// # Safety
/// `s` must be an exclusive open XMP stream.
unsafe extern "C" fn jump(s: *mut Stream, order: i32) -> i32 {
    // SAFETY: The started player checks the requested order against its module.
    let result = unsafe { xmp_set_position((*s).private, order) };
    decode::jumped(result)
}
pub(super) static mut XMP: Codec = Codec {
    close,
    read,
    rewind,
    jump: Some(jump),
    ..super::codec(1 << 1, c"s3m", open)
};
