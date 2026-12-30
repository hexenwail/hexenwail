// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound and damage origins from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

/// C adds the bounds in float, then the unsuffixed 0.5 promotes the
/// product and origin addition to double. Narrow before wire quantization.
#[inline]
pub(crate) fn center_axis(origin: f32, min: f32, max: f32) -> f32 {
    (origin as f64 + 0.5 * (min + max) as f64) as f32
}

/// Resolve the host-specific inflictor only on a hit. Keep each write
/// separate: an allowed overflow can restart the buffer mid-record.
#[cfg(any(feature = "sv_main_datagram", feature = "sv_send_hw"))]
pub(crate) unsafe fn write_damage(
    msg: *mut crate::sizebuf::SizeBufC,
    opcode: i32,
    save: *mut f32,
    take: *mut f32,
    inflictor: impl FnOnce() -> (*const [f32; 3], *const [f32; 3], *const [f32; 3]),
) {
    use crate::c_cast::cvt_c;
    use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord};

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
