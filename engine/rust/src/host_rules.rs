// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

mod rules {
    #![forbid(unsafe_code)]
    use core::ffi::CStr;

    pub(super) fn connected_time(now: f64, connected: f64) -> (i32, i32, i32) {
        let seconds = (now - connected) as i32;
        (seconds / 3600, seconds / 60 % 60, seconds % 60)
    }

    pub(super) fn ping_ms(samples: &[f32]) -> i32 {
        let mean = samples.iter().sum::<f32>() / samples.len() as f32;
        (mean * 1000.0) as i32
    }

    pub(super) fn toggle_pause(previous: i32) -> (i32, &'static CStr) {
        let paused = previous ^ 1;
        (paused, if paused != 0 { c"paused" } else { c"unpaused" })
    }
}

/// # Safety
/// Run on the host thread with a registered cvar whose name and current
/// string remain valid until the broadcast has formatted them.
pub(crate) unsafe extern "C" fn Host_Callback_Notify(var: *mut CvarC) {
    // SAFETY: the cvar callback runs serialized with changes to sv.
    if unsafe { sv.active } != 0 {
        // SAFETY: pass the two live C strings directly, without borrowing
        // the cvar across the broadcast.
        unsafe {
            SV_BroadcastPrintf(
                c"\"%s\" changed to \"%s\"\n".as_ptr(),
                (*var).name,
                (*var).string,
            );
        }
    }
}

#[no_mangle]
pub static mut sys_ticrate: CvarC = CvarC::new(c"sys_ticrate", c"0.05", 0);
#[no_mangle]
pub static mut developer: CvarC = CvarC::new(c"developer", c"0", crate::cvar::CVAR_ARCHIVE);
#[no_mangle]
pub static mut map_checks: CvarC = CvarC::new(c"map_checks", c"0", 0);

use crate::libc_ffi::h2_print::{SV_BroadcastPrintf, SV_ClientPrintf};
use crate::libc_ffi::{COM_CheckParm, CON_Printf, PR_GetString};
#[cfg(any(feature = "sys_win", feature = "sys_unix"))]
use crate::sys_start::sys_nostdout;
#[cfg(all(any(feature = "sys_win", feature = "sys_unix"),
          not(any(feature = "sys_unix_server", feature = "h2ded_target", feature = "hwsv_target"))))]
use crate::sys_start::sys_throttle;
extern "C" {
    #[cfg(not(any(feature = "sys_win", feature = "sys_unix")))]
    static mut sys_nostdout: CvarC;
    #[cfg(all(not(feature = "h2ded_target"), any(feature = "sys_unix_server", feature = "hwsv_target",
              not(any(feature = "sys_win", feature = "sys_unix")))))]
    static mut sys_throttle: CvarC;
}

/// # Safety
/// Run during host command dispatch with a current client for remote
/// commands. The host retains its slots for the report; active clients
/// have live sockets and edicts. Output must consume strings synchronously.
#[no_mangle]
pub unsafe extern "C" fn Host_Status_f() {
    use crate::net_main_h2::{NET_QSocketGetAddressString, NET_QSocketGetTime};
    extern "C" {
        static mut tcpipAvailable: i32;
        static mut my_tcpip_address: [c_char; 64];
    }
    use crate::libc_ffi::{net_activeconnections, net_time};
    // SAFETY: command dispatch owns the source and current server state.
    let print: unsafe extern "C" fn(u32, *const c_char, ...) = if unsafe { cmd_source } == SRC_COMMAND {
        // SAFETY: no intervening callback can change the active flag.
        if unsafe { sv.active } == 0 {
            #[cfg(feature = "h2ded_target")]
            // SAFETY: fixed diagnostic with no conversions.
            unsafe { CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr()) };
            #[cfg(not(feature = "h2ded_target"))]
            // SAFETY: forward the current local command without borrowing its tokens.
            unsafe { crate::host_client_commands::forward_to_server() };
            return;
        }
        CON_Printf
    } else {
        SV_ClientPrintf
    };
    let precision = if cfg!(feature = "h2ded_target") { 2 } else { 4 };
    // SAFETY: both print targets are live in their respective dispatch
    // contexts. The hostname lookup returns a C string; precision is int
    // and the engine version is double.
    unsafe {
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
    }
    // SAFETY: the network layer publishes a terminated address when available.
    if unsafe { tcpipAvailable } != 0 {
        // SAFETY: only the raw pointer is passed to synchronous formatting.
        unsafe {
            print(PRINT_NORMAL, c"tcp/ip:  %s\n".as_ptr(), (&raw const my_tcpip_address).cast::<c_char>());
        }
    }
    // SAFETY: the map name is terminated; fetch the two integer counts
    // after printing it in case output reentered the host.
    unsafe {
        print(PRINT_NORMAL, c"map:     %s\n".as_ptr(), (&raw const sv.name).cast::<c_char>());
        print(
            PRINT_NORMAL,
            c"players: %i active (%i max)\n\n".as_ptr(),
            net_activeconnections,
            svs.maxclients,
        );
    }
    // SAFETY: the host retains this many initialized client slots.
    let count = unsafe { svs.maxclients };
    for i in 0..count {
        // SAFETY: i is bounded by the server allocation.
        let client = unsafe { svs.clients.add(i as usize) };
        // SAFETY: all slots have an initialized active flag.
        if unsafe { (*client).active } == 0 {
            continue;
        }
        // SAFETY: the active slot has a live connection and player edict.
        // The socket getter reads only the connection timestamp.
        let (now, connected, frags) = unsafe {
            (net_time, NET_QSocketGetTime((*client).netconnection), (*(*client).edict).v.frags as i32)
        };
        let (hours, minutes, seconds) = rules::connected_time(now, connected);
        // SAFETY: the name field holds at least 16 bytes. Pass scalars and
        // a raw pointer, not a borrow of a slot output can mutate.
        unsafe {
            print(
                PRINT_NORMAL,
                c"#%-2u %-16.16s  %3i  %2i:%02i:%02i\n".as_ptr(),
                i as u32 + 1,
                (&raw const (*client).name).cast::<c_char>(),
                frags,
                hours,
                minutes,
                seconds,
            );
        }
        // SAFETY: reacquire the live socket after printing. Its address is
        // a terminated string consumed immediately by the selected target.
        unsafe {
            print(
                PRINT_NORMAL,
                c"   %s\n".as_ptr(),
                NET_QSocketGetAddressString((*client).netconnection),
            );
        }
    }
}

/// # Safety
/// Run in host command dispatch with a live requesting client for remote
/// commands and initialized slots for the duration of the report.
#[no_mangle]
pub unsafe extern "C" fn Host_Ping_f() {
    // SAFETY: command dispatch owns the source and any forwarding tokens.
    if !unsafe { crate::host_cheats::player_command() } {
        return;
    }
    // SAFETY: the request now has a current client for the reply.
    unsafe { SV_ClientPrintf(0, c"Client ping times:\n".as_ptr()) };
    // SAFETY: read the retained slot count after the output callback.
    let count = unsafe { svs.maxclients };
    for i in 0..count {
        // SAFETY: i is in the initialized portion of the client array.
        let client = unsafe { svs.clients.add(i as usize) };
        // SAFETY: the host owns the slot throughout dispatch.
        if unsafe { (*client).active } != 0 {
            // SAFETY: only borrow the initialized sample array for arithmetic.
            let ping = rules::ping_ms(unsafe { &(*client).ping_times });
            // SAFETY: the slot's terminated name is consumed synchronously.
            unsafe {
                SV_ClientPrintf(0, c"%4i %s\n".as_ptr(), ping, (&raw const (*client).name).cast::<c_char>());
            }
        }
    }
}

/// # Safety
/// Run during host command dispatch. A player request requires a current
/// player edict, loaded VM and live server reliable datagram.
#[no_mangle]
pub unsafe extern "C" fn Host_Pause_f() {
    use crate::msg_io::MSG_WriteByte;
    use crate::player_h2::sv_player;
    extern "C" {
    }
    const SVC_SETPAUSE: i32 = 24;
    // SAFETY: command dispatch owns the source and any forwarding tokens.
    if !unsafe { crate::host_cheats::player_command() } {
        return;
    }
    // SAFETY: the registered cvar is read on the host thread.
    if unsafe { pausable.integer } == 0 {
        // SAFETY: the player request has a live output client.
        unsafe { SV_ClientPrintf(0, c"Pause not allowed.\n".as_ptr()) };
        return;
    }
    // SAFETY: the host owns the live server's pause flag.
    let (paused, action) = rules::toggle_pause(unsafe { sv.paused });
    // SAFETY: commit before the VM lookup. Both strings are consumed by
    // formatting; no reference to VM or player storage crosses the call.
    unsafe {
        sv.paused = paused;
        SV_BroadcastPrintf(
            c"%s %s the game\n".as_ptr(),
            PR_GetString((*sv_player).v.netname),
            action.as_ptr(),
        );
    }
    // SAFETY: acquire the current datagram after broadcast. Each byte write
    // handles overflow independently; read the current flag after the opcode.
    unsafe {
        let message = &raw mut sv.map.reliable_datagram;
        MSG_WriteByte(message, SVC_SETPAUSE);
        MSG_WriteByte(message, sv.paused);
    }
}

/// # Safety
/// Invoke on the host thread with the console available.
unsafe extern "C" fn version() {
    const MESSAGE: &str = concat!(
        "Hexenwail ",
        env!("HW_VERSION"),
        " (Hexen II ",
        env!("ENGINE_VERSION"),
        ")\n\0"
    );
    // SAFETY: the static message is terminated and matches the single %s.
    unsafe { CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), MESSAGE.as_ptr().cast::<c_char>()) };
}

/// # Safety
/// Run on the host thread with live map state and console output.
unsafe extern "C" fn mapname() {
    // SAFETY: the active flag selects the server's terminated map name.
    let name = unsafe {
        if sv.active != 0 {
            (&raw const sv.name).cast::<c_char>()
        } else {
            core::ptr::null()
        }
    };
    #[cfg(not(feature = "h2ded_target"))]
    let name = if name.is_null() {
        // SAFETY: the client supplies a terminated name or null.
        unsafe { crate::cl_storage::connected_map() }
    } else {
        name
    };
    if name.is_null() {
        // SAFETY: literal diagnostic with no conversions.
        unsafe { CON_Printf(PRINT_NORMAL, c"no map loaded\n".as_ptr()) };
    } else {
        // SAFETY: no callbacks intervene between selection and formatting.
        unsafe { CON_Printf(PRINT_NORMAL, c"\"mapname\" is \"%s\"\n".as_ptr(), name) };
    }
}

/// # Safety
/// Run once on the host thread after command, cvar and filesystem setup,
/// with live startup arguments and hunk storage for the client slots.
#[no_mangle]
pub unsafe extern "C" fn Host_InitLocal() {
    use crate::cmd::Cmd_AddCommand;
    use crate::host_frame::{host_framerate, host_timescale, serverprofile};
    #[cfg(not(feature = "h2ded_target"))]
    use crate::host_render::{cl_fixangle_hold, host_maxfps, host_speeds, map_checks_changed, startmap, sv_physfps, tick_changed};
    // SAFETY: the command registry is open and retains only static names
    // and host-thread callbacks. Localization follows command registration.
    unsafe {
        #[cfg(not(feature = "h2ded_target"))]
        Cmd_AddCommand(c"saveconfig".as_ptr(), Some(crate::host_config::save_config));
        Cmd_AddCommand(c"version".as_ptr(), Some(version));
        #[cfg(feature = "h2ded_target")]
        Cmd_AddCommand(c"mapname".as_ptr(), Some(mapname));
        Host_InitCommands();
        crate::localization::LOC_Init();
    }
    // SAFETY: the cvar registry takes process-lifetime pointers exactly once.
    unsafe {
        Cvar_RegisterVariable(&raw mut developer);
        Cvar_RegisterVariable(&raw mut map_checks);
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: map_checks is registered; the client owns the save cvars.
    unsafe {
        Cvar_SetCallback(&raw mut map_checks, Some(map_checks_changed));
        Cvar_RegisterVariable(&raw mut sv_autosave);
        Cvar_RegisterVariable(&raw mut sv_autosave_interval);
        Cvar_RegisterVariable(&raw mut sv_autoload);
    }
    // SAFETY: startup argv remains live and the option name is terminated.
    if unsafe { COM_CheckParm(c"-developer".as_ptr()) } != 0 {
        // SAFETY: developer was registered above. Lock its command-line
        // value until the startup scripts have finished.
        unsafe {
            crate::cvar::Cvar_Set(c"developer".as_ptr(), c"1".as_ptr());
            crate::cvar::Cvar_LockVar(c"developer".as_ptr());
        }
    }
    // SAFETY: each platform supplies static storage for its system cvars.
    unsafe {
        Cvar_RegisterVariable(&raw mut sys_nostdout);
        #[cfg(not(feature = "h2ded_target"))]
        Cvar_RegisterVariable(&raw mut sys_throttle);
        Cvar_RegisterVariable(&raw mut sys_ticrate);
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: static render cvars, with the tick callback installed only
    // after the registry has initialized its backing variable.
    unsafe {
        static mut ADAPTIVE: CvarC = CvarC::new(c"sys_adaptive", c"1", crate::cvar::CVAR_ARCHIVE);
        Cvar_RegisterVariable(&raw mut ADAPTIVE);
        Cvar_RegisterVariable(&raw mut sv_physfps);
        Cvar_SetCallback(&raw mut sv_physfps, Some(tick_changed));
        Cvar_RegisterVariable(&raw mut cl_fixangle_hold);
    }
    // SAFETY: both frame cvars have static storage owned by the host.
    unsafe {
        Cvar_RegisterVariable(&raw mut host_framerate);
        Cvar_RegisterVariable(&raw mut host_timescale);
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: client commands, names and render cvars outlive the registry.
    unsafe {
        Cmd_AddCommand(c"writeconfig".as_ptr(), Some(crate::host_config::write_config));
        Cmd_AddCommand(c"mapname".as_ptr(), Some(mapname));
        Cvar_RegisterVariable(&raw mut host_maxfps);
        Cvar_RegisterVariable(&raw mut host_speeds);
    }
    // SAFETY: static gameplay cvars. Install notification callbacks only
    // after their variables have live registry strings.
    unsafe {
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
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: these client-specific variables also have static storage.
    unsafe {
        Cvar_RegisterVariable(&raw mut crate::host_stats::cl_titlestats);
        Cvar_RegisterVariable(&raw mut startmap);
    }
    // SAFETY: register the remaining static rules before selecting the
    // mode and allocating clients from the initialized host hunk.
    unsafe {
        Cvar_RegisterVariable(&raw mut coop);
        Cvar_RegisterVariable(&raw mut deathmatch);
        Cvar_RegisterVariable(&raw mut randomclass);
        Cvar_RegisterVariable(&raw mut pausable);
        Cvar_RegisterVariable(&raw mut temp1);
        crate::sv_main_init::Host_FindMaxClients();
    }
}
