// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Server builtins. C owns the current image, target layout, host diagnostics,
//! renderer and message sinks. In particular, never call a trace, a link, a
//! printer or an aborting string lookup while a Rust frame is live.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::msg_io::{MSG_WriteByte, MSG_WriteChar, MSG_WriteCoord, MSG_WriteShort, MSG_WriteString};
use crate::sizebuf::SizeBufC;
use crate::world_consts::SOLID_NOT;
use core::{ffi::{c_char, CStr}, ptr};

use crate::{Text, Vec3};
use crate::libc_ffi::{sprintf, strcmp, VM_TryString};

#[cfg(any(feature = "mathlib", feature = "world_trace"))]
use crate::mathlib::anglemod;
#[cfg(not(any(feature = "mathlib", feature = "world_trace")))]
use crate::libc_ffi::anglemod;

/// # Safety
/// Run on the VM thread, serialized with changes to the random policy.
#[no_mangle]
pub unsafe extern "C" fn VM_Roll(draw: i32, maximum: i32) -> f32 {
    // SAFETY: the VM thread owns the live cvar or the replay's equivalent.
    if unsafe { crate::cvar::game::sv_gameplayfix_random.value } != 0.0 {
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

/// # Safety
/// No caller restrictions beyond the C scalar ABI.
#[no_mangle]
pub unsafe extern "C" fn VM_Floor(f: f32) -> f32 {
    // SAFETY: libm floor accepts every double, including exceptional values.
    let value = crate::libm_math::floor(f.into());
    value as f32
}

/// # Safety
/// No caller restrictions beyond the C scalar ABI.
#[no_mangle]
pub unsafe extern "C" fn VM_Ceil(f: f32) -> f32 {
    // SAFETY: libm ceil accepts every double, including exceptional values.
    let value = crate::libm_math::ceil(f.into());
    value as f32
}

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

fn root(d: f64) -> f64 {
    // SAFETY: libm sqrt has no pointer arguments or preconditions on d.
    crate::libm_math::sqrt(d)
}

/// # Safety
/// `v` is a readable, aligned three-float VM slot.
#[no_mangle]
pub unsafe extern "C" fn VM_VLength(v: *const Vec3, horizontal: i32) -> f32 {
    // SAFETY: Copy the complete VM input slot by value.
    vectors::length(unsafe { *v }, horizontal != 0) as f32
}

/// # Safety
/// `v` is a readable vector. `out` is a writable vector and may overlap `v`.
#[no_mangle]
pub unsafe extern "C" fn VM_Normalize(v: *const Vec3, out: *mut Vec3) {
    // SAFETY: Read the full vector before the potentially aliased output store.
    let value = vectors::normalize(unsafe { *v });
    // SAFETY: The return slot holds three floats.
    unsafe { *out = value };
}

/// # Safety
/// `v` is a readable, aligned three-float VM slot.
#[no_mangle]
pub unsafe extern "C" fn VM_Yaw(v: *const Vec3) -> f32 {
    // SAFETY: The VM supplies the complete input vector.
    vectors::yaw(unsafe { *v })
}

/// # Safety
/// `v` is a readable vector. `out` is a writable vector and may overlap `v`.
#[no_mangle]
pub unsafe extern "C" fn VM_Angles(v: *const Vec3, out: *mut Vec3) {
    // SAFETY: Snapshot the input before updating the return slot.
    let value = vectors::angles(unsafe { *v });
    // SAFETY: The VM supplies space for all three angles.
    unsafe { *out = value };
}

/// # Safety
/// `angle` is an initialized, writable entity angle word.
#[no_mangle]
pub unsafe extern "C" fn VM_Turn(angle: *mut f32, ideal: f32, speed: f32) -> f32 {
    // SAFETY: The word is readable and anglemod consumes only its scalar value.
    let current = unsafe { anglemod(*angle) };
    if ideal == current { return 0.0; } // Do not quantize the stored angle.
    let (next, delta) = vectors::turn(current, ideal, speed);
    // SAFETY: The same word remains writable; anglemod cannot reenter the VM.
    unsafe { *angle = anglemod(next) };
    delta // QC observes the unclamped difference, not the actual step.
}

/// # Safety
/// `low` and `high` are readable vectors. The other three vectors are
/// writable and may overlap the inputs; stores occur in argument order.
#[no_mangle]
pub unsafe extern "C" fn VM_SetBounds(
    low: *const Vec3, high: *const Vec3, mins: *mut Vec3, maxs: *mut Vec3, size: *mut Vec3,
) -> i32 {
    // SAFETY: Both bounds are readable before any destination changes.
    let (lo, hi) = unsafe { (*low, *high) };
    let Some(extent) = vectors::size(lo, hi) else { return 0 };
    // SAFETY: The validated bounds fit the three writable entity vectors.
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
    fn at(&self, i: i32) -> *mut u8 {
        self.base.wrapping_add((i * self.stride) as usize)
    }
}

/// # Safety
/// `offset` selects a readable, initialized `T` within `ed`'s allocation.
unsafe fn field<T: Copy>(ed: *mut u8, offset: usize) -> T {
    let slot = ed.wrapping_add(offset).cast::<T>();
    // SAFETY: The caller selects a field matching T; its alignment can vary.
    unsafe { slot.read_unaligned() }
}

/// # Safety
/// `f` gives the three readable vector offsets for this edict layout.
unsafe fn bounds(ed: *mut u8, f: &Fields) -> (Vec3, Vec3, Vec3) {
    // SAFETY: All three fields are complete vectors in the same live edict.
    let origin = unsafe { field(ed, f.origin) };
    // SAFETY: The bounds use this edict's layout too; copy, never borrow.
    let (lo, hi) = unsafe { (field(ed, f.mins), field(ed, f.maxs)) };
    (origin, lo, hi)
}

/// # Safety
/// `edicts` describes `count` live slots with byte offsets fitting `i32`
/// and valid `Fields` offsets. Free flags, occupied solids and solid bounds
/// are readable; solid chain words are writable. `point` is a readable vector.
#[no_mangle]
pub unsafe extern "C" fn VM_FindRadius(edicts: &Edicts, point: *const Vec3, radius: f32) -> i32 {
    // SAFETY: The host pins its layout separately from the mutable edict arena.
    let f = unsafe { &*edicts.fields };
    let mut chain = 0;
    let limit = radius * radius;
    for i in 1..edicts.count {
        let ed = edicts.at(i);
        // SAFETY: This slot is in range; only occupied slots need a solid field.
        if unsafe { field::<i32>(ed, f.free) } != 0
            || unsafe { field::<f32>(ed, f.solid) } == SOLID_NOT {
            continue;
        }
        // SAFETY: The point and this solid's bounds are initialized. Do not
        // borrow the arena across the chain store, even if the point aliases it.
        let (point, box_bounds) = unsafe { (*point, bounds(ed, f)) };
        if !aim::in_radius(point, box_bounds, limit) { continue; }
        // SAFETY: The selected chain word belongs to this writable slot.
        unsafe { ed.add(f.chain).cast::<i32>().write_unaligned(chain) };
        chain = i * edicts.stride;
    }
    chain
}

// Null name implements nextent. A bad string reports the handle separately
// so C can raise the original PR_GetString diagnostic after returning.
/// # Safety
/// `edicts` describes the current arena and its separate layout; the search
/// from `start + 1` visits only allocated slots with readable free flags.
/// For a non-null, terminated `name`, `slot` selects a string handle in each
/// occupied edict, `bad` is writable and the active string table stays live.
#[no_mangle]
pub unsafe extern "C" fn VM_FindEntity(
    edicts: &Edicts, start: i32, slot: i32, name: Text, bad: *mut i32,
) -> i32 {
    // SAFETY: Layout metadata is immutable for the duration of the search.
    let f = unsafe { &*edicts.fields };
    for i in start + 1..edicts.count {
        let ed = edicts.at(i);
        // SAFETY: Each slot in this range has the host's free flag.
        if unsafe { field::<i32>(ed, f.free) } != 0 { continue; }
        if !name.is_null() {
            // SAFETY: The named form supplies a field offset in four-byte words.
            let handle = unsafe { ed.add(f.vars).cast::<i32>().offset(slot as isize).read_unaligned() };
            // SAFETY: VM_TryString only queries the current table. Unlike
            // PR_GetString it returns null instead of raising a host error.
            let value = unsafe { VM_TryString(handle) };
            if value.is_null() {
                // SAFETY: Only the named search needs the bad-handle output.
                unsafe { *bad = handle; }
                return -1;
            }
            // SAFETY: Both strings are terminated and live through comparison.
            if unsafe { strcmp(value, name) } != 0 { continue; }
        }
        return i * edicts.stride;
    }
    0
}

/// # Safety
/// `origin` is a readable vector and `end` a writable, possibly aliased vector.
#[no_mangle]
pub unsafe extern "C" fn VM_DropEnd(origin: *const Vec3, end: *mut Vec3) {
    // SAFETY: Read the source before writing the endpoint.
    let mut point = unsafe { *origin };
    point[2] -= 256.0;
    // SAFETY: The destination holds the complete endpoint.
    unsafe { *end = point };
}

/// # Safety
/// On a successful trace, `hit` is readable and `origin` writable for one
/// vector. The slots may coincide.
#[no_mangle]
pub unsafe extern "C" fn VM_Land(
    fraction: f32, all_solid: i32, hit: *const Vec3, origin: *mut Vec3,
) -> i32 {
    if fraction == 1.0 || all_solid != 0 { return 0; }
    // SAFETY: Only a successful trace supplies a hit; copy it before storing.
    unsafe { *origin = *hit };
    1
}

mod aim {
    #![forbid(unsafe_code)]
    use super::{root, Aim, Vec3};
    use core::array;

    fn dot(a: Vec3, b: Vec3) -> f32 { a[0]*b[0] + a[1]*b[1] + a[2]*b[2] }

    // Unlike QC normalize(), aim uses mathlib.h's float VectorNormalize.
    fn direction(v: Vec3) -> Vec3 {
        let len = root(dot(v, v).into()) as f32;
        if len == 0.0 { return v; }
        let scale = (1.0 / f64::from(len)) as f32;
        v.map(|x| x * scale)
    }

    // The box sum is float; the half and subtraction are double.
    fn center(origin: f32, lo: f32, hi: f32) -> f64 {
        origin as f64 + (lo + hi) as f64 * 0.5
    }

    pub(super) fn in_radius(point: Vec3, (org, lo, hi): (Vec3, Vec3, Vec3), limit: f32) -> bool {
        let mut sum = 0.0;
        for j in 0..3 {
            let d = (point[j] as f64 - center(org[j], lo[j], hi[j])) as f32;
            sum += d * d;
            if sum > limit { return false; }
        }
        true
    }

    pub(super) fn straight(mut start: Vec3, forward: Vec3) -> (Vec3, Vec3) {
        start[2] += 20.0;
        (start, array::from_fn(|i| start[i] + 2048.0 * forward[i]))
    }

    pub(super) fn candidate(
        a: &mut Aim, i: i32, (org, lo, hi): (Vec3, Vec3, Vec3), forward: Vec3,
    ) -> bool {
        let end: Vec3 = array::from_fn(|j| center(org[j], lo[j], hi[j]) as f32);
        let dir = direction(array::from_fn(|j| end[j] - a.start[j]));
        let score = dot(dir, forward);
        if score < a.best_score { return false; }
        a.candidate = i;
        a.end = end;
        a.score = score;
        true
    }

    pub(super) fn finish(a: &Aim, mut org: Vec3, hi: Vec3, shot: Vec3, forward: Vec3) -> Vec3 {
        if a.center != 0 { org[2] = (org[2] as f64 + 0.5 * hi[2] as f64) as f32; }
        let dir = array::from_fn(|i| org[i] - shot[i]);
        let dist = dot(dir, forward);
        direction([forward[0] * dist, forward[1] * dist, dir[2]])
    }
}

#[repr(C)]
pub struct Aim {
    start: Vec3, end: Vec3, straight: Vec3,
    shooter: *mut u8, shot: *const Vec3,
    damage: f32, best_score: f32, score: f32,
    center: i32, candidate: i32, best: i32,
}

/// # Safety
/// `state` is writable for one Aim; `forward` is a readable vector. The host
/// keeps `shooter` and the shot vector (its origin in Quake, otherwise `parm`)
/// live and readable through all resumptions. Neither aliases `state`.
#[no_mangle]
pub unsafe extern "C" fn VM_StartAim(
    state: *mut Aim, fields: &Fields, shooter: *mut u8, parm: *const Vec3,
    forward: *const Vec3, quake: i32, h2_targets: i32, damage_yes: i32,
) {
    let shot = if quake != 0 { shooter.wrapping_add(fields.origin).cast::<Vec3>().cast_const() } else { parm };
    let center = quake == 0 || h2_targets != 0;
    // SAFETY: Both inputs are complete vectors; only the chosen shot is read.
    let (origin, straight) = unsafe { (*shot, *forward) };
    let (start, end) = aim::straight(origin, straight);
    let initial = Aim {
        start, end, straight,
        shooter, shot, damage: if center { damage_yes as f32 } else { 2.0 },
        best_score: 0.0, score: 0.0, center: center as i32, candidate: 0, best: 0,
    };
    // SAFETY: Initialize the host's state without borrowing it across SV_Move.
    unsafe { state.write(initial) };
}

// A nonzero return requests one SV_Move with hull zero. Never hold an edict
// reference across it. A hit on the straight trace wins without a scan.
/// # Safety
/// `a` is the exclusive continuation from VM_StartAim, disjoint from all
/// inputs and outputs. `edicts` describes the current readable arena and
/// layout, including saved candidates, the shooter and any non-null hit.
/// `forward` and the saved shot are readable; `result` is a writable vector.
#[no_mangle]
pub unsafe extern "C" fn VM_ResumeAim(
    a: &mut Aim, edicts: &Edicts, hit: *mut u8, teamplay: i32, threshold: f32,
    forward: *const Vec3, result: *mut Vec3,
) -> i32 {
    // SAFETY: The caller refreshes the separate layout and arena after each trace.
    let f = unsafe { &*edicts.fields };
    // SAFETY: The saved shooter still occupies a live edict in this arena.
    let team: f32 = unsafe { field(a.shooter, f.team) };
    if a.candidate == 0 {
        // SAFETY: The trace returns null or an edict with damage and team fields.
        if !hit.is_null() && unsafe { field::<f32>(hit, f.damage) } == a.damage
            && (teamplay == 0 || team <= 0.0 || team != unsafe { field::<f32>(hit, f.team) }) {
            // SAFETY: The straight trace won; copy forward before storing.
            unsafe { *result = *forward };
            return 0;
        }
        a.best_score = threshold;
    } else if hit == edicts.at(a.candidate) {
        a.best = a.candidate;
        a.best_score = a.score;
    }
    for i in a.candidate + 1..edicts.count {
        let ed = edicts.at(i);
        // SAFETY: The scan stays within the current count and uses its field layout.
        if unsafe { field::<f32>(ed, f.damage) } != a.damage || ed == a.shooter
            || (teamplay != 0 && team > 0.0 && team == unsafe { field::<f32>(ed, f.team) }) {
            continue;
        }
        // SAFETY: Read just this candidate's bounds and the current direction.
        let (box_bounds, forward) = unsafe { (bounds(ed, f), *forward) };
        if aim::candidate(a, i, box_bounds, forward) { return 1; }
    }
    let direction = if a.best == 0 {
        a.straight
    } else {
        let best = edicts.at(a.best);
        // SAFETY: The winning slot is still live. Re-read the shot, not a
        // stale copy from before a trace, and borrow no host data afterwards.
        let (org, hi) = unsafe { (field(best, f.origin), field(best, f.maxs)) };
        // SAFETY: Both saved and current vectors remain readable on resume.
        let (shot, forward) = unsafe { (*a.shot, *forward) };
        aim::finish(a, org, hi, shot, forward)
    };
    // SAFETY: All potentially overlapping input reads precede this result store.
    unsafe { *result = direction };
    0
}

/// # Safety
/// The host supplies `limit` slots readable through the first hole and
/// terminated strings for the query and each occupied slot.
unsafe fn cache_slot(table: *const Text, limit: i32, name: Text) -> (i32, bool) {
    for i in 0..limit {
        // SAFETY: The scan stops at the first hole and at the table limit.
        let value = unsafe { *table.add(i as usize) };
        if value.is_null() { return (i, false); }
        // SAFETY: Both the query and this occupied slot are terminated.
        if unsafe { strcmp(value, name) } == 0 { return (i, true); }
    }
    (limit, false)
}

/// Return a match or the first empty slot; `limit` indicates a full table.
///
/// # Safety
/// `table` is readable up to `limit` or the first hole. `name` and all
/// scanned non-null entries are terminated strings.
#[no_mangle]
pub unsafe extern "C" fn VM_CacheSlot(table: *const Text, limit: i32, name: Text) -> i32 {
    // SAFETY: Forward the host's bounded cache and string contract unchanged.
    let (slot, _) = unsafe { cache_slot(table, limit, name) };
    slot
}

/// # Safety
/// The cache and query have the same contract as VM_CacheSlot.
#[no_mangle]
pub unsafe extern "C" fn VM_Cached(table: *const Text, limit: i32, name: Text) -> i32 {
    // SAFETY: Scan only the supplied table prefix and terminated query.
    let (_, found) = unsafe { cache_slot(table, limit, name) };
    found as i32
}

/// # Safety
/// The cache meets VM_CacheSlot's contract for both `plain` and `quake`.
#[no_mangle]
pub unsafe extern "C" fn VM_UseQuakeSound(
    table: *const Text, limit: i32, plain: Text, quake: Text, quake_side: i32,
) -> i32 {
    // SAFETY: Both names below are live queries against the same bounded cache.
    let cached = |name| unsafe { cache_slot(table, limit, name) }.1;
    if quake_side != 0 {
        (cached(quake) || !cached(plain)) as i32
    } else {
        (!cached(plain) && cached(quake)) as i32
    }
}

#[no_mangle]
pub extern "C" fn VM_CanPrecache(number: i32, retail: i32, quake: i32, oem: i32) -> i32 {
    (retail != 0 || (number == 2 && quake != 0) || (number == 3 && oem != 0)) as i32
}

/// # Safety
/// When precaching is allowed `name` is a terminated string and the table
/// meets VM_CacheSlot's contract.
#[no_mangle]
pub unsafe extern "C" fn VM_PrecacheSlot(
    table: *const Text, limit: i32, name: Text, loading: i32, ignore: i32, campaign: i32,
) -> i32 {
    if loading == 0 && ignore == 0 { return -1; }
    // SAFETY: An allowed request has at least the name's first byte.
    if unsafe { *name } <= b' ' as c_char { return -2; }
    // SAFETY: Only valid names reach the bounded host table scan.
    let (index, found) = unsafe { cache_slot(table, limit, name) };
    if index == limit { return if campaign != 0 { -4 } else { -3 }; }
    if found { -5 } else { index }
}

#[no_mangle]
pub extern "C" fn VM_SoundVolume(volume: f32) -> i32 { cvt_c(volume * 255.0) }

#[no_mangle]
pub extern "C" fn VM_SoundAttenuation(attenuation: f32) -> i32 { cvt_c(attenuation * 64.0) }

#[no_mangle]
pub extern "C" fn VM_ValidChannel(channel: i32) -> i32 { (0..=7).contains(&channel) as i32 }

/// # Safety
/// `name` is a terminated string. It must stay live while the caller uses
/// the result, which may be the same pointer.
#[no_mangle]
pub unsafe extern "C" fn VM_CvarName(name: Text, quake: i32) -> Text {
    // SAFETY: Compare the live input to terminated static names only.
    let matches = |other: &CStr| unsafe { strcmp(name, other.as_ptr()) == 0 };
    if quake != 0 && matches(c"registered") {
        ptr::null()
    } else if matches(c"pr_monstermovement") || matches(c"pr_flymovement") {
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
/// # Safety
/// `buf` and its backing store are a writable MSG destination for each field,
/// including any allowed overflow resets. `name` is only a presence flag.
#[no_mangle]
pub unsafe extern "C" fn VM_PrintRecord(buf: *mut SizeBufC, style: i32, index: i32, name: Text) {
    if name.is_null() {
        // SAFETY: Write the indexed form field by field to the live sink.
        unsafe {
            MSG_WriteByte(buf, crate::svc_ops::HW_SVC_INDEXED_PRINT);
            MSG_WriteByte(buf, style);
            MSG_WriteShort(buf, index);
        }
    } else {
        // SAFETY: The name form uses a one-byte player index, not a short.
        unsafe {
            MSG_WriteByte(buf, crate::svc_ops::HW_SVC_NAME_PRINT);
            MSG_WriteByte(buf, style);
            MSG_WriteByte(buf, index - 1);
        }
    }
}

/// # Safety
/// A selected `buf` must remain a writable MSG destination through all
/// fields. Non-null literal names are terminated and disjoint from the sink.
#[no_mangle]
pub unsafe extern "C" fn VM_BroadcastPrint(
    buf: *mut SizeBufC, style: i32, index: i32, name: Text, level: i32, state: i32, spawned: i32,
) {
    if style < level || state == 0 { return; }
    if state != spawned && !name.is_null() {
        // SAFETY: The literal name remains live across both header writes.
        unsafe {
            MSG_WriteByte(buf, crate::svc_ops::SVC_PRINT);
            MSG_WriteByte(buf, style);
            MSG_WriteString(buf, name);
        }
    } else {
        // SAFETY: The same live sink accepts the non-literal form.
        unsafe { VM_PrintRecord(buf, style, index, name) };
    }
}

// Use individual MSG writes, not a single reservation: an overflow resets
// only at the field that crosses the limit, preserving the original suffix.
/// # Safety
/// `buf` is a writable MSG destination throughout both writes. `text` is
/// null or a terminated string, stable and disjoint from the sink.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteText(buf: *mut SizeBufC, opcode: i32, text: Text) {
    // SAFETY: The sink accepts the opcode; hold no borrow over a reset.
    unsafe { MSG_WriteByte(buf, opcode) };
    // SAFETY: The host retains the separate string through the second write.
    unsafe { MSG_WriteString(buf, text) };
}

/// # Safety
/// The sink and text meet VM_WriteText's contract through all three writes.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteLightStyle(buf: *mut SizeBufC, style: i32, text: Text) {
    // SAFETY: These are separate char reservations in the same live sink.
    unsafe {
        MSG_WriteChar(buf, crate::svc_ops::SVC_LIGHTSTYLE);
        MSG_WriteChar(buf, style);
    }
    // SAFETY: The string is independent of both reservations and any reset.
    unsafe { MSG_WriteString(buf, text) };
}

/// # Safety
/// `buf` is a writable MSG destination for the record's individual fields.
/// `position` is a readable vector after the opcode write.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteAmbient(
    buf: *mut SizeBufC, position: *const Vec3, sound: i32, narrow: i32, volume: f32, attenuation: f32,
) {
    // SAFETY: The host keeps the sink live through all field reservations.
    unsafe { MSG_WriteByte(buf, crate::svc_ops::SVC_SPAWNSTATICSOUND) };
    // SAFETY: Copy the complete position before writing coordinates.
    let position = unsafe { *position };
    for xyz in position {
        // SAFETY: Each coordinate uses its own reservation in the live sink.
        unsafe { MSG_WriteCoord(buf, xyz) };
    }
    // SAFETY: The protocol selects the width of this field in the same sink.
    if narrow != 0 {
        unsafe { MSG_WriteByte(buf, sound) };
    } else {
        unsafe { MSG_WriteShort(buf, sound) };
    }
    // SAFETY: Both scalar bytes go to the same still-live destination.
    unsafe {
        MSG_WriteByte(buf, VM_SoundVolume(volume));
        MSG_WriteByte(buf, VM_SoundAttenuation(attenuation));
    }
}

// Append only the current argument: a truncated output must not look up a
// later (possibly invalid) QC string. The C owner performs localization.
/// # Safety
/// `used < capacity` and `out` is writable for `capacity` bytes. `src` is
/// readable up to the first NUL or through the truncation byte, even if it
/// aliases the destination. The return value `capacity` ends the append loop.
#[no_mangle]
pub unsafe extern "C" fn VM_AppendString(
    out: *mut c_char, capacity: usize, mut used: usize, mut src: Text,
) -> usize {
    while used + 1 < capacity {
        // SAFETY: The source is readable up to the terminator or truncation.
        let byte = unsafe { *src };
        if byte == 0 { break; }
        // SAFETY: Leave space for NUL and advance only past non-NUL bytes.
        unsafe {
            *out.add(used) = byte;
            src = src.add(1);
        }
        used += 1;
    }
    // SAFETY: `used` always leaves a terminator slot. Read the source after
    // that store to preserve the cursor behavior even for overlapping strings.
    unsafe { *out.add(used) = 0 };
    if unsafe { *src } == 0 { used } else { capacity }
}

// Return one complete printer action at a time to retain host call order.
// Positive: literal byte count. Zero: rest of string. -1: percent. -2: value.
/// # Safety
/// `cursor` and `substituted` point to separate initialized writable words.
/// The cursor points into a terminated string disjoint from both words.
#[no_mangle]
pub unsafe extern "C" fn VM_PrintToken(cursor: *mut Text, substituted: *mut i32) -> i32 {
    // SAFETY: The host supplies a live cursor, not retained across prints.
    let start = unsafe { *cursor };
    let mut n = 0;
    loop {
        // SAFETY: Stop at the first NUL; no later token is inspected.
        let byte = unsafe { *start.add(n) };
        if byte == 0 { return 0; }
        if byte == b'%' as c_char { break; }
        n += 1;
    }
    if n != 0 {
        // SAFETY: The percent is within the same string; publish its address.
        unsafe { *cursor = start.add(n) };
        return n as i32;
    }
    // SAFETY: A leading percent is non-NUL, so at least one byte follows.
    let next = unsafe { *start.add(1) };
    if next == b's' as c_char && unsafe { *substituted == 0 } {
        // SAFETY: Both bytes of %s are present. Publish both output words
        // before C calls the printer, which may abort or reenter the VM.
        unsafe {
            *cursor = start.add(2);
            *substituted = 1;
        }
        -2
    } else {
        let consumed = if next == b'%' as c_char { 2 } else { 1 };
        // SAFETY: The literal percent consumes one byte, or two for %%.
        unsafe { *cursor = start.add(consumed) };
        -1
    }
}

// Use the engine's libc conversion, including its locale and tie rounding.
// The largest fixed-point f32 vector fits in the smaller (256 byte) buffer.
/// # Safety
/// `out` has at least 256 writable bytes for the formatted value and NUL.
#[no_mangle]
pub unsafe extern "C" fn VM_FormatFloat(out: *mut c_char, f: f32) {
    let n = cvt_c(f);
    if f == n as f32 {
        // SAFETY: The decimal int fits the host buffer and matches %d.
        unsafe { sprintf(out, c"%d".as_ptr(), n) };
    } else {
        // SAFETY: One fixed-point f32 fits the buffer; %f takes a double.
        unsafe { sprintf(out, c"%5.1f".as_ptr(), f as f64) };
    }
}

/// # Safety
/// `v` is a readable vector. `out` has at least 256 writable bytes.
#[no_mangle]
pub unsafe extern "C" fn VM_FormatVector(out: *mut c_char, v: *const Vec3) {
    // SAFETY: Snapshot all inputs before formatting into the destination.
    let [x, y, z] = unsafe { *v }.map(f64::from);
    // SAFETY: Three promoted f32s fit the engine buffer and match the three %f's.
    unsafe { sprintf(out, c"'%5.1f %5.1f %5.1f'".as_ptr(), x, y, z) };
}

/// # Safety
/// `styles` contains `limit` readable words and `scale` is a positive divisor.
#[no_mangle]
pub unsafe extern "C" fn VM_StyleValue(styles: *const i32, limit: i32, style: f32, scale: i32) -> f32 {
    if style >= 0.0 && style < limit as f32 {
        // SAFETY: The nonnegative style truncates to an in-range index.
        let value = unsafe { *styles.add(style as usize) };
        (value / scale) as f32
    } else { 0.0 }
}

/// # Safety
/// `out` points to a writable integer if `style` selects a valid slot.
#[no_mangle]
pub unsafe extern "C" fn VM_StaticStyle(style: f32, limit: i32, level: f32, out: *mut i32) -> i32 {
    if !(style >= 0.0 && style < limit as f32) { return -1; }
    let value = cvt_c(level).clamp(0, 25);
    // SAFETY: Only a valid style publishes its level.
    unsafe { *out = value };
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

mod render {
    #![forbid(unsafe_code)]
    use super::{Effects, Override, Vec3};

    pub(super) fn effects(e: &Effects, spawn: i32, extra: i32, original: i32, requested: i32) -> Override {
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
        Override {
            extra: bits, shared,
            self_orb: (self_only && spawn & 4 != 0) as i32,
            self_light: (self_only && spawn & 8 != 0) as i32,
            flags, trail: (flags & !TRAILS) | (requested & TRAILS),
            reupload: ((flags ^ original) & e.skins != 0) as i32,
            share_glow: (shared & (e.glow | e.light) != 0) as i32,
        }
    }

    pub(super) fn glow(v: Vec3) -> Option<Vec3> {
        if v.iter().any(|&x| x > 1.0) { Some(v.map(|x| x / 255.0)) }
        else if v != [0.0; 3] { Some(v) }
        else { None }
    }
}

/// # Safety
/// `out` holds one writable override, separate from the target's immutable `e`.
#[no_mangle]
pub unsafe extern "C" fn VM_ModelEffects(
    e: &Effects, spawn: i32, extra: i32, original: i32, requested: i32, out: *mut Override,
) {
    let value = render::effects(e, spawn, extra, original, requested);
    // SAFETY: The host provides a separate complete override record.
    unsafe { out.write(value) };
}

/// # Safety
/// `color` is readable and `rgb` writable for one vector. The two may overlap.
#[no_mangle]
pub unsafe extern "C" fn VM_GlowColor(color: *const Vec3, alpha: f32, rgb: *mut Vec3) -> f32 {
    // SAFETY: Read the whole input before a possibly overlapping store.
    let color = unsafe { *color };
    if let Some(value) = render::glow(color) {
        // SAFETY: A nonzero color updates the writable vector, otherwise
        // the caller's existing color must remain untouched.
        unsafe { *rgb = value };
    }
    if alpha == 0.0 { 0.75 } else { alpha }
}
