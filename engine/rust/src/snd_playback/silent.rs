// SPDX-License-Identifier: GPL-2.0-or-later
// Mixer-free playback from snd_null.c, bgmnull_none.c and bgmnull_midi.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2011 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::{hw_bgm_loop, hw_bgm_mode, midi::*, MIDI, MUSIC_PACK};
use crate::{
    cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv},
    cvar::{CvarC, Cvar_RegisterVariable, Cvar_SetQuick},
};
use core::{
    ffi::{c_char, c_void},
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
        #[no_mangle]pub unsafe extern "C" fn S_Init(){
            $(Cvar_RegisterVariable(&raw mut $id);)*
            CON_Printf((3<<8)|4|8,c"Audio: disabled in this build\n".as_ptr());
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

unsafe extern "C" fn play() {
    if Cmd_Argc() != 2 {
        CON_Printf(0, c"music <musicfile>\n".as_ptr());
        return;
    }
    BGM_Stop();
    BGM_PlayMIDIorMusic(Cmd_Argv(1));
}
unsafe extern "C" fn toggle() {
    if Cmd_Argc() == 2 {
        bgmloop = hw_bgm_loop(bgmloop, Cmd_Argv(1));
    }
    if developer.value >= 2. {
        CON_Printf(
            0,
            if bgmloop != 0 {
                c"Music will be looped\n"
            } else {
                c"Music will not be looped\n"
            }
            .as_ptr(),
        );
    }
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Init() -> i32 {
    Cvar_RegisterVariable(&raw mut bgm_extmusic);
    bgmloop = 1;
    if !cfg!(windows) {
        return 0;
    }
    reset_midi();
    Cmd_AddCommand(c"music".as_ptr(), Some(play));
    Cmd_AddCommand(c"music_loop".as_ptr(), Some(toggle));
    Cmd_AddCommand(c"music_pause".as_ptr(), Some(BGM_Pause));
    Cmd_AddCommand(c"music_resume".as_ptr(), Some(BGM_Resume));
    Cmd_AddCommand(c"music_stop".as_ptr(), Some(BGM_Stop));
    1
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Shutdown() {
    BGM_Stop();
    DRIVERS = ptr::null_mut();
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Stop() {
    control_midi(CLOSE)
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Pause() {
    control_midi(PAUSE)
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Resume() {
    control_midi(RESUME)
}
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMIDIorMusic(name: Text) -> i32 {
    if DRIVERS.is_null() || name.is_null() || *name == 0 {
        return 0;
    }
    // The standalone driver takes a VFS path, not the bare map song name.
    // Try the same midi/ directory as a mixer client, then the legacy path.
    let handler = super::Handler {
        codec: super::DRIVER,
        available: 1,
        ext: c"mid".as_ptr(),
    };
    let mut s = super::Search {
        kind: super::DIRECT,
        name,
        ..core::mem::zeroed()
    };
    let explicit = super::bytes(name)
        .rsplit(|&b| b == b'/')
        .next()
        .unwrap()
        .contains(&b'.');
    s.path(&handler, 0, explicit);
    if open_midi(s.path.as_ptr().cast()) || open_midi(name) {
        return 1;
    }
    CON_Printf(0, c"Couldn't open music file %s\n".as_ptr(), name);
    0
}
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMapMusic(name: Text, _: u8, _: i32) {
    BGM_Stop();
    if !name.is_null() && *name != 0 && matches!(hw_bgm_mode(bgmtype.string), MIDI | MUSIC_PACK) {
        BGM_PlayMIDIorMusic(name);
    }
}
#[no_mangle]
pub unsafe extern "C" fn BGM_Update() {
    if bgmvolume.value < 0. {
        Cvar_SetQuick(&raw mut bgmvolume, c"0".as_ptr())
    } else if bgmvolume.value > 1. {
        Cvar_SetQuick(&raw mut bgmvolume, c"1".as_ptr())
    }
    advance_midi();
}
