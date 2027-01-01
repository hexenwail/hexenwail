// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II map storage from hexen2/server.h, h2shared/effect_types.h and sv_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::{edict_h2::Edict, net_loop_h2::NET_MAXMESSAGE, sizebuf::SizeBufC};
use core::ffi::{c_char, c_void};

pub use crate::shared_consts::{H2_MAX_MODELS as MAX_MODELS, H2_MAX_SOUNDS as MAX_SOUNDS};
pub const MIN_EDICTS: i32 = 256;
pub use crate::shared_consts::MAX_QPATH;
pub const SKYBOX_SIZE: usize = 64;

pub use crate::shared_consts::H2_MAX_EDICTS as MAX_EDICTS;
pub const SIGNON_BUFFERS: usize = 48;
pub const SIGNON_SIZE: usize = NET_MAXMESSAGE / 2;

/// `MAX_CLIENT_STATES` and `MAX_FRAMES`, protocol.h; the harness checks the
/// mirrored sizes against the header's.
pub use crate::shared_consts::H2_MAX_CLIENT_STATES as MAX_CLIENT_STATES;
pub const MAX_FRAMES: usize = 5;
/// protocol.h's `entity_state2_t`: one entry of a client frame.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct EntityState2 {
    pub flags: u8,
    pub index: i16,
    pub origin: [f32; 3],
    pub angles: [f32; 3],
    pub modelindex: i16,
    pub frame: u8,
    pub colormap: u8,
    pub skin: u8,
    pub effects: u8,
    pub scale: u8,
    pub drawflags: u8,
    pub abslight: u8,
    pub alpha: u8,
}

/// protocol.h's `client_frames_t`.
#[repr(C)]
pub struct ClientFrames {
    pub states: [EntityState2; MAX_CLIENT_STATES],
    pub count: i32,
}

/// protocol.h's `client_state2_t`: 0 = base, 1..MAX_FRAMES = proposed,
/// MAX_FRAMES+1 = too late.
#[repr(C)]
pub struct ClientState2 {
    pub frames: [ClientFrames; MAX_FRAMES + 2],
}

pub type LocalModels = [crate::sv_localmodels::LocalModel; MAX_MODELS];

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut localmodels: LocalModels = [[0; 8]; MAX_MODELS];
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut current_skill: i32 = 0;
// Latched when the map allocates its edicts, not when the cvar changes.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub static mut sv_max_edicts: i32 = MAX_EDICTS;

// Standalone spawn, connect and host replays supply the map's page allocator.
#[cfg(feature = "sv_main_inv")]
pub use crate::sv_main_inv::SV_ClientInventoryPage;
#[cfg(all(
    not(feature = "sv_main_inv"),
    any(feature = "sv_main_spawn", feature = "sv_main_connect", feature = "host_spawn_replay")
))]
extern "C" {
    pub(crate) fn SV_ClientInventoryPage(clientnum: i32) -> *mut super::InventoryPage;
}

// Command and spawn replays record the save instead of writing a GIP.
#[cfg(all(not(feature = "engine_storage"), any(feature = "sv_main_spawn", feature = "host_spawn_replay")))]
/// # Safety
/// Run on the isolated host thread with a synchronous save recorder that
/// returns normally without jumping over Rust frames.
pub(crate) unsafe fn save_level(clients: i32) -> crate::vm_callback::VmResult<bool> {
    extern "C" {
        fn SaveGamestate(clients: i32) -> i32;
    }
    // SAFETY: the recorder accepts the integer clients-only selector.
    Ok(unsafe { SaveGamestate(clients) } == 0)
}

#[path = "effect_types.rs"]
pub(crate) mod effect_types;
use effect_types::Effect;

#[repr(C)]
pub(crate) struct Autosave {
    pub(crate) secret_boost: f32,
    pub(crate) prev_health: f32,
    pub(crate) prev_secrets: f32,
    pub(crate) time: f64,
    pub(crate) hurt_time: f64,
    pub(crate) shoot_time: f64,
    pub(crate) cheat: f64,
}

#[repr(C)]
pub struct MapChecks {
    pub active: i32,
    pub warnings: i32,
    pub changelevel: [c_char; MAX_QPATH],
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
    pub icon: [c_char; MAX_QPATH],
}

// server_t after name. The prefix is also used by standalone network and
// movement replays, which have no filesystem or map storage of their own.
#[repr(C)]
pub struct Map {
    pub midi_name: [c_char; 128],
    pub mod_name: [c_char; 128],
    pub skybox: [c_char; SKYBOX_SIZE],
    pub cd_track: u8,
    pub startspot: [c_char; 64],
    pub lastsave: crate::quakestore::Path,
    pub modelname: [c_char; MAX_QPATH],
    pub worldmodel: *mut c_void,
    pub model_precache: [*const c_char; MAX_MODELS],
    pub models: [*mut c_void; MAX_MODELS],
    pub sound_precache: [*const c_char; MAX_SOUNDS],
    pub lightstyles: [*const c_char; crate::shared_consts::H2_MAX_LIGHTSTYLES],
    effects: [Effect; crate::shared_consts::MAX_EFFECTS],
    pub states: *mut ClientState2,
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
    pub signon_bufs: [[u8; SIGNON_SIZE]; SIGNON_BUFFERS],
    pub ex_items: *mut Item,
    pub next_page_id: i32,
    pub ex_inventory_pages: *mut super::InventoryPage,
    pub num_ex_items: i32,
    pub(crate) autosave: Autosave,
    pub mapchecks: MapChecks,
}
