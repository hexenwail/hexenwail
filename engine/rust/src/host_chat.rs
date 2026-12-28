// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Args, Cmd_Argv, SRC_COMMAND};
use crate::host_cheats::player_command;
use crate::host_rules::teamplay;
use crate::server_client_h2::{host_client, svs, PRINT_TERMONLY};
use crate::sv_main_connect::print_client;
use core::ffi::{c_char, CStr};

extern "C" {
    static hostname: crate::cvar::CvarC;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
    fn q_snprintf(text: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

unsafe fn dedicated() -> bool {
    #[cfg(feature = "h2ded_target")]
    {
        true
    }
    #[cfg(not(feature = "h2ded_target"))]
    {
        crate::client_static::cls.state == 0
    }
}

// Preserve the raw argument tail (including the addressee for tell).
// Only public messages carry the leading color byte.
unsafe fn format_chat(text: &mut [c_char; 64], tell: bool) {
    let mut tail = Cmd_Args();
    let mut quoted = *tail == b'"' as c_char;
    if quoted {
        tail = tail.add(1);
    }
    let (fmt, name) = if tell {
        (c"%s: %s", (*host_client).name.as_ptr())
    } else if cmd_source == SRC_COMMAND {
        (c"\x01<%s> %s", hostname.string.cast_const())
    } else {
        (c"\x01%s: %s", (*host_client).name.as_ptr())
    };
    q_snprintf(text.as_mut_ptr(), text.len(), fmt.as_ptr(), name, tail);
    let mut len = CStr::from_ptr(text.as_ptr()).to_bytes().len();
    if len == text.len() - 1 {
        len -= 1;
    } else {
        while len != 0 {
            match text[len - 1] as u8 {
                b'\r' | b'\n' => (),
                b'"' if quoted => quoted = false,
                _ => break,
            }
            len -= 1;
        }
    }
    text[len] = b'\n' as c_char;
    text[len + 1] = 0;
}

unsafe fn say(team_only: bool) {
    let console = dedicated();
    if (!console && !player_command()) || Cmd_Argc() < 2 {
        return;
    }
    let filter = team_only && cmd_source != SRC_COMMAND && teamplay.integer != 0;
    let mut text = [0; 64];
    format_chat(&mut text, false);
    for i in 0..svs.maxclients {
        let client = svs.clients.add(i as usize);
        if (*client).active == 0 || (*client).spawned == 0 {
            continue;
        }
        if filter && (*(*client).edict).v.team != (*(*host_client).edict).v.team {
            continue;
        }
        print_client(client, text.as_ptr());
    }
    if console {
        CON_Printf(PRINT_TERMONLY, c"%s".as_ptr(), text.as_ptr().add(1));
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Say_f() {
    say(false);
}

#[no_mangle]
pub unsafe extern "C" fn Host_Say_Team_f() {
    say(true);
}

#[no_mangle]
pub unsafe extern "C" fn Host_Tell_f() {
    if !player_command() || Cmd_Argc() < 3 {
        return;
    }
    let mut text = [0; 64];
    format_chat(&mut text, true);
    let recipient = Cmd_Argv(1);
    for i in 0..svs.maxclients {
        let client = svs.clients.add(i as usize);
        if (*client).active != 0
            && (*client).spawned != 0
            && q_strcasecmp((*client).name.as_ptr(), recipient) == 0
        {
            print_client(client, text.as_ptr());
            break;
        }
    }
}

unsafe fn kick_target(by_number: bool) -> *mut crate::server_client_h2::ServerClient {
    extern "C" {
        fn atof(value: *const c_char) -> f64;
    }
    if by_number {
        let slot = (atof(Cmd_Argv(2)) - 1.0) as i32;
        if (0..svs.maxclients).contains(&slot) {
            let client = svs.clients.add(slot as usize);
            if (*client).active != 0 {
                return client;
            }
        }
    } else {
        let name = Cmd_Argv(1);
        for i in 0..svs.maxclients {
            let client = svs.clients.add(i as usize);
            if (*client).active != 0 && q_strcasecmp((*client).name.as_ptr(), name) == 0 {
                return client;
            }
        }
    }
    core::ptr::null_mut()
}

#[no_mangle]
pub unsafe extern "C" fn Host_Kick_f() {
    use crate::server_client_h2::{sv, sv_globals, PRINT_NORMAL};
    extern "C" {
        fn COM_Parse(data: *const c_char) -> *const c_char;
        fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
        #[cfg(not(feature = "h2ded_target"))]
        fn Cmd_ForwardToServer();
    }
    let who = if cmd_source == SRC_COMMAND {
        if sv.active == 0 {
            #[cfg(feature = "h2ded_target")]
            CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr());
            #[cfg(not(feature = "h2ded_target"))]
            Cmd_ForwardToServer();
            return;
        }
        if dedicated() {
            c"Console".as_ptr()
        } else {
            crate::cvar::Cvar_VariableString(c"_cl_name".as_ptr())
        }
    } else {
        if *sv_globals.deathmatch != 0.0 {
            return;
        }
        (*host_client).name.as_ptr()
    };
    let by_number = Cmd_Argc() > 2 && CStr::from_ptr(Cmd_Argv(1)) == c"#";
    let target = kick_target(by_number);
    if target.is_null() || target == host_client {
        return;
    }
    let saved = host_client;
    host_client = target;
    if Cmd_Argc() > 2 {
        let mut reason = COM_Parse(Cmd_Args());
        if by_number {
            reason = COM_Parse(reason);
        }
        while *reason == b' ' as c_char {
            reason = reason.add(1);
        }
        SV_ClientPrintf(PRINT_NORMAL, c"Kicked by %s: %s\n".as_ptr(), who, reason);
    } else {
        SV_ClientPrintf(PRINT_NORMAL, c"Kicked by %s\n".as_ptr(), who);
    }
    // Cmd_TryInvoke checks any ClientDisconnect failure after this callback
    // returns. Restore the command's original peer even on that path.
    let _ = crate::host_shutdown::drop_client(0);
    host_client = saved;
}
