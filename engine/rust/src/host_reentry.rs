// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

#[forbid(unsafe_code)]
mod clients {
    pub(super) fn team(colors: i32) -> f32 {
        ((colors & 15) + 1) as f32
    }

    // Gamecode can change the client limit. Never use a range computed
    // before ClientReEnter; stop immediately on cancellation.
    pub(super) fn visit<E>(
        limit: impl Fn() -> i32,
        mut visit: impl FnMut(i32) -> Result<(), E>,
    ) -> Result<(), E> {
        let mut index = 0;
        while index < limit() {
            visit(index)?;
            index += 1;
        }
        Ok(())
    }
}

// Both fresh spawns and hub reentry use the peer's current identity, not
// whichever colors, name and class happen to be in the saved edict.
/// # Safety
/// On the VM thread, `ent` must be the writable current client's edict.
/// Its terminated name buffer must remain live while registered with the VM.
pub(crate) unsafe fn set_identity(ent: *mut Edict) {
    // SAFETY: the peer and edict belong to the current host thread. Register
    // the stable client name buffer, not a temporary copy or Rust reference.
    let colors = unsafe { (*host_client).colors };
    unsafe { (*ent).v.team = clients::team(colors) };
    // SAFETY: registration uses the live string table and retains the buffer
    // address. The host owns both the client slot and the edict on return.
    let name = unsafe { PR_SetEngineString((&raw const (*host_client).name).cast()) };
    unsafe {
        (*ent).v.netname = name;
        (*ent).v.playerclass = (*host_client).playerclass;
    }
}

/// # Safety
/// `host_client` must be the live client at `index`. The host owns the
/// inventory pool for this map, covering at least the current client limit.
unsafe fn inventory(index: i32, listen: bool) {
    if listen {
        // SAFETY: the listen allocator owns the full page search. Re-read the
        // current client after it returns, even when no page was available.
        let page = unsafe { SV_ClientInventoryPage(index) };
        unsafe { (*host_client).ex_inventory = page };
        return;
    }
    // h2ded searches only the first maxclients pages. Unlike the listen
    // host it retains the existing chain if that prefix has no match.
    // SAFETY: snapshot only the pool pointer and bound. No gamecode runs
    // between the search and the assignment.
    let (pages, limit) = unsafe { (sv.map.ex_inventory_pages, svs.maxclients) };
    // SAFETY: restore_page probes only indices in 0..limit.
    let Some(slot) = restore_page(index, limit, |i| unsafe {
        let page = pages.add(i as usize);
        ((*page).id, (*page).client_id)
    }) else {
        return;
    };
    // SAFETY: the selected slot is in that same pool, which outlives the
    // client's inventory link. Only unclaimed pages consume an id.
    unsafe {
        let page = pages.add(slot as usize);
        (*host_client).ex_inventory = page;
        if (*page).id == 0 {
            sv.map.next_page_id = sv.map.next_page_id.wrapping_add(1);
            (*page).id = sv.map.next_page_id;
        }
    }
}

#[cfg(feature = "sv_main_inv")]
pub(crate) use crate::host_save::gip::{load_level, save_level};

// The isolated command replay records map operations instead of owning files.
/// # Safety
/// Pass terminated names or the mode's null sentinels to the synchronous
/// replay recorder, which must return rather than perform a host jump.
#[cfg(not(feature = "sv_main_inv"))]
pub(crate) unsafe fn load_level(
    name: *const c_char,
    spot: *const c_char,
    mode: i32,
) -> VmResult<bool> {
    extern "C" {
        fn LoadGamestate(name: *const c_char, spot: *const c_char, mode: i32) -> i32;
    }
    // SAFETY: recorder consumes both pointers within this call.
    Ok(unsafe { LoadGamestate(name, spot, mode) } == 0)
}

/// # Safety
/// Run on the isolated command thread with a returning save recorder.
#[cfg(not(feature = "sv_main_inv"))]
pub(crate) unsafe fn save_level(clients: i32) -> VmResult<bool> {
    extern "C" {
        fn SaveGamestate(clients: i32) -> i32;
    }
    // SAFETY: the recorder accepts the client's integer save selector.
    Ok(unsafe { SaveGamestate(clients) } == 0)
}

/// # Safety
/// Run on the server thread with the map VM installed. Active clients must
/// have live edicts and the VM must bind its parameter and reentry slots.
/// Successful callbacks leave the host client cursor in the allocated array
/// and the new client limit within its capacity. Do not retain engine borrows.
pub(crate) unsafe fn reenter(mode: i32, old_time: f64, listen: i32) -> VmResult<()> {
    use crate::shared_consts::OFS_PARM0;
    // SAFETY: clients.gip mode takes no map or spot; read no server fields
    // until the loader has returned without cancellation.
    if !unsafe { load_level(core::ptr::null(), core::ptr::null(), 1)? } {
        return Ok(());
    }
    // SAFETY: successful load installed the server's current time and slots.
    let delta = reentry_delta(mode, unsafe { sv.time }, old_time);
    unsafe { host_client = svs.clients };
    // SAFETY: read the live limit only between callbacks on this host thread.
    let limit = || unsafe { svs.maxclients };
    clients::visit(limit, |index| -> VmResult<()> {
        // SAFETY: the cursor is inside the client array at this iteration.
        if unsafe { (*host_client).active != 0 } {
            // SAFETY: the active client's edict and spawn parameters are live.
            // VM parameter slots are distinct from the client's source array.
            let callback = unsafe {
                let ent = (*host_client).edict;
                set_identity(ent);
                let parms = &(*host_client).spawn_parms;
                parms.as_ptr().copy_to_nonoverlapping(sv_globals.parm, parms.len());
                *sv_globals.time = sv.time as f32;
                *sv_globals.self_entity = (ent as usize).wrapping_sub(sv.map.edicts as usize) as i32;
                *pr_globals.add(OFS_PARM0) = delta;
                *sv_globals.client_reenter
            };
            // SAFETY: all arguments are installed and no edict or slot borrow
            // crosses QC. Failure skips inventory, cursor advance and resave.
            unsafe { execute(callback, c"ClientReEnter".as_ptr())? };
            // SAFETY: use the live client and inventory pool after QC.
            unsafe { inventory(index, listen != 0) };
        }
        // SAFETY: advance the live cursor, allowing the one-past final value.
        unsafe { host_client = host_client.add(1) };
        Ok(())
    })?;
    // SAFETY: client state is settled and no client pointers remain borrowed.
    unsafe { save_level(1)? };
    Ok(())
}
