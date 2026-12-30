// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Args, Cmd_Argv, SRC_COMMAND};
use crate::host_cheats::player_command;
use crate::host_rules::teamplay;
use crate::server_client_h2::{host_client, svs, ServerClient, PRINT_TERMONLY};
use crate::sv_main_connect::print_client;
use core::ffi::{c_char, CStr};

extern "C" {
    static hostname: crate::cvar::CvarC;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
    fn q_snprintf(text: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

#[forbid(unsafe_code)]
mod chat {
    use core::ffi::c_char;

    pub(super) fn finish(text: &mut [c_char; 64], quoted: bool) {
        // A full buffer loses its last byte to the newline; only trim a
        // closing quote when the entire formatted message fit.
        let len = text.iter().position(|&ch| ch == 0).unwrap_or(text.len() - 1);
        let end = if len == text.len() - 1 {
            len - 1
        } else {
            crate::chat_tail::end(&text[..len], quoted, true)
        };
        text[end] = b'\n' as c_char;
        text[end + 1] = 0;
    }

    pub(super) fn slot(number: f64, maxclients: i32) -> Option<usize> {
        let index = (number - 1.0) as i32;
        (0..maxclients).contains(&index).then_some(index as usize)
    }
}

/// # Safety
/// Only the host thread may inspect the listen client's connection state.
unsafe fn dedicated() -> bool {
    #[cfg(feature = "h2ded_target")]
    {
        true
    }
    #[cfg(not(feature = "h2ded_target"))]
    {
        // SAFETY: read the scalar state during serialized command dispatch.
        unsafe { crate::client_static::cls.state == 0 }
    }
}

/// Preserve the raw argument tail (including the addressee for tell).
/// Only public messages carry the leading color byte.
///
/// # Safety
/// Dispatch must provide live arguments, a bound sender for peer commands
/// (always for tell), and a registered hostname for console broadcasts.
unsafe fn format_chat(text: &mut [c_char; 64], tell: bool) {
    // SAFETY: the argument tail is terminated and stays live until formatting.
    let (tail, quoted) = unsafe { crate::chat_tail::open(Cmd_Args()) };
    // SAFETY: each selected source owns a terminated name. Use only raw
    // pointers into the current client or cvar until q_snprintf consumes them.
    let (fmt, name) = if tell {
        (c"%s: %s", unsafe { &raw const (*host_client).name }.cast::<c_char>())
    } else if unsafe { cmd_source } == SRC_COMMAND {
        (c"\x01<%s> %s", unsafe { hostname.string }.cast_const())
    } else {
        (c"\x01%s: %s", unsafe { &raw const (*host_client).name }.cast::<c_char>())
    };
    // SAFETY: two string conversions, bounded by the disjoint output buffer.
    unsafe { q_snprintf(text.as_mut_ptr(), text.len(), fmt.as_ptr(), name, tail) };
    chat::finish(text, quoted);
}

/// # Safety
/// Host dispatch must own the current command, client slots and spawned
/// edicts. Peer commands require a bound sender; console text can be forwarded.
unsafe fn say(team_only: bool) {
    // SAFETY: a forwarded command exits without reusing its arguments.
    let console = unsafe { dedicated() };
    if (!console && !unsafe { player_command() }) || unsafe { Cmd_Argc() } < 2 {
        return;
    }
    // SAFETY: team filtering only applies to a command from a bound peer.
    let filter = team_only && unsafe { cmd_source != SRC_COMMAND && teamplay.integer != 0 };
    let mut text = [0; 64];
    // SAFETY: format before sending; only the local text crosses print calls.
    unsafe { format_chat(&mut text, false) };
    // SAFETY: the host's client allocation spans maxclients; reacquire each
    // slot rather than borrowing the array across message writes.
    for i in 0..unsafe { svs.maxclients } {
        let client = unsafe { svs.clients.add(i as usize) };
        if unsafe { (*client).active == 0 || (*client).spawned == 0 } {
            continue;
        }
        // SAFETY: both the spawned recipient and the team sender have edicts.
        if filter && unsafe { (*(*client).edict).v.team != (*(*host_client).edict).v.team } {
            continue;
        }
        // SAFETY: the client owns a reliable buffer; the local text is terminated.
        unsafe { print_client(client, text.as_ptr()) };
    }
    if console {
        // SAFETY: skip the public color byte, retaining the final NUL.
        unsafe { CON_Printf(PRINT_TERMONLY, c"%s".as_ptr(), text[1..].as_ptr()) };
    }
}

/// # Safety
/// Requires `say`'s serialized host command and client context.
#[no_mangle]
pub unsafe extern "C" fn Host_Say_f() {
    // SAFETY: dispatch provides the sender and slot table for public chat.
    unsafe { say(false) };
}

/// # Safety
/// Requires `say`'s serialized host command and client context.
#[no_mangle]
pub unsafe extern "C" fn Host_Say_Team_f() {
    // SAFETY: dispatch also binds the sender's edict for team filtering.
    unsafe { say(true) };
}

/// # Safety
/// Host dispatch must own the slot table and terminated client names.
/// Argument one must name a client or be the empty missing-token string.
unsafe fn named_client(spawned_only: bool) -> Option<*mut ServerClient> {
    // SAFETY: the token and client array remain stable during these comparisons.
    let name = unsafe { Cmd_Argv(1) };
    for i in 0..unsafe { svs.maxclients } {
        // SAFETY: i is in range; inspect only active clients' terminated names.
        let client = unsafe { svs.clients.add(i as usize) };
        if unsafe {
            (*client).active != 0
                && (!spawned_only || (*client).spawned != 0)
                && q_strcasecmp((&raw const (*client).name).cast(), name) == 0
        } {
            return Some(client);
        }
    }
    None
}

/// # Safety
/// Requires `say`'s command context, including terminated recipient names.
#[no_mangle]
pub unsafe extern "C" fn Host_Tell_f() {
    // SAFETY: don't consume arguments once a console command is forwarded.
    if !unsafe { player_command() } || unsafe { Cmd_Argc() } < 3 {
        return;
    }
    let mut text = [0; 64];
    // SAFETY: dispatch has a bound sender and a recipient token. No client
    // or command borrow survives the lookup into the reliable-buffer write.
    unsafe { format_chat(&mut text, true) };
    if let Some(client) = unsafe { named_client(true) } {
        // SAFETY: the first matching spawned client receives terminated text.
        unsafe { print_client(client, text.as_ptr()) };
    }
}

/// # Safety
/// As for `named_client`, with a second argument for numeric selection.
unsafe fn kick_target(by_number: bool) -> Option<*mut ServerClient> {
    extern "C" {
        fn atof(value: *const c_char) -> f64;
    }
    if !by_number {
        // SAFETY: unspawned active clients may also be kicked by name.
        return unsafe { named_client(false) };
    }
    // SAFETY: command tokens are terminated; the bounded slot lies in svs.clients.
    let slot = chat::slot(unsafe { atof(Cmd_Argv(2)) }, unsafe { svs.maxclients })?;
    let client = unsafe { svs.clients.add(slot) };
    // SAFETY: the slot is initialized even if it has no active connection.
    (unsafe { (*client).active } != 0).then_some(client)
}

/// # Safety
/// Run in host command dispatch with live client slots and a recovery frame
/// for disconnect QC. Peer commands also require a sender and bound globals.
#[no_mangle]
pub unsafe extern "C" fn Host_Kick_f() {
    use crate::server_client_h2::{sv, sv_globals, PRINT_NORMAL};
    extern "C" {
        fn COM_Parse(data: *const c_char) -> *const c_char;
        fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
    }
    // SAFETY: dispatch establishes the source; console commands need no peer.
    let who = if unsafe { cmd_source } == SRC_COMMAND {
        if unsafe { sv.active } == 0 {
            // SAFETY: no server state is used after printing or forwarding.
            #[cfg(feature = "h2ded_target")]
            unsafe { CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr()) };
            #[cfg(not(feature = "h2ded_target"))]
            unsafe { crate::host_client_commands::forward_to_server() };
            return;
        }
        // SAFETY: host-thread lookup; the cvar string is consumed before QC.
        if unsafe { dedicated() } {
            c"Console".as_ptr()
        } else {
            unsafe { crate::cvar::Cvar_VariableString(c"_cl_name".as_ptr()) }
        }
    } else {
        // SAFETY: a peer command binds the current map's QC slot and sender.
        if unsafe { *sv_globals.deathmatch } != 0.0 {
            return;
        }
        unsafe { &raw const (*host_client).name }.cast::<c_char>()
    };
    // SAFETY: the command's tokens are stable until notification; only
    // compare the first token here, not across the target lookup.
    let has_tail = unsafe { Cmd_Argc() } > 2;
    let by_number = has_tail && unsafe { CStr::from_ptr(Cmd_Argv(1)) } == c"#";
    let Some(target) = (unsafe { kick_target(by_number) }) else {
        return;
    };
    // SAFETY: save only a raw slot pointer, never a borrow across disconnect.
    let saved = unsafe { host_client };
    if target == saved {
        return;
    }
    // SAFETY: the target is an active slot; redirect the print and drop to it.
    unsafe { host_client = target };
    if has_tail {
        // SAFETY: Cmd_TokenizeString found at least two tokens in this
        // tail with COM_Parse, so each skip returns a non-null suffix.
        let mut reason = unsafe { COM_Parse(Cmd_Args()) };
        if by_number {
            reason = unsafe { COM_Parse(reason) };
        }
        // SAFETY: only advance past a space, never past the terminating NUL.
        while unsafe { *reason } == b' ' as c_char {
            reason = unsafe { reason.add(1) };
        }
        // SAFETY: the sender and command suffix are terminated and still live.
        unsafe { SV_ClientPrintf(PRINT_NORMAL, c"Kicked by %s: %s\n".as_ptr(), who, reason) };
    } else {
        // SAFETY: the sole conversion consumes the live sender name.
        unsafe { SV_ClientPrintf(PRINT_NORMAL, c"Kicked by %s\n".as_ptr(), who) };
    }
    // SAFETY: the checked disconnect may reenter QC. Restore the command's
    // original peer even on failure, before Cmd_TryInvoke propagates it.
    let _ = unsafe { crate::host_shutdown::drop_client(0) };
    unsafe { host_client = saved };
}
