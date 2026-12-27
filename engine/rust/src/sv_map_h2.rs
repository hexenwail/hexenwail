// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II map storage from hexen2/server.h, effects.h and sv_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::{edict_h2::Edict, net_loop_h2::NET_MAXMESSAGE, sizebuf::SizeBufC};
use core::ffi::{c_char, c_void};

pub const MAX_MODELS: usize = 2048;
pub const MAX_EDICTS: i32 = 32000;
const SIGNON_BUFFERS: usize = 48;

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut localmodels: [[c_char; 8]; MAX_MODELS] = [[0; 8]; MAX_MODELS];
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut current_skill: i32 = 0;
// Latched when the map allocates its edicts, not when the cvar changes.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut sv_max_edicts: i32 = MAX_EDICTS;

// Chunk is the largest arm of EffectT. Other arms use the same 4-byte
// alignment; sv_effect_h2 accesses their fields by the target offsets.
#[repr(C)]
struct Effect {
    kind: i32,
    expire_time: f32,
    entity_index: [i32; 16],
    velocity: [[f32; 3]; 16],
    angular_velocity: [[f32; 3]; 3],
    origin: [f32; 3],
    material: u8,
    source_velocity: [f32; 3],
    num_chunks: u8,
    time_amount: f32,
    average_scale: f32,
}

#[repr(C)]
struct Autosave {
    secret_boost: f32,
    prev_health: f32,
    prev_secrets: f32,
    time: f64,
    hurt_time: f64,
    shoot_time: f64,
    cheat: f64,
}

#[repr(C)]
pub struct MapChecks {
    pub active: i32,
    pub warnings: i32,
    pub changelevel: [c_char; 64],
    pub changespot: [c_char; 64],
    pub trigger_changelevel: i32,
    pub valid_changelevel: i32,
    pub intermission: i32,
    pub skill_triggers: i32,
    pub coop_spawns: i32,
    pub dm_spawns: i32,
    pub sp_spawns: i32,
    pub skill_ents: [i32; 3],
}

#[repr(C)]
pub struct Item {
    pub id: i32,
    pub icon: [c_char; 64],
}

// server_t after name. The prefix is also used by standalone network and
// movement replays, which have no filesystem or map storage of their own.
#[repr(C)]
pub struct Map {
    pub midi_name: [c_char; 128],
    pub mod_name: [c_char; 128],
    pub skybox: [c_char; 64],
    pub cd_track: u8,
    pub startspot: [c_char; 64],
    pub lastsave: crate::quakestore::Path,
    pub modelname: [c_char; 64],
    pub worldmodel: *mut c_void,
    pub model_precache: [*const c_char; MAX_MODELS],
    pub models: [*mut c_void; MAX_MODELS],
    pub sound_precache: [*const c_char; 1024],
    pub lightstyles: [*const c_char; 256],
    effects: [Effect; 256],
    pub states: *mut c_void,
    pub num_edicts: i32,
    pub edicts: *mut Edict,
    pub state: i32,
    pub datagram: SizeBufC,
    pub datagram_buf: [u8; NET_MAXMESSAGE],
    pub reliable_datagram: SizeBufC,
    pub reliable_datagram_buf: [u8; NET_MAXMESSAGE],
    pub signon: SizeBufC,
    pub num_signon_buffers: i32,
    pub num_static_entities: i32,
    pub signon_size: [i32; SIGNON_BUFFERS],
    pub signon_bufs: [[u8; NET_MAXMESSAGE / 2]; SIGNON_BUFFERS],
    pub ex_items: *mut Item,
    pub next_page_id: i32,
    pub ex_inventory_pages: *mut super::InventoryPage,
    pub num_ex_items: i32,
    autosave: Autosave,
    pub mapchecks: MapChecks,
}
