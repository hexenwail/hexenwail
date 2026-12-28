// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II sv_user.c: server-side client input and command dispatch.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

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

fn allowed(text: &[u8]) -> bool {
    CLIENT_COMMANDS.iter().any(|prefix| {
        text.get(..prefix.len())
            .is_some_and(|start| start.eq_ignore_ascii_case(prefix))
    })
}

// The first clc_move opcode has already been read. A Raven peer can append
// nine bytes of real commands, so packet length alone can't select the dialect.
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

unsafe fn read_angle(js: bool) -> f32 {
    if !js {
        return MSG_ReadAngle();
    }
    // H2_ReadAngle: keep non-finite values and out-of-range fixed-point
    // conversions away from anglemod. Consume all three even after a bad read.
    let angle = MSG_ReadFloat();
    if !angle.is_finite() {
        msg_badread = 1;
        0.0
    } else if angle.abs() > 360.0 * 32767.0 {
        angle % 360.0
    } else {
        angle
    }
}

unsafe fn read_client_move(js: bool) {
    let timestamp = MSG_ReadFloat();
    let angles = [read_angle(js), read_angle(js), read_angle(js)];
    if msg_badread != 0 {
        return;
    }
    let slot = (*host_client).num_pings as usize % 16;
    (*host_client).ping_times[slot] = (sv.time - timestamp as f64) as f32;
    (*host_client).num_pings = (*host_client).num_pings.wrapping_add(1);
    let player = (*host_client).edict;
    (*player).v.v_angle = angles;
    (*host_client).cmd.forward = MSG_ReadShort() as f32;
    (*host_client).cmd.side = MSG_ReadShort() as f32;
    (*host_client).cmd.up = MSG_ReadShort() as f32;

    let buttons = Buttons(MSG_ReadByte());
    (*player).v.button0 = buttons.attack();
    (*player).v.button2 = buttons.jump();
    (*player).v.flags2 = buttons.flags2((*player).v.flags2 as c_int, FL2_CROUCHED, false);
    let impulse = MSG_ReadByte();
    if impulse != 0 {
        (*player).v.impulse = impulse as f32;
    }
    (*player).v.light_level = MSG_ReadByte() as f32;
}

unsafe fn check_move_stream(js: bool) -> bool {
    // MSG_ReadChar successfully read the first move, so the cursor is in
    // bounds. End the packet borrow before any diagnostic callback.
    let start = msg_readcount as usize;
    let len = net_message.cursize as usize - start;
    if valid_move_stream(core::slice::from_raw_parts(net_message.data.add(start), len), js) {
        return true;
    }
    let reason = if js {
        c"Invalid jsHexen2 protocol 19 move. Expected float angles.\n"
    } else {
        c"Invalid Raven protocol 19 move. jsHexen2 float angles are incompatible; use -jsprotocol19 on both ends.\n"
    };
    CON_Printf(PRINT_NORMAL, c"%s: %s".as_ptr(), (*host_client).name.as_ptr(), reason.as_ptr());
    #[cfg(all(feature = "engine_storage", feature = "sv_main_connect"))]
    crate::sv_main_connect::Host_PrintClient(reason.as_ptr());
    #[cfg(not(all(feature = "engine_storage", feature = "sv_main_connect")))]
    SV_ClientPrintf(0, c"%s".as_ptr(), reason.as_ptr());
    false
}

unsafe fn read_client_message() -> VmResult<bool> {
    loop {
        match NET_GetMessage((*host_client).netconnection.cast()) {
            -1 => {
                CON_Printf(PRINT_TERMONLY, c"SV_ReadClientMessage: NET_GetMessage failed\n".as_ptr());
                return Ok(false);
            }
            0 => return Ok(true),
            _ => MSG_BeginReading(),
        }
        let mut check_moves = sv_protocol == PROTOCOL_RAVEN_112;
        loop {
            if (*host_client).active == 0 {
                return Ok(false);
            }
            if msg_badread != 0 {
                CON_Printf(PRINT_TERMONLY, c"SV_ReadClientMessage: badread\n".as_ptr());
                return Ok(false);
            }
            let cmd = MSG_ReadChar();
            if cmd == -1 {
                break; // end of message (also a literal 0xff)
            }
            match cmd as u8 {
                CLC_NOP => (),
                CLC_DISCONNECT => return Ok(false),
                CLC_STRINGCMD => {
                    let text = MSG_ReadString();
                    if allowed(CStr::from_ptr(text).to_bytes()) {
                        execute_string(text, SRC_CLIENT)?;
                    } else {
                        CON_Printf(PRINT_DEVEL, c"%s tried to %s\n".as_ptr(), (*host_client).name.as_ptr(), text);
                    }
                }
                CLC_MOVE => {
                    let js = is_js19(sv_protocol);
                    if check_moves && !check_move_stream(js) {
                        return Ok(false);
                    }
                    check_moves = false;
                    read_client_move(js);
                }
                CLC_INV_SELECT => (*(*host_client).edict).v.inventory = MSG_ReadByte() as f32,
                CLC_FRAME => {
                    (*host_client).last_frame = MSG_ReadByte() as u8;
                    (*host_client).last_sequence = MSG_ReadByte() as u8;
                }
                _ => {
                    CON_Printf(PRINT_TERMONLY, c"SV_ReadClientMessage: unknown command char\n".as_ptr());
                    return Ok(false);
                }
            }
        }
    }
}

pub(crate) unsafe fn run_clients() -> VmResult<()> {
    host_client = svs.clients;
    let mut i = 0;
    while i < svs.maxclients {
        if (*host_client).active != 0 {
            sv_player = (*host_client).edict;
            if !read_client_message()? {
                drop_client(0)?;
            } else if (*host_client).spawned == 0 {
                (&raw mut (*host_client).cmd).write_bytes(0, 1);
            } else if sv.paused == 0 {
                #[cfg(not(feature = "h2ded_target"))]
                let play = svs.maxclients > 1 || Key_GetDest() == 0; // key_game
                #[cfg(feature = "h2ded_target")]
                let play = true;
                if play {
                    SV_ClientThink();
                }
            }
        }
        host_client = host_client.add(1);
        i += 1;
    }
    Ok(())
}

#[cfg(not(feature = "engine_storage"))]
crate::vm_export!(SV_RunClients, SV_TryRunClients, run_clients());

#[no_mangle]
pub unsafe extern "C" fn SV_UserInit() {
    // SV_Init processes an explicit -protocol after this default.
    svs.js_protocol19 = (COM_CheckParm(c"-jsprotocol19".as_ptr()) != 0) as c_int;
    if svs.js_protocol19 != 0 {
        sv_protocol = PROTOCOL_RAVEN_112;
        sv_protocol_userset = 1;
    }
    #[cfg(not(feature = "h2ded_target"))]
    if isDedicated == 0 {
        return;
    }
    Cvar_RegisterVariable(&raw mut cl_rollspeed);
    Cvar_RegisterVariable(&raw mut cl_rollangle);
}
