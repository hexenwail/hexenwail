// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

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

#[no_mangle]
pub unsafe extern "C" fn Host_Init() {
    #[cfg(not(feature = "h2ded_target"))]
    {
        host_init_start = Sys_DoubleTime();
    }
    crate::zone::Memory_Init((*host_parms).membase, (*host_parms).memsize);
    Cbuf_Init();
    Cmd_Init();
    COM_Init();
    crate::sv_main_init::SV_Init();
    #[cfg(not(feature = "h2ded_target"))]
    let core = Sys_DoubleTime();
    crate::quakefs::FS_Init();
    #[cfg(not(feature = "h2ded_target"))]
    let files = Sys_DoubleTime();
    #[cfg(not(feature = "h2ded_target"))]
    CL_Cmd_Init();
    crate::host_copy::Host_RemoveGIPFiles(core::ptr::null());
    #[cfg(not(feature = "h2ded_target"))]
    let config = crate::cfgfile::CFG_OpenConfig(c"config.cfg".as_ptr());
    crate::host_rules::Host_InitLocal();
    PR_Init();
    Mod_Init();
    crate::net_lifecycle_h2::NET_Init();
    #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
    crate::host_async::Host_InitSave();
    #[cfg(feature = "h2ded_target")]
    let flags = crate::server_client_h2::PRINT_DEVEL;
    #[cfg(not(feature = "h2ded_target"))]
    let flags = crate::server_client_h2::PRINT_DIAG_SYS;
    CON_Printf(
        flags,
        c"Heap: %.0f MiB\n".as_ptr(),
        f64::from((*host_parms).memsize) / (1024.0 * 1024.0),
    );
    #[cfg(not(feature = "h2ded_target"))]
    start_client(core, files, config);
    #[cfg(feature = "h2ded_target")]
    {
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

#[no_mangle]
pub unsafe extern "C" fn Host_Shutdown() {
    static mut DOWN: bool = false;
    if DOWN {
        puts(c"recursive shutdown".as_ptr());
        return;
    }
    DOWN = true;
    #[cfg(not(feature = "h2ded_target"))]
    {
        #[cfg(not(target_arch = "wasm32"))]
        crate::host_async::Host_ShutdownSave();
        scr_disabled_for_loading = 1;
        crate::host_config::Host_WriteConfiguration(c"config.cfg".as_ptr());
        #[cfg(feature = "cl_hw_serverdata")]
        HWCL_Shutdown();
    }
    crate::net_lifecycle_h2::NET_Shutdown();
    #[cfg(not(feature = "h2ded_target"))]
    shutdown_client();
    crate::debuglog::LOG_Close();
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
        pub(super) fn CL_Cmd_Init();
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
        fn CL_Init();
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

    unsafe fn palette() {
        host_basepal = FS_LoadHunkFile(c"gfx/palette.lmp".as_ptr(), null_mut());
        if host_basepal.is_null() {
            Sys_Error(c"Couldn't load gfx/palette.lmp".as_ptr());
        }
        host_colormap = FS_LoadHunkFile(c"gfx/colormap.lmp".as_ptr(), null_mut());
        if host_colormap.is_null() {
            Sys_Error(c"Couldn't load gfx/colormap.lmp".as_ptr());
        }
        // Both software lighting and the GL colormap LUT index every grade.
        // Capture fs_filesize before another file load can overwrite it.
        const MINIMUM: i32 = 256 * 64;
        if fs_filesize < MINIMUM as c_long {
            Sys_Error(
                c"gfx/colormap.lmp is %ld bytes, need at least %d".as_ptr(),
                fs_filesize,
                MINIMUM,
            );
        }
        host_colormapsize = fs_filesize;
    }

    pub(super) unsafe fn start_client(core: f64, files: f64, config: i32) {
        const QUIET: u32 = PRINT_SAFE | PRINT_NONOTIFY;
        R_InitTextures();
        let setup = Sys_DoubleTime();
        let (mut assets, mut video, mut draw, mut renderer, mut audio) = (0., 0., 0., 0., 0.);
        if !dedicated() {
            V_Init();
            crate::chase::Chase_Init();
            crate::wad::W_LoadWadFile(c"gfx.wad".as_ptr());
            Key_Init();
            Con_Init();
            M_Init();
            palette();
            assets = Sys_DoubleTime();
            VID_Init(host_basepal);
            video = Sys_DoubleTime();
            Draw_Init();
            SCR_Init();
            draw = Sys_DoubleTime();
            R_Init();
            // First launch only. Scripts and command-line overrides still win.
            #[cfg(not(feature = "platform_web_soft"))]
            if config < 0 {
                M_Display_DefaultPreset();
            }
            #[cfg(feature = "platform_web_soft")]
            let _ = config;
            Sbar_Init();
            renderer = Sys_DoubleTime();
            S_Init();
            crate::cdaudio::CDAudio_Init();
            #[cfg(any(feature = "fluidsynth", feature = "winmm"))]
            MIDI_Init();
            BGM_Init();
            audio = Sys_DoubleTime();
            CL_Init();
            IN_Init();
        }
        crate::quakefs::FS_PrintStartupNotice();
        crate::cfgfile::CFG_CloseConfig();
        #[cfg(not(feature = "platform_web_soft"))]
        {
            gl_texlevel = numgltextures;
            R_TextEff_Apply();
        }
        crate::sv_main_spawn::Host_MarkLevelMemory();
        host_initialized = 1;
        CON_Printf(QUIET, c"\n".as_ptr());
        let client = Sys_DoubleTime();
        if !dedicated() {
            Cbuf_InsertText(Cmd_StartupScript());
            host_startup_script = 1;
            Host_RunStartupScript();
            host_startup_script = 0;
        }
        crate::cvar::Cvar_UnlockAll();
        let scripts = Sys_DoubleTime();
        if dedicated() {
            Cmd_StuffCmds_f();
            Cbuf_Execute();
            if sv.active == 0 {
                Cbuf_AddText(c"map demo1\n".as_ptr());
            }
            return;
        }
        let i = COM_CheckParm(c"-map".as_ptr());
        if i != 0 && i + 1 < (*host_parms).argc {
            let mut cmd = [0; 256];
            q_snprintf(
                cmd.as_mut_ptr(),
                cmd.len(),
                c"map %s\n".as_ptr(),
                *(*host_parms).argv.add((i + 1) as usize),
            );
            Cbuf_AddText(cmd.as_ptr());
        } else {
            #[cfg(not(feature = "silent_client"))]
            if cls.state == 1 && sv.active == 0 && cls.demoplayback == 0 {
                BGM_PlayStartupMusic();
            }
        }
        host_init_end = Sys_DoubleTime();
        let total = host_init_end - host_init_start;
        CON_Printf(
            QUIET,
            c"\nHexenwail initialized in %.2f s\n".as_ptr(),
            total,
        );
        const PROFILE: u32 = QUIET | (7 << 8) | 16;
        CON_Printf(PROFILE, c"Startup timings:\n  Core            %8.1f ms\n  Filesystem      %8.1f ms\n  Setup           %8.1f ms\n  Assets          %8.1f ms\n  Video           %8.1f ms\n  Drawing         %8.1f ms\n  Renderer        %8.1f ms\n  Audio           %8.1f ms\n  Client          %8.1f ms\n  Scripts         %8.1f ms\n  Map and music   %8.1f ms\n  Total           %8.1f ms\n".as_ptr(),
            (core-host_init_start)*1000., (files-core)*1000., (setup-files)*1000.,
            (assets-setup)*1000., (video-assets)*1000., (draw-video)*1000.,
            (renderer-draw)*1000., (audio-renderer)*1000., (client-audio)*1000.,
            (scripts-client)*1000., (host_init_end-scripts)*1000., total*1000.);
    }

    pub(super) unsafe fn shutdown_client() {
        if !dedicated() {
            BGM_Shutdown();
            CDAudio_Shutdown();
            #[cfg(any(feature = "fluidsynth", feature = "winmm"))]
            MIDI_Cleanup();
            S_Shutdown();
            IN_Shutdown();
            VID_Shutdown();
        }
        for category in 1..8 {
            Con_ResetReport(category);
        }
    }
}
