// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Palette sources shared by the GL and software clients (hexen2/view.c).
#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::{CvarC, Cvar_SetQuick, CVAR_ARCHIVE, CVAR_CHANGED};
#[cfg(all(feature = "engine_storage", feature = "host_tick", not(feature = "h2ded_target")))]
use crate::host_boot::host_basepal;

#[no_mangle]
pub static mut gl_cshiftpercent_contents: CvarC =
    CvarC::new(c"gl_cshiftpercent_contents", c"100", CVAR_ARCHIVE);
#[no_mangle]
pub static mut gl_cshiftpercent_damage: CvarC =
    CvarC::new(c"gl_cshiftpercent_damage", c"100", CVAR_ARCHIVE);
#[no_mangle]
pub static mut gl_cshiftpercent_bonus: CvarC =
    CvarC::new(c"gl_cshiftpercent_bonus", c"100", CVAR_ARCHIVE);
#[no_mangle]
pub static mut gl_cshiftpercent_powerup: CvarC =
    CvarC::new(c"gl_cshiftpercent_powerup", c"100", CVAR_ARCHIVE);
#[no_mangle]
pub static mut v_gamma: CvarC = CvarC::new(c"gamma", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut v_contrast: CvarC = CvarC::new(c"contrast", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut r_watercolor: CvarC = CvarC::new(c"r_watercolor", c"0", CVAR_ARCHIVE);

#[no_mangle]
pub static mut gammatable: [u8; 256] = [0; 256];
#[export_name = "ramps"]
pub static mut RAMPS: [[u16; 256]; 3] = [[0; 256]; 3];
#[no_mangle]
pub static mut v_blend: [f32; 4] = [0.0; 4];

fn controls() -> [*mut CvarC; 4] {
    [
        &raw mut gl_cshiftpercent_contents,
        &raw mut gl_cshiftpercent_damage,
        &raw mut gl_cshiftpercent_bonus,
        &raw mut gl_cshiftpercent_powerup,
    ]
}

/// # Safety
/// Read the cvars only on the engine thread.
unsafe fn scales() -> [f32; 5] {
    // Raven's intervention slot has no per-source control.
    // SAFETY: controls returns only addresses of permanent cvars.
    let [a, b, c, d] = controls().map(|p| unsafe { (*p).value });
    [a, b, c, d, 100.0]
}

#[forbid(unsafe_code)]
fn take_changed(var: &mut CvarC) -> bool {
    let changed = var.flags & CVAR_CHANGED != 0;
    var.flags &= !CVAR_CHANGED;
    changed
}

/// # Safety
/// The engine thread must have exclusive access to the gamma tables.
#[no_mangle]
pub unsafe extern "C" fn V_InitGamma(gl: i32) {
    // SAFETY: Startup owns the tables before any palette submission.
    unsafe { gamma_table(gl != 0, 1.0, 1.0) };
}

// Bit 0 requests a palette upload, bit 1 a surface cache flush.
/// # Safety
/// Run on the engine thread with registered gamma controls and live tables.
unsafe fn update_gamma(gl: i32) -> i32 {
    let gl = gl != 0;
    // SAFETY: Snapshot scalar fields only; setting a cvar may reenter.
    let dirty = unsafe {
        v_gamma.flags & CVAR_CHANGED != 0 || (!gl && v_contrast.flags & CVAR_CHANGED != 0)
    };
    if !dirty {
        return 0;
    }
    // SAFETY: The engine thread owns the gamma cvar.
    let g = f64::from(unsafe { v_gamma.value });
    if g < 1.0 / 3.0 || g > 1.0 || (!gl && g.is_nan()) {
        // SAFETY: Registered cvar and static value; no borrows cross the callback.
        unsafe { Cvar_SetQuick(&raw mut v_gamma, c"1".as_ptr()) };
    }
    // SAFETY: Consume the current value and flag after any callback returns.
    let (flush, gamma) = unsafe { (take_changed(&mut *(&raw mut v_gamma)), v_gamma.value) };
    let contrast = if gl {
        1.0
    } else {
        // SAFETY: Software owns the separate contrast control.
        let contrast = unsafe { &mut *(&raw mut v_contrast) };
        take_changed(contrast);
        contrast.value
    };
    // SAFETY: No cvar reference survives into the table rebuild.
    unsafe { gamma_table(gl, gamma, contrast) };
    1 | ((flush as i32) << 1)
}

type Shift = [i32; 4];
pub(crate) const BONUS: usize = 2;
const POWERUP: usize = 3;

#[no_mangle]
pub(crate) static mut cshift_empty: Shift = [130, 80, 50, 0];

/// # Safety
/// Run on the engine thread with the client shift array initialized.
#[no_mangle]
pub unsafe extern "C" fn V_SetContentsColor(contents: i32) {
    // SAFETY: Snapshot engine-owned settings; slot zero is the contents tint.
    let (water, empty) = unsafe { (r_watercolor.value, cshift_empty) };
    let tint = contents_tint(contents, water, empty);
    // SAFETY: The client owns all five slots for the duration of this call.
    unsafe { (*V_Shifts)[0] = tint };
}

#[forbid(unsafe_code)]
fn contents_tint(contents: i32, water: f32, empty: Shift) -> Shift {
    use crate::world_consts::{CONTENTS_EMPTY, CONTENTS_LAVA, CONTENTS_SLIME, CONTENTS_SOLID};
    match contents {
        CONTENTS_EMPTY | CONTENTS_SOLID => empty,
        CONTENTS_LAVA => [255, 80, 0, 150],
        CONTENTS_SLIME => [0, 25, 5, 150],
        _ => match water as i32 {
            1 => [30, 60, 120, 128],
            2 => [20, 100, 50, 128],
            3 => [1, 1, 1, 1],
            _ => [130, 80, 50, 128],
        },
    }
}

#[forbid(unsafe_code)]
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

#[forbid(unsafe_code)]
fn update_shifts(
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

use crate::libm_math::pow;

/// # Safety
/// The engine thread must own both tables exclusively.
unsafe fn gamma_table(gl: bool, gamma: f32, contrast: f32) {
    // SAFETY: These are distinct, permanent arrays, not accessed by libm.
    let table = unsafe { &mut *(&raw mut gammatable) };
    build_gamma(table, gamma, contrast);
    if gl {
        // SAFETY: The GL ramps are updated only on this thread.
        let ramps = unsafe { &mut *(&raw mut RAMPS) };
        for (i, &value) in table.iter().enumerate() {
            for row in &mut *ramps {
                row[i] = u16::from(value) << 8;
            }
        }
    }
}

#[forbid(unsafe_code)]
fn build_gamma(table: &mut [u8; 256], gamma: f32, contrast: f32) {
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
}

/// # Safety
/// The engine thread must own the initialized client shifts and blend output.
#[no_mangle]
pub unsafe extern "C" fn V_CalcBlend() {
    // SAFETY: Scalar controls and the shift array are distinct. No callbacks
    // run while the grayscale marker is consumed.
    let (shifts, scale) = unsafe { (&mut *V_Shifts, scales()) };
    let blend = calc_blend(shifts, &scale);
    // SAFETY: The engine thread publishes the completed blend to GL.
    unsafe { v_blend = blend };
}

#[forbid(unsafe_code)]
fn calc_blend(shifts: &mut [Shift; 5], scale: &[f32; 5]) -> [f32; 4] {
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
    let mut out = [0.0; 4];
    for i in 0..3 {
        out[i] = (f64::from(rgb[i]) / 255.0) as f32;
    }
    out[3] = alpha.clamp(0.0, 1.0);
    out
}

#[forbid(unsafe_code)]
fn shifts_changed(
    shifts: &[Shift; 5],
    previous: &mut [Shift; 5],
    master: f64,
    master_changed: bool,
    changed: u32,
) -> bool {
    let mut dirty = false;
    for (i, (&[r, g, b, amount], old)) in shifts.iter().zip(previous).enumerate() {
        // v_cshift accepts arbitrary signed channels. Cache the clamped
        // values even when the master control currently hides the shifts.
        let next = [r.clamp(0, 255), g.clamp(0, 255), b.clamp(0, 255), amount];
        dirty |= master_changed && (amount != 0 || old[3] != 0);
        dirty |= master != 0.0 && (*old != next || (changed & (1 << i) != 0 && amount != 0));
        *old = next;
    }
    dirty
}

type Palette = [[u8; 3]; 256];

#[forbid(unsafe_code)]
fn mix_palette(
    base: &Palette,
    shifts: &[Shift; 5],
    scale: &[f32; 5],
    master: f64,
    gamma: &[u8; 256],
) -> Palette {
    let mut active = shifts.iter().zip(scale).filter_map(|(s, &strength)| {
        let gray = s[3] > 10000;
        let amount = if gray { 256.0 } else { f64::from(s[3]) };
        let weight = ((amount * (f64::from(strength) / 100.0)) as u32).min(256);
        if weight == 0 {
            return None;
        }
        let keep = 256 - weight;
        let tint = [s[0], s[1], s[2]].map(|v| v as u32 * weight);
        Some(move |pixel: [u8; 3]| -> [u8; 3] {
            let rgb = pixel.map(u32::from);
            let target = if gray {
                [((76 * rgb[0] + 141 * rgb[1] + 38 * rgb[2]) >> 8) * weight; 3]
            } else {
                tint
            };
            core::array::from_fn(|j| ((rgb[j] * keep + target[j]) >> 8) as u8)
        })
    });
    // Preserve the fractional master fade's rounding even if no individual
    // source is active. Gamma always applies to the result of that fade.
    let finish = |shifted: u8, initial: u8| {
        let index = if master > 0.0 && master < 100.0 {
            ((f64::from(initial) * (100.0 - master) + f64::from(shifted) * master) / 100.0) as u8
        } else {
            shifted
        };
        gamma[index as usize]
    };
    // Initialize from the first active shift, then round in place after each source.
    let Some(first) = (master > 0.0).then(|| active.next()).flatten() else {
        return core::array::from_fn(|i| base[i].map(|v| finish(v, v)));
    };
    let mut out: Palette = core::array::from_fn(|i| first(base[i]));
    for shift in active {
        for pixel in &mut out {
            *pixel = shift(*pixel);
        }
    }
    // Fade the combined palette, including grayscale, before applying gamma.
    for (pixel, original) in out.iter_mut().zip(base) {
        for (shifted, &initial) in pixel.iter_mut().zip(original) {
            *shifted = finish(*shifted, initial);
        }
    }
    out
}

#[forbid(unsafe_code)]
fn software_update(
    shifts: &[Shift; 5],
    previous: &mut [Shift; 5],
    blend: &mut CvarC,
    percent: &mut CvarC,
    changed: u32,
    force: bool,
) -> Option<f64> {
    let master = if blend.integer != 0 {
        f64::from(percent.value).max(0.0).min(100.0)
    } else {
        0.0
    };
    let master_changed = take_changed(blend) | take_changed(percent);
    let dirty = shifts_changed(shifts, previous, master, master_changed, changed);
    (dirty || force).then_some(master)
}

/// # Safety
/// Run on the software renderer's thread with distinct current/previous
/// shift arrays, registered cvars and a live 256-color base palette.
unsafe fn software_palette(force: bool) {
    let mut changed = 0;
    for (i, control) in controls().into_iter().enumerate() {
        // SAFETY: Each pointer names a distinct engine-owned control.
        if take_changed(unsafe { &mut *control }) {
            changed |= 1 << i;
        }
    }
    // SAFETY: The client owns the two distinct shift arrays and master
    // controls; no callbacks run during cache updates or mixing.
    let (shifts, previous, blend, percent) = unsafe {
        (&*V_Shifts, &mut *V_PreviousShifts,
         &mut *(&raw mut V_SoftBlend), &mut *(&raw mut V_SoftPercent))
    };
    let Some(master) = software_update(shifts, previous, blend, percent, changed, force) else {
        return;
    };
    // SAFETY: The base palette contains 256 RGB triples. The gamma table
    // and scales are separate from the shift cache and read only here.
    let (base, gamma, scale) = unsafe {
        (&*host_basepal.cast::<Palette>(), &*(&raw const gammatable), scales())
    };
    let out = mix_palette(base, previous, &scale, master, gamma);
    // SAFETY: The driver consumes all 768 stack bytes synchronously. No
    // references to engine state remain live across the submission.
    unsafe { VID_ShiftPalette(out.as_ptr().cast()) };
}

// GL registers its master controls in gl_rmain.c. The software renderer
// owns the same settings here because it scales the final palette itself.
#[no_mangle]
pub static mut V_SoftBlend: CvarC = CvarC::new(c"gl_polyblend", c"1", 0);
#[no_mangle]
pub static mut V_SoftPercent: CvarC = CvarC::new(c"gl_cshiftpercent", c"100", CVAR_ARCHIVE);

extern "C" {
    static V_GL: i32;
    static V_Shifts: *mut [Shift; 5];
    static V_PreviousShifts: *mut [Shift; 5];
    static V_RecalcRefdef: *mut i32;
    static V_QuakeHUD: *const i32;
    static V_Items: *const i32;
    static V_Artifacts: *const f32;
    static V_Connection: *const i32;
    #[cfg(not(all(feature = "engine_storage", feature = "host_tick", not(feature = "h2ded_target"))))]
    static mut host_basepal: *mut u8;
    fn VID_ShiftPalette(palette: *const u8);
}
use crate::libc_ffi::host_frametime;

/// # Safety
/// Run on the engine thread with initialized, disjoint view field bindings.
#[no_mangle]
pub unsafe extern "C" fn V_UpdateColorShifts() {
    // SAFETY: The bindings point into distinct live client fields. No
    // engine call can change them while the shift array is borrowed.
    let (shifts, active, quake, items, artifacts, dt) = unsafe {
        (&mut *V_Shifts, *V_Connection == 2, *V_QuakeHUD, *V_Items, *V_Artifacts, host_frametime)
    };
    update_shifts(shifts, active as i32, quake, items, artifacts, dt);
}

/// # Safety
/// Run on the engine thread with view state, cvars and video initialized.
/// Software additionally needs the base palette and previous-shift cache.
#[no_mangle]
pub unsafe extern "C" fn V_UpdatePalette() {
    // SAFETY: The live view bindings and renderer tag belong to this frame.
    unsafe { V_UpdateColorShifts() };
    // SAFETY: V_GL is the renderer's immutable build flag.
    let gl = unsafe { V_GL };
    // SAFETY: No client borrows cross the cvar reset callback.
    let gamma = unsafe { update_gamma(gl) };
    if gamma & 2 != 0 {
        // SAFETY: The engine thread owns the live video flag.
        unsafe { *V_RecalcRefdef = 1 };
    }
    if gl != 0 {
        if gamma != 0 {
            // SAFETY: GL uses the global ramps, not a supplied byte palette.
            unsafe { VID_ShiftPalette(core::ptr::null()) };
        }
    } else {
        // SAFETY: The software renderer has live palette and shift storage.
        unsafe { software_palette(gamma != 0) };
    }
}
