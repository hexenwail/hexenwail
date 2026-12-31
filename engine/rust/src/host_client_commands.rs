// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cl_demo::stop_playback;
use crate::client_static::{cls, dedicated, MAX_DEMONAME, MAX_DEMOS};
use crate::cmd::{Cbuf_InsertText, Cmd_Argc, Cmd_Args, Cmd_Argv, Cmd_AddCommand};
use crate::cl_init::{cl_startmenu, cl_startdemos, cl_name, cl_color, cl_playerclass};
use crate::cl_storage::cl;
use crate::msg_io::MSG_WriteStringCmd;
use crate::server_client_h2::{map::MAX_QPATH, sv, PRINT_DEVEL, PRINT_NORMAL};
use crate::strlcpy::q_strlcpy;
use crate::vm_callback::{invoke, status, VmResult};
use core::ffi::c_char;

#[path = "cl_connect.rs"]
mod connection;
#[path = "cl_receive.rs"]
pub(crate) mod receive;

extern "C" {
    #[cfg(feature = "cl_hw_serverdata")]
    fn HWCL_Active() -> i32;
    fn Key_SetDest(dest: i32);
    fn R_ClearParticles();
    fn SCR_BeginLoadingPlaque();
    fn CL_LoadCSProgs();
    fn SCR_EndLoadingPlaque();
    fn Host_TryPacketDebug(text: *const c_char) -> i32;
    fn Host_TryLoadingStatus(text: *const c_char) -> i32;
    fn Host_TryConnecting(name: *const c_char) -> i32;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
    fn q_snprintf(text: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

mod policy {
    #![forbid(unsafe_code)]

    use super::{MAX_DEMONAME, MAX_DEMOS};
    use core::ffi::{c_char, CStr};

    pub(super) fn spawning(local: bool, receiving: bool) -> &'static CStr {
        if local {
            c"Spawning"
        } else if receiving {
            c"Signon 1/4: receiving entities"
        } else {
            c"Signon 2/4: spawning"
        }
    }

    pub(super) fn entering(local: bool) -> &'static CStr {
        if local { c"Entering game" } else { c"Signon 3/4: entering game" }
    }

    pub(super) enum Reconnect {
        Disconnect,
        KeepSignon,
        Begin,
    }

    pub(super) fn reconnect(oem: i32, intermission: i32, playback: i32) -> Reconnect {
        if oem != 0 && intermission == 9 {
            Reconnect::Disconnect // Matrox m3D bundle ending.
        } else if playback != 0 {
            Reconnect::KeepSignon // Cross-map demo playback.
        } else {
            Reconnect::Begin
        }
    }

    pub(super) fn wrap(index: i32, demos: &[[c_char; MAX_DEMONAME]; MAX_DEMOS]) -> bool {
        index == MAX_DEMOS as i32 || demos[index as usize][0] == 0
    }

    pub(super) fn store_demo(input: &CStr, slot: &mut [u8; MAX_DEMONAME]) -> bool {
        let name = input.to_bytes();
        if name.iter().any(|&b| matches!(b, b'"' | b'\r' | b'\n')) {
            return false;
        }
        // Match strlcpy even on truncation: terminate the slot, then reject.
        let len = name.len().min(MAX_DEMONAME - 1);
        slot[..len].copy_from_slice(&name[..len]);
        slot[len] = 0;
        name.len() < MAX_DEMONAME
    }

    pub(super) fn start_loop(active: i32, index: i32, playback: i32) -> bool {
        active == 0 && index != -1 && playback == 0
    }
}

/// # Safety
/// `text` must be terminated and readable through the write, independent
/// of the active client message and its backing storage.
unsafe fn command(text: *const c_char) {
    // SAFETY: the client owns the reliable stream; the writer copies text
    // immediately and preserves sizebuf overflow handling.
    unsafe { MSG_WriteStringCmd(&raw mut cls.message, text) };
}

// A signon runs over loopback even in single player. Only remote joins
// advertise the protocol stages on the loading plaque.
crate::vm_export!(CL_SignonReply, CL_TrySignonReply, signon_reply());
/// # Safety
/// Run on the client thread during signon with a live demo or connection,
/// initialized client cvars, spawn parameters and message buffer.
unsafe fn signon_reply() -> VmResult<()> {
    extern "C" {
        fn va(fmt: *const c_char, ...) -> *mut c_char;
    }
    // SAFETY: only live connections have a qsocket; demos skip that query.
    let local = unsafe {
        cls.demoplayback != 0 || crate::net_dispatch_h2::NET_IsLocalConnection(cls.netcon.cast()) != 0
    };
    // SAFETY: both diagnostics fit with a signed 32-bit value. The checked
    // sink consumes the stack string synchronously. Re-read the stage after it.
    let mut line = [0; 64];
    unsafe {
        q_snprintf(line.as_mut_ptr(), line.len(), c"CL_SignonReply: %i\n".as_ptr(), cls.signon);
        status(Host_TryPacketDebug(line.as_ptr()))?;
    }
    match unsafe { cls.signon } {
        1 => {
            // SAFETY: both strings are static and the reliable stream is live.
            unsafe {
                command(c"prespawn printcmds".as_ptr());
                status(Host_TryLoadingStatus(policy::spawning(local, true).as_ptr()))?;
            }
        }
        2 => {
            // The server appends stage 2 after the last signon buffer.
            // SAFETY: each va result is consumed before the next format.
            // The cvar and spawn strings are terminated and disjoint from
            // the message, whose trailing NUL SZ_Print replaces.
            unsafe {
                q_snprintf(line.as_mut_ptr(), line.len(), c"Signon received: %d static entities\n".as_ptr(), cl.num_statics);
                status(Host_TryPacketDebug(line.as_ptr()))?;
                command(va(c"name \"%s\"\n".as_ptr(), cl_name.string));
                command(va(c"playerclass %i\n".as_ptr(), cl_playerclass.integer));
                command(va(c"color %i %i\n".as_ptr(), cl_color.integer >> 4, cl_color.integer & 15));
                command(c"spawn ".as_ptr());
                crate::sizebuf::SZ_Print(&raw mut cls.message, (&raw const cls.spawnparms).cast());
                status(Host_TryLoadingStatus(policy::spawning(local, false).as_ptr()))?;
            }
        }
        3 => {
            // SAFETY: static protocol and status strings, initialized cache.
            unsafe {
                command(c"begin".as_ptr());
                status(Host_TryLoadingStatus(policy::entering(local).as_ptr()))?;
                crate::zone::Cache_Report();
            }
        }
        4 => {
            // SAFETY: no client borrows cross callbacks. Do not load client
            // programs if the plaque callback cancelled signon.
            unsafe { invoke(SCR_EndLoadingPlaque) }?;
            unsafe { invoke(CL_LoadCSProgs) }?;
        }
        _ => (),
    }
    Ok(())
}


crate::vm_export!(CL_Disconnect, CL_TryDisconnect, disconnect());

// Also reached from error recovery. Detach before shutdown: a listen
// server can itself request client teardown while dropping players.
/// # Safety
/// Run on the client thread with live input, sound, renderer and network
/// subsystems. Allow re-entry during demo teardown and server shutdown.
pub(crate) unsafe fn disconnect() -> VmResult<()> {
    extern "C" {
        static mut loading_stage: i32;
        fn Key_GetDest() -> i32;
        fn Key_EndChat();
        fn S_StopAllSounds(clear: i32);
        fn BGM_Stop();
        fn CDAudio_Stop();
    }
    #[cfg(feature = "cl_hw_serverdata")]
    {
        extern "C" { fn HWCL_Disconnect(); }
        // SAFETY: cancel fallback before the HW teardown callback re-enters.
        unsafe { connection::cl_auto_h2_pending = 0 };
        unsafe { invoke(HWCL_Disconnect) }?;
    }
    // SAFETY: these are client-thread subsystem resets. No references into
    // input, client state, or audio survive a subsystem call.
    unsafe {
        if Key_GetDest() == 2 { Key_EndChat(); }
        cl.shifts = [[0; 4]; 5];
        R_ClearParticles();
        S_StopAllSounds(1);
        BGM_Stop();
        CDAudio_Stop();
        loading_stage = 0;
    }
    // SAFETY: only playback owns a demo file; only a live H2 connection
    // owns a qsocket. Stop immediately on a cancelled demo callback.
    if unsafe { cls.demoplayback != 0 } {
        unsafe { stop_playback() }?;
    } else if unsafe { cls.state == 2 } {
        // SAFETY: synchronously flush recording and the disconnect packet
        // using the current socket and persistent client message. Detach
        // before server teardown can request a second disconnect.
        unsafe {
            if cls.demorecording != 0 { crate::cl_demo::CL_Stop_f(); }
            CON_Printf(PRINT_DEVEL, c"Sending clc_disconnect\n".as_ptr());
            let msg = &raw mut cls.message;
            crate::sizebuf::SZ_Clear(msg);
            crate::msg_io::MSG_WriteByte(msg, 2); // clc_disconnect
            crate::net_dispatch_h2::NET_SendUnreliableMessage(cls.netcon.cast(), msg);
            crate::sizebuf::SZ_Clear(msg);
            crate::net_dispatch_h2::NET_Close(cls.netcon.cast());
            cls.state = 1;
        }
        // SAFETY: no client state is borrowed across shutdown. A null path
        // selects the active game's GIP directory after successful shutdown.
        unsafe { crate::host_shutdown::shutdown_server(0) }?;
        unsafe { crate::host_copy::Host_RemoveGIPFiles(core::ptr::null()) };
    }
    // SAFETY: reset the current persistent client state after all callbacks.
    unsafe {
        cls.demoplayback = 0;
        cls.timedemo = 0;
        cls.signon = 0;
        cl.intermission = 0;
    }
    Ok(())
}

/// # Safety
/// Run on the host thread with client and listen-server teardown available.
unsafe fn leave_game() -> VmResult<()> {
    // SAFETY: no connection borrow crosses either teardown; stop on failure.
    unsafe { disconnect() }?;
    unsafe { crate::host_shutdown::shutdown_server(0) }
}

/// # Safety
/// Dispatch on the host thread with command recovery active.
unsafe extern "C" fn disconnect_command() {
    // SAFETY: the dispatcher propagates any recorded failure on return.
    let _ = unsafe { leave_game() };
}

/// # Safety
/// Call once on the client thread during command registry initialization.
pub(crate) unsafe fn init_forwarding() {
    // SAFETY: both names and handlers are permanent registry entries.
    unsafe { Cmd_AddCommand(c"cmd".as_ptr(), Some(cmd)) };
    unsafe { Cmd_AddCommand(c"disconnect".as_ptr(), Some(disconnect_command)) };
}

/// # Safety
/// Dispatch on the client thread with live command text.
unsafe extern "C" fn cmd() {
    // SAFETY: explicit cmd forwards the current command's argument tail.
    unsafe { forward(false) };
}

/// # Safety
/// Call during client command dispatch with the current tokens and raw
/// command tail still installed.
pub(crate) unsafe fn forward_to_server() {
    // SAFETY: typed commands also include their live verb.
    unsafe { forward(true) };
}

// A typed player command includes its verb. Explicit `cmd` forwards only
// the untouched argument tail, including quotes and internal spacing.
/// # Safety
/// The active command's text must remain valid for the synchronous send.
/// Call only on the client thread with initialized connection state.
unsafe fn forward(include_verb: bool) {
    // SAFETY: both tokens and the raw argument tail belong to this dispatch.
    let (verb, has_args) = unsafe { (Cmd_Argv(0), Cmd_Argc() > 1) };
    // SAFETY: verb is terminated and live through a refused send.
    let refused = || unsafe {
        CON_Printf(PRINT_NORMAL, c"Can't \"%s\", not connected\n".as_ptr(), verb)
    };
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: the client thread owns protocol selection.
    if unsafe { HWCL_Active() != 0 } {
        // HW owns the connection even during the handshake. Never queue a
        // rejected command on the dormant Hexen II connection.
        if !include_verb && !has_args { return; }
        let mut line = [0; crate::client_static::COMMAND_SIZE];
        // SAFETY: the live token and tail are terminated. Both bounded
        // writers terminate the separate stack buffer before the HW send.
        unsafe {
            if include_verb && has_args && *Cmd_Args() != 0 {
                q_snprintf(line.as_mut_ptr(), line.len(), c"%s %s".as_ptr(), verb, Cmd_Args());
            } else {
                q_strlcpy(line.as_mut_ptr(), if include_verb { verb } else { Cmd_Args() }, line.len());
            }
        }
        // SAFETY: HW consumes the local text before returning.
        if unsafe { crate::cl_hw_serverdata::HWCL_ForwardCommand(line.as_ptr()) } == 0 { refused(); }
        return;
    }
    // SAFETY: the client thread owns the current connection and demo flags.
    if unsafe { cls.state != 2 } { return refused(); }
    if unsafe { cls.demoplayback != 0 } || (!include_verb && !has_args) { return; }
    // SAFETY: the active H2 stream is initialized; SZ_Print immediately
    // consumes each terminated token without taking ownership.
    unsafe {
        let message = &raw mut cls.message;
        MSG_WriteStringCmd(message, if include_verb { verb } else { Cmd_Args() });
        if include_verb && has_args {
            crate::sizebuf::SZ_Print(message, c" ".as_ptr());
            crate::sizebuf::SZ_Print(message, Cmd_Args());
        }
    }
}

crate::vm_export!(Host_Reconnect_f, Host_TryReconnect, reconnect());

/// # Safety
/// Call on the listen host thread with the local server and client ready
/// for a loopback connection and loading callbacks.
pub(crate) unsafe fn connect_local() -> VmResult<()> {
    // SAFETY: the literal survives teardown. Reconnect only on success.
    unsafe { connection::establish(c"local".as_ptr()) }?;
    unsafe { reconnect() }
}

/// # Safety
/// Run on the client thread with live rendering and teardown subsystems.
unsafe fn reconnect() -> VmResult<()> {
    use policy::Reconnect;
    // SAFETY: read current client state after resetting renderer particles.
    let action = unsafe {
        R_ClearParticles();
        policy::reconnect(crate::quakefs::oem.integer, cl.intermission, cls.demoplayback)
    };
    match action {
        // SAFETY: teardown runs without a live client borrow.
        Reconnect::Disconnect => return unsafe { disconnect() },
        Reconnect::KeepSignon => (),
        Reconnect::Begin => {
            // SAFETY: the callback may re-enter; reset signon only on success.
            unsafe { invoke(SCR_BeginLoadingPlaque) }?;
            unsafe { cls.signon = 0 };
        }
    }
    Ok(())
}

/// # Safety
/// Run in the client's connect command with initialized input, networking
/// and callback recovery. The requested address must be a live command token.
unsafe fn connect() -> VmResult<()> {
    // SAFETY: the client owns the loop cursor and key destination.
    unsafe {
        cls.demonum = -1;
        Key_SetDest(0);
    }
    // SAFETY: stop a live demo without retaining its state across callbacks.
    if unsafe { cls.demoplayback != 0 } {
        unsafe { stop_playback() }?;
        unsafe { disconnect() }?;
    }
    let mut name = [0; MAX_QPATH];
    // SAFETY: copy the terminated token to bounded, independent storage
    // before disconnect or a menu callback can replace the command.
    unsafe { q_strlcpy(name.as_mut_ptr(), Cmd_Argv(1), name.len()) };
    // Departing from HexenWorld removes the plaque. Disconnect before
    // raising it for the new handshake, including retries (#571).
    // SAFETY: only the stack name survives teardown and loading callbacks.
    if unsafe { cls.state == 2 } {
        unsafe { disconnect() }?;
    }
    unsafe { invoke(SCR_BeginLoadingPlaque) }?;
    // SAFETY: the terminated name outlives the diagnostic and both attempts.
    if unsafe { q_strcasecmp(name.as_ptr(), c"local".as_ptr()) } != 0 {
        status(unsafe { Host_TryConnecting(name.as_ptr()) })?;
    }
    unsafe { connection::establish(name.as_ptr()) }?;
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: the stack copy remains terminated across the attempt. Check
    // the live HW state before deciding whether to dismiss the plaque.
    unsafe {
        let host = core::ffi::CStr::from_ptr(name.as_ptr());
        if crate::cl_join::world_address(host).is_some() && HWCL_Active() == 0 {
            return invoke(SCR_EndLoadingPlaque);
        }
    }
    // SAFETY: the connection callback completed with client state installed.
    unsafe { reconnect() }
}

/// # Safety
/// Dispatch on the client thread with the requested address and VM recovery.
pub(crate) unsafe extern "C" fn Host_Connect_f() {
    // SAFETY: cancellation is observed by the command dispatcher on return.
    let _ = unsafe { connect() };
}

crate::vm_export!(CL_NextDemo, CL_TryNextDemo, next_demo());

/// # Safety
/// The client thread must own the demo loop with a stopped (-1) or in-range
/// cursor (including the end sentinel) and terminated demo slots.
pub(crate) unsafe fn next_demo() -> VmResult<()> {
    // SAFETY: the demo cursor is a C integer owned by this client.
    unsafe { CON_Printf(PRINT_DEVEL, c"CL_NextDemo: demonum=%d\n".as_ptr(), cls.demonum) };
    if unsafe { cls.demonum == -1 } {
        // SAFETY: static diagnostic without arguments.
        unsafe { CON_Printf(PRINT_DEVEL, c"CL_NextDemo: demonum == -1, not playing demos\n".as_ptr()) };
        return Ok(());
    }
    // SAFETY: the slot borrow ends at the wrap decision, before any callback.
    if policy::wrap(unsafe { cls.demonum }, unsafe { &*(&raw const cls.demos) }) {
        // SAFETY: the loop cursor and first slot belong to the client.
        unsafe {
            CON_Printf(PRINT_DEVEL, c"CL_NextDemo: Reached end of demo list, wrapping to start\n".as_ptr());
            cls.demonum = 0;
        }
        if unsafe { cls.demos[0][0] == 0 } {
            // SAFETY: publish the stopped cursor before disconnect can re-enter.
            unsafe {
                CON_Printf(PRINT_NORMAL, c"No demos listed with startdemos\n".as_ptr());
                cls.demonum = -1;
            }
            return unsafe { disconnect() };
        }
    }
    // SAFETY: the current index now selects a terminated slot. Pass only
    // its raw address to the print and retain nothing across the plaque.
    unsafe {
        CON_Printf(
            PRINT_DEVEL,
            c"CL_NextDemo: Playing demo #%d: '%s'\n".as_ptr(),
            cls.demonum,
            (&raw const cls.demos[cls.demonum as usize]).cast::<c_char>(),
        );
    }
    unsafe { invoke(SCR_BeginLoadingPlaque) }?;
    // Give the menu time to draw before loading the demo.
    let mut line = [0; MAX_DEMONAME + b"wait\nwait\nwait\nplaydemo \"\"\n".len()];
    // SAFETY: read the active slot anew after the callback. The local
    // command buffer has room for the longest terminated name and framing.
    unsafe {
        q_snprintf(
            line.as_mut_ptr(),
            line.len(),
            c"wait\nwait\nwait\nplaydemo \"%s\"\n".as_ptr(),
            (&raw const cls.demos[cls.demonum as usize]).cast::<c_char>(),
        );
        Cbuf_InsertText(line.as_ptr());
        cls.demonum += 1;
    }
    Ok(())
}

/// # Safety
/// Dispatch on the client thread with a live verb, terminated argument
/// tokens, initialized client cvars and an available command buffer.
pub(crate) unsafe extern "C" fn Host_Startdemos_f() {
    // SAFETY: client state records whether this is a dedicated host.
    if unsafe { dedicated() } {
        return;
    }
    // SAFETY: dispatch includes at least the verb.
    let mut count = unsafe { Cmd_Argc() } - 1;
    if count > MAX_DEMOS as i32 {
        count = MAX_DEMOS as i32;
        // SAFETY: count is the C integer expected by the format.
        unsafe { CON_Printf(PRINT_NORMAL, c"Max %i demos in demoloop\n".as_ptr(), count) };
    }
    // SAFETY: report the bounded argument count.
    unsafe { CON_Printf(PRINT_NORMAL, c"%i demo(s) in loop\n".as_ptr(), count) };
    for i in 0..count {
        // SAFETY: this token is terminated and distinct from the indexed
        // slot. c_char and u8 have the same byte layout. Both borrows end
        // before printing or dispatching another command.
        let valid = unsafe {
            let name = core::ffi::CStr::from_ptr(Cmd_Argv(i + 1));
            let slot = (&raw mut cls.demos[i as usize]).cast::<[u8; MAX_DEMONAME]>();
            policy::store_demo(name, &mut *slot)
        };
        if !valid {
            // SAFETY: invalidate the client-owned list and stop the loop.
            unsafe {
                CON_Printf(PRINT_NORMAL, c"Invalid or overlong demo name\n".as_ptr());
                cls.demos[0][0] = 0;
                cls.demonum = -1;
            }
            return;
        }
    }
    if count < MAX_DEMOS as i32 {
        // SAFETY: count is nonnegative and below the slot capacity.
        unsafe { cls.demos[count as usize][0] = 0 };
    }
    // SAFETY: the host thread owns server activity and client loop state.
    let (active, index, playback) = unsafe { (sv.active, cls.demonum, cls.demoplayback) };
    if !policy::start_loop(active, index, playback) {
        unsafe { cls.demonum = -1 };
        return;
    }
    // SAFETY: the menu command is static; the command buffer copies it.
    unsafe { cls.demonum = 0 };
    if unsafe { cl_startmenu.integer != 0 } {
        unsafe { Cbuf_InsertText(c"menu_main\n".as_ptr()) };
    }
    // SAFETY: the registered demo setting controls the new loop.
    if unsafe { cl_startdemos.integer == 0 } {
        unsafe { cls.demonum = -1 };
        return;
    }
    // SAFETY: the demo list is terminated or full; cancellation is terminal.
    let _ = unsafe { next_demo() };
}

/// # Safety
/// Dispatch with live client and listen-server teardown and demo loop state.
pub(crate) unsafe extern "C" fn Host_Demos_f() {
    // SAFETY: the client thread owns the host and loop state.
    if unsafe { dedicated() } {
        return;
    }
    if unsafe { cls.demonum == -1 } {
        unsafe { cls.demonum = 1 };
    }
    // SAFETY: no client borrows survive teardown. Only queue a demo if all
    // shutdown callbacks completed; the dispatcher handles cancellation.
    if unsafe { leave_game() }.is_ok() {
        let _ = unsafe { next_demo() };
    }
}

/// # Safety
/// Dispatch on the client thread with the demo and shutdown callbacks live.
pub(crate) unsafe extern "C" fn Host_Stopdemo_f() {
    // SAFETY: stop only active client playback; do not disconnect if the
    // stop callback failed. The dispatcher observes cancellation on return.
    if unsafe { !dedicated() && cls.demoplayback != 0 && stop_playback().is_ok() } {
        let _ = unsafe { disconnect() };
    }
}
