// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// h2shared/effect_types.h: client, listen server and dedicated map storage share
// this layout. The integrated HW player uses the translated client ids,
// not the HexenWorld server's distinct EffectT.

#![forbid(unsafe_code)]

use crate::volley_wire::BOLTS;
use crate::Vec3;

#[repr(C)]
pub(crate) struct Effect {
    pub kind: i32,
    pub expire_time: f32,
    pub data: Payload,
}

#[repr(C)]
pub(crate) union Payload {
    pub rain: Rain,
    pub fountain: Fountain,
    pub quake: Quake,
    pub smoke: Smoke,
    pub flash: Flash,
    pub rider: Rider,
    pub teleporter: Teleporter,
    pub missile: Missile,
    pub chain: Chain,
    pub star: Star,
    pub xbow: Xbow,
    pub bubble: Bubble,
    pub chunk: Chunk,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Rain {
    pub size: Vec3,
    pub dir: Vec3,
    pub min: Vec3,
    pub max: Vec3,
    pub next: f32,
    pub wait: f32,
    pub color: i32,
    pub count: i32,
    pub veer: i32,
    pub flags: i32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Fountain {
    pub pos: Vec3,
    pub angle: Vec3,
    pub movedir: Vec3,
    pub forward: Vec3,
    pub up: Vec3,
    pub right: Vec3,
    pub color: i32,
    pub count: i32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Quake {
    pub origin: Vec3,
    pub radius: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Smoke {
    pub origin: Vec3,
    pub velocity: Vec3,
    pub entity: i32,
    pub time: f32,
    pub framelength: f32,
    pub frame: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Flash {
    pub origin: Vec3,
    pub entity: i32,
    pub time: f32,
    pub reverse: i32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Rider {
    pub origin: Vec3,
    pub entities: [i32; 13],
    pub time: f32,
    pub stage: i32,
    pub color: i32,
    pub lifetime: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Teleporter {
    pub entities: [i32; 16],
    pub origin: Vec3,
    pub velocity: [Vec3; 16],
    pub time: f32,
    pub framelength: f32,
    pub skin: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Missile {
    pub angle: Vec3,
    pub origin: Vec3,
    pub angular: Vec3,
    pub velocity: Vec3,
    pub entity: i32,
    pub time: f32,
    pub speed: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Chain {
    pub origin: Vec3,
    pub velocity: Vec3,
    pub entity: i32,
    pub owner: i32,
    pub state: i32,
    pub material: i32,
    pub tag: i32,
    pub time: f32,
    pub height: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Star {
    pub angle: Vec3,
    pub origin: Vec3,
    pub angular: Vec3,
    pub velocity: Vec3,
    pub entities: [i32; 3],
    pub time: f32,
    pub scale: f32,
    pub scale_dir: i32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Xbow {
    pub origin: [Vec3; BOLTS],
    pub velocity: Vec3,
    pub angle: Vec3,
    pub vel: [Vec3; BOLTS],
    pub ent: [i32; BOLTS],
    pub state: [i32; BOLTS],
    pub gone: [f32; BOLTS],
    pub time: f32,
    pub active: i32,
    pub turned: i32,
    pub bolts: i32,
    pub seed: i32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Bubble {
    pub offset: Vec3,
    pub owner: i32,
    pub count: i32,
    pub time: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Chunk {
    pub entities: [i32; 16],
    pub velocity: [Vec3; 16],
    pub angular: [Vec3; 3],
    pub origin: Vec3,
    pub material: u8,
    pub source_velocity: Vec3,
    pub count: u8,
    pub time: f32,
    pub scale: f32,
}

const _: () = {
    assert!(core::mem::size_of::<Effect>() == 340);
    assert!(core::mem::size_of::<Xbow>() == 224);
    assert!(core::mem::offset_of!(Xbow, ent) == 144);
    assert!(core::mem::offset_of!(Xbow, bolts) == 216);
};
