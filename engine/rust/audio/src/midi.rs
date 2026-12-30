// SPDX-License-Identifier: GPL-2.0-or-later
// MIDI driver interface from engine/h2shared/midi_drv.h and q_sound.h.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use engine_rs::cvar::CvarC;
use std::ffi::{c_char, c_void};

pub(super) type Handle = *mut *mut c_void;

#[repr(C)]
pub(super) struct MidiDriver {
    pub available: i32,
    pub desc: *const c_char,
    pub initialize: unsafe extern "C" fn() -> i32,
    pub shutdown: unsafe extern "C" fn(),
    pub open: unsafe extern "C" fn(*const c_char) -> *mut c_void,
    pub advance: unsafe extern "C" fn(Handle),
    pub rewind: unsafe extern "C" fn(Handle),
    pub close: unsafe extern "C" fn(Handle),
    pub pause: unsafe extern "C" fn(Handle),
    pub resume: unsafe extern "C" fn(Handle),
    pub set_volume: unsafe extern "C" fn(Handle, f32),
    pub next: *mut MidiDriver,
}

extern "C" {
    pub(super) fn BGM_RegisterMidiDRV(driver: *mut c_void);
    pub(super) static mut bgmloop: i32;
    static mut bgmvolume: CvarC;
    static mut midi_volume: CvarC;
}

// S_MidiVolume: negative means linked to Music Volume; explicit levels are
// percentages, not a second gain to apply on top of Music Volume.
#[forbid(unsafe_code)]
fn level(percent: f32, linked: impl FnOnce() -> f32) -> f32 {
    let level = if percent < 0.0 { linked() } else { percent / 100.0 };
    level.clamp(0.0, 1.0)
}

/// # Safety
/// Read on the host thread after sound cvar initialization, with no
/// concurrent updates to the MIDI or background music volume.
pub(super) unsafe fn volume() -> f32 {
    // SAFETY: the host serializes these cvar reads with all setters.
    let percent = unsafe { midi_volume.value };
    level(percent, || {
        // SAFETY: the same host-thread exclusion holds for the linked level.
        unsafe { bgmvolume.value }
    })
}
