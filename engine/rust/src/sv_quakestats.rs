// SPDX-License-Identifier: GPL-2.0-or-later
// Quake HUD stats for Hexen II servers (#997, #1174), from sv_quakestats.c
// and quake_stats.h.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::server_client_h2::{sv, sv_globals, svs, ServerClient, MAX_CLIENTS};
use core::ffi::{c_char, c_int, CStr};

use crate::sv_stats;
use crate::pr_exec::Program;
use crate::edict_h2::Edict;

extern "C" {
    static mut progs: *const Program;
    static mut pr_qplayer_image: *const Program;
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
}

use crate::svc_ops::SVC_UPDATESTAT;
const STAT_COUNT: usize = 9;

// Signon always overwrites the entire row, even on a load or a reused slot.
static mut SENT: [[c_int; STAT_COUNT]; MAX_CLIENTS] = [[0; STAT_COUNT]; MAX_CLIENTS];

mod hud {
    #![forbid(unsafe_code)]

    use super::STAT_COUNT;

    #[derive(Clone, Copy)]
    pub(super) enum Hud {
        Quake = 1,
        Hexen2World = 2,
    }

    pub(super) fn select(linked: bool, crc: impl FnOnce() -> i32) -> Option<Hud> {
        if linked {
            Some(Hud::Hexen2World)
        } else if crc() == 5927 {
            Some(Hud::Quake)
        } else {
            None
        }
    }

    // Cast to i32 first (truncation, saturation, NaN -> zero), then narrow
    // to protocol 15 widths. Don't truncate the axe (4096) to a byte.
    pub(super) fn row(
        hud: Hud, items: f32, serverflags: f32, health: f32,
        ammo: impl Fn(&core::ffi::CStr) -> f32, weapon: impl FnOnce() -> f32,
    ) -> [(i32, i32); STAT_COUNT] {
        let count = |name| ammo(name) as i32 as u8 as i32;
        [
            (31, hud as i32), // STAT_QUAKEHUD selects the following values.
            (0, health as i32 as i16 as i32),
            (3, count(c"qc.currentammo")),
            (6, count(c"qc.ammo_shells")),
            (7, count(c"qc.ammo_nails")),
            (8, count(c"qc.ammo_rockets")),
            (9, count(c"qc.ammo_cells")),
            (10, weapon() as i32),
            (15, items as i32 | ((serverflags as i32) << 28)),
        ]
    }
}
use hud::Hud;

/// -quakeplayer links Quake's player into Hexen II's image. -quakecross
/// keeps Hexen II's classes, and like ordinary Hexen II sends nothing.
///
/// # Safety
/// The server thread owns the VM globals and any active program image.
unsafe fn hud() -> Option<Hud> {
    // SAFETY: only consult the loaded program on the active server.
    if unsafe { sv.active == 0 || progs.is_null() } {
        return None;
    }
    // SAFETY: the live VM image stays loaded; no calls can replace it here.
    unsafe { hud::select(progs == pr_qplayer_image, || (*progs).crc) }
}

/// # Safety
/// `ent` is a live player edict in the current VM. `private_name` starts
/// with `qc.` and both spellings name float fields if present.
unsafe fn ammo(ent: *mut u8, hud: Hud, private_name: &CStr) -> f32 {
    // The linked image publishes Quake-only fields under qc.<name>.
    // Shared fields and pure Quake use the same name without that prefix.
    let name = private_name.as_ptr();
    let mut field = core::ptr::null_mut();
    if matches!(hud, Hud::Hexen2World) {
        // SAFETY: the VM can search this live edict by the full C string.
        field = unsafe { GetEdictFieldValue(ent, name) };
    }
    if field.is_null() {
        // SAFETY: the suffix after the known prefix is still NUL-terminated.
        field = unsafe { GetEdictFieldValue(ent, name.add(b"qc.".len())) };
    }
    // SAFETY: a successful lookup names a live float in this player.
    if field.is_null() { 0.0 } else { unsafe { *field } }
}

/// # Safety
/// `slot` is the index of `client` in the live server array. Its reliable
/// message, player `ent` and VM globals must remain live across field lookups.
unsafe fn write_stats(client: *mut ServerClient, ent: *mut u8, slot: usize, hud: Hud, force: bool) {
    // SAFETY: the VM publishes the edict prefix and the serverflags pointer.
    let (vars, flags) = unsafe { (&raw const (*ent.cast::<Edict>()).v, sv_globals.serverflags) };
    // SAFETY: the row reads scalar fields only. No edict borrow survives a
    // lookup, and the field names in the row all have the private prefix.
    let stats = unsafe {
        hud::row(hud, (*vars).items, *flags, (*vars).health,
            |name| ammo(ent, hud, name), || (*vars).weapon)
    };
    // SAFETY: the client owns this initialized message throughout the pass.
    let msg = unsafe { &raw mut (*client).message };
    for (i, (index, value)) in stats.into_iter().enumerate() {
        // SAFETY: only the server thread accesses SENT. End the cell borrow
        // before the message writer can call out.
        if unsafe { sv_stats::update(&mut SENT[slot][i], value, force) } {
            // SAFETY: all three fields target this same live message.
            unsafe { sv_stats::write_long(|| msg, SVC_UPDATESTAT, index, || value) };
        }
    }
}

/// # Safety
/// Host_Spawn_f supplies a client in svs.clients with its player edict set.
#[no_mangle]
pub unsafe extern "C" fn SV_SpawnQuakeStats(client: *mut ServerClient) {
    // SAFETY: signon runs on the VM's owning thread.
    if let Some(hud) = unsafe { hud() } {
        // SAFETY: the pointer is in this allocation, with a live player.
        let slot = unsafe { client.offset_from(svs.clients) as usize };
        // SAFETY: signon owns the slot's initialized reliable stream.
        unsafe { write_stats(client, (*client).edict.cast(), slot, hud, true) };
    }
}

/// # Safety
/// Run on the server thread before the frame's reliable messages flush.
/// The `svs.maxclients` slots, spawned players and their streams must stay live.
#[no_mangle]
pub unsafe extern "C" fn SV_UpdateQuakeStats() {
    // SAFETY: the server thread owns the VM and its fixed client array.
    let Some(hud) = (unsafe { hud() }) else { return };
    // SAFETY: both values describe the same allocation throughout this pass.
    let (clients, count) = unsafe { (svs.clients, svs.maxclients) };
    for slot in 0..count {
        // SAFETY: the iteration is bounded by the host's slot count.
        let client = unsafe { clients.add(slot as usize) };
        // SAFETY: only inspect a player pointer for an active spawned slot.
        if unsafe { (*client).active != 0 && (*client).spawned != 0 } {
            // SAFETY: the slot stays live for the frame.
            let ent = unsafe { (*client).edict.cast::<u8>() };
            if !ent.is_null() {
                // SAFETY: this spawned slot owns the player and stream.
                unsafe { write_stats(client, ent, slot as usize, hud, false) };
            }
        }
    }
}
