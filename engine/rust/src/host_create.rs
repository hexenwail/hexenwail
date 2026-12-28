// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::edict_h2::Edict;
use crate::pr_records::{Function, Program};
use crate::server_client_h2::{sv, sv_globals, svs, PRINT_NORMAL};
use core::ffi::{c_char, CStr};
use core::ptr;

#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_Argc, Cmd_Argv};
#[cfg(feature = "engine_storage")]
use crate::{host_rules::skill, server_client_h2::pr_functions};

const MAXCMDLINE: usize = 256;
const PREFIX: &[u8] = b">create ";

extern "C" {
    static mut progs: *const Program;
    static mut key_lines: [[c_char; MAXCMDLINE]; 32];
    static mut edit_line: i32;
    static mut key_linepos: i32;
    static mut ignore_precache: i32;
    static mut r_origin: [f32; 3];
    static mut vpn: [f32; 3];
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn ED_FindFunctioni(name: *const c_char) -> *mut Function;
    fn PR_GetString(offset: i32) -> *const c_char;
    fn Host_TryAllocEdict(out: *mut *mut Edict) -> i32;
    #[cfg(not(feature = "cmd"))]
    fn Cmd_Argc() -> i32;
    #[cfg(not(feature = "cmd"))]
    fn Cmd_Argv(index: i32) -> *const c_char;
    #[cfg(not(feature = "engine_storage"))]
    static mut skill: crate::cvar::CvarC;
    #[cfg(not(feature = "engine_storage"))]
    static mut pr_functions: *mut Function;
}

// The edit line is shorter than a possible QC function name. Reserve space
// for the prompt and terminator before comparing or copying any characters.
unsafe fn lookup(name: *const c_char) -> Option<*mut Function> {
    let exact = ED_FindFunctioni(name);
    if !exact.is_null() {
        return Some(exact);
    }
    let prefix = CStr::from_ptr(name).to_bytes();
    let mut common = MAXCMDLINE - PREFIX.len() - 1;
    let mut found: Option<(*mut Function, *const c_char)> = None;
    let mut multiple = false;
    for i in 0..(*progs).functions {
        let func = pr_functions.add(i as usize);
        let candidate = PR_GetString((*func).name);
        let bytes = CStr::from_ptr(candidate).to_bytes();
        if bytes.len() < prefix.len() || !bytes[..prefix.len()].eq_ignore_ascii_case(prefix) {
            continue;
        }
        if let Some((_, previous)) = found {
            if !multiple {
                CON_Printf(PRINT_NORMAL, c"   %s\n".as_ptr(), previous);
                multiple = true;
            }
            CON_Printf(PRINT_NORMAL, c"   %s\n".as_ptr(), candidate);
            let mut n = 0;
            while n < common {
                let a = *candidate.add(n) as u8;
                if a == 0 || !a.eq_ignore_ascii_case(&(*previous.add(n) as u8)) {
                    break;
                }
                n += 1;
            }
            common = n;
        }
        found = Some((func, candidate));
    }
    let Some((func, last)) = found else {
        CON_Printf(PRINT_NORMAL, c"Could not find spawn function\n".as_ptr());
        return None;
    };
    if !multiple {
        return Some(func);
    }
    let line = (&raw mut key_lines[edit_line as usize]).cast::<u8>();
    ptr::copy_nonoverlapping(PREFIX.as_ptr(), line, PREFIX.len());
    ptr::copy_nonoverlapping(last.cast::<u8>(), line.add(PREFIX.len()), common);
    *line.add(PREFIX.len() + common) = 0;
    key_linepos = (PREFIX.len() + common) as i32;
    None
}

#[no_mangle]
pub unsafe extern "C" fn Host_Create_f() {
    if sv.active == 0 {
        CON_Printf(PRINT_NORMAL, c"server is not active!\n".as_ptr());
        return;
    }
    if svs.maxclients != 1 || skill.integer > 2 {
        CON_Printf(PRINT_NORMAL, c"can't cheat anymore!\n".as_ptr());
        return;
    }
    if Cmd_Argc() == 1 {
        CON_Printf(PRINT_NORMAL, c"create <quake-ed spawn function>\n".as_ptr());
        return;
    }
    let Some(func) = lookup(Cmd_Argv(1)) else {
        return;
    };
    let name = PR_GetString((*func).name);
    CON_Printf(PRINT_NORMAL, c"Executing %s...\n".as_ptr(), name);
    let mut ent = ptr::null_mut();
    if Host_TryAllocEdict(&mut ent) != 0 {
        return;
    }
    (*ent).v.classname = (*func).name;
    for i in 0..3 {
        let pos = r_origin[i] + vpn[i] * 80.0;
        (*ent).v.origin[i] = pos;
        (*ent).v.absmin[i] = pos - 16.0;
        (*ent).v.absmax[i] = pos + 16.0;
    }
    *sv_globals.self_entity = (ent as usize).wrapping_sub(sv.map.edicts as usize) as i32;
    ignore_precache = 1;
    let _ = crate::vm_callback::execute(func.offset_from(pr_functions) as i32, name);
    ignore_precache = 0;
}
