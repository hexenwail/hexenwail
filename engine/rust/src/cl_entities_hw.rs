// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld packet entity state from engine/hexen2/cl_hw.c.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;
use core::mem::MaybeUninit;

use crate::cl_parse_h2::baseline_fields;
use crate::msg_io::{
    msg_badread, MSG_ReadAngle, MSG_ReadByte as byte, MSG_ReadCoord, MSG_ReadLong,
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
    active: c_int,
    pub(crate) model: c_int,
    pub(crate) frame: c_int,
    pub(crate) colormap: c_int,
    pub(crate) skin: c_int,
    weaponframe: c_int,
    pub(crate) scale: c_int,
    pub(crate) drawflags: c_int,
    pub(crate) abslight: c_int,
    alpha: c_int,
    effects: c_int,
    pub(crate) origin: [f32; 3],
    pub(crate) angles: [f32; 3],
    velocity: [f32; 3],
    playerflags: c_int,
}

const ENTITIES: usize = 768;
const PLAYERS: usize = 32;

fn event_origin<'a>(
    players: &'a [Entity; PLAYERS], entities: &'a [Entity; ENTITIES], number: c_int,
) -> Option<&'a [f32; 3]> {
    let state = match number as usize {
        0 => return None, // world
        n @ 1..=PLAYERS => &players[n - 1],
        n => entities.get(n)?,
    };
    (state.active != 0).then_some(&state.origin)
}

/// # Safety
/// Supply both initialized packet tables. Consume the returned origin, if
/// non-null, before the next state update.
#[no_mangle]
pub unsafe extern "C" fn HWCL_EventOrigin(
    players: *const [Entity; PLAYERS], entities: *const [Entity; ENTITIES], number: c_int,
) -> *const f32 {
    // SAFETY: the client owns both tables and lookup cannot reenter it.
    event_origin(unsafe { &*players }, unsafe { &*entities }, number)
        .map_or(core::ptr::null(), |origin| origin.as_ptr())
}

/// Refresh after every playerinfo without falling back to the local player.
///
/// # Safety
/// The client thread has initialized the renderer bindings and the player
/// table is disjoint from the live render entities.
#[no_mangle]
pub unsafe extern "C" fn HWCL_PublishPlayerView(players: &[Entity; PLAYERS], view: c_int) {
    if !(1..=PLAYERS as c_int).contains(&view) { return; }
    let player = &players[view as usize - 1];
    if player.active != 0 {
        // SAFETY: player storage is disjoint from the initialized render pool.
        unsafe { crate::cl_parse_h2::publish_view_origin(player.origin) };
    }
}

#[repr(C)]
pub struct Camera {
    entity: c_int,
    slot: c_int,
    height: c_int,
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

/// A static is an unnumbered baseline. Invalid signon slots still consume
/// the whole record, unlike the H2 model-index rejection path.
///
/// # Safety
/// Own a stable MSG packet and exclusive cursor as for MSG_ReadChar.
/// `out` is disjoint, aligned, writable storage for a whole ENTITIES table
/// when numbered, otherwise just one (possibly uninitialized) static.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadBaseline(out: *mut Entity, numbered: c_int) {
    // SAFETY: the packet thread owns the cursor for both header reads.
    let index = if numbered != 0 { (unsafe { short() }) as usize } else { 0 };
    // SAFETY: the model always follows, even for discarded slots.
    let model = unsafe { short() };
    let mut origin = [0.0; 3];
    let mut angles = [0.0; 3];
    let [frame, colormap, skin, scale, drawflags, abslight] =
        // SAFETY: the same cursor remains active; both outputs are local.
        unsafe { baseline_fields(&mut origin, &mut angles, false) };
    if index < ENTITIES {
        let entity = Entity {
            active: 1, model, frame, colormap, skin, scale, drawflags, abslight, origin, angles,
            ..Entity::default()
        };
        // SAFETY: a static uses index zero; numbered slots passed the bound.
        unsafe { out.add(index).write(entity) };
    }
}

#[forbid(unsafe_code)]
fn delta_fields(msg: &mut Reader, to: &mut Entity, word: c_int) {
    let mut bits = word & !511;
    if bits & (1 << 15) != 0 { bits |= msg.byte(); }
    if bits & (1 << 7) != 0 { bits |= msg.byte() << 16; }
    if bits & (1 << 16) != 0 {
        to.model = if bits & (1 << 6) != 0 { msg.short() } else { msg.byte() };
    }
    if bits & (1 << 13) != 0 { to.frame = msg.byte(); }
    if bits & (1 << 3) != 0 { to.colormap = msg.byte(); }
    if bits & (1 << 4) != 0 { to.skin = msg.byte(); }
    if bits & (1 << 18) != 0 { to.drawflags = msg.byte(); }
    if bits & (1 << 5) != 0 { to.effects = msg.long(); }
    for (axis, angle_bit) in [0, 12, 1].into_iter().enumerate() {
        if bits & (1 << (9 + axis)) != 0 { to.origin[axis] = msg.coord(); }
        if bits & (1 << angle_bit) != 0 { to.angles[axis] = msg.angle(); }
    }
    if bits & (1 << 2) != 0 { to.scale = msg.byte(); }
    if bits & (1 << 19) != 0 { to.abslight = msg.byte(); }
    // SV_WriteDelta sends the protocol 100 alpha extension BEFORE sound.
    if bits & (1 << 20) != 0 { to.alpha = msg.byte(); }
    if bits & (1 << 17) != 0 { msg.short(); }
    to.active = 1;
}

/// Only a complete packet advances the entity clock. A stale delta doesn't
/// merge but still carries a new clock sample for preceding player records.
///
/// # Safety
/// Own the selected MSG packet and cursor as for MSG_ReadChar. Supply
/// disjoint initialized, exclusive `entities` and `sequence` and, for a
/// full update, a readable baseline table. None may overlap reader state.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPacketEntities(
    entities: *mut [Entity; ENTITIES], baselines: *const [Entity; ENTITIES],
    sequence: *mut c_int, incoming: c_int, delta: c_int,
) -> c_int {
    // SAFETY: the two live outputs are exclusive for this synchronous decode.
    let (entities, sequence) = unsafe { (&mut *entities, &mut *sequence) };
    // SAFETY: only a full update needs the disjoint, initialized table.
    let full = (delta == 0).then(|| unsafe { &*baselines });
    // SAFETY: the merge only advances MSG and updates caller-owned slots.
    unsafe { message::read(|msg| merge(msg, entities, full, sequence, incoming)) }
}

#[forbid(unsafe_code)]
fn merge(
    msg: &mut Reader, entities: &mut [Entity; ENTITIES], full: Option<&[Entity; ENTITIES]>,
    sequence: &mut c_int, incoming: c_int,
) -> c_int {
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
        if msg.failed() { return 0; }
        if word == 0 { break; }
        let id = (word & 511) as usize;
        let to = if apply { &mut entities[id] } else { &mut discard };
        if word & (1 << 14) != 0 {
            to.active = 0;
        } else {
            if let Some(baselines) = full { *to = baselines[id]; }
            delta_fields(msg, to, word);
            if msg.failed() { return 0; }
        }
    }
    if apply { *sequence = incoming; }
    1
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
    // SAFETY: the caller owns the selected packet; the returned reference
    // borrows only one output and never the temporary MSG reader.
    unsafe { message::read(|msg| player(msg, players, discard)) }
}

#[forbid(unsafe_code)]
fn player<'a>(
    msg: &mut Reader, players: &'a mut [Entity; PLAYERS], discard: &'a mut Entity,
) -> (c_int, &'a Entity) {
    let slot = msg.byte();
    let state = players.get_mut(slot as usize).unwrap_or(discard);
    let flags = msg.short() & 0xffff;
    state.active = 1;
    state.playerflags = flags;
    state.origin = [msg.coord(), msg.coord(), msg.coord()];
    state.frame = msg.byte();
    if flags & 1 != 0 { msg.byte(); }
    if flags & 2 != 0 { msg.skip_command(); }
    for (axis, value) in state.velocity.iter_mut().enumerate() {
        *value = if flags & (4 << axis) != 0 { msg.short() as f32 } else { 0.0 };
    }
    // Model and skin persist; the remaining omitted fields reset each frame.
    if flags & (1 << 5) != 0 { state.model = msg.short(); }
    if flags & (1 << 6) != 0 { state.skin = msg.byte(); }
    state.effects = if flags & (1 << 7) != 0 { msg.byte() } else { 0 };
    if flags & (1 << 11) != 0 { state.effects |= msg.byte() << 8; }
    state.weaponframe = if flags & (1 << 8) != 0 { msg.byte() } else { 0 };
    state.drawflags = if flags & (1 << 12) != 0 { msg.byte() } else { 0 };
    state.scale = if flags & (1 << 13) != 0 { msg.byte() } else { 0 };
    state.abslight = if flags & (1 << 14) != 0 { msg.byte() } else { 0 };
    if flags & (1 << 15) != 0 { msg.short(); }
    (slot, state)
}

/// # Safety
/// Uphold `read_player`'s packet contract and supply disjoint initialized
/// player, scratch and status storage. The prediction sample borrows the table or scratch
/// only until the next player read.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPlayer(
    players: &mut [Entity; PLAYERS],
    discard: &mut Entity,
    local: c_int,
    dead: &mut c_int,
    crouched: &mut c_int,
) -> *const Entity {
    // SAFETY: the caller owns MSG and all outputs for this record.
    let (slot, state) = unsafe { read_player(players, discard) };
    if slot != local {
        return core::ptr::null();
    }
    // PF_DEAD and PF_CROUCH are header bits. A short tail still changes
    // the local hull/input flags, but must never acknowledge a command.
    *dead = (state.playerflags >> 9) & 1;
    *crouched = (state.playerflags >> 10) & 1;
    // SAFETY: no callback intervenes between the record and its error check.
    if unsafe { msg_badread } != 0 { core::ptr::null() } else { state }
}
