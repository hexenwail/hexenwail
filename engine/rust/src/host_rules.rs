// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::{CvarC, Cvar_RegisterVariable, Cvar_SetCallback};
use crate::server_client_h2::sv;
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
#[no_mangle]
pub static mut randomclass: CvarC = CvarC::new(c"randomclass", c"0", 0);
#[no_mangle]
pub static mut pausable: CvarC = CvarC::new(c"pausable", c"1", 0);
#[no_mangle]
pub static mut temp1: CvarC = CvarC::new(c"temp1", c"0", 0);

pub(crate) unsafe extern "C" fn Host_Callback_Notify(var: *mut CvarC) {
    extern "C" {
        fn SV_BroadcastPrintf(fmt: *const c_char, ...);
    }
    if sv.active != 0 {
        SV_BroadcastPrintf(
            c"\"%s\" changed to \"%s\"\n".as_ptr(),
            (*var).name,
            (*var).string,
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_InitRules() {
    use crate::host_frame::serverprofile;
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
    #[cfg(not(feature = "h2ded_target"))]
    {
        extern "C" {
            static mut cl_titlestats: CvarC;
            static mut startmap: CvarC;
        }
        Cvar_RegisterVariable(&raw mut cl_titlestats);
        Cvar_RegisterVariable(&raw mut startmap);
    }
    Cvar_RegisterVariable(&raw mut coop);
    Cvar_RegisterVariable(&raw mut deathmatch);
    Cvar_RegisterVariable(&raw mut randomclass);
    Cvar_RegisterVariable(&raw mut pausable);
    Cvar_RegisterVariable(&raw mut temp1);
    crate::sv_main_init::Host_FindMaxClients();
}
