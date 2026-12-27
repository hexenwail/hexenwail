// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entity baselines from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;

use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord, MSG_WriteShort};
use crate::sizebuf::SizeBufC;
// Read back the stored fields after the host reserves or flushes signon space.
pub(super) unsafe fn write(
    msg: *mut SizeBufC,
    opcode: c_int,
    number: c_int,
    model: c_int,
    fields: [c_int; 6],
    origin: *const f32,
    angles: *const f32,
    write_angle: impl Fn(f32),
) {
    MSG_WriteByte(msg, opcode);
    MSG_WriteShort(msg, number);
    MSG_WriteShort(msg, model);
    for value in fields {
        MSG_WriteByte(msg, value);
    }
    for i in 0..3 {
        MSG_WriteCoord(msg, *origin.add(i));
        write_angle(*angles.add(i));
    }
}
