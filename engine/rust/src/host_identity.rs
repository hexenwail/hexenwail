// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

mod identity {
    #![forbid(unsafe_code)]

    use core::ffi::CStr;

    // The peer has 32 bytes, but the protocol name is limited to 15.
    // A brace would corrupt the saved entity text.
    pub(super) fn name(input: &CStr, out: &mut [u8; 16]) -> (usize, bool) {
        let bytes = input.to_bytes();
        let prefix = &bytes[..bytes.len().min(15)];
        let brace = prefix.iter().position(|&ch| ch == b'{');
        let len = brace.unwrap_or(prefix.len());
        out[..len].copy_from_slice(&prefix[..len]);
        out[len] = 0;
        (len, brace.is_some())
    }

    pub(super) fn renamed(old: &CStr, new: &[u8]) -> bool {
        !old.is_empty() && old != c"unconnected" && old.to_bytes() != new
    }

    pub(super) fn colors(first: i32, second: Option<i32>) -> (i32, i32, i32) {
        let component = |n: i32| (n & 15).min(13);
        let top = component(first);
        let bottom = second.map_or(top, component);
        (top, bottom, top * 16 + bottom)
    }
}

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
/// # Safety
/// Run on the client thread while HexenWorld owns the connection.
unsafe fn set_number(key: &CStr, value: i32) {
    let mut text = [0; 8];
    // SAFETY: bounded decimal formatting terminates the local array.
    unsafe { q_snprintf(text.as_mut_ptr(), text.len(), c"%d".as_ptr(), value) };
    // SAFETY: both strings remain live until SetInfo has consumed them.
    unsafe { HWCL_SetInfo(key.as_ptr(), text.as_ptr()) };
}

#[cfg(not(feature = "h2ded_target"))]
/// # Safety
/// The client thread must still be dispatching this command.
unsafe fn forward() {
    // SAFETY: the client owns cls and its active command tokens.
    if unsafe { crate::client_static::cls.state == 2 } {
        unsafe { crate::host_client_commands::forward_to_server() };
    }
}

/// # Safety
/// Call during dispatch and consume the returned string before any nested
/// command can replace the argument storage.
unsafe fn argument() -> *const c_char {
    // SAFETY: the active command exposes terminated tokens and raw tail.
    if unsafe { Cmd_Argc() == 2 } {
        unsafe { Cmd_Argv(1) }
    } else {
        unsafe { Cmd_Args() }
    }
}

/// # Safety
/// The active client must belong to svs.clients on the server thread.
/// Complete the record before callbacks can change the active server.
unsafe fn update(opcode: i32) -> *mut crate::sizebuf::SizeBufC {
    // SAFETY: the current map owns the reliable buffer. The client and
    // base are in the same allocation, so their slot difference is valid.
    let message = unsafe { &raw mut sv.map.reliable_datagram };
    unsafe {
        MSG_WriteByte(message, opcode);
        MSG_WriteByte(message, host_client.offset_from(svs.clients) as i32);
    }
    message
}

/// # Safety
/// Dispatch with live command text and initialized client cvars on a listen
/// host. A peer command also needs its server slot, edict and VM string table.
#[no_mangle]
pub unsafe extern "C" fn Host_Name_f() {
    #[cfg(feature = "h2ded_target")]
    // SAFETY: the dispatcher sets the command source before selecting a peer.
    if unsafe { cmd_source == SRC_COMMAND } {
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the active command and the registered name cvar are live.
    if unsafe { Cmd_Argc() == 1 } {
        unsafe { CON_Printf(PRINT_NORMAL, c"\"name\" is \"%s\"\n".as_ptr(), cl_name.string) };
        return;
    }
    let mut name = [0; 16];
    // SAFETY: the token borrow ends at the copy, before printing or cvar callbacks.
    let (len, illegal) = identity::name(unsafe { CStr::from_ptr(argument()) }, &mut name);
    if illegal {
        // SAFETY: static format with no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Illegal char in name removed!\n".as_ptr()) };
    }
    let text = name.as_ptr().cast::<c_char>();
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the dispatcher and current cvar are live. Do not borrow the
    // old string across Cvar_Set, which can replace it.
    if unsafe { cmd_source == SRC_COMMAND } {
        if unsafe { CStr::from_ptr(cl_name.string) }.to_bytes() == &name[..len] {
            return;
        }
        // SAFETY: the local name is terminated and survives all callbacks.
        unsafe { Cvar_Set(c"_cl_name".as_ptr(), text) };
        #[cfg(feature = "cl_hw_serverdata")]
        // SAFETY: HexenWorld synchronously consumes the stack value.
        if unsafe { HWCL_Active() != 0 } {
            unsafe { HWCL_SetInfo(c"name".as_ptr(), text) };
            return;
        }
        // SAFETY: forward the original command, not the truncated name.
        unsafe { forward() };
        return;
    }
    // SAFETY: peer names are terminated. Finish the comparison before
    // printing or replacing the name in the slot.
    let dest = unsafe { (&raw mut (*host_client).name).cast::<c_char>() };
    if identity::renamed(unsafe { CStr::from_ptr(dest) }, &name[..len]) {
        // SAFETY: both strings are live for the synchronous diagnostic.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s renamed to %s\n".as_ptr(), dest, text) };
    }
    // SAFETY: at most 16 bytes, including the NUL, fit the disjoint peer
    // array. Register that persistent storage, never the command or stack.
    unsafe {
        dest.copy_from_nonoverlapping(text, len + 1);
        (*(*host_client).edict).v.netname = PR_SetEngineString(dest);
        MSG_WriteString(update(SVC_UPDATENAME), dest);
    }
}

/// # Safety
/// Dispatch with live arguments, cvars and any active program installed.
/// A peer command needs its slot, writable player and VM globals, and a
/// dispatcher that propagates cancellation from the weapon callback.
#[no_mangle]
pub unsafe extern "C" fn Host_Class_f() {
    #[cfg(feature = "h2ded_target")]
    // SAFETY: the dispatcher has installed the source of this command.
    if unsafe { cmd_source == SRC_COMMAND } {
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the current command and registered class cvar are live.
    if unsafe { Cmd_Argc() == 1 } {
        let id = unsafe { cl_playerclass.integer };
        let name = crate::game_rules::game_classes
            .get((id as usize).wrapping_sub(1))
            .map_or(c"unknown".as_ptr(), |class| class.name);
        // SAFETY: the class table supplies static names; id is a C int.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"\"playerclass\" is %d (\"%s\")\n".as_ptr(),
                id,
                name,
            );
        }
        return;
    }
    // SAFETY: atof consumes the command string immediately. Read the CRC
    // only while an active server has a loaded program.
    let requested = unsafe { atof(argument()) } as f32;
    let (flags, crc) = unsafe {
        let crc = (sv.active != 0 && !progs.is_null()).then(|| (*progs).crc);
        (crate::quakefs::gameflags, crc)
    };
    if let Some(error) = host_class::error(requested, flags, crc) {
        // SAFETY: the policy returns a static, terminated diagnostic.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s\n".as_ptr(), error.as_ptr()) };
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: this command owns the registered local class setting.
    if unsafe { cmd_source == SRC_COMMAND } {
        unsafe { Cvar_SetValue(c"_cl_playerclass".as_ptr(), requested) };
        // SAFETY: reload the optional VM slot after cvar callbacks.
        unsafe {
            if sv.active != 0 && !sv_globals.cl_playerclass.is_null() {
                *sv_globals.cl_playerclass = requested;
            }
        }
        #[cfg(feature = "cl_hw_serverdata")]
        // SAFETY: the active HW connection consumes this setting immediately.
        if unsafe { HWCL_Active() != 0 } {
            unsafe { set_number(c"playerclass", requested as i32) };
            return;
        }
        // SAFETY: the command is still current on the client thread.
        unsafe { forward() };
        return;
    }
    // SAFETY: snapshot the selected player's class fields before VM entry.
    let (edict, loading, assigned, current) = unsafe {
        let edict = (*host_client).edict;
        (edict, sv.loadgame != 0, (*host_client).playerclass, (*edict).v.playerclass)
    };
    let class = host_class::resolve(requested, loading, assigned, current);
    // SAFETY: both records are writable. The selected edict is in the map's
    // pool and the VM self slot takes its byte offset.
    unsafe {
        (*host_client).playerclass = class;
        (*edict).v.playerclass = class;
        *sv_globals.self_entity = (edict as usize).wrapping_sub(sv.map.edicts as usize) as i32;
    }
    // SAFETY: the weapon callback has its self argument and no borrowed
    // player state. Reacquire the stream only after a successful return.
    if unsafe { crate::vm_callback::invoke(PR_ChangePlayerWeapon) }.is_ok() {
        unsafe { MSG_WriteByte(update(SVC_UPDATECLASS), class as u8 as i32) };
    }
}

#[no_mangle]
/// # Safety
/// Dispatch with live argument tokens and initialized local cvars. For a
/// peer command the current client and player edict must be writable.
pub unsafe extern "C" fn Host_Color_f() {
    #[cfg(feature = "h2ded_target")]
    // SAFETY: the dispatcher has installed this command's source.
    if unsafe { cmd_source == SRC_COMMAND } {
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: local cvars are registered and this command is current.
    if unsafe { Cmd_Argc() == 1 } {
        // SAFETY: both packed color components are passed as C integers.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"\"color\" is \"%i %i\"\n".as_ptr(),
                cl_color.integer >> 4,
                cl_color.integer & 15,
            );
            CON_Printf(PRINT_NORMAL, c"color <0-10> [0-10]\n".as_ptr());
        }
        return;
    }
    // SAFETY: Cmd_Argv returns terminated strings, including for omitted
    // arguments. atoi consumes each immediately without re-entering.
    let first = unsafe { atoi(Cmd_Argv(1)) };
    let second = unsafe { (Cmd_Argc() != 2).then(|| atoi(Cmd_Argv(2))) };
    let (_top, bottom, color) = identity::colors(first, second);
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: a local command owns the registered color setting.
    if unsafe { cmd_source == SRC_COMMAND } {
        unsafe { Cvar_SetValue(c"_cl_color".as_ptr(), color as f32) };
        #[cfg(feature = "cl_hw_serverdata")]
        // SAFETY: check the active connection after the cvar callback.
        if unsafe { HWCL_Active() != 0 } {
            unsafe {
                set_number(c"topcolor", _top);
                set_number(c"bottomcolor", bottom);
            }
            return;
        }
        // SAFETY: forward while the client command is still current.
        unsafe { forward() };
        return;
    }
    // SAFETY: the selected peer owns its writable player edict. Publish
    // both fields before writing the packed color to the reliable stream.
    unsafe {
        (*host_client).colors = color;
        (*(*host_client).edict).v.team = (bottom + 1) as f32;
        MSG_WriteByte(update(SVC_UPDATECOLORS), color);
    }
}
