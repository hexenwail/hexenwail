// SPDX-License-Identifier: GPL-2.0-or-later
// Client background music from engine/h2shared/bgmusic.c and midi_drv.h.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2018 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

// An explicit pause survives a temporary pause at zero volume. A resume
// between volume updates must respect both the applied and pending gain.
mod policy {
    #![forbid(unsafe_code)]

    pub(super) enum Transport {
        Pause,
        Resume,
        Keep,
    }

    pub(super) fn gain(midi: f32, music: f32) -> f32 {
        let level = if midi < 0.0 { music } else { midi / 100.0 };
        level.clamp(0.0, 1.0)
    }

    pub(super) fn pause(paused: i32, applied: f32, pending: impl FnOnce() -> f32) -> Transport {
        if paused != 0 {
            Transport::Pause
        } else if applied != 0.0 && pending() != 0.0 {
            Transport::Resume
        } else {
            Transport::Keep
        }
    }

    pub(super) fn volume(applied: f32, paused: i32, new: f32) -> Transport {
        if new == 0.0 {
            Transport::Pause
        } else if applied == 0.0 && paused == 0 {
            Transport::Resume
        } else {
            Transport::Keep
        }
    }
}

/// # Safety
/// Register each writable midi_driver_t once, on the client thread. It must
/// remain live through shutdown, with working callbacks whenever available.
#[no_mangle]
pub unsafe extern "C" fn BGM_RegisterMidiDRV(driver: *mut c_void) {
    let driver = driver.cast::<MidiDriver>();
    // SAFETY: registration exclusively links the new node before publishing it.
    unsafe { (*driver).next = DRIVERS };
    // SAFETY: only the client thread accesses the list head.
    unsafe { DRIVERS = driver };
}

/// # Safety
/// The client must serialize access to the two volume cvars.
pub(in crate::snd_playback) unsafe fn midi_gain() -> f32 {
    // SAFETY: read only scalar values under the client's cvar ownership.
    let (midi, music) = unsafe { (midi_volume.value, bgmvolume.value) };
    policy::gain(midi, music)
}

/// # Safety
/// `m` must be an exclusively controlled open handle. Its driver must
/// implement the requested operation and use the slot only during the call.
unsafe fn transport(m: *mut MidiHandle, action: policy::Transport) {
    // SAFETY: the handle's registered driver remains live. Copy the callback
    // so that neither the driver nor the handle is borrowed across dispatch.
    let callback = match action {
        policy::Transport::Pause => unsafe { (*(*m).driver).pause },
        policy::Transport::Resume => unsafe { (*(*m).driver).resume },
        policy::Transport::Keep => return,
    };
    // SAFETY: pass this driver's own writable handle slot, not its contents.
    unsafe { callback.unwrap()(&raw mut (*m).handle) };
}

/// # Safety
/// On the client thread, `m` must be writable with its handle slot set to
/// a newly opened handle from `driver`. The driver must stay live until
/// close and its callbacks must not retain the slot or reenter control.
#[no_mangle]
pub unsafe extern "C" fn BGM_MidiOpened(m: *mut MidiHandle, driver: *mut MidiDriver) {
    // SAFETY: the client owns the cvars; the other fields of m may still
    // be uninitialized, so initialize them directly through the raw pointer.
    let volume = unsafe { midi_gain() };
    unsafe {
        (*m).driver = driver;
        (*m).paused = 0;
        (*m).volume = volume;
    }
    if volume == 0.0 {
        // SAFETY: the new handle is now initialized and owned by driver.
        unsafe { transport(m, policy::Transport::Pause) };
    }
}

/// # Safety
/// `m` must be a live handle initialized by BGM_MidiOpened, exclusively
/// controlled on the client thread. Its driver must support pause/resume.
#[no_mangle]
pub unsafe extern "C" fn BGM_MidiPause(m: *mut MidiHandle, paused: i32) {
    // SAFETY: record the explicit state before invoking any driver callback.
    let applied = unsafe {
        (*m).paused = paused;
        (*m).volume
    };
    // SAFETY: gain reads are serialized with cvar updates on this thread.
    let action = policy::pause(paused, applied, || unsafe { midi_gain() });
    // SAFETY: the caller supplied an open handle and its live driver.
    unsafe { transport(m, action) };
}

/// # Safety
/// `m` must be an exclusively controlled open handle on the client thread.
/// Its driver must support gain, pause/resume and advance. Only advance
/// may retire the handle, by clearing its slot.
#[no_mangle]
pub unsafe extern "C" fn BGM_UpdateMidi(m: *mut MidiHandle) {
    // SAFETY: the client owns the cvars and initialized handle. Keep only a
    // raw slot pointer across callbacks, since advance can clear the slot.
    let volume = unsafe { midi_gain() };
    let handle = unsafe { &raw mut (*m).handle };
    if unsafe { (*m).volume } != volume {
        // SAFETY: setvol takes the live driver's slot and leaves it open.
        unsafe { (*(*m).driver).setvol.unwrap()(handle, volume) };
        // SAFETY: inspect the still-live handle after setvol, before committing
        // the new gain. No Rust borrow spans the transport callback.
        let (applied, paused) = unsafe { ((*m).volume, (*m).paused) };
        let action = policy::volume(applied, paused, volume);
        unsafe { transport(m, action) };
        // SAFETY: pause/resume preserve the handle and exclusive ownership.
        unsafe { (*m).volume = volume };
    }
    // SAFETY: dispatch last; advance may consume the open handle.
    unsafe { (*(*m).driver).advance.unwrap()(handle) };
}

/// # Safety
/// The client must have stopped previous playback and own the registered
/// list. `filename` must remain a readable C string during all open calls.
pub(super) unsafe fn open_midi(filename: Text) -> bool {
    // SAFETY: only this thread changes registration or playback.
    let mut driver = unsafe { DRIVERS };
    while !driver.is_null() {
        // SAFETY: each non-null list node stays registered through shutdown.
        if unsafe { (*driver).available } != 0 {
            // SAFETY: an available node implements open; it borrows the path.
            let handle = unsafe { (*driver).open.unwrap()(filename) };
            // SAFETY: the previous slot was closed, and open has returned.
            unsafe { MIDI_HANDLE.handle = handle };
            if !handle.is_null() {
                // SAFETY: the slot now contains this driver's fresh handle.
                unsafe { BGM_MidiOpened(&raw mut MIDI_HANDLE, driver) };
                return true;
            }
        }
        // SAFETY: a failed open does not invalidate the registration list.
        driver = unsafe { (*driver).next };
    }
    false
}
pub(super) const CLOSE: i32 = 0;
pub(super) const PAUSE: i32 = 1;
pub(super) const RESUME: i32 = 2;

/// # Safety
/// Called by the client owning MIDI_HANDLE, outside driver callbacks.
pub(super) unsafe fn control_midi(command: i32) {
    // SAFETY: only the client and synchronous driver calls modify the slot.
    if !unsafe { MIDI_HANDLE.handle }.is_null() {
        if command == CLOSE {
            // SAFETY: a non-null slot belongs to this registered driver.
            unsafe { (*MIDI_HANDLE.driver).close.unwrap()(&raw mut MIDI_HANDLE.handle) };
            // SAFETY: close has returned ownership of the now-empty slot.
            unsafe {
                MIDI_HANDLE.handle = ptr::null_mut();
                MIDI_HANDLE.driver = ptr::null_mut();
            }
        } else {
            // SAFETY: the non-null slot is initialized and exclusively owned.
            unsafe { BGM_MidiPause(&raw mut MIDI_HANDLE, (command == PAUSE) as i32) };
        }
    }
}

/// # Safety
/// The client must own the MIDI state and have no driver call in flight.
pub(super) unsafe fn advance_midi() {
    // SAFETY: only this thread advances the slot; a driver may already have
    // cleared it on a previous advance.
    if !unsafe { MIDI_HANDLE.handle }.is_null() {
        // SAFETY: the non-null slot still belongs to its open driver.
        unsafe { BGM_UpdateMidi(&raw mut MIDI_HANDLE) };
    }
}

/// # Safety
/// Initialize on the client thread with no open driver handle.
pub(super) unsafe fn reset_midi() {
    // SAFETY: initialization has exclusive access and no handle to release.
    unsafe { MIDI_HANDLE = CLOSED };
}
