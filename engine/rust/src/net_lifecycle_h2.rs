// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II network lifecycle and discovery from engine/hexen2/net_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::CvarC;
use crate::net_dgrm_h2::MAX_MESSAGE;
use crate::net_dispatch_h2::{driver, net_driverlevel, net_messagetimeout, net_numdrivers, NET_Close};
use crate::net_loop_h2::QSocket;
use crate::net_main_h2::{NET_InitSocketPool, SetNetTime};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int};
use core::ptr;

#[cfg(feature = "cvar")]
use crate::cvar::Cvar_RegisterVariable;
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_RegisterVariable(var: *mut CvarC);
}
#[cfg(target_family = "wasm")]
#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
use crate::net_bsd_h2::NetH2_InitDriverTables;
#[cfg(target_family = "wasm")]
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    fn NetH2_InitDriverTables();
}
#[cfg(feature = "sizebuf")]
use crate::sizebuf::SZ_Init;
#[cfg(not(feature = "sizebuf"))]
extern "C" {
    fn SZ_Init(buf: *mut SizeBufC, data: *mut u8, length: c_int);
}

extern "C" {
    static mut DEFAULTnet_hostport: c_int;
    static mut net_hostport: c_int;
    static mut net_message: SizeBufC;
    static mut net_activeSockets: *mut QSocket;
    static mut hostname: CvarC;
    static mut net_allowmultiple: CvarC;
    static mut my_tcpip_address: [c_char; 64];
    fn H2Net_Argc() -> c_int;
    fn H2Net_Argv(index: c_int) -> *const c_char;
    fn H2Net_MaxClientsLimit() -> c_int;
    fn COM_CheckParm(name: *const c_char) -> c_int;
    fn atoi(s: *const c_char) -> c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

// Driver callbacks observe and can change the engine's cursor. Re-read it
// after every callback, including before writing the initialized flag.
unsafe fn each_driver(mut visit: impl FnMut()) {
    net_driverlevel = 0;
    while net_driverlevel < net_numdrivers {
        visit();
        net_driverlevel += 1;
    }
}

#[cfg(feature = "h2ded_target")]
unsafe fn dedicated() -> bool { true }
#[cfg(feature = "h2ded_target")]
unsafe fn listening() -> bool { true }
#[cfg(not(feature = "h2ded_target"))]
use client::{dedicated, listening};

#[no_mangle]
pub unsafe extern "C" fn NET_Init() {
    // On wasm C supplies storage, not the driver table initializers.
    #[cfg(target_family = "wasm")]
    NetH2_InitDriverTables();

    let mut i = COM_CheckParm(c"-port".as_ptr());
    if i == 0 {
        i = COM_CheckParm(c"-udpport".as_ptr());
    }
    if i != 0 {
        if i < H2Net_Argc() - 1 {
            DEFAULTnet_hostport = atoi(H2Net_Argv(i + 1));
        } else {
            CON_Printf(4, c"%s: ignoring -port argument\n".as_ptr(), c"NET_Init".as_ptr());
        }
    }
    net_hostport = DEFAULTnet_hostport;
    #[cfg(not(feature = "h2ded_target"))]
    if COM_CheckParm(c"-listen".as_ptr()) != 0 || dedicated() {
        crate::net_dispatch_h2::net_listening = 1;
    }
    NET_InitSocketPool(H2Net_MaxClientsLimit(), !dedicated() as c_int);
    SZ_Init(&raw mut net_message, ptr::null_mut(), MAX_MESSAGE as c_int);
    Cvar_RegisterVariable(&raw mut net_messagetimeout);
    Cvar_RegisterVariable(&raw mut hostname);
    Cvar_RegisterVariable(&raw mut net_allowmultiple);
    #[cfg(not(feature = "h2ded_target"))]
    client::register_commands();

    let mut available = false;
    each_driver(|| {
        if (*driver(net_driverlevel)).init.unwrap()() != -1 {
            available = true;
            let d = driver(net_driverlevel);
            (*d).initialized = 1;
            if listening() {
                (*d).listen.unwrap()(1);
            }
        }
    });
    if !available && dedicated() {
        Sys_Error(c"Network not available!".as_ptr());
    }
    if my_tcpip_address[0] != 0 {
        CON_Printf(2, c"TCP/IP address %s\n".as_ptr(), (&raw const my_tcpip_address).cast::<c_char>());
    }
}

#[no_mangle]
pub unsafe extern "C" fn NET_Shutdown() {
    SetNetTime();
    // Closing the head unlinks it and repurposes its next link for the free list.
    while !net_activeSockets.is_null() {
        NET_Close(net_activeSockets);
    }
    each_driver(|| {
        let d = driver(net_driverlevel);
        if (*d).initialized == 1 {
            (*d).shutdown.unwrap()();
            (*driver(net_driverlevel)).initialized = 0;
        }
    });
}

#[cfg(not(feature = "h2ded_target"))]
pub(crate) mod client {
    use super::*;
    use crate::net_bsd_h2::NetLandriver;
    use crate::net_dispatch_h2::{is_loop, net_listening};
    use crate::net_loop_h2::{HostCache, PollProcedure};
    use crate::net_main_h2::SchedulePollProcedure;
    use core::ffi::c_void;

    #[cfg(feature = "cmd")]
    use crate::cmd::{Cbuf_AddText, Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
    #[cfg(not(feature = "cmd"))]
    extern "C" {
        fn Cbuf_AddText(text: *const c_char);
        fn Cmd_AddCommand(name: *const c_char, command: Option<unsafe extern "C" fn()>);
        fn Cmd_Argc() -> c_int;
        fn Cmd_Argv(index: c_int) -> *const c_char;
    }
    #[cfg(feature = "cvar")]
    use crate::cvar::Cvar_Set;
    #[cfg(not(feature = "cvar"))]
    extern "C" {
        fn Cvar_Set(name: *const c_char, value: *const c_char);
    }
    #[cfg(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm")))]
    use crate::net_bsd_h2::net_landrivers;
    #[cfg(not(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm"))))]
    extern "C" {
        static mut net_landrivers: NetLandriver;
    }

    extern "C" {
        static mut hostCacheCount: c_int;
        static mut hostcache: [HostCache; 8];
        static mut slistInProgress: c_int;
        static mut slistSilent: c_int;
        static mut slistLocal: c_int;
        fn Loop_TargetDedicated() -> c_int;
        fn H2Dgram_ServerActive() -> c_int;
        fn H2Dgram_MaxClients() -> c_int;
        fn H2Net_SetMaxClients(count: c_int);
        fn Sys_DoubleTime() -> f64;
        fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
        fn q_snprintf(buf: *mut c_char, len: usize, fmt: *const c_char, ...) -> c_int;
    }

    pub(super) unsafe fn dedicated() -> bool { Loop_TargetDedicated() != 0 }
    pub(super) unsafe fn listening() -> bool { net_listening != 0 }

    pub(super) unsafe fn register_commands() {
        Cmd_AddCommand(c"slist".as_ptr(), Some(NET_Slist_f));
        Cmd_AddCommand(c"listen".as_ptr(), Some(listen));
        Cmd_AddCommand(c"maxplayers".as_ptr(), Some(max_players));
        Cmd_AddCommand(c"port".as_ptr(), Some(port));
    }

    unsafe extern "C" fn listen() {
        if Cmd_Argc() != 2 {
            CON_Printf(0, c"\"listen\" is \"%d\"\n".as_ptr(), listening() as c_int);
            return;
        }
        net_listening = (atoi(Cmd_Argv(1)) != 0) as c_int;
        each_driver(|| {
            let d = driver(net_driverlevel);
            if (*d).initialized != 0 {
                (*d).listen.unwrap()(net_listening);
            }
        });
    }

    unsafe extern "C" fn max_players() {
        if Cmd_Argc() != 2 {
            CON_Printf(0, c"\"maxplayers\" is \"%d\"\n".as_ptr(), H2Dgram_MaxClients());
            return;
        }
        if H2Dgram_ServerActive() != 0 {
            CON_Printf(0, c"maxplayers can not be changed while a server is running.\n".as_ptr());
            return;
        }
        let mut n = atoi(Cmd_Argv(1)).max(1);
        let limit = H2Net_MaxClientsLimit();
        if n > limit {
            n = limit;
            CON_Printf(0, c"\"maxplayers\" set to \"%d\"\n".as_ptr(), n);
        }
        if n == 1 && listening() {
            Cbuf_AddText(c"listen 0\n".as_ptr());
        } else if n > 1 && !listening() {
            Cbuf_AddText(c"listen 1\n".as_ptr());
        }
        H2Net_SetMaxClients(n);
        Cvar_Set(c"deathmatch".as_ptr(), if n == 1 { c"0" } else { c"1" }.as_ptr());
    }

    unsafe extern "C" fn port() {
        if Cmd_Argc() != 2 {
            CON_Printf(0, c"\"port\" is \"%d\"\n".as_ptr(), net_hostport);
            return;
        }
        let n = atoi(Cmd_Argv(1));
        if !(1..=65534).contains(&n) {
            CON_Printf(0, c"Bad value, must be between 1 and 65534\n".as_ptr());
            return;
        }
        DEFAULTnet_hostport = n;
        net_hostport = n;
        if listening() {
            Cbuf_AddText(c"listen 0\n".as_ptr());
            Cbuf_AddText(c"listen 1\n".as_ptr());
        }
    }

    static mut START: f64 = 0.0;
    static mut LAST_SHOWN: c_int = 0;
    static mut SEND: PollProcedure = PollProcedure {
        next: ptr::null_mut(), next_time: 0.0, procedure: send, arg: ptr::null_mut(),
    };
    static mut POLL: PollProcedure = PollProcedure {
        next: ptr::null_mut(), next_time: 0.0, procedure: poll, arg: ptr::null_mut(),
    };

    unsafe fn header() {
        CON_Printf(0, c"Server      Connect  Map         Users\n".as_ptr());
        CON_Printf(0, c"----------- -------- ----------- -----\n".as_ptr());
        LAST_SHOWN = 0;
    }

    const ROW_SIZE: usize = 64;
    static mut ROW: [c_char; ROW_SIZE] = [0; ROW_SIZE];

    // Console output is incremental. The menu instead needs a persistent
    // buffer, untouched by console prints or invalid indices.
    unsafe fn print_row(index: c_int, menu: bool) {
        let entry = &raw const hostcache[index as usize];
        let name = (*entry).name.as_ptr();
        let map = (*entry).map.as_ptr();
        let service = if (*entry).driver == 0 {
            (*driver(0)).name
        } else {
            (*(&raw const net_landrivers).cast::<NetLandriver>().add((*entry).ldriver as usize)).name
        };
        let fmt = if (*entry).maxusers != 0 {
            c"%-11.11s %-8.8s %-10.10s %2d/%2d\n"
        } else {
            c"%-11.11s %-8.8s %-10.10s\n"
        };
        if menu {
            q_snprintf((&raw mut ROW).cast(), ROW_SIZE, fmt.as_ptr(), name, service, map,
                       (*entry).users, (*entry).maxusers);
        } else {
            CON_Printf(0, fmt.as_ptr(), name, service, map, (*entry).users, (*entry).maxusers);
        }
    }

    unsafe fn print_new() {
        let mut i = LAST_SHOWN;
        while i < hostCacheCount {
            print_row(i, false);
            i += 1;
        }
        LAST_SHOWN = i;
    }

    unsafe fn trailer() {
        if hostCacheCount != 0 {
            CON_Printf(0, c"== end list ==\n\n".as_ptr());
        } else {
            CON_Printf(0, c"No Hexen II servers found.\n\n".as_ptr());
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn H2Net_PrintSlist() {
        header();
        print_new();
        trailer();
    }

    #[no_mangle]
    pub unsafe extern "C" fn NET_Slist_f() {
        if slistInProgress != 0 {
            return;
        }
        if slistSilent == 0 {
            CON_Printf(0, c"Looking for Hexen II servers...\n".as_ptr());
            header();
        }
        slistInProgress = 1;
        START = Sys_DoubleTime();
        SchedulePollProcedure(&raw mut SEND, 0.0);
        SchedulePollProcedure(&raw mut POLL, 0.1);
        hostCacheCount = 0;
    }

    #[no_mangle]
    pub unsafe extern "C" fn NET_SlistSort() {
        // Keep the original exchange order: equal names need not be stable.
        for i in 0..hostCacheCount {
            let a = &raw mut hostcache[i as usize];
            for j in i + 1..hostCacheCount {
                let b = &raw mut hostcache[j as usize];
                if strcmp((*b).name.as_ptr(), (*a).name.as_ptr()) < 0 {
                    ptr::swap_nonoverlapping(a, b, 1);
                }
            }
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn NET_SlistPrintServer(index: c_int) -> *const c_char {
        if index < 0 || index >= hostCacheCount {
            return c"".as_ptr();
        }
        print_row(index, true);
        (&raw const ROW).cast()
    }

    #[no_mangle]
    pub unsafe extern "C" fn NET_SlistPrintServerName(index: c_int) -> *const c_char {
        if index < 0 || index >= hostCacheCount {
            return c"".as_ptr();
        }
        (&raw const hostcache[index as usize].cname).cast()
    }

    unsafe fn search(transmit: c_int) {
        each_driver(|| {
            let d = driver(net_driverlevel);
            if (slistLocal != 0 || !is_loop(net_driverlevel)) && (*d).initialized != 0 {
                (*d).search_for_hosts.unwrap()(transmit);
            }
        });
    }

    unsafe extern "C" fn send(_: *mut c_void) {
        search(1);
        if Sys_DoubleTime() - START < 0.5 {
            SchedulePollProcedure(&raw mut SEND, 0.75);
        }
    }

    unsafe extern "C" fn poll(_: *mut c_void) {
        search(0);
        if slistSilent == 0 {
            print_new();
        }
        if Sys_DoubleTime() - START < 1.5 {
            SchedulePollProcedure(&raw mut POLL, 0.1);
            return;
        }
        if slistSilent == 0 {
            trailer();
        }
        slistInProgress = 0;
        slistSilent = 0;
        slistLocal = 1;
    }
}
