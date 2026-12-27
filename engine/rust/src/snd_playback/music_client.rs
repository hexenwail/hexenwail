// SPDX-License-Identifier: GPL-2.0-or-later
// Client background music from engine/h2shared/bgmusic.c and midi_drv.h.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2018 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::super::{
    atoi,
    dma_client::{
        bgmtype, bgmvolume, midi_gain, paintedtime, s_rawend, s_rawsamples, shm, PRINT_DEVEL,
        PRINT_DIAG_SND,
    },
};
use super::*;
use crate::{cvar::CvarC, quakefs::FSHandleC};
use core::{ffi::c_void, mem::MaybeUninit, ptr};

type Text = *const c_char;
type MidiAction = Option<unsafe extern "C" fn(*mut *mut c_void)>;

// midi_drv.h: drivers own the opaque handle and may clear it during advance.
#[repr(C)]
pub struct MidiDriver {
    available: i32,
    desc: Text,
    initialize: Option<unsafe extern "C" fn() -> i32>,
    shutdown: Option<unsafe extern "C" fn()>,
    open: Option<unsafe extern "C" fn(Text) -> *mut c_void>,
    advance: MidiAction,
    rewind: MidiAction,
    close: MidiAction,
    pause: MidiAction,
    resume: MidiAction,
    setvol: Option<unsafe extern "C" fn(*mut *mut c_void, f32)>,
    next: *mut MidiDriver,
}

#[repr(C)]
pub struct MidiHandle {
    handle: *mut c_void,
    driver: *mut MidiDriver,
    volume: f32,
    paused: i32,
}

// snd_codec.h. Only the type at the head of snd_codec_t is read here.
#[repr(C)]
struct Codec {
    kind: u32,
}

#[repr(C)]
struct Info {
    rate: i32,
    bits: i32,
    width: i32,
    channels: i32,
    samples: i32,
    blocksize: i32,
    size: i32,
    dataofs: i32,
}

#[repr(C)]
pub struct Stream {
    fh: FSHandleC,
    pak: i32,
    name: [c_char; 64],
    info: Info,
    status: i32,
    codec: *const Codec,
    looping: i32,
    private: *mut c_void,
}

extern "C" {
    static mut developer: CvarC;
    fn Cvar_RegisterVariable(var: *mut CvarC);
    fn Cmd_AddCommand(name: Text, command: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> i32;
    fn Cmd_Argv(index: i32) -> Text;
    fn COM_CheckParm(name: Text) -> i32;
    fn COM_FileGetExtension(name: Text) -> Text;
    fn CON_Printf(flags: u32, format: Text, ...);
    fn q_snprintf(buffer: *mut c_char, size: usize, format: Text, ...) -> i32;
    fn q_strlcpy(dst: *mut c_char, src: Text, size: usize) -> usize;

    fn hw_bgm_disconnected() -> i32;
    fn hw_bgm_world_path(id: *mut u32) -> i32;
    fn FS_GetPortalsPathID() -> u32;
    fn FS_QuakeMode() -> i32;
    fn FS_ListSearchSubdirs(dir: Text, subdirs: *mut [c_char; 64], max: i32) -> i32;
    fn FS_FileExists(name: Text, id: *mut u32) -> i32;
    fn CDAudio_Play(track: u8, looping: i32) -> i32;
    fn CDAudio_Stop();
    fn S_CodecIsAvailable(kind: u32) -> i32;
    fn S_CodecOpenStreamType(name: Text, kind: u32, looping: i32) -> *mut Stream;
    fn S_CodecCloseStream(stream: *mut Stream);
    fn S_CodecJumpToOrder(stream: *mut Stream, order: i32) -> i32;
    fn S_CodecReadStream(stream: *mut Stream, bytes: i32, buffer: *mut c_void) -> i32;
    fn S_CodecRewindStream(stream: *mut Stream) -> i32;
}

#[no_mangle]
pub static mut bgmloop: i32 = 0;
#[no_mangle]
pub static mut bgm_extmusic: CvarC = CvarC::new(c"bgm_extmusic", c"1", 1); // CVAR_ARCHIVE
#[no_mangle]
pub static mut bgmstream: *mut Stream = ptr::null_mut();
#[no_mangle]
pub static mut bgm_remap_names: [[c_char; 32]; 256] = [[0; 32]; 256];

const CLOSED: MidiHandle = MidiHandle {
    handle: ptr::null_mut(),
    driver: ptr::null_mut(),
    volume: 0.0,
    paused: 0,
};
static mut MIDI_HANDLE: MidiHandle = CLOSED;
static mut DRIVERS: *mut MidiDriver = ptr::null_mut();
static mut REGISTERED: i32 = 0;
static mut NO_EXTMUSIC: bool = false;
static mut STARTUP: i32 = PENDING;
static mut QUIET: bool = false;

// A map can name two sources. While trying them, send individual misses to
// developer output. Preserve the original bounded, preformatted warning.
macro_rules! warn {
    ($fmt:expr $(, $arg:expr)* $(,)?) => {{
        let mut msg = [0; 64 + 128];
        q_snprintf(msg.as_mut_ptr(), msg.len(), $fmt.as_ptr() $(, $arg)*);
        CON_Printf(if QUIET { PRINT_DEVEL } else { 0 }, c"%s".as_ptr(), msg.as_ptr());
    }};
}

unsafe fn external() -> i32 {
    (!NO_EXTMUSIC && bgm_extmusic.value != 0.0) as i32
}

unsafe extern "C" fn play_command() {
    QUIET = false;
    if Cmd_Argc() == 2 {
        BGM_Play(Cmd_Argv(1));
    } else {
        CON_Printf(0, c"music <musicfile>\n".as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_Loop_f() {
    if Cmd_Argc() == 2 {
        bgmloop = hw_bgm_loop(bgmloop, Cmd_Argv(1));
        if !bgmstream.is_null() {
            (*bgmstream).looping = bgmloop;
        }
    }
    if developer.value >= 2.0 {
        let msg = if bgmloop != 0 {
            c"Music will be looped\n"
        } else {
            c"Music will not be looped\n"
        };
        CON_Printf(0, msg.as_ptr());
    }
}

unsafe extern "C" fn jump_command() {
    if Cmd_Argc() != 2 {
        CON_Printf(0, c"music_jump <ordernum>\n".as_ptr());
    } else if !bgmstream.is_null() {
        S_CodecJumpToOrder(bgmstream, atoi(Cmd_Argv(1)));
    }
}

unsafe extern "C" fn remap_command() {
    let argc = Cmd_Argc();
    if argc < 2 {
        CON_Printf(0, c"usage: bgm_remap <track> <name|->\n".as_ptr());
        CON_Printf(
            0,
            c"       bgm_remap reset    (clears all remaps)\n".as_ptr(),
        );
        CON_Printf(
            0,
            c"       bgm_remap list     (show active remaps)\n".as_ptr(),
        );
        return;
    }
    let arg = Cmd_Argv(1);
    if argc == 2 {
        let command = bytes(arg);
        if command.eq_ignore_ascii_case(b"reset") {
            (&raw mut bgm_remap_names).write_bytes(0, 1);
            CON_Printf(0, c"bgm_remap: cleared\n".as_ptr());
        } else if command.eq_ignore_ascii_case(b"list") {
            let mut any = false;
            for i in 0..=u8::MAX {
                let name = (&raw const bgm_remap_names[i as usize]).cast::<c_char>();
                if *name != 0 {
                    CON_Printf(0, c"  %3d -> %s\n".as_ptr(), i as i32, name);
                    any = true;
                }
            }
            if !any {
                CON_Printf(0, c"(no remaps)\n".as_ptr());
            }
        } else {
            CON_Printf(0, c"bgm_remap: unknown subcommand '%s'\n".as_ptr(), arg);
        }
        return;
    }
    let track = atoi(arg);
    if !(0..=u8::MAX as i32).contains(&track) {
        CON_Printf(
            0,
            c"bgm_remap: track must be 0-%d\n".as_ptr(),
            u8::MAX as i32,
        );
        return;
    }
    let name = (&raw mut bgm_remap_names[track as usize]).cast::<c_char>();
    if bytes(Cmd_Argv(2)) == b"-" {
        *name = 0;
        CON_Printf(0, c"bgm_remap: %d cleared\n".as_ptr(), track);
    } else {
        q_strlcpy(name, Cmd_Argv(2), 32);
        CON_Printf(0, c"bgm_remap: %d -> %s\n".as_ptr(), track, name);
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_RegisterMidiDRV(driver: *mut c_void) {
    let driver = driver.cast::<MidiDriver>();
    (*driver).next = DRIVERS;
    DRIVERS = driver;
}

// Order breaks ties between files at the same search-path priority. Try
// native MIDI before the streaming codec even for an explicit .mid name.
const MOD: u32 = 1 << 1;
const FLAC: u32 = 1 << 2;
const WAV: u32 = 1 << 3;
const OPUS: u32 = 1 << 6;
const UMX: u32 = 1 << 7;
const FFMPEG: u32 = 1 << 8;
const HANDLER_COUNT: usize = 16;
const fn handler(codec: u32, ext: &'static CStr) -> Handler {
    Handler {
        codec,
        available: -1,
        ext: ext.as_ptr(),
    }
}
static mut HANDLERS: [Handler; HANDLER_COUNT] = [
    handler(VORBIS, c"ogg"),
    handler(OPUS, c"opus"),
    handler(MP3, c"mp3"),
    handler(FLAC, c"flac"),
    handler(WAV, c"wav"),
    handler(MOD, c"it"),
    handler(MOD, c"s3m"),
    handler(MOD, c"xm"),
    handler(MOD, c"mod"),
    handler(UMX, c"umx"),
    handler(FFMPEG, c"m4a"),
    handler(FFMPEG, c"aac"),
    handler(FFMPEG, c"ac3"),
    handler(FFMPEG, c"wma"),
    handler(DRIVER, c"mid"),
    handler(MID, c"mid"),
];

unsafe fn report_formats() {
    if DRIVERS.is_null() && S_CodecIsAvailable(MID) != 1 && !shm.is_null() {
        let msg = if COM_CheckParm(c"-nomidi".as_ptr()) != 0 {
            c"MIDI: disabled (-nomidi)\n"
        } else {
            c"MIDI: no driver or codec available\n"
        };
        CON_Printf(PRINT_DIAG_SND, msg.as_ptr());
    }
    // At most four letters and a separator per entry in the table above.
    let mut formats = [0u8; HANDLER_COUNT * 6 + 1];
    let mut used = 0;
    for h in &*(&raw const HANDLERS) {
        if h.codec == DRIVER || h.available != 1 {
            continue;
        }
        if used != 0 {
            formats[used..used + 2].copy_from_slice(b", ");
            used += 2;
        }
        for (i, &b) in bytes(h.ext).iter().enumerate() {
            formats[used] = if i == 0 || !matches!(h.codec, VORBIS | OPUS) {
                b.to_ascii_uppercase()
            } else {
                b
            };
            used += 1;
        }
    }
    let list = if used == 0 {
        c"none".as_ptr()
    } else {
        formats.as_ptr().cast()
    };
    CON_Printf(PRINT_DIAG_SND, c"Music formats: %s\n".as_ptr(), list);
    if NO_EXTMUSIC {
        CON_Printf(
            PRINT_DIAG_SND,
            c"External music: disabled (-noextmusic)\n".as_ptr(),
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_Init() -> i32 {
    MIDI_HANDLE = CLOSED;
    Cvar_RegisterVariable(&raw mut bgm_extmusic);
    Cmd_AddCommand(c"music".as_ptr(), Some(play_command));
    Cmd_AddCommand(c"music_pause".as_ptr(), Some(BGM_Pause));
    Cmd_AddCommand(c"music_resume".as_ptr(), Some(BGM_Resume));
    Cmd_AddCommand(c"music_loop".as_ptr(), Some(BGM_Loop_f));
    Cmd_AddCommand(c"music_stop".as_ptr(), Some(BGM_Stop));
    Cmd_AddCommand(c"music_jump".as_ptr(), Some(jump_command));
    Cmd_AddCommand(c"bgm_remap".as_ptr(), Some(remap_command));
    if COM_CheckParm(c"-noextmusic".as_ptr()) != 0 {
        NO_EXTMUSIC = true;
    }
    bgmloop = 1;
    REGISTERED = 0;
    for i in 0..HANDLER_COUNT {
        let codec = HANDLERS[i].codec;
        let available = if codec == DRIVER {
            if DRIVERS.is_null() {
                -1
            } else {
                1
            }
        } else {
            S_CodecIsAvailable(codec)
        };
        HANDLERS[i].available = available;
        if available != -1 {
            REGISTERED += 1;
        }
    }
    report_formats();
    1
}

#[no_mangle]
pub unsafe extern "C" fn BGM_Shutdown() {
    BGM_Stop();
    REGISTERED = 0;
    DRIVERS = ptr::null_mut();
}

// An explicit pause is independent of a temporary pause at zero volume.
#[no_mangle]
pub unsafe extern "C" fn BGM_MidiOpened(m: *mut MidiHandle, driver: *mut MidiDriver) {
    (*m).driver = driver;
    (*m).paused = 0;
    (*m).volume = midi_gain();
    if (*m).volume == 0.0 {
        (*driver).pause.unwrap()(&raw mut (*m).handle);
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_MidiPause(m: *mut MidiHandle, paused: i32) {
    (*m).paused = paused;
    if paused != 0 {
        (*(*m).driver).pause.unwrap()(&raw mut (*m).handle);
    } else if (*m).volume != 0.0 && midi_gain() != 0.0 {
        (*(*m).driver).resume.unwrap()(&raw mut (*m).handle);
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_UpdateMidi(m: *mut MidiHandle) {
    let volume = midi_gain();
    let handle = &raw mut (*m).handle;
    if (*m).volume != volume {
        (*(*m).driver).setvol.unwrap()(handle, volume);
        if volume == 0.0 {
            (*(*m).driver).pause.unwrap()(handle);
        } else if (*m).volume == 0.0 && (*m).paused == 0 {
            (*(*m).driver).resume.unwrap()(handle);
        }
        (*m).volume = volume;
    }
    (*(*m).driver).advance.unwrap()(handle);
}

unsafe fn open_midi(filename: Text) -> bool {
    let mut driver = DRIVERS;
    while !driver.is_null() {
        if (*driver).available != 0 {
            MIDI_HANDLE.handle = (*driver).open.unwrap()(filename);
            if !MIDI_HANDLE.handle.is_null() {
                BGM_MidiOpened(&raw mut MIDI_HANDLE, driver);
                return true;
            }
        }
        driver = (*driver).next;
    }
    false
}

unsafe fn search(kind: i32, name: Text, track: i32, looping: i32) -> i32 {
    // The search cursor starts with no probes, best match or retry pending.
    let mut s = Search {
        kind,
        track,
        name,
        external: external(),
        ..core::mem::zeroed()
    };
    if !name.is_null() {
        s.extension = COM_FileGetExtension(name);
        if *s.extension != 0 {
            s.kind = DIRECT;
        }
    }
    if matches!(s.kind, RIP | PACK) {
        let mut path_id = 0;
        hw_bgm_world_path(&mut path_id);
        s.portal = hw_bgm_portal(FS_GetPortalsPathID(), hw_bgm_disconnected(), path_id);
    }
    if matches!(s.kind, NAMED | RIP) {
        s.ndirs = FS_ListSearchSubdirs(
            c"music".as_ptr(),
            s.subdirs.as_mut_ptr().cast(),
            s.subdirs.len() as i32,
        );
    }

    let mut id = 0;
    let action = loop {
        let action = hw_bgm_search(
            &mut s,
            (&raw const HANDLERS).cast(),
            HANDLER_COUNT as i32,
            id,
        );
        let path = s.path.as_ptr().cast::<c_char>();
        if action == PROBE {
            if s.kind == QUAKE {
                id = FS_FileExists(path, ptr::null_mut()) as u32;
            } else if FS_FileExists(path, &mut id) == 0 {
                id = 0;
            }
            continue;
        }
        if action != OPEN {
            break action;
        }
        if s.kind == RIP {
            CON_Printf(PRINT_DEVEL, c"BGM: opening %s\n".as_ptr(), path);
        }
        if s.codec == DRIVER {
            if !open_midi(path) {
                continue;
            }
        } else {
            bgmstream = S_CodecOpenStreamType(path, s.codec, looping);
            if bgmstream.is_null() {
                match s.kind {
                    PACK | MENU => {
                        CON_Printf(PRINT_DEVEL, c"BGM: couldn't decode %s\n".as_ptr(), path)
                    }
                    QUAKE | RIP => warn!(c"BGM: couldn't decode %s\n", path),
                    _ => (),
                }
                continue;
            }
        }
        if s.kind == QUAKE {
            CON_Printf(PRINT_DEVEL, c"BGM: playing Quake's %s\n".as_ptr(), path);
        } else if s.kind != DIRECT {
            CON_Printf(PRINT_DEVEL, c"BGM: playing %s\n".as_ptr(), path);
        }
        return 1;
    };
    if action == UNHANDLED {
        warn!(c"Unhandled extension for %s\n", name);
    } else if matches!(s.kind, DIRECT | NAMED) {
        warn!(
            c"Couldn't handle music file %s\n",
            if s.best != 0 {
                s.path.as_ptr().cast()
            } else {
                name
            }
        );
    } else if s.kind == QUAKE {
        warn!(c"BGM: no Quake music file for track %d (music/track%02d.* in the Quake mode's folder or Quake's id1)\n", track, track);
    } else if s.kind == RIP && s.best == 0 {
        warn!(c"BGM: no music file for track %d (looked in music/ for track%02d.{ogg,mp3,flac,wav,...})\n", track, track);
    }
    0
}

unsafe fn play_file(filename: Text, kind: i32) -> i32 {
    if kind == NAMED && REGISTERED == 0 {
        return 0;
    }
    BGM_Stop();
    if REGISTERED == 0 {
        return 0;
    }
    if filename.is_null() || *filename == 0 {
        CON_Printf(PRINT_DEVEL, c"null music file name\n".as_ptr());
        return 0;
    }
    search(kind, filename, 0, bgmloop)
}

#[no_mangle]
pub unsafe extern "C" fn BGM_Play(filename: Text) -> i32 {
    play_file(filename, DIRECT)
}

#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMIDIorMusic(filename: Text) -> i32 {
    play_file(filename, NAMED)
}

unsafe fn startup(update: i32) -> bool {
    hw_bgm_startup(
        &mut *(&raw mut STARTUP),
        hw_bgm_mode(bgmtype.string),
        external(),
        bgmvolume.value,
        update,
    ) != 0
}

#[no_mangle]
pub unsafe extern "C" fn BGM_PlayStartupMusic() {
    if startup(0) && search(MENU, ptr::null(), 0, 1) != 0 {
        bgmloop = 1;
        STARTUP = PLAYING;
    }
}

unsafe fn play_track(track: u8, looping: i32, mut disc: bool, pack: bool) -> i32 {
    let remap = (&raw const bgm_remap_names[track as usize]).cast::<c_char>();
    BGM_Stop();
    CON_Printf(
        PRINT_DEVEL,
        c"BGM: PlayCDtrack %d (loop=%d)\n".as_ptr(),
        track as i32,
        looping,
    );
    bgmloop = looping;
    let mut id = 0;
    let quake = hw_bgm_world_path(&mut id) != 0 && id == 0 && FS_QuakeMode() != 0;
    loop {
        match hw_bgm_track(
            quake as i32,
            *remap as i32,
            disc as i32,
            REGISTERED,
            external(),
            pack as i32,
        ) {
            REMAP => {
                CON_Printf(
                    PRINT_DEVEL,
                    c"BGM: remap track %d -> %s\n".as_ptr(),
                    track as i32,
                    remap,
                );
                CDAudio_Stop();
                return BGM_PlayMIDIorMusic(remap);
            }
            DISC => {
                if CDAudio_Play(track, looping) == 0 {
                    return 1;
                }
                if !quake {
                    CON_Printf(
                        PRINT_DEVEL,
                        c"BGM: CD audio failed, trying file fallback\n".as_ptr(),
                    );
                }
                disc = false;
            }
            NO_HANDLERS => {
                warn!(c"BGM: no music handlers registered\n");
                return 0;
            }
            DISABLED => {
                warn!(
                    c"BGM: external music disabled (bgm_extmusic=%g, no_extmusic=%d)\n",
                    bgm_extmusic.value as f64, NO_EXTMUSIC as i32
                );
                return 0;
            }
            SKIP => return 0,
            kind => return search(kind, ptr::null(), track as i32, looping),
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_PlayCDtrack(track: u8, looping: i32) -> i32 {
    play_track(track, looping, true, false)
}

#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMapMusic(midi_name: Text, cdtrack: u8, looping: i32) {
    let mode = hw_bgm_mode(bgmtype.string);
    let have_name = !midi_name.is_null() && *midi_name != 0;
    let name = if have_name { midi_name } else { c"".as_ptr() };
    let track = cdtrack as i32;
    let mut map = MapMusic {
        mode,
        have_name: have_name as i32,
        track,
        stage: 0,
    };
    let mut ok = 0;
    loop {
        match hw_bgm_map(&mut map, ok) {
            STOP_DISC => CDAudio_Stop(),
            STOP_PLAYER => BGM_Stop(),
            TRY_TRACK => {
                QUIET = true;
                ok = play_track(cdtrack, looping, mode == CD, mode == MUSIC_PACK);
                QUIET = false;
                if ok != 0 && mode == MIDI {
                    CON_Printf(
                        PRINT_DEVEL,
                        c"BGM: no music named \"%s\", playing CD track %d\n".as_ptr(),
                        name,
                        track,
                    );
                }
            }
            TRY_NAME => {
                bgmloop = looping;
                QUIET = true;
                ok = BGM_PlayMIDIorMusic(midi_name);
                QUIET = false;
                if ok != 0 && mode != MIDI {
                    if track != 0 {
                        CON_Printf(
                            PRINT_DEVEL,
                            c"BGM: CD track %d has no music, playing \"%s\"\n".as_ptr(),
                            track,
                            name,
                        );
                    } else {
                        CON_Printf(
                            PRINT_DEVEL,
                            c"BGM: map names no CD track, playing \"%s\"\n".as_ptr(),
                            name,
                        );
                    }
                }
            }
            FAILED => {
                let label = match mode {
                    CD => c"CD ONLY",
                    MUSIC_PACK => c"MUSIC PACK",
                    _ if external() != 0 => c"ALL CODECS",
                    _ => c"MIDI ONLY",
                };
                CON_Printf(
                    0,
                    c"BGM: no music for this map (MIDI \"%s\", CD track %d, Music Type %s)\n"
                        .as_ptr(),
                    name,
                    track,
                    label.as_ptr(),
                );
                return;
            }
            _ => return,
        }
    }
}

const CLOSE: i32 = 0;
const PAUSE: i32 = 1;
const RESUME: i32 = 2;

unsafe fn control(command: i32) {
    let old = if bgmstream.is_null() {
        -1
    } else {
        (*bgmstream).status
    };
    let status = hw_bgm_control(
        command,
        old,
        &mut *(&raw mut STARTUP),
        &mut *(&raw mut s_rawend),
    );
    if !MIDI_HANDLE.handle.is_null() {
        if command == CLOSE {
            (*MIDI_HANDLE.driver).close.unwrap()(&raw mut MIDI_HANDLE.handle);
            MIDI_HANDLE.handle = ptr::null_mut();
            MIDI_HANDLE.driver = ptr::null_mut();
        } else {
            BGM_MidiPause(&raw mut MIDI_HANDLE, (command == PAUSE) as i32);
        }
    }
    if !bgmstream.is_null() {
        (*bgmstream).status = status;
        if command == CLOSE {
            S_CodecCloseStream(bgmstream);
            bgmstream = ptr::null_mut();
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_Stop() {
    control(CLOSE);
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Pause() {
    control(PAUSE);
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Resume() {
    control(RESUME);
}

#[no_mangle]
pub unsafe extern "C" fn BGM_UpdateStream() {
    let mut fill = Fill {
        rate: (*bgmstream).info.rate,
        width: (*bgmstream).info.width,
        channels: (*bgmstream).info.channels,
        speed: (*shm).speed,
        status: (*bgmstream).status,
        looping: bgmloop,
        codec: (*(*bgmstream).codec).kind,
        music: bgmvolume.value,
        midi: midi_gain(),
        requested: 0,
        rewound: 0,
    };
    // The codec initializes only the reported prefix. The fill policy caps
    // consumption at the request and never reads after EOF or a failed seek.
    let mut raw = MaybeUninit::<[u8; READ_BYTES]>::uninit();
    let data = raw.as_mut_ptr().cast::<u8>();
    let mut result = 0;
    loop {
        let action = hw_bgm_next(
            &mut fill,
            &mut *(&raw mut s_rawsamples),
            &mut *(&raw mut s_rawend),
            paintedtime,
            result,
            data,
        );
        match action {
            FILLED => return,
            REWIND => {
                result = S_CodecRewindStream(bgmstream);
                continue;
            }
            BAD_FORMAT => CON_Printf(
                0,
                c"Stream %s has unsupported format (%d Hz, %d channels, %d-bit), stopping.\n"
                    .as_ptr(),
                (*bgmstream).name.as_ptr(),
                fill.rate,
                fill.channels,
                fill.width.wrapping_mul(8),
            ),
            READ_ERROR => CON_Printf(0, c"Stream read error (%i), stopping.\n".as_ptr(), result),
            SEEK_ERROR => CON_Printf(0, c"Stream seek error (%i), stopping.\n".as_ptr(), result),
            REPEAT_EOF => CON_Printf(0, c"Stream keeps returning EOF.\n".as_ptr()),
            FINISH => (),
            bytes => {
                result = S_CodecReadStream(bgmstream, bytes, data.cast());
                continue;
            }
        }
        BGM_Stop();
        return;
    }
}

#[no_mangle]
pub unsafe extern "C" fn BGM_Update() {
    if STARTUP == PLAYING && startup(1) {
        BGM_Stop();
    }
    if !MIDI_HANDLE.handle.is_null() {
        BGM_UpdateMidi(&raw mut MIDI_HANDLE);
    }
    if !bgmstream.is_null() {
        BGM_UpdateStream();
    }
}
