// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Palette sources shared by the GL and software clients (hexen2/view.c).

type Shift = [i32; 4];
pub(crate) const BONUS: usize = 2;
const POWERUP: usize = 3;

#[no_mangle]
pub(crate) static mut cshift_empty: Shift = [130, 80, 50, 0];

#[no_mangle]
pub unsafe extern "C" fn V_ContentsShift(out: &mut Shift, contents: i32, water: f32) {
    *out = match contents {
        -1 | -2 => cshift_empty,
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

#[no_mangle]
pub unsafe extern "C" fn V_GammaTable(
    table: &mut [u8; 256],
    ramps: *mut [[u16; 256]; 3],
    gamma: f32,
    contrast: f32,
) {
    extern "C" {
        fn pow(base: f64, exponent: f64) -> f64;
    }
    // GL applies contrast in its final shader. Software applies it before
    // gamma, including the original half-step for non-identity curves.
    let gain = f64::from(contrast.max(1.0).min(2.0));
    for (i, entry) in table.iter_mut().enumerate() {
        let x = i as f64 * gain;
        let value = if x >= 255.0 {
            255.0
        } else if gamma == 1.0 {
            x
        } else {
            255.0 * pow((x + 0.5) / 255.5, f64::from(gamma))
        };
        *entry = (value + 0.5) as u8;
    }
    if let Some(ramps) = ramps.as_mut() {
        for (i, &value) in table.iter().enumerate() {
            for row in &mut *ramps {
                row[i] = u16::from(value) << 8;
            }
        }
    }
}

#[no_mangle]
pub extern "C" fn V_BlendShifts(shifts: &mut [Shift; 5], scale: &[f32; 5], out: &mut [f32; 4]) {
    let mut rgb = [0.0f32; 3];
    let mut alpha = 0.0;
    for (s, &strength) in shifts.iter_mut().zip(scale) {
        // Unlike software, GL consumes the grayscale marker as an 80/255 tint.
        if s[3] > 10000 {
            s[3] = 80;
        }
        let base = (f64::from(s[3]) / 255.0) as f32;
        let weight = (f64::from(base) * (f64::from(strength) / 100.0)) as f32;
        if weight <= 0.0 {
            continue;
        }
        alpha += weight * (1.0 - alpha);
        let fraction = weight / alpha;
        for i in 0..3 {
            rgb[i] = rgb[i] * (1.0 - fraction) + s[i] as f32 * fraction;
        }
    }
    for i in 0..3 {
        out[i] = (f64::from(rgb[i]) / 255.0) as f32;
    }
    out[3] = alpha.clamp(0.0, 1.0);
}

#[no_mangle]
pub extern "C" fn V_ShiftsChanged(
    shifts: &[Shift; 5],
    previous: &mut [Shift; 5],
    master: f64,
    master_changed: i32,
    changed: u32,
) -> i32 {
    let mut dirty = false;
    for (i, (&[r, g, b, amount], old)) in shifts.iter().zip(previous).enumerate() {
        // v_cshift accepts arbitrary signed channels. Cache the clamped
        // values even when the master control currently hides the shifts.
        let next = [r.clamp(0, 255), g.clamp(0, 255), b.clamp(0, 255), amount];
        dirty |= master_changed != 0 && (amount != 0 || old[3] != 0);
        dirty |= master != 0.0 && (*old != next || (changed & (1 << i) != 0 && amount != 0));
        *old = next;
    }
    dirty as i32
}

#[no_mangle]
pub unsafe extern "C" fn V_MixPalette(
    base: &[u8; 768],
    out: *mut u8,
    shifts: &[Shift; 5],
    scale: &[f32; 5],
    master: f64,
    gamma: &[u8; 256],
) {
    // Only write the uninitialized destination on the first active shift.
    // Subsequent shifts read it in place, rounding after every source.
    let mut src = base.as_ptr();
    if master > 0.0 {
        for (s, &strength) in shifts.iter().zip(scale) {
            let gray = s[3] > 10000;
            let amount = if gray { 256.0 } else { f64::from(s[3]) };
            let weight = ((amount * (f64::from(strength) / 100.0)) as u32).min(256);
            if weight == 0 {
                continue;
            }
            let keep = 256 - weight;
            let tint = [
                s[0] as u32 * weight,
                s[1] as u32 * weight,
                s[2] as u32 * weight,
            ];
            for i in (0..768).step_by(3) {
                let rgb = src.add(i).cast::<[u8; 3]>().read().map(u32::from);
                let target = if gray {
                    [((76 * rgb[0] + 141 * rgb[1] + 38 * rgb[2]) >> 8) * weight; 3]
                } else {
                    tint
                };
                for j in 0..3 {
                    out.add(i + j)
                        .write(((rgb[j] * keep + target[j]) >> 8) as u8);
                }
            }
            src = out;
        }
    }
    // Fade the combined palette, including grayscale, before applying gamma.
    for (i, &initial) in base.iter().enumerate() {
        let shifted = *src.add(i);
        let index = if master > 0.0 && master < 100.0 {
            ((f64::from(initial) * (100.0 - master) + f64::from(shifted) * master) / 100.0) as u8
        } else {
            shifted
        };
        out.add(i).write(gamma[index as usize]);
    }
}
