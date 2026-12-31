// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

// Host_PacketError records recoverable exits until C regains control.
#[repr(i32)]
pub(crate) enum Disposition { Drop = 1, Fatal, EndGame }

extern "C" {
    pub(crate) fn Host_PacketError(kind: Disposition, message: *const core::ffi::c_char) -> i32;
}
