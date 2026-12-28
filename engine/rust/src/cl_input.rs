// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II movement input from hexen2/cl_input.c.
// Reliable command queue from hexen2/cl_main.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::msg_io::{MSG_WriteByte, MSG_WriteFloat, MSG_WriteShort};
use crate::server_client_h2::{is_js19, write_angle, UserCommand};
use crate::sizebuf::{SizeBufC, SZ_Init};
use core::mem::MaybeUninit;

#[cfg(feature = "platform_input")]
use crate::cl_buttons::{CL_GetButtonBits, CL_GetImpulse};
#[cfg(not(feature = "platform_input"))]
extern "C" {
    fn CL_GetButtonBits(edges: *mut i32) -> i32;
    fn CL_GetImpulse() -> i32;
}

extern "C" {
    static CL_MoveFields: Fields;
    static cl_protocol: i32;
    fn NET_SendUnreliableMessage(socket: *mut u8, data: *mut SizeBufC) -> i32;
    fn NET_CanSendMessage(socket: *mut u8) -> i32;
    fn NET_SendMessage(socket: *mut u8, data: *mut SizeBufC) -> i32;
}

// The renderer owns the surrounding client_state_t. All fields here are
// permanent slots, including the socket slot (not the socket itself).
#[repr(C)]
struct Fields {
    messages: *mut i32,
    playback: *const i32,
    socket: *const *mut u8,
    reference: *const u8,
    sequence: *const u8,
    timestamp: *const f64,
    angles: *const [f32; 3],
    command: *mut UserCommand,
    reliable: *mut SizeBufC,
}

// A demo and the first two samples of a new level consume the input, but
// must not send it. Defer packet construction until we know it will go out.
#[no_mangle]
pub unsafe extern "C" fn CL_SendMove(cmd: *const UserCommand) -> i32 {
    let f = &CL_MoveFields;
    core::ptr::copy(cmd, f.command, 1);
    let buttons = CL_GetButtonBits(core::ptr::null_mut());
    let impulse = CL_GetImpulse();
    if *f.playback != 0 { return 0; }
    *f.messages = (*f.messages).wrapping_add(1);
    if *f.messages <= 2 { return 0; }

    // clc_frame and clc_move share one datagram. Both dialects fit in 29
    // bytes: 8 header, up to 12 angles, 6 motion and 3 input bytes.
    const MAX_MOVE: usize = 29;
    let mut data = MaybeUninit::<[u8; MAX_MOVE]>::uninit();
    let mut buf = MaybeUninit::<SizeBufC>::uninit();
    let msg = buf.as_mut_ptr();
    SZ_Init(msg, data.as_mut_ptr().cast(), MAX_MOVE as i32);
    MSG_WriteByte(msg, 6); // clc_frame
    MSG_WriteByte(msg, (*f.reference).into());
    MSG_WriteByte(msg, (*f.sequence).into());
    MSG_WriteByte(msg, 3); // clc_move
    MSG_WriteFloat(msg, *f.timestamp as f32);
    let js = is_js19(cl_protocol);
    for angle in *f.angles { write_angle(msg, angle, js); }
    MSG_WriteShort(msg, (*cmd).forward as i32);
    MSG_WriteShort(msg, (*cmd).side as i32);
    MSG_WriteShort(msg, (*cmd).up as i32);
    MSG_WriteByte(msg, buttons);
    MSG_WriteByte(msg, impulse);
    MSG_WriteByte(msg, (*cmd).lightlevel.into());
    NET_SendUnreliableMessage(*f.socket, msg)
}

// Keep a blocked queue intact. Report failures to the C caller so the host
// can abort without unwinding through this frame.
#[no_mangle]
pub unsafe extern "C" fn CL_FlushReliable() -> i32 {
    let f = &CL_MoveFields;
    let msg = f.reliable;
    if *f.playback == 0 {
        if (*msg).cursize == 0 { return 1; }
        if NET_CanSendMessage(*f.socket) == 0 { return 0; }
        if NET_SendMessage(*f.socket, msg) == -1 { return -1; }
    }
    crate::sizebuf::SZ_Clear(msg);
    1
}
