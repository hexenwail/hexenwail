// SPDX-License-Identifier: GPL-2.0-or-later
// Client print commands from hexen2/cl_cmd.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Args, Cmd_Argv};
use core::ffi::c_char;

extern "C" {
    fn SCR_CenterPrintNoLog(text: *const c_char);
}
use crate::libc_ffi::CON_Printf;
use crate::print_flags::{PRINT_NONOTIFY, PRINT_NORMAL};

const LIMIT: usize = 1024; // scr_centerstring, including the terminator

// Truncate before stripping lettering codes, not after. '@' stays
// literal in the console copy, unlike the service-message echo.
#[forbid(unsafe_code)]
fn copy_text(text: impl Iterator<Item = c_char>, log: bool, buf: &mut [c_char; LIMIT]) -> usize {
    let mut text = text.take(LIMIT - 1).peekable();
    let mut dst = 0;
    while let Some(ch) = text.next() {
        if log && ch == b'\\' as c_char
            && matches!(text.peek().map(|&b| b as u8), Some(b'1'..=b'4'))
        {
            text.next();
            continue;
        }
        buf[dst] = ch;
        dst += 1;
    }
    buf[dst] = 0;
    dst
}

// jsHexen2 builds the bag list out of many stuffcmd fragments. Preserve
// padding and text beyond MAX_ARGS; only unquote a single quoted token.
/// # Safety
/// Run on the engine thread with the current command's tokens and source live.
unsafe fn print(log: bool) {
    // SAFETY: The command dispatcher owns the token state until the next command.
    let argc = unsafe { Cmd_Argc() };
    if argc < 2 {
        // SAFETY: The command name is terminated, and the format matches it.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"usage: %s <text>\n".as_ptr(), Cmd_Argv(0));
        }
        return;
    }
    // SAFETY: Both accessors yield terminated text, including for empty args.
    // No engine call intervenes between selecting it and making the local copy.
    let args = unsafe {
        let mut args = Cmd_Args();
        if argc == 2 && *args == b'"' as c_char { args = Cmd_Argv(1); }
        args
    };
    // SAFETY: take_while stops polling at the first NUL; the range also
    // bounds reads for arguments too long to display.
    let text = (0..LIMIT - 1).map(|i| unsafe { *args.add(i) }).take_while(|&ch| ch != 0);
    let mut buf = [0; LIMIT];
    let dst = copy_text(text, log, &mut buf);
    if !log {
        // SAFETY: The local terminated copy survives reentrant screen calls.
        unsafe { SCR_CenterPrintNoLog(buf.as_ptr()) };
    } else if dst != 0 {
        // SAFETY: The format takes one string, never command text as a format.
        unsafe {
            CON_Printf(PRINT_NONOTIFY, c"%s\n".as_ptr(), buf.as_ptr());
        }
    }
}

/// # Safety
/// Called by the engine command dispatcher with live command arguments.
unsafe extern "C" fn centerprint() {
    // SAFETY: The dispatcher supplies the active token state.
    unsafe { print(false); }
}

/// # Safety
/// Called by the engine command dispatcher with live command arguments.
unsafe extern "C" fn logprint() {
    // SAFETY: The dispatcher supplies the active token state.
    unsafe { print(true); }
}

/// # Safety
/// Register once on the engine thread during command system startup.
#[no_mangle]
pub unsafe extern "C" fn CL_InitPrintCommands() {
    // SAFETY: Names and handlers are static and use the dispatcher ABI.
    unsafe {
        Cmd_AddCommand(c"centerprint".as_ptr(), Some(centerprint));
        Cmd_AddCommand(c"logprint".as_ptr(), Some(logprint));
    }
}
