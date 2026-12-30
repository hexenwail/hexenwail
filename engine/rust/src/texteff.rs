// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026  Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.
//
// jsHexen2 TextEff/ sequences, blood screen and material rules (#808, #809).
// The C interface and the matching enum orders live in h2shared/texteff.h.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_void, CStr};
use core::mem::MaybeUninit;
use core::{ptr, slice};

fn floor(x: f64) -> f64 {
    extern "C" { fn floor(x: f64) -> f64; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { floor(x) }
}

fn floorf(x: f32) -> f32 {
    extern "C" { fn floorf(x: f32) -> f32; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { floorf(x) }
}

fn sqrtf(x: f32) -> f32 {
    extern "C" { fn sqrtf(x: f32) -> f32; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { sqrtf(x) }
}

fn sin(x: f64) -> f64 {
    extern "C" { fn sin(x: f64) -> f64; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { sin(x) }
}

fn cos(x: f64) -> f64 {
    extern "C" { fn cos(x: f64) -> f64; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { cos(x) }
}

type Loader = unsafe extern "C" fn(*const c_char, *mut c_void) -> u32;

/// # Safety
/// For nonzero size, `buf` must be exclusively writable for `size` bytes
/// and `base` a readable, disjoint C string.
#[no_mangle]
pub unsafe extern "C" fn TextEff_FrameName(
    buf: *mut c_char, size: usize, base: *const c_char, index: i32, variant: i32,
) -> i32 {
    if size == 0 { return 0; }
    // SAFETY: The output allocation may be uninitialized. The base iterator
    // stops at NUL and is consumed only to the extent the output can hold.
    let out = unsafe { slice::from_raw_parts_mut(buf.cast::<MaybeUninit<u8>>(), size) };
    // SAFETY: Read sequentially through the first NUL at most.
    let bytes = (0..size).map(|i| unsafe { *base.add(i) as u8 }).take_while(|&b| b != 0);
    frame_name(out, bytes, index, variant)
}

#[forbid(unsafe_code)]
fn frame_name(
    out: &mut [MaybeUninit<u8>], base: impl Iterator<Item = u8>, index: i32, variant: i32,
) -> i32 {
    // %02i and %i differ only for 0..9. Format the signed suffix backwards
    // so truncation, even within the number, always retains its leading bytes.
    let padded = variant != 0 && (0..10).contains(&index);
    let mut suffix = [0u8; 11];
    let mut start = suffix.len();
    let mut n = index.unsigned_abs();
    loop {
        start -= 1;
        suffix[start] = b'0' + (n % 10) as u8;
        n /= 10;
        if n == 0 { break; }
    }
    if index < 0 || padded {
        start -= 1;
        suffix[start] = if padded { b'0' } else { b'-' };
    }
    let name = b"TextEff/".iter().copied().chain(base).chain(suffix[start..].iter().copied());
    let mut written = 0;
    for byte in name.take(out.len() - 1) {
        out[written].write(byte);
        written += 1;
    }
    out[written].write(0);
    (variant == 0 || padded) as i32
}

/// # Safety
/// `base` must remain a valid C string across calls. `load` must accept
/// `ctx` and consume, not retain, the temporary name before returning.
#[no_mangle]
pub unsafe extern "C" fn TextEff_LoadFrame(
    base: *const c_char, index: i32, load: Loader, ctx: *mut c_void,
) -> u32 {
    let mut name = [0; 64];
    for variant in 0..=1 {
        // SAFETY: The stack buffer is private and disjoint from the live base.
        unsafe { TextEff_FrameName(name.as_mut_ptr(), name.len(), base, index, variant) };
        // SAFETY: The name is terminated and lives through this callback.
        let handle = unsafe { load(name.as_ptr(), ctx) };
        if handle != 0 || !(0..10).contains(&index) { return handle; }
    }
    0
}

/// # Safety
/// Uphold `TextEff_LoadFrame`'s contract on every iteration. Non-null `out`
/// must remain writable for up to `max` handles across loader callbacks.
#[no_mangle]
pub unsafe extern "C" fn TextEff_LoadSequence(
    base: *const c_char, out: *mut u32, max: i32, load: Loader, ctx: *mut c_void,
) -> i32 {
    let mut count = 0;
    for i in 0..max {
        // SAFETY: Caller keeps base and loader context live. No borrow of
        // the output spans this potentially reentrant call.
        let handle = unsafe { TextEff_LoadFrame(base, i, load, ctx) };
        if handle != 0 {
            if !out.is_null() {
                // SAFETY: At most one success per frame: count <= i < max.
                unsafe { out.add(count as usize).write(handle) };
            }
            count += 1;
        }
    }
    count
}

const CAUSTIC_JS: i32 = 2;
const CAUSTIC_FPS: f64 = 16.0;

#[no_mangle]
pub extern "C" fn TextEff_CausticFrame(t: f64, count: i32, mode: i32) -> i32 {
    if mode == 0 || count < 1 || t < 0.0 || !t.is_finite() { return 0; }
    let count = f64::from(count);
    if mode == CAUSTIC_JS {
        ((t - floor(t)) * count) as i32
    } else {
        (floor(t * CAUSTIC_FPS) % count) as i32
    }
}

#[no_mangle]
pub extern "C" fn TextEff_DetailRepeats(scale: f32) -> i32 {
    (scale as i32).clamp(1, 64)
}

#[no_mangle]
pub extern "C" fn TextEff_DetailMaterial(class: i32) -> i32 {
    // Only the first chain (glass and metal) replaces the detail texture.
    (class == 0 || class >= 7) as i32
}

/// # Safety
/// For positive `npix`, supply that many readable RGBA pixels and two
/// initialized, writable accumulators.
#[no_mangle]
pub unsafe extern "C" fn TextEff_MeanLuma(rgba: *const u8, npix: i32, sum: *mut f64, count: *mut f64) {
    if npix <= 0 { return; }
    // SAFETY: The caller supplies a contiguous pixel array and initialized
    // sum. No accumulator is modified while the pixels are borrowed.
    let pixels = unsafe { slice::from_raw_parts(rgba.cast::<[u8; 4]>(), npix as usize) };
    // SAFETY: Read the initial sum before either output is written.
    let total = mean_luma(pixels, unsafe { *sum });
    // SAFETY: Both accumulator pointers remain live; preserve write order.
    unsafe {
        *sum = total;
        *count += f64::from(npix);
    }
}

#[forbid(unsafe_code)]
fn mean_luma(pixels: &[[u8; 4]], mut total: f64) -> f64 {
    for &[r, g, b, _] in pixels {
        total += 0.299 * f64::from(r) + 0.587 * f64::from(g) + 0.114 * f64::from(b);
    }
    total
}

/// # Safety
/// For positive `npix` and an in-range mean, `rgba` must exclusively
/// contain that many initialized, writable RGBA pixels.
#[no_mangle]
pub unsafe extern "C" fn TextEff_CenterOnMean(rgba: *mut u8, npix: i32, mean: f64) {
    if npix <= 0 || !(0.0..=255.0).contains(&mean) { return; }
    // SAFETY: The pixel count describes the caller's entire mutable region.
    let pixels = unsafe { slice::from_raw_parts_mut(rgba.cast::<[u8; 4]>(), npix as usize) };
    center_on_mean(pixels, mean);
}

#[forbid(unsafe_code)]
fn center_on_mean(pixels: &mut [[u8; 4]], mean: f64) {
    let shift = 128 - (mean + 0.5) as i32;
    for pixel in pixels {
        for c in &mut pixel[..3] {
            *c = (i32::from(*c) + shift).clamp(0, 255) as u8;
        }
    }
}

// Keep visual jitter and damage independent of the listen server's rand().
#[no_mangle]
pub extern "C" fn TextEff_Rand(state: &mut u32) -> u32 {
    let mut x = if *state == 0 { 0x9e37_79b9 } else { *state };
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    x
}

const BLOOD_JS: i32 = 2;

#[repr(C)]
pub struct Blood {
    start: f64,
    strength: f32,
    remaining: f64,
    pick: i32,
}

impl Blood {
    pub(crate) const RESET: Self = Self { start: -1.0, strength: 0.0, remaining: 0.0, pick: 0 };
}

/// # Safety
/// `b` must point to writable, aligned storage for one blood state.
#[no_mangle]
pub unsafe extern "C" fn TextEff_BloodReset(b: *mut Blood) {
    // SAFETY: Initialize the whole state without reading its previous contents.
    unsafe { b.write(Blood::RESET) };
}

#[no_mangle]
pub extern "C" fn TextEff_BloodStrength(b: &Blood, now: f64, duration: f32) -> f32 {
    if b.start < 0.0 || now < b.start || !(duration > 0.0) { return 0.0; }
    let f = 1.0 - (now - b.start) / f64::from(duration);
    if f <= 0.0 { 0.0 } else { (f64::from(b.strength) * f) as f32 }
}

#[no_mangle]
pub extern "C" fn TextEff_BloodAmount(_armor: i32, blood: i32) -> f32 {
    if blood <= 0 { 0.0 } else { (0.5 + blood as f32 / 40.0).min(1.0) }
}

#[no_mangle]
pub extern "C" fn TextEff_BloodHit(
    b: &mut Blood, mode: i32, now: f64, armor: i32, blood: i32, duration: f32, pick: i32,
) {
    if mode == BLOOD_JS {
        *b = Blood::RESET;
        if duration > 0.0 && duration.is_finite() { b.remaining = f64::from(duration); }
        b.pick = pick;
        return;
    }
    b.remaining = 0.0;
    let amount = TextEff_BloodAmount(armor, blood);
    if amount == 0.0 { return; }
    let left = TextEff_BloodStrength(b, now, duration);
    if left <= 0.5 * b.strength || left <= 0.0 { b.pick = pick; }
    b.strength = left.max(amount);
    b.start = now;
}

#[no_mangle]
pub extern "C" fn TextEff_BloodFrame(
    b: &mut Blood, mode: i32, now: f64, frametime: f64, duration: f32, alpha: f32,
) -> f32 {
    if mode == 0 { return 0.0; }
    if mode != BLOOD_JS { return alpha * TextEff_BloodStrength(b, now, duration); }
    if b.remaining <= 0.0 { return 0.0; }
    // DrawBloodscreen samples before consuming the render frame, even with a
    // zero cap. Pausing stops game time only.
    let a = (b.remaining * 0.25) as f32;
    b.remaining -= frametime;
    if a < alpha { a } else { alpha }
}

static MAPS: [&CStr; 13] = [
    c"shiny", c"shiny2", c"shiny3", c"rustmetal", c"rustmetal2",
    c"crackstone", c"crackstone2", c"crackstone3", c"scratchglass", c"scratchglass2",
    c"shinymodel", c"shinymodel2", c"shinywater",
];

#[no_mangle]
pub extern "C" fn TextEff_MapName(map: i32) -> *const c_char {
    MAPS.get(map as usize).map_or(ptr::null(), |name| name.as_ptr())
}

// Mod_LoadFaces (jsHexen2.exe 0x424600): the second chain overrides the
// first, so test 7..10 before 1..6. Within a chain the first prefix wins,
// including "marble" before "marbleseam". All prefixes here are lowercase.
type PrefixGroup = (u32, &'static [&'static [u8]]);
static SURFACES: &[PrefixGroup] = &[
    (7, &[b"+0air", b"+0fire", b"+0steam", b"+0tria", b"+0wat",
          b"+aair", b"+afire", b"+asteam", b"+atria", b"+awat",
          b"mtex481", b"mtex482", b"rtex015", b"rtex047", b"rtex085", b"rtex518"]),
    (8, &[b"ttex376", b"ttex386", b"ttex387", b"ttex388", b"ttex389", b"ttex390", b"ttex391", b"ttex392"]),
    (9, &[b"marble", b"rpal316", b"rpal317", b"rpal318", b"rpal319", b"rpal320",
          b"rtex010", b"rtex074", b"rtex095", b"rtex097", b"rtex122"]),
    (10, &[b"celtbrown", b"marbleseam", b"mtex510", b"rpal239", b"rpal281", b"rpal282", b"rpal314",
           b"rpal315", b"rtex123", b"rtex126", b"rtex129", b"rtex130", b"rtex131", b"rtex348",
           b"rtex466", b"rtex513", b"rtex514", b"rtex520", b"thronetex1"]),
    (1, &[b"rtex199"]),
    (2, &[b"rtex018"]),
    (3, &[b"rtex083", b"rtex467"]),
    (4, &[b"rtex105", b"eviltex", b"rtex386", b"rtex201"]),
    (5, &[b"rtex099", b"rtex054", b"rtex120", b"rtex121", b"rtex011", b"rtex012", b"rtex072", b"rtex104"]),
    (6, &[b"rtex073", b"rtex075", b"rtex094", b"rtex096", b"rtex102", b"rtex103", b"rtex100", b"rtex119", b"ttex247"]),
];

#[forbid(unsafe_code)]
fn first_prefix(name: &[u8], groups: &[PrefixGroup]) -> u32 {
    for &(value, prefixes) in groups {
        if prefixes.iter().any(|p| name.starts_with(p)) { return value; }
    }
    0
}

// texture_t names can fill all 16 bytes without a terminator. Fold ASCII
// once, stopping at a NUL for shorter C strings. All model prefixes also fit.
/// # Safety
/// A non-null name must be readable up to its first NUL or 16 bytes.
unsafe fn name_prefix(name: *const c_char) -> [u8; 16] {
    let mut bytes = [0; 16];
    if !name.is_null() {
        for (i, b) in bytes.iter_mut().enumerate() {
            // SAFETY: i < 16 and no earlier byte was a terminator.
            let c = unsafe { *name.add(i) as u8 };
            if c == 0 { break; }
            *b = c.to_ascii_lowercase();
        }
    }
    bytes
}

#[forbid(unsafe_code)]
fn surface_class(name: &[u8; 16]) -> i32 {
    if matches!(name[0], 0 | b'*') || name.starts_with(b"sky") { return 0; }
    first_prefix(name, SURFACES) as i32
}

/// # Safety
/// Non-null names must be readable through NUL or 16 bytes, whichever comes first.
#[no_mangle]
pub unsafe extern "C" fn TextEff_SurfaceClass(name: *const c_char) -> i32 {
    // SAFETY: The input meets the bounded texture-name contract.
    surface_class(&unsafe { name_prefix(name) })
}

/// # Safety
/// Non-null names must be readable through NUL or 16 bytes, whichever comes first.
#[no_mangle]
pub unsafe extern "C" fn TextEff_AnimSurfaceClass(name: *const c_char) -> i32 {
    // SAFETY: The input meets the bounded texture-name contract.
    anim_surface_class(unsafe { name_prefix(name) })
}

#[forbid(unsafe_code)]
fn anim_surface_class(mut base: [u8; 16]) -> i32 {
    if base[0] == b'+' {
        base[1] = match base[1] {
            b'0'..=b'9' => b'0',
            b'a'..=b'j' => b'a',
            other => other,
        };
    }
    surface_class(&base)
}

#[repr(C)]
pub struct SurfaceRule {
    shiny_group: i32,
    shiny_maps: [i32; 2],
    rusty_group: i32,
    overlay_maps: [i32; 3],
}

const fn surface(shiny_group: i32, shiny_maps: [i32; 2], rusty_group: i32, overlay_maps: [i32; 3]) -> SurfaceRule {
    SurfaceRule { shiny_group, shiny_maps, rusty_group, overlay_maps }
}

// Shiny pass (0x41a960) and overlay pass (0x41b0e0), classes 1..10.
const NONE: i32 = -1;
const SHINY: i32 = 0;
const SHINY2: i32 = 1;
const SHINY3: i32 = 2;
const RUST: i32 = 3;
const RUST2: i32 = 4;
const CRACK: i32 = 5;
const CRACK2: i32 = 6;
const CRACK3: i32 = 7;
const SCRATCH: i32 = 8;
const SCRATCH2: i32 = 9;
static SURFACE_RULES: [SurfaceRule; 10] = [
    surface(0, [SHINY, NONE], NONE, [NONE; 3]),
    surface(0, [SHINY, NONE], 0, [SCRATCH, NONE, NONE]),
    surface(0, [SHINY, NONE], 0, [SCRATCH2, NONE, NONE]),
    surface(1, [SHINY2, SHINY3], NONE, [NONE; 3]),
    surface(2, [SHINY2, SHINY3], 1, [RUST, RUST2, NONE]),
    surface(2, [SHINY2, SHINY3], 1, [RUST2, RUST, NONE]),
    surface(4, [SHINY3, SHINY2], NONE, [NONE; 3]),
    surface(3, [SHINY3, SHINY2], 2, [CRACK, CRACK2, NONE]),
    surface(3, [SHINY3, SHINY2], 2, [CRACK2, CRACK, NONE]),
    surface(4, [SHINY3, SHINY2], 2, [CRACK3, CRACK2, CRACK]),
];

#[no_mangle]
pub extern "C" fn TextEff_SurfaceRule(class: i32) -> *const SurfaceRule {
    if class <= 0 { return ptr::null(); }
    SURFACE_RULES.get((class - 1) as usize).map_or(ptr::null(), ptr::from_ref)
}

/// # Safety
/// For positive `n`, `maps` must name a readable array of `n` map indices.
#[no_mangle]
pub unsafe extern "C" fn TextEff_PickMap(maps: *const i32, n: i32, loaded: u32) -> i32 {
    if n <= 0 { return NONE; }
    // SAFETY: The caller supplies exactly this many readable entries.
    let maps = unsafe { slice::from_raw_parts(maps, n as usize) };
    pick_map(maps, loaded)
}

#[forbid(unsafe_code)]
fn pick_map(maps: &[i32], loaded: u32) -> i32 {
    for &map in maps {
        if (map as usize) < MAPS.len() && (loaded & (1 << map)) != 0 { return map; }
    }
    NONE
}

#[no_mangle]
pub extern "C" fn TextEff_ShinyAlpha(alpha: f32) -> f32 { alpha.max(0.1) }

#[no_mangle]
pub extern "C" fn TextEff_RustyScale(scale: f32) -> f32 { scale.max(0.1).min(16.0) }

// Model classifier (0x426b50). The gauntlet and spellbook take the weapon
// glow but not chrome. "cross" catches the crossbow in addition to its own
// weapon bit and "snow" catches the snow leopard.
const POWERUP: u32 = 0x0001;
const WEAPON: u32 = 0x0002;
const BONUS: u32 = 0x0004;
const MONSTER: u32 = 0x0008;
const TOXIC: u32 = 0x0010;
const SHINED: u32 = 0x0020;
const WATER: u32 = 0x0040;
const STATUE: u32 = 0x0080;
const ARCYELLOW: u32 = 0x0100;
const INTERIOR: u32 = 0x0200;
const PLAYERWPN: u32 = 0x0400;
const PUZZLE: u32 = 0x0800;
const HEALTH: u32 = 0x1000;
const BLUMANA: u32 = 0x2000;
const GRNMANA: u32 = 0x4000;
const REDMANA: u32 = 0x8000;

static MODELS: &[PrefixGroup] = &[
    (0, &[b"gauntlet", b"spllbook"]),
    (PLAYERWPN | ARCYELLOW, &[b"crossbow"]),
    (PLAYERWPN, &[b"v_assgr", b"scarabst", b"punchdgr", b"vorpal", b"axe", b"purifier", b"sickle",
                  b"ravenstf", b"warhamer", b"icestaff", b"meteor", b"sunstaff",
                  b"sucwp1.", b"sucwp2.", b"sucwp3.", b"sucwp4."]),
    (HEALTH, &[b"a_hboost", b"i_hboost"]),
    (BLUMANA, &[b"i_bmana"]),
    (GRNMANA, &[b"i_gmana"]),
    (REDMANA, &[b"i_btmana"]),
    (POWERUP, &[b"a_", b"i_"]),
    (WEAPON, &[b"w_"]),
    (MONSTER, &[b"archer", b"imp", b"necro"]),
    (TOXIC, &[b"spider", b"scorpion"]),
    (SHINED, &[b"gol", b"goa", b"g-head"]),
    (WATER, &[b"fish", b"hydra", b"medhead", b"medsnake", b"medusa"]),
    (STATUE, &[b"anglstat", b"athena", b"king", b"lion", b"mars", b"neptune", b"samurai"]),
    (ARCYELLOW, &[b"bellring", b"cross", b"gemlight"]),
    (INTERIOR, &[b"bench", b"burner", b"candle", b"castrch", b"cauldron", b"cflmtrch", b"chest1",
                 b"cube", b"fountain", b"lantern", b"pot", b"rflmtrch", b"snow"]),
    (PUZZLE, &[b"puzzle/"]),
];

/// # Safety
/// Non-null names must be readable through NUL or 16 bytes, whichever comes first.
#[no_mangle]
pub unsafe extern "C" fn TextEff_ModelChrome(name: *const c_char) -> u32 {
    // SAFETY: All model prefixes fit the bounded name contract.
    let bytes = unsafe { name_prefix(name) };
    match bytes.strip_prefix(b"models/") {
        Some(model) => first_prefix(model, MODELS),
        None => 0,
    }
}

#[repr(C)]
pub struct ChromeRule { bit: u32, group: i32, scale: i32, map2: i32, spin: f32 }

const fn chrome(bit: u32, group: i32, scale: i32, map2: i32, spin: f32) -> ChromeRule {
    ChromeRule { bit, group, scale, map2, spin }
}

// Pass 0x415a60 tests in scale order, not bit order. map2 prefers Shinymodel2.
static CHROME_RULES: [ChromeRule; 16] = [
    chrome(POWERUP,   0,  0, 0, 0.0),
    chrome(WEAPON,    1,  1, 0, 0.0),
    chrome(HEALTH,    2,  2, 1, 0.0),
    chrome(BLUMANA,   2,  3, 0, 0.0),
    chrome(GRNMANA,   2,  4, 1, 0.0),
    chrome(REDMANA,   2,  5, 0, 0.0),
    chrome(BONUS,     2,  6, 0, 0.0),
    chrome(MONSTER,   3,  7, 0, 0.0),
    chrome(TOXIC,     3,  8, 1, 0.1),
    chrome(SHINED,    3,  9, 0, 0.0),
    chrome(WATER,     3, 10, 1, 0.2),
    chrome(STATUE,    4, 11, 0, 0.0),
    chrome(ARCYELLOW, 4, 12, 0, 0.0),
    chrome(INTERIOR,  4, 13, 0, 0.0),
    chrome(PLAYERWPN, 5, 14, 0, 0.0),
    chrome(PUZZLE,    0, 15, 0, 0.0),
];

static SCALE_NAMES: [&CStr; 16] = [
    c"powerup", c"weapon", c"health", c"blumana", c"grnmana", c"redmana", c"bonus",
    c"monster", c"monstertoxic", c"monstershined", c"monsterwater",
    c"statue", c"arcyellow", c"interior", c"playerwpn", c"pazzles",
];

#[no_mangle]
pub extern "C" fn TextEff_ChromeRule(bits: u32) -> *const ChromeRule {
    CHROME_RULES.iter().find(|rule| bits & rule.bit != 0).map_or(ptr::null(), ptr::from_ref)
}

#[no_mangle]
pub extern "C" fn TextEff_ChromeScaleName(i: i32) -> *const c_char {
    SCALE_NAMES.get(i as usize).map_or(ptr::null(), |name| name.as_ptr())
}

/// # Safety
/// `out` must point to two writable floats.
#[no_mangle]
pub unsafe extern "C" fn TextEff_ChromeDrift(spin: f32, t: f64, out: *mut [f32; 2]) {
    let drift = if spin == 0.0 || t.is_nan() {
        [0.0; 2]
    } else {
        let angle = t * f64::from(spin);
        [((sin(angle) + 1.0) * 0.5) as f32, ((cos(angle) + 1.0) * 0.5) as f32]
    };
    // SAFETY: The caller provides space for both coordinates.
    unsafe { out.write(drift) };
}

type Vec3 = [f32; 3];

#[forbid(unsafe_code)]
fn dot(a: Vec3, b: Vec3) -> f32 { a[0] * b[0] + a[1] * b[1] + a[2] * b[2] }

#[forbid(unsafe_code)]
fn unit(v: Vec3) -> Vec3 {
    let len = sqrtf(dot(v, v));
    if len == 0.0 { v } else { v.map(|x| x / len) }
}

#[forbid(unsafe_code)]
fn reflection(view: Vec3, normal: Vec3) -> Vec3 {
    let v = unit(view);
    let d = dot(v, normal);
    core::array::from_fn(|i| 2.0 * d * normal[i] - 0.2 * v[i])
}

// Preserve the original single-precision addition and tie test for the
// plane normal (x87 FISTP, round-to-nearest-even; GLSL roundEven).
#[forbid(unsafe_code)]
fn round_even(x: f32) -> f32 {
    let r = floorf(x + 0.5);
    if r - x == 0.5 && r % 2.0 != 0.0 { r - 1.0 } else { r }
}

/// # Safety
/// Supply two readable three-float vectors and two writable output floats.
#[no_mangle]
pub unsafe extern "C" fn TextEff_ShinyUV(
    view: *const Vec3, normal: *const Vec3, f: f32, normalize: i32, scale: f32, out: *mut [f32; 2],
) {
    // SAFETY: Copy the complete inputs before writing a possibly overlapping output.
    let (view, n) = unsafe { (*view, *normal) };
    let uv = shiny_uv(view, n, f, normalize, scale);
    // SAFETY: The caller provides space for both coordinates.
    unsafe { out.write(uv) };
}

#[forbid(unsafe_code)]
fn shiny_uv(view: Vec3, n: Vec3, f: f32, normalize: i32, scale: f32) -> [f32; 2] {
    let mut r = reflection(view, n);
    if normalize != 0 { r = unit(r); }
    let a = n.map(|x| round_even(x).abs());
    [
        (dot(r, [n[1], n[2], n[0]]) * f + (1.0 - f)) * scale,
        ((1.0 - f) - dot(r, [a[2], a[0], a[1]]) * f) * scale,
    ]
}

/// # Safety
/// Supply three readable three-float vectors, two readable drift floats,
/// and two writable output floats.
#[no_mangle]
pub unsafe extern "C" fn TextEff_ChromeUV(
    eye: *const Vec3, pos: *const Vec3, normal: *const Vec3, scale: f32,
    drift: *const [f32; 2], out: *mut [f32; 2],
) {
    // SAFETY: Snapshot the vectors and drift before any overlapping write.
    let (eye, pos, normal, drift) = unsafe { (*eye, *pos, *normal, *drift) };
    let uv = chrome_uv(eye, pos, normal, scale, drift);
    // SAFETY: The caller provides space for both coordinates.
    unsafe { out.write(uv) };
}

#[forbid(unsafe_code)]
fn chrome_uv(eye: Vec3, pos: Vec3, normal: Vec3, scale: f32, drift: [f32; 2]) -> [f32; 2] {
    let view = core::array::from_fn(|i| eye[i] - pos[i]);
    let r = reflection(view, normal);
    [
        (r[1] + 1.0) * 0.5 * scale + drift[0],
        (0.5 - r[2] * 0.5) * scale + drift[1],
    ]
}
