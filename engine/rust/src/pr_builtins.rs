// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Server builtins. C owns the current image, target layout, host diagnostics,
//! renderer and message sinks. In particular, never call a trace, a link, a
//! printer or an aborting string lookup while a Rust frame is live.

use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::msg_io::{MSG_WriteByte, MSG_WriteChar, MSG_WriteCoord, MSG_WriteShort, MSG_WriteString};
use crate::sizebuf::SizeBufC;
use core::{array, ffi::c_char, ptr};

type Vec3 = [f32; 3];
type Text = *const c_char;

#[cfg(any(feature = "mathlib", feature = "world_trace"))]
use crate::mathlib::anglemod;
#[cfg(not(any(feature = "mathlib", feature = "world_trace")))]
extern "C" {
    fn anglemod(a: f32) -> f32;
}

extern "C" {
    fn sqrt(x: f64) -> f64;
    fn floor(x: f64) -> f64;
    fn ceil(x: f64) -> f64;
    fn strcmp(a: Text, b: Text) -> i32;
    fn sprintf(out: *mut c_char, fmt: Text, ...) -> i32;
    fn VM_TryString(handle: i32) -> Text;
}

#[no_mangle]
pub extern "C" fn VM_Roll(draw: i32, maximum: i32, fixed: f32) -> f32 {
    if fixed != 0.0 {
        ((f64::from(draw & 0x7fff) + 0.5) * (1.0 / 32768.0)) as f32
    } else {
        (f64::from(draw) * (1.0 / f64::from(maximum))) as f32
    }
}

#[no_mangle]
pub extern "C" fn VM_Round(f: f32, nearest: i32) -> f32 {
    let bias = if nearest != 0 { 0.5 } else { 0.1 };
    cvt_c_f64(if f > 0.0 { f as f64 + bias } else { f as f64 - bias }) as f32
}

#[no_mangle]
pub extern "C" fn VM_Fabs(f: f32) -> f32 {
    (f as f64).abs() as f32
}

#[no_mangle]
pub unsafe extern "C" fn VM_Floor(f: f32) -> f32 { floor(f.into()) as f32 }

#[no_mangle]
pub unsafe extern "C" fn VM_Ceil(f: f32) -> f32 { ceil(f.into()) as f32 }

mod vectors {
    #![forbid(unsafe_code)]
    use super::{cvt_c_f64, Vec3};
    use crate::orientation;

    pub(super) fn length([x, y, z]: Vec3, horizontal: bool) -> f64 {
        let [x, y, z] = [x, y, z].map(f64::from);
        let xy = x*x + y*y;
        super::root(if horizontal { xy } else { xy + z*z })
    }

    pub(super) fn normalize(v: Vec3) -> Vec3 {
        let len = length(v, false);
        if len == 0.0 { return [0.0; 3]; }
        let scale = 1.0 / len;
        v.map(|x| (f64::from(x) * scale) as f32)
    }

    // VM casts follow the target C ABI, including exceptional float values.
    fn whole(a: f64) -> f32 { cvt_c_f64(a) as f32 }

    pub(super) fn yaw([x, y, _]: Vec3) -> f32 {
        if x == 0.0 && y == 0.0 { 0.0 } else { orientation::degrees(y, x, whole) }
    }

    pub(super) fn angles(v: Vec3) -> Vec3 {
        orientation::angles(v, orientation::horizontal_root, whole)
    }

    pub(super) fn turn(current: f32, ideal: f32, speed: f32) -> (f32, f32) {
        let mut delta = ideal - current;
        if ideal > current {
            if delta >= 180.0 { delta -= 360.0; }
        } else if delta <= -180.0 {
            delta += 360.0;
        }
        let step = if delta > 0.0 {
            if delta > speed { speed } else { delta }
        } else if delta < -speed { -speed } else { delta };
        (current + step, delta)
    }

    pub(super) fn size(lo: Vec3, hi: Vec3) -> Option<Vec3> {
        if (0..3).any(|i| lo[i] > hi[i]) { return None; }
        Some(core::array::from_fn(|i| hi[i] - lo[i]))
    }
}

fn root(d: f64) -> f64 { unsafe { sqrt(d) } }

// The VM supplies aligned readable input slots and writable result slots.
// Copy inputs before writing: the game may pass an output as an input.

#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn VM_VLength(v: *const Vec3, horizontal: i32) -> f32 {
    vectors::length(unsafe { *v }, horizontal != 0) as f32
}

#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn VM_Normalize(v: *const Vec3, out: *mut Vec3) {
    let value = vectors::normalize(unsafe { *v });
    unsafe { *out = value };
}

#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn VM_Yaw(v: *const Vec3) -> f32 {
    vectors::yaw(unsafe { *v })
}

#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn VM_Angles(v: *const Vec3, out: *mut Vec3) {
    let value = vectors::angles(unsafe { *v });
    unsafe { *out = value };
}

#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn VM_Turn(angle: *mut f32, ideal: f32, speed: f32) -> f32 {
    let current = unsafe { anglemod(*angle) };
    if ideal == current { return 0.0; } // Do not quantize the stored angle.
    let (next, delta) = vectors::turn(current, ideal, speed);
    unsafe { *angle = anglemod(next) };
    delta // QC observes the unclamped difference, not the actual step.
}

#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn VM_SetBounds(
    low: *const Vec3, high: *const Vec3, mins: *mut Vec3, maxs: *mut Vec3, size: *mut Vec3,
) -> i32 {
    let (lo, hi) = unsafe { (*low, *high) };
    let Some(extent) = vectors::size(lo, hi) else { return 0 };
    unsafe {
        *mins = lo;
        *maxs = hi;
        *size = extent;
    }
    1
}

// Offsets are in bytes. Neither target's edict_t is copied here, and the
// stride includes the current image's trailing fields.
#[repr(C)]
pub struct Fields {
    free: usize, vars: usize, origin: usize, mins: usize, maxs: usize,
    solid: usize, chain: usize, damage: usize, team: usize,
}

#[repr(C)]
pub struct Edicts {
    fields: *const Fields,
    base: *mut u8,
    stride: i32,
    count: i32,
}

impl Edicts {
    unsafe fn at(&self, i: i32) -> *mut u8 {
        self.base.add((i * self.stride) as usize)
    }
}

unsafe fn field<T: Copy>(ed: *mut u8, offset: usize) -> T {
    ed.add(offset).cast::<T>().read_unaligned()
}

unsafe fn bounds(ed: *mut u8, f: &Fields) -> (Vec3, Vec3, Vec3) {
    (field(ed, f.origin), field(ed, f.mins), field(ed, f.maxs))
}

#[no_mangle]
pub unsafe extern "C" fn VM_FindRadius(
    edicts: &Edicts, point: *const Vec3, radius: f32, not_solid: i32,
) -> i32 {
    let f = &*edicts.fields;
    let mut chain = 0;
    let limit = radius * radius;
    'entities: for i in 1..edicts.count {
        let ed = edicts.at(i);
        if field::<i32>(ed, f.free) != 0 || field::<f32>(ed, f.solid) == not_solid as f32 {
            continue;
        }
        let (origin, lo, hi) = bounds(ed, f);
        let mut sum = 0.0;
        for j in 0..3 {
            // The box sum is float; the half and subtraction are double.
            let center = origin[j] as f64 + (lo[j] + hi[j]) as f64 * 0.5;
            let d = ((*point)[j] as f64 - center) as f32;
            sum += d * d;
            if sum > limit { continue 'entities; }
        }
        ed.add(f.chain).cast::<i32>().write_unaligned(chain);
        chain = i * edicts.stride;
    }
    chain
}

// Null name implements nextent. A bad string reports the handle separately
// so C can raise the original PR_GetString diagnostic after returning.
#[no_mangle]
pub unsafe extern "C" fn VM_FindEntity(
    edicts: &Edicts, start: i32, slot: i32, name: Text, bad: *mut i32,
) -> i32 {
    let f = &*edicts.fields;
    for i in start + 1..edicts.count {
        let ed = edicts.at(i);
        if field::<i32>(ed, f.free) != 0 { continue; }
        if !name.is_null() {
            let handle = ed.add(f.vars).cast::<i32>().offset(slot as isize).read_unaligned();
            let value = VM_TryString(handle);
            if value.is_null() {
                *bad = handle;
                return -1;
            }
            if strcmp(value, name) != 0 { continue; }
        }
        return i * edicts.stride;
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn VM_DropEnd(origin: *const Vec3, end: *mut Vec3) {
    *end = *origin;
    (*end)[2] -= 256.0;
}

#[no_mangle]
pub unsafe extern "C" fn VM_Land(
    fraction: f32, all_solid: i32, hit: *const Vec3, origin: *mut Vec3,
) -> i32 {
    if fraction == 1.0 || all_solid != 0 { return 0; }
    *origin = *hit;
    1
}

fn dot(a: Vec3, b: Vec3) -> f32 { a[0]*b[0] + a[1]*b[1] + a[2]*b[2] }

// Unlike QC normalize(), aim uses mathlib.h's float VectorNormalize.
fn direction(v: Vec3) -> Vec3 {
    let len = unsafe { sqrt(dot(v, v).into()) } as f32;
    if len == 0.0 { return v; }
    let scale = (1.0 / f64::from(len)) as f32;
    v.map(|x| x * scale)
}

#[repr(C)]
pub struct Aim {
    start: Vec3, end: Vec3, straight: Vec3,
    shooter: *mut u8, shot: *const Vec3,
    damage: f32, best_score: f32, score: f32,
    center: i32, candidate: i32, best: i32,
}

#[no_mangle]
pub unsafe extern "C" fn VM_StartAim(
    state: *mut Aim, fields: &Fields, shooter: *mut u8, parm: *const Vec3,
    forward: *const Vec3, quake: i32, h2_targets: i32, damage_yes: i32,
) {
    let shot = if quake != 0 { shooter.add(fields.origin).cast::<Vec3>() } else { parm };
    let center = quake == 0 || h2_targets != 0;
    let mut start = *shot;
    start[2] += 20.0;
    *state = Aim {
        start, end: array::from_fn(|i| start[i] + 2048.0 * (*forward)[i]), straight: *forward,
        shooter, shot, damage: if center { damage_yes as f32 } else { 2.0 },
        best_score: 0.0, score: 0.0, center: center as i32, candidate: 0, best: 0,
    };
}

// A nonzero return requests one SV_Move with hull zero. Never hold an edict
// reference across it. A hit on the straight trace wins without a scan.
#[no_mangle]
pub unsafe extern "C" fn VM_ResumeAim(
    a: &mut Aim, edicts: &Edicts, hit: *mut u8, teamplay: i32, threshold: f32,
    forward: *const Vec3, result: *mut Vec3,
) -> i32 {
    let f = &*edicts.fields;
    let team: f32 = field(a.shooter, f.team);
    if a.candidate == 0 {
        if !hit.is_null() && field::<f32>(hit, f.damage) == a.damage
            && (teamplay == 0 || team <= 0.0 || team != field::<f32>(hit, f.team)) {
            *result = *forward;
            return 0;
        }
        a.best_score = threshold;
    } else if hit == edicts.at(a.candidate) {
        a.best = a.candidate;
        a.best_score = a.score;
    }
    for i in a.candidate + 1..edicts.count {
        let ed = edicts.at(i);
        if field::<f32>(ed, f.damage) != a.damage || ed == a.shooter
            || (teamplay != 0 && team > 0.0 && team == field::<f32>(ed, f.team)) {
            continue;
        }
        let (org, lo, hi) = bounds(ed, f);
        let end: Vec3 = array::from_fn(|j| (org[j] as f64 + 0.5 * (lo[j]+hi[j]) as f64) as f32);
        let dir = direction(array::from_fn(|j| end[j] - a.start[j]));
        let score = dot(dir, *forward);
        if score < a.best_score { continue; }
        a.candidate = i;
        a.end = end;
        a.score = score;
        return 1;
    }
    *result = if a.best == 0 {
        a.straight
    } else {
        let (mut org, _, hi) = bounds(edicts.at(a.best), f);
        if a.center != 0 { org[2] = (org[2] as f64 + 0.5 * hi[2] as f64) as f32; }
        let dir = array::from_fn(|i| org[i] - (*a.shot)[i]);
        let dist = dot(dir, *forward);
        direction([(*forward)[0] * dist, (*forward)[1] * dist, dir[2]])
    };
    0
}

// A returned slot either already holds the name or is the first empty slot;
// limit indicates a full table. Never search beyond a hole.
#[no_mangle]
pub unsafe extern "C" fn VM_CacheSlot(table: *const Text, limit: i32, name: Text) -> i32 {
    for i in 0..limit {
        let value = *table.add(i as usize);
        if value.is_null() || strcmp(value, name) == 0 { return i; }
    }
    limit
}

#[no_mangle]
pub unsafe extern "C" fn VM_Cached(table: *const Text, limit: i32, name: Text) -> i32 {
    let i = VM_CacheSlot(table, limit, name);
    (i < limit && !(*table.add(i as usize)).is_null()) as i32
}

#[no_mangle]
pub unsafe extern "C" fn VM_UseQuakeSound(
    table: *const Text, limit: i32, plain: Text, quake: Text, quake_side: i32,
) -> i32 {
    if quake_side != 0 {
        (VM_Cached(table, limit, quake) != 0 || VM_Cached(table, limit, plain) == 0) as i32
    } else {
        (VM_Cached(table, limit, plain) == 0 && VM_Cached(table, limit, quake) != 0) as i32
    }
}

#[no_mangle]
pub extern "C" fn VM_CanPrecache(number: i32, retail: i32, quake: i32, oem: i32) -> i32 {
    (retail != 0 || (number == 2 && quake != 0) || (number == 3 && oem != 0)) as i32
}

#[no_mangle]
pub unsafe extern "C" fn VM_PrecacheSlot(
    table: *const Text, limit: i32, name: Text, loading: i32, ignore: i32, campaign: i32,
) -> i32 {
    if loading == 0 && ignore == 0 { return -1; }
    if *name <= b' ' as c_char { return -2; }
    let index = VM_CacheSlot(table, limit, name);
    if index == limit { return if campaign != 0 { -4 } else { -3 }; }
    if (*table.add(index as usize)).is_null() { index } else { -5 }
}

#[no_mangle]
pub extern "C" fn VM_SoundVolume(volume: f32) -> i32 { cvt_c(volume * 255.0) }

#[no_mangle]
pub extern "C" fn VM_SoundAttenuation(attenuation: f32) -> i32 { cvt_c(attenuation * 64.0) }

#[no_mangle]
pub extern "C" fn VM_ValidChannel(channel: i32) -> i32 { (0..=7).contains(&channel) as i32 }

#[no_mangle]
pub unsafe extern "C" fn VM_CvarName(name: Text, quake: i32) -> Text {
    if quake != 0 && strcmp(name, c"registered".as_ptr()) == 0 {
        ptr::null()
    } else if strcmp(name, c"pr_monstermovement".as_ptr()) == 0
        || strcmp(name, c"pr_flymovement".as_ptr()) == 0 {
        c"jsp_monstermovement".as_ptr()
    } else {
        name
    }
}

#[no_mangle]
pub extern "C" fn VM_ClientIndex(n: i32, count: i32) -> i32 {
    if n >= 1 && n <= count { n - 1 } else { -1 }
}

#[no_mangle]
pub extern "C" fn VM_Protocol(index: i32, printcmds: i32, protocol: i32) -> f32 {
    if index >= 0 && printcmds == 0 { 0.0 } else { protocol as f32 }
}

#[no_mangle]
pub extern "C" fn VM_SuppressPrint(spartan: i32, level: i32, high: i32) -> i32 {
    (spartan != 0 && level < high) as i32
}

// The HW server broadcasts literal names to connected clients that have not
// received the player table yet. Indexed strings use a one-based short even
// for these clients; the player table instead uses a zero-based byte.
#[no_mangle]
pub unsafe extern "C" fn VM_PrintRecord(buf: *mut SizeBufC, style: i32, index: i32, name: Text) {
    if name.is_null() {
        MSG_WriteByte(buf, 68); // svc_indexed_print
        MSG_WriteByte(buf, style);
        MSG_WriteShort(buf, index);
    } else {
        MSG_WriteByte(buf, 70); // svc_name_print
        MSG_WriteByte(buf, style);
        MSG_WriteByte(buf, index - 1);
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_BroadcastPrint(
    buf: *mut SizeBufC, style: i32, index: i32, name: Text, level: i32, state: i32, spawned: i32,
) {
    if style < level || state == 0 { return; }
    if state != spawned && !name.is_null() {
        MSG_WriteByte(buf, 8); // svc_print
        MSG_WriteByte(buf, style);
        MSG_WriteString(buf, name);
    } else {
        VM_PrintRecord(buf, style, index, name);
    }
}

// Use individual MSG writes, not a single reservation: an overflow resets
// only at the field that crosses the limit, preserving the original suffix.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteText(buf: *mut SizeBufC, opcode: i32, text: Text) {
    MSG_WriteByte(buf, opcode);
    MSG_WriteString(buf, text);
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteLightStyle(buf: *mut SizeBufC, style: i32, text: Text) {
    MSG_WriteChar(buf, 12); // svc_lightstyle
    MSG_WriteChar(buf, style);
    MSG_WriteString(buf, text);
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteAmbient(
    buf: *mut SizeBufC, position: *const Vec3, sound: i32, narrow: i32, volume: f32, attenuation: f32,
) {
    MSG_WriteByte(buf, 29); // svc_spawnstaticsound
    for xyz in *position { MSG_WriteCoord(buf, xyz); }
    if narrow != 0 { MSG_WriteByte(buf, sound); } else { MSG_WriteShort(buf, sound); }
    MSG_WriteByte(buf, VM_SoundVolume(volume));
    MSG_WriteByte(buf, VM_SoundAttenuation(attenuation));
}

// Append only the current argument: a truncated output must not look up a
// later (possibly invalid) QC string. The C owner performs localization.
#[no_mangle]
pub unsafe extern "C" fn VM_AppendString(
    out: *mut c_char, capacity: usize, mut used: usize, mut src: Text,
) -> usize {
    while used + 1 < capacity && *src != 0 {
        *out.add(used) = *src;
        src = src.add(1);
        used += 1;
    }
    *out.add(used) = 0;
    if *src == 0 { used } else { capacity }
}

// Return one complete printer action at a time to retain host call order.
// Positive: literal byte count. Zero: rest of string. -1: percent. -2: value.
#[no_mangle]
pub unsafe extern "C" fn VM_PrintToken(cursor: *mut Text, substituted: *mut i32) -> i32 {
    let start = *cursor;
    let mut p = start;
    while *p != 0 && *p != b'%' as c_char { p = p.add(1); }
    if *p == 0 { return 0; }
    if p != start {
        *cursor = p;
        return p.offset_from(start) as i32;
    }
    let next = *p.add(1);
    if next == b's' as c_char && *substituted == 0 {
        *cursor = p.add(2);
        *substituted = 1;
        -2
    } else {
        *cursor = p.add(if next == b'%' as c_char { 2 } else { 1 });
        -1
    }
}

// Use the engine's libc conversion, including its locale and tie rounding.
// The largest fixed-point f32 vector fits in the smaller (256 byte) buffer.
#[no_mangle]
pub unsafe extern "C" fn VM_FormatFloat(out: *mut c_char, f: f32) {
    let n = cvt_c(f);
    if f == n as f32 { sprintf(out, c"%d".as_ptr(), n); }
    else { sprintf(out, c"%5.1f".as_ptr(), f as f64); }
}

#[no_mangle]
pub unsafe extern "C" fn VM_FormatVector(out: *mut c_char, v: *const Vec3) {
    let [x, y, z] = (*v).map(f64::from);
    sprintf(out, c"'%5.1f %5.1f %5.1f'".as_ptr(), x, y, z);
}

#[no_mangle]
pub unsafe extern "C" fn VM_StyleValue(styles: *const i32, limit: i32, style: f32, scale: i32) -> f32 {
    if style >= 0.0 && style < limit as f32 {
        (*styles.add(style as usize) / scale) as f32
    } else { 0.0 }
}

#[no_mangle]
pub unsafe extern "C" fn VM_StaticStyle(style: f32, limit: i32, level: f32, out: *mut i32) -> i32 {
    if !(style >= 0.0 && style < limit as f32) { return -1; }
    *out = cvt_c(level).clamp(0, 25);
    style as i32
}

// Abstract effect bits come from the renderer of this target. The QC
// controller's spawnflags, by contrast, are part of the mod contract.
#[repr(C)]
pub struct Effects {
    spin: i32, float: i32, glow: i32, light: i32, no_dlight: i32, envmap: i32, skins: i32,
}

#[repr(C)]
pub struct Override {
    extra: i32, shared: i32, self_orb: i32, self_light: i32,
    flags: i32, trail: i32, reupload: i32, share_glow: i32,
}

#[no_mangle]
pub unsafe extern "C" fn VM_ModelEffects(
    e: &Effects, spawn: i32, extra: i32, original: i32, requested: i32, out: *mut Override,
) {
    let mut bits = extra;
    for (flag, effect) in [(1,e.spin), (2,e.float), (4,e.glow), (8,e.light),
                           (64,e.no_dlight), (128,e.envmap)] {
        if spawn & flag != 0 { bits |= effect; }
    }
    let self_only = spawn & 16 != 0;
    let mut shared = bits & (e.spin | e.float);
    if !self_only { shared |= bits & (e.glow | e.light | e.no_dlight | e.envmap); }
    const TRAILS: i32 = 0x01ff_ffff;
    let flags = original | (requested & TRAILS);
    *out = Override {
        extra: bits, shared,
        self_orb: (self_only && spawn & 4 != 0) as i32,
        self_light: (self_only && spawn & 8 != 0) as i32,
        flags, trail: (flags & !TRAILS) | (requested & TRAILS),
        reupload: ((flags ^ original) & e.skins != 0) as i32,
        share_glow: (shared & (e.glow | e.light) != 0) as i32,
    };
}

#[no_mangle]
pub unsafe extern "C" fn VM_GlowColor(color: *const Vec3, alpha: f32, rgb: *mut Vec3) -> f32 {
    let v = *color;
    if v.iter().any(|&x| x > 1.0) { *rgb = v.map(|x| x / 255.0); }
    else if v != [0.0; 3] { *rgb = v; }
    if alpha == 0.0 { 0.75 } else { alpha }
}
