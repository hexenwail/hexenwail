// SPDX-License-Identifier: GPL-2.0-or-later
// Quake HUD stats for Hexen II servers (#997, #1174), from sv_quakestats.c
// and quake_stats.h.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int, CStr};

use crate::msg_io::{MSG_WriteByte, MSG_WriteLong};
use crate::pr_exec::Program;
use crate::sv_main_datagram::{clb, clmsg, clp, facts, vf, SvMain_Clients, SvMain_MaxClients};

extern "C" {
    static mut progs: *const Program;
    static mut pr_qplayer_image: *const Program;
    static SvMain_ItemsOffset: usize;
    fn SvMainInit_Active() -> c_int;
    fn SvMain_GlobalServerFlags() -> *mut f32;
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
}

const SVC_UPDATESTAT: c_int = 3;
const MAX_CLIENTS: usize = 16;
const STAT_COUNT: usize = 9;

// Signon always overwrites the entire row, even on a load or a reused slot.
static mut SENT: [[c_int; STAT_COUNT]; MAX_CLIENTS] = [[0; STAT_COUNT]; MAX_CLIENTS];

#[derive(Clone, Copy)]
enum Hud {
    Quake = 1,
    Hexen2World = 2,
}

// -quakeplayer links Quake's player into Hexen II's image. -quakecross
// keeps Hexen II's classes, and like ordinary Hexen II sends nothing.
unsafe fn hud() -> Option<Hud> {
    if SvMainInit_Active() == 0 || progs.is_null() {
        None
    } else if progs == pr_qplayer_image {
        Some(Hud::Hexen2World)
    } else if (*progs).crc == 5927 {
        Some(Hud::Quake)
    } else {
        None
    }
}

unsafe fn ammo(ent: *mut u8, hud: Hud, private_name: &CStr) -> c_int {
    // The linked image publishes Quake-only fields under qc.<name>.
    // Shared fields and pure Quake use the same name without that prefix.
    let name = private_name.as_ptr();
    let mut field = core::ptr::null_mut();
    if matches!(hud, Hud::Hexen2World) {
        field = GetEdictFieldValue(ent, name);
    }
    if field.is_null() {
        field = GetEdictFieldValue(ent, name.add(b"qc.".len()));
    }
    if field.is_null() { 0 } else { *field as c_int as u8 as c_int }
}

unsafe fn write_stats(client: *mut u8, ent: *mut u8, slot: usize, hud: Hud, force: bool) {
    let f = facts();
    // Rust's f32 -> i32 truncates, saturates and maps NaN to zero. Only
    // then narrow to protocol 15 widths. Keep the axe (4096) intact.
    let items = vf(ent, SvMain_ItemsOffset) as c_int | ((*SvMain_GlobalServerFlags() as c_int) << 28);
    let stats: [(_, _); STAT_COUNT] = [
        (31, hud as c_int), // STAT_QUAKEHUD must precede the values it selects.
        (0, vf(ent, f.v_health) as c_int as i16 as c_int),
        (3, ammo(ent, hud, c"qc.currentammo")),
        (6, ammo(ent, hud, c"qc.ammo_shells")),
        (7, ammo(ent, hud, c"qc.ammo_nails")),
        (8, ammo(ent, hud, c"qc.ammo_rockets")),
        (9, ammo(ent, hud, c"qc.ammo_cells")),
        (10, vf(ent, f.v_weapon) as c_int),
        (15, items),
    ];
    let msg = clmsg(client, f.client_message);
    for (i, (index, value)) in stats.into_iter().enumerate() {
        if force || SENT[slot][i] != value {
            SENT[slot][i] = value;
            MSG_WriteByte(msg, SVC_UPDATESTAT);
            MSG_WriteByte(msg, index);
            MSG_WriteLong(msg, value);
        }
    }
}

/// # Safety
/// Host_Spawn_f supplies a client in svs.clients with its player edict set.
#[no_mangle]
pub unsafe extern "C" fn SV_SpawnQuakeStats(client: *mut u8) {
    if let Some(hud) = hud() {
        let f = facts();
        let slot = client.offset_from(SvMain_Clients()) as usize / f.client_size;
        write_stats(client, clp(client, f.client_edict), slot, hud, true);
    }
}

/// # Safety
/// Run on the server thread before the frame's reliable messages flush.
#[no_mangle]
pub unsafe extern "C" fn SV_UpdateQuakeStats() {
    let Some(hud) = hud() else { return };
    let f = facts();
    let clients = SvMain_Clients();
    for slot in 0..SvMain_MaxClients() {
        let client = clients.add(slot as usize * f.client_size);
        if clb(client, f.client_active) != 0 && clb(client, f.client_spawned) != 0 {
            let ent = clp(client, f.client_edict);
            if !ent.is_null() {
                write_stats(client, ent, slot as usize, hud, false);
            }
        }
    }
}
