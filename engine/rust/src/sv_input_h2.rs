// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II sv_user.c: server-side client input and command dispatch.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;
use crate::msg_io::{
    msg_badread, msg_readcount, MSG_BeginReading, MSG_ReadAngle, MSG_ReadByte, MSG_ReadChar,
    MSG_ReadFloat, MSG_ReadShort, MSG_ReadString,
};
use crate::sizebuf::SizeBufC;
use crate::sv_buttons::Buttons;
use crate::vm_callback::VmResult;
use core::ffi::{c_char, c_int, c_uint, CStr};

use crate::server_client_h2::{host_client, is_js19, sv, sv_protocol, sv_protocol_userset, svs, PROTOCOL_RAVEN_112};

use crate::player_h2::{cl_rollangle, cl_rollspeed, sv_player};

const FL2_CROUCHED: c_int = 4096;

#[cfg(feature = "cvar")]
use crate::cvar::Cvar_RegisterVariable;
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_RegisterVariable(variable: *mut CvarC);
}
#[cfg(feature = "net_dispatch_h2")]
use crate::net_dispatch_h2::NET_GetMessage;
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
    fn NET_GetMessage(socket: *mut u8) -> c_int;
}
#[cfg(feature = "sv_user_h2")]
use crate::sv_user_h2::SV_ClientThink;
#[cfg(not(feature = "sv_user_h2"))]
extern "C" {
    fn SV_ClientThink();
}

crate::vm_import!(feature = "cmd", cmd::execute_string,
    Cmd_ExecuteString, Cmd_TryExecuteString, (text: *const c_char, src: c_int));

crate::vm_import!(all(feature = "sv_main_init", not(feature = "sv_main_hw")),
    host_shutdown::drop_client, SV_DropClient, SV_TryDropClient, (crash: c_int));

extern "C" {
    static mut net_message: SizeBufC;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    #[cfg(not(all(feature = "engine_storage", feature = "sv_main_connect")))]
    fn SV_ClientPrintf(flags: c_uint, fmt: *const c_char, ...);
    fn COM_CheckParm(parm: *const c_char) -> c_int;
    #[cfg(not(feature = "h2ded_target"))]
    static mut isDedicated: c_int;
    #[cfg(not(feature = "h2ded_target"))]
    fn Key_GetDest() -> c_int;
}

const CLC_NOP: u8 = 1;
const CLC_DISCONNECT: u8 = 2;
const CLC_MOVE: u8 = 3;
const CLC_STRINGCMD: u8 = 4;
const CLC_INV_SELECT: u8 = 5;
const CLC_FRAME: u8 = 6;
const PRINT_NORMAL: c_uint = 0;
const PRINT_TERMONLY: c_uint = 1;
const PRINT_DEVEL: c_uint = 2;
const SRC_CLIENT: c_int = 0;

// These are ASCII case-insensitive prefixes, not whole command tokens.
const CLIENT_COMMANDS: &[&[u8]] = &[
    b"status", b"god", b"notarget", b"fly", b"name", b"playerclass", b"noclip", b"setpos",
    b"say", b"say_team", b"tell", b"color", b"kill", b"pause", b"spawn", b"begin", b"prespawn",
    b"kick", b"ping", b"give", b"ban",
];

#[forbid(unsafe_code)]
fn allowed(text: &[u8]) -> bool {
    CLIENT_COMMANDS.iter().any(|prefix| {
        text.get(..prefix.len())
            .is_some_and(|start| start.eq_ignore_ascii_case(prefix))
    })
}

// The first clc_move opcode has already been read. A Raven peer can append
// nine bytes of real commands, so packet length alone can't select the dialect.
#[forbid(unsafe_code)]
fn valid_move_stream(mut bytes: &[u8], js: bool) -> bool {
    let move_bytes = 4 + if js { 12 } else { 3 } + 3 * 2 + 3;
    let mut skip = move_bytes;
    loop {
        let Some(tail) = bytes.get(skip..) else { return false };
        let Some((&cmd, payload)) = tail.split_first() else { return true };
        bytes = payload;
        skip = match cmd {
            CLC_NOP | CLC_DISCONNECT => 0,
            CLC_MOVE => move_bytes,
            CLC_INV_SELECT => 1,
            CLC_FRAME => 2,
            CLC_STRINGCMD => match bytes.iter().position(|&b| b == 0) {
                Some(end) => end + 1,
                None => return false,
            },
            _ => return false,
        };
    }
}

#[forbid(unsafe_code)]
fn js_angle(angle: f32) -> Option<f32> {
    // H2_ReadAngle: keep non-finite values and out-of-range fixed-point
    // conversions away from anglemod.
    if !angle.is_finite() {
        None
    } else if angle.abs() > 360.0 * 32767.0 {
        Some(angle % 360.0)
    } else {
        Some(angle)
    }
}

/// # Safety
/// The server thread owns the MSG reader, with a live packet selected.
unsafe fn read_angle(js: bool) -> f32 {
    if !js {
        // SAFETY: read a Raven angle from the selected packet.
        return unsafe { MSG_ReadAngle() };
    }
    // SAFETY: same reader, but this peer sends a float for each angle.
    if let Some(angle) = js_angle(unsafe { MSG_ReadFloat() }) {
        angle
    } else {
        // SAFETY: only this reader updates the bad-read flag.
        unsafe { msg_badread = 1 };
        0.0
    }
}

/// # Safety
/// The server thread owns the packet reader and a live host client with
/// a writable player edict. MSG scalar reads do not reenter the server.
unsafe fn read_client_move(js: bool) {
    // SAFETY: consume all three angles even after a failed read.
    let timestamp = unsafe { MSG_ReadFloat() };
    let angles = unsafe { [read_angle(js), read_angle(js), read_angle(js)] };
    if unsafe { msg_badread != 0 } {
        return;
    }
    // SAFETY: the selected client owns the ping ring and command. Keep
    // partial writes on truncated packets, exactly as the MSG reader does.
    let player = unsafe { (*host_client).edict };
    unsafe {
        let slot = (*host_client).num_pings as usize % 16;
        (*host_client).ping_times[slot] = (sv.time - timestamp as f64) as f32;
        (*host_client).num_pings = (*host_client).num_pings.wrapping_add(1);
        (*player).v.v_angle = angles;
        (*host_client).cmd.forward = MSG_ReadShort() as f32;
        (*host_client).cmd.side = MSG_ReadShort() as f32;
        (*host_client).cmd.up = MSG_ReadShort() as f32;
    }

    // SAFETY: the same packet and writable player are still selected.
    let buttons = unsafe { Buttons(MSG_ReadByte()) };
    unsafe {
        (*player).v.button0 = buttons.attack();
        (*player).v.button2 = buttons.jump();
        (*player).v.flags2 = buttons.flags2((*player).v.flags2 as c_int, FL2_CROUCHED, false);
    }
    let impulse = unsafe { MSG_ReadByte() };
    if impulse != 0 {
        // SAFETY: the player's impulse is overwritten only by a nonzero byte.
        unsafe { (*player).v.impulse = impulse as f32 };
    }
    // SAFETY: the last byte belongs to the same movement record.
    unsafe { (*player).v.light_level = MSG_ReadByte() as f32 };
}

/// # Safety
/// The current client has a terminated name. The MSG cursor follows a
/// successfully read move opcode in the live, contiguous net_message.
unsafe fn check_move_stream(js: bool) -> bool {
    // SAFETY: the successful opcode read puts start in 1..=cursize. The
    // packet contains that many initialized bytes and is stable for the
    // scan. End its borrow before calling either diagnostic hook.
    let valid = unsafe {
        let start = msg_readcount as usize;
        let len = net_message.cursize as usize - start;
        valid_move_stream(core::slice::from_raw_parts(net_message.data.add(start), len), js)
    };
    if valid {
        return true;
    }
    let reason = if js {
        c"Invalid jsHexen2 protocol 19 move. Expected float angles.\n"
    } else {
        c"Invalid Raven protocol 19 move. jsHexen2 float angles are incompatible; use -jsprotocol19 on both ends.\n"
    };
    // SAFETY: both %s arguments are terminated; pass raw pointers only.
    unsafe {
        CON_Printf(PRINT_NORMAL, c"%s: %s".as_ptr(), (*host_client).name.as_ptr(), reason.as_ptr());
    }
    // SAFETY: the literal remains valid for either synchronous print path.
    #[cfg(all(feature = "engine_storage", feature = "sv_main_connect"))]
    unsafe { crate::sv_main_connect::Host_PrintClient(reason.as_ptr()) };
    #[cfg(not(all(feature = "engine_storage", feature = "sv_main_connect")))]
    unsafe { SV_ClientPrintf(0, c"%s".as_ptr(), reason.as_ptr()) };
    false
}

/// # Safety
/// Run on the server thread with exclusive use of network/MSG state.
/// The active host client has a valid socket, name and player. Callbacks
/// may deactivate the slot but must leave host_client readable on return.
unsafe fn read_client_message() -> VmResult<bool> {
    loop {
        // SAFETY: the active client owns this socket. No client reference
        // spans receive, command dispatch or diagnostics.
        match unsafe { NET_GetMessage((*host_client).netconnection.cast()) } {
            -1 => {
                // SAFETY: literal format without arguments.
                unsafe { CON_Printf(PRINT_TERMONLY, c"SV_ReadClientMessage: NET_GetMessage failed\n".as_ptr()) };
                return Ok(false);
            }
            0 => return Ok(true),
            // SAFETY: receive populated net_message for the engine reader.
            _ => unsafe { MSG_BeginReading() },
        }
        // SAFETY: sample the server's current dialect once per packet.
        let mut check_moves = unsafe { sv_protocol == PROTOCOL_RAVEN_112 };
        loop {
            // SAFETY: reload the client and reader state after each command.
            if unsafe { (*host_client).active == 0 } {
                return Ok(false);
            }
            if unsafe { msg_badread != 0 } {
                // SAFETY: literal format without arguments.
                unsafe { CON_Printf(PRINT_TERMONLY, c"SV_ReadClientMessage: badread\n".as_ptr()) };
                return Ok(false);
            }
            // SAFETY: MSG owns the active packet and handles end of input.
            let cmd = unsafe { MSG_ReadChar() };
            if cmd == -1 {
                break; // end of message (also a literal 0xff)
            }
            match cmd as u8 {
                CLC_NOP => (),
                CLC_DISCONNECT => return Ok(false),
                CLC_STRINGCMD => {
                    // SAFETY: MSG_ReadString returns terminated scratch
                    // storage. Drop its borrow before reentrant dispatch.
                    let text = unsafe { MSG_ReadString() };
                    if allowed(unsafe { CStr::from_ptr(text) }.to_bytes()) {
                        // SAFETY: the command processor consumes text
                        // synchronously, with the host client selected.
                        unsafe { execute_string(text, SRC_CLIENT)?; }
                    } else {
                        // SAFETY: two terminated strings for two %s slots.
                        unsafe {
                            CON_Printf(PRINT_DEVEL, c"%s tried to %s\n".as_ptr(), (*host_client).name.as_ptr(), text);
                        }
                    }
                }
                CLC_MOVE => {
                    // SAFETY: the protocol is live and we just consumed
                    // the move opcode in this packet.
                    let js = unsafe { is_js19(sv_protocol) };
                    if check_moves && !unsafe { check_move_stream(js) } {
                        return Ok(false);
                    }
                    check_moves = false;
                    // SAFETY: the successful scan does not advance MSG.
                    unsafe { read_client_move(js) };
                }
                // SAFETY: the active client owns its edict and frame
                // fields. Byte reads advance the same packet cursor.
                CLC_INV_SELECT => unsafe {
                    (*(*host_client).edict).v.inventory = MSG_ReadByte() as f32;
                },
                CLC_FRAME => unsafe {
                    (*host_client).last_frame = MSG_ReadByte() as u8;
                    (*host_client).last_sequence = MSG_ReadByte() as u8;
                }
                _ => {
                    // SAFETY: literal format without arguments.
                    unsafe { CON_Printf(PRINT_TERMONLY, c"SV_ReadClientMessage: unknown command char\n".as_ptr()) };
                    return Ok(false);
                }
            }
        }
    }
}

/// # Safety
/// The server thread owns svs.clients[0..maxclients], the host globals and
/// the packet reader. Active slots satisfy read_client_message's contract;
/// callbacks preserve the client array and current slot on normal return.
pub(crate) unsafe fn run_clients() -> VmResult<()> {
    // SAFETY: select the beginning of the live client array.
    unsafe { host_client = svs.clients };
    let mut i = 0;
    // SAFETY: the slot is in bounds while i < maxclients. Reload the
    // globals each time, rather than borrowing clients across callbacks.
    while i < unsafe { svs.maxclients } {
        if unsafe { (*host_client).active != 0 } {
            // SAFETY: install this active client's player before dispatch.
            unsafe { sv_player = (*host_client).edict };
            if !unsafe { read_client_message()? } {
                // SAFETY: the selected slot is still live, even on disconnect.
                unsafe { drop_client(0)?; }
            } else if unsafe { (*host_client).spawned == 0 } {
                // SAFETY: the slot owns this command; all fields admit zero.
                unsafe { (&raw mut (*host_client).cmd).write_bytes(0, 1) };
            } else if unsafe { sv.paused == 0 } {
                // SAFETY: read client key state only on a non-dedicated
                // build, and only for a single-client host.
                #[cfg(not(feature = "h2ded_target"))]
                let play = unsafe { svs.maxclients > 1 || Key_GetDest() == 0 }; // key_game
                #[cfg(feature = "h2ded_target")]
                let play = true;
                if play {
                    // SAFETY: a spawned client and its player are installed.
                    unsafe { SV_ClientThink() };
                }
            }
        }
        // SAFETY: advance from the current slot to at most one past the end.
        unsafe { host_client = host_client.add(1) };
        i += 1;
    }
    Ok(())
}

#[cfg(not(feature = "engine_storage"))]
crate::vm_export!(SV_RunClients, SV_TryRunClients, run_clients());

/// # Safety
/// Call during serialized server initialization with command-line storage
/// installed and dedicated roll cvars ready for first registration.
#[no_mangle]
pub unsafe extern "C" fn SV_UserInit() {
    // SV_Init processes an explicit -protocol after this default.
    // SAFETY: the command-line scanner accepts this static C string.
    let js = unsafe { COM_CheckParm(c"-jsprotocol19".as_ptr()) != 0 };
    // SAFETY: the server owns these settings during initialization.
    unsafe { svs.js_protocol19 = js as c_int };
    if js {
        // SAFETY: publish the matched protocol and explicit-selection flag.
        unsafe {
            sv_protocol = PROTOCOL_RAVEN_112;
            sv_protocol_userset = 1;
        }
    }
    // SAFETY: the host mode is set before server initialization.
    #[cfg(not(feature = "h2ded_target"))]
    if unsafe { isDedicated == 0 } {
        return;
    }
    // SAFETY: the dedicated host registers each process-lifetime cvar once.
    unsafe {
        Cvar_RegisterVariable(&raw mut cl_rollspeed);
        Cvar_RegisterVariable(&raw mut cl_rollangle);
    }
}
