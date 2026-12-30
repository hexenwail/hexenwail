// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II network lifecycle and discovery from engine/hexen2/net_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;
use crate::net_loop_h2::NET_MAXMESSAGE;
use crate::net_bsd_h2::NetDriver;
use crate::net_dispatch_h2::{driver, visit_drivers, NET_Close};
use crate::net_state_h2::*;
use crate::server_client_h2::svs;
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
#[cfg(feature = "sizebuf")]
use crate::sizebuf::SZ_Init;
#[cfg(not(feature = "sizebuf"))]
extern "C" {
    fn SZ_Init(buf: *mut SizeBufC, data: *mut u8, length: c_int);
}

extern "C" {
    static host_parms: *const crate::net_loop_h2::QuakeParmsC;
    fn COM_CheckParm(name: *const c_char) -> c_int;
    fn atoi(s: *const c_char) -> c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

/// # Safety
/// Run on the engine thread with the driver table live. Each visit must
/// leave the cursor valid for the next increment, even after reentry.
unsafe fn each_driver(mut action: impl FnMut(c_int, *mut NetDriver)) {
    let visit = |index, entry| {
        action(index, entry);
        None::<()>
    };
    // SAFETY: the caller supplies the live table and cursor-preserving visitor.
    unsafe { visit_drivers(visit) };
}

/// # Safety
/// Same engine-thread contract as the client build's role query.
#[cfg(feature = "h2ded_target")]
unsafe fn dedicated() -> bool { true }
/// # Safety
/// Same engine-thread contract as the client build's listen query.
#[cfg(feature = "h2ded_target")]
unsafe fn listening() -> bool { true }
#[cfg(not(feature = "h2ded_target"))]
use client::{dedicated, listening};

mod startup {
    #![forbid(unsafe_code)]

    use core::ffi::{c_int, CStr};

    // -port wins even if it is missing its value. Look for -udpport only
    // when -port was absent, and never touch argv when both are absent.
    pub(super) fn port_argument(check: impl Fn(&'static CStr) -> c_int) -> Option<c_int> {
        for switch in [c"-port", c"-udpport"] {
            let index = check(switch);
            if index != 0 {
                return Some(index + 1);
            }
        }
        None
    }
}

/// # Safety
/// Call during engine startup with live host arguments, clock, hunk, command
/// and cvar registries, server limits and driver table. Successful init hooks
/// must leave the live driver cursor in bounds and install valid callbacks.
#[no_mangle]
pub unsafe extern "C" fn NET_Init() {
    let argument = startup::port_argument(|switch| {
        // SAFETY: the switch is a static C string and host argv is live.
        unsafe { COM_CheckParm(switch.as_ptr()) }
    });
    if let Some(i) = argument {
        // SAFETY: COM_CheckParm found the preceding switch in host argv.
        if i < unsafe { (*host_parms).argc } {
            // SAFETY: the following argument exists and is a C string.
            unsafe { DEFAULTnet_hostport = atoi(*(*host_parms).argv.add(i as usize)) };
        } else {
            // SAFETY: the format takes one static string.
            unsafe { CON_Printf(4, c"%s: ignoring -port argument\n".as_ptr(), c"NET_Init".as_ptr()) };
        }
    }
    // SAFETY: the initializing engine thread owns both port values.
    unsafe { net_hostport = DEFAULTnet_hostport };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: host arguments and the client role are initialized.
    if unsafe { COM_CheckParm(c"-listen".as_ptr()) != 0 || dedicated() } {
        // SAFETY: only the engine thread writes this flag.
        unsafe { net_listening = 1 };
    }
    // SAFETY: server limits, clock and hunk are initialized. A null buffer
    // tells SZ_Init to allocate backing storage for the global message.
    unsafe {
        NET_InitSocketPool(svs.maxclientslimit, !dedicated() as c_int);
        SZ_Init(&raw mut net_message, ptr::null_mut(), NET_MAXMESSAGE as c_int);
    }
    // SAFETY: all three cvars have static storage and are not registered yet.
    unsafe {
        Cvar_RegisterVariable(&raw mut net_messagetimeout);
        Cvar_RegisterVariable(&raw mut hostname);
        Cvar_RegisterVariable(&raw mut net_allowmultiple);
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: startup still owns the command registry.
    unsafe { client::register_commands() };

    let mut available = false;
    let initialize = |_, entry: *mut NetDriver| {
        // SAFETY: each_driver supplies an in-bounds entry with an init hook.
        if unsafe { (*entry).init.unwrap()() } != -1 {
            available = true;
            // SAFETY: init can redirect the cursor. Mark the live entry,
            // not the one selected before the callback.
            let d = unsafe { driver(net_driverlevel) };
            // SAFETY: the successful driver is writable on this thread.
            unsafe { (*d).initialized = 1 };
            // SAFETY: read the live listen state after initialization.
            if unsafe { listening() } {
                // SAFETY: a successful driver provides its listen hook.
                unsafe { (*d).listen.unwrap()(1) };
            }
        }
    };
    // SAFETY: the engine owns the table; init and listen preserve its cursor.
    unsafe { each_driver(initialize) };
    // SAFETY: the host role remains live after driver startup.
    if !available && unsafe { dedicated() } {
        // SAFETY: Sys_Error accepts this literal and never returns.
        unsafe { Sys_Error(c"Network not available!".as_ptr()) };
    }
    // SAFETY: the address buffer is initialized by the engine and drivers.
    if unsafe { my_tcpip_address[0] != 0 } {
        // SAFETY: the nonempty address is a terminated string for %s.
        unsafe { CON_Printf(2, c"TCP/IP address %s\n".as_ptr(), (&raw const my_tcpip_address).cast::<c_char>()) };
    }
}

/// # Safety
/// Run on the engine thread while the pool, clock and drivers are live.
/// Close hooks must leave nodes active for unlinking; shutdown hooks must
/// leave an in-bounds cursor for clearing the initialized flag.
#[no_mangle]
pub unsafe extern "C" fn NET_Shutdown() {
    // SAFETY: the engine clock remains live throughout shutdown.
    unsafe { SetNetTime() };
    // Closing the head unlinks it and repurposes its next link for the free list.
    // SAFETY: only the engine thread mutates the active list.
    while let Some(head) = ptr::NonNull::new(unsafe { net_activeSockets }) {
        // SAFETY: each head is an active socket; fetch the next head afresh.
        unsafe { NET_Close(head.as_ptr()) };
    }
    let shutdown = |_, d: *mut NetDriver| {
        // SAFETY: each_driver supplies a live table entry.
        if unsafe { (*d).initialized == 1 } {
            // SAFETY: initialized drivers provide a shutdown hook.
            unsafe { (*d).shutdown.unwrap()() };
            // SAFETY: the hook may redirect the cursor to another live entry.
            unsafe { (*driver(net_driverlevel)).initialized = 0 };
        }
    };
    // SAFETY: the table remains live even once its drivers shut down.
    unsafe { each_driver(shutdown) };
}

#[cfg(not(feature = "h2ded_target"))]
pub(crate) mod client {
    use super::*;
    use crate::net_bsd_h2::NetLandriver;
    use crate::net_dispatch_h2::is_loop;
    use crate::net_loop_h2::PollProcedure;
    use crate::net_main_h2::SchedulePollProcedure;
    use core::ffi::{c_void, CStr};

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
    #[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
    use crate::net_bsd_h2::net_landrivers;
    #[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
    extern "C" {
        static mut net_landrivers: NetLandriver;
    }

    extern "C" {
        fn Sys_DoubleTime() -> f64;
        // The server list is displayed in a persistent, bounded menu buffer.
        fn q_snprintf(buf: *mut c_char, len: usize, fmt: *const c_char, ...) -> c_int;
    }

    mod policy {
        #![forbid(unsafe_code)]

        use super::{c_int, CStr};
        use crate::net_loop_h2::HostCache;

        pub(super) fn max_players(requested: c_int, limit: c_int) -> (c_int, bool) {
            let n = requested.max(1);
            (n.min(limit), n > limit)
        }

        pub(super) fn listen_change(n: c_int, listening: bool) -> Option<&'static CStr> {
            if n == 1 && listening {
                Some(c"listen 0\n")
            } else if n > 1 && !listening {
                Some(c"listen 1\n")
            } else {
                None
            }
        }

        pub(super) fn valid_port(n: c_int) -> bool {
            (1..=65534).contains(&n)
        }

        pub(super) fn row_format(maxusers: c_int) -> &'static CStr {
            if maxusers != 0 {
                c"%-11.11s %-8.8s %-10.10s %2d/%2d\n"
            } else {
                c"%-11.11s %-8.8s %-10.10s\n"
            }
        }

        // strcmp compares unsigned characters and ignores bytes past NUL.
        fn name(entry: &HostCache) -> impl Iterator<Item = u8> + '_ {
            entry.name.iter().map(|&c| c as u8).take_while(|&c| c != 0)
        }

        pub(super) fn sort(hosts: &mut [HostCache]) {
            // Keep the original exchange order: equal names need not be stable.
            for i in 0..hosts.len() {
                for j in i + 1..hosts.len() {
                    if name(&hosts[j]).lt(name(&hosts[i])) {
                        hosts.swap(i, j);
                    }
                }
            }
        }

        pub(super) fn retry_delay(elapsed: f64, transmit: bool) -> Option<f64> {
            if transmit {
                (elapsed < 0.5).then_some(0.75)
            } else {
                (elapsed < 1.5).then_some(0.1)
            }
        }
    }

    pub(super) use crate::client_static::dedicated;

    /// # Safety
    /// Only the engine thread may inspect the current listen flag.
    pub(super) unsafe fn listening() -> bool {
        // SAFETY: caller serializes access to the global flag.
        let state = unsafe { net_listening };
        state != 0
    }

    /// # Safety
    /// Register once on the engine thread before host initialization ends.
    pub(super) unsafe fn register_commands() {
        const COMMANDS: [(&CStr, unsafe extern "C" fn()); 4] = [
            (c"slist", NET_Slist_f),
            (c"listen", listen),
            (c"maxplayers", max_players),
            (c"port", port),
        ];
        for (name, callback) in COMMANDS {
            // SAFETY: the registry keeps these static names and ABI-compatible
            // functions and invokes them with command arguments on this thread.
            unsafe { Cmd_AddCommand(name.as_ptr(), Some(callback)) };
        }
    }

    /// # Safety
    /// Called by the engine's command dispatcher with live arguments and drivers.
    unsafe extern "C" fn listen() {
        // SAFETY: this invocation owns the command argument state.
        if unsafe { Cmd_Argc() } != 2 {
            // SAFETY: the console accepts the current flag promoted to int.
            unsafe { CON_Printf(0, c"\"listen\" is \"%d\"\n".as_ptr(), listening() as c_int) };
            return;
        }
        // SAFETY: argument 1 is a live C string and the flag is engine-owned.
        unsafe { net_listening = (atoi(Cmd_Argv(1)) != 0) as c_int };
        let notify = |_, d: *mut NetDriver| {
            // SAFETY: each_driver supplies a live entry.
            if unsafe { (*d).initialized != 0 } {
                // SAFETY: re-read the flag for each initialized driver's hook.
                unsafe { (*d).listen.unwrap()(net_listening) };
            }
        };
        // SAFETY: the initialized engine owns the table and cursor.
        unsafe { each_driver(notify) };
    }

    /// # Safety
    /// Called on the engine thread with active command arguments, live server
    /// state, command buffer and cvar registry.
    unsafe extern "C" fn max_players() {
        // SAFETY: the dispatcher has installed this command's arguments.
        if unsafe { Cmd_Argc() } != 2 {
            // SAFETY: the format takes the engine's current integer limit.
            unsafe { CON_Printf(0, c"\"maxplayers\" is \"%d\"\n".as_ptr(), svs.maxclients) };
            return;
        }
        // SAFETY: the engine thread owns server state.
        if unsafe { crate::server_client_h2::sv.active != 0 } {
            // SAFETY: the literal has no format arguments.
            unsafe { CON_Printf(0, c"maxplayers can not be changed while a server is running.\n".as_ptr()) };
            return;
        }
        // SAFETY: argument 1 exists and is terminated. Read the live limit
        // after parsing, without retaining the argument pointer.
        let requested = unsafe { atoi(Cmd_Argv(1)) };
        // SAFETY: the server's configured limit is readable on this thread.
        let limit = unsafe { svs.maxclientslimit };
        let (n, clamped) = policy::max_players(requested, limit);
        if clamped {
            // SAFETY: n is the integer expected by the format.
            unsafe { CON_Printf(0, c"\"maxplayers\" set to \"%d\"\n".as_ptr(), n) };
        }
        // SAFETY: read the live listen flag after any console callback.
        if let Some(text) = policy::listen_change(n, unsafe { listening() }) {
            // SAFETY: queue a static command before publishing the new limit.
            unsafe { Cbuf_AddText(text.as_ptr()) };
        }
        let value = if n == 1 { c"0" } else { c"1" };
        // SAFETY: the engine owns the limit and registry; both strings are
        // static and the cvar callback must observe the new limit.
        unsafe {
            svs.maxclients = n;
            Cvar_Set(c"deathmatch".as_ptr(), value.as_ptr());
        }
    }

    /// # Safety
    /// Called on the engine thread with live arguments and command buffer.
    unsafe extern "C" fn port() {
        // SAFETY: the dispatcher has installed the argument state.
        if unsafe { Cmd_Argc() } != 2 {
            // SAFETY: the format takes the current integer port.
            unsafe { CON_Printf(0, c"\"port\" is \"%d\"\n".as_ptr(), net_hostport) };
            return;
        }
        // SAFETY: argument 1 exists and is a terminated string.
        let n = unsafe { atoi(Cmd_Argv(1)) };
        if !policy::valid_port(n) {
            // SAFETY: the literal has no format arguments.
            unsafe { CON_Printf(0, c"Bad value, must be between 1 and 65534\n".as_ptr()) };
            return;
        }
        // SAFETY: the engine thread owns both ports and the listen flag.
        let restart = unsafe {
            DEFAULTnet_hostport = n;
            net_hostport = n;
            listening()
        };
        if restart {
            // SAFETY: both commands are static and the command buffer is live.
            unsafe {
                Cbuf_AddText(c"listen 0\n".as_ptr());
                Cbuf_AddText(c"listen 1\n".as_ptr());
            }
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

    /// # Safety
    /// Run on the engine thread with a live console and list cursor.
    unsafe fn header() {
        // SAFETY: both console strings are literals without conversions.
        unsafe {
            CON_Printf(0, c"Server      Connect  Map         Users\n".as_ptr());
            CON_Printf(0, c"----------- -------- ----------- -----\n".as_ptr());
        }
        // SAFETY: reset the engine-owned cursor only after both prints.
        unsafe { LAST_SHOWN = 0 };
    }

    const ROW_SIZE: usize = 64;
    static mut ROW: [c_char; ROW_SIZE] = [0; ROW_SIZE];

    // Console output is incremental. The menu instead needs a persistent
    // buffer, untouched by console prints or invalid indices.
    /// # Safety
    /// `index` must name an occupied entry with valid driver indices and
    /// string fields. The engine thread must own the cache and output buffer.
    unsafe fn print_row(index: c_int, menu: bool) {
        // SAFETY: the caller selected a live cache entry. Copy scalars and
        // raw field addresses only; no borrowed entry survives output.
        let entry = unsafe { &raw const hostcache[index as usize] };
        // SAFETY: these fields are initialized by the discovering driver.
        let (name, map, users, maxusers, local) = unsafe {
            ((&raw const (*entry).name).cast::<c_char>(),
             (&raw const (*entry).map).cast::<c_char>(),
             (*entry).users, (*entry).maxusers, (*entry).driver == 0)
        };
        let service = if local {
            // SAFETY: the client table starts with the loopback driver.
            unsafe { (*driver(0)).name }
        } else {
            // SAFETY: the remote entry's LAN index names a live service.
            let base = (&raw const net_landrivers).cast::<NetLandriver>();
            unsafe { (*base.add((*entry).ldriver as usize)).name }
        };
        let fmt = policy::row_format(maxusers).as_ptr();
        if menu {
            // SAFETY: ROW has ROW_SIZE writable bytes. Both formats take
            // three strings; the long format also consumes the two ints.
            unsafe { q_snprintf((&raw mut ROW).cast(), ROW_SIZE, fmt, name, service, map, users, maxusers) };
        } else {
            // SAFETY: identical format arguments; the console does not use ROW.
            unsafe { CON_Printf(0, fmt, name, service, map, users, maxusers) };
        }
    }

    /// # Safety
    /// The engine thread owns the list cursor, console and bounded cache.
    /// Occupied slots must meet print_row's requirements.
    unsafe fn print_new() {
        // SAFETY: the display cursor is initialized by the header.
        let mut i = unsafe { LAST_SHOWN };
        // SAFETY: console output may change the cache count; re-read each pass.
        while i < unsafe { hostCacheCount } {
            // SAFETY: i is below the current occupied count.
            unsafe { print_row(i, false) };
            i += 1;
        }
        // SAFETY: only this thread publishes the new display cursor.
        unsafe { LAST_SHOWN = i };
    }

    /// # Safety
    /// The engine thread must own the list state and console.
    unsafe fn trailer() {
        // SAFETY: inspect the current engine-owned count.
        let text = if unsafe { hostCacheCount != 0 } {
            c"== end list ==\n\n"
        } else {
            c"No Hexen II servers found.\n\n"
        };
        // SAFETY: neither literal has formatting directives.
        unsafe { CON_Printf(0, text.as_ptr()) };
    }

    /// # Safety
    /// Run on the engine thread with a live console and populated cache.
    /// Occupied entries must contain valid strings and driver indices.
    #[no_mangle]
    pub unsafe extern "C" fn H2Net_PrintSlist() {
        // SAFETY: initialize the display cursor on the engine thread.
        unsafe { header() };
        // SAFETY: print the live cache, not a snapshot from before the header.
        unsafe { print_new() };
        // SAFETY: the console and list state remain live after output.
        unsafe { trailer() };
    }

    /// # Safety
    /// The engine thread owns the discovery state and initialized poll queue.
    /// When no search is running, neither static discovery node may be queued.
    #[no_mangle]
    pub unsafe extern "C" fn NET_Slist_f() {
        // SAFETY: only the engine thread starts and completes searches.
        if unsafe { slistInProgress != 0 } {
            return;
        }
        // SAFETY: the engine owns the current search flags.
        if unsafe { slistSilent == 0 } {
            // SAFETY: the literal and list header use the live console.
            unsafe {
                CON_Printf(0, c"Looking for Hexen II servers...\n".as_ptr());
                header();
            }
        }
        // SAFETY: mark the search active before sampling the clock.
        unsafe {
            slistInProgress = 1;
            START = Sys_DoubleTime();
        }
        // SAFETY: the idle search's two distinct static nodes are unqueued
        // and remain live through callbacks and any self-rescheduling.
        unsafe {
            SchedulePollProcedure(&raw mut SEND, 0.0);
            SchedulePollProcedure(&raw mut POLL, 0.1);
        }
        // SAFETY: clear the engine-owned count after both clock samples.
        unsafe { hostCacheCount = 0 };
    }

    /// # Safety
    /// The engine thread must have exclusive access to the cache, with the
    /// count in bounds and the occupied entries initialized.
    #[no_mangle]
    pub unsafe extern "C" fn NET_SlistSort() {
        // SAFETY: the cache is exclusively accessible for this callback-free
        // sort. No borrowed cache data escapes to callers or drivers.
        let (cache, count) = unsafe { (&mut *(&raw mut hostcache), hostCacheCount as usize) };
        policy::sort(&mut cache[..count]);
    }

    /// # Safety
    /// Run on the engine thread with valid cache strings and driver indices.
    /// Consume the result before the next valid menu row overwrites it.
    #[no_mangle]
    pub unsafe extern "C" fn NET_SlistPrintServer(index: c_int) -> *const c_char {
        // SAFETY: check against the current engine-owned count.
        if index < 0 || index >= unsafe { hostCacheCount } {
            return c"".as_ptr();
        }
        // SAFETY: the index identifies an occupied entry; ROW is writable.
        unsafe { print_row(index, true) };
        (&raw const ROW).cast()
    }

    /// # Safety
    /// Run on the engine thread with a valid cache. The returned pointer
    /// aliases the cache; consume it before the next change to that slot.
    #[no_mangle]
    pub unsafe extern "C" fn NET_SlistPrintServerName(index: c_int) -> *const c_char {
        // SAFETY: only the engine thread changes the count.
        if index < 0 || index >= unsafe { hostCacheCount } {
            return c"".as_ptr();
        }
        // SAFETY: the validated slot has a live inline address string.
        unsafe { (&raw const hostcache[index as usize].cname).cast() }
    }

    /// # Safety
    /// Run on the engine thread during discovery with live drivers. Searches
    /// must preserve the driver cursor contract and bounded cache.
    unsafe fn search(transmit: c_int) {
        let probe = |index, d: *mut NetDriver| {
            // SAFETY: the visitor receives the live entry. Re-read the local
            // search preference for each driver, including after reentry.
            if unsafe { (slistLocal != 0 || !is_loop(index)) && (*d).initialized != 0 } {
                // SAFETY: initialized client drivers have a search callback.
                unsafe { (*d).search_for_hosts.unwrap()(transmit) };
            }
        };
        // SAFETY: the active search owns the driver walk on this thread.
        unsafe { each_driver(probe) };
    }

    /// # Safety
    /// Called by the engine poller after removing SEND during a live search.
    unsafe extern "C" fn send(_: *mut c_void) {
        // SAFETY: discovery is active and the driver table is initialized.
        unsafe { search(1) };
        // SAFETY: sample the live start time after the engine clock returns.
        let elapsed = unsafe { Sys_DoubleTime() - START };
        if let Some(delay) = policy::retry_delay(elapsed, true) {
            // SAFETY: SEND was detached before dispatch and has static storage.
            unsafe { SchedulePollProcedure(&raw mut SEND, delay) };
        }
    }

    /// # Safety
    /// Called by the engine poller after removing POLL during a live search.
    unsafe extern "C" fn poll(_: *mut c_void) {
        // SAFETY: discovery is active and the driver table is initialized.
        unsafe { search(0) };
        // SAFETY: read the live flag after the driver callbacks.
        if unsafe { slistSilent == 0 } {
            // SAFETY: discovery drivers populated the bounded host cache.
            unsafe { print_new() };
        }
        // SAFETY: the active search owns the start time on this thread.
        let elapsed = unsafe { Sys_DoubleTime() - START };
        if let Some(delay) = policy::retry_delay(elapsed, false) {
            // SAFETY: POLL is a detached, static node.
            unsafe { SchedulePollProcedure(&raw mut POLL, delay) };
            return;
        }
        // SAFETY: consult the live flag after the console and clock calls.
        if unsafe { slistSilent == 0 } {
            // SAFETY: the search still owns the list and console.
            unsafe { trailer() };
        }
        // SAFETY: finish this search only after its last console callback.
        unsafe {
            slistInProgress = 0;
            slistSilent = 0;
            slistLocal = 1;
        }
    }
}
