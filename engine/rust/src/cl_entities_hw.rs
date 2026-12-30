// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld packet entity state from engine/hexen2/cl_hw.c.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;
use core::mem::MaybeUninit;

use crate::cl_parse_h2::baseline_fields;
use crate::msg_io::{
    msg_badread, MSG_ReadAngle, MSG_ReadByte as byte, MSG_ReadCoord, MSG_ReadLong,
    MSG_ReadShort as short, MSG_ReadUsercmd, UsercmdC,
};

#[repr(C)]
#[derive(Default, Copy, Clone)]
pub struct Entity {
    active: c_int,
    model: c_int,
    frame: c_int,
    colormap: c_int,
    skin: c_int,
    weaponframe: c_int,
    scale: c_int,
    drawflags: c_int,
    abslight: c_int,
    alpha: c_int,
    effects: c_int,
    origin: [f32; 3],
    angles: [f32; 3],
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

/// The client supplies its initialized packet tables. The returned pointer
/// borrows their storage until the next state update; null means no event.
#[no_mangle]
pub unsafe extern "C" fn HWCL_EventOrigin(
    players: *const [Entity; PLAYERS], entities: *const [Entity; ENTITIES], number: c_int,
) -> *const f32 {
    event_origin(unsafe { &*players }, unsafe { &*entities }, number)
        .map_or(core::ptr::null(), |origin| origin.as_ptr())
}

/// A static is an unnumbered baseline. Invalid signon slots still consume
/// the whole record, unlike the H2 model-index rejection path.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadBaseline(out: *mut Entity, numbered: c_int) {
    let index = if numbered != 0 { short() as usize } else { 0 };
    let model = short();
    let mut origin = [0.0; 3];
    let mut angles = [0.0; 3];
    let [frame, colormap, skin, scale, drawflags, abslight] =
        baseline_fields(&mut origin, &mut angles, false);
    if index < ENTITIES {
        *out.add(index) = Entity {
            active: 1, model, frame, colormap, skin, scale, drawflags, abslight, origin, angles,
            ..Entity::default()
        };
    }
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
    entities: *mut [Entity; ENTITIES], baselines: *const [Entity; ENTITIES],
    sequence: *mut c_int, incoming: c_int, delta: c_int,
) -> c_int {
    let entities = &mut *entities;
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
        if msg_badread != 0 { return 0; }
        if word == 0 { break; }
        let id = (word & 511) as usize;
        let to = if apply { &mut entities[id] } else { &mut discard };
        if word & (1 << 14) != 0 {
            to.active = 0;
        } else {
            if delta == 0 { *to = (*baselines)[id]; }
            delta_fields(to, word);
            if msg_badread != 0 { return 0; }
        }
    }
    if apply { *sequence = incoming; }
    1
}

#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPlayer(players: *mut [Entity; PLAYERS], discard: *mut Entity) -> c_int {
    let slot = byte();
    let state = (&mut *players).get_mut(slot as usize).unwrap_or(&mut *discard);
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
    slot
}
