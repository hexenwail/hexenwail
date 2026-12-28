// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{
    Cbuf_Execute, Cbuf_Init, Cbuf_InsertText, Cmd_ExecuteString, Cmd_Init, Cmd_StuffCmds_f,
    SRC_COMMAND,
};
use crate::host_frame::{host_initialized, host_parms};
use crate::server_client_h2::{sv, PRINT_DEVEL, PRINT_NORMAL};
use core::ffi::{c_char, c_int};

extern "C" {
    fn COM_Init();
    fn PR_Init();
    fn Mod_Init();
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn puts(text: *const c_char) -> c_int;
}

#[no_mangle]
pub unsafe extern "C" fn Host_Init() {
    crate::zone::Memory_Init((*host_parms).membase, (*host_parms).memsize);
    Cbuf_Init();
    Cmd_Init();
    COM_Init();
    crate::sv_main_init::SV_Init();
    crate::quakefs::FS_Init();
    crate::host_copy::Host_RemoveGIPFiles(core::ptr::null());
    crate::host_rules::Host_InitLocal();
    PR_Init();
    Mod_Init();
    crate::net_lifecycle_h2::NET_Init();

    CON_Printf(
        PRINT_DEVEL,
        c"Heap: %.0f MiB\n".as_ptr(),
        f64::from((*host_parms).memsize) / (1024.0 * 1024.0),
    );
    crate::sv_main_spawn::Host_MarkLevelMemory();
    host_initialized = 1;
    CON_Printf(
        PRINT_NORMAL,
        c"\n===== Hexen II dedicated server initialized ======\n\n".as_ptr(),
    );

    // Run the server script before +commands so the command line wins.
    crate::cvar::Cvar_UnlockAll();
    Cbuf_InsertText(c"exec server.cfg\n".as_ptr());
    Cbuf_Execute();
    Cmd_StuffCmds_f();
    Cbuf_Execute();
    if sv.active == 0 {
        Cmd_ExecuteString(c"map demo1".as_ptr(), SRC_COMMAND);
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Shutdown() {
    static mut DOWN: bool = false;
    if DOWN {
        puts(c"recursive shutdown".as_ptr());
        return;
    }
    DOWN = true;
    crate::net_lifecycle_h2::NET_Shutdown();
    crate::debuglog::LOG_Close();
}

const TERMINAL: u32 = 1;
const LOG: u32 = 2;

// Decide before traversing the C varargs: developer diagnostics can be hot.
#[no_mangle]
pub unsafe extern "C" fn Host_PrintTargets(flags: u32) -> u32 {
    use crate::debuglog::{con_debuglog, LOG_DEVEL};
    if flags & PRINT_DEVEL != 0 && crate::host_rules::developer.integer == 0 {
        return if con_debuglog & LOG_DEVEL != 0 { LOG } else { 0 };
    }
    TERMINAL | if con_debuglog != 0 { LOG } else { 0 }
}

#[no_mangle]
pub unsafe extern "C" fn Host_PrintText(targets: u32, text: *const c_char) {
    extern "C" {
        fn Sys_PrintTerm(text: *const c_char);
    }
    if targets & TERMINAL != 0 {
        Sys_PrintTerm(text);
    }
    if targets & LOG != 0 {
        crate::debuglog::LOG_Print(text);
    }
}
