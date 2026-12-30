// SPDX-License-Identifier: GPL-2.0-or-later
// FluidSynth MIDI driver from engine/h2shared/midi_fluid.c.
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{
    midi::{self, bgmloop, BGM_RegisterMidiDRV, Handle, MidiDriver},
    soundfont::{snd_soundfont, SF_FileExists, SF_FindSoundFont, SF_RegisterCvar},
    CON_Printf,
};
use engine_rs::{
    cvar::{CvarC, Cvar_SetCallback},
    quakefs::{FSHandleC, FS_OpenFileHandle, FS_fclose, FS_fread},
    snd_types::Dma,
};
use std::{
    ffi::{c_char, c_void, CStr},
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

mod playback {
    #![forbid(unsafe_code)]

    use engine_rs::snd_types::MAX_RAW_SAMPLES;

    pub(super) const BLOCK: usize = 1024;

    // One synth frame per mixer frame. Account for underrun without ever
    // offering more than the entire ring, even at the signed clock limits.
    pub(super) fn blocks(raw_end: i32, painted: i32) -> impl Iterator<Item = i32> {
        let queued = raw_end.saturating_sub(painted).max(0);
        let room = MAX_RAW_SAMPLES as i32 - queued;
        (0..room).step_by(BLOCK).map(move |start| (room - start).min(BLOCK as i32))
    }

    pub(super) fn loop_count(looping: bool) -> i32 {
        if looping { -1 } else { 1 }
    }
}

// The client thread owns the settings and synth as a pair. The optional
// player borrows that synth and must be deleted before either one.
struct Fluid {
    settings: Settings,
    synth: Synth,
    player: Player,
    font: i32,
    rate: i32,
    paused: bool,
    looping: bool,
    volume: f32,
}

static mut FLUID: Option<Fluid> = None;

const SND_INFO: u32 = (3 << 8) | 4 | 8; // CON_REPORT_FLAGS(SND)
const MIDI_INFO: &CStr = c"MIDI: FluidSynth (%s)\n";

impl Fluid {
    fn load_font(&mut self, path: &CStr) -> bool {
        // Load first: a failed live replacement must leave the old font playing.
        // SAFETY: the synth is live and sfload consumes the C path synchronously.
        let id = unsafe { fluid_synth_sfload(self.synth, path.as_ptr(), 1) };
        if id == FLUID_FAILED {
            // SAFETY: the borrowed path remains valid for the %s argument.
            unsafe { CON_Printf(0, c"FluidSynth: failed to load %s\n".as_ptr(), path.as_ptr()) };
            return false;
        }
        if self.font != FLUID_FAILED {
            // SAFETY: this ID was returned by sfload on this same synth.
            unsafe { fluid_synth_sfunload(self.synth, self.font, 1) };
        }
        self.font = id;
        // SAFETY: both %s arguments refer to the borrowed, terminated path.
        unsafe {
            CON_Printf(SND_INFO, MIDI_INFO.as_ptr(), COM_SkipPath(path.as_ptr()));
            CON_Printf(SND_INFO | 2, c"SoundFont: %s\n".as_ptr(), path.as_ptr());
        }
        true
    }

    fn ensure_font(&mut self) -> bool {
        if self.font != FLUID_FAILED {
            return true;
        }
        // SAFETY: the client registered snd_soundfont before creating the
        // synth. FluidSynth supports both SF2 and compressed SF3.
        let path = unsafe { SF_FindSoundFont(1) };
        // SAFETY: a found path is terminated and remains live until the next
        // search or cvar change, neither of which can overlap this load.
        !path.is_null() && self.load_font(unsafe { CStr::from_ptr(path) })
    }

    /// # Safety
    /// `fh` is a freshly opened, exclusive VFS handle of `len` nonzero bytes.
    unsafe fn load_player(&self, fh: &mut FSHandleC, len: usize) -> Player {
        // add_mem copies its input. Borrow an inflated archive member directly;
        // only disk-backed handles need a temporary read buffer.
        let mut buf = Vec::<u8>::new();
        let mut data = fh.data;
        if data.is_null() {
            if buf.try_reserve_exact(len).is_err() {
                return null_mut();
            }
            data = buf.as_mut_ptr();
            // SAFETY: the reserved buffer holds len bytes; only a full read
            // permits the player to consume them.
            if unsafe { FS_fread(data.cast(), 1, len, fh) } != len {
                return null_mut();
            }
        }
        // SAFETY: the live synth outlasts the player, even on add_mem failure.
        let player = unsafe { new_fluid_player(self.synth) };
        // SAFETY: the player is non-null and both possible sources of len
        // initialized bytes remain live throughout the synchronous copy.
        if !player.is_null() && unsafe { fluid_player_add_mem(player, data.cast(), len) } != 0 {
            // SAFETY: this unpublished player is still exclusively owned here.
            unsafe { delete_fluid_player(player) };
            return null_mut();
        }
        player
    }

    fn apply_loop(&mut self, looping: bool) {
        self.looping = looping;
        let count = playback::loop_count(looping);
        // SAFETY: called only after loading a player or during its playback.
        unsafe { fluid_player_set_loop(self.player, count) };
    }

    fn start(&mut self) -> Player {
        if self.player.is_null() {
            return null_mut();
        }
        // SAFETY: BGM controls looping and gain on this client thread.
        self.apply_loop(unsafe { bgmloop != 0 });
        self.paused = false;
        // SAFETY: the client has initialized the MIDI volume cvars.
        self.volume = unsafe { midi::volume() };
        // SAFETY: the player has copied the song and its synth remains live.
        if unsafe { fluid_player_play(self.player) } != 0 {
            // SAFETY: no caller has received this failed player.
            unsafe { delete_fluid_player(self.player) };
            self.player = null_mut();
        }
        self.player
    }

    fn advance(&mut self) {
        // SAFETY: the client serializes DMA lifetime changes with MIDI pulls.
        if self.player.is_null() || self.paused || self.volume <= 0.0 || unsafe { shm.is_null() } {
            return;
        }
        // SAFETY: BGM updates the loop flag on this thread.
        let looping = unsafe { bgmloop != 0 };
        if self.looping != looping {
            self.apply_loop(looping);
        }
        // SAFETY: the client owns the raw ring and its mixer clock.
        let (end, painted) = unsafe { (s_rawend, paintedtime) };
        static mut PCM: [i16; playback::BLOCK * 2] = [0; playback::BLOCK * 2];
        let pcm = (&raw mut PCM).cast();
        for frames in playback::blocks(end, painted) {
            // SAFETY: the active player stays live through each synchronous
            // render. Stop at DONE rather than padding a one-shot with silence.
            if unsafe { fluid_player_get_status(self.player) } != FLUID_PLAYER_PLAYING {
                break;
            }
            // SAFETY: frames <= BLOCK. Offsets 0/1 with stride 2 write disjoint
            // channels within the client thread's exclusive stereo scratch.
            if unsafe { fluid_synth_write_s16(self.synth, frames, pcm, 0, 2, pcm, 1, 2) } != 0 {
                break;
            }
            // SAFETY: the synth just filled frames of aligned stereo i16, and
            // the mixer consumes them before the next render reuses PCM.
            unsafe { S_RawSamples(frames, self.rate, 2, 2, pcm.cast(), self.volume) };
        }
    }

    fn stop(&mut self, silence: bool) {
        if !self.player.is_null() {
            // SAFETY: the single player is live and no render can overlap stop.
            unsafe { fluid_player_stop(self.player) };
            if silence {
                // SAFETY: -1 selects all channels on this still-live synth.
                unsafe { fluid_synth_all_sounds_off(self.synth, -1) };
            }
            // SAFETY: the player is stopped and owned solely by this driver.
            unsafe { delete_fluid_player(self.player) };
            self.player = null_mut();
        }
    }
}

/// # Safety
/// Called serially on the client thread with the registered cvar and its
/// NUL-terminated value live and unchanged for the duration of the callback.
unsafe extern "C" fn font_changed(var: *mut CvarC) {
    // SAFETY: no driver entry point overlaps a cvar callback.
    let state = unsafe { &mut *(&raw mut FLUID) };
    let Some(fluid) = state else { return };
    // SAFETY: the callback borrows the registered cvar's live string.
    let path = unsafe { CStr::from_ptr((*var).string) };
    if path.is_empty() {
        return;
    }
    // SAFETY: the borrowed C path remains valid for the synchronous lookup.
    if unsafe { SF_FileExists(path.as_ptr()) } == 0 {
        // SAFETY: the single %s argument is the same borrowed C path.
        unsafe { CON_Printf(0, c"FluidSynth: snd_soundfont '%s' not found\n".as_ptr(), path.as_ptr()) };
        return;
    }
    fluid.load_font(path);
}

/// # Safety
/// Run serially on the client thread before any synth exists, with cvars,
/// arguments, VFS and console initialized and `shm` null or a live DMA.
unsafe extern "C" fn initialize() -> i32 {
    // SAFETY: the client owns cvar registration, even if MIDI is disabled.
    unsafe { SF_RegisterCvar() };
    // SAFETY: the DMA pointer and startup options are stable during init.
    let dma = unsafe { shm };
    if dma.is_null() || unsafe { safemode != 0 || COM_CheckParm(c"-nomidi".as_ptr()) != 0 } {
        return 0;
    }
    for level in 0..=4 {
        // SAFETY: disable logging for FLUID_PANIC through FLUID_DBG before
        // creating any synth. There is no callback or borrowed user data.
        unsafe { fluid_set_log_function(level, None, null_mut()) };
    }
    // SAFETY: FluidSynth's constructor takes no arguments and transfers ownership.
    let settings = unsafe { new_fluid_settings() };
    if settings.is_null() {
        // SAFETY: static console message without format arguments.
        unsafe { CON_Printf(0, c"MIDI: could not create FluidSynth settings\n".as_ptr()) };
        return 0;
    }
    // SAFETY: dma is live and speed is an aligned, volatile driver field.
    let rate = unsafe { ptr::read_volatile(&raw const (*dma).speed) };
    // SAFETY: settings is exclusively owned, keys and string value are static,
    // and the settings object will outlive the synth created from it.
    let synth = unsafe {
        fluid_settings_setnum(settings, c"synth.sample-rate".as_ptr(), rate as f64);
        fluid_settings_setint(settings, c"synth.audio-channels".as_ptr(), 1);
        fluid_settings_setstr(settings, c"player.timing-source".as_ptr(), c"sample".as_ptr());
        new_fluid_synth(settings)
    };
    if synth.is_null() {
        // SAFETY: static message; no synth was created to borrow settings.
        unsafe {
            CON_Printf(0, c"MIDI: could not start FluidSynth\n".as_ptr());
            delete_fluid_settings(settings);
        }
        return 0;
    }
    // SAFETY: the newly created synth is live. Apply gain only in S_RawSamples.
    unsafe { fluid_synth_set_gain(synth, 1.0) };
    // SAFETY: initialization exclusively installs this driver's native handles.
    let state = unsafe { &mut *(&raw mut FLUID) };
    let fluid = state.insert(Fluid {
        settings,
        synth,
        player: null_mut(),
        font: FLUID_FAILED,
        rate,
        paused: false,
        looping: false,
        volume: 0.0,
    });
    // config.cfg runs after MIDI_Init. Keep the driver available even with
    // no font yet, and retry on both archived cvar assignment and playback.
    // SAFETY: the registered cvar is static. The setter stores the callback
    // without invoking it; shutdown detaches it before deleting the synth.
    unsafe { Cvar_SetCallback(&raw mut snd_soundfont, Some(font_changed)) };
    if !fluid.ensure_font() {
        // SAFETY: the %s argument is a static C string.
        unsafe {
            CON_Printf(
                SND_INFO,
                MIDI_INFO.as_ptr(),
                c"no SoundFont loaded; set snd_soundfont or add soundfont.sf2 to your game directory".as_ptr(),
            );
        }
    }
    1
}

/// # Safety
/// Called serially on the client thread after BGM releases the player and
/// before the cvar registry is destroyed.
unsafe extern "C" fn shutdown() {
    // SAFETY: no playback or cvar callback can overlap teardown.
    let state = unsafe { &mut *(&raw mut FLUID) };
    if let Some(mut fluid) = state.take() {
        fluid.stop(true);
        // SAFETY: the static cvar is registered. Detach the callback before
        // releasing the unique synth, then the settings it borrows.
        unsafe {
            Cvar_SetCallback(&raw mut snd_soundfont, None);
            delete_fluid_synth(fluid.synth);
            delete_fluid_settings(fluid.settings);
        }
    }
}

/// # Safety
/// Run serially on the client thread with VFS and cvars live. `name` must
/// be a readable NUL-terminated path, and BGM must not reuse any prior player.
unsafe extern "C" fn open(name: *const c_char) -> Player {
    // SAFETY: only the client can replace the current player.
    let state = unsafe { &mut *(&raw mut FLUID) };
    let Some(fluid) = state else { return null_mut() };
    if !fluid.ensure_font() {
        // SAFETY: the caller's path remains readable through this %s call.
        unsafe {
            CON_Printf(
                0,
                c"FluidSynth: no soundfont loaded, cannot play %s (set snd_soundfont)\n".as_ptr(),
                name,
            );
        }
        return null_mut();
    }
    fluid.stop(false);
    let mut fh = MaybeUninit::uninit();
    // SAFETY: valid path and writable handle output, no path ID requested.
    let len = unsafe { FS_OpenFileHandle(name, fh.as_mut_ptr(), null_mut()) };
    if len < 0 {
        return null_mut();
    }
    if len > 0 {
        // SAFETY: success initialized fh with exactly len bytes.
        fluid.player = unsafe { fluid.load_player(fh.assume_init_mut(), len as usize) };
    }
    // SAFETY: every successful open is closed once, after add_mem copied input.
    unsafe { FS_fclose(fh.as_mut_ptr()) };
    fluid.start()
}

/// # Safety
/// Run serially on the client thread with exclusive access to the raw ring
/// and `shm` either null or a live DMA at the synth sample rate.
unsafe extern "C" fn advance(_: Handle) {
    // SAFETY: playback cannot overlap another render or driver callback.
    let state = unsafe { &mut *(&raw mut FLUID) };
    if let Some(fluid) = state {
        fluid.advance();
    }
}

/// # Safety
/// Called on the client thread without overlapping playback or teardown.
unsafe extern "C" fn rewind(_: Handle) {
    // SAFETY: no other driver operation can replace this player.
    let state = unsafe { &*(&raw const FLUID) };
    let Some(fluid) = state else { return };
    if !fluid.player.is_null() {
        // SAFETY: stop leaves the player live for seek and restart.
        unsafe {
            fluid_player_stop(fluid.player);
            fluid_player_seek(fluid.player, 0);
            fluid_player_play(fluid.player);
        }
    }
}

/// # Safety
/// Run serially on the client thread. `handle` must be null or point to a
/// writable BGM handle slot disjoint from the driver and native player.
unsafe extern "C" fn close(handle: Handle) {
    // SAFETY: only the client thread owns and releases this player.
    let state = unsafe { &mut *(&raw mut FLUID) };
    if let Some(fluid) = state {
        fluid.stop(true);
        fluid.paused = false;
    }
    if !handle.is_null() {
        // SAFETY: the caller supplies a writable slot for invalidation.
        unsafe { *handle = null_mut() };
    }
}

/// # Safety
/// Run serially on the client thread with exclusive access to the raw ring.
unsafe extern "C" fn pause(_: Handle) {
    // SAFETY: no render can overlap this pause.
    let state = unsafe { &mut *(&raw mut FLUID) };
    if let Some(fluid) = state {
        fluid.paused = true;
    }
    // SAFETY: the client owns the raw ring cursor and discards queued audio.
    unsafe { s_rawend = 0 };
}

/// # Safety
/// Called on the client thread without overlapping another driver callback.
unsafe extern "C" fn resume(_: Handle) {
    // SAFETY: the client has exclusive access to the playback state.
    let state = unsafe { &mut *(&raw mut FLUID) };
    if let Some(fluid) = state {
        fluid.paused = false;
    }
}

/// # Safety
/// Called serially by BGM on the client thread with the current MIDI gain.
unsafe extern "C" fn set_volume(_: Handle, value: f32) {
    // SAFETY: BGM_UpdateMidi sends changes before advance, including linked volume.
    let state = unsafe { &mut *(&raw mut FLUID) };
    if let Some(fluid) = state {
        fluid.volume = value;
    }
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

/// # Safety
/// Called serially by the client with command-line, console, VFS, cvars and
/// MIDI registry initialized. An unavailable driver must not already be linked.
#[no_mangle]
unsafe extern "C" fn MIDI_Init() -> i32 {
    // SAFETY: only the client controls registration. An unavailable driver
    // has no live synth and can be initialized under the caller's contract.
    if unsafe { DRIVER.available == 0 && initialize() != 0 } {
        // SAFETY: register the static descriptor once after successful init.
        unsafe {
            DRIVER.available = 1;
            BGM_RegisterMidiDRV((&raw mut DRIVER).cast());
        }
    }
    // SAFETY: registration is complete and no concurrent shutdown is possible.
    unsafe { DRIVER.available }
}

/// # Safety
/// Called serially on the client thread after BGM stops using this driver
/// and before cvar teardown.
#[no_mangle]
unsafe extern "C" fn MIDI_Cleanup() {
    // SAFETY: shutdown has exclusive access to the player and cvar callback.
    unsafe { shutdown() };
    // SAFETY: the client owns the quiescent registry descriptor.
    unsafe { DRIVER.available = 0 };
}
