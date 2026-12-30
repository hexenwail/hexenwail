// SPDX-License-Identifier: GPL-2.0-or-later
// One-shot client updates from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::msg_io::MSG_WriteByte;
use crate::sizebuf::SizeBufC;
use crate::sv_center::center_axis;

/// Consume the request after all three writes, even if the datagram is lost.
/// The host selects its angle codec only when it has a pending request.
pub(crate) unsafe fn write_setangle(
    msg: *mut SizeBufC,
    opcode: i32,
    fixangle: *mut f32,
    angles: *const [f32; 3],
    write_angle: impl Fn(f32),
) {
    MSG_WriteByte(msg, opcode);
    for i in 0..3 {
        write_angle((*angles)[i]);
    }
    *fixangle = 0.0;
}

/// Resolve the host-specific inflictor only on a hit. Keep each write
/// separate: an allowed overflow can restart the buffer mid-record.
pub(crate) unsafe fn write_damage(
    msg: *mut SizeBufC,
    opcode: i32,
    save: *mut f32,
    take: *mut f32,
    inflictor: impl FnOnce() -> (*const [f32; 3], *const [f32; 3], *const [f32; 3]),
) {
    use crate::c_cast::cvt_c;
    use crate::msg_io::MSG_WriteCoord;

    if *take == 0.0 && *save == 0.0 {
        return;
    }
    let (origin, mins, maxs) = inflictor();
    MSG_WriteByte(msg, opcode);
    MSG_WriteByte(msg, cvt_c(*save));
    MSG_WriteByte(msg, cvt_c(*take));
    for i in 0..3 {
        MSG_WriteCoord(msg, center_axis((*origin)[i], (*mins)[i], (*maxs)[i]));
    }
    *take = 0.0;
    *save = 0.0;
}
