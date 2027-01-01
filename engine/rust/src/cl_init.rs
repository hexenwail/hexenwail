// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cl_parse_h2::fixture::test_entity;
use crate::cl_motion::*;
use crate::cl_string::cl_language;
use crate::client_static::cls;
use crate::cmd::Cmd_AddCommand;
use crate::cvar::{CvarC, Cvar_RegisterVariable, Cvar_SetCallback, CVAR_ARCHIVE};
use crate::host_stats::devstats;
use crate::libc_ffi::CL_PrecacheTEntSounds;

#[no_mangle]
pub static mut cl_truelightning: CvarC = CvarC::new(c"cl_truelightning", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_nocsqc: CvarC = CvarC::new(c"cl_nocsqc", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_name: CvarC = CvarC::new(c"_cl_name", c"player", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_color: CvarC = CvarC::new(c"_cl_color", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_playerclass: CvarC = CvarC::new(c"_cl_playerclass", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_shownet: CvarC = CvarC::new(c"cl_shownet", c"0", 0);
#[no_mangle]
pub static mut cl_nolerp: CvarC = CvarC::new(c"cl_nolerp", c"0", 0);
// Blend step movers over the measured think interval rather than each packet.
#[no_mangle]
pub static mut r_lerpmove: CvarC = CvarC::new(c"r_lerpmove", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut r_dlight_profiles: CvarC = CvarC::new(c"r_dlight_profiles", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_showunbound: CvarC = CvarC::new(c"cl_showunbound", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cfg_unbindall: CvarC = CvarC::new(c"cfg_unbindall", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut freelook: CvarC = CvarC::new(c"freelook", c"1", CVAR_ARCHIVE);
// Retail hexen.rc comments out startdemos; this gates mods that enable it.
#[no_mangle]
pub static mut cl_startdemos: CvarC = CvarC::new(c"cl_startdemos", c"1", CVAR_ARCHIVE);
// Also gates the explicit menu_main in Hexen II startup scripts.
#[no_mangle]
pub static mut cl_startmenu: CvarC = CvarC::new(c"cl_startmenu", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut lookspring: CvarC = CvarC::new(c"lookspring", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut lookstrafe: CvarC = CvarC::new(c"lookstrafe", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut sensitivity: CvarC = CvarC::new(c"sensitivity", c"3", CVAR_ARCHIVE);
// WHEEL_DELTA units accumulated before emitting a wheel key pair.
#[no_mangle]
pub static mut mwheelthreshold: CvarC = CvarC::new(c"mwheelthreshold", c"120", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_pitch: CvarC = CvarC::new(c"m_pitch", c"0.022", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_yaw: CvarC = CvarC::new(c"m_yaw", c"0.022", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_forward: CvarC = CvarC::new(c"m_forward", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_side: CvarC = CvarC::new(c"m_side", c"0.8", CVAR_ARCHIVE);

// Draw player shots from the weapon and slide onto the real path in seconds.
#[no_mangle]
pub static mut cl_muzzle: CvarC = CvarC::new(c"cl_muzzle", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_muzzle_time: CvarC = CvarC::new(c"cl_muzzle_time", c"0.1", CVAR_ARCHIVE);
// 1 traces verdicts and origins; 2 also exercises remote rules in local games.
#[no_mangle]
pub static mut cl_muzzle_debug: CvarC = CvarC::new(c"cl_muzzle_debug", c"0", 0);
// HexenWorld shot attribution is opt-in (#574).
#[no_mangle]
pub static mut cl_muzzle_hw: CvarC = CvarC::new(c"cl_muzzle_hw", c"0", CVAR_ARCHIVE);

/// # Safety
/// Run once on the engine thread after hunk, command, cvar, renderer and
/// sound startup, before the host closes command registration.
pub(crate) unsafe fn init() {
    extern "C" {
        fn MZ_HW_Reset();
        #[cfg(feature = "cl_hw_serverdata")]
        fn HWCL_Init();
        fn CL_DemoSeek_f();
    }
    // SAFETY: the permanent queue is not yet in use. Null selects hunk storage.
    unsafe { crate::sizebuf::SZ_Init(&raw mut cls.message, core::ptr::null_mut(), 1024) };
    // SAFETY: input registration and sound precaching run during client startup.
    unsafe { CL_InitInput() };
    // SAFETY: the initialized static cvar outlives the registry.
    unsafe { Cvar_RegisterVariable(&raw mut cl_truelightning) };
    unsafe { CL_PrecacheTEntSounds() };
    // SAFETY: permanent cvars, registered in order before muzzle state is reset.
    unsafe {
        Cvar_RegisterVariable(&raw mut cl_muzzle);
        Cvar_RegisterVariable(&raw mut cl_muzzle_time);
        Cvar_RegisterVariable(&raw mut cl_muzzle_debug);
        Cvar_RegisterVariable(&raw mut cl_muzzle_hw);
    }
    // SAFETY: no active client or tracked shots during initialization.
    unsafe { MZ_HW_Reset() };
    // SAFETY: register the permanent CSQC switch before starting HW.
    unsafe { Cvar_RegisterVariable(&raw mut cl_nocsqc) };
    #[cfg(feature = "cl_hw_serverdata")]
    unsafe { HWCL_Init() };

    // SAFETY: each identifier names a distinct, initialized static cvar.
    // Register raw addresses only; registration may invoke engine callbacks.
    unsafe {
        Cvar_RegisterVariable(&raw mut cl_name);
        Cvar_RegisterVariable(&raw mut cl_color);
        Cvar_RegisterVariable(&raw mut cl_playerclass);
        Cvar_RegisterVariable(&raw mut cl_language);
        Cvar_RegisterVariable(&raw mut cl_upspeed);
        Cvar_RegisterVariable(&raw mut cl_forwardspeed);
        Cvar_RegisterVariable(&raw mut cl_backspeed);
        Cvar_RegisterVariable(&raw mut cl_sidespeed);
    }
    // SAFETY: both variables are registered; the callback has the cvar ABI.
    unsafe {
        Cvar_SetCallback(&raw mut cl_backspeed, Some(CL_FixedSpeedChanged));
        Cvar_SetCallback(&raw mut cl_sidespeed, Some(CL_FixedSpeedChanged));
    }
    // SAFETY: movement and renderer cvars have static storage and C strings.
    unsafe {
        Cvar_RegisterVariable(&raw mut cl_movespeedkey);
        Cvar_RegisterVariable(&raw mut cl_alwaysrun);
        Cvar_RegisterVariable(&raw mut cl_maxpitch);
        Cvar_RegisterVariable(&raw mut cl_minpitch);
        Cvar_RegisterVariable(&raw mut cl_yawspeed);
        Cvar_RegisterVariable(&raw mut cl_pitchspeed);
        Cvar_RegisterVariable(&raw mut cl_mwheelpitch);
        Cvar_RegisterVariable(&raw mut devstats);
        Cvar_RegisterVariable(&raw mut cl_anglespeedkey);
        Cvar_RegisterVariable(&raw mut cl_shownet);
        Cvar_RegisterVariable(&raw mut cl_nolerp);
        Cvar_RegisterVariable(&raw mut r_lerpmove);
        Cvar_RegisterVariable(&raw mut r_dlight_profiles);
    }
    // SAFETY: input and startup cvars likewise live for the registry lifetime.
    unsafe {
        Cvar_RegisterVariable(&raw mut freelook);
        Cvar_RegisterVariable(&raw mut cl_startdemos);
        Cvar_RegisterVariable(&raw mut cl_startmenu);
        Cvar_RegisterVariable(&raw mut lookspring);
        Cvar_RegisterVariable(&raw mut lookstrafe);
        Cvar_RegisterVariable(&raw mut sensitivity);
        Cvar_RegisterVariable(&raw mut mwheelthreshold);
        Cvar_RegisterVariable(&raw mut m_pitch);
        Cvar_RegisterVariable(&raw mut m_yaw);
        Cvar_RegisterVariable(&raw mut m_forward);
        Cvar_RegisterVariable(&raw mut m_side);
        Cvar_RegisterVariable(&raw mut cfg_unbindall);
        Cvar_RegisterVariable(&raw mut cl_showunbound);
    }

    // SAFETY: startup registration uses static names and permanent C handlers.
    unsafe { crate::cl_entities::diagnostics::init() };
    unsafe {
        Cmd_AddCommand(c"record".as_ptr(), Some(crate::cl_demo::CL_Record_f));
        Cmd_AddCommand(c"stop".as_ptr(), Some(crate::cl_demo::CL_Stop_f));
        Cmd_AddCommand(c"playdemo".as_ptr(), Some(crate::cl_demo::CL_PlayDemo_f));
        Cmd_AddCommand(c"demoseek".as_ptr(), Some(CL_DemoSeek_f));
        Cmd_AddCommand(c"timedemo".as_ptr(), Some(crate::cl_demo::CL_TimeDemo_f));
        Cmd_AddCommand(c"testentity".as_ptr(), Some(test_entity));
    }
    // SAFETY: the host still accepts client print command registrations.
    unsafe { crate::client_print::CL_InitPrintCommands(); }
}
