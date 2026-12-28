// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::Cmd_AddCommand;
use crate::host_chat::{Host_Kick_f, Host_Say_Team_f, Host_Say_f, Host_Tell_f};
use crate::host_cheats::{Host_Fly_f, Host_Give_f, Host_God_f, Host_Noclip_f, Host_Notarget_f};
use crate::host_identity::{Host_Class_f, Host_Color_f, Host_Name_f};
use crate::host_kill::Host_Kill_f;
use crate::host_map::{Host_Changelevel2_f, Host_Changelevel_f, Host_Map_f};
use crate::host_restart::Host_Restart_f;
use crate::host_rules::{Host_Pause_f, Host_Ping_f, Host_Status_f};
use crate::host_spawn::Host_Spawn_f;
use crate::sv_main_connect::{Host_Begin_f, Host_PreSpawn_f};

#[cfg(not(feature = "h2ded_target"))]
use crate::host_client_commands::{
    Host_Connect_f, Host_Demos_f, Host_Startdemos_f, Host_Stopdemo_f,
};
#[cfg(not(feature = "h2ded_target"))]
use crate::host_view::{Host_Viewframe_f, Host_Viewmodel_f, Host_Viewnext_f, Host_Viewprev_f};

extern "C" {
    fn Host_Loadgame_f();
    fn Host_Savegame_f();
    fn Host_DeleteSave_f();
    fn Sys_Quit() -> !;
}

#[cfg(not(feature = "h2ded_target"))]
use crate::cvar::{CvarC, CVAR_ARCHIVE};

// Classic (2) and Simple (1) differ only in Quake's menu prompt.
#[cfg(not(feature = "h2ded_target"))]
#[no_mangle]
pub static mut cl_confirmquit: CvarC = CvarC::new(c"cl_confirmquit", c"2", CVAR_ARCHIVE);

#[cfg(not(feature = "h2ded_target"))]
extern "C" {
    fn CL_Disconnect();
    fn Host_Quit_f();
    fn Host_Reconnect_f();
}

crate::vm_export!(Host_Quit_f, Host_TryQuit, quit());

// Confirmation belongs to the menu. Scripted quits must never open a prompt.
unsafe fn quit() -> crate::vm_callback::VmResult<()> {
    #[cfg(not(feature = "h2ded_target"))]
    crate::vm_callback::invoke(CL_Disconnect)?;
    crate::host_shutdown::shutdown_server(0)?;
    Sys_Quit()
}

#[cfg(not(feature = "h2ded_target"))]
unsafe extern "C" fn setpos() {
    use crate::c_cast::cvt_c;
    use crate::cmd::{Cmd_Argc, Cmd_Argv};
    use crate::player_h2::sv_player;
    use core::ffi::c_char;
    extern "C" {
        fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
        fn atof(value: *const c_char) -> f64;
    }
    if !crate::host_cheats::allowed(false) {
        return;
    }
    let argc = Cmd_Argc();
    if argc != 4 && argc != 7 {
        SV_ClientPrintf(0, c"usage:\n".as_ptr());
        SV_ClientPrintf(0, c"   setpos <x> <y> <z>\n".as_ptr());
        SV_ClientPrintf(0, c"   setpos <x> <y> <z> <pitch> <yaw> <roll>\n".as_ptr());
        let pos = (*sv_player).v.origin;
        let view = (*sv_player).v.v_angle;
        SV_ClientPrintf(
            0,
            c"current position is %i %i %i %i %i %i\n".as_ptr(),
            cvt_c(pos[0]),
            cvt_c(pos[1]),
            cvt_c(pos[2]),
            cvt_c(view[0]),
            cvt_c(view[1]),
            cvt_c(view[2]),
        );
        return;
    }
    (*sv_player).v.velocity = [0.0; 3];
    (*sv_player).v.origin = core::array::from_fn(|i| atof(Cmd_Argv(1 + i as i32)) as f32);
    if argc == 7 {
        let angles = core::array::from_fn(|i| atof(Cmd_Argv(4 + i as i32)) as f32);
        (*sv_player).v.angles = angles;
        (*sv_player).v.v_angle = angles;
        (*sv_player).v.fixangle = 1.0;
    }
    // Keep movetype and touch triggers at the destination, even in noclip.
    let _ = crate::world_link::link_edict(sv_player.cast(), 1);
}

pub(crate) unsafe fn Host_InitCommands() {
    Cmd_AddCommand(c"status".as_ptr(), Some(Host_Status_f));
    Cmd_AddCommand(c"quit".as_ptr(), Some(Host_Quit_f));
    #[cfg(not(feature = "h2ded_target"))]
    crate::cvar::Cvar_RegisterVariable(&raw mut cl_confirmquit);
    Cmd_AddCommand(c"god".as_ptr(), Some(Host_God_f));
    Cmd_AddCommand(c"notarget".as_ptr(), Some(Host_Notarget_f));
    Cmd_AddCommand(c"map".as_ptr(), Some(Host_Map_f));
    Cmd_AddCommand(c"restart".as_ptr(), Some(Host_Restart_f));
    Cmd_AddCommand(c"changelevel".as_ptr(), Some(Host_Changelevel_f));
    Cmd_AddCommand(c"changelevel2".as_ptr(), Some(Host_Changelevel2_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"connect".as_ptr(), Some(Host_Connect_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"reconnect".as_ptr(), Some(Host_Reconnect_f));
    Cmd_AddCommand(c"name".as_ptr(), Some(Host_Name_f));
    Cmd_AddCommand(c"playerclass".as_ptr(), Some(Host_Class_f));
    Cmd_AddCommand(c"noclip".as_ptr(), Some(Host_Noclip_f));
    Cmd_AddCommand(c"fly".as_ptr(), Some(Host_Fly_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"setpos".as_ptr(), Some(setpos));
    Cmd_AddCommand(c"say".as_ptr(), Some(Host_Say_f));
    Cmd_AddCommand(c"say_team".as_ptr(), Some(Host_Say_Team_f));
    Cmd_AddCommand(c"tell".as_ptr(), Some(Host_Tell_f));
    Cmd_AddCommand(c"color".as_ptr(), Some(Host_Color_f));
    Cmd_AddCommand(c"kill".as_ptr(), Some(Host_Kill_f));
    Cmd_AddCommand(c"pause".as_ptr(), Some(Host_Pause_f));
    Cmd_AddCommand(c"spawn".as_ptr(), Some(Host_Spawn_f));
    Cmd_AddCommand(c"begin".as_ptr(), Some(Host_Begin_f));
    Cmd_AddCommand(c"prespawn".as_ptr(), Some(Host_PreSpawn_f));
    Cmd_AddCommand(c"kick".as_ptr(), Some(Host_Kick_f));
    Cmd_AddCommand(c"ping".as_ptr(), Some(Host_Ping_f));
    Cmd_AddCommand(c"load".as_ptr(), Some(Host_Loadgame_f));
    Cmd_AddCommand(c"save".as_ptr(), Some(Host_Savegame_f));
    Cmd_AddCommand(c"deletesave".as_ptr(), Some(Host_DeleteSave_f));
    Cmd_AddCommand(c"give".as_ptr(), Some(Host_Give_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"startdemos".as_ptr(), Some(Host_Startdemos_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"demos".as_ptr(), Some(Host_Demos_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"stopdemo".as_ptr(), Some(Host_Stopdemo_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"viewmodel".as_ptr(), Some(Host_Viewmodel_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"viewframe".as_ptr(), Some(Host_Viewframe_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"viewnext".as_ptr(), Some(Host_Viewnext_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"viewprev".as_ptr(), Some(Host_Viewprev_f));
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_AddCommand(c"create".as_ptr(), Some(crate::host_create::Host_Create_f));
}
