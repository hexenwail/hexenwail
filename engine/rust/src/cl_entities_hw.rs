// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld packet entity state from engine/hexen2/cl_hw.c.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;
use core::mem::MaybeUninit;

pub use crate::cl_clock::Clock;
use crate::cl_parse_h2::baseline_fields;
use crate::msg_io::{
    msg_badread, MSG_ReadAngle, MSG_ReadByte as byte, MSG_ReadCoord, MSG_ReadLong,
    MSG_ReadShort as short, MSG_ReadUsercmd, UsercmdC,
};

#[repr(C)]
#[derive(Default, Copy, Clone)]
pub struct Entity {
    pub(crate) active: c_int,
    pub(crate) model: c_int,
    pub(crate) frame: c_int,
    pub(crate) colormap: c_int,
    pub(crate) skin: c_int,
    pub(crate) weaponframe: c_int,
    pub(crate) scale: c_int,
    pub(crate) drawflags: c_int,
    pub(crate) abslight: c_int,
    pub(crate) alpha: c_int,
    pub(crate) effects: c_int,
    pub(crate) origin: [f32; 3],
    pub(crate) angles: [f32; 3],
    pub(crate) velocity: [f32; 3],
    playerflags: c_int,
}

pub(crate) const ENTITIES: usize = 768;
pub(crate) const PLAYERS: usize = 32;

// One-based player numbers shadow the low packet slots, even when inactive.
pub(crate) fn packet_slot<'a>(
    players: &'a [Entity; PLAYERS], entities: &'a [Entity; ENTITIES], number: usize,
) -> (&'a Entity, bool) {
    match players.get(number - 1) {
        Some(player) => (player, true),
        None => (&entities[number], false),
    }
}

#[export_name = "HWCL_FindOrigin"]
extern "C" fn find_origin(
    players: &[Entity; PLAYERS], entities: &[Entity; ENTITIES], number: i32,
    local: i32, predicted: Option<&[f32; 3]>, out: &mut core::mem::MaybeUninit<[f32; 3]>,
) -> i32 {
    let Some(origin) = packet_origin(players, entities, number, local, predicted) else { return 0 };
    out.write(origin);
    1
}

fn packet_origin(
    players: &[Entity; PLAYERS], entities: &[Entity; ENTITIES], number: i32,
    local: i32, predicted: Option<&[f32; 3]>,
) -> Option<[f32; 3]> {
    if !(1..ENTITIES as i32).contains(&number) { return None; }
    let (state, player) = packet_slot(players, entities, number as usize);
    // Local prediction can precede the first active player record.
    if player && number - 1 == local {
        if let Some(origin) = predicted { return Some(*origin); }
    }
    (state.active != 0).then_some(state.origin)
}

// Even local flashes originate at the active network pose, never prediction.
#[cfg(feature = "cl_entities")]
pub(crate) unsafe fn read_muzzle_flash(
    players: &[Entity; PLAYERS], entities: &[Entity; ENTITIES],
) -> Option<(i32, [f32; 3])> {
    let number = short();
    if msg_badread != 0 { return None; }
    Some((number, packet_origin(players, entities, number, -1, None)?))
}

#[cfg(feature = "cl_predict_hw")]
pub(crate) type BrushLookup =
    extern "C" fn(c_int, &mut [f32; 3], &mut [f32; 3], &mut f32) -> *const core::ffi::c_void;

// Visit packet entities in slot order, skipping the world and player slots.
#[cfg(feature = "cl_predict_hw")]
pub(crate) fn prediction_candidates(
    entities: &[Entity; ENTITIES], lookup: BrushLookup,
    players: &[Entity; PLAYERS], local: c_int,
    player_mins: &[f32; 3], player_maxs: &[f32; 3], crouch: &[f32; 3],
    mut visit: impl FnMut(&crate::cl_predict_hw::Solid),
) {
    let mut solid = crate::cl_predict_hw::Solid::default();
    let (mut mins, mut maxs, mut radius) = ([0.; 3], [0.; 3], 0.);
    for (slot, entity) in entities.iter().enumerate().skip(PLAYERS + 1) {
        if entity.active == 0 {
            continue;
        }
        let model = lookup(entity.model, &mut mins, &mut maxs, &mut radius);
        if !model.is_null() {
            solid.set_brush(slot as c_int, model, &entity.origin, &entity.angles, radius, mins, maxs);
            visit(&solid);
        }
    }
    // Stable selection gives brushes priority over players at equal distance.
    for (slot, player) in players.iter().enumerate() {
        if player.active != 0 && solid.set_player(
            slot as c_int, local, player.playerflags, &player.origin, player_mins, player_maxs, crouch,
        ) {
            visit(&solid);
        }
    }
}

// Use the raw server view for tracing, prediction and playerinfo. Only
// the presentation camera may substitute the local player for a bad view.
pub(crate) fn view_slot(view: c_int) -> c_int {
    if (1..=PLAYERS as c_int).contains(&view) { view - 1 } else { -1 }
}

/// A tracked player can be visible without being ours to move.
///
/// # Safety
/// The client thread owns the player table and initialized render bindings.
/// The returned entity is valid only for the current map.
#[cfg(feature = "cl_predict_hw")]
pub(crate) unsafe fn prediction_target(
    players: &[Entity; PLAYERS], view: c_int, local: c_int,
) -> *mut u8 {
    let slot = view_slot(view);
    if slot < 0 || slot != local || players[slot as usize].active == 0 {
        return core::ptr::null_mut();
    }
    crate::cl_parse_h2::prediction_entity(view)
}

/// Refresh after every playerinfo without falling back to the local player.
#[cfg(feature = "cl_predict_hw")]
unsafe fn publish_player_view(players: &[Entity; PLAYERS], view: c_int) {
    let Some(player) = players.get(view_slot(view) as usize) else { return; };
    if player.active != 0 {
        crate::cl_parse_h2::publish_view_origin(player.origin);
    }
}

#[repr(C)]
pub struct Camera {
    pub(crate) entity: c_int,
    pub(crate) slot: c_int,
    pub(crate) height: c_int,
}

// Only presentation falls back to the local player. Prediction must use
// the original server view, even if the fallback draws that same player.
#[no_mangle]
pub extern "C" fn HWCL_Camera(
    view: c_int, local: c_int, spectator: c_int, crouched: c_int, dead: c_int,
) -> Camera {
    let entity = if (1..ENTITIES as c_int).contains(&view) { view } else { local + 1 };
    if entity > PLAYERS as c_int {
        return Camera { entity, slot: -1, height: 0 };
    }
    // HW origins are feet. Spectators have no stance payload, and
    // crouching takes precedence over death when both flags are set.
    let height = match (spectator != 0, crouched != 0, dead != 0) {
        (false, true, _) => 24,
        (false, false, true) => 8,
        _ => 50,
    };
    Camera { entity, slot: entity - 1, height }
}

/// Read the payload shared by numbered baselines and unnumbered statics.
///
/// # Safety
/// The caller owns the selected MSG reader for the duration of the record.
pub unsafe fn read_baseline() -> Entity {
    let model = short();
    let mut origin = [0.0; 3];
    let mut angles = [0.0; 3];
    let [frame, colormap, skin, scale, drawflags, abslight] =
        baseline_fields(&mut origin, &mut angles, false);
    Entity {
        active: 1, model, frame, colormap, skin, scale, drawflags, abslight, origin, angles,
        ..Entity::default()
    }
}

/// Invalid signon slots still consume the whole record.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadBaseline(table: &mut [Entity; ENTITIES]) {
    let index = short() as usize;
    let state = read_baseline();
    if index < ENTITIES { table[index] = state; }
}

unsafe fn delta_fields(to: &mut Entity, word: c_int) {
    let mut bits = word & !511;
    if bits & (1 << 15) != 0 { bits |= byte(); }
    if bits & (1 << 7) != 0 { bits |= byte() << 16; }
    if bits & (1 << 16) != 0 {
        to.model = if bits & (1 << 6) != 0 { short() } else { byte() };
    }
    if bits & (1 << 13) != 0 { to.frame = byte(); }
    if bits & (1 << 3) != 0 { to.colormap = byte(); }
    if bits & (1 << 4) != 0 { to.skin = byte(); }
    if bits & (1 << 18) != 0 { to.drawflags = byte(); }
    if bits & (1 << 5) != 0 { to.effects = MSG_ReadLong(); }
    for (axis, angle_bit) in [0, 12, 1].into_iter().enumerate() {
        if bits & (1 << (9 + axis)) != 0 { to.origin[axis] = MSG_ReadCoord(); }
        if bits & (1 << angle_bit) != 0 { to.angles[axis] = MSG_ReadAngle(); }
    }
    if bits & (1 << 2) != 0 { to.scale = byte(); }
    if bits & (1 << 19) != 0 { to.abslight = byte(); }
    // SV_WriteDelta sends the protocol 100 alpha extension BEFORE sound.
    if bits & (1 << 20) != 0 { to.alpha = byte(); }
    if bits & (1 << 17) != 0 { short(); }
    to.active = 1;
}

/// Only a complete packet advances the entity clock. A stale delta doesn't
/// merge but still carries a new clock sample for preceding player records.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPacketEntities(
    entities: &mut [Entity; ENTITIES], baselines: &[Entity; ENTITIES],
    sequence: &mut c_int, incoming: c_int, delta: c_int, clock: &mut Clock, now: f64,
) {
    let apply = if delta != 0 {
        let source = byte();
        *sequence >= 0 && source == (*sequence & 255)
    } else {
        entities.fill(Entity::default());
        true
    };
    let mut discard = Entity::default();
    loop {
        let word = short() & 0xffff;
        if msg_badread != 0 { return; }
        if word == 0 { break; }
        let id = (word & 511) as usize;
        let to = if apply { &mut entities[id] } else { &mut discard };
        if word & (1 << 14) != 0 {
            to.active = 0;
        } else {
            if delta == 0 { *to = baselines[id]; }
            delta_fields(to, word);
            if msg_badread != 0 { return; }
        }
    }
    if apply { *sequence = incoming; }
    clock.pending = 1;
    clock.update_time = now;
}

/// Decode into the selected persistent slot, or the caller's scratch state
/// when the slot is outside the player table.
///
/// # Safety
/// The caller owns the active MSG reader and its packet is disjoint from
/// both output buffers. Scalar reads do not reenter the player decoder.
pub unsafe fn read_player<'a>(
    players: &'a mut [Entity; PLAYERS],
    discard: &'a mut Entity,
) -> (c_int, &'a Entity) {
    let slot = byte();
    let state = players.get_mut(slot as usize).unwrap_or(discard);
    let flags = short() & 0xffff;
    state.active = 1;
    state.playerflags = flags;
    state.origin = [MSG_ReadCoord(), MSG_ReadCoord(), MSG_ReadCoord()];
    state.frame = byte();
    if flags & 1 != 0 { byte(); }
    if flags & 2 != 0 {
        // Same optional angle and movement bytes as clc_move, no light level.
        let mut cmd = MaybeUninit::<UsercmdC>::uninit();
        MSG_ReadUsercmd(cmd.as_mut_ptr(), 0);
    }
    for (axis, value) in state.velocity.iter_mut().enumerate() {
        *value = if flags & (4 << axis) != 0 { short() as f32 } else { 0.0 };
    }
    // Model and skin persist; the remaining omitted fields reset each frame.
    if flags & (1 << 5) != 0 { state.model = short(); }
    if flags & (1 << 6) != 0 { state.skin = byte(); }
    state.effects = if flags & (1 << 7) != 0 { byte() } else { 0 };
    if flags & (1 << 11) != 0 { state.effects |= byte() << 8; }
    state.weaponframe = if flags & (1 << 8) != 0 { byte() } else { 0 };
    state.drawflags = if flags & (1 << 12) != 0 { byte() } else { 0 };
    state.scale = if flags & (1 << 13) != 0 { byte() } else { 0 };
    state.abslight = if flags & (1 << 14) != 0 { byte() } else { 0 };
    if flags & (1 << 15) != 0 { short(); }
    (slot, state)
}

/// # Safety
/// The client owns the active message reader. Packet data, player slots,
/// local flags and predictor storage are disjoint. The player table remains
/// live across protected console output and is separate from render entities.
#[cfg(feature = "cl_predict_hw")]
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryPlayerInfo(
    players: *mut [Entity; PLAYERS], local: c_int, flags: *mut crate::cl_predict_hw::Flags,
    pred: *mut crate::cl_predict_hw::Predictor, ack: c_int, oldbuttons: c_int,
    now: f64, teleport_until: f64, snap: f32, view: c_int, trace: c_int, outgoing: c_int,
) -> c_int {
    let complete = read_sample(&mut *players, local, &mut *flags, &mut *pred, ack, oldbuttons,
        now, teleport_until, snap);
    if complete && trace != 0 {
        let status = crate::cl_predict_hw::trace_ack(pred, now, ack, outgoing);
        if status != 0 { return status; }
    }
    publish_player_view(&*players, view);
    0
}

#[cfg(feature = "cl_predict_hw")]
unsafe fn read_sample(
    players: &mut [Entity; PLAYERS], local: c_int, flags: &mut crate::cl_predict_hw::Flags,
    pred: &mut crate::cl_predict_hw::Predictor, ack: c_int, oldbuttons: c_int,
    now: f64, teleport_until: f64, snap: f32,
) -> bool {
    let mut discard = Entity::default();
    let (slot, state) = read_player(players, &mut discard);
    if slot != local {
        return false;
    }
    // A short tail still changes the local hull, but cannot advance the ack.
    flags.dead = (state.playerflags >> 9) & 1;
    flags.crouched = (state.playerflags >> 10) & 1;
    if msg_badread != 0 {
        return false;
    }
    let snapshot = crate::cl_predict_hw::HWCL_PredFlags(flags, now, teleport_until);
    crate::cl_predict_hw::HWCL_PredAck(
        pred, ack, &state.origin, &state.velocity, &snapshot, oldbuttons, now, snap,
    );
    // Trace every complete local record, even without a measurable error.
    true
}
