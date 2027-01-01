// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::msg_io::MSG_WriteByte;
use crate::sizebuf::SizeBufC;

#[cfg(any(feature = "sv_quakestats", feature = "sv_send_hw"))]
mod cache {
    #![forbid(unsafe_code)]

    /// Both hosts advance the cache before writing. H2 forces a complete HUD
    /// on signon, even if a previous occupant of the slot had identical stats.
    #[must_use]
    pub(crate) fn update(known: &mut i32, value: i32, force: bool) -> bool {
        if !force && *known == value {
            return false;
        }
        *known = value;
        true
    }
}
#[cfg(any(feature = "sv_quakestats", feature = "sv_send_hw"))]
pub(crate) use cache::update;

/// Write the opcode and first byte (usually a player slot or stat index).
/// Overflow can run host code: resolve each destination on its turn and
/// sample the first field only after the opcode write.
///
/// # Safety
/// Each `out` result must stay writable through its field's lookup and
/// write. Neither callback may hold host borrows across a message write.
pub(crate) unsafe fn write_prefix(
    out: impl Fn() -> *mut SizeBufC,
    opcode: i32,
    first: impl FnOnce() -> i32,
) {
    // SAFETY: the caller supplies each live message independently.
    unsafe {
        MSG_WriteByte(out(), opcode);
        MSG_WriteByte(out(), first());
    }
}

/// HW signon resolves host_client for each write; both signon paths read
/// the VM global only after the opcode and index are on the stream.
///
/// # Safety
/// Each `out` result must be an initialized, writable message until that
/// field is written, including across `value` for the final field.
#[cfg(any(
    feature = "sv_quakestats",
    feature = "sv_send_hw",
    feature = "sv_ucmd_hw",
    feature = "host_spawn_replay",
    all(feature = "engine_storage", feature = "sv_main_init")
))]
pub(crate) unsafe fn write_long(
    out: impl Fn() -> *mut SizeBufC,
    opcode: i32,
    index: i32,
    value: impl FnOnce() -> i32,
) {
    // SAFETY: the caller supplies a live message for each field.
    unsafe { write_prefix(&out, opcode, || index) };
    let msg = out();
    let stat = value();
    // SAFETY: the last message remains writable through the stat lookup.
    unsafe { crate::msg_io::MSG_WriteLong(msg, stat) };
}
