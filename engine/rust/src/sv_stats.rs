// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::msg_io::{MSG_WriteByte, MSG_WriteLong};
use crate::sizebuf::SizeBufC;

/// Both hosts advance the cache before writing. H2 forces a complete HUD
/// on signon, even when a previous occupant of the slot had identical stats.
#[cfg(any(feature = "sv_quakestats", feature = "sv_send_hw"))]
#[must_use]
pub(crate) fn update(known: &mut i32, value: i32, force: bool) -> bool {
    if !force && *known == value {
        return false;
    }
    *known = value;
    true
}

/// HW signon resolves host_client for each write; both signon paths read
/// the VM global only after the opcode and index are on the stream.
pub(crate) unsafe fn write_long(
    out: impl Fn() -> *mut SizeBufC,
    opcode: i32,
    index: i32,
    value: impl FnOnce() -> i32,
) {
    MSG_WriteByte(out(), opcode);
    MSG_WriteByte(out(), index);
    MSG_WriteLong(out(), value());
}
