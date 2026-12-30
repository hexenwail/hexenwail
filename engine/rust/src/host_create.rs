// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

#[forbid(unsafe_code)]
mod spawn {
    use super::{c_char, Edict, MAXCMDLINE, PREFIX};

    pub(super) fn matches(name: &[u8], prefix: &[u8]) -> bool {
        name.get(..prefix.len()).is_some_and(|head| head.eq_ignore_ascii_case(prefix))
    }

    pub(super) fn common(a: &[u8], b: &[u8], limit: usize) -> usize {
        a.iter().zip(b).take(limit).take_while(|(x, y)| x.eq_ignore_ascii_case(y)).count()
    }

    pub(super) fn complete(line: &mut [c_char; MAXCMDLINE], name: &[u8]) -> i32 {
        let end = PREFIX.len() + name.len();
        for (dst, &src) in line[..end].iter_mut().zip(PREFIX.iter().chain(name)) {
            *dst = src as c_char;
        }
        line[end] = 0;
        end as i32
    }

    pub(super) fn place(ent: &mut Edict, class: i32, origin: [f32; 3], forward: [f32; 3]) {
        ent.v.classname = class;
        for i in 0..3 {
            let pos = origin[i] + forward[i] * 80.0;
            ent.v.origin[i] = pos;
            ent.v.absmin[i] = pos - 16.0;
            ent.v.absmax[i] = pos + 16.0;
        }
    }
}

/// # Safety
/// The host owns the active program, function and string tables, and console
/// edit ring. `name` is a terminated command argument. Printing completions
/// must not unload the program or replace the current command.
unsafe fn lookup(name: *const c_char) -> Option<*mut Function> {
    // SAFETY: exact lookup consumes the live command argument synchronously.
    let exact = unsafe { ED_FindFunctioni(name) };
    if !exact.is_null() {
        return Some(exact);
    }
    // Leave room for the prompt and terminator even for very long QC names.
    let mut common = MAXCMDLINE - PREFIX.len() - 1;
    let mut found: Option<(*mut Function, *const c_char)> = None;
    let mut multiple = false;
    // SAFETY: the loaded program supplies the count of its function table.
    let count = unsafe { (*progs).functions };
    for i in 0..count {
        // SAFETY: i is in the program table; each name is a VM string handle.
        let (func, candidate) = unsafe {
            let func = pr_functions.add(i as usize);
            (func, PR_GetString((*func).name))
        };
        // SAFETY: both strings are live until at least the next host call.
        let (bytes, prefix) = unsafe { (CStr::from_ptr(candidate), CStr::from_ptr(name)) };
        if !spawn::matches(bytes.to_bytes(), prefix.to_bytes()) {
            continue;
        }
        if let Some((_, previous)) = found {
            // SAFETY: the last match is also a string from this program.
            let prior = unsafe { CStr::from_ptr(previous) };
            common = spawn::common(bytes.to_bytes(), prior.to_bytes(), common);
            if !multiple {
                // SAFETY: %s consumes the previous match before returning.
                unsafe { CON_Printf(PRINT_NORMAL, c"   %s\n".as_ptr(), previous) };
                multiple = true;
            }
            // SAFETY: only the VM string pointer, not a borrow, crosses the call.
            unsafe { CON_Printf(PRINT_NORMAL, c"   %s\n".as_ptr(), candidate) };
        }
        found = Some((func, candidate));
    }
    let Some((func, last)) = found else {
        // SAFETY: the diagnostic is literal and consumes no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Could not find spawn function\n".as_ptr()) };
        return None;
    };
    if !multiple {
        return Some(func);
    }
    // SAFETY: the console owns the selected line, separate from the program.
    // No callback runs while completion has exclusive access to the line.
    let (line, last) = unsafe {
        (&mut *(&raw mut key_lines[edit_line as usize]), CStr::from_ptr(last).to_bytes())
    };
    let end = spawn::complete(line, &last[..common]);
    // SAFETY: publish the cursor only after writing the terminator.
    unsafe { key_linepos = end };
    None
}

/// # Safety
/// Run on the host thread with the command, renderer view and (when active)
/// program described by `lookup`. Allocation and execution must catch VM
/// aborts below this frame so the precache override can always be cleared.
#[no_mangle]
pub unsafe extern "C" fn Host_Create_f() {
    // SAFETY: host-thread scalar reads and literal diagnostics.
    if unsafe { sv.active == 0 } {
        // SAFETY: fixed diagnostic, no format arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"server is not active!\n".as_ptr()) };
        return;
    }
    // SAFETY: the active host initialized the server and skill cvar.
    if unsafe { svs.maxclients != 1 || skill.integer > 2 } {
        // SAFETY: fixed diagnostic, no format arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"can't cheat anymore!\n".as_ptr()) };
        return;
    }
    // SAFETY: this command owns the current argument frame.
    if unsafe { Cmd_Argc() } == 1 {
        // SAFETY: fixed diagnostic, no format arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"create <quake-ed spawn function>\n".as_ptr()) };
        return;
    }
    // SAFETY: argument 1 exists and the active program is stable for lookup.
    let Some(func) = (unsafe { lookup(Cmd_Argv(1)) }) else {
        return;
    };
    // SAFETY: lookup returned a member of pr_functions. Resolve the index and
    // class before allocation; do not retain a function borrow across it.
    let (index, class, name) = unsafe {
        let class = (*func).name;
        (func.offset_from(pr_functions) as i32, class, PR_GetString(class))
    };
    // SAFETY: name is a terminated program string matching %s.
    unsafe { CON_Printf(PRINT_NORMAL, c"Executing %s...\n".as_ptr(), name) };
    let mut ent = ptr::null_mut();
    // SAFETY: the checked allocator publishes an edict only on success.
    if unsafe { Host_TryAllocEdict(&mut ent) } != 0 {
        return;
    }
    // SAFETY: the new edict is exclusively ours until QC executes. The
    // renderer vectors are host globals disjoint from the edict arena.
    unsafe { spawn::place(&mut *ent, class, r_origin, vpn) };
    // SAFETY: self is a VM byte offset into the active map's edict arena.
    unsafe {
        *sv_globals.self_entity = (ent as usize).wrapping_sub(sv.map.edicts as usize) as i32;
        ignore_precache = 1;
    }
    // SAFETY: this program owns the index and name. Even cancellation returns
    // here, with no outstanding edict or program borrow.
    let _ = unsafe { crate::vm_callback::execute(index, name) };
    // SAFETY: host-thread storage outlives the VM callback.
    unsafe { ignore_precache = 0 };
}
