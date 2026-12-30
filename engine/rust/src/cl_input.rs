// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II movement input from hexen2/cl_input.c.
// Reliable command queue from hexen2/cl_main.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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
// SAFETY: each address projects a permanent client field without reading it.
// The casts address the first time sample and the opaque socket pointer slot.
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

mod policy {
    #![forbid(unsafe_code)]

    // Input is consumed even when playback or a new level suppresses the move.
    pub(super) fn transmit(playback: bool, messages: &mut i32) -> bool {
        if playback { return false; }
        *messages = messages.wrapping_add(1);
        *messages > 2
    }
}

/// # Safety
/// `f` must describe live engine-thread client storage and the current
/// transport. `cmd` is a private completed sample, separate from that storage.
unsafe fn send_move(f: &Fields, cmd: &UserCommand) -> i32 {
    // SAFETY: mirror the stack sample in cl.cmd before sampling any buttons.
    unsafe { core::ptr::copy_nonoverlapping(cmd, f.command, 1) };
    // SAFETY: engine-thread sample; H2 needs no separate press-edge output.
    let buttons = unsafe { CL_GetButtonBits(core::ptr::null_mut()) };
    let impulse = unsafe { CL_GetImpulse() };
    // SAFETY: the two fields are disjoint and the counter borrow ends here.
    if !policy::transmit(unsafe { *f.playback != 0 }, unsafe { &mut *f.messages }) { return 0; }

    // clc_frame and clc_move share one datagram. Both dialects fit in 29
    // bytes: 8 header, up to 12 angles, 6 motion and 3 input bytes.
    const MAX_MOVE: usize = 29;
    let mut data = MaybeUninit::<[u8; MAX_MOVE]>::uninit();
    let mut buf = MaybeUninit::<SizeBufC>::uninit();
    let msg = buf.as_mut_ptr();
    // SAFETY: the descriptor and 29-byte backing store are disjoint and
    // live through the synchronous send. Each writer advances the same cursor.
    unsafe {
        SZ_Init(msg, data.as_mut_ptr().cast(), MAX_MOVE as i32);
        MSG_WriteByte(msg, 6); // clc_frame
        MSG_WriteByte(msg, (*f.reference).into());
        MSG_WriteByte(msg, (*f.sequence).into());
        MSG_WriteByte(msg, 3); // clc_move
        MSG_WriteFloat(msg, *f.timestamp as f32);
    }
    // SAFETY: protocol and view fields belong to this engine tick.
    let js = unsafe { is_js19(cl_protocol) };
    for angle in unsafe { *f.angles } {
        // SAFETY: at most four bytes per component in the reserved angle area.
        unsafe { write_angle(msg, angle, js) };
    }
    // SAFETY: the final three shorts and three bytes fit in either dialect.
    unsafe {
        MSG_WriteShort(msg, cmd.forward as i32);
        MSG_WriteShort(msg, cmd.side as i32);
        MSG_WriteShort(msg, cmd.up as i32);
        MSG_WriteByte(msg, buttons);
        MSG_WriteByte(msg, impulse);
        MSG_WriteByte(msg, cmd.lightlevel.into());
    }
    // SAFETY: fetch the current socket; transport does not retain the datagram.
    unsafe { NET_SendUnreliableMessage(*f.socket, msg) }
}

/// A blocked queue stays intact until the next tick.
///
/// # Safety
/// `f` must provide the engine thread's initialized reliable queue and a
/// live socket slot when a non-playback message is pending.
unsafe fn flush_reliable(f: &Fields) -> i32 {
    let msg = f.reliable;
    // SAFETY: inspect the initialized fields before invoking the transport.
    if unsafe { *f.playback == 0 } {
        if unsafe { (*msg).cursize } == 0 { return 1; }
        // SAFETY: no queue or socket borrow survives either transport call.
        // Reload the slot because the readiness callback can replace it.
        if unsafe { NET_CanSendMessage(*f.socket) } == 0 { return 0; }
        if unsafe { NET_SendMessage(*f.socket, msg) } == -1 { return -1; }
    }
    // SAFETY: the persistent queue is exclusive again after the send.
    unsafe { crate::sizebuf::SZ_Clear(msg) };
    1
}

/// Both local and remote physics ticks enter here. A HexenWorld handshake
/// owns the tick even before signon; never fall through to the H2 socket.
///
/// # Safety
/// Run on the engine thread with client, input and transport initialized.
/// Field addresses must remain valid across callbacks, and a signed-on
/// CL_BuildMove must initialize its entire output without retaining it.
#[no_mangle]
pub unsafe extern "C" fn CL_SendCmd() -> i32 {
    #[cfg(feature = "engine_storage")]
    let f = &CL_MoveFields;
    // SAFETY: the standalone engine supplies the same immutable field table.
    #[cfg(not(feature = "engine_storage"))]
    let f = unsafe { &CL_MoveFields };
    let mut storage = MaybeUninit::<UserCommand>::uninit();
    let cmd = storage.as_mut_ptr();
    // SAFETY: the network subsystem owns the HW status and signon slot.
    #[cfg(feature = "cl_entities_hw")]
    if unsafe { HWCL_Active() } != 0 {
        if unsafe { *f.signon } != 4 { return 0; }
        // SAFETY: signed on; cmd points to a private writable stack record.
        unsafe { CL_BuildMove(cmd) };
        // Prediction and transmission share one destructive sample.
        let mut edges = 0;
        // SAFETY: both destructive reads run on the input thread with a
        // private edge output; neither retains the sample.
        let buttons = unsafe { CL_GetButtonBits(&mut edges) };
        let impulse = unsafe { CL_GetImpulse() };
        // SAFETY: the signed-on builder initialized cmd for this synchronous call.
        return unsafe { Host_TryHWMove(cmd, buttons, edges, impulse) };
    }
    // SAFETY: connection and signon are engine-thread client fields.
    if unsafe { *f.state } != 2 { return 0; }
    if unsafe { *f.signon } == 4 {
        // SAFETY: the signed-on builder initializes the private stack sample.
        unsafe { CL_BuildMove(cmd) };
        // SAFETY: the sample is initialized and separate from the field table.
        if unsafe { send_move(f, storage.assume_init_ref()) } == -1 {
            // SAFETY: static format and no client borrow across callbacks.
            unsafe { CON_Printf(PRINT_NORMAL, c"CL_SendMove: lost server connection\n".as_ptr()) };
            // SAFETY: disconnect through the engine's checked callback boundary.
            #[cfg(feature = "engine_storage")]
            if unsafe { crate::host_client_commands::disconnect() }.is_err() { return 1; }
            #[cfg(not(feature = "engine_storage"))]
            if unsafe { crate::vm_callback::invoke(CL_Disconnect) }.is_err() { return 1; }
        }
    }
    // SAFETY: queue storage persists across disconnects; use current contents.
    match unsafe { flush_reliable(f) } {
        // SAFETY: both diagnostics use static C strings on the engine thread.
        0 => unsafe { CON_Printf(PRINT_DEVEL, c"CL_SendCmd: can't send\n".as_ptr()) },
        -1 => return unsafe { crate::vm_callback::host_error(c"CL_SendCmd: lost server connection".as_ptr()) }.is_err() as i32,
        _ => (),
    }
    0
}
