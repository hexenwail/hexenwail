// SPDX-License-Identifier: GPL-2.0-or-later
// Mixer-free playback from snd_null.c, bgmnull_none.c and bgmnull_midi.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2011 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{hw_bgm_loop, hw_bgm_mode, midi::*, MIDI, MUSIC_PACK};
use crate::{
    cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv},
    cvar::{CvarC, Cvar_RegisterVariable, Cvar_SetQuick},
};
use core::{
    ffi::{c_char, c_void, CStr},
    ptr,
};

type Text = *const c_char;
extern "C" {
    fn CON_Printf(flags: u32, format: Text, ...);
    static developer: CvarC;
}

#[no_mangle]
pub static mut snd_mute_starts: i32 = 0;
#[no_mangle]
pub static mut bgmloop: i32 = 1;
#[no_mangle]
pub static mut bgm_extmusic: CvarC = CvarC::new(c"bgm_extmusic", c"0", 1);
macro_rules! controls {
    ($($id:ident:$name:literal,$value:literal,$flags:expr;)*)=>{
        $(#[no_mangle]pub static mut $id:CvarC=CvarC::new($name,$value,$flags);)*
        /// # Safety
        /// Run once on the engine thread with the cvar and console systems ready.
        #[no_mangle]pub unsafe extern "C" fn S_Init(){
            // SAFETY: Each cvar has a unique, permanent address and static strings.
            $(unsafe { Cvar_RegisterVariable(&raw mut $id) };)*
            // SAFETY: Static format with no substitutions.
            unsafe { CON_Printf((3<<8)|4|8,c"Audio: disabled in this build\n".as_ptr()) };
        }
    }
}
controls! {
    precache:c"precache",c"1",0;
    bgmtype:c"bgmtype",c"cd",1;
    bgmvolume:c"bgmvolume",c"1",1;
    midi_volume:c"midi_volume",c"-1",1;
    sfxvolume:c"volume",c"0.7",1;
    snd_mixspeed:c"snd_mixspeed",c"44100",1;
    snd_waterfx:c"snd_waterfx",c"1",1;
}

// Network and demo playback still consume every sound event. Without a
// mixer there are no samples, channels, DMA buffer or precache to mutate.
macro_rules! discard {
    ($($name:ident($($arg:ty),*);)*)=>{$(#[no_mangle]pub extern "C" fn $name($(_: $arg),*){})*}
}
discard! {
    S_Shutdown();S_ClearBuffer();S_ClearPrecache();S_BeginPrecaching();S_EndPrecaching();
    S_BlockSound();S_UnblockSound();S_ExtraUpdate();S_LocalSound(Text);S_TouchSound(Text);
    S_StartSound(i32,i32,*mut c_void,*const f32,f32,f32);
    S_StaticSound(*mut c_void,*const f32,f32,f32);
    S_UpdateSoundPos(i32,i32,*const f32);S_StopSound(i32,i32);S_StopAllSounds(i32);
    S_Update(*const f32,*const f32,*const f32,*const f32);
}
#[no_mangle]
pub extern "C" fn S_PrecacheSound(_: Text) -> *mut c_void {
    ptr::null_mut()
}

#[forbid(unsafe_code)]
mod policy {
    use core::ffi::CStr;

    pub(super) fn loop_message(looping: i32) -> &'static CStr {
        if looping != 0 { c"Music will be looped\n" } else { c"Music will not be looped\n" }
    }

    // Only set the cvar when a correction is needed; a write can run callbacks.
    pub(super) fn volume_correction(volume: f32) -> Option<&'static CStr> {
        if volume < 0. { Some(c"0") } else if volume > 1. { Some(c"1") } else { None }
    }
}

/// # Safety
/// Called by the main-thread command dispatcher with live MIDI drivers.
unsafe extern "C" fn play() {
    // SAFETY: The current command owns the argument vector.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: Static format with no substitutions.
        unsafe { CON_Printf(0, c"music <musicfile>\n".as_ptr()) };
        return;
    }
    // SAFETY: Command dispatch serializes playback. Fetch the argument after
    // stopping, and use the command-owned C string only during this call.
    unsafe { BGM_Stop() };
    // SAFETY: The command supplies a NUL-terminated name and retains it.
    unsafe { BGM_PlayMIDIorMusic(Cmd_Argv(1)) };
}

/// # Safety
/// Called on the engine thread during command dispatch with registered cvars.
unsafe extern "C" fn toggle() {
    // SAFETY: The command's arguments are live until dispatch returns.
    if unsafe { Cmd_Argc() } == 2 {
        // SAFETY: This thread owns bgmloop and argument 1 is a live C string.
        unsafe { bgmloop = hw_bgm_loop(bgmloop, Cmd_Argv(1)) };
    }
    // SAFETY: The engine thread owns the registered developer cvar.
    if unsafe { developer.value } >= 2. {
        // SAFETY: No command can modify the loop flag concurrently.
        let message = policy::loop_message(unsafe { bgmloop });
        // SAFETY: Both possible static formats have no substitutions.
        unsafe { CON_Printf(0, message.as_ptr()) };
    }
}

/// # Safety
/// Initialize once on the engine thread after the cvar and command systems
/// are ready and before opening any MIDI handle.
#[no_mangle]
pub unsafe extern "C" fn BGM_Init() -> i32 {
    // SAFETY: Permanent cvar storage, registered once under engine ownership.
    unsafe { Cvar_RegisterVariable(&raw mut bgm_extmusic) };
    // SAFETY: Initialization exclusively owns the loop flag.
    unsafe { bgmloop = 1 };
    if !cfg!(windows) {
        return 0;
    }
    // SAFETY: No MIDI handle is open during initialization.
    unsafe { reset_midi() };
    // SAFETY: Command names and C callbacks are static. The dispatcher calls
    // these only on the engine thread with its command arguments installed.
    unsafe {
        Cmd_AddCommand(c"music".as_ptr(), Some(play));
        Cmd_AddCommand(c"music_loop".as_ptr(), Some(toggle));
        Cmd_AddCommand(c"music_pause".as_ptr(), Some(BGM_Pause));
        Cmd_AddCommand(c"music_resume".as_ptr(), Some(BGM_Resume));
        Cmd_AddCommand(c"music_stop".as_ptr(), Some(BGM_Stop));
    }
    1
}

/// # Safety
/// Shut down on the engine thread before releasing the registered drivers.
#[no_mangle]
pub unsafe extern "C" fn BGM_Shutdown() {
    // SAFETY: The active driver's callbacks remain valid through close.
    unsafe { BGM_Stop() };
    // SAFETY: No handle or concurrent traversal can still need the list.
    unsafe { DRIVERS = ptr::null_mut() };
}

/// # Safety
/// The engine thread must own MIDI state and any active driver must be live.
#[no_mangle]
pub unsafe extern "C" fn BGM_Stop() {
    // SAFETY: Exclusive access to the current handle and its close callback.
    unsafe { control_midi(CLOSE) }
}

/// # Safety
/// The engine thread must own MIDI state and any active driver must be live.
#[no_mangle]
pub unsafe extern "C" fn BGM_Pause() {
    // SAFETY: Exclusive access to the current handle and its pause callback.
    unsafe { control_midi(PAUSE) }
}

/// # Safety
/// The engine thread must own MIDI state and any active driver must be live.
#[no_mangle]
pub unsafe extern "C" fn BGM_Resume() {
    // SAFETY: Exclusive access to the current handle and its resume callback.
    unsafe { control_midi(RESUME) }
}

/// # Safety
/// Run on the engine thread with live registered MIDI drivers. A non-null
/// `name` must remain a readable C string across both driver open attempts.
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMIDIorMusic(name: Text) -> i32 {
    // SAFETY: Driver registration and playback are serialized on this thread.
    if unsafe { DRIVERS }.is_null() || name.is_null() {
        return 0;
    }
    // SAFETY: `name` is non-null and valid for this call.
    let bytes = unsafe { CStr::from_ptr(name) }.to_bytes();
    if bytes.is_empty() {
        return 0;
    }
    // Try the mixer's midi/ directory before the legacy path.
    let path = super::policy::midi_path(bytes);
    // SAFETY: Both paths are NUL-terminated and live until open returns.
    // The synchronous driver does not retain either pointer.
    if unsafe { open_midi(path.as_ptr().cast()) || open_midi(name) } {
        return 1;
    }
    // SAFETY: `name` remains valid for the format's sole %s.
    unsafe { CON_Printf(0, c"Couldn't open music file %s\n".as_ptr(), name) };
    0
}

/// # Safety
/// Run on the engine thread with registered cvars and live MIDI drivers.
/// A non-null `name` must remain a readable C string across stop and open.
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMapMusic(name: Text, _: u8, _: i32) {
    // SAFETY: No other driver operation overlaps the map change.
    unsafe { BGM_Stop() };
    // SAFETY: A non-null name has at least its first byte readable.
    if name.is_null() || unsafe { *name } == 0 {
        return;
    }
    // SAFETY: The registered cvar retains its string for the mode lookup.
    let mode = unsafe { hw_bgm_mode(bgmtype.string) };
    if matches!(mode, MIDI | MUSIC_PACK) {
        // SAFETY: Reuse the caller's still-live map song name.
        unsafe { BGM_PlayMIDIorMusic(name) };
    }
}

/// # Safety
/// Update on the engine thread with registered cvars and live MIDI drivers.
#[no_mangle]
pub unsafe extern "C" fn BGM_Update() {
    // SAFETY: Snapshot the engine-owned cvar without borrowing across a set.
    let volume = unsafe { bgmvolume.value };
    if let Some(correction) = policy::volume_correction(volume) {
        // SAFETY: The registered cvar has static storage, as does the value.
        unsafe { Cvar_SetQuick(&raw mut bgmvolume, correction.as_ptr()) };
    }
    // SAFETY: The engine serializes updates to the active driver handle.
    unsafe { advance_midi() };
}
