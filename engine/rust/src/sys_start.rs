// SPDX-License-Identifier: GPL-2.0-or-later
// Shared system services, startup and scheduling from sys_unix.c and sys_win.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;
use crate::host_args::QuakeParmsC;
use core::ffi::{c_char, c_int, c_void, CStr};
use core::ptr::{null, null_mut};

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

use crate::libc_ffi::{atoi, host_parms, COM_CheckParm, COM_ValidateByteorder, CON_Printf, fflush,
                      Host_Init, malloc, Sys_CheckSDL, Sys_Error};

use crate::Text as Str;
use crate::print_flags::PRINT_TERMONLY as TERM;
#[cfg(feature = "sys_win")]
use crate::sys_win as platform;
#[cfg(not(feature = "sys_win"))]
use crate::sys_unix as platform;
use platform::{Find, Sys_PrintTerm};

// A client binary still needs SDL when launched with -dedicated.
pub(crate) const CLIENT: bool =
    !cfg!(any(feature = "sys_unix_server", feature = "h2ded_target", feature = "hwsv_target"));

extern "C" {
    static HW_SysPlatform: Str;
    static HW_SysEngine: f64;
    static HW_SysVersion: Str;
    #[cfg_attr(all(test, feature = "sys_win"), link_name = "finish")]
    fn exit(status: c_int) -> !;
}

#[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
extern "C" {
    static HW_SysRelease: Str;
    #[cfg(not(feature = "sv_main_hw"))]
    static mut sv_logfile: *mut c_void;
}
#[cfg(all(feature = "sv_main_hw", any(feature = "sys_unix_hw", feature = "hwsv_target")))]
use crate::hw_server::sv_logfile;
#[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
use crate::libc_ffi::fprintf;

#[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
extern "C" {
    static HW_SysOptions: c_int;
    static mut con_debuglog: u32;
    fn LOG_Init(parms: *mut QuakeParmsC);
    fn LOG_Print(text: Str);
    fn Host_Shutdown();
}

// Each caller owns its fsfind_t, including the save worker. A null name
// result need not mean a failed open: only the handle determines ownership.
/// # Safety
/// Supply an exclusive unopened context and separate readable C strings.
/// Consume names before advancing and close even after a null first result.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindFirstFile(ctx: *mut Find, path: Str, pattern: Str) -> Str {
    // SAFETY: initialize both outputs without reading caller bytes. Only the
    // initialized handle is borrowed; the rest of the name may be unwritten.
    unsafe {
        (*ctx).priv_ = null_mut();
        let name = (&raw mut (*ctx).name).cast::<c_char>();
        *name = 0;
        platform::find_first(path, pattern, &mut (*ctx).priv_, name)
    }
}

/// # Safety
/// Supply the exclusive context initialized by FindFirst. Consume the
/// borrowed name before advancing or closing the search.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindNextFile(ctx: *mut Find) -> Str {
    // SAFETY: FindFirst left a null or exclusively owned live handle.
    let handle = unsafe { (*ctx).priv_ };
    if handle.is_null() {
        return null();
    }
    // SAFETY: the caller's name buffer has the target's full path capacity.
    unsafe { platform::find_next(handle, (&raw mut (*ctx).name).cast()) }
}

/// # Safety
/// Supply an exclusive context previously initialized by FindFirst.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindClose(ctx: *mut Find) {
    // SAFETY: take ownership once, leaving failed and repeated closes inert.
    let handle = unsafe { core::mem::replace(&mut (*ctx).priv_, null_mut()) };
    if !handle.is_null() {
        unsafe { platform::find_close(handle); }
    }
}

// Neither fatal errors nor quits use the host's recoverable abort protocol.
// hwsv has its own log and does not run the Hexen II shutdown sequence.
/// # Safety
/// Run on the host thread with published parms and a terminated message
/// that remains live through logging, shutdown and platform reporting.
#[no_mangle]
pub unsafe extern "C" fn HW_SysFatal(text: Str) -> ! {
    // SAFETY: the host thread owns the error counter, including nested errors.
    unsafe { (*host_parms).errstate = (*host_parms).errstate.wrapping_add(1); }
    #[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
    {
        // SAFETY: a non-null server stream stays open until shutdown.
        let log = unsafe { sv_logfile };
        if !log.is_null() {
            // SAFETY: text matches %s; finish the stream before exiting.
            unsafe {
                fprintf(log, c"\nFATAL ERROR: %s\n\n".as_ptr(), text);
                fflush(log);
            }
        }
    }
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    {
        let prefix = c"\nFATAL ERROR: ".as_ptr();
        let suffix = c"\n\n".as_ptr();
        // SAFETY: log state is serialized on the host thread.
        if unsafe { con_debuglog } != 0 {
            // SAFETY: the three strings remain live through each write.
            unsafe {
                LOG_Print(prefix);
                LOG_Print(text);
                LOG_Print(suffix);
            }
        }
        // SAFETY: host owns shutdown and handles partially initialized state.
        unsafe { Host_Shutdown(); }
    }
    // SAFETY: message outlives shutdown; fatal paths terminate via the CRT.
    unsafe { platform::fatal(text); }
    unsafe { exit(1) }
}

/// # Safety
/// Call on the host thread when the host and platform may shut down.
#[no_mangle]
pub unsafe extern "C" fn Sys_Quit() -> ! {
    // SAFETY: host teardown precedes platform teardown and CRT exit.
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    unsafe { Host_Shutdown(); }
    unsafe { platform::quit(); }
    unsafe { exit(0) }
}

/// # Safety
/// Startup must have initialized the target's print destination.
pub(crate) unsafe fn version() {
    #[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
    {
        // SAFETY: the target exports a double and process-lifetime C strings.
        unsafe { CON_Printf(TERM, c"HexenWorld server %4.2f (%s)\n".as_ptr(), HW_SysEngine, HW_SysPlatform); }
        unsafe { CON_Printf(TERM, c"Hammer of Thyrion, release %s (%s)\n".as_ptr(), HW_SysVersion, HW_SysRelease); }
    }
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    {
        let (flags, engine) = if cfg!(any(feature = "sys_unix_server", feature = "h2ded_target")) {
            (TERM, c"Hexen II dedicated server %4.2f\n")
        } else {
            // Con_Infof(SYS): CON_REPORT_FLAGS(SYS) from printsys.h.
            (4 | 8 | (1 << 8), c"Based on Hexen II %4.2f and Hammer of Thyrion 1.5.10\n")
        };
        // SAFETY: the target strings and double match the selected formats.
        unsafe {
            CON_Printf(flags, c"Hexenwail %s (%s)\n".as_ptr(), HW_SysVersion, HW_SysPlatform);
            CON_Printf(flags, engine.as_ptr(), HW_SysEngine);
        }
    }
}

/// # Safety
/// Call on the startup thread with a readable argv[0] and terminal.
#[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
unsafe fn help(argv: *mut *mut c_char, userdir: bool) {
    // SAFETY: the target owns the option mask; argv[0] matches %s.
    let options = unsafe { HW_SysOptions };
    unsafe { CON_Printf(TERM, c"Usage: %s [options]\n".as_ptr(), *argv); }
    // SAFETY: help emits only static, terminated strings on this thread.
    policy::help(options, userdir, |s| unsafe { Sys_PrintTerm(s.as_ptr()) });
}

/// # Safety
/// Call on the startup thread with the terminal initialized.
#[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
unsafe fn help(_: *mut *mut c_char, _: bool) {
    // SAFETY: static message and caller-initialized terminal.
    unsafe { Sys_PrintTerm(c"See the documentation for details\n".as_ptr()); }
}

enum Action {
    Run,
    Version,
    Help,
}

// First match wins, before host_parms is published and COM_CheckParm is usable.
/// # Safety
/// Supply argc readable, terminated arguments and an initialized terminal.
pub(crate) unsafe fn early_exit(argc: c_int, argv: *mut *mut c_char, userdir: bool) -> bool {
    // SAFETY: the platform has set up output before processing early actions.
    unsafe { version(); }
    // SAFETY: each pointer is within the caller's argv. No host call
    // intervenes while the policy reads these strings.
    let args = (1..argc).map(|i| unsafe { CStr::from_ptr(*argv.add(i as usize)) }.to_bytes());
    match policy::action(args) {
        Action::Run => false,
        Action::Version => true,
        Action::Help => {
            // SAFETY: argv[0] remains live through the usage message.
            unsafe { help(argv, userdir); }
            true
        }
    }
}

/// # Safety
/// Enter once on the startup thread. Supply the published, writable host
/// parameters with live argv and directory strings and no existing hunk.
pub(crate) unsafe fn prepare(p: *mut QuakeParmsC) {
    // SAFETY: startup owns the log and flags. HexenWorld records the actual
    // argument index instead of opening the Hexen II console log.
    #[cfg(any(feature = "sys_unix_hw", feature = "hwsv_target"))]
    unsafe { devlog = COM_CheckParm(c"-devlog".as_ptr()); }
    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    unsafe { LOG_Init(p); }

    // WinMain already selected its console before printing the version.
    #[cfg(all(feature = "sys_unix", not(feature = "sys_unix_server")))]
    unsafe { isDedicated = (COM_CheckParm(c"-dedicated".as_ptr()) != 0) as c_int; }
    if !CLIENT {
        // SAFETY: read each terminated path separately across print callbacks.
        unsafe {
            CON_Printf(TERM, c"basedir is: %s\n".as_ptr(), (*p).basedir);
            CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), (*p).userdir);
        }
    }
    // SAFETY: validate platform prerequisites before allocating the host hunk.
    unsafe { COM_ValidateByteorder(); }
    if CLIENT {
        unsafe { Sys_CheckSDL(); }
    }

    // All targets must fit the same large BSP2 maps (#79).
    // SAFETY: publish the default before querying the active argument list.
    unsafe { (*p).memsize = 512 * 1024 * 1024; }
    let i = unsafe { COM_CheckParm(c"-heapsize".as_ptr()) };
    // SAFETY: COM returns zero or a valid index. Only read a following
    // argument when present and use CRT atoi for its historical semantics.
    if i != 0 && i < unsafe { (*p).argc } - 1 {
        let kb = unsafe { atoi(*(*p).argv.add(i as usize + 1)) };
        // SAFETY: p is writable and no host borrow spans the query.
        unsafe { (*p).memsize = kb.wrapping_mul(1024); }
    }
    // SAFETY: allocate through the host CRT and transfer ownership to p.
    let base = unsafe { malloc((*p).memsize as usize) };
    unsafe { (*p).membase = base; }
    if base.is_null() {
        // SAFETY: both the format and diagnostic have static storage.
        unsafe { Sys_Error(c"%s".as_ptr(), c"Insufficient memory.".as_ptr()); }
    }
}

// Dedicated hosts terminate on failure; no frame can jump back across Rust.
// A frame can change sys_ticrate, so sample it again on each poll.
/// # Safety
/// Enter once with published parameters, hunk and live clock callbacks.
/// Host initialization and frames must return normally or terminate.
#[cfg(any(feature = "sys_win", all(feature = "sys_unix_server", not(feature = "sys_unix_hw"))))]
pub(crate) unsafe fn h2ded_loop(
    now: unsafe extern "C" fn() -> f64,
    sleep: unsafe extern "C" fn(core::ffi::c_ulong),
) -> ! {
    #[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
    use crate::host_rules::sys_ticrate;
    #[cfg(not(all(feature = "engine_storage", feature = "sv_main_init")))]
    extern "C" { static mut sys_ticrate: CvarC; }
    use crate::libc_ffi::Host_Frame;
    // SAFETY: the dedicated host owns initialization and frame recovery.
    unsafe { Host_Init(); }
    // SAFETY: each callback runs synchronously, with no live host references.
    // Fetch the potentially changed ticrate on every poll.
    policy::h2ded(|| unsafe { now() }, || unsafe { sys_ticrate.value },
                  |ms| unsafe { sleep(ms) }, |dt| unsafe { Host_Frame(dt) })
}

/// # Safety
/// Enter once with published parameters, hunk and a live clock. Server
/// initialization and callbacks must not unwind or jump across Rust.
#[cfg(any(feature = "sys_win", feature = "sys_unix_hw"))]
pub(crate) unsafe fn hwsv_loop(now: unsafe extern "C" fn() -> f64) -> ! {
    #[cfg(feature = "quakefs")]
    use crate::quakefs::{FS_GetGamedir, FS_GetUserdir};
    #[cfg(not(feature = "quakefs"))]
    use crate::libc_ffi::{FS_GetGamedir, FS_GetUserdir};
    #[cfg(feature = "sv_main_hw")]
    use crate::sv_main_hw::{SV_Frame, SV_Init};
    #[cfg(not(feature = "sv_main_hw"))]
    use crate::libc_ffi::{SV_Frame, SV_Init};
    #[cfg(all(feature = "net_udp_hw", any(unix, windows)))]
    use crate::net_udp_hw::HWNET_CheckReadTimeout as NET_CheckReadTimeout;
    #[cfg(not(all(feature = "net_udp_hw", any(unix, windows))))]
    use crate::libc_ffi::NET_CheckReadTimeout;

    // SAFETY: SV_Init publishes the filesystem's terminated directory names.
    unsafe { SV_Init(); }
    unsafe {
        CON_Printf(TERM, c"gamedir is: %s\n".as_ptr(), FS_GetGamedir());
        CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), FS_GetUserdir());
    }
    // SAFETY: callbacks run serially on the server thread and borrow no host state.
    policy::hwsv(|| unsafe { now() }, |s, us| unsafe { NET_CheckReadTimeout(s, us) },
                 |dt| unsafe { SV_Frame(dt) })
}

// The client establishes its recovery points inside Host_Init/Host_Frame.
// On web the C entry must call Sys_MainLoop after we return: Emscripten's
// simulated infinite loop throws back to JS, never through a Rust frame.
/// # Safety
/// Enter once on the main thread with published parameters and hunk.
#[cfg(any(feature = "sys_win", not(feature = "sys_unix_server")))]
pub(crate) unsafe fn client_loop() -> c_int {
    #[cfg(feature = "platform_web")]
    use crate::platform_web::Sys_SDLShutdown;
    extern "C" {
        fn Sys_SDLInit();
        #[cfg(not(feature = "platform_web"))]
        fn Sys_SDLShutdown();
        fn atexit(callback: unsafe extern "C" fn()) -> c_int;
        #[cfg(not(target_family = "wasm"))]
        fn Sys_MainLoop();
    }
    // SAFETY: after SDL init, register the process-lifetime shutdown callback
    // before Host_Init can terminate the process.
    unsafe { Sys_SDLInit(); }
    unsafe { atexit(Sys_SDLShutdown); }
    // SAFETY: recovery points stay inside the native host calls.
    unsafe { Host_Init(); }
    #[cfg(not(target_family = "wasm"))]
    unsafe { Sys_MainLoop(); }
    0
}

mod policy {
    #![forbid(unsafe_code)]
    use super::Action;

    pub(super) fn action<'a>(args: impl Iterator<Item = &'a [u8]>) -> Action {
        for arg in args {
            match arg {
                b"-v" | b"-version" | b"--version" => return Action::Version,
                b"-h" | b"-help" | b"--help" | b"-?" => return Action::Help,
                _ => {}
            }
        }
        Action::Run
    }

    #[cfg(not(any(feature = "sys_unix_hw", feature = "hwsv_target")))]
    pub(super) fn help(options: i32, userdir: bool, print: impl Fn(&'static core::ffi::CStr)) {
        let client = !cfg!(any(feature = "sys_unix_server", feature = "h2ded_target"));
        print(c"     [-v | --version]        Display version information\n");
        if client {
            print(c"     [-developer]            Show startup diagnostics\n");
            print(c"     [-trace]                Show detailed diagnostics\n");
            print(c"     [-devlog]               Write a full diagnostic log\n");
        }
        if options & 1 != 0 {
            print(c"     [-noportals]            Disable the mission pack support\n");
        } else if options & 2 != 0 {
            print(c"     [-portals | -h2mp ]     Run the Portal of Praevus mission pack\n");
        }
        if client {
            print(c"     [-w | -window ]         Run the game windowed\n");
            print(c"     [-f | -fullscreen]      Run the game fullscreen\n");
            print(c"     [-width X [-height Y]]  Select screen size\n");
            if options & 4 != 0 {
                print(c"     [-bpp]                  Depth for GL fullscreen mode\n");
                print(c"     [-vsync]                Enable sync with monitor refresh\n");
                print(c"     [-g | -gllibrary]       Select 3D rendering library\n");
                print(c"     [-fsaa N]               Enable N sample antialiasing\n");
            }
            if options & 8 != 0 {
                print(c"     [-s | -nosound]         Run the game without sound\n");
                print(c"     [-sndchannels N]        Speakers: 2 (default), 4, 6 (5.1), 8 (7.1)\n");
            }
            if options & 16 != 0 {
                print(c"     [-sndsdl]               Use SDL sound\n");
            }
            print(c"     [-nomouse]              Disable mouse usage\n");
            print(c"     [-listen N]             Enable multiplayer with max N players\n");
        }
        print(c"     [-heapsize KB]          Heapsize (memory to allocate, in KB)\n");
        print(c"     [-vanillaprogs]         Ignore the bundled gamecode, use the game's own\n");
        if userdir {
            print(c"     [-userdir DIR]          Write configs and savegames to DIR\n");
        }
        print(c"\n");
    }

    #[cfg(any(feature = "sys_win", all(feature = "sys_unix_server", not(feature = "sys_unix_hw"))))]
    pub(super) fn h2ded(now: impl Fn() -> f64, ticrate: impl Fn() -> f32,
                        sleep: impl Fn(core::ffi::c_ulong), frame: impl Fn(f32)) -> ! {
        let mut old = now();
        loop {
            let time = now();
            let dt = time - old;
            if dt < ticrate() as f64 {
                sleep(1);
                continue;
            }
            frame(dt as f32);
            old = time;
        }
    }

    #[cfg(any(feature = "sys_win", feature = "sys_unix_hw"))]
    pub(super) fn hwsv(now: impl Fn() -> f64,
                       wait: impl Fn(core::ffi::c_long, core::ffi::c_long) -> i32,
                       frame: impl Fn(f32)) -> ! {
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
}
