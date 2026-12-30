// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{Cbuf_Init, Cbuf_InsertText, Cmd_Init, Cmd_StuffCmds_f};
use crate::host_frame::{host_initialized, host_parms};
use crate::server_client_h2::sv;
#[cfg(not(feature = "h2ded_target"))]
use client::*;
use core::ffi::c_char;

extern "C" {
    fn COM_Init();
    fn PR_Init();
    fn Mod_Init();
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn puts(text: *const c_char) -> i32;
}

mod lifecycle {
    #![forbid(unsafe_code)]
    use core::sync::atomic::{AtomicBool, Ordering};

    pub(super) fn begin_shutdown() -> bool {
        static DOWN: AtomicBool = AtomicBool::new(false);
        // Recursion gate only; no host state is synchronized by this flag.
        !DOWN.swap(true, Ordering::Relaxed)
    }

    pub(super) fn heap_mib(bytes: i32) -> f64 {
        f64::from(bytes) / (1024.0 * 1024.0)
    }

    #[cfg(not(feature = "h2ded_target"))]
    pub(super) fn map_argument(option: i32, argc: i32) -> Option<usize> {
        if option > 0 && option + 1 < argc { Some((option + 1) as usize) } else { None }
    }

    #[cfg(not(feature = "h2ded_target"))]
    pub(super) fn millis(start: f64, end: f64) -> f64 {
        (end - start) * 1000.
    }
}

/// # Safety
/// Run once on the platform's host thread with live `host_parms`, its
/// argument strings and an exclusively supplied heap. Startup can invoke
/// commands and VM callbacks; retain no borrows into engine state.
#[no_mangle]
pub unsafe extern "C" fn Host_Init() {
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the platform clock is available before memory setup.
    unsafe {
        host_init_start = Sys_DoubleTime();
    }
    // SAFETY: the platform supplies the entire heap to Memory_Init.
    // Command storage and registries depend on that allocator, in order.
    unsafe {
        crate::zone::Memory_Init((*host_parms).membase, (*host_parms).memsize);
        Cbuf_Init();
        Cmd_Init();
        COM_Init();
        crate::sv_main_init::SV_Init();
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: sample the platform clock on the host thread.
    let core = unsafe { Sys_DoubleTime() };
    // SAFETY: the filesystem consumes the initialized command line and heap.
    unsafe { crate::quakefs::FS_Init() };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: time filesystem completion before registering forwarding.
    let files = unsafe { Sys_DoubleTime() };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: command dispatch is initialized; no commands are running yet.
    unsafe { crate::host_client_commands::init_forwarding() };
    // SAFETY: null selects the current game's initialized save directory.
    unsafe { crate::host_copy::Host_RemoveGIPFiles(core::ptr::null()) };
    #[cfg(not(feature = "h2ded_target"))]
    let config;
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: retain the startup config through input initialization.
    unsafe {
        config = crate::cfgfile::CFG_OpenConfig(c"config.cfg".as_ptr());
    }
    // SAFETY: local rules allocate clients before VM, model and network
    // registration. These calls retain no references to Rust locals.
    unsafe {
        crate::host_rules::Host_InitLocal();
        PR_Init();
        Mod_Init();
        crate::net_lifecycle_h2::NET_Init();
    }
    #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
    // SAFETY: the native listen host starts its save worker only once.
    unsafe { crate::host_async::Host_InitSave() };
    #[cfg(feature = "h2ded_target")]
    let flags = crate::server_client_h2::PRINT_DEVEL;
    #[cfg(not(feature = "h2ded_target"))]
    let flags = crate::server_client_h2::PRINT_DIAG_SYS;
    // SAFETY: host parameters outlive startup. The format consumes a double.
    let heap = lifecycle::heap_mib(unsafe { (*host_parms).memsize });
    // SAFETY: the host console is ready for startup diagnostics.
    unsafe { CON_Printf(flags, c"Heap: %.0f MiB\n".as_ptr(), heap) };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: all common subsystems are live and the config is still selected.
    unsafe { start_client(core, files, config) };
    #[cfg(feature = "h2ded_target")]
    // SAFETY: publish the persistent hunk mark before executing commands.
    // Dedicated command failures terminate; no host borrow spans dispatch.
    unsafe {
        use crate::cmd::{Cbuf_Execute, Cmd_ExecuteString, SRC_COMMAND};
        crate::sv_main_spawn::Host_MarkLevelMemory();
        host_initialized = 1;
        CON_Printf(
            crate::server_client_h2::PRINT_NORMAL,
            c"\n===== Hexen II dedicated server initialized ======\n\n".as_ptr(),
        );
        // Run the server script before +commands so the command line wins.
        crate::cvar::Cvar_UnlockAll();
        Cbuf_InsertText(c"exec server.cfg\n".as_ptr());
        Cbuf_Execute();
        Cmd_StuffCmds_f();
        Cbuf_Execute();
        if sv.active == 0 {
            Cmd_ExecuteString(c"map demo1".as_ptr(), SRC_COMMAND);
        }
    }
}

/// # Safety
/// Run on the host thread while platform services and the heap still
/// exist. This may be entered during partial initialization or recursively
/// from an error in a shutdown hook.
#[no_mangle]
pub unsafe extern "C" fn Host_Shutdown() {
    if !lifecycle::begin_shutdown() {
        // SAFETY: use a direct literal diagnostic, not the closing console.
        unsafe { puts(c"recursive shutdown".as_ptr()) };
        return;
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: only the first entry can stop saves and disable redraws.
    // Config writing checks initialization before consulting host state.
    unsafe {
        #[cfg(not(target_arch = "wasm32"))]
        crate::host_async::Host_ShutdownSave();
        scr_disabled_for_loading = 1;
        crate::host_config::Host_WriteConfiguration(c"config.cfg".as_ptr());
        #[cfg(feature = "cl_hw_serverdata")]
        HWCL_Shutdown();
    }
    // SAFETY: close transports after the optional HW client has detached.
    unsafe { crate::net_lifecycle_h2::NET_Shutdown() };
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: client services can still emit diagnostics during teardown.
    unsafe { shutdown_client() };
    // SAFETY: all other shutdown hooks have finished using the log.
    unsafe { crate::debuglog::LOG_Close() };
}

#[cfg(not(feature = "h2ded_target"))]
mod client {
    use super::*;
    #[cfg(not(feature = "silent_client"))]
    use crate::client_static::cls;
    use crate::client_static::dedicated;
    use crate::cmd::{Cbuf_AddText, Cmd_StartupScript};
    use crate::quakefs::{fs_filesize, FS_LoadHunkFile};
    use crate::server_client_h2::{PRINT_NONOTIFY, PRINT_SAFE};
    use core::{ffi::c_long, ptr::null_mut};

    #[no_mangle]
    pub(super) static mut host_init_start: f64 = 0.0;
    // Startup scripts can trigger screen updates before the final timestamp.
    #[no_mangle]
    static mut host_init_end: f64 = -1.0;
    #[no_mangle]
    static mut host_startup_script: i32 = 0;
    #[no_mangle]
    static mut host_basepal: *mut u8 = null_mut();
    #[no_mangle]
    static mut host_colormap: *mut u8 = null_mut();
    #[no_mangle]
    static mut host_colormapsize: c_long = 0;

    extern "C" {
        pub(super) fn Sys_DoubleTime() -> f64;
        pub(super) static mut scr_disabled_for_loading: i32;
        #[cfg(feature = "cl_hw_serverdata")]
        pub(super) fn HWCL_Shutdown();
        fn Sys_Error(fmt: *const c_char, ...) -> !;
        fn COM_CheckParm(name: *const c_char) -> i32;
        fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
        fn R_InitTextures();
        fn V_Init();
        fn Key_Init();
        fn Con_Init();
        fn M_Init();
        fn VID_Init(palette: *const u8);
        fn Draw_Init();
        fn SCR_Init();
        fn R_Init();
        fn Sbar_Init();
        fn CDAudio_Shutdown();
        fn BGM_Init() -> i32;
        fn IN_Init();
        fn Host_RunStartupScript();
        fn Cbuf_Execute();
        fn BGM_Shutdown();
        fn S_Shutdown();
        fn IN_Shutdown();
        fn VID_Shutdown();
        fn Con_ResetReport(category: i32);
        #[cfg(not(feature = "silent_client"))]
        fn BGM_PlayStartupMusic();
    }
    extern "C-unwind" {
        fn S_Init();
    }
    #[cfg(any(feature = "fluidsynth", feature = "winmm"))]
    extern "C" {
        fn MIDI_Init() -> i32;
        fn MIDI_Cleanup();
    }
    #[cfg(not(feature = "platform_web_soft"))]
    extern "C" {
        fn M_Display_DefaultPreset();
        static mut gl_texlevel: i32;
        static mut numgltextures: i32;
        fn R_TextEff_Apply();
    }

    /// # Safety
    /// Run during client startup with the game filesystem and persistent
    /// hunk live. Renderer consumers must not have started yet.
    unsafe fn palette() {
        // SAFETY: both paths are terminated; null requests no path id.
        // Hunk allocations remain live through video and renderer shutdown.
        let palette = unsafe { FS_LoadHunkFile(c"gfx/palette.lmp".as_ptr(), null_mut()) };
        // SAFETY: only startup publishes the global palette.
        unsafe { host_basepal = palette };
        if palette.is_null() {
            // SAFETY: fixed fatal diagnostic, no substitutions.
            unsafe { Sys_Error(c"Couldn't load gfx/palette.lmp".as_ptr()) };
        }
        // SAFETY: the loader publishes the byte count for this load.
        let colormap = unsafe { FS_LoadHunkFile(c"gfx/colormap.lmp".as_ptr(), null_mut()) };
        // SAFETY: publish the result before reporting a failed load.
        unsafe { host_colormap = colormap };
        if colormap.is_null() {
            // SAFETY: fixed fatal diagnostic, no substitutions.
            unsafe { Sys_Error(c"Couldn't load gfx/colormap.lmp".as_ptr()) };
        }
        // Both software lighting and the GL colormap LUT index every grade.
        // Capture fs_filesize before another file load can overwrite it.
        const MINIMUM: i32 = 256 * 64;
        // SAFETY: no intervening filesystem calls since loading colormap.lmp.
        let size = unsafe { fs_filesize };
        if size < MINIMUM as c_long {
            // SAFETY: size and minimum match the long and int conversions.
            unsafe {
                Sys_Error(
                    c"gfx/colormap.lmp is %ld bytes, need at least %d".as_ptr(),
                    size,
                    MINIMUM,
                );
            }
        }
        // SAFETY: publish the validated size before initializing video.
        unsafe { host_colormapsize = size };
    }

    /// # Safety
    /// Run once on the host thread after common initialization. `config`
    /// is the result of the still-current config open attempt. Startup
    /// scripts can reenter the host and replace client or server state.
    pub(super) unsafe fn start_client(core: f64, files: f64, config: i32) {
        const QUIET: u32 = PRINT_SAFE | PRINT_NONOTIFY;
        use lifecycle::millis;
        // SAFETY: renderer texture setup needs the initialized allocator.
        let setup = unsafe {
            R_InitTextures();
            Sys_DoubleTime()
        };
        let (mut assets, mut video, mut draw, mut renderer, mut audio) = (0., 0., 0., 0., 0.);
        // SAFETY: the client mode has been selected by Host_FindMaxClients.
        if !unsafe { dedicated() } {
            // SAFETY: the graphical client owns these subsystems. Load the
            // hunk assets and initialize the console before entering video.
            assets = unsafe {
                V_Init();
                crate::chase::Chase_Init();
                crate::wad::W_LoadWadFile(c"gfx.wad".as_ptr());
                Key_Init();
                Con_Init();
                M_Init();
                palette();
                Sys_DoubleTime()
            };
            // SAFETY: palette() published a live hunk palette for VID_Init.
            video = unsafe {
                VID_Init(host_basepal);
                Sys_DoubleTime()
            };
            // SAFETY: the video context is now available to drawing and UI.
            draw = unsafe {
                Draw_Init();
                SCR_Init();
                Sys_DoubleTime()
            };
            // SAFETY: renderer setup follows initialization of the screen.
            unsafe { R_Init() };
            // First launch only. Scripts and command-line overrides still win.
            #[cfg(not(feature = "platform_web_soft"))]
            if config < 0 {
                // SAFETY: the GL renderer and display menu are both live.
                unsafe { M_Display_DefaultPreset() };
            }
            #[cfg(feature = "platform_web_soft")]
            let _ = config;
            // SAFETY: status bar assets depend on renderer initialization.
            renderer = unsafe {
                Sbar_Init();
                Sys_DoubleTime()
            };
            // SAFETY: initialize the mixer before the music backends. No
            // Rust state is borrowed across the platform audio callbacks.
            audio = unsafe {
                S_Init();
                crate::cdaudio::CDAudio_Init();
                #[cfg(any(feature = "fluidsynth", feature = "winmm"))]
                MIDI_Init();
                BGM_Init();
                Sys_DoubleTime()
            };
            // SAFETY: input can still read the current startup config.
            unsafe {
                crate::cl_init::init();
                IN_Init();
            }
        }
        // SAFETY: the startup notice can now use the client console. No
        // remaining initialization step needs the open config handle.
        unsafe {
            crate::quakefs::FS_PrintStartupNotice();
            crate::cfgfile::CFG_CloseConfig();
        }
        #[cfg(not(feature = "platform_web_soft"))]
        // SAFETY: finish counting permanent textures before applying limits.
        unsafe {
            gl_texlevel = numgltextures;
            R_TextEff_Apply();
        }
        // SAFETY: the persistent hunk is complete. Publish initialization
        // before console or startup commands can trigger screen updates.
        let client = unsafe {
            crate::sv_main_spawn::Host_MarkLevelMemory();
            host_initialized = 1;
            CON_Printf(QUIET, c"\n".as_ptr());
            Sys_DoubleTime()
        };
        // SAFETY: re-read the client mode after initialization callbacks.
        if !unsafe { dedicated() } {
            // SAFETY: insertion consumes the script immediately. The C
            // trampoline catches host_abort below this frame, so both
            // success and recovery clear the startup marker.
            unsafe {
                Cbuf_InsertText(Cmd_StartupScript());
                host_startup_script = 1;
                Host_RunStartupScript();
                host_startup_script = 0;
            }
        }
        // SAFETY: scripts have returned; allow cvar writes before +commands.
        let scripts = unsafe {
            crate::cvar::Cvar_UnlockAll();
            Sys_DoubleTime()
        };
        // SAFETY: do not carry a client mode assumption across the script.
        if unsafe { dedicated() } {
            // SAFETY: dedicated commands execute with live argv and queue.
            // Check the server state only after the queue has drained.
            unsafe {
                Cmd_StuffCmds_f();
                Cbuf_Execute();
                if sv.active == 0 {
                    Cbuf_AddText(c"map demo1\n".as_ptr());
                }
            }
            return;
        }
        // SAFETY: the platform retains the command line through startup.
        let (i, argc) = unsafe { (COM_CheckParm(c"-map".as_ptr()), (*host_parms).argc) };
        if let Some(index) = lifecycle::map_argument(i, argc) {
            let mut cmd = [0; 256];
            // SAFETY: the index is below argc. Format the terminated map
            // argument into a bounded local buffer copied by the queue.
            unsafe {
                q_snprintf(
                    cmd.as_mut_ptr(),
                    cmd.len(),
                    c"map %s\n".as_ptr(),
                    *(*host_parms).argv.add(index),
                );
                Cbuf_AddText(cmd.as_ptr());
            }
        } else {
            #[cfg(not(feature = "silent_client"))]
            // SAFETY: these flags belong to the host thread after script dispatch.
            if unsafe { cls.state == 1 && sv.active == 0 && cls.demoplayback == 0 } {
                // SAFETY: the idle graphical client has initialized BGM.
                unsafe { BGM_PlayStartupMusic() };
            }
        }
        // SAFETY: publish the final timestamp before printing the summary.
        let (start, end) = unsafe {
            host_init_end = Sys_DoubleTime();
            (host_init_start, host_init_end)
        };
        let total = end - start;
        // SAFETY: the format consumes the elapsed time as a double.
        unsafe { CON_Printf(QUIET, c"\nHexenwail initialized in %.2f s\n".as_ptr(), total) };
        const PROFILE: u32 = QUIET | (7 << 8) | 16;
        // SAFETY: the twelve timing conversions each receive one double.
        unsafe {
            CON_Printf(PROFILE, c"Startup timings:\n  Core            %8.1f ms\n  Filesystem      %8.1f ms\n  Setup           %8.1f ms\n  Assets          %8.1f ms\n  Video           %8.1f ms\n  Drawing         %8.1f ms\n  Renderer        %8.1f ms\n  Audio           %8.1f ms\n  Client          %8.1f ms\n  Scripts         %8.1f ms\n  Map and music   %8.1f ms\n  Total           %8.1f ms\n".as_ptr(),
                millis(start, core), millis(core, files), millis(files, setup),
                millis(setup, assets), millis(assets, video), millis(video, draw),
                millis(draw, renderer), millis(renderer, audio), millis(audio, client),
                millis(client, scripts), millis(scripts, end), total * 1000.);
        }
    }

    /// # Safety
    /// Run only on the first host shutdown, with the platform and console
    /// still available, including during partial startup.
    pub(super) unsafe fn shutdown_client() {
        // SAFETY: only a graphical client owns the platform devices.
        if !unsafe { dedicated() } {
            // SAFETY: close music backends before the mixer they use.
            unsafe {
                BGM_Shutdown();
                CDAudio_Shutdown();
                #[cfg(any(feature = "fluidsynth", feature = "winmm"))]
                MIDI_Cleanup();
                S_Shutdown();
            }
            // SAFETY: release input while its video window still exists.
            unsafe {
                IN_Shutdown();
                VID_Shutdown();
            }
        }
        for category in 1..8 {
            // SAFETY: the console owns report categories 1 through 7.
            unsafe { Con_ResetReport(category) };
        }
    }
}
