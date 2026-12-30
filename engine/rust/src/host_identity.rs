// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Args, Cmd_Argv, SRC_COMMAND};
#[cfg(not(feature = "h2ded_target"))]
use crate::cvar::{CvarC, Cvar_Set, Cvar_SetValue};
use crate::host_class;
use crate::msg_io::{MSG_WriteByte, MSG_WriteString};
use crate::server_client_h2::{host_client, sv, sv_globals, svs, PRINT_NORMAL};
use core::ffi::{c_char, CStr};

const SVC_UPDATENAME: i32 = 13;
const SVC_UPDATECOLORS: i32 = 17;
const SVC_UPDATECLASS: i32 = 37;

extern "C" {
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn PR_SetEngineString(text: *const c_char) -> i32;
    fn PR_ChangePlayerWeapon();
    fn atof(value: *const c_char) -> f64;
    fn atoi(value: *const c_char) -> i32;
    static mut progs: *const crate::pr_records::Program;
}

#[cfg(not(feature = "h2ded_target"))]
extern "C" {
    static cl_name: CvarC;
    static cl_color: CvarC;
    static cl_playerclass: CvarC;
}

#[cfg(feature = "cl_hw_serverdata")]
use crate::cl_hw_serverdata::HWCL_SetInfo;

#[cfg(feature = "cl_hw_serverdata")]
extern "C" {
    fn HWCL_Active() -> i32;
    fn q_snprintf(text: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

#[cfg(feature = "cl_hw_serverdata")]
unsafe fn set_number(key: &CStr, value: i32) {
    let mut text = [0; 8];
    q_snprintf(text.as_mut_ptr(), text.len(), c"%d".as_ptr(), value);
    HWCL_SetInfo(key.as_ptr(), text.as_ptr());
}

#[cfg(not(feature = "h2ded_target"))]
unsafe fn forward() {
    if crate::client_static::cls.state == 2 {
        crate::host_client_commands::forward_to_server();
    }
}

unsafe fn argument() -> *const c_char {
    if Cmd_Argc() == 2 {
        Cmd_Argv(1)
    } else {
        Cmd_Args()
    }
}

unsafe fn update(opcode: i32) -> *mut crate::sizebuf::SizeBufC {
    let message = &raw mut sv.map.reliable_datagram;
    MSG_WriteByte(message, opcode);
    MSG_WriteByte(message, host_client.offset_from(svs.clients) as i32);
    message
}

#[no_mangle]
pub unsafe extern "C" fn Host_Name_f() {
    #[cfg(feature = "h2ded_target")]
    if cmd_source == SRC_COMMAND {
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    if Cmd_Argc() == 1 {
        CON_Printf(
            PRINT_NORMAL,
            c"\"name\" is \"%s\"\n".as_ptr(),
            cl_name.string,
        );
        return;
    }
    // The peer buffer is 32 bytes, but the protocol name is limited to 15.
    // A brace would corrupt the saved entity text.
    let mut name = [0; 16];
    let input = argument();
    for (i, byte) in name[..15].iter_mut().enumerate() {
        let ch = *input.add(i);
        if ch == 0 {
            break;
        }
        if ch == b'{' as c_char {
            CON_Printf(PRINT_NORMAL, c"Illegal char in name removed!\n".as_ptr());
            break;
        }
        *byte = ch;
    }
    let value = CStr::from_ptr(name.as_ptr());
    #[cfg(not(feature = "h2ded_target"))]
    if cmd_source == SRC_COMMAND {
        if CStr::from_ptr(cl_name.string) == value {
            return;
        }
        Cvar_Set(c"_cl_name".as_ptr(), name.as_ptr());
        #[cfg(feature = "cl_hw_serverdata")]
        if HWCL_Active() != 0 {
            HWCL_SetInfo(c"name".as_ptr(), name.as_ptr());
            return;
        }
        forward();
        return;
    }
    let dest = (&raw mut (*host_client).name).cast::<c_char>();
    let old = CStr::from_ptr(dest);
    if !old.is_empty() && old != c"unconnected" && old != value {
        CON_Printf(
            PRINT_NORMAL,
            c"%s renamed to %s\n".as_ptr(),
            dest,
            name.as_ptr(),
        );
    }
    dest.copy_from_nonoverlapping(name.as_ptr(), value.to_bytes_with_nul().len());
    (*(*host_client).edict).v.netname = PR_SetEngineString(dest);
    MSG_WriteString(update(SVC_UPDATENAME), dest);
}

#[no_mangle]
pub unsafe extern "C" fn Host_Class_f() {
    #[cfg(feature = "h2ded_target")]
    if cmd_source == SRC_COMMAND {
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    if Cmd_Argc() == 1 {
        let id = cl_playerclass.integer;
        let name = crate::game_rules::game_classes
            .get((id as usize).wrapping_sub(1))
            .map_or(c"unknown".as_ptr(), |class| class.name);
        CON_Printf(
            PRINT_NORMAL,
            c"\"playerclass\" is %d (\"%s\")\n".as_ptr(),
            id,
            name,
        );
        return;
    }
    let requested = atof(argument()) as f32;
    let crc = if sv.active != 0 && !progs.is_null() {
        Some((*progs).crc)
    } else {
        None
    };
    if let Some(error) = host_class::error(requested, crate::quakefs::gameflags, crc) {
        CON_Printf(PRINT_NORMAL, c"%s\n".as_ptr(), error.as_ptr());
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    if cmd_source == SRC_COMMAND {
        Cvar_SetValue(c"_cl_playerclass".as_ptr(), requested);
        if sv.active != 0 && !sv_globals.cl_playerclass.is_null() {
            *sv_globals.cl_playerclass = requested;
        }
        #[cfg(feature = "cl_hw_serverdata")]
        if HWCL_Active() != 0 {
            set_number(c"playerclass", requested as i32);
            return;
        }
        forward();
        return;
    }
    let edict = (*host_client).edict;
    let class = host_class::resolve(
        requested,
        sv.loadgame != 0,
        (*host_client).playerclass,
        (*edict).v.playerclass,
    );
    (*host_client).playerclass = class;
    (*edict).v.playerclass = class;
    *sv_globals.self_entity = (edict as usize).wrapping_sub(sv.map.edicts as usize) as i32;
    if crate::vm_callback::invoke(PR_ChangePlayerWeapon).is_ok() {
        MSG_WriteByte(update(SVC_UPDATECLASS), class as u8 as i32);
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Color_f() {
    #[cfg(feature = "h2ded_target")]
    if cmd_source == SRC_COMMAND {
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    if Cmd_Argc() == 1 {
        CON_Printf(
            PRINT_NORMAL,
            c"\"color\" is \"%i %i\"\n".as_ptr(),
            cl_color.integer >> 4,
            cl_color.integer & 15,
        );
        CON_Printf(PRINT_NORMAL, c"color <0-10> [0-10]\n".as_ptr());
        return;
    }
    let top = (atoi(Cmd_Argv(1)) & 15).min(13);
    let bottom = if Cmd_Argc() == 2 {
        top
    } else {
        (atoi(Cmd_Argv(2)) & 15).min(13)
    };
    let color = top * 16 + bottom;
    #[cfg(not(feature = "h2ded_target"))]
    if cmd_source == SRC_COMMAND {
        Cvar_SetValue(c"_cl_color".as_ptr(), color as f32);
        #[cfg(feature = "cl_hw_serverdata")]
        if HWCL_Active() != 0 {
            set_number(c"topcolor", top);
            set_number(c"bottomcolor", bottom);
            return;
        }
        forward();
        return;
    }
    (*host_client).colors = color;
    (*(*host_client).edict).v.team = (bottom + 1) as f32;
    MSG_WriteByte(update(SVC_UPDATECOLORS), color);
}
