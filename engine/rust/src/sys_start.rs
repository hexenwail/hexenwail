// SPDX-License-Identifier: GPL-2.0-or-later
// Shared process startup and dedicated scheduling from sys_unix.c and sys_win.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::CvarC;
use crate::zone::QuakeParmsC;
use core::ffi::{c_char, c_int, c_void, CStr};

#[no_mangle]
pub static mut sys_nostdout: CvarC = CvarC::new(c"sys_nostdout", c"0", 0);

#[cfg(not(any(feature = "sys_unix_server", feature = "h2ded_target", feature = "hwsv_target")))]
#[no_mangle]
pub static mut sys_throttle: CvarC =
    CvarC::new(c"sys_throttle", c"0.02", crate::cvar::CVAR_ARCHIVE);

#[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
#[no_mangle]
pub static mut devlog: c_int = 0;

#[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
#[no_mangle]
pub static mut isDedicated: c_int = cfg!(any(feature = "sys_unix_server", feature = "h2ded_target")) as c_int;

extern "C" {
    fn COM_CheckParm(name: *const c_char) -> c_int;
    fn atoi(value: *const c_char) -> c_int;
    fn malloc(size: usize) -> *mut c_void;
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum Action {
    Run,
    Version,
    Help,
}

// First match wins, before host_parms is published and COM_CheckParm is usable.
pub(crate) unsafe fn action(argc: c_int, argv: *mut *mut c_char) -> Action {
    for i in 1..argc {
        match CStr::from_ptr(*argv.add(i as usize)).to_bytes() {
            b"-v" | b"-version" | b"--version" => return Action::Version,
            b"-h" | b"-help" | b"--help" | b"-?" => return Action::Help,
            _ => {}
        }
    }
    Action::Run
}

// The host owns this hunk for the process lifetime. All targets must fit
// the same large BSP2 maps (#79), including a client's -dedicated run.
pub(crate) unsafe fn allocate(p: *mut QuakeParmsC) -> Result<(), &'static CStr> {
    (*p).memsize = 512 * 1024 * 1024;
    let i = COM_CheckParm(c"-heapsize".as_ptr());
    if i != 0 && i < (*p).argc - 1 {
        (*p).memsize = atoi(*(*p).argv.add(i as usize + 1)).wrapping_mul(1024);
    }
    (*p).membase = malloc((*p).memsize as usize);
    if (*p).membase.is_null() {
        return Err(c"Insufficient memory.");
    }
    Ok(())
}

// Dedicated hosts terminate on failure; no frame can jump back across Rust.
// A frame can change sys_ticrate, so sample it again on each poll.
#[cfg(any(feature = "sys_win", all(feature = "sys_unix_server", not(feature = "sys_unix_hw"))))]
pub(crate) unsafe fn h2ded_loop(
    now: unsafe extern "C" fn() -> f64,
    sleep: unsafe extern "C" fn(core::ffi::c_ulong),
    frame: unsafe extern "C" fn(f32),
) -> ! {
    extern "C" { static sys_ticrate: CvarC; }
    let mut old = now();
    loop {
        let time = now();
        let dt = time - old;
        if dt < sys_ticrate.value as f64 {
            sleep(1);
            continue;
        }
        frame(dt as f32);
        old = time;
    }
}

#[cfg(any(feature = "sys_win", feature = "sys_unix_hw"))]
pub(crate) unsafe fn hwsv_loop(
    now: unsafe extern "C" fn() -> f64,
    wait: unsafe extern "C" fn(core::ffi::c_long, core::ffi::c_long) -> c_int,
    frame: unsafe extern "C" fn(f32),
) -> ! {
    const HEARTBEAT: f64 = 0.05;
    frame(HEARTBEAT as f32);
    let mut old = now() - HEARTBEAT;
    loop {
        if wait(0, 10000) == -1 {
            continue;
        }
        let time = now();
        let dt = time - old;
        old = time;
        frame(dt as f32);
    }
}

// The client establishes its recovery points inside Host_Init/Host_Frame.
// On web the C entry must call Sys_MainLoop after we return: Emscripten's
// simulated infinite loop throws back to JS, never through a Rust frame.
#[cfg(any(feature = "sys_win", not(feature = "sys_unix_server")))]
pub(crate) unsafe fn client_loop() -> c_int {
    #[cfg(feature = "platform_web")]
    use crate::platform_web::Sys_SDLShutdown;
    extern "C" {
        fn Sys_SDLInit();
        #[cfg(not(feature = "platform_web"))]
        fn Sys_SDLShutdown();
        fn atexit(callback: unsafe extern "C" fn()) -> c_int;
        fn Host_Init();
        #[cfg(not(target_family = "wasm"))]
        fn Sys_MainLoop();
    }
    Sys_SDLInit();
    atexit(Sys_SDLShutdown);
    Host_Init();
    #[cfg(not(target_family = "wasm"))]
    Sys_MainLoop();
    0
}
