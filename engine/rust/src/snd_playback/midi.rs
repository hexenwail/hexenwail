// SPDX-License-Identifier: GPL-2.0-or-later
// Client background music from engine/h2shared/bgmusic.c and midi_drv.h.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2018 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#[cfg(feature = "playback_client")]
use super::super::dma_client::{bgmvolume, midi_volume};
#[cfg(feature = "silent_client")]
use super::silent::{bgmvolume, midi_volume};
use core::{
    ffi::{c_char, c_void},
    ptr,
};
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
const CLOSED: MidiHandle = MidiHandle {
    handle: ptr::null_mut(),
    driver: ptr::null_mut(),
    volume: 0.0,
    paused: 0,
};
static mut MIDI_HANDLE: MidiHandle = CLOSED;
pub(super) static mut DRIVERS: *mut MidiDriver = ptr::null_mut();
#[no_mangle]
pub unsafe extern "C" fn BGM_RegisterMidiDRV(driver: *mut c_void) {
    let driver = driver.cast::<MidiDriver>();
    (*driver).next = DRIVERS;
    DRIVERS = driver;
}
pub(in crate::snd_playback) unsafe fn midi_gain() -> f32 {
    let level = if midi_volume.value < 0.0 {
        bgmvolume.value
    } else {
        midi_volume.value / 100.0
    };
    level.clamp(0.0, 1.0)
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

pub(super) unsafe fn open_midi(filename: Text) -> bool {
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
pub(super) const CLOSE: i32 = 0;
pub(super) const PAUSE: i32 = 1;
pub(super) const RESUME: i32 = 2;
pub(super) unsafe fn control_midi(command: i32) {
    if !MIDI_HANDLE.handle.is_null() {
        if command == CLOSE {
            (*MIDI_HANDLE.driver).close.unwrap()(&raw mut MIDI_HANDLE.handle);
            MIDI_HANDLE.handle = ptr::null_mut();
            MIDI_HANDLE.driver = ptr::null_mut();
        } else {
            BGM_MidiPause(&raw mut MIDI_HANDLE, (command == PAUSE) as i32);
        }
    }
}
pub(super) unsafe fn advance_midi() {
    if !MIDI_HANDLE.handle.is_null() {
        BGM_UpdateMidi(&raw mut MIDI_HANDLE);
    }
}
pub(super) unsafe fn reset_midi() {
    MIDI_HANDLE = CLOSED;
}
