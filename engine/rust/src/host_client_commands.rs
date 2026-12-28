// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cl_demo::stop_playback;
use crate::client_static::{cls, dedicated, MAX_DEMONAME, MAX_DEMOS};
use crate::cmd::{Cbuf_InsertText, Cmd_Argc, Cmd_Args, Cmd_Argv, Cmd_AddCommand};
use crate::cl_init::{cl_startmenu, cl_startdemos, cl_name, cl_color, cl_playerclass};
use crate::server_client_h2::{map::MAX_QPATH, sv, PRINT_DEVEL, PRINT_NORMAL};
use crate::strlcpy::q_strlcpy;
use crate::vm_callback::{invoke, status, VmResult};
use core::ffi::c_char;

#[path = "cl_connect.rs"]
mod connection;
#[path = "cl_receive.rs"]
pub(crate) mod receive;

extern "C" {
    fn Host_ClientIntermission() -> i32;
    #[cfg(feature = "cl_hw_serverdata")]
    fn HWCL_Active() -> i32;
    #[cfg(feature = "cl_hw_serverdata")]
    fn HWCL_ForwardCommand(text: *const c_char) -> i32;
    fn Key_SetDest(dest: i32);
    fn R_ClearParticles();
    fn SCR_BeginLoadingPlaque();
    fn CL_LoadCSProgs();
    fn SCR_EndLoadingPlaque();
    fn SCR_SetLoadingStatus(fmt: *const c_char, ...);
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
    #[cfg(feature = "cl_hw_serverdata")]
    fn q_strncasecmp(left: *const c_char, right: *const c_char, n: usize) -> i32;
    fn q_snprintf(text: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
    fn strpbrk(text: *const c_char, set: *const c_char) -> *mut c_char;
}

// A signon runs over loopback even in single player. Only remote joins
// advertise the protocol stages on the loading plaque.
crate::vm_export!(CL_SignonReply, CL_TrySignonReply, signon_reply());
unsafe fn signon_reply() -> VmResult<()> {
    extern "C" {
        fn va(fmt: *const c_char, ...) -> *mut c_char;
    }
    let local = cls.demoplayback != 0 || crate::net_dispatch_h2::NET_IsLocalConnection(cls.netcon.cast()) != 0;
    let command = |text| {
        let message = &raw mut cls.message;
        crate::msg_io::MSG_WriteByte(message, 4); // clc_stringcmd
        crate::msg_io::MSG_WriteString(message, text);
    };
    CON_Printf(PRINT_DEVEL, c"CL_SignonReply: %i\n".as_ptr(), cls.signon);
    match cls.signon {
        1 => {
            command(c"prespawn printcmds".as_ptr());
            SCR_SetLoadingStatus(if local { c"Spawning" } else { c"Signon 1/4: receiving entities" }.as_ptr());
        }
        2 => {
            // The server appends stage 2 after the last signon buffer.
            CON_Printf(PRINT_DEVEL, c"Signon received: %d static entities\n".as_ptr(), crate::cl_parse_h2::static_count());
            command(va(c"name \"%s\"\n".as_ptr(), cl_name.string));
            command(va(c"playerclass %i\n".as_ptr(), cl_playerclass.integer));
            command(va(c"color %i %i\n".as_ptr(), cl_color.integer >> 4, cl_color.integer & 15));
            command(c"spawn ".as_ptr());
            crate::sizebuf::SZ_Print(&raw mut cls.message, (&raw const cls.spawnparms).cast());
            SCR_SetLoadingStatus(if local { c"Spawning" } else { c"Signon 2/4: spawning" }.as_ptr());
        }
        3 => {
            command(c"begin".as_ptr());
            SCR_SetLoadingStatus(if local { c"Entering game" } else { c"Signon 3/4: entering game" }.as_ptr());
            crate::zone::Cache_Report();
        }
        4 => {
            invoke(SCR_EndLoadingPlaque)?;
            invoke(CL_LoadCSProgs)?;
        }
        _ => (),
    }
    Ok(())
}


crate::vm_export!(CL_Disconnect, CL_TryDisconnect, disconnect());

// Also reached from error recovery. Detach before shutdown: a listen
// server can itself request client teardown while dropping players.
pub(crate) unsafe fn disconnect() -> VmResult<()> {
    extern "C" {
        static cl_shifts: *mut u8;
        static cl_shift_bytes: usize;
        static cl_intermission: *mut i32;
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
        connection::cl_auto_h2_pending = 0;
        invoke(HWCL_Disconnect)?;
    }
    if Key_GetDest() == 2 { Key_EndChat(); }
    cl_shifts.write_bytes(0, cl_shift_bytes);
    R_ClearParticles();
    S_StopAllSounds(1);
    BGM_Stop();
    CDAudio_Stop();
    loading_stage = 0;
    if cls.demoplayback != 0 {
        stop_playback()?;
    } else if cls.state == 2 {
        if cls.demorecording != 0 { crate::cl_demo::CL_Stop_f(); }
        CON_Printf(PRINT_DEVEL, c"Sending clc_disconnect\n".as_ptr());
        let msg = &raw mut cls.message;
        crate::sizebuf::SZ_Clear(msg);
        crate::msg_io::MSG_WriteByte(msg, 2); // clc_disconnect
        crate::net_dispatch_h2::NET_SendUnreliableMessage(cls.netcon.cast(), msg);
        crate::sizebuf::SZ_Clear(msg);
        crate::net_dispatch_h2::NET_Close(cls.netcon.cast());
        cls.state = 1;
        crate::host_shutdown::shutdown_server(0)?;
        crate::host_copy::Host_RemoveGIPFiles(core::ptr::null());
    }
    cls.demoplayback = 0;
    cls.timedemo = 0;
    cls.signon = 0;
    *cl_intermission = 0;
    Ok(())
}

unsafe fn leave_game() -> VmResult<()> {
    disconnect()?;
    crate::host_shutdown::shutdown_server(0)
}

unsafe extern "C" fn disconnect_command() { let _ = leave_game(); }

pub(crate) unsafe fn init_forwarding() {
    Cmd_AddCommand(c"cmd".as_ptr(), Some(cmd));
    Cmd_AddCommand(c"disconnect".as_ptr(), Some(disconnect_command));
}

unsafe extern "C" fn cmd() { forward(false); }

pub(crate) unsafe fn forward_to_server() { forward(true); }

// A typed player command includes its verb. Explicit `cmd` forwards only
// the untouched argument tail, including quotes and internal spacing.
unsafe fn forward(include_verb: bool) {
    let verb = Cmd_Argv(0);
    let has_args = Cmd_Argc() > 1;
    let refused = || CON_Printf(PRINT_NORMAL, c"Can't \"%s\", not connected\n".as_ptr(), verb);
    #[cfg(feature = "cl_hw_serverdata")]
    if HWCL_Active() != 0 {
        // HW owns the connection even during the handshake. Never queue a
        // rejected command on the dormant Hexen II connection.
        if !include_verb && !has_args { return; }
        let mut line = [0; crate::client_static::COMMAND_SIZE];
        if include_verb && has_args && *Cmd_Args() != 0 {
            q_snprintf(line.as_mut_ptr(), line.len(), c"%s %s".as_ptr(), verb, Cmd_Args());
        } else {
            q_strlcpy(line.as_mut_ptr(), if include_verb { verb } else { Cmd_Args() }, line.len());
        }
        if HWCL_ForwardCommand(line.as_ptr()) == 0 { refused(); }
        return;
    }
    if cls.state != 2 { return refused(); }
    if cls.demoplayback != 0 || (!include_verb && !has_args) { return; }
    let message = &raw mut cls.message;
    crate::msg_io::MSG_WriteByte(message, 4); // clc_stringcmd
    if include_verb {
        crate::sizebuf::SZ_Print(message, verb);
        if has_args { crate::sizebuf::SZ_Print(message, c" ".as_ptr()); }
    }
    if has_args { crate::sizebuf::SZ_Print(message, Cmd_Args()); }
}

crate::vm_export!(Host_Reconnect_f, Host_TryReconnect, reconnect());

pub(crate) unsafe fn connect_local() -> VmResult<()> {
    connection::establish(c"local".as_ptr())?;
    reconnect()
}

unsafe fn reconnect() -> VmResult<()> {
    R_ClearParticles();
    if crate::quakefs::oem.integer != 0 && Host_ClientIntermission() == 9 {
        // Matrox m3D bundle ending.
        return disconnect();
    }
    // Do not drop signon during cross-map demo playback.
    if cls.demoplayback == 0 {
        invoke(SCR_BeginLoadingPlaque)?;
        cls.signon = 0;
    }
    Ok(())
}

unsafe fn connect() -> VmResult<()> {
    cls.demonum = -1;
    Key_SetDest(0);
    if cls.demoplayback != 0 {
        stop_playback()?;
        disconnect()?;
    }
    let mut name = [0; MAX_QPATH];
    q_strlcpy(name.as_mut_ptr(), Cmd_Argv(1), name.len());
    // Departing from HexenWorld removes the plaque. Disconnect before
    // raising it for the new handshake, including retries (#571).
    if cls.state == 2 {
        disconnect()?;
    }
    invoke(SCR_BeginLoadingPlaque)?;
    if q_strcasecmp(name.as_ptr(), c"local".as_ptr()) != 0 {
        SCR_SetLoadingStatus(c"Connecting to %s...".as_ptr(), name.as_ptr());
    }
    connection::establish(name.as_ptr())?;
    #[cfg(feature = "cl_hw_serverdata")]
    if q_strncasecmp(name.as_ptr(), c"hw://".as_ptr(), 5) == 0 && HWCL_Active() == 0 {
        return invoke(SCR_EndLoadingPlaque);
    }
    reconnect()
}

pub(crate) unsafe extern "C" fn Host_Connect_f() {
    let _ = connect();
}

crate::vm_export!(CL_NextDemo, CL_TryNextDemo, next_demo());

pub(crate) unsafe fn next_demo() -> VmResult<()> {
    CON_Printf(
        PRINT_DEVEL,
        c"CL_NextDemo: demonum=%d\n".as_ptr(),
        cls.demonum,
    );
    if cls.demonum == -1 {
        CON_Printf(
            PRINT_DEVEL,
            c"CL_NextDemo: demonum == -1, not playing demos\n".as_ptr(),
        );
        return Ok(());
    }
    if cls.demonum == MAX_DEMOS as i32 || cls.demos[cls.demonum as usize][0] == 0 {
        CON_Printf(
            PRINT_DEVEL,
            c"CL_NextDemo: Reached end of demo list, wrapping to start\n".as_ptr(),
        );
        cls.demonum = 0;
        if cls.demos[0][0] == 0 {
            CON_Printf(PRINT_NORMAL, c"No demos listed with startdemos\n".as_ptr());
            cls.demonum = -1;
            return disconnect();
        }
    }
    CON_Printf(
        PRINT_DEVEL,
        c"CL_NextDemo: Playing demo #%d: '%s'\n".as_ptr(),
        cls.demonum,
        cls.demos[cls.demonum as usize].as_ptr(),
    );
    invoke(SCR_BeginLoadingPlaque)?;
    // Give the menu time to draw before loading the demo.
    let mut line = [0; MAX_DEMONAME + b"wait\nwait\nwait\nplaydemo \"\"\n".len()];
    q_snprintf(
        line.as_mut_ptr(),
        line.len(),
        c"wait\nwait\nwait\nplaydemo \"%s\"\n".as_ptr(),
        cls.demos[cls.demonum as usize].as_ptr(),
    );
    Cbuf_InsertText(line.as_ptr());
    cls.demonum += 1;
    Ok(())
}

pub(crate) unsafe extern "C" fn Host_Startdemos_f() {
    if dedicated() {
        return;
    }
    let mut count = Cmd_Argc() - 1;
    if count > MAX_DEMOS as i32 {
        count = MAX_DEMOS as i32;
        CON_Printf(PRINT_NORMAL, c"Max %i demos in demoloop\n".as_ptr(), count);
    }
    CON_Printf(PRINT_NORMAL, c"%i demo(s) in loop\n".as_ptr(), count);
    for i in 0..count {
        let name = Cmd_Argv(i + 1);
        if !strpbrk(name, c"\"\r\n".as_ptr()).is_null()
            || q_strlcpy(cls.demos[i as usize].as_mut_ptr(), name, MAX_DEMONAME) >= MAX_DEMONAME
        {
            CON_Printf(PRINT_NORMAL, c"Invalid or overlong demo name\n".as_ptr());
            cls.demos[0][0] = 0;
            cls.demonum = -1;
            return;
        }
    }
    if count < MAX_DEMOS as i32 {
        cls.demos[count as usize][0] = 0;
    }
    if sv.active != 0 || cls.demonum == -1 || cls.demoplayback != 0 {
        cls.demonum = -1;
        return;
    }
    cls.demonum = 0;
    if cl_startmenu.integer != 0 {
        Cbuf_InsertText(c"menu_main\n".as_ptr());
    }
    if cl_startdemos.integer == 0 {
        cls.demonum = -1;
        return;
    }
    let _ = next_demo();
}

pub(crate) unsafe extern "C" fn Host_Demos_f() {
    if dedicated() {
        return;
    }
    if cls.demonum == -1 {
        cls.demonum = 1;
    }
    if leave_game().is_ok() {
        let _ = next_demo();
    }
}

pub(crate) unsafe extern "C" fn Host_Stopdemo_f() {
    if !dedicated() && cls.demoplayback != 0 && stop_playback().is_ok() {
        let _ = disconnect();
    }
}
