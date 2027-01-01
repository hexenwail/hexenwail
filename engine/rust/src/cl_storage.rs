// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Renderer storage from hexen2/render.h and client.h. Addresses stay stable
// across level changes; the reset path clears the pools in place.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::brush_types::Style;
use crate::cl_entities::{Efrag, Light};
use crate::cl_parse_h2::{Base, Frame, Score, MAX_STATICS};
use crate::edict_h2::EntVars;
use crate::inventory_h2::InventoryPool;
use crate::server_client_h2::UserCommand;
use crate::server_client_h2::map::effect_types::Effect;
use crate::server_client_h2::map::{MAX_CLIENT_STATES, MAX_EDICTS, MAX_MODELS, MAX_SOUNDS};
use crate::shared_consts::{H2_MAX_LIGHTSTYLES, MAX_DLIGHTS, MAX_VISEDICTS};
use core::ffi::c_char;
use core::mem::{align_of, size_of, zeroed};

use crate::Vec3;

#[cfg(not(feature = "platform_web_soft"))]
#[repr(C)]
struct LightCache {
    surface: i32,
    position: Vec3,
    spot: Vec3,
    texel: [i32; 2],
}

#[repr(C)]
pub(crate) struct RenderEntity {
    pub force_link: i32,
    update_type: i32,
    pub baseline: Base,
    pub msgtime: f64,
    pub msg_origins: [Vec3; 2],
    pub origin: Vec3,
    pub msg_angles: [Vec3; 2],
    pub angles: Vec3,
    pub model: *mut u8,
    efrag: *mut Efrag,
    pub frame: i32,
    pub syncbase: f32,
    pub colormap: *mut u8,
    pub source_colormap: *mut u8,
    pub color_shade: u8,
    pub effects: i32,
    pub skin: i32,
    pub scale: i32,
    pub drawflags: i32,
    pub absolute_light: i32,
    pub alpha: u8,
    visframe: i32,
    dlightframe: i32,
    dlightbits: [u32; 4],
    trivial_accept: i32,
    topnode: *mut u8,
    previous_origin: Vec3,
    current_origin: Vec3,
    previous_angles: Vec3,
    current_angles: Vec3,
    move_start: f64,
    pub move_duration: f32,
    pub think_time: f64,
    pub lerp_flags: i32,
    pub lerp_finish: f64,
    previous_pose: i32,
    current_pose: i32,
    lerp_start: f32,
    lerp_duration: f32,
    #[cfg(not(feature = "platform_web_soft"))]
    light_cache: LightCache,
    light_model: *mut u8,
    light_frame: u32,
    #[cfg(not(feature = "platform_web_soft"))]
    light_history: Vec3,
    #[cfg(feature = "platform_web_soft")]
    light_history: [f32; 2],
}

// The renderer only forwards this opaque address. Derive every slot from
// the same record used by the pools, including the software renderer stride.
pub(crate) static cl_entity_layout: crate::cl_entities::Entities = {
    use core::mem::offset_of;
    crate::cl_entities::Entities {
        stride: size_of::<RenderEntity>(),
        model: offset_of!(RenderEntity, model),
        force: offset_of!(RenderEntity, force_link),
        baseline: offset_of!(RenderEntity, baseline.flags),
        msgtime: offset_of!(RenderEntity, msgtime),
        origins: offset_of!(RenderEntity, msg_origins),
        origin: offset_of!(RenderEntity, origin),
        angles: offset_of!(RenderEntity, msg_angles),
        angle: offset_of!(RenderEntity, angles),
        previous: offset_of!(RenderEntity, previous_origin),
        current: offset_of!(RenderEntity, current_origin),
        previous_angle: offset_of!(RenderEntity, previous_angles),
        current_angle: offset_of!(RenderEntity, current_angles),
        start: offset_of!(RenderEntity, move_start),
        window: offset_of!(RenderEntity, move_duration),
        flags: offset_of!(RenderEntity, lerp_flags),
        finish: offset_of!(RenderEntity, lerp_finish),
        effects: offset_of!(RenderEntity, effects),
        alpha: offset_of!(RenderEntity, alpha),
        draw: offset_of!(RenderEntity, drawflags),
    }
};

// Paired with the target compiler's assertions in cl_entities.h. The light
// cache is GL-only; 32-bit x86 and wasm align double differently.
const _: () = {
    let soft = cfg!(feature = "platform_web_soft");
    let stride = match (size_of::<usize>(), align_of::<f64>(), soft) {
        (8, _, false) => 400,
        (8, _, true) => 360,
        (4, 8, false) => 376,
        (4, 8, true) => 336,
        (4, 4, false) => 364,
        (4, 4, true) => 324,
        _ => panic!("unsupported renderer ABI"),
    };
    assert!(size_of::<RenderEntity>() == stride);
    assert!(size_of::<Efrag>() == 4 * size_of::<usize>());
    assert!(size_of::<Light>() == 52 && size_of::<Style>() == 72);
};

// SAFETY: an unlinked Efrag consists of four nullable raw links.
#[no_mangle]
pub(crate) static mut cl_efrags: [Efrag; 32768] = unsafe { zeroed() };
// SAFETY: RenderEntity, including its baseline and optional light cache,
// contains only numeric fields, arrays and nullable raw pointers.
#[no_mangle]
pub(crate) static mut cl_entities: [RenderEntity; MAX_EDICTS as usize] = unsafe { zeroed() };
// SAFETY: static entities use the same zero-valid record on every renderer.
#[no_mangle]
pub(crate) static mut cl_static_entities: [RenderEntity; MAX_STATICS as usize] = unsafe { zeroed() };
// SAFETY: the style length, character buffer and intensity admit all zeros.
#[no_mangle]
pub(crate) static mut cl_lightstyle: [Style; H2_MAX_LIGHTSTYLES] = unsafe { zeroed() };
// SAFETY: all Light components are numeric; zero radius means inactive.
#[no_mangle]
pub(crate) static mut cl_dlights: [Light; MAX_DLIGHTS] = unsafe { zeroed() };
#[no_mangle]
pub(crate) static mut cl_numvisedicts: i32 = 0;
#[no_mangle]
pub(crate) static mut cl_visedicts: [*mut RenderEntity; MAX_VISEDICTS] = [core::ptr::null_mut(); MAX_VISEDICTS];

/// # Safety
/// Own the visible list on the client thread. The builder must return a
/// frame-stable renderer entity without reentering list submission.
pub(crate) unsafe fn publish_temp_entity(
    build: impl FnOnce() -> *mut RenderEntity,
) -> Option<*mut RenderEntity> {
    // SAFETY: the list and its count are disjoint from each source pool.
    unsafe {
        crate::cl_visible::append(
            &mut *(&raw mut cl_visedicts), &mut *(&raw mut cl_numvisedicts), build,
        )
    }
}

// client_state_t is reset on signon; client_static_t survives it. Keep the
// reference frames embedded so the parser and demo snapshots share storage.
#[repr(C)]
pub(crate) struct ClientState {
    pub move_messages: i32,
    pub cmd: UserCommand,
    pub stats: crate::ClientStats,
    inventory_count: i32,
    inventory_start: i32,
    inventory_selected: i32,
    inventory_order: [i32; crate::inventory_bits::ARTIFACT_COUNT as usize],
    items: i32,
    pickup_time: [f32; 32],
    pub face_anim_time: f32,
    pub vars: EntVars,
    pub shifts: [[i32; 4]; 5],
    previous_shifts: [[i32; 4]; 5],
    pub puzzles: [[c_char; 10]; 8],
    pub demo_angles: [Vec3; 2],
    pub view_angles: Vec3,
    pub forced_angles: Vec3,
    pub forced_time: f64,
    pub msg_velocity: [Vec3; 2],
    pub velocity: Vec3,
    pub punch: Vec3,
    pub punch_time: f64,
    pub ideal_roll: f32,
    pub roll_velocity: f32,
    pub ideal_pitch: f32,
    pub pitch_velocity: f32,
    pub no_drift: i32,
    pub drift_move: f32,
    pub last_stop: f64,
    pub view_height: f32,
    pub crouch: f32,
    pub paused: i32,
    pub on_ground: i32,
    pub in_water: i32,
    pub intermission: i32,
    pub completed_time: i32,
    pub message_index: i32,
    pub intermission_flags: i32,
    pub intermission_pic: *const c_char,
    pub lasting_time: i32,
    pub intermission_next: i32,
    quake_finale: i32,
    pub msg_time: [f64; 2],
    pub time: f64,
    pub old_time: f64,
    lerp_fraction: f64,
    pub pending: UserCommand,
    pub analog: UserCommand,
    zoom: f32,
    zoom_direction: f32,
    pub last_received: f32,
    pub models: [*mut u8; MAX_MODELS],
    pub(crate) sounds: [*mut u8; MAX_SOUNDS],
    pub inventory: InventoryPool,
    pub extra_items: *mut u8,
    pub extra_count: i32,
    pub next_page: i32,
    pub num_efrags: i32,
    pub wheel_pitch: f32,
    pub map_name: [c_char; 40],
    pub level_name: [c_char; 40],
    pub view_entity: i32,
    pub max_clients: i32,
    pub game_type: i32,
    pub world: *mut u8,
    pub free_efrags: *mut Efrag,
    pub num_entities: i32,
    pub num_statics: i32,
    pub view_model: RenderEntity,
    pub effects: [Effect; crate::shared_consts::MAX_EFFECTS],
    pub active_effects: [u32; crate::shared_consts::EFFECT_WORDS],
    pub cd_track: i32,
    pub loop_track: i32,
    pub midi: [c_char; 128],
    pub mod_name: [c_char; 128],
    pub current_frame: u8,
    pub last_frame: u8,
    pub reference_frame: u8,
    pub current_sequence: u8,
    pub last_sequence: u8,
    pub need_build: u8,
    pub scores: *mut Score,
    pub light_level: i32,
    pub frames: [Frame; 3],
    pub removals: [i16; MAX_CLIENT_STATES],
    pub num_removals: i16,
    pub objectives: [u32; 2],
}

const _: () = {
    let prefix = match (size_of::<usize>(), align_of::<f64>()) {
        (8, _) => 117956,
        (4, 8) => 105608,
        (4, 4) => 105600,
        _ => panic!("unsupported client ABI"),
    };
    assert!(core::mem::offset_of!(ClientState, frames) == prefix + size_of::<RenderEntity>());
    assert!(size_of::<Frame>() == 655364);
    assert!(size_of::<Effect>() == 340);
};

// SAFETY: ClientState and its embedded C records (including commands,
// effects, frames and the view entity) contain only zero-valid numeric
// storage and raw pointers. Signon clears them to this same state.
#[no_mangle]
pub(crate) static mut cl: ClientState = unsafe { zeroed() };

/// # Safety
/// Call on the engine thread; consume the returned map name before any
/// signon, disconnect or other operation that can replace client state.
pub(crate) unsafe fn connected_map() -> *const c_char {
    // SAFETY: connection state is serialized on this thread.
    if unsafe { crate::client_static::cls.state } == 2 {
        // SAFETY: project the address of the permanent client buffer without
        // retaining a reference across the caller's operations.
        unsafe { (&raw const cl.map_name).cast() }
    } else {
        core::ptr::null()
    }
}
