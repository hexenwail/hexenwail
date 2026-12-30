// SPDX-License-Identifier: GPL-2.0-or-later
// MIDI streams via libTiMidity, from engine/h2shared/snd_timidity.c.
// Copyright (C) 2010-2026 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{
    soundfont::{SF_FindSoundFont, SF_IsCompressed, SF_RegisterCvar},
    tracker::{MidSongOptions, MIDI_BUFFER_SIZE},
    CON_Printf, Codec, S_CodecUtilClose, Stream,
};
use engine_rs::{
    quakefs::{FSHandleC, FS_GetBasedir, FS_GetUserbase, FS_fread, FS_fseek, FS_ftell},
    quakestore::PATH_MAX,
    snd_types::Dma,
    sys_files::Sys_NativePath,
    zone::{Z_Free, Z_Malloc},
};
use std::{
    ffi::{c_char, c_long, c_void, CStr},
    mem::size_of,
    ptr,
};

const SND_INFO: u32 = (3 << 8) | 4 | 8;
const SND_DIAGNOSTIC: u32 = SND_INFO | 2;

type Song = *mut c_void;
type Input = *mut c_void;
extern "C" {
    static shm: *const Dma;
    fn COM_CheckParm(arg: *const c_char) -> i32;
    fn COM_SkipPath(path: *const c_char) -> *const c_char;
    fn getenv(name: *const c_char) -> *const c_char;

    fn mid_get_version() -> c_long;
    fn mid_set_soundfont(file: *const c_char) -> i32;
    fn mid_init(config: *const c_char) -> i32;
    fn mid_exit();
    fn mid_istream_open_callbacks(
        read: unsafe extern "C" fn(*mut FSHandleC, *mut c_void, usize, usize) -> usize,
        seek: unsafe extern "C" fn(*mut FSHandleC, c_long, i32) -> i32,
        tell: unsafe extern "C" fn(*mut FSHandleC) -> c_long,
        close: extern "C" fn(*mut FSHandleC) -> i32,
        context: *mut FSHandleC,
    ) -> Input;
    fn mid_istream_close(input: Input) -> i32;
    fn mid_song_load(input: Input, options: *mut MidSongOptions) -> Song;
    fn mid_song_set_volume(song: Song, volume: i32);
    fn mid_song_start(song: Song);
    fn mid_song_read_wave(song: Song, buf: *mut i8, size: usize) -> usize;
    fn mid_song_free(song: Song);
}

#[cfg(windows)]
const CONFIG_DIRS: &[&CStr] = &[c"C:\\TIMIDITY"];
#[cfg(not(windows))]
const CONFIG_DIRS: &[&CStr] = &[
    c"/etc",
    c"/etc/timidity",
    c"/usr/share/timidity",
    c"/usr/local/share/timidity",
    c"/usr/local/lib/timidity",
];

mod decode {
    #![forbid(unsafe_code)]

    use super::super::Info;
    use super::{c_long, CStr, MidSongOptions, PATH_MAX};
    use std::path;

    pub(super) fn config_path(dir: &CStr, path: &mut [u8; PATH_MAX]) -> bool {
        let dir = dir.to_bytes();
        let mut len = dir.len();
        if len >= path.len() - 1 {
            return false;
        }
        path[..len].copy_from_slice(dir);
        if len != 0 && !path::is_separator(dir[len - 1] as char) {
            path[len] = path::MAIN_SEPARATOR as u8;
            len += 1;
        }
        let name = b"timidity.cfg";
        let n = name.len().min(path.len() - len - 1);
        path[len..len + n].copy_from_slice(&name[..n]);
        path[len + n] = 0;
        true
    }

    pub(super) fn version(ver: c_long) -> (c_long, c_long, c_long) {
        ((ver >> 16) & 255, (ver >> 8) & 255, ver & 255)
    }

    pub(super) fn format(info: &mut Info, options: &MidSongOptions, bits: i32) {
        info.rate = options.rate;
        info.bits = bits;
        info.width = bits / 8;
        info.channels = options.channels.into();
    }

    // Serve at most one cache block per request, including after a restart.
    pub(super) fn read<'a>(
        pcm: &'a mut [i8],
        pos: &mut usize,
        last: &mut usize,
        bytes: usize,
        render: impl FnOnce(&mut [i8]) -> usize,
    ) -> &'a [i8] {
        if *pos == *last {
            *pos = 0;
            *last = render(pcm);
        }
        let start = *pos;
        *pos += bytes.min(*last - start);
        &pcm[start..*pos]
    }
}

/// # Safety
/// Called only on the host during serialized TiMidity initialization.
unsafe fn try_config(dir: &CStr) -> bool {
    let mut path = [0u8; PATH_MAX];
    if !decode::config_path(dir, &mut path) {
        return false;
    }
    let mut buf = [0; PATH_MAX];
    // SAFETY: config_path terminated path. Both path and the separate native
    // scratch storage live through mid_init, which consumes the name synchronously.
    unsafe {
        CON_Printf(SND_DIAGNOSTIC, c"TiMidity: trying %s\n".as_ptr(), path.as_ptr());
        let native = Sys_NativePath(path.as_ptr().cast(), buf.as_mut_ptr(), buf.len());
        !native.is_null() && mid_init(native) == 0
    }
}

/// # Safety
/// The host must have initialized the filesystem and serialized library
/// initialization and environment access.
unsafe fn init_config() -> bool {
    // The CRT already returns a native path. This override is exclusive,
    // even if the given configuration fails to load.
    // SAFETY: Static terminated key; no environment mutation during startup.
    let timi_env = unsafe { getenv(c"TIMIDITY_CFG".as_ptr()) };
    if !timi_env.is_null() {
        // SAFETY: The non-null CRT result remains terminated and live for both calls.
        unsafe {
            CON_Printf(SND_DIAGNOSTIC, c"TiMidity: trying %s\n".as_ptr(), timi_env);
            return mid_init(timi_env) == 0;
        }
    }
    if !cfg!(any(windows, target_family = "wasm")) {
        // SAFETY: The host's user directory is terminated and stable through init.
        if unsafe { try_config(CStr::from_ptr(FS_GetUserbase())) } {
            return true;
        }
    }
    // SAFETY: The initialized filesystem owns a stable terminated base path.
    if unsafe { try_config(CStr::from_ptr(FS_GetBasedir())) } {
        return true;
    }
    // SAFETY: These literals are static; attempts are ordered and stop on success.
    CONFIG_DIRS.iter().any(|dir| unsafe { try_config(dir) })
}

/// # Safety
/// Run on the host during exclusive initialization after SF_RegisterCvar.
/// Consume the returned path before another font search or environment change.
unsafe fn load_font() -> *const c_char {
    // Prefer the SF2 we ship over GUS patch sets. Even the override must
    // reject SF3: libTiMidity would play the compressed data as PCM.
    // SAFETY: Static terminated key; the host serializes environment access.
    let mut sf2 = unsafe { getenv(c"TIMIDITY_SOUNDFONT".as_ptr()) };
    // SAFETY: The non-null CRT path is terminated and live through the probe.
    if !sf2.is_null() && unsafe { SF_IsCompressed(sf2) } != 0 {
        // SAFETY: The rejected path still supplies the diagnostic's %s.
        unsafe {
            CON_Printf(
                0,
                c"Timidity: TIMIDITY_SOUNDFONT '%s' is a compressed SF3, which libTiMidity cannot decode; ignoring it\n".as_ptr(),
                sf2,
            );
        }
        sf2 = ptr::null();
    }
    if sf2.is_null() {
        // SAFETY: The cvar is registered and this host owns the search scratch.
        sf2 = unsafe { SF_FindSoundFont(0) };
    }
    if !sf2.is_null() {
        // libTiMidity uses ANSI fopen. A failed load leaves no font set,
        // so allow the normal timidity.cfg search in that case.
        let mut buf = [0; PATH_MAX];
        // SAFETY: sf2 is terminated. The path and separate conversion buffer
        // outlive the synchronous load; null conversion results are rejected.
        let failed = unsafe {
            let native = Sys_NativePath(sf2, buf.as_mut_ptr(), buf.len());
            native.is_null() || mid_set_soundfont(native) < 0
        };
        if failed {
            // SAFETY: Neither load nor conversion invalidates the original path.
            unsafe { CON_Printf(0, c"Timidity: could not load soundfont %s\n".as_ptr(), sf2) };
            return ptr::null();
        }
    }
    sf2
}

extern "C" fn initialize() -> i32 {
    // SAFETY: Only the host registry initializes or shuts down this codec.
    if unsafe { TIMIDITY.initialized } != 0 {
        return 1;
    }
    // SAFETY: Host startup has initialized cvars and the command line.
    unsafe {
        SF_RegisterCvar();
        if COM_CheckParm(c"-nomidi".as_ptr()) != 0 {
            return 0;
        }
    }
    // SAFETY: SoundFont lookup is serialized; the path is used before any
    // further search or environment mutation.
    let sf2 = unsafe { load_font() };
    let started = if sf2.is_null() {
        // SAFETY: No font was installed; the filesystem is live for the search.
        unsafe { init_config() }
    } else {
        // SAFETY: A loaded SoundFont permits initialization without a config.
        unsafe { mid_init(ptr::null()) == 0 }
    };
    if !started {
        // SAFETY: Static terminated diagnostic with no format arguments.
        unsafe { CON_Printf(0, c"MIDI: could not start TiMidity\n".as_ptr()) };
        return 0;
    }
    // SAFETY: A non-null sf2 and its basename are still live, terminated paths.
    unsafe {
        if sf2.is_null() {
            CON_Printf(SND_INFO, c"MIDI: TiMidity\n".as_ptr());
        } else {
            CON_Printf(SND_INFO, c"MIDI: TiMidity (%s)\n".as_ptr(), COM_SkipPath(sf2));
            CON_Printf(SND_DIAGNOSTIC, c"SoundFont: %s\n".as_ptr(), sf2);
        }
    }
    // SAFETY: The library is initialized and the version query has no arguments.
    let (major, minor, patch) = decode::version(unsafe { mid_get_version() });
    // SAFETY: Each %ld takes a c_long. The host publishes successful startup
    // only after all diagnostics, before it begins opening streams.
    unsafe {
        CON_Printf(
            SND_DIAGNOSTIC,
            c"MIDI codec: libTiMidity %ld.%ld.%ld\n".as_ptr(),
            major,
            minor,
            patch,
        );
        TIMIDITY.initialized = 1;
    }
    1
}

extern "C" fn shutdown() {
    // SAFETY: The host registry serializes shutdown against init and playback.
    if unsafe { TIMIDITY.initialized } != 0 {
        // SAFETY: No songs remain and the flag pairs this exit with one init.
        unsafe {
            TIMIDITY.initialized = 0;
            CON_Printf(2, c"Shutting down TiMidity\n".as_ptr());
            mid_exit();
        }
    }
}

/// # Safety
/// The input adapter must supply its exclusive open file and separate
/// output storage for `count` elements of `size` bytes.
unsafe extern "C" fn input_read(
    file: *mut FSHandleC,
    buf: *mut c_void,
    size: usize,
    count: usize,
) -> usize {
    // SAFETY: The synchronous callback lends both ranges to this VFS read.
    unsafe { FS_fread(buf, size, count, file) }
}

extern "C" fn input_close(_: *mut FSHandleC) -> i32 {
    // mid_istream_close destroys only the adapter. The codec registry
    // owns the file handle on both load failure and normal stream close.
    0
}

// Keep the wave buffer aligned for libTiMidity's native 16-bit writes.
#[repr(C)]
struct MidiBuffer {
    song: Song,
    pcm: [i8; MIDI_BUFFER_SIZE],
    pos: usize,
    last: usize,
}

/// # Safety
/// The host must supply a fresh exclusive registry stream with a terminated
/// name, open file, live zone and initialized DMA format.
unsafe extern "C" fn open(s: *mut Stream) -> i32 {
    // SAFETY: Codec startup and stream operations are serialized on the host.
    if unsafe { TIMIDITY.initialized } == 0 {
        return 0;
    }
    // SAFETY: The published DMA format is stable for the duration of open.
    let (rate, channels, bits) = unsafe { ((*shm).speed, (*shm).channels, (*shm).samplebits) };
    let mut options = MidSongOptions::new(rate, channels, bits);
    // SAFETY: The exclusive file stays in place through mid_istream_close.
    // The adapter borrows it and input_close does not close the VFS handle.
    let input = unsafe {
        mid_istream_open_callbacks(input_read, FS_fseek, FS_ftell, input_close, &raw mut (*s).fh)
    };
    if input.is_null() {
        // SAFETY: The stream name is a live terminated string matching %s.
        unsafe {
            CON_Printf(
                0,
                c"Couldn't create Timidity stream for %s\n".as_ptr(),
                (*s).name.as_ptr(),
            );
        }
        return 0;
    }
    // SAFETY: Both the adapter and repr(C) options live through the load.
    // No resulting song retains the adapter, even on a failed load.
    let song = unsafe {
        let song = mid_song_load(input, &mut options);
        mid_istream_close(input);
        song
    };
    if song.is_null() {
        // SAFETY: The registry still owns the terminated name after input close.
        unsafe { CON_Printf(0, c"%s is not a valid MIDI file\n".as_ptr(), (*s).name.as_ptr()) };
        return 0;
    }

    // SAFETY: Z_MAINZONE returns aligned, zeroed storage or aborts. Install
    // the sole song owner, leaving both cursors zero for the first read.
    unsafe {
        let data = Z_Malloc(size_of::<MidiBuffer>() as i32, 1).cast::<MidiBuffer>();
        (*data).song = song;
        (*s).private = data.cast();
    }
    // SAFETY: The stream is unpublished and the host keeps shm live.
    let (info, bits) = unsafe { (&mut (*s).info, (*shm).samplebits) };
    decode::format(info, &options, bits);
    // SAFETY: Successful load returned an exclusive song, not yet started.
    unsafe {
        mid_song_set_volume(song, 100);
        mid_song_start(song);
    }
    1
}

/// # Safety
/// `s` must be an exclusive open TiMidity stream. For positive requests
/// `out` must be disjoint and writable for `bytes` bytes.
unsafe extern "C" fn read(s: *mut Stream, bytes: i32, out: *mut c_void) -> i32 {
    if bytes <= 0 {
        return 0;
    }
    // SAFETY: Open installed a zero-initialized, uniquely owned MidiBuffer.
    let data = unsafe { &mut *(*s).private.cast::<MidiBuffer>() };
    let song = data.song;
    let chunk = decode::read(
        &mut data.pcm,
        &mut data.pos,
        &mut data.last,
        bytes as usize,
        |pcm| {
            // SAFETY: The renderer gets the full aligned cache, writable for
            // pcm.len() bytes; song is live and exclusively decoded here.
            unsafe { mid_song_read_wave(song, pcm.as_mut_ptr(), pcm.len()) }
        },
    );
    // SAFETY: The cache slice is at most bytes long and separate from out.
    unsafe { ptr::copy_nonoverlapping(chunk.as_ptr(), out.cast(), chunk.len()) };
    chunk.len() as i32
}

/// # Safety
/// `s` must be an exclusive open TiMidity stream.
unsafe extern "C" fn rewind(s: *mut Stream) -> i32 {
    // SAFETY: The buffer still owns the song. Restart leaves unread PCM intact.
    unsafe { mid_song_start((*(*s).private.cast::<MidiBuffer>()).song) };
    0
}

/// # Safety
/// `s` must transfer sole ownership of an open TiMidity stream before shutdown.
unsafe extern "C" fn close(mut s: *mut Stream) {
    // SAFETY: Successful open paired the zone allocation with one song.
    let data = unsafe { (*s).private.cast::<MidiBuffer>() };
    // SAFETY: Free the song before its owner; no cache or file borrows remain.
    unsafe {
        mid_song_free((*data).song);
        Z_Free(data.cast());
        S_CodecUtilClose(&mut s);
    }
}

pub(super) static mut TIMIDITY: Codec = Codec {
    initialized: 0,
    initialize,
    shutdown,
    read,
    rewind,
    close,
    ..super::codec(1, c"mid", open)
};
