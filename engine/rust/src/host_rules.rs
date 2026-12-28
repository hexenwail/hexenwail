// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{cmd_source, SRC_COMMAND};
use crate::host_commands::Host_InitCommands;
use crate::cvar::{CvarC, Cvar_RegisterVariable, Cvar_SetCallback};
use crate::server_client_h2::{sv, svs, PRINT_NORMAL};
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
#[cfg(not(feature = "h2ded_target"))]
#[no_mangle]
pub static mut sv_autoload: CvarC = CvarC::new(c"sv_autoload", c"2", 1);
#[cfg(not(feature = "h2ded_target"))]
pub(crate) static mut sv_autosave: CvarC = CvarC::new(c"sv_autosave", c"1", crate::cvar::CVAR_ARCHIVE);
#[cfg(not(feature = "h2ded_target"))]
pub(crate) static mut sv_autosave_interval: CvarC = CvarC::new(c"sv_autosave_interval", c"30", crate::cvar::CVAR_ARCHIVE);
#[no_mangle]
pub static mut randomclass: CvarC = CvarC::new(c"randomclass", c"0", 0);
#[no_mangle]
pub static mut pausable: CvarC = CvarC::new(c"pausable", c"1", 0);
#[no_mangle]
pub static mut temp1: CvarC = CvarC::new(c"temp1", c"0", 0);

pub(crate) unsafe extern "C" fn Host_Callback_Notify(var: *mut CvarC) {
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
    fn SV_BroadcastPrintf(fmt: *const c_char, ...);
    fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
    #[cfg(not(feature = "h2ded_target"))]
    fn Cmd_ForwardToServer();
    fn COM_CheckParm(name: *const c_char) -> i32;
    static mut sys_nostdout: CvarC;
}

#[no_mangle]
pub unsafe extern "C" fn Host_Status_f() {
    use crate::net_main_h2::{NET_QSocketGetAddressString, NET_QSocketGetTime};
    extern "C" {
        static mut net_activeconnections: i32;
        static mut net_time: f64;
        static mut tcpipAvailable: i32;
        static mut my_tcpip_address: [c_char; 64];
    }
    let print: unsafe extern "C" fn(u32, *const c_char, ...) = if cmd_source == SRC_COMMAND {
        if sv.active == 0 {
            #[cfg(feature = "h2ded_target")]
            CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr());
            #[cfg(not(feature = "h2ded_target"))]
            Cmd_ForwardToServer();
            return;
        }
        CON_Printf
    } else {
        SV_ClientPrintf
    };
    let precision = if cfg!(feature = "h2ded_target") { 2 } else { 4 };
    print(
        PRINT_NORMAL,
        c"host:    %s\n".as_ptr(),
        crate::cvar::Cvar_VariableString(c"hostname".as_ptr()),
    );
    print(
        PRINT_NORMAL,
        c"version: %4.*f\n".as_ptr(),
        precision,
        crate::sv_main_connect::ENGINE_VERSION,
    );
    if tcpipAvailable != 0 {
        print(
            PRINT_NORMAL,
            c"tcp/ip:  %s\n".as_ptr(),
            (&raw const my_tcpip_address).cast::<c_char>(),
        );
    }
    print(
        PRINT_NORMAL,
        c"map:     %s\n".as_ptr(),
        (&raw const sv.name).cast::<c_char>(),
    );
    print(
        PRINT_NORMAL,
        c"players: %i active (%i max)\n\n".as_ptr(),
        net_activeconnections,
        svs.maxclients,
    );
    for i in 0..svs.maxclients {
        let client = svs.clients.add(i as usize);
        if (*client).active == 0 {
            continue;
        }
        let socket = (*client).netconnection;
        let seconds = (net_time - NET_QSocketGetTime(socket)) as i32;
        print(
            PRINT_NORMAL,
            c"#%-2u %-16.16s  %3i  %2i:%02i:%02i\n".as_ptr(),
            i as u32 + 1,
            (*client).name.as_ptr(),
            (*(*client).edict).v.frags as i32,
            seconds / 3600,
            seconds / 60 % 60,
            seconds % 60,
        );
        print(
            PRINT_NORMAL,
            c"   %s\n".as_ptr(),
            NET_QSocketGetAddressString(socket),
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Ping_f() {
    if !crate::host_cheats::player_command() {
        return;
    }
    SV_ClientPrintf(0, c"Client ping times:\n".as_ptr());
    for i in 0..svs.maxclients {
        let client = svs.clients.add(i as usize);
        if (*client).active != 0 {
            let samples = &(*client).ping_times;
            let mean = samples.iter().sum::<f32>() / samples.len() as f32;
            SV_ClientPrintf(
                0,
                c"%4i %s\n".as_ptr(),
                (mean * 1000.0) as i32,
                (*client).name.as_ptr(),
            );
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Pause_f() {
    use crate::msg_io::MSG_WriteByte;
    use crate::player_h2::sv_player;
    extern "C" {
        fn PR_GetString(num: i32) -> *const c_char;
    }
    const SVC_SETPAUSE: i32 = 24;
    if !crate::host_cheats::player_command() {
        return;
    }
    if pausable.integer == 0 {
        SV_ClientPrintf(0, c"Pause not allowed.\n".as_ptr());
        return;
    }
    sv.paused ^= 1;
    let action = if sv.paused != 0 {
        c"paused"
    } else {
        c"unpaused"
    };
    SV_BroadcastPrintf(
        c"%s %s the game\n".as_ptr(),
        PR_GetString((*sv_player).v.netname),
        action.as_ptr(),
    );
    let message = &raw mut sv.map.reliable_datagram;
    MSG_WriteByte(message, SVC_SETPAUSE);
    MSG_WriteByte(message, sv.paused);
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
