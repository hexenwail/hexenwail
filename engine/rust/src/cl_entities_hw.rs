// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld packet entity state from engine/hexen2/cl_hw.c.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;
use core::mem::MaybeUninit;

use crate::entity_update::{hw::*, U_ALPHA};
use crate::entity_update::PoseField::{Angle, Origin};
pub use crate::cl_clock::Clock;
use crate::cl_parse_h2::{hw_baseline, Baseline};
use crate::msg_io::{
    msg_badread, read_coords, MSG_ReadAngle, MSG_ReadByte as byte, MSG_ReadCoord, MSG_ReadLong,
    MSG_ReadShort as short, MSG_ReadUsercmd, UsercmdC,
};

// The MSG cursor is process-global. Give the field decoders a scoped reader,
// never a way to initiate a read outside the packet thread's ownership.
mod message {
    use super::*;

    pub(super) struct Reader(());

    /// # Safety
    /// Uphold MSG_ReadChar's selected-buffer and exclusive reader contract
    /// through `decode`. No callbacks or independent reads during decoding.
    pub(super) unsafe fn read<T>(decode: impl FnOnce(&mut Reader) -> T) -> T {
        decode(&mut Reader(()))
    }

    impl Reader {
        pub(super) fn byte(&mut self) -> c_int {
            // SAFETY: read lends this decoder the active MSG cursor.
            unsafe { byte() }
        }
        pub(super) fn short(&mut self) -> c_int {
            // SAFETY: MSG bounds the read and sets the sticky error on truncation.
            unsafe { short() }
        }
        pub(super) fn long(&mut self) -> c_int {
            // SAFETY: same exclusive, bounded packet as the other scalar reads.
            unsafe { MSG_ReadLong() }
        }
        pub(super) fn coord(&mut self) -> f32 {
            // SAFETY: this consumes one checked short from the selected packet.
            unsafe { MSG_ReadCoord() }
        }
        pub(super) fn coords(&mut self) -> [f32; 3] {
            // SAFETY: read lends the active cursor through all three shorts.
            unsafe { read_coords() }
        }
        pub(super) fn angle(&mut self) -> f32 {
            // SAFETY: this consumes one checked byte from the selected packet.
            unsafe { MSG_ReadAngle() }
        }
        pub(super) fn failed(&self) -> bool {
            // SAFETY: the packet thread owns the cursor and error flag together.
            unsafe { msg_badread != 0 }
        }
        pub(super) fn skip_command(&mut self) {
            // Same optional angle and movement bytes as clc_move, no light level.
            let mut cmd = MaybeUninit::<UsercmdC>::uninit();
            // SAFETY: the reader owns the packet; MSG initializes disjoint
            // aligned scratch storage which is never read by this decoder.
            unsafe { MSG_ReadUsercmd(cmd.as_mut_ptr(), 0) };
        }
    }
}
use message::Reader;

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

pub(crate) use crate::cl_parse_h2::HW_MAX_ENTITIES as ENTITIES;
use crate::shared_consts::HW_MAX_CLIENTS;
pub(crate) type Players = [Entity; HW_MAX_CLIENTS];

// One-based player numbers shadow the low packet slots, even when inactive.
pub(crate) fn packet_slot<'a>(
    players: &'a Players, entities: &'a [Entity; ENTITIES], number: usize,
) -> (&'a Entity, bool) {
    match players.get(number - 1) {
        Some(player) => (player, true),
        None => (&entities[number], false),
    }
}

#[export_name = "HWCL_FindOrigin"]
extern "C" fn find_origin(
    players: &Players, entities: &[Entity; ENTITIES], number: i32,
    local: i32, predicted: Option<&[f32; 3]>, out: &mut core::mem::MaybeUninit<[f32; 3]>,
) -> i32 {
    let Some(origin) = packet_origin(players, entities, number, local, predicted) else { return 0 };
    out.write(origin);
    1
}

fn packet_origin(
    players: &Players, entities: &[Entity; ENTITIES], number: i32,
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
/// # Safety
/// Own the selected MSG reader and error flag on the client thread as for
/// `MSG_ReadChar`. Keep the player and packet entity tables initialized
/// and unchanged until the origin is copied. With presentation enabled,
/// the client also owns the renderer and light pools.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ParseMuzzleFlash(
    players: *const Players, entities: *const [Entity; ENTITIES],
) {
    // SAFETY: the client thread exclusively owns this MSG cursor.
    let (number, failed) = unsafe { (short(), msg_badread) };
    if failed != 0 { return; }
    // SAFETY: copy the active network pose before entering the renderer.
    let Some(_origin) = (unsafe { packet_origin(&*players, &*entities, number, -1, None) })
        else { return };
    // SAFETY: packet_origin checked the key and no table borrow remains.
    #[cfg(feature = "cl_entities")]
    unsafe { crate::cl_entities::hw_muzzle_flash(number, _origin); }
}

#[cfg(feature = "cl_predict_hw")]
pub(crate) type BrushLookup =
    extern "C" fn(c_int, &mut [f32; 3], &mut [f32; 3], &mut f32) -> *const core::ffi::c_void;

// Visit packet entities in slot order, skipping the world and player slots.
#[cfg(feature = "cl_predict_hw")]
pub(crate) fn prediction_candidates(
    entities: &[Entity; ENTITIES], lookup: BrushLookup,
    players: &Players, local: c_int,
    player_mins: &[f32; 3], player_maxs: &[f32; 3], crouch: &[f32; 3],
    mut visit: impl FnMut(&crate::cl_predict_hw::Solid),
) {
    let mut solid = crate::cl_predict_hw::Solid::default();
    let (mut mins, mut maxs, mut radius) = ([0.; 3], [0.; 3], 0.);
    for (slot, entity) in entities.iter().enumerate().skip(HW_MAX_CLIENTS + 1) {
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
    if (1..=HW_MAX_CLIENTS as c_int).contains(&view) { view - 1 } else { -1 }
}

/// A tracked player can be visible without being ours to move.
///
/// # Safety
/// The client thread owns the player table and initialized render bindings.
/// The returned entity is valid only for the current map.
#[cfg(feature = "cl_predict_hw")]
pub(crate) unsafe fn prediction_target(
    players: &Players, view: c_int, local: c_int,
) -> *mut u8 {
    let slot = view_slot(view);
    if slot < 0 || slot != local || players[slot as usize].active == 0 {
        return core::ptr::null_mut();
    }
    // SAFETY: this active local slot maps to a live render entity.
    unsafe { crate::cl_parse_h2::prediction_entity(view) }
}

/// Refresh after every playerinfo without falling back to the local player.
#[cfg(feature = "cl_predict_hw")]
unsafe fn publish_player_view(players: &Players, view: c_int) {
    let Some(player) = players.get(view_slot(view) as usize) else { return; };
    if player.active != 0 {
        // SAFETY: player storage is disjoint from the initialized render pool.
        unsafe { crate::cl_parse_h2::publish_view_origin(player.origin) };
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
    if entity > HW_MAX_CLIENTS as c_int {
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

/// Read an HW signon baseline into a fresh packet entity.
///
/// # Safety
/// The caller owns the selected MSG reader for the duration of the record.
pub unsafe fn read_baseline() -> Entity {
    // SAFETY: the selected MSG cursor is exclusive for the complete record.
    let Baseline { model, fields, origin, angles } = unsafe { hw_baseline() };
    let [frame, colormap, skin, scale, drawflags, abslight] = fields;
    Entity {
        active: 1, model, frame, colormap, skin, scale, drawflags, abslight, origin, angles,
        ..Entity::default()
    }
}

/// Invalid signon slots still consume the whole record.
///
/// # Safety
/// Own MSG and supply the disjoint initialized signon table.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadBaseline(table: &mut [Entity; ENTITIES]) {
    // SAFETY: the packet thread owns this cursor for both reads.
    let (index, state) = unsafe { (short() as usize, read_baseline()) };
    if index < ENTITIES { table[index] = state; }
}


#[forbid(unsafe_code)]
fn delta_fields(msg: &mut Reader, to: &mut Entity, word: c_int) {
    let mut bits = word & !ENTITY_MASK;
    // HW merges even the -1 sentinel and checks badread after the entity.
    EXTENSIONS.read(&mut bits, || Some(msg.byte()));
    if bits & U_MODEL != 0 {
        to.model = if bits & U_MODEL16 != 0 { msg.short() } else { msg.byte() };
    }
    if bits & U_FRAME != 0 { to.frame = msg.byte(); }
    if bits & U_COLORMAP != 0 { to.colormap = msg.byte(); }
    if bits & U_SKIN != 0 { to.skin = msg.byte(); }
    if bits & U_DRAWFLAGS != 0 { to.drawflags = msg.byte(); }
    if bits & U_EFFECTS != 0 { to.effects = msg.long(); }
    POSE_BITS.visit(bits, |field| match field {
        Origin(i) => to.origin[i] = msg.coord(),
        Angle(i) => to.angles[i] = msg.angle(),
    });
    if bits & U_SCALE != 0 { to.scale = msg.byte(); }
    if bits & U_ABSLIGHT != 0 { to.abslight = msg.byte(); }
    // SV_WriteDelta sends the protocol 100 alpha extension BEFORE sound.
    if bits & U_ALPHA != 0 { to.alpha = msg.byte(); }
    if bits & U_SOUND != 0 { msg.short(); }
    to.active = 1;
}

/// Only a complete packet advances the entity clock. A stale delta doesn't
/// merge but still carries a new clock sample for preceding player records.
///
/// # Safety
/// Own the selected MSG packet and cursor as for MSG_ReadChar. Supply
/// disjoint initialized tables, sequence and clock for the synchronous merge.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPacketEntities(
    entities: &mut [Entity; ENTITIES], baselines: &[Entity; ENTITIES],
    sequence: &mut c_int, incoming: c_int, delta: c_int, clock: &mut Clock, now: f64,
) {
    let full = (delta == 0).then_some(baselines);
    // SAFETY: the merge only advances MSG and updates caller-owned slots.
    if unsafe { message::read(|msg| merge(msg, entities, full, sequence, incoming)) } {
        clock.pending = 1;
        clock.update_time = now;
    }
}

#[forbid(unsafe_code)]
fn merge(
    msg: &mut Reader, entities: &mut [Entity; ENTITIES], full: Option<&[Entity; ENTITIES]>,
    sequence: &mut c_int, incoming: c_int,
) -> bool {
    let apply = if full.is_none() {
        let source = msg.byte();
        *sequence >= 0 && source == (*sequence & 255)
    } else {
        entities.fill(Entity::default());
        true
    };
    let mut discard = Entity::default();
    loop {
        // Each iteration consumes at least one word or exits on badread.
        // Repeated IDs are legal, so the packet, not the table, bounds it.
        let word = msg.short() & 0xffff;
        if msg.failed() { return false; }
        if word == 0 { break; }
        let id = (word & ENTITY_MASK) as usize;
        let to = if apply { &mut entities[id] } else { &mut discard };
        if word & U_REMOVE != 0 {
            to.active = 0;
        } else {
            if let Some(baselines) = full { *to = baselines[id]; }
            delta_fields(msg, to, word);
            if msg.failed() { return false; }
        }
    }
    if apply { *sequence = incoming; }
    true
}

/// Decode into the selected persistent slot, or the caller's scratch state
/// when the slot is outside the player table.
///
/// # Safety
/// The caller owns the active MSG reader and its packet is disjoint from
/// both output buffers. Scalar reads do not reenter the player decoder.
pub unsafe fn read_player<'a>(
    players: &'a mut Players,
    discard: &'a mut Entity,
) -> (c_int, &'a Entity) {
    // SAFETY: the caller owns the selected packet; the returned reference
    // borrows only one output and never the temporary MSG reader.
    unsafe { message::read(|msg| player(msg, players, discard)) }
}

#[forbid(unsafe_code)]
fn player<'a>(
    msg: &mut Reader, players: &'a mut Players, discard: &'a mut Entity,
) -> (c_int, &'a Entity) {
    let slot = msg.byte();
    let state = players.get_mut(slot as usize).unwrap_or(discard);
    let flags = msg.short() & 0xffff;
    state.active = 1;
    state.playerflags = flags;
    state.origin = msg.coords();
    state.frame = msg.byte();
    if flags & PF_MSEC != 0 { msg.byte(); }
    if flags & PF_COMMAND != 0 { msg.skip_command(); }
    for (axis, value) in state.velocity.iter_mut().enumerate() {
        *value = if flags & (PF_VELOCITY1 << axis) != 0 { msg.short() as f32 } else { 0.0 };
    }
    // Model and skin persist; the remaining omitted fields reset each frame.
    if flags & PF_MODEL != 0 { state.model = msg.short(); }
    if flags & PF_SKINNUM != 0 { state.skin = msg.byte(); }
    state.effects = if flags & PF_EFFECTS != 0 { msg.byte() } else { 0 };
    if flags & PF_EFFECTS2 != 0 { state.effects |= msg.byte() << 8; }
    state.weaponframe = if flags & PF_WEAPONFRAME != 0 { msg.byte() } else { 0 };
    state.drawflags = if flags & PF_DRAWFLAGS != 0 { msg.byte() } else { 0 };
    state.scale = if flags & PF_SCALE != 0 { msg.byte() } else { 0 };
    state.abslight = if flags & PF_ABSLIGHT != 0 { msg.byte() } else { 0 };
    if flags & PF_SOUND != 0 { msg.short(); }
    (slot, state)
}

/// # Safety
/// The client owns the active message reader. Packet data, player slots,
/// local flags and predictor storage are disjoint. The player table remains
/// live across protected console output and is separate from render entities.
#[cfg(feature = "cl_predict_hw")]
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryPlayerInfo(
    players: *mut Players, local: c_int, flags: *mut crate::cl_predict_hw::Flags,
    pred: *mut crate::cl_predict_hw::Predictor, ack: c_int, oldbuttons: c_int,
    now: f64, teleport_until: f64, snap: f32, view: c_int, trace: c_int, outgoing: c_int,
) -> c_int {
    // SAFETY: the packet and three distinct mutable client buffers are
    // exclusively ours until the first potential console callback.
    let complete = unsafe {
        read_sample(&mut *players, local, &mut *flags, &mut *pred, ack, oldbuttons,
            now, teleport_until, snap)
    };
    if complete && trace != 0 {
        // SAFETY: the predictor is live; no reference crosses console output.
        let status = unsafe { crate::cl_predict_hw::trace_ack(pred, now, ack, outgoing) };
        if status != 0 { return status; }
    }
    // SAFETY: on success the player table remains live and disjoint from the renderer.
    unsafe { publish_player_view(&*players, view) };
    0
}

#[cfg(feature = "cl_predict_hw")]
unsafe fn read_sample(
    players: &mut Players, local: c_int, flags: &mut crate::cl_predict_hw::Flags,
    pred: &mut crate::cl_predict_hw::Predictor, ack: c_int, oldbuttons: c_int,
    now: f64, teleport_until: f64, snap: f32,
) -> bool {
    let mut discard = Entity::default();
    // SAFETY: MSG and player storage are disjoint throughout this read.
    let (slot, state) = unsafe { read_player(players, &mut discard) };
    if slot != local {
        return false;
    }
    // A short tail still changes the local hull, but cannot advance the ack.
    flags.dead = (state.playerflags & PF_DEAD != 0) as c_int;
    flags.crouched = (state.playerflags & PF_CROUCH != 0) as c_int;
    // SAFETY: the record reader has not yielded the cursor.
    if unsafe { msg_badread } != 0 {
        return false;
    }
    let snapshot = crate::cl_predict_hw::HWCL_PredFlags(flags, now, teleport_until);
    crate::cl_predict_hw::HWCL_PredAck(
        pred, ack, &state.origin, &state.velocity, &snapshot, oldbuttons, now, snap,
    );
    // Trace every complete local record, even without a measurable error.
    true
}
