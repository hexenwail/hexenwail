// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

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
    fn CL_Disconnect();
    fn Key_SetDest(dest: i32);
    fn SCR_BeginLoadingPlaque();
    fn SCR_SetLoadingStatus(format: *const c_char, ...);
    fn Host_ClientMapName() -> *const c_char;
    fn Host_ClientLevelName() -> *const c_char;
    fn Host_ClientIntermission() -> i32;
    static cl_playerclass: crate::cvar::CvarC;
    static mut loading_stage: i32;
}

unsafe fn current_level() {
    CON_Printf(
        PRINT_NORMAL,
        c"map <levelname>: start a new server\n".as_ptr(),
    );
    #[cfg(not(feature = "h2ded_target"))]
    if !crate::client_static::dedicated() {
        let map = Host_ClientMapName();
        if !map.is_null() {
            CON_Printf(
                PRINT_NORMAL,
                c"Current level: %s [ %s ]\n".as_ptr(),
                Host_ClientLevelName(),
                map,
            );
        }
        return;
    }
    if sv.active != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"Current level: %s [ %s ]\n".as_ptr(),
            crate::sv_main_inv::SV_GetLevelname(),
            (&raw const sv.name).cast::<c_char>(),
        );
    }
}

#[cfg(not(feature = "h2ded_target"))]
unsafe fn connect_local() -> VmResult<()> {
    use crate::strlcat::q_strlcat;
    loading_stage = 2;
    let args = &raw mut cls.spawnparms;
    let capacity = core::mem::size_of_val(&*args);
    args.write_bytes(0, 1);
    for i in 2..Cmd_Argc() {
        q_strlcat(args.cast(), Cmd_Argv(i), capacity);
        q_strlcat(args.cast(), c" ".as_ptr(), capacity);
    }
    crate::cmd::execute_string(c"connect local".as_ptr(), SRC_COMMAND)
}

unsafe fn start() -> VmResult<()> {
    #[cfg(not(feature = "h2ded_target"))]
    {
        cls.demonum = -1;
        invoke(CL_Disconnect)?;
        #[cfg(not(target_arch = "wasm32"))]
        crate::host_async::Host_WaitForSaveThread();
    }
    crate::host_shutdown::shutdown_server(0)?;
    #[cfg(not(feature = "h2ded_target"))]
    {
        Key_SetDest(0); // key_game
        invoke(SCR_BeginLoadingPlaque)?;
        SCR_SetLoadingStatus(c"Loading map %s".as_ptr(), Cmd_Argv(1));
    }
    let mut name = [0; MAX_QPATH];
    q_strlcpy(name.as_mut_ptr(), Cmd_Argv(1), name.len());
    // Only `map` starts a campaign. Hub transitions, restarts and loads stay
    // on the originally selected gamecode (#737).
    info_mask = 0;
    info_mask2 = if coop.integer == 0 && deathmatch.integer != 0 {
        1 << 31
    } else {
        0
    };
    svs.serverflags = 0;
    PR_LatchGamecode();
    #[cfg(not(feature = "h2ded_target"))]
    if svs.maxclients == 1
        && coop.integer == 0
        && deathmatch.integer == 0
        && (!(1..=5).contains(&cl_playerclass.integer)
            || cl_playerclass.value != cl_playerclass.integer as f32)
    {
        // Console maps bypass the class menu; worldspawn precaches before signon.
        CON_Printf(
            PRINT_NORMAL,
            c"Invalid single-player class; using Paladin.\n".as_ptr(),
        );
        crate::cvar::Cvar_SetValue(c"_cl_playerclass".as_ptr(), 1.0);
    }
    crate::sv_main_spawn::spawn_server(name.as_ptr(), null())?;
    #[cfg(not(feature = "h2ded_target"))]
    if sv.active == 0 {
        // The failed spawn leaves the console visible. Give it focus too.
        Key_SetDest(1); // key_console
    } else if !crate::client_static::dedicated() {
        connect_local()?;
    }
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn Host_Map_f() {
    if Cmd_Argc() < 2 {
        current_level();
    } else if cmd_source == SRC_COMMAND {
        // Cmd_TryInvoke propagates any pending failure after this frame returns.
        let _ = start();
    }
}

#[cfg(not(feature = "h2ded_target"))]
pub(crate) unsafe fn autoload() -> bool {
    use crate::fs_bases::MAKEPATH_USERDIR;
    use crate::host_rules::sv_autoload;
    use crate::quakestore::PATH_MAX;
    extern "C" {
        fn va(format: *const c_char, ...) -> *mut c_char;
        fn Sys_FileType(path: *const c_char) -> i32;
        fn SCR_ModalMessage(message: *const c_char, timeout: f32) -> i32;
    }
    let slot = (&raw mut sv.map.lastsave).cast::<c_char>();
    if sv_autoload.value == 0.0
        || *slot == 0
        || svs.maxclients != 1
        || Host_ClientIntermission() != 0
    {
        return false;
    }
    #[cfg(not(target_arch = "wasm32"))]
    crate::host_async::Host_WaitForSaveThread();
    // Loading a missing slot would abort the frame. Forget stale saves and
    // fall back to the normal map transition instead (#410).
    let mut path = [0; PATH_MAX];
    let mut error = 0;
    crate::quakefs::FS_MakePath_BUF(
        MAKEPATH_USERDIR,
        &mut error,
        path.as_mut_ptr(),
        path.len(),
        va(c"%s/info.dat".as_ptr(), slot),
    );
    if error != 0 || Sys_FileType(path.as_ptr()) != 1 {
        *slot = 0;
        return false;
    }
    if sv_autoload.value < 2.0 {
        if SCR_ModalMessage(c"Load last save? (y/n)".as_ptr(), 0.0) == 0 {
            *slot = 0;
            return false;
        }
    } else if sv_autoload.value < 3.0 && (*(*svs.clients).edict).v.health > 0.0 {
        return false;
    }
    CON_Printf(PRINT_NORMAL, c"Autoloading %s...\n".as_ptr(), slot);
    crate::cmd::Cbuf_InsertText(va(c"load \"%s\"\n".as_ptr(), slot));
    true
}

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
    if Cmd_Argc() < 2 {
        let help = if hub {
            c"changelevel2 <levelname> : continue game on a new level in the unit\n"
        } else {
            c"changelevel <levelname> : continue game on a new level\n"
        };
        CON_Printf(PRINT_NORMAL, help.as_ptr());
        return Ok(());
    }
    #[cfg(not(feature = "h2ded_target"))]
    if sv.active == 0 || cls.demoplayback != 0 {
        CON_Printf(PRINT_NORMAL, c"Only the server may changelevel\n".as_ptr());
        return Ok(());
    }
    #[cfg(feature = "h2ded_target")]
    if sv.active == 0 {
        CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr());
        return Ok(());
    }
    let caller = if hub {
        c"Host_Changelevel2_f"
    } else {
        c"Host_Changelevel_f"
    };
    let mut name = [0; MAX_QPATH];
    q_snprintf(
        name.as_mut_ptr(),
        name.len(),
        c"maps/%s.bsp".as_ptr(),
        Cmd_Argv(1),
    );
    if crate::quakefs::FS_FileExists(name.as_ptr(), core::ptr::null_mut()) == 0 {
        return host_error(va(
            c"%s: cannot find map %s".as_ptr(),
            caller.as_ptr(),
            name.as_ptr(),
        ));
    }
    q_strlcpy(name.as_mut_ptr(), Cmd_Argv(1), name.len());
    // Parm7 deaths in client.hc use changelevel back to the same map.
    #[cfg(not(feature = "h2ded_target"))]
    if q_strcasecmp((&raw const sv.name).cast(), name.as_ptr()) == 0 && autoload() {
        return Ok(());
    }
    let mut spot = [0; MAX_QPATH];
    let start = if Cmd_Argc() > 2 {
        q_strlcpy(spot.as_mut_ptr(), Cmd_Argv(2), spot.len());
        spot.as_ptr()
    } else {
        null()
    };
    crate::sv_main_inv::SV_SaveSpawnparms();
    #[cfg(all(not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
    crate::host_async::Host_WaitForSaveThread();
    if hub {
        old_svtime = sv.time;
        if !save_level(0)? || load_level(name.as_ptr(), start, 0)? {
            return Ok(());
        }
    }
    crate::sv_main_spawn::spawn_server(name.as_ptr(), start)?;
    if sv.active == 0 {
        return host_error(va(
            c"%s: cannot run map %s".as_ptr(),
            caller.as_ptr(),
            name.as_ptr(),
        ));
    }
    if hub {
        crate::host_reentry::reenter(0, old_svtime, i32::from(!cfg!(feature = "h2ded_target")))?;
    }
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn Host_Changelevel_f() {
    let _ = change_level(false);
}

#[no_mangle]
pub unsafe extern "C" fn Host_Changelevel2_f() {
    let _ = change_level(true);
}
