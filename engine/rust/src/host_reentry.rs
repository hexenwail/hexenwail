// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::edict_h2::Edict;
use crate::host_save::{reentry_delta, restore_page};
use crate::server_client_h2::{host_client, sv, sv_globals, svs};
use crate::vm_callback::{execute, VmResult};
use core::ffi::c_char;

#[cfg(feature = "sv_main_inv")]
use crate::sv_main_inv::SV_ClientInventoryPage;

extern "C" {
    static mut pr_globals: *mut f32;
    fn PR_SetEngineString(name: *const c_char) -> i32;
    #[cfg(not(feature = "sv_main_inv"))]
    fn SV_ClientInventoryPage(index: i32) -> *mut crate::server_client_h2::InventoryPage;
}

// Both fresh spawns and hub reentry use the peer's current identity, not
// whichever colors, name and class happen to be in the saved edict.
pub(crate) unsafe fn set_identity(ent: *mut Edict) {
    (*ent).v.team = (((*host_client).colors & 15) + 1) as f32;
    (*ent).v.netname = PR_SetEngineString((*host_client).name.as_ptr());
    (*ent).v.playerclass = (*host_client).playerclass;
}

unsafe fn inventory(index: i32, listen: bool) {
    if listen {
        (*host_client).ex_inventory = SV_ClientInventoryPage(index);
        return;
    }
    // h2ded searches only the first maxclients pages. Unlike the listen
    // host it retains the existing chain if that prefix has no match.
    let pages = sv.map.ex_inventory_pages;
    let Some(slot) = restore_page(index, svs.maxclients, |i| {
        let page = pages.add(i as usize);
        ((*page).id, (*page).client_id)
    }) else {
        return;
    };
    let page = pages.add(slot as usize);
    (*host_client).ex_inventory = page;
    if (*page).id == 0 {
        sv.map.next_page_id = sv.map.next_page_id.wrapping_add(1);
        (*page).id = sv.map.next_page_id;
    }
}

pub(crate) unsafe fn load_level(
    name: *const c_char,
    spot: *const c_char,
    mode: i32,
) -> VmResult<bool> {
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    {
        extern "C" {
            fn Host_TryLoadGamestate(
                name: *const c_char,
                spot: *const c_char,
                mode: i32,
                result: *mut i32,
            ) -> i32;
        }
        let mut result = 0;
        crate::vm_callback::status(Host_TryLoadGamestate(name, spot, mode, &mut result))?;
        Ok(result == 0)
    }
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    {
        extern "C" {
            fn LoadGamestate(name: *const c_char, spot: *const c_char, mode: i32) -> i32;
        }
        Ok(LoadGamestate(name, spot, mode) == 0)
    }
}

pub(crate) unsafe fn save_level(clients: i32) -> VmResult<bool> {
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    {
        extern "C" {
            fn Host_TrySaveGamestate(clients: i32, result: *mut i32) -> i32;
        }
        let mut result = 0;
        crate::vm_callback::status(Host_TrySaveGamestate(clients, &mut result))?;
        Ok(result == 0)
    }
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    {
        extern "C" {
            fn SaveGamestate(clients: i32) -> i32;
        }
        Ok(SaveGamestate(clients) == 0)
    }
}

crate::vm_export!(
    Host_ReenterClients,
    Host_TryReenterClients,
    reenter(mode: i32, old_time: f64, listen: i32)
);

pub(crate) unsafe fn reenter(mode: i32, old_time: f64, listen: i32) -> VmResult<()> {
    const OFS_PARM0: usize = 4;
    if !load_level(core::ptr::null(), core::ptr::null(), 1)? {
        return Ok(());
    }
    let delta = reentry_delta(mode, sv.time, old_time);
    host_client = svs.clients;
    let mut index = 0;
    // Gamecode can change the client limit. Reload it after every callback.
    while index < svs.maxclients {
        if (*host_client).active != 0 {
            let ent = (*host_client).edict;
            set_identity(ent);
            (*host_client)
                .spawn_parms
                .as_ptr()
                .copy_to_nonoverlapping(sv_globals.parm, (*host_client).spawn_parms.len());
            *sv_globals.time = sv.time as f32;
            *sv_globals.self_entity = (ent as usize).wrapping_sub(sv.map.edicts as usize) as i32;
            *pr_globals.add(OFS_PARM0) = delta;
            execute(*sv_globals.client_reenter, c"ClientReEnter".as_ptr())?;
            inventory(index, listen != 0);
        }
        host_client = host_client.add(1);
        index += 1;
    }
    save_level(1)?;
    Ok(())
}
