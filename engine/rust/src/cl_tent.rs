// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Temporary effects shared by the Hexen II and HexenWorld readers. Decode
// before handing off to the host: model loads and script effects can abort.

use crate::msg_io::{
    msg_badread, MSG_ReadByte as byte, MSG_ReadCoord as coord, MSG_ReadShort as short,
};
use core::{ffi::c_char, ptr};

type Text = *const c_char;
type Sound = *mut u8;
const SPIKE: i32 = 0;
const SUPER: i32 = 1;
const GUN: i32 = 2;
const EXPLODE: i32 = 3;
const TAR: i32 = 4;
const WIZ: i32 = 7;
const KNIGHT: i32 = 8;

// Private Quake copies are cached first. The last two have no Hexen II
// fallback. Rebuild all slots after every clear of the engine sound table.
const NAMES: [&core::ffi::CStr; 7] = [
    c"weapons/tink1.wav",
    c"weapons/ric1.wav",
    c"weapons/ric2.wav",
    c"weapons/ric3.wav",
    c"weapons/r_exp3.wav",
    c"wizard/hit.wav",
    c"hknight/hit.wav",
];

extern "C" {
    fn Host_TryPrecacheSound(name: Text, out: *mut Sound) -> i32;
}

// Both hosts acquire ric1..3 and r_exp3, in order, after a sound-table
// reset. Keep separate handles: HW clears its bank on disconnect, and a
// second precache may retry a sample that failed to load.
#[no_mangle]
unsafe extern "C" fn CL_TryPrecacheImpactSounds(out: *mut Sound) -> i32 {
    for (i, name) in NAMES[1..5].iter().enumerate() {
        let status = Host_TryPrecacheSound(name.as_ptr(), out.add(i));
        if status != 0 {
            return status;
        }
    }
    0
}

#[cfg(feature = "engine_storage")]
static mut SOUNDS: [Sound; 12] = [ptr::null_mut(); 12];

#[cfg(feature = "engine_storage")]
crate::vm_export!(CL_PrecacheTEntSounds, CL_TryPrecacheTEntSounds, precache());

#[cfg(feature = "engine_storage")]
unsafe fn precache() -> crate::vm_callback::VmResult<()> {
    use crate::quakefs::{FS_FileExists, FS_QuakeMode};
    let mounted = FS_QuakeMode() != 0;
    for (i, name) in NAMES.iter().enumerate() {
        SOUNDS[i] = ptr::null_mut();
        if !mounted {
            continue;
        }
        // Probe the real path, then cache under its private mixer key.
        // Both prefixes are six bytes; the suffix includes its terminator.
        let mut path = [0u8; 64];
        let suffix = name.to_bytes_with_nul();
        path[..6].copy_from_slice(b"sound/");
        path[6..6 + suffix.len()].copy_from_slice(suffix);
        if FS_FileExists(path.as_ptr().cast(), ptr::null_mut()) != 0 {
            path[..6].copy_from_slice(b"quake:");
            crate::vm_callback::status(Host_TryPrecacheSound(
                path.as_ptr().cast(),
                &raw mut SOUNDS[i],
            ))?;
        }
    }
    crate::vm_callback::status(Host_TryPrecacheSound(NAMES[0].as_ptr(), &raw mut SOUNDS[7]))?;
    crate::vm_callback::status(CL_TryPrecacheImpactSounds(&raw mut SOUNDS[8]))
}

pub(crate) fn sound(
    bank: &[Sound; 12],
    kind: i32,
    quake: bool,
    mut random: impl FnMut() -> i32,
) -> Sound {
    let i = match kind {
        SPIKE | SUPER if random() % 5 != 0 => 0,
        SPIKE | SUPER => match random() & 3 {
            1 => 1,
            2 => 2,
            _ => 3,
        },
        EXPLODE | TAR => 4,
        WIZ if quake => 5,
        KNIGHT if quake => 6,
        _ => return ptr::null_mut(),
    };
    if i >= 5 || (quake && !bank[i].is_null()) {
        bank[i]
    } else {
        bank[i + 7]
    }
}

type Vec3 = [f32; 3];

extern "C" {
    static mut vec3_origin: Vec3;
    static r_partscript_live: i32;
    fn R_RunParticleEffect(org: *mut Vec3, dir: *mut Vec3, color: i32, count: i32);
    fn R_PartScript_Effect(name: Text, pos: *const Vec3, dir: *const Vec3, count: f32, color: i32) -> i32;
    #[cfg(not(feature = "platform_web_soft"))]
    fn R_AddDecal(origin: &Vec3, kind: i32);
}

// A script gets the number of impacts, not the fallback particle count.
// A zero-count HW impact still reaches the script, but leaves no decal.
#[export_name = "CL_EmitImpact"]
unsafe extern "C" fn emit_impact(
    pos: *mut Vec3, script: Text, impacts: i32, color: i32, particles: i32, blood: i32,
) {
    #[cfg(not(feature = "platform_web_soft"))]
    if impacts != 0 {
        R_AddDecal(&*pos, blood); // DECAL_IMPACT = 0, DECAL_BLOOD = 1
    }
    #[cfg(feature = "platform_web_soft")]
    let _ = blood;
    if r_partscript_live == 0
        || R_PartScript_Effect(script, pos, ptr::null(), impacts as f32, -1) == 0
    {
        R_RunParticleEffect(pos, &raw mut vec3_origin, color, particles);
    }
}

#[cfg(feature = "engine_storage")]
mod live {
    use super::*;
    use crate::{
        cl_storage::{cl, cl_entities},
        vm_callback::{status, VmResult},
    };
    extern "C" {
        fn CON_Printf(flags: u32, fmt: Text, ...);
        fn R_BlobExplosion(org: *mut Vec3);
        fn R_ParticleExplosion(org: *const Vec3);
        fn R_LavaSplash(org: *mut Vec3);
        fn R_TeleportSplash(org: *mut Vec3);
        fn R_GetPimpFlags(ent: *mut u8, glow: *mut *const [f32; 10]) -> i32;
        fn Host_TrySound(
            ent: i32,
            channel: i32,
            sound: Sound,
            org: *mut f32,
            volume: f32,
            attenuation: f32,
        ) -> i32;
        fn rand() -> i32;
    }
    crate::vm_export!(CL_ParseTEnt, CL_TryParseTEnt, parse());
    crate::vm_export!(CL_ParseTEntType, CL_TryParseTEntType, dispatch(wire: i32));
    unsafe fn parse() -> VmResult<()> {
        dispatch(byte())
    }

    unsafe fn dispatch(wire: i32) -> VmResult<()> {
        use Action::*;
        let mut e = Effect::default();
        match decode(wire, &mut e) {
            Skip => return Ok(()),
            Impact => emit_impact(&mut e.pos, e.script, 1, e.color, e.count, 0),
            Blob => R_BlobExplosion(&mut e.pos),
            Blast => {
                #[cfg(not(feature = "platform_web_soft"))]
                R_AddDecal(&e.pos, 2);
                R_ParticleExplosion(&e.pos);
                crate::cl_entities::temporary_light(e.pos, 350.0, Some([0.8, 0.2, 0.2, 0.7]));
            }
            Beam => {
                crate::cl_stream::beam(&e);
                return Ok(());
            }
            Stream => return crate::cl_stream::wire_stream(&e),
            Lava => {
                R_LavaSplash(&mut e.pos);
                return Ok(());
            }
            Teleport => {
                R_TeleportSplash(&mut e.pos);
                return Ok(());
            }
            Pulse => {
                let Some(ent) = (&mut *(&raw mut cl_entities)).get_mut(e.entity as usize) else {
                    return Ok(());
                };
                let origin = ent.origin;
                let color = if ent.model.is_null() {
                    None
                } else {
                    let mut glow = ptr::null();
                    R_GetPimpFlags(ptr::from_mut(ent).cast(), &mut glow);
                    Some(core::array::from_fn(|i| (*glow)[i]))
                };
                crate::cl_entities::temporary_light(origin, 250.0, color);
                return Ok(());
            }
            Unknown => {
                CON_Printf(
                    2,
                    c"CL_ParseTEntType: Unknown effect type %d, skipping\n".as_ptr(),
                    wire,
                );
                return Ok(());
            }
        }
        // Particles and ricochets share the random sequence, in this order.
        let sample = sound(&*(&raw const SOUNDS), e.kind, e.quake != 0, || rand());
        if !sample.is_null() {
            status(Host_TrySound(-1, 0, sample, e.pos.as_mut_ptr(), 1.0, 1.0))?;
        }
        Ok(())
    }
}

#[derive(Default)]
pub struct Effect {
    pub(crate) models: [Text; 4],
    script: Text,
    pub pos: [f32; 3],
    pub dest: [f32; 3],
    pub kind: i32,
    pub quake: i32,
    pub entity: i32,
    pub flags: i32,
    pub skin: i32,
    pub duration: f32,
    color: i32,
    count: i32,
}

#[derive(PartialEq, Debug)]
pub enum Action {
    Skip,
    Impact,
    Blast,
    Blob,
    Beam,
    Stream,
    Lava,
    Teleport,
    Pulse,
    Unknown,
}

unsafe fn point() -> [f32; 3] {
    [coord(), coord(), coord()]
}

pub(crate) unsafe fn decode(wire: i32, e: &mut Effect) -> Action {
    use Action::*;
    *e = Effect::default();
    // Only Quake's sounding types have alternate ids (quake_tent.h).
    let quake = matches!(wire, 128 | 129 | 131 | 132 | 135 | 136);
    e.kind = if quake { wire - 128 } else { wire };
    e.quake = quake as i32;
    match e.kind {
        SPIKE | SUPER | GUN | WIZ | KNIGHT | EXPLODE | TAR => {
            e.pos = point();
            if msg_badread != 0 {
                return Skip;
            }
            let (name, color, count) = match e.kind {
                EXPLODE => return Blast,
                TAR => return Blob,
                WIZ => (c"te_wizspike", 20, 30),
                KNIGHT => (c"te_knightspike", 226, 20),
                SPIKE => (c"te_spike", 0, 10),
                SUPER => (c"te_superspike", 0, 20),
                _ => (c"te_gunshot", 0, 20),
            };
            e.script = name.as_ptr();
            e.color = color;
            e.count = count;
            Impact
        }
        5 | 6 | 9 => {
            e.entity = short();
            e.pos = point();
            e.dest = point();
            e.models[0] = match e.kind {
                5 => c"progs/bolt.mdl",
                6 => c"progs/bolt2.mdl",
                _ => c"progs/bolt3.mdl",
            }
            .as_ptr();
            Beam
        }
        10 | 11 => {
            e.pos = point();
            if e.kind == 10 {
                Lava
            } else {
                Teleport
            }
        }
        24..=32 => {
            e.entity = short();
            e.flags = byte();
            e.duration = (byte() as f64 * 0.05) as f32;
            if e.kind == 29 {
                e.skin = byte();
            }
            e.pos = point();
            e.dest = point();
            e.models[0] = match e.kind {
                24 => c"models/stltng2.mdl",
                25 => c"models/stchain.mdl",
                26 | 27 => {
                    e.models[2] = c"models/stsunsf3.mdl".as_ptr();
                    e.models[3] = c"models/stsunsf4.mdl".as_ptr();
                    if e.kind == 26 {
                        e.models[1] = c"models/stsunsf2.mdl".as_ptr();
                        c"models/stsunsf1.mdl"
                    } else {
                        c"models/stsunsf5.mdl"
                    }
                }
                28 => c"models/stlghtng.mdl",
                29 => c"models/stclrbm.mdl",
                30 => c"models/stice.mdl",
                31 => c"models/stmedgaz.mdl",
                _ => c"models/fambeam.mdl",
            }
            .as_ptr();
            Stream
        }
        33 => {
            e.entity = short();
            Pulse
        }
        _ => Unknown,
    }
}
