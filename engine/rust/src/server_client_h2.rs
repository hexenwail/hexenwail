// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II peers, commands and globals from server.h, protocol.h and sv_globals.h.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2026 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::{
    edict_h2::{Edict, EntVars},
    net_loop_h2::{QSocket, NET_MAXMESSAGE},
    sizebuf::SizeBufC,
};
use core::ffi::c_char;

// H2's command is not the packed HexenWorld wire command.
#[repr(C)]
pub struct UserCommand {
    pub viewangles: [f32; 3],
    pub forward: f32,
    pub side: f32,
    pub up: f32,
    pub lightlevel: u8,
}
pub const MAX_CLIENTS: usize = 16;
pub const INVENTORY_SLOTS: usize = u32::BITS as usize;
pub const INVENTORY_PAGES: i32 = 8;
pub const MAX_ITEMS: usize = INVENTORY_SLOTS * INVENTORY_PAGES as usize;

#[repr(C)]
pub struct InventoryPage {
    pub id: i32,
    pub client_id: i32,
    pub changed_items: i32,
    pub new_items: i32,
    pub item_id: [i32; INVENTORY_SLOTS],
    pub item_cnt: [i32; INVENTORY_SLOTS],
    inv_order: [i32; INVENTORY_SLOTS],
    item_gettime: [f32; INVENTORY_SLOTS],
    pub next: *mut InventoryPage,
}


#[repr(C)]
pub struct ServerClient {
    pub active: i32,
    pub spawned: i32,
    pub dropasap: i32,
    pub sendsignon: i32,
    pub printcmds: i32,
    pub signon_buffer: i32,
    pub last_message: f64,
    pub netconnection: *mut QSocket,
    pub cmd: UserCommand,
    pub wishdir: [f32; 3],
    pub message: SizeBufC,
    pub msgbuf: [u8; NET_MAXMESSAGE],
    pub datagram: SizeBufC,
    pub datagram_buf: [u8; NET_MAXMESSAGE],
    pub edict: *mut Edict,
    pub name: [c_char; 32],
    pub colors: i32,
    pub playerclass: f32,
    pub ping_times: [f32; 16],
    pub num_pings: i32,
    pub spawn_parms: [f32; 16],
    pub old_frags: i32,
    pub old_v: EntVars,
    pub send_all_v: i32,
    pub current_frame: u8,
    pub last_frame: u8,
    pub current_sequence: u8,
    pub last_sequence: u8,
    pub info_mask: u32,
    pub info_mask2: u32,
    pub ex_inventory: *mut InventoryPage,
}

#[cfg(any(feature = "engine_storage", feature = "sv_main_sound", feature = "sv_main_init", feature = "sv_main_spawn"))]
#[path = "sv_map_h2.rs"]
pub mod map;

// Network-only hosts use just the prefix; frame replays use the whole map.
#[repr(C)]
pub struct Server {
    pub active: i32,
    pub paused: i32,
    pub loadgame: i32,
    pub time: f64,
    pub lastcheck: i32,
    pub lastchecktime: f64,
    pub name: [c_char; 64],
    #[cfg(any(feature = "engine_storage", feature = "sv_main_sound", feature = "sv_main_init", feature = "sv_main_spawn"))]
    pub map: map::Map,
}

#[repr(C)]
pub struct ServerStatic {
    pub maxclients: i32,
    pub maxclientslimit: i32,
    pub clients: *mut ServerClient,
    pub serverflags: i32,
    pub changelevel_issued: i32,
    pub js_protocol19: i32,
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
// SAFETY: The server and its map contain only numbers, raw pointers and
// aggregates of these. Zero is the C startup state, before any map is live.
pub static mut sv: Server = unsafe { core::mem::zeroed() };
#[cfg(feature = "engine_storage")]
#[no_mangle]
// SAFETY: All counts and flags start at zero and clients starts null.
pub static mut svs: ServerStatic = unsafe { core::mem::zeroed() };

#[cfg(not(feature = "engine_storage"))]
extern "C" {
    pub static mut sv: Server;
    pub static mut svs: ServerStatic;
}
// sv_globals.h: live Hexen II VM pointers.
#[repr(C)]
pub struct ServerGlobals {
    pub self_entity: *mut i32,
    other: *mut i32,
    world: *mut i32,
    pub time: *mut f32,
    pub frametime: *mut f32,
    force_retouch: *mut f32,
    pub mapname: *mut i32,
    pub startspot: *mut i32,
    pub deathmatch: *mut f32,
    pub randomclass: *mut f32,
    pub coop: *mut f32,
    teamplay: *mut f32,
    pub cl_playerclass: *mut f32,
    pub serverflags: *mut f32,
    pub total_secrets: *mut f32,
    pub total_monsters: *mut f32,
    pub found_secrets: *mut f32,
    pub killed_monsters: *mut f32,
    chunk_count: *mut f32,
    done_precache: *mut f32,
    pub parm: *mut f32,
    forward: *mut [f32; 3],
    up: *mut [f32; 3],
    right: *mut [f32; 3],
    trace_allsolid: *mut f32,
    trace_startsolid: *mut f32,
    trace_fraction: *mut f32,
    trace_endpos: *mut [f32; 3],
    trace_plane_normal: *mut [f32; 3],
    trace_plane_dist: *mut f32,
    trace_ent: *mut i32,
    trace_inopen: *mut f32,
    trace_inwater: *mut f32,
    msg_entity: *mut i32,
    cycle_wrapped: *mut f32,
    crouch_count: *mut f32,
    modelindex_assassin: *mut f32,
    modelindex_crusader: *mut f32,
    modelindex_paladin: *mut f32,
    modelindex_necromancer: *mut f32,
    modelindex_sheep: *mut f32,
    num_players: *mut f32,
    exp_mult: *mut f32,
    main: *mut i32,
    start_frame: *mut i32,
    player_prethink: *mut i32,
    player_postthink: *mut i32,
    pub client_kill: *mut i32,
    pub client_connect: *mut i32,
    pub put_client_in_server: *mut i32,
    pub client_reenter: *mut i32,
    pub client_disconnect: *mut i32,
    class_change_weapon: *mut i32,
}

#[cfg(all(feature = "engine_storage", feature = "host_tick"))]
#[no_mangle]
pub static mut host_client: *mut ServerClient = core::ptr::null_mut();

extern "C" {
    #[cfg(not(all(feature = "engine_storage", feature = "host_tick")))]
    pub static mut host_client: *mut ServerClient;
    pub static mut pr_edict_size: i32;
    pub static mut sv_globals: ServerGlobals;
    #[cfg(any(feature = "sv_main_spawn", feature = "sv_main_init"))]
    pub static mut pr_functions: *mut crate::pr_records::Function;
}

// printsys.h: CON_Printf routing bits and the system report category.
pub const PRINT_NORMAL: u32 = 0;
pub const PRINT_TERMONLY: u32 = 1;
pub const PRINT_DEVEL: u32 = 2;
pub const PRINT_SAFE: u32 = 4;
pub const PRINT_NONOTIFY: u32 = 8;
const CON_REPORT_SYS: u32 = 1;
pub const PRINT_DIAG_SYS: u32 = PRINT_SAFE | PRINT_NONOTIFY | PRINT_DEVEL | (CON_REPORT_SYS << 8);

pub const PROTOCOL_RAVEN_111: i32 = 18;
pub const PROTOCOL_RAVEN_112: i32 = 19;
pub const PROTOCOL_UQE_113: i32 = 20;
pub const PROTOCOL_UH2_114: i32 = 21;
pub const PROTOCOL_HEXENWAIL_1: i32 = 100;
#[cfg(feature = "engine_storage")]
pub use map::{current_skill, localmodels, sv_max_edicts};
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    pub static mut current_skill: i32;
    #[cfg(any(feature = "sv_main_init", feature = "sv_main_spawn"))]
    pub static mut localmodels: map::LocalModels;
    pub static mut sv_max_edicts: i32;
}


// An explicit choice of the default must suppress automatic map upgrades.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut sv_protocol: i32 = PROTOCOL_RAVEN_112;
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut sv_protocol_userset: i32 = 0;

#[cfg(not(feature = "engine_storage"))]
extern "C" {
    pub static mut sv_protocol: i32;
    pub static mut sv_protocol_userset: i32;
}

/// # Safety
/// Read only on the host thread while the server's protocol settings are live.
pub unsafe fn is_js19(protocol: i32) -> bool {
    // SAFETY: The host serializes access to the selected protocol dialect.
    protocol == PROTOCOL_RAVEN_112 && unsafe { svs.js_protocol19 != 0 }
}

/// # Safety
/// `msg` must be an initialized, writable sizebuf with live backing storage
/// and no outstanding references during the message writer's overflow path.
#[cfg(any(feature = "sv_main_sound", feature = "cl_input"))]
#[inline]
pub(crate) unsafe fn write_angle(msg: *mut SizeBufC, angle: f32, js: bool) {
    if js {
        // SAFETY: The caller supplies the message and storage for this write.
        unsafe { crate::msg_io::MSG_WriteFloat(msg, angle) };
    } else {
        // SAFETY: Same buffer contract, with the native byte encoding.
        unsafe { crate::msg_io::MSG_WriteAngle(msg, angle) };
    }
}
