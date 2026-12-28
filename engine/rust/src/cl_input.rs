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
use crate::server_client_h2::{PRINT_DEVEL, PRINT_NORMAL};
use core::ffi::c_char;
#[cfg(feature = "platform_input")]
use crate::cl_motion::CL_BuildMove;

#[cfg(feature = "platform_input")]
use crate::cl_buttons::{CL_GetButtonBits, CL_GetImpulse};
#[cfg(not(feature = "platform_input"))]
extern "C" {
    fn CL_GetButtonBits(edges: *mut i32) -> i32;
    fn CL_GetImpulse() -> i32;
    fn CL_BuildMove(cmd: *mut UserCommand);
}

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    static CL_MoveFields: Fields;
    static cl_protocol: i32;
    fn NET_SendUnreliableMessage(socket: *mut u8, data: *mut SizeBufC) -> i32;
    fn NET_CanSendMessage(socket: *mut u8) -> i32;
    fn NET_SendMessage(socket: *mut u8, data: *mut SizeBufC) -> i32;
    #[cfg(not(feature = "engine_storage"))]
    fn CL_Disconnect();
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    #[cfg(feature = "cl_entities_hw")]
    fn HWCL_Active() -> i32;
    #[cfg(feature = "cl_entities_hw")]
    fn Host_TryHWMove(cmd: *const UserCommand, buttons: i32, edges: i32, impulse: i32) -> i32;
}

// Keep the socket slot, not the socket: a reconnect replaces its value.
#[cfg(feature = "engine_storage")]
const CL_MoveFields: Fields = unsafe {
    use crate::{cl_storage::cl, client_static::cls};
    Fields {
        messages: &raw mut cl.move_messages,
        playback: &raw const cls.demoplayback,
        socket: (&raw const cls.netcon).cast(),
        reference: &raw const cl.reference_frame,
        sequence: &raw const cl.current_sequence,
        timestamp: (&raw const cl.msg_time).cast(),
        angles: &raw const cl.view_angles,
        command: &raw mut cl.cmd,
        reliable: &raw mut cls.message,
        state: &raw const cls.state,
        signon: &raw const cls.signon,
    }
};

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
    state: *const i32,
    signon: *const i32,
}

// A demo and the first two samples of a new level consume the input, but
// must not send it. Defer packet construction until we know it will go out.
unsafe fn send_move(cmd: *const UserCommand) -> i32 {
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

// A blocked queue stays intact until the next tick.
unsafe fn flush_reliable() -> i32 {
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

// Both local and remote physics ticks enter here. A HexenWorld handshake
// owns the tick even before signon; never fall through to the H2 socket.
#[no_mangle]
pub unsafe extern "C" fn CL_SendCmd() -> i32 {
    let f = &CL_MoveFields;
    let mut storage = MaybeUninit::<UserCommand>::uninit();
    let cmd = storage.as_mut_ptr();
    #[cfg(feature = "cl_entities_hw")]
    if HWCL_Active() != 0 {
        if *f.signon != 4 { return 0; }
        CL_BuildMove(cmd);
        // Prediction and transmission share one destructive sample.
        let mut edges = 0;
        let buttons = CL_GetButtonBits(&mut edges);
        let impulse = CL_GetImpulse();
        return Host_TryHWMove(cmd, buttons, edges, impulse);
    }
    if *f.state != 2 { return 0; }
    if *f.signon == 4 {
        CL_BuildMove(cmd);
        if send_move(cmd) == -1 {
            CON_Printf(PRINT_NORMAL, c"CL_SendMove: lost server connection\n".as_ptr());
            #[cfg(feature = "engine_storage")]
            if crate::host_client_commands::disconnect().is_err() { return 1; }
            #[cfg(not(feature = "engine_storage"))]
            if crate::vm_callback::invoke(CL_Disconnect).is_err() { return 1; }
        }
    }
    match flush_reliable() {
        0 => CON_Printf(PRINT_DEVEL, c"CL_SendCmd: can't send\n".as_ptr()),
        -1 => return crate::vm_callback::host_error(c"CL_SendCmd: lost server connection".as_ptr()).is_err() as i32,
        _ => (),
    }
    0
}
