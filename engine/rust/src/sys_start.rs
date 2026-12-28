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

type Str = *const c_char;
const TERM: u32 = 1; // _PRINT_TERMONLY
#[cfg(feature = "sys_win")]
use crate::sys_win as platform;
#[cfg(not(feature = "sys_win"))]
use crate::sys_unix as platform;
use platform::Sys_PrintTerm;

extern "C" {
    static HW_SysPlatform: Str;
    static HW_SysEngine: f64;
    static HW_SysVersion: Str;
    static mut host_parms: *mut QuakeParmsC;
    fn CON_Printf(flags: u32, fmt: Str, ...);
    #[cfg_attr(all(test, feature = "sys_win"), link_name = "finish")]
    fn exit(status: c_int) -> !;
}

#[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
extern "C" {
    static HW_SysRelease: Str;
    static mut sv_logfile: *mut c_void;
    fn fprintf(stream: *mut c_void, fmt: Str, ...) -> c_int;
    fn fflush(stream: *mut c_void) -> c_int;
}

#[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
extern "C" {
    static HW_SysOptions: c_int;
    static mut con_debuglog: u32;
    fn LOG_Print(text: Str);
    fn Host_Shutdown();
}

// Neither fatal errors nor quits use the host's recoverable abort protocol.
// hwsv has its own log and does not run the Hexen II shutdown sequence.
#[no_mangle]
pub unsafe extern "C" fn HW_SysFatal(text: Str) -> ! {
    (*host_parms).errstate = (*host_parms).errstate.wrapping_add(1);
    #[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
    if !sv_logfile.is_null() {
        fprintf(sv_logfile, c"\nFATAL ERROR: %s\n\n".as_ptr(), text);
        fflush(sv_logfile);
    }
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    {
        let prefix = c"\nFATAL ERROR: ".as_ptr();
        let suffix = c"\n\n".as_ptr();
        if con_debuglog != 0 {
            LOG_Print(prefix);
            LOG_Print(text);
            LOG_Print(suffix);
        }
        Host_Shutdown();
    }
    platform::fatal(text);
    exit(1)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_Quit() -> ! {
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    Host_Shutdown();
    platform::quit();
    exit(0)
}

pub(crate) unsafe fn version() {
    #[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
    {
        CON_Printf(TERM, c"HexenWorld server %4.2f (%s)\n".as_ptr(), HW_SysEngine, HW_SysPlatform);
        CON_Printf(TERM, c"Hammer of Thyrion, release %s (%s)\n".as_ptr(), HW_SysVersion, HW_SysRelease);
    }
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    {
        let (flags, engine) = if cfg!(any(feature = "sys_unix_server", feature = "h2ded_target")) {
            (TERM, c"Hexen II dedicated server %4.2f\n")
        } else {
            // Con_Infof(SYS): CON_REPORT_FLAGS(SYS) from printsys.h.
            (4 | 8 | (1 << 8), c"Based on Hexen II %4.2f and Hammer of Thyrion 1.5.10\n")
        };
        CON_Printf(flags, c"Hexenwail %s (%s)\n".as_ptr(), HW_SysVersion, HW_SysPlatform);
        CON_Printf(flags, engine.as_ptr(), HW_SysEngine);
    }
}

#[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
pub(crate) unsafe fn help(argv: *mut *mut c_char, userdir: bool) {
    let options = HW_SysOptions;
    CON_Printf(TERM, c"Usage: %s [options]\n".as_ptr(), *argv);
    Sys_PrintTerm(c"     [-v | --version]        Display version information\n".as_ptr());
    if !cfg!(any(feature = "sys_unix_server", feature = "h2ded_target")) {
        Sys_PrintTerm(c"     [-developer]            Show startup diagnostics\n".as_ptr());
        Sys_PrintTerm(c"     [-trace]                Show detailed diagnostics\n".as_ptr());
        Sys_PrintTerm(c"     [-devlog]               Write a full diagnostic log\n".as_ptr());
    }
    if options & 1 != 0 {
        Sys_PrintTerm(c"     [-noportals]            Disable the mission pack support\n".as_ptr());
    } else if options & 2 != 0 {
        Sys_PrintTerm(c"     [-portals | -h2mp ]     Run the Portal of Praevus mission pack\n".as_ptr());
    }
    if !cfg!(any(feature = "sys_unix_server", feature = "h2ded_target")) {
        Sys_PrintTerm(c"     [-w | -window ]         Run the game windowed\n".as_ptr());
        Sys_PrintTerm(c"     [-f | -fullscreen]      Run the game fullscreen\n".as_ptr());
        Sys_PrintTerm(c"     [-width X [-height Y]]  Select screen size\n".as_ptr());
        if options & 4 != 0 {
            Sys_PrintTerm(c"     [-bpp]                  Depth for GL fullscreen mode\n".as_ptr());
            Sys_PrintTerm(c"     [-vsync]                Enable sync with monitor refresh\n".as_ptr());
            Sys_PrintTerm(c"     [-g | -gllibrary]       Select 3D rendering library\n".as_ptr());
            Sys_PrintTerm(c"     [-fsaa N]               Enable N sample antialiasing\n".as_ptr());
        }
        if options & 8 != 0 {
            Sys_PrintTerm(c"     [-s | -nosound]         Run the game without sound\n".as_ptr());
            Sys_PrintTerm(c"     [-sndchannels N]        Speakers: 2 (default), 4, 6 (5.1), 8 (7.1)\n".as_ptr());
        }
        if options & 16 != 0 {
            Sys_PrintTerm(c"     [-sndsdl]               Use SDL sound\n".as_ptr());
        }
        Sys_PrintTerm(c"     [-nomouse]              Disable mouse usage\n".as_ptr());
        Sys_PrintTerm(c"     [-listen N]             Enable multiplayer with max N players\n".as_ptr());
    }
    Sys_PrintTerm(c"     [-heapsize KB]          Heapsize (memory to allocate, in KB)\n".as_ptr());
    Sys_PrintTerm(c"     [-vanillaprogs]         Ignore the bundled gamecode, use the game's own\n".as_ptr());
    if userdir {
        Sys_PrintTerm(c"     [-userdir DIR]          Write configs and savegames to DIR\n".as_ptr());
    }
    Sys_PrintTerm(c"\n".as_ptr());
}

#[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
pub(crate) unsafe fn help(_: *mut *mut c_char, _: bool) {
    Sys_PrintTerm(c"See the documentation for details\n".as_ptr());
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
