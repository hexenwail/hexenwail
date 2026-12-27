// SPDX-License-Identifier: GPL-2.0-or-later
// Tracker streams via libxmp, from engine/h2shared/snd_xmp.c.
// Copyright (C) 2016 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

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

// libxmp 4.5 added callbacks. Keep unsigned long distinct from size_t on Win64.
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
    unsafe extern "C" fn input(
        p: *mut c_void,
        size: c_ulong,
        count: c_ulong,
        file: *mut FSHandleC,
    ) -> c_ulong {
        FS_fread(p, size as usize, count as usize, file) as c_ulong
    }
    extern "C" {
        fn xmp_load_module_from_callbacks(c: Context, file: *mut FSHandleC, cb: Callbacks) -> i32;
    }
    xmp_load_module_from_callbacks(
        c,
        file,
        Callbacks {
            read: input,
            seek: FS_fseek,
            tell: FS_ftell,
            close: None,
        },
    ) >= 0
}

#[cfg(feature = "xmp_legacy")]
unsafe fn load(c: Context, file: *mut FSHandleC) -> bool {
    use engine_rs::quakefs::{FS_filelength, FS_ftell};
    extern "C" {
        fn xmp_load_module_from_memory(c: Context, buf: *const u8, len: c_long) -> i32;
    }
    let pos = FS_ftell(file);
    let len = FS_filelength(file);
    if pos < 0 || pos >= len {
        return false;
    }
    let n = (len - pos) as usize;
    let mut data = Vec::<u8>::new();
    data.try_reserve_exact(n).is_ok()
        && FS_fread(data.as_mut_ptr().cast(), 1, n, file) == n
        && xmp_load_module_from_memory(c, data.as_ptr(), n as c_long) >= 0
}

unsafe extern "C" fn open(s: *mut Stream) -> i32 {
    let c = xmp_create_context();
    if c.is_null() {
        return 0;
    }
    if !load(c, &raw mut (*s).fh) {
        CON_Printf(
            2,
            c"Could not load module %s\n".as_ptr(),
            (*s).name.as_ptr(),
        );
        xmp_free_context(c);
        return 0;
    }
    let info = &mut (*s).info;
    let dma = &*shm;
    let config = tracker::format(dma.speed, dma.channels, dma.samplebits, xmp_vercode);
    info.rate = config.rate;
    info.channels = config.channels;
    info.bits = dma.samplebits;
    info.width = info.bits / 8;
    if xmp_start_player(c, info.rate, config.flags) < 0 {
        xmp_release_module(c);
        xmp_free_context(c);
        return 0;
    }
    xmp_set_player(c, 2, 2); // XMP_PLAYER_INTERP, XMP_INTERP_SPLINE
    (*s).private = c;
    1
}
unsafe extern "C" fn close(mut s: *mut Stream) {
    let c = (*s).private;
    xmp_end_player(c);
    xmp_release_module(c);
    xmp_free_context(c);
    S_CodecUtilClose(&mut s);
}
unsafe extern "C" fn read(s: *mut Stream, bytes: i32, out: *mut c_void) -> i32 {
    match xmp_play_buffer((*s).private, out, bytes, ((*s).looping == 0) as i32) {
        0 => bytes,
        -1 => {
            CON_Printf(2, c"XMP EOF\n".as_ptr());
            0
        }
        _ => -1,
    }
}
unsafe extern "C" fn rewind(s: *mut Stream) -> i32 {
    let c = (*s).private;
    let result = xmp_seek_time(c, 0);
    if result < 0 {
        return result;
    }
    xmp_play_buffer(c, ptr::null_mut(), 0, 0);
    0
}
unsafe extern "C" fn jump(s: *mut Stream, order: i32) -> i32 {
    match xmp_set_position((*s).private, order) {
        -7 | -8 => -1,
        _ => 0,
    }
}
pub(super) static mut XMP: Codec = Codec {
    close,
    read,
    rewind,
    jump: Some(jump),
    ..super::codec(1 << 1, c"s3m", open)
};
