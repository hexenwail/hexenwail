// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Palette sources shared by the GL and software clients (hexen2/view.c).

type Shift = [i32; 4];
const BONUS: usize = 2;
const POWERUP: usize = 3;

#[no_mangle]
pub unsafe extern "C" fn V_ContentsShift(
    out: &mut Shift,
    contents: i32,
    water: f32,
    empty: &Shift,
) {
    *out = match contents {
        -1 | -2 => *empty,
        -5 => [255, 80, 0, 150],
        -4 => [0, 25, 5, 150],
        _ => match water as i32 {
            1 => [30, 60, 120, 128],
            2 => [20, 100, 50, 128],
            3 => [1, 1, 1, 1],
            _ => [130, 80, 50, 128],
        },
    };
}

fn powerup(quake: bool, items: i32, artifacts: i32) -> Option<Shift> {
    const INVISIBLE: Shift = [100, 100, 100, 100];
    const INVULNERABLE: Shift = [255, 255, 0, 30];
    if quake {
        // Quake HUD: quad, suit, invisibility, invulnerability, in that order.
        if items & (1 << 22) != 0 {
            return Some([0, 0, 255, 30]);
        }
        if items & (1 << 21) != 0 {
            return Some([0, 255, 0, 20]);
        }
        if items & (1 << 19) != 0 {
            return Some(INVISIBLE);
        }
        if items & (1 << 20) != 0 {
            return Some(INVULNERABLE);
        }
    } else {
        if artifacts & (1 << 7) != 0 {
            return Some([20, 70, 255, 65]);
        }
        // Stoned is the renderer's grayscale sentinel, not an alpha.
        if artifacts & (1 << 8) != 0 {
            return Some([205, 205, 205, 11000]);
        }
        if artifacts & (1 << 3) != 0 {
            return Some(INVISIBLE);
        }
        if artifacts & (1 << 1) != 0 {
            return Some(INVULNERABLE);
        }
    }
    None
}

#[no_mangle]
pub extern "C" fn V_UpdateShifts(
    shifts: &mut [Shift; 5],
    active: i32,
    quake: i32,
    items: i32,
    artifacts: f32,
    dt: f64,
) {
    if active != 0 {
        let flags = artifacts as i32;
        if quake == 0 && flags & (1 << 9) != 0 {
            // Divine intervention refreshes the bonus flash before decay.
            shifts[BONUS] = [255, 255, 255, 256];
        }
        if let Some(tint) = powerup(quake != 0, items, flags) {
            shifts[POWERUP] = tint;
        } else {
            shifts[POWERUP][3] = 0;
        }
    }
    for (slot, rate) in [(1, 150.0), (BONUS, 100.0)] {
        let percent = &mut shifts[slot][3];
        *percent = ((f64::from(*percent) - dt * rate) as i32).max(0);
    }
}
