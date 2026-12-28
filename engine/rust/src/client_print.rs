// SPDX-License-Identifier: GPL-2.0-or-later
// Client print commands from hexen2/cl_cmd.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Args, Cmd_Argv};
use core::ffi::c_char;

extern "C" {
    fn SCR_CenterPrintNoLog(text: *const c_char);
    fn CON_Printf(flags: u32, format: *const c_char, ...);
}

const LIMIT: usize = 1024; // scr_centerstring, including the terminator
const NONOTIFY: u32 = 8;

// jsHexen2 builds the bag list out of many stuffcmd fragments. Preserve
// padding and text beyond MAX_ARGS; only unquote a single quoted token.
unsafe fn print(log: bool) {
    let argc = Cmd_Argc();
    if argc < 2 {
        CON_Printf(0, c"usage: %s <text>\n".as_ptr(), Cmd_Argv(0));
        return;
    }
    let mut args = Cmd_Args();
    if argc == 2 && *args == b'"' as c_char { args = Cmd_Argv(1); }
    let mut buf = [0; LIMIT];
    let mut src = 0;
    let mut dst = 0;
    // Truncate before stripping lettering codes, not after. '@' stays
    // literal in the console copy, unlike the service-message echo.
    while src < LIMIT - 1 && *args.add(src) != 0 {
        let ch = *args.add(src);
        if log && ch == b'\\' as c_char && src + 1 < LIMIT - 1
            && matches!(*args.add(src + 1) as u8, b'1'..=b'4')
        {
            src += 2;
            continue;
        }
        buf[dst] = ch;
        dst += 1;
        src += 1;
    }
    if !log {
        SCR_CenterPrintNoLog(buf.as_ptr());
    } else if dst != 0 {
        CON_Printf(NONOTIFY, c"%s\n".as_ptr(), buf.as_ptr());
    }
}

unsafe extern "C" fn centerprint() { print(false); }
unsafe extern "C" fn logprint() { print(true); }

#[no_mangle]
pub unsafe extern "C" fn CL_InitPrintCommands() {
    Cmd_AddCommand(c"centerprint".as_ptr(), Some(centerprint));
    Cmd_AddCommand(c"logprint".as_ptr(), Some(logprint));
}
