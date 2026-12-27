// SPDX-License-Identifier: GPL-2.0-or-later
// FluidSynth MIDI driver from engine/h2shared/midi_fluid.c.
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

use super::{
    midi::{self, bgmloop, BGM_RegisterMidiDRV, Handle, MidiDriver},
    soundfont::{snd_soundfont, SF_FileExists, SF_FindSoundFont, SF_RegisterCvar},
    CON_Printf,
};
use engine_rs::{
    cvar::{CvarC, Cvar_SetCallback},
    quakefs::{FSHandleC, FS_OpenFileHandle, FS_fclose, FS_fread},
    snd_types::{Dma, MAX_RAW_SAMPLES},
};
use std::{
    ffi::{c_char, c_void},
    mem::MaybeUninit,
    ptr::{self, null_mut},
};

extern "C" {
    static mut shm: *mut Dma;
    static safemode: i32;
    static mut paintedtime: i32;
    static mut s_rawend: i32;
    fn COM_CheckParm(name: *const c_char) -> i32;
    fn COM_SkipPath(path: *const c_char) -> *const c_char;
    fn S_RawSamples(frames: i32, rate: i32, width: i32, channels: i32, data: *mut u8, volume: f32);
}

// Public FluidSynth API. No FluidSynth audio driver or timer thread: the
// player clock advances only when BGM pulls samples into the engine mixer.
type Settings = *mut c_void;
type Synth = *mut c_void;
type Player = *mut c_void;
type LogFn = Option<unsafe extern "C" fn(i32, *const c_char, *mut c_void)>;
const FLUID_FAILED: i32 = -1;
const FLUID_PLAYER_PLAYING: i32 = 1;
extern "C" {
    fn fluid_set_log_function(level: i32, func: LogFn, data: *mut c_void) -> LogFn;
    fn new_fluid_settings() -> Settings;
    fn delete_fluid_settings(settings: Settings);
    fn fluid_settings_setnum(settings: Settings, name: *const c_char, value: f64) -> i32;
    fn fluid_settings_setint(settings: Settings, name: *const c_char, value: i32) -> i32;
    fn fluid_settings_setstr(settings: Settings, name: *const c_char, value: *const c_char) -> i32;
    fn new_fluid_synth(settings: Settings) -> Synth;
    fn delete_fluid_synth(synth: Synth);
    fn fluid_synth_set_gain(synth: Synth, gain: f32);
    fn fluid_synth_sfload(synth: Synth, path: *const c_char, reset: i32) -> i32;
    fn fluid_synth_sfunload(synth: Synth, id: i32, reset: i32) -> i32;
    fn fluid_synth_all_sounds_off(synth: Synth, channel: i32) -> i32;
    fn fluid_synth_write_s16(
        synth: Synth,
        frames: i32,
        left: *mut c_void,
        left_offset: i32,
        left_stride: i32,
        right: *mut c_void,
        right_offset: i32,
        right_stride: i32,
    ) -> i32;
    fn new_fluid_player(synth: Synth) -> Player;
    fn delete_fluid_player(player: Player);
    fn fluid_player_add_mem(player: Player, buf: *const c_void, len: usize) -> i32;
    fn fluid_player_set_loop(player: Player, count: i32) -> i32;
    fn fluid_player_get_status(player: Player) -> i32;
    fn fluid_player_play(player: Player) -> i32;
    fn fluid_player_stop(player: Player) -> i32;
    fn fluid_player_seek(player: Player, ticks: i32) -> i32;
}

// The main thread owns the synth, its single player and the raw ring.
static mut SETTINGS: Settings = null_mut();
static mut SYNTH: Synth = null_mut();
static mut PLAYER: Player = null_mut();
static mut FONT: i32 = FLUID_FAILED;
static mut RATE: i32 = 0;
static mut PAUSED: bool = false;
static mut LOOPING: bool = false;
static mut VOLUME: f32 = 0.0;

const SND_INFO: u32 = (3 << 8) | 4 | 8; // CON_REPORT_FLAGS(SND)
const MIDI_INFO: &std::ffi::CStr = c"MIDI: FluidSynth (%s)\n";

unsafe fn load_font(path: *const c_char) -> bool {
    // Load first: a failed live replacement must leave the old font playing.
    let id = fluid_synth_sfload(SYNTH, path, 1);
    if id == FLUID_FAILED {
        CON_Printf(0, c"FluidSynth: failed to load %s\n".as_ptr(), path);
        return false;
    }
    if FONT != FLUID_FAILED {
        fluid_synth_sfunload(SYNTH, FONT, 1);
    }
    FONT = id;
    CON_Printf(SND_INFO, MIDI_INFO.as_ptr(), COM_SkipPath(path));
    CON_Printf(SND_INFO | 2, c"SoundFont: %s\n".as_ptr(), path);
    true
}

unsafe fn ensure_font() -> bool {
    if FONT != FLUID_FAILED {
        return true;
    }
    let path = SF_FindSoundFont(1); // FluidSynth supports compressed SF3 too.
    !path.is_null() && load_font(path)
}

unsafe extern "C" fn font_changed(var: *mut CvarC) {
    let path = (*var).string;
    if SYNTH.is_null() || *path == 0 {
        return;
    }
    if SF_FileExists(path) == 0 {
        CON_Printf(0, c"FluidSynth: snd_soundfont '%s' not found\n".as_ptr(), path);
        return;
    }
    load_font(path);
}

unsafe extern "C" fn initialize() -> i32 {
    SF_RegisterCvar();
    if shm.is_null() || safemode != 0 || COM_CheckParm(c"-nomidi".as_ptr()) != 0 {
        return 0;
    }
    for level in 0..=4 { // FLUID_PANIC through FLUID_DBG
        fluid_set_log_function(level, None, null_mut());
    }
    SETTINGS = new_fluid_settings();
    if SETTINGS.is_null() {
        CON_Printf(0, c"MIDI: could not create FluidSynth settings\n".as_ptr());
        return 0;
    }
    RATE = ptr::read_volatile(&raw const (*shm).speed);
    fluid_settings_setnum(SETTINGS, c"synth.sample-rate".as_ptr(), RATE as f64);
    fluid_settings_setint(SETTINGS, c"synth.audio-channels".as_ptr(), 1);
    fluid_settings_setstr(SETTINGS, c"player.timing-source".as_ptr(), c"sample".as_ptr());
    SYNTH = new_fluid_synth(SETTINGS);
    if SYNTH.is_null() {
        CON_Printf(0, c"MIDI: could not start FluidSynth\n".as_ptr());
        delete_fluid_settings(SETTINGS);
        SETTINGS = null_mut();
        return 0;
    }
    fluid_synth_set_gain(SYNTH, 1.0); // Apply volume only once, in S_RawSamples.

    // config.cfg runs after MIDI_Init. Keep the driver available even with
    // no font yet, and retry on both archived cvar assignment and playback.
    Cvar_SetCallback(&raw mut snd_soundfont, Some(font_changed));
    if !ensure_font() {
        CON_Printf(
            SND_INFO,
            MIDI_INFO.as_ptr(),
            c"no SoundFont loaded; set snd_soundfont or add soundfont.sf2 to your game directory".as_ptr(),
        );
    }
    1
}

unsafe extern "C" fn shutdown() {
    close(null_mut());
    if !SYNTH.is_null() {
        Cvar_SetCallback(&raw mut snd_soundfont, None);
        delete_fluid_synth(SYNTH);
        SYNTH = null_mut();
        FONT = FLUID_FAILED;
        delete_fluid_settings(SETTINGS);
        SETTINGS = null_mut();
    }
}

unsafe fn load_player(fh: *mut FSHandleC, len: usize) -> Player {
    // add_mem copies its input. Borrow an already inflated archive member
    // directly; only disk-backed handles need a temporary read buffer.
    let mut buf = Vec::<u8>::new();
    let mut data = (*fh).data;
    if data.is_null() {
        if buf.try_reserve_exact(len).is_err() || FS_fread(buf.as_mut_ptr().cast(), 1, len, fh) != len {
            return null_mut();
        }
        data = buf.as_mut_ptr();
    }
    let player = new_fluid_player(SYNTH);
    if !player.is_null() && fluid_player_add_mem(player, data.cast(), len) != 0 {
        delete_fluid_player(player);
        return null_mut();
    }
    player
}

unsafe fn apply_loop() {
    LOOPING = bgmloop != 0;
    fluid_player_set_loop(PLAYER, if LOOPING { -1 } else { 1 });
}

unsafe extern "C" fn open(name: *const c_char) -> Player {
    if SYNTH.is_null() {
        return null_mut();
    }
    if !ensure_font() {
        CON_Printf(
            0,
            c"FluidSynth: no soundfont loaded, cannot play %s (set snd_soundfont)\n".as_ptr(),
            name,
        );
        return null_mut();
    }
    if !PLAYER.is_null() {
        fluid_player_stop(PLAYER);
        delete_fluid_player(PLAYER);
        PLAYER = null_mut();
    }
    let mut fh = MaybeUninit::uninit();
    let len = FS_OpenFileHandle(name, fh.as_mut_ptr(), null_mut());
    if len < 0 {
        return null_mut();
    }
    if len > 0 {
        PLAYER = load_player(fh.as_mut_ptr(), len as usize);
    }
    FS_fclose(fh.as_mut_ptr());
    if PLAYER.is_null() {
        return null_mut();
    }
    apply_loop();
    PAUSED = false;
    VOLUME = midi::volume();
    if fluid_player_play(PLAYER) != 0 {
        delete_fluid_player(PLAYER);
        PLAYER = null_mut();
    }
    PLAYER
}

unsafe extern "C" fn advance(_: Handle) {
    const BLOCK: i32 = 1024;
    static mut PCM: [i16; BLOCK as usize * 2] = [0; BLOCK as usize * 2];
    if PLAYER.is_null() || PAUSED || VOLUME <= 0.0 || shm.is_null() {
        return;
    }
    if LOOPING != (bgmloop != 0) {
        apply_loop();
    }
    // One synth frame per mixer frame. Stop at DONE even if the ring still
    // has space, rather than appending blocks of silence after a one-shot.
    let mut room = MAX_RAW_SAMPLES as i32 - s_rawend.saturating_sub(paintedtime).max(0);
    let pcm = (&raw mut PCM).cast();
    while room > 0 && fluid_player_get_status(PLAYER) == FLUID_PLAYER_PLAYING {
        let frames = room.min(BLOCK);
        if fluid_synth_write_s16(SYNTH, frames, pcm, 0, 2, pcm, 1, 2) != 0 {
            break;
        }
        S_RawSamples(frames, RATE, 2, 2, pcm.cast(), VOLUME);
        room -= frames;
    }
}

unsafe extern "C" fn rewind(_: Handle) {
    if !PLAYER.is_null() {
        fluid_player_stop(PLAYER);
        fluid_player_seek(PLAYER, 0);
        fluid_player_play(PLAYER);
    }
}

unsafe extern "C" fn close(handle: Handle) {
    if !PLAYER.is_null() {
        fluid_player_stop(PLAYER);
        fluid_synth_all_sounds_off(SYNTH, -1);
        delete_fluid_player(PLAYER);
        PLAYER = null_mut();
    }
    PAUSED = false;
    if !handle.is_null() {
        *handle = null_mut();
    }
}

unsafe extern "C" fn pause(_: Handle) {
    PAUSED = true;
    s_rawend = 0;
}

unsafe extern "C" fn resume(_: Handle) {
    PAUSED = false;
}

unsafe extern "C" fn set_volume(_: Handle, value: f32) {
    // BGM_UpdateMidi sends changes before advance, including linked volume.
    VOLUME = value;
}

static mut DRIVER: MidiDriver = MidiDriver {
    available: 0,
    desc: c"FluidSynth".as_ptr(),
    initialize,
    shutdown,
    open,
    advance,
    rewind,
    close,
    pause,
    resume,
    set_volume,
    next: null_mut(),
};

#[no_mangle]
unsafe extern "C" fn MIDI_Init() -> i32 {
    if DRIVER.available == 0 && initialize() != 0 {
        DRIVER.available = 1;
        BGM_RegisterMidiDRV((&raw mut DRIVER).cast());
    }
    DRIVER.available
}

#[no_mangle]
unsafe extern "C" fn MIDI_Cleanup() {
    shutdown();
    DRIVER.available = 0;
}
