// SPDX-License-Identifier: GPL-2.0-or-later
// Server effect slots from Hexen II and HexenWorld's sv_effect.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;

// sv_effect_pool.inc checks the shared prefix and the byte index range.
#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Table {
    base: *mut u8,
    stride: usize,
}

extern "C" {
    static SvEffectPool: Table;
}

// Never retain a reference to an effect: packet writes can reenter the server.
#[derive(Clone, Copy)]
pub(crate) struct Effect(*mut u8);

impl Table {
    pub(crate) const CAPACITY: c_int = crate::shared_consts::MAX_EFFECTS as c_int;

    /// # Safety
    /// The server thread serializes access to the initialized, writable
    /// effect array throughout use of this handle and its slots.
    pub(crate) unsafe fn new() -> Self {
        // SAFETY: the constant descriptor addresses the server's fixed array.
        unsafe { SvEffectPool }
    }

    /// # Safety
    /// idx must be in 0..CAPACITY.
    pub(crate) unsafe fn slot(self, idx: c_int) -> Effect {
        // SAFETY: one complete native EffectT at the checked index.
        Effect(unsafe { self.base.add(idx as usize * self.stride) })
    }

    pub(crate) fn get(self, idx: c_int) -> Option<Effect> {
        if !(0..Self::CAPACITY).contains(&idx) {
            return None;
        }
        // SAFETY: both bounds checked, including -1 from a short message.
        Some(unsafe { self.slot(idx) })
    }
}

impl Effect {
    pub(crate) fn kind_ptr(self) -> *mut c_int {
        self.0.cast()
    }

    pub(crate) fn kind(self) -> c_int {
        // SAFETY: every slot begins with an initialized, aligned type word.
        unsafe { *self.kind_ptr() }
    }

    #[cfg(any(feature = "pr_exec_live", feature = "sv_effect_h2", feature = "sv_effect_hw"))]
    pub(crate) fn set_kind(self, kind: c_int) {
        // SAFETY: only the server thread writes the selected slot.
        unsafe { *self.kind_ptr() = kind };
    }
}

#[cfg(any(feature = "sv_effect_h2", feature = "sv_effect_hw"))]
impl Table {
    pub(crate) fn clear(self) {
        // SAFETY: the descriptor covers exactly the checked native array.
        unsafe { core::ptr::write_bytes(self.base, 0, Self::CAPACITY as usize * self.stride) }
    }

    pub(crate) fn iter(self) -> impl Iterator<Item = (c_int, Effect)> {
        // SAFETY: the range enumerates exactly the target table.
        (0..Self::CAPACITY).map(move |idx| (idx, unsafe { self.slot(idx) }))
    }

    /// Expired slots still count until reused. Read each type after prior sends.
    pub(crate) fn occupied(self) -> impl Iterator<Item = (c_int, Effect, c_int)> {
        self.iter().filter_map(|(idx, e)| {
            let kind = e.kind();
            (kind != 0).then_some((idx, e, kind))
        })
    }
}

#[cfg(any(feature = "sv_effect_h2", feature = "sv_effect_hw"))]
impl Effect {
    pub(crate) fn base(self) -> *mut u8 {
        self.0
    }

    pub(crate) fn clear(self) {
        // SAFETY: slot() covers one complete EffectT, including the union.
        unsafe { core::ptr::write_bytes(self.0, 0, SvEffectPool.stride) }
    }
}
