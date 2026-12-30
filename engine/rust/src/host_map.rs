// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::host_rules::{coop, deathmatch};
use crate::server_client_h2::{map::MAX_QPATH, sv, svs, PRINT_NORMAL};
use crate::strlcpy::q_strlcpy;
use crate::sv_settings_h2::{info_mask, info_mask2};
#[cfg(not(feature = "h2ded_target"))]
use crate::vm_callback::invoke;
use crate::vm_callback::VmResult;
use core::ffi::c_char;
use core::ptr::null;

#[cfg(not(feature = "h2ded_target"))]
use crate::client_static::cls;

extern "C" {
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn PR_LatchGamecode();
}

#[cfg(not(feature = "h2ded_target"))]
extern "C" {
    fn Key_SetDest(dest: i32);
    fn SCR_BeginLoadingPlaque();
    fn SCR_SetLoadingStatus(format: *const c_char, ...);
    static mut cl_playerclass: crate::cvar::CvarC;
    static mut loading_stage: i32;
}

#[forbid(unsafe_code)]
mod policy {
    pub(super) fn campaign_mask(coop: i32, deathmatch: i32) -> u32 {
        if coop == 0 && deathmatch != 0 { 1 << 31 } else { 0 }
    }

    #[cfg(not(feature = "h2ded_target"))]
    pub(super) fn needs_paladin(clients: i32, coop: i32, deathmatch: i32, class: i32, value: f32) -> bool {
        clients == 1 && coop == 0 && deathmatch == 0
            && (!(1..=5).contains(&class) || value != class as f32)
    }

    #[cfg(not(feature = "h2ded_target"))]
    pub(super) enum Autoload {
        Prompt,
        WhenDead,
        Always,
    }

    #[cfg(not(feature = "h2ded_target"))]
    pub(super) fn autoload(mode: f32) -> Autoload {
        if mode < 2.0 {
            Autoload::Prompt
        } else if mode < 3.0 {
            Autoload::WhenDead
        } else {
            Autoload::Always
        }
    }
}

/// # Safety
/// Run on the host thread with initialized console and client/server storage.
/// The connected or active level names must be terminated while displayed.
unsafe fn current_level() {
    // SAFETY: fixed console diagnostic with no variadic arguments.
    unsafe { CON_Printf(PRINT_NORMAL, c"map <levelname>: start a new server\n".as_ptr()) };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the listen client's state is live on the command thread.
    if !unsafe { crate::client_static::dedicated() } {
        // SAFETY: consume the connected map pointer before any other callback.
        let map = unsafe { crate::cl_storage::connected_map() };
        if !map.is_null() {
            // SAFETY: both client strings are live, matching the two %s slots.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL,
                    c"Current level: %s [ %s ]\n".as_ptr(),
                    (&raw const crate::cl_storage::cl.level_name).cast::<c_char>(),
                    map,
                );
            }
        }
        return;
    }
    // SAFETY: only an active server has a world edict to query.
    if unsafe { sv.active != 0 } {
        // SAFETY: the level title and map name are consumed synchronously.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"Current level: %s [ %s ]\n".as_ptr(),
                crate::sv_main_inv::SV_GetLevelname(),
                (&raw const sv.name).cast::<c_char>(),
            );
        }
    }
}

/// # Safety
/// Run after a successful listen spawn with current command tokens. Dispatch
/// may replace the tokens and all client state; retain no engine borrows.
#[cfg(not(feature = "h2ded_target"))]
unsafe fn connect_local() -> VmResult<()> {
    use crate::strlcat::q_strlcat;
    // SAFETY: the host owns the persistent client buffer. Clear the entire
    // array as before, retaining only its raw address and capacity.
    let (args, capacity) = unsafe {
        loading_stage = 2;
        let args = &raw mut cls.spawnparms;
        args.write_bytes(0, 1);
        (args.cast::<c_char>(), core::mem::size_of_val(&*args))
    };
    // SAFETY: bounded concatenation consumes the current token immediately.
    for i in 2..unsafe { Cmd_Argc() } {
        unsafe {
            q_strlcat(args, Cmd_Argv(i), capacity);
            q_strlcat(args, c" ".as_ptr(), capacity);
        }
    }
    // SAFETY: the static command survives retokenization and reentrant signon.
    unsafe { crate::cmd::execute_string(c"connect local".as_ptr(), SRC_COMMAND) }
}

/// # Safety
/// Dispatch a local map command with a level argument on the host thread.
/// No VM, client, command-token or filesystem borrows may survive a transition.
unsafe fn start() -> VmResult<()> {
    #[cfg(not(feature = "h2ded_target"))]
    {
        // SAFETY: stop demo cycling before disconnect calls into the live VM.
        unsafe { cls.demonum = -1 };
        unsafe { crate::host_client_commands::disconnect()? };
        // SAFETY: main thread, before replacing the server's save files.
        #[cfg(not(target_arch = "wasm32"))]
        unsafe { crate::host_async::Host_WaitForSaveThread() };
    }
    // SAFETY: shutdown may clear sv or cancel; no old map addresses survive.
    unsafe { crate::host_shutdown::shutdown_server(0)? };
    #[cfg(not(feature = "h2ded_target"))]
    {
        // SAFETY: live listen UI. Draw through the checked trampoline before
        // fetching the map token for the synchronous loading status formatter.
        unsafe {
            Key_SetDest(0); // key_game
            invoke(SCR_BeginLoadingPlaque)?;
            SCR_SetLoadingStatus(c"Loading map %s".as_ptr(), Cmd_Argv(1));
        }
    }
    let mut name = [0; MAX_QPATH];
    // SAFETY: copy the current token to disjoint storage before callbacks.
    unsafe { q_strlcpy(name.as_mut_ptr(), Cmd_Argv(1), name.len()) };
    // Only `map` starts a campaign. Hub transitions, restarts and loads stay
    // on the originally selected gamecode (#737).
    // SAFETY: the command thread owns campaign globals and registered cvars.
    unsafe {
        info_mask = 0;
        info_mask2 = policy::campaign_mask(coop.integer, deathmatch.integer);
        svs.serverflags = 0;
        PR_LatchGamecode();
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: sample the current cvars by value after latching, never borrow
    // their backing storage across the console and cvar callbacks.
    let reset_class = unsafe {
        policy::needs_paladin(
            svs.maxclients, coop.integer, deathmatch.integer,
            cl_playerclass.integer, cl_playerclass.value,
        )
    };
    #[cfg(not(feature = "h2ded_target"))]
    if reset_class {
        // Console maps bypass the class menu; worldspawn precaches before signon.
        // SAFETY: static diagnostic and registered cvar name on the host thread.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"Invalid single-player class; using Paladin.\n".as_ptr());
            crate::cvar::Cvar_SetValue(c"_cl_playerclass".as_ptr(), 1.0);
        }
    }
    // SAFETY: local name survives the checked spawn; null means no startspot.
    unsafe { crate::sv_main_spawn::spawn_server(name.as_ptr(), null())? };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: inspect the newly spawned state only after checked success.
    if unsafe { sv.active == 0 } {
        // SAFETY: failed spawn leaves the console visible; give it focus too.
        unsafe { Key_SetDest(1) }; // key_console
    } else if !unsafe { crate::client_static::dedicated() } {
        // SAFETY: active listen host; no borrow survives local dispatch.
        unsafe { connect_local()? };
    }
    Ok(())
}

/// # Safety
/// Invoke on the host command thread with live tokens and no outstanding
/// engine borrows. The command dispatcher propagates cancellation on return.
#[no_mangle]
pub unsafe extern "C" fn Host_Map_f() {
    // SAFETY: query tokens and source before entering any callbacks.
    let (argc, source) = unsafe { (Cmd_Argc(), cmd_source) };
    if argc < 2 {
        // SAFETY: the initialized console can display the current level.
        unsafe { current_level() };
    } else if source == SRC_COMMAND {
        // SAFETY: local map command. Cmd_TryInvoke propagates any failure.
        let _ = unsafe { start() };
    }
}

#[cfg(not(feature = "h2ded_target"))]
/// # Safety
/// Run on the active listen host's command thread. `lastsave` must be
/// terminated and the single-player client must have its live edict when
/// checking health. The modal loop may reenter the engine; retain no borrows.
pub(crate) unsafe fn autoload() -> VmResult<bool> {
    use policy::Autoload;
    use crate::fs_bases::MAKEPATH_USERDIR;
    use crate::host_rules::sv_autoload;
    use crate::quakestore::PATH_MAX;
    extern "C" {
        fn va(format: *const c_char, ...) -> *mut c_char;
        fn Sys_FileType(path: *const c_char) -> i32;
        #[cfg(feature = "vm_callbacks")]
        fn Host_TryModalMessage(message: *const c_char, timeout: f32, answer: *mut i32) -> i32;
        #[cfg(not(feature = "vm_callbacks"))]
        fn SCR_ModalMessage(message: *const c_char, timeout: f32) -> i32;
    }
    // SAFETY: the save slot is embedded in static sv; retain its address,
    // never a reference into it, across the wait and any modal callbacks.
    let slot = unsafe { (&raw mut sv.map.lastsave).cast::<c_char>() };
    if unsafe {
        sv_autoload.value == 0.0 || *slot == 0 || svs.maxclients != 1
            || crate::cl_storage::cl.intermission != 0
    } {
        return Ok(false);
    }
    // SAFETY: main-thread wait before accessing the save directory.
    #[cfg(not(target_arch = "wasm32"))]
    unsafe { crate::host_async::Host_WaitForSaveThread() };
    // Loading a missing slot would abort the frame. Forget stale saves and
    // fall back to the normal map transition instead (#410).
    let mut path = [0; PATH_MAX];
    let mut error = 0;
    // SAFETY: va consumes the live slot; the path builder consumes the
    // resulting scratch text immediately and writes within the local buffer.
    unsafe {
        crate::quakefs::FS_MakePath_BUF(
            MAKEPATH_USERDIR,
            &mut error,
            path.as_mut_ptr(),
            path.len(),
            va(c"%s/info.dat".as_ptr(), slot),
        );
    }
    // SAFETY: only a successful build supplies a terminated path.
    if error != 0 || unsafe { Sys_FileType(path.as_ptr()) } != 1 {
        // SAFETY: the host owns the embedded slot.
        unsafe { *slot = 0 };
        return Ok(false);
    }
    // SAFETY: re-read the current mode after the save wait and path lookup.
    match policy::autoload(unsafe { sv_autoload.value }) {
        Autoload::Prompt => {
            let prompt = c"Load last save? (y/n)";
            #[cfg(feature = "vm_callbacks")]
            let answer = {
                let mut answer = 0;
                // SAFETY: keep modal rendering and event recovery below Rust.
                // A cancelled prompt is neither a rejection nor a load request.
                crate::vm_callback::status(unsafe {
                    Host_TryModalMessage(prompt.as_ptr(), 0.0, &mut answer)
                })?;
                answer
            };
            // SAFETY: unchecked hosts must return normally or terminate.
            #[cfg(not(feature = "vm_callbacks"))]
            let answer = unsafe { SCR_ModalMessage(prompt.as_ptr(), 0.0) };
            if answer == 0 {
                // SAFETY: the embedded slot survives the modal event loop.
                unsafe { *slot = 0 };
                return Ok(false);
            }
        }
        Autoload::WhenDead => {
            // SAFETY: this mode alone needs the active single player's edict.
            if unsafe { (*(*svs.clients).edict).v.health > 0.0 } {
                return Ok(false);
            }
        }
        Autoload::Always => {}
    }
    // SAFETY: both formatters consume the live string; the command buffer
    // copies va's temporary text synchronously on this thread.
    unsafe {
        CON_Printf(PRINT_NORMAL, c"Autoloading %s...\n".as_ptr(), slot);
        crate::cmd::Cbuf_InsertText(va(c"load \"%s\"\n".as_ptr(), slot));
    }
    Ok(true)
}

/// # Safety
/// Run on the host command thread with live command tokens and, if active,
/// a loaded server. Release client, VM and save state before any callback.
unsafe fn change_level(hub: bool) -> VmResult<()> {
    use crate::host_reentry::{load_level, save_level};
    use crate::host_restart::old_svtime;
    use crate::vm_callback::host_error;
    extern "C" {
        fn q_snprintf(text: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
        #[cfg(not(feature = "h2ded_target"))]
        fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
        fn va(format: *const c_char, ...) -> *mut c_char;
    }
    // SAFETY: the command dispatcher installed the argument array.
    if unsafe { Cmd_Argc() } < 2 {
        let help = if hub {
            c"changelevel2 <levelname> : continue game on a new level in the unit\n"
        } else {
            c"changelevel <levelname> : continue game on a new level\n"
        };
        // SAFETY: both static help strings take no format arguments.
        unsafe { CON_Printf(PRINT_NORMAL, help.as_ptr()) };
        return Ok(());
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the listen command owns access to server and playback state.
    if unsafe { sv.active == 0 || cls.demoplayback != 0 } {
        // SAFETY: fixed diagnostic with no variadic arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Only the server may changelevel\n".as_ptr()) };
        return Ok(());
    }
    #[cfg(feature = "h2ded_target")]
    // SAFETY: dedicated hosts have no playback state to query.
    if unsafe { sv.active == 0 } {
        // SAFETY: fixed diagnostic with no variadic arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr()) };
        return Ok(());
    }
    let caller = if hub {
        c"Host_Changelevel2_f"
    } else {
        c"Host_Changelevel_f"
    };
    let mut name = [0; MAX_QPATH];
    // SAFETY: format the live argument into a bounded local buffer; the
    // filesystem consumes the terminated result with no output handle.
    let exists = unsafe {
        q_snprintf(name.as_mut_ptr(), name.len(), c"maps/%s.bsp".as_ptr(), Cmd_Argv(1));
        crate::quakefs::FS_FileExists(name.as_ptr(), core::ptr::null_mut())
    };
    if exists == 0 {
        // SAFETY: both strings survive formatting. The diagnostic consumes
        // va's scratch result before another call can replace it.
        let message = unsafe {
            va(c"%s: cannot find map %s".as_ptr(), caller.as_ptr(), name.as_ptr())
        };
        return unsafe { host_error(message) };
    }
    // SAFETY: copy the token before any callbacks can replace command storage.
    unsafe { q_strlcpy(name.as_mut_ptr(), Cmd_Argv(1), name.len()) };
    // Parm7 deaths in client.hc use changelevel back to the same map.
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: compare the terminated server name before entering autoload;
    // the local name survives any nested rendering and event dispatch.
    if unsafe { q_strcasecmp((&raw const sv.name).cast(), name.as_ptr()) == 0 && autoload()? } {
        return Ok(());
    }
    let mut spot = [0; MAX_QPATH];
    // SAFETY: query the live arguments again after a possible modal prompt.
    let start = if unsafe { Cmd_Argc() } > 2 {
        // SAFETY: bounded copy to a local array retained through load/spawn.
        unsafe { q_strlcpy(spot.as_mut_ptr(), Cmd_Argv(2), spot.len()) };
        spot.as_ptr()
    } else {
        null()
    };
    // SAFETY: save the active server's spawn globals before replacing the map.
    unsafe { crate::sv_main_inv::SV_SaveSpawnparms() };
    // SAFETY: native listen saves must finish before synchronous hub I/O.
    #[cfg(all(not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
    unsafe { crate::host_async::Host_WaitForSaveThread() };
    if hub {
        // SAFETY: preserve the departing server's time before save/load
        // callbacks. The local map and optional spot outlive both calls.
        unsafe { old_svtime = sv.time };
        if !unsafe { save_level(0)? } || unsafe { load_level(name.as_ptr(), start, 0)? } {
            return Ok(());
        }
    }
    // SAFETY: both strings remain local; cancellation stops before consulting
    // a potentially half-initialized server.
    unsafe { crate::sv_main_spawn::spawn_server(name.as_ptr(), start)? };
    // SAFETY: inspect the new server on this host thread.
    if unsafe { sv.active == 0 } {
        // SAFETY: consume the formatted, terminated diagnostic immediately.
        let message = unsafe {
            va(c"%s: cannot run map %s".as_ptr(), caller.as_ptr(), name.as_ptr())
        };
        return unsafe { host_error(message) };
    }
    if hub {
        // SAFETY: the fresh hub server now owns live VM and client slots.
        unsafe { crate::host_reentry::reenter(0, old_svtime, i32::from(!cfg!(feature = "h2ded_target")))? };
    }
    Ok(())
}

/// # Safety
/// Enter from the command dispatcher on the host thread without borrowed
/// server state. The dispatcher handles cancellation after this call returns.
#[no_mangle]
pub unsafe extern "C" fn Host_Changelevel_f() {
    // SAFETY: forward the dispatcher's command context for a regular transition.
    let _ = unsafe { change_level(false) };
}

/// # Safety
/// Enter from the command dispatcher on the host thread without borrowed
/// server or save state. The dispatcher handles cancellation on return.
#[no_mangle]
pub unsafe extern "C" fn Host_Changelevel2_f() {
    // SAFETY: forward the dispatcher's command context for a hub transition.
    let _ = unsafe { change_level(true) };
}
