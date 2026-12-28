// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::{CvarC, Cvar_RegisterVariable, Cvar_SetCallback};
use crate::server_client_h2::sv;
use core::ffi::c_char;

const CVAR_NOTIFY: u32 = 1 << 1;
const CVAR_SERVERINFO: u32 = 1 << 2;
const ADVERTISED: u32 = CVAR_NOTIFY | CVAR_SERVERINFO;

#[no_mangle]
pub static mut fraglimit: CvarC = CvarC::new(c"fraglimit", c"0", ADVERTISED);
#[no_mangle]
pub static mut timelimit: CvarC = CvarC::new(c"timelimit", c"0", ADVERTISED);
#[no_mangle]
pub static mut teamplay: CvarC = CvarC::new(c"teamplay", c"0", ADVERTISED);
#[no_mangle]
pub static mut samelevel: CvarC = CvarC::new(c"samelevel", c"0", 0);
#[no_mangle]
pub static mut noexit: CvarC = CvarC::new(c"noexit", c"0", ADVERTISED);
// Quake rerelease progs read these directly; campaign 1 selects an episode.
#[no_mangle]
pub static mut campaign: CvarC = CvarC::new(c"campaign", c"0", 0);
#[no_mangle]
pub static mut horde: CvarC = CvarC::new(c"horde", c"0", 0);
#[no_mangle]
pub static mut skill: CvarC = CvarC::new(c"skill", c"1", 0);
#[no_mangle]
pub static mut coop: CvarC = CvarC::new(c"coop", c"0", 0);
#[no_mangle]
pub static mut deathmatch: CvarC = CvarC::new(c"deathmatch", c"0", 0);
#[no_mangle]
pub static mut randomclass: CvarC = CvarC::new(c"randomclass", c"0", 0);
#[no_mangle]
pub static mut pausable: CvarC = CvarC::new(c"pausable", c"1", 0);
#[no_mangle]
pub static mut temp1: CvarC = CvarC::new(c"temp1", c"0", 0);

pub(crate) unsafe extern "C" fn Host_Callback_Notify(var: *mut CvarC) {
    extern "C" {
        fn SV_BroadcastPrintf(fmt: *const c_char, ...);
    }
    if sv.active != 0 {
        SV_BroadcastPrintf(
            c"\"%s\" changed to \"%s\"\n".as_ptr(),
            (*var).name,
            (*var).string,
        );
    }
}

#[no_mangle]
pub static mut sys_ticrate: CvarC = CvarC::new(c"sys_ticrate", c"0.05", 0);
#[no_mangle]
pub static mut developer: CvarC = CvarC::new(c"developer", c"0", crate::cvar::CVAR_ARCHIVE);
#[no_mangle]
pub static mut map_checks: CvarC = CvarC::new(c"map_checks", c"0", 0);

extern "C" {
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Host_InitCommands();
    fn COM_CheckParm(name: *const c_char) -> i32;
    static mut sys_nostdout: CvarC;
}

unsafe extern "C" fn version() {
    const MESSAGE: &str = concat!(
        "Hexenwail ",
        env!("HW_VERSION"),
        " (Hexen II ",
        env!("ENGINE_VERSION"),
        ")\n\0"
    );
    CON_Printf(
        crate::server_client_h2::PRINT_NORMAL,
        c"%s".as_ptr(),
        MESSAGE.as_ptr().cast::<c_char>(),
    );
}

unsafe extern "C" fn mapname() {
    use crate::server_client_h2::PRINT_NORMAL;
    let name = if sv.active != 0 {
        (&raw const sv.name).cast::<c_char>()
    } else {
        core::ptr::null()
    };
    #[cfg(not(feature = "h2ded_target"))]
    let name = if name.is_null() {
        extern "C" {
            fn Host_ClientMapName() -> *const c_char;
        }
        Host_ClientMapName()
    } else {
        name
    };
    if name.is_null() {
        CON_Printf(PRINT_NORMAL, c"no map loaded\n".as_ptr());
    } else {
        CON_Printf(PRINT_NORMAL, c"\"mapname\" is \"%s\"\n".as_ptr(), name);
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_InitLocal() {
    use crate::cmd::Cmd_AddCommand;
    use crate::host_frame::{host_framerate, host_timescale, serverprofile};
    #[cfg(not(feature = "h2ded_target"))]
    extern "C" {
        fn Host_SaveConfig_f();
        fn Host_WriteConfig_f();
        fn Map_Checks_f(var: *mut CvarC);
        fn SV_PhysFPS_f(var: *mut CvarC);
        static mut sv_autosave: CvarC;
        static mut sv_autosave_interval: CvarC;
        static mut sv_autoload: CvarC;
        static mut sys_throttle: CvarC;
        static mut sv_physfps: CvarC;
        static mut cl_fixangle_hold: CvarC;
        static mut host_maxfps: CvarC;
        static mut host_speeds: CvarC;
    }
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"saveconfig".as_ptr(), Some(Host_SaveConfig_f));
    Cmd_AddCommand(c"version".as_ptr(), Some(version));
    #[cfg(feature = "h2ded_target")]
    Cmd_AddCommand(c"mapname".as_ptr(), Some(mapname));
    Host_InitCommands();
    crate::localization::LOC_Init();
    Cvar_RegisterVariable(&raw mut developer);
    Cvar_RegisterVariable(&raw mut map_checks);
    #[cfg(not(feature = "h2ded_target"))]
    {
        Cvar_SetCallback(&raw mut map_checks, Some(Map_Checks_f));
        Cvar_RegisterVariable(&raw mut sv_autosave);
        Cvar_RegisterVariable(&raw mut sv_autosave_interval);
        Cvar_RegisterVariable(&raw mut sv_autoload);
    }
    if COM_CheckParm(c"-developer".as_ptr()) != 0 {
        crate::cvar::Cvar_Set(c"developer".as_ptr(), c"1".as_ptr());
        crate::cvar::Cvar_LockVar(c"developer".as_ptr());
    }
    Cvar_RegisterVariable(&raw mut sys_nostdout);
    #[cfg(not(feature = "h2ded_target"))]
    Cvar_RegisterVariable(&raw mut sys_throttle);
    Cvar_RegisterVariable(&raw mut sys_ticrate);
    #[cfg(not(feature = "h2ded_target"))]
    {
        static mut ADAPTIVE: CvarC = CvarC::new(c"sys_adaptive", c"1", crate::cvar::CVAR_ARCHIVE);
        Cvar_RegisterVariable(&raw mut ADAPTIVE);
        Cvar_RegisterVariable(&raw mut sv_physfps);
        Cvar_SetCallback(&raw mut sv_physfps, Some(SV_PhysFPS_f));
        Cvar_RegisterVariable(&raw mut cl_fixangle_hold);
    }
    Cvar_RegisterVariable(&raw mut host_framerate);
    Cvar_RegisterVariable(&raw mut host_timescale);
    #[cfg(not(feature = "h2ded_target"))]
    {
        Cmd_AddCommand(c"writeconfig".as_ptr(), Some(Host_WriteConfig_f));
        Cmd_AddCommand(c"mapname".as_ptr(), Some(mapname));
        Cvar_RegisterVariable(&raw mut host_maxfps);
        Cvar_RegisterVariable(&raw mut host_speeds);
    }
    Cvar_RegisterVariable(&raw mut serverprofile);
    Cvar_RegisterVariable(&raw mut fraglimit);
    Cvar_RegisterVariable(&raw mut timelimit);
    Cvar_RegisterVariable(&raw mut teamplay);
    Cvar_SetCallback(&raw mut fraglimit, Some(Host_Callback_Notify));
    Cvar_SetCallback(&raw mut timelimit, Some(Host_Callback_Notify));
    Cvar_SetCallback(&raw mut teamplay, Some(Host_Callback_Notify));
    Cvar_RegisterVariable(&raw mut samelevel);
    Cvar_RegisterVariable(&raw mut noexit);
    Cvar_RegisterVariable(&raw mut campaign);
    Cvar_RegisterVariable(&raw mut horde);
    Cvar_SetCallback(&raw mut noexit, Some(Host_Callback_Notify));
    Cvar_RegisterVariable(&raw mut skill);
    #[cfg(not(feature = "h2ded_target"))]
    {
        extern "C" {
            static mut cl_titlestats: CvarC;
            static mut startmap: CvarC;
        }
        Cvar_RegisterVariable(&raw mut cl_titlestats);
        Cvar_RegisterVariable(&raw mut startmap);
    }
    Cvar_RegisterVariable(&raw mut coop);
    Cvar_RegisterVariable(&raw mut deathmatch);
    Cvar_RegisterVariable(&raw mut randomclass);
    Cvar_RegisterVariable(&raw mut pausable);
    Cvar_RegisterVariable(&raw mut temp1);
    crate::sv_main_init::Host_FindMaxClients();
}
