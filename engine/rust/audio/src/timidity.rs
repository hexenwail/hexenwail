// SPDX-License-Identifier: GPL-2.0-or-later
// MIDI streams via libTiMidity, from engine/h2shared/snd_timidity.c.
// Copyright (C) 2010-2026 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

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
    path, ptr,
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

unsafe fn try_config(dir: *const c_char) -> bool {
    let dir = CStr::from_ptr(dir).to_bytes();
    let mut len = dir.len();
    let mut path = [0u8; PATH_MAX];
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
    CON_Printf(SND_DIAGNOSTIC, c"TiMidity: trying %s\n".as_ptr(), path.as_ptr());
    let mut buf = [0; PATH_MAX];
    let native = Sys_NativePath(path.as_ptr().cast(), buf.as_mut_ptr(), buf.len());
    !native.is_null() && mid_init(native) == 0
}

unsafe fn init_config() -> bool {
    // The CRT already returns a native path. This override is exclusive,
    // even if the given configuration fails to load.
    let timi_env = getenv(c"TIMIDITY_CFG".as_ptr());
    if !timi_env.is_null() {
        CON_Printf(SND_DIAGNOSTIC, c"TiMidity: trying %s\n".as_ptr(), timi_env);
        return mid_init(timi_env) == 0;
    }
    (!cfg!(any(windows, target_family = "wasm")) && try_config(FS_GetUserbase()))
        || try_config(FS_GetBasedir())
        || CONFIG_DIRS.iter().any(|dir| try_config(dir.as_ptr()))
}

unsafe fn load_font() -> *const c_char {
    // Prefer the SF2 we ship over GUS patch sets. Even the override must
    // reject SF3: libTiMidity would play the compressed data as PCM.
    let mut sf2 = getenv(c"TIMIDITY_SOUNDFONT".as_ptr());
    if !sf2.is_null() && SF_IsCompressed(sf2) != 0 {
        CON_Printf(
            0,
            c"Timidity: TIMIDITY_SOUNDFONT '%s' is a compressed SF3, which libTiMidity cannot decode; ignoring it\n".as_ptr(),
            sf2,
        );
        sf2 = ptr::null();
    }
    if sf2.is_null() {
        sf2 = SF_FindSoundFont(0);
    }
    if !sf2.is_null() {
        // libTiMidity uses ANSI fopen. A failed load leaves no font set,
        // so allow the normal timidity.cfg search in that case.
        let mut buf = [0; PATH_MAX];
        let native = Sys_NativePath(sf2, buf.as_mut_ptr(), buf.len());
        if native.is_null() || mid_set_soundfont(native) < 0 {
            CON_Printf(0, c"Timidity: could not load soundfont %s\n".as_ptr(), sf2);
            return ptr::null();
        }
    }
    sf2
}

extern "C" fn initialize() -> i32 {
    unsafe {
        if TIMIDITY.initialized != 0 {
            return 1;
        }
        SF_RegisterCvar();
        if COM_CheckParm(c"-nomidi".as_ptr()) != 0 {
            return 0;
        }
        let sf2 = load_font();
        let started = if sf2.is_null() {
            init_config()
        } else {
            mid_init(ptr::null()) == 0
        };
        if !started {
            CON_Printf(0, c"MIDI: could not start TiMidity\n".as_ptr());
            return 0;
        }
        if sf2.is_null() {
            CON_Printf(SND_INFO, c"MIDI: TiMidity\n".as_ptr());
        } else {
            CON_Printf(SND_INFO, c"MIDI: TiMidity (%s)\n".as_ptr(), COM_SkipPath(sf2));
            CON_Printf(SND_DIAGNOSTIC, c"SoundFont: %s\n".as_ptr(), sf2);
        }
        let ver = mid_get_version();
        CON_Printf(
            SND_DIAGNOSTIC,
            c"MIDI codec: libTiMidity %ld.%ld.%ld\n".as_ptr(),
            (ver >> 16) & 255,
            (ver >> 8) & 255,
            ver & 255,
        );
        TIMIDITY.initialized = 1;
        1
    }
}

extern "C" fn shutdown() {
    unsafe {
        if TIMIDITY.initialized != 0 {
            TIMIDITY.initialized = 0;
            CON_Printf(2, c"Shutting down TiMidity\n".as_ptr());
            mid_exit();
        }
    }
}

unsafe extern "C" fn input_read(
    file: *mut FSHandleC,
    buf: *mut c_void,
    size: usize,
    count: usize,
) -> usize {
    FS_fread(buf, size, count, file)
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

unsafe extern "C" fn open(s: *mut Stream) -> i32 {
    if TIMIDITY.initialized == 0 {
        return 0;
    }
    let mut options = MidSongOptions::new((*shm).speed, (*shm).channels, (*shm).samplebits);
    let input = mid_istream_open_callbacks(
        input_read,
        FS_fseek,
        FS_ftell,
        input_close,
        &raw mut (*s).fh,
    );
    if input.is_null() {
        CON_Printf(
            0,
            c"Couldn't create Timidity stream for %s\n".as_ptr(),
            (*s).name.as_ptr(),
        );
        return 0;
    }
    let song = mid_song_load(input, &mut options);
    mid_istream_close(input);
    if song.is_null() {
        CON_Printf(0, c"%s is not a valid MIDI file\n".as_ptr(), (*s).name.as_ptr());
        return 0;
    }

    // Z_MAINZONE zeroes the cache cursors, so the first read renders PCM.
    let data = Z_Malloc(size_of::<MidiBuffer>() as i32, 1).cast::<MidiBuffer>();
    (*data).song = song;
    (*s).private = data.cast();
    (*s).info.rate = options.rate;
    (*s).info.bits = (*shm).samplebits;
    (*s).info.width = (*s).info.bits / 8;
    (*s).info.channels = options.channels.into();
    mid_song_set_volume(song, 100);
    mid_song_start(song);
    1
}

unsafe extern "C" fn read(s: *mut Stream, bytes: i32, out: *mut c_void) -> i32 {
    if bytes <= 0 {
        return 0;
    }
    let data = &mut *(*s).private.cast::<MidiBuffer>();
    if data.pos == data.last {
        data.pos = 0;
        data.last = mid_song_read_wave(data.song, data.pcm.as_mut_ptr(), data.pcm.len());
        if data.last == 0 {
            return 0;
        }
    }
    let count = (bytes as usize).min(data.last - data.pos);
    ptr::copy_nonoverlapping(data.pcm.as_ptr().add(data.pos), out.cast(), count);
    data.pos += count;
    count as i32
}

unsafe extern "C" fn rewind(s: *mut Stream) -> i32 {
    mid_song_start((*(*s).private.cast::<MidiBuffer>()).song);
    0
}

unsafe extern "C" fn close(mut s: *mut Stream) {
    mid_song_free((*(*s).private.cast::<MidiBuffer>()).song);
    Z_Free((*s).private);
    S_CodecUtilClose(&mut s);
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
