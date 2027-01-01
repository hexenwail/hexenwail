// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Chunk materials from cl_effect.c and the integrated HW temp-entity reader.

use crate::shared_consts::{DRF_TRANSLUCENT, MLS_ABSLIGHT};

// Wire material bytes, not the model offsets below.
pub(crate) mod material {
    pub(crate) const FLESH: i32 = 4;
    pub(crate) const ICE: i32 = 18;
    pub(crate) const ACID: i32 = 21;
    pub(crate) const METEOR: i32 = 22;
    pub(crate) const GREEN_FLESH: i32 = 23;
}

pub(crate) enum ChunkTrails {
    Hexen2,
    HexenWorld,
}

impl ChunkTrails {
    // Both clients draw with H2 renderer IDs. Only meteor smoke survives
    // contact; only HW raises and jitters the resting trail's start.
    pub(crate) fn trail(self, material: i32, moving: bool) -> Option<i32> {
        match material {
            material::METEOR => Some(1), // smoke
            _ if !moving => None,
            material::ICE => Some(8),
            material::FLESH => Some(match self {
                Self::Hexen2 => 17,    // bloodshot
                Self::HexenWorld => 2, // blood
            }),
            material::ACID | material::GREEN_FLESH => Some(match self {
                Self::Hexen2 => 16,     // acid ball
                Self::HexenWorld => 18, // grenade smoke
            }),
            _ => None,
        }
    }
}

// Relative to HWM_SPLNTER1 in the HW model cache. H2 loads by name instead.
const WOOD: i32 = 0;
const GLASS: i32 = 4;
const METAL: i32 = 9;
const FLESH: i32 = 13;
const STONE: i32 = 16;
const CLAY: i32 = 20;
const LEAVES: i32 = 24;
const HAY: i32 = 27;
const CLOTH: i32 = 30;
const ICE: i32 = 33;
const METEOR: i32 = 34;
const ACID: i32 = 35;
const GREEN_FLESH: i32 = 36;

pub(crate) struct Debris {
    pub model: i32,
    pub skin: i32,
    pub flags: i32,
}

// Player gibs use equal variants, not the chunk percentile thresholds.
#[cfg(feature = "cl_hw_serverdata")]
pub(crate) fn gib_model(roll: i32) -> i32 {
    FLESH + roll % 3
}

// VectorScale evaluated the random multiplier once per axis in both engines.
// Round each product to float before adding the next three jitter draws.
pub(crate) fn directed_velocity(source: [f32; 3], mut random: impl FnMut() -> i32) -> [f32; 3] {
    let mut velocity = source.map(|v| (v as f64 * (0.8 + (random() % 4) as f64 / 10.0)) as f32);
    for v in &mut velocity {
        *v += (random() % 140 - 70) as f32;
    }
    velocity
}

// HW draws these back to back. H2 draws angles per child, then samples
// three shared spins only after the last successful model load.
pub(crate) fn angles(mut random: impl FnMut() -> i32) -> [f32; 3] {
    core::array::from_fn(|_| (random() % 360) as f32)
}

pub(crate) fn directed_spin(multiplier: i32, mut random: impl FnMut() -> i32) -> [f32; 3] {
    core::array::from_fn(|_| ((random() % 850 - 425) * multiplier) as f32)
}

// Both callers supply rand() % 100 at the original point in their draw order.
// Round to float *before* comparing with double literals, notably .42 and .84.
pub(crate) fn select(material: i32, hundredth: i32) -> Debris {
    let roll = (hundredth as f64 * 0.01) as f32 as f64;
    let quarter = hundredth / 25;
    let third = if roll < 0.33 { 0 } else if roll < 0.66 { 1 } else { 2 };
    let model = match material {
        2 => WOOD + quarter,
        3 => METAL + quarter,
        material::FLESH => FLESH + third,
        6 | 24 => CLAY + quarter,
        7 => LEAVES + third,
        8 => HAY + third,
        10 => CLOTH + third,
        11 | 15 => {
            let i = [0.14, 0.28, 0.42, 0.56, 0.70, 0.84].partition_point(|&p| roll >= p) as i32;
            let (a, b) = if material == 11 { (WOOD, LEAVES) } else { (METAL, CLOTH) };
            (if i % 2 == 0 { a } else { b }) + i / 2
        }
        12..=14 => {
            let (a, b) = match material {
                12 => (WOOD, METAL),
                13 => (WOOD, STONE),
                _ => (METAL, STONE),
            };
            (if (roll * 8.0) as i32 % 2 == 0 { a } else { b }) + quarter
        }
        16 | 17 | 19 | 20 => GLASS + (roll * 5.0) as i32,
        material::ICE => ICE,
        material::ACID => ACID,
        material::METEOR => METEOR,
        material::GREEN_FLESH => GREEN_FLESH + third,
        _ => STONE + quarter,
    };
    let (skin, flags) = match material {
        9 | 24 => (1, 0),
        16 => (3, DRF_TRANSLUCENT),
        material::ICE => (0, DRF_TRANSLUCENT | MLS_ABSLIGHT),
        19 => (1, DRF_TRANSLUCENT),
        20 => (2, 0),
        _ => (0, 0),
    };
    Debris { model, skin, flags }
}

pub(crate) fn hw_material(material: i32) -> i32 {
    // HW dirt is brown stone; H2 bone is not a recognized HW material.
    match material { 25 => 9, 24 => 1, other => other }
}

#[derive(Clone, Copy)]
pub(crate) enum ChunkScale {
    Directed(f64),
    Volume(i32),
}

impl ChunkScale {
    pub(crate) fn hw_directed(count: i32) -> Self {
        // Do not fold to H2's 2.5 * count. At 82 pieces, for example,
        // the double result is just below 235 before jitter and truncation.
        Self::Directed(30.0 + 100.0 * (count as f64 / 40.0))
    }

    // Both games roll size immediately before model selection. Volume
    // debris has a fixed box-dependent size and skips the first draw.
    pub(crate) fn roll(self, material: i32, mut random: impl FnMut() -> i32) -> (i32, Debris) {
        let scale = match self {
            Self::Directed(base) => (base + (random() % 40) as f64) as i32,
            Self::Volume(scale) => scale,
        };
        (scale, select(material, random() % 100))
    }
}

// Contiguous in the HW model cache; H2 resolves the same entries by name.
pub(crate) const MODELS: [&core::ffi::CStr; 39] = [
    c"models/splnter1.mdl", c"models/splnter2.mdl", c"models/splnter3.mdl", c"models/splnter4.mdl",
    c"models/shard1.mdl", c"models/shard2.mdl", c"models/shard3.mdl", c"models/shard4.mdl", c"models/shard5.mdl",
    c"models/metlchk1.mdl", c"models/metlchk2.mdl", c"models/metlchk3.mdl", c"models/metlchk4.mdl",
    c"models/flesh1.mdl", c"models/flesh2.mdl", c"models/flesh3.mdl",
    c"models/schunk1.mdl", c"models/schunk2.mdl", c"models/schunk3.mdl", c"models/schunk4.mdl",
    c"models/clshard1.mdl", c"models/clshard2.mdl", c"models/clshard3.mdl", c"models/clshard4.mdl",
    c"models/leafchk1.mdl", c"models/leafchk2.mdl", c"models/leafchk3.mdl",
    c"models/hay1.mdl", c"models/hay2.mdl", c"models/hay3.mdl",
    c"models/clthchk1.mdl", c"models/clthchk2.mdl", c"models/clthchk3.mdl",
    c"models/shard.mdl", c"models/tempmetr.mdl", c"models/sucwp2p.mdl",
    c"models/sflesh1.mdl", c"models/sflesh2.mdl", c"models/sflesh3.mdl",
];

impl Debris {
    #[cfg(feature = "engine_storage")]
    pub(crate) fn name(&self) -> &'static core::ffi::CStr {
        MODELS[self.model as usize]
    }
}
