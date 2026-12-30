// SPDX-License-Identifier: GPL-2.0-or-later
// Message, map and water builtins from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Host errors, edict/string resolution, signon rollover and server callbacks
// stay on the C side. Only the engine's leaf wire writers run here.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::msg_io::{
    MSG_WriteAngle, MSG_WriteByte, MSG_WriteChar, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteLong,
    MSG_WriteShort,
};
use crate::sizebuf::{SizeBufC, SZ_Print};
use core::ffi::{c_char, c_int};
use core::ptr;

extern "C" {
    fn atof(s: *const c_char) -> f64;
    fn sqrt(x: f64) -> f64;
    fn sin(x: f64) -> f64;
    fn cos(x: f64) -> f64;
    fn va(format: *const c_char, ...) -> *mut c_char;
}

// MSG_ONE is the only case that can inspect msg_entity. The two targets
// share MSG_INIT's number but not its policy: H2 reserves signon space
// per write, HW allows it only during spawn.
#[repr(C)]
pub struct Destination {
    buffer: *mut SizeBufC,
    action: c_int,
}

#[no_mangle]
pub extern "C" fn VM_WriteDest(
    dest: f32,
    reliable: *mut SizeBufC,
    signon: *mut SizeBufC,
    multicast: *mut SizeBufC,
    loading: c_int,
) -> Destination {
    rules::destination(cvt_c(dest), reliable, signon, multicast, loading != 0)
}

// A Quake svc_temp_entity marks only the next byte, and only at the
// post-write cursor in this very buffer. Keep the marker across VM swaps.
static mut TENT_BUFFER: *mut SizeBufC = ptr::null_mut();
static mut TENT_CURSOR: c_int = -1;

/// # Safety
/// The VM thread owns `buf` and the pending marker. Both optional C hooks
/// must return normally and keep the sizebuf and its storage live.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteByte(
    buf: *mut SizeBufC,
    value: f32,
    to_wire: Option<unsafe extern "C" fn(c_int) -> c_int>,
    is_quake: Option<unsafe extern "C" fn() -> c_int>,
    temp_entity: c_int,
) {
    let mut byte = cvt_c(value);
    if let Some(translate) = to_wire {
        // SAFETY: serialized marker access; only dereference the current
        // buffer, never the saved address, which may no longer be live.
        if unsafe { buf == TENT_BUFFER && (*buf).cursize == TENT_CURSOR } {
            // SAFETY: the supplied translator accepts a QC integer.
            byte = unsafe { translate(byte) };
        }
        // SAFETY: consume only after translation, on the VM thread.
        unsafe { TENT_BUFFER = ptr::null_mut() };
    }
    // SAFETY: the caller supplied a writable sizebuf for this field.
    unsafe { MSG_WriteByte(buf, byte) };
    // SAFETY: the optional mode query is a synchronous C leaf.
    if byte == temp_entity && is_quake.is_some_and(|active| unsafe { active() != 0 }) {
        // SAFETY: sample the live cursor after the write (including rollover).
        unsafe {
            TENT_BUFFER = buf;
            TENT_CURSOR = (*buf).cursize;
        }
    }
}

/// # Safety
/// `buf` must be a live, exclusively writable engine sizebuf.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteChar(buf: *mut SizeBufC, value: f32) {
    let value = cvt_c(value);
    // SAFETY: append one field to the supplied sizebuf.
    unsafe { MSG_WriteChar(buf, value) };
}

/// # Safety
/// `buf` must be a live, exclusively writable engine sizebuf.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteShort(buf: *mut SizeBufC, value: f32) {
    let value = cvt_c(value);
    // SAFETY: append one field to the supplied sizebuf.
    unsafe { MSG_WriteShort(buf, value) };
}

/// # Safety
/// `buf` must be a live, exclusively writable engine sizebuf.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteLong(buf: *mut SizeBufC, value: f32) {
    let value = cvt_c(value);
    // SAFETY: append one field to the supplied sizebuf.
    unsafe { MSG_WriteLong(buf, value) };
}

/// # Safety
/// `buf` must be a live, exclusively writable engine sizebuf.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteAngle(buf: *mut SizeBufC, value: f32, wide: c_int) {
    if wide != 0 {
        // SAFETY: the wide protocol writes one float to the sizebuf.
        unsafe { MSG_WriteFloat(buf, value) };
    } else {
        // SAFETY: the native protocol writes one angle to the sizebuf.
        unsafe { MSG_WriteAngle(buf, value) };
    }
}

/// # Safety
/// For wide angles, `count` must point to the writable static entity count.
#[no_mangle]
pub unsafe extern "C" fn VM_StaticReserve(wide: c_int, count: *mut c_int) -> c_int {
    if wide == 0 {
        return 24;
    }
    // SAFETY: only the wide protocol supplies and uses the counter.
    rules::reserve(unsafe { &mut *count })
}

// The opcode precedes the potentially failing model lookup. The remainder
// and ED_Free must only happen after a successful lookup.
/// # Safety
/// `buf` is the writable signon buffer. `origin` and `angles` each point
/// to three readable edict floats, separate from the buffer.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteStatic(
    buf: *mut SizeBufC,
    index: c_int,
    frame: f32,
    colormap: f32,
    skin: f32,
    scale: f32,
    drawflags: f32,
    abslight: f32,
    origin: *const f32,
    angles: *const f32,
    wide: c_int,
) {
    let (scale, light) = rules::static_bytes(scale, abslight);
    // SAFETY: append individual fields to the reserved signon buffer.
    unsafe {
        MSG_WriteShort(buf, index);
        MSG_WriteByte(buf, cvt_c(frame));
        MSG_WriteByte(buf, cvt_c(colormap));
        MSG_WriteByte(buf, cvt_c(skin));
        MSG_WriteByte(buf, scale);
        MSG_WriteByte(buf, cvt_c(drawflags));
        MSG_WriteByte(buf, light);
    }
    for i in 0..3 {
        // SAFETY: both edict vectors have three components. Keep the writes
        // interleaved, without borrowing the edict over a writer.
        unsafe {
            MSG_WriteCoord(buf, *origin.add(i));
            VM_WriteAngle(buf, *angles.add(i), wide);
        }
    }
}

/// # Safety
/// `src` and `dst` are disjoint, aligned blocks of `count` readable
/// client words and writable VM words respectively.
#[no_mangle]
pub unsafe extern "C" fn VM_SetSpawnParms(dst: *mut f32, src: *const f32, count: usize) {
    // SAFETY: copy exactly the caller's spawn block, preserving raw bits.
    unsafe { ptr::copy_nonoverlapping(src, dst, count); }
}

/// # Safety
/// `issued` is the live server latch. For an initial H2, non-Quake
/// request, `flags` must also point to the readable serverflags word.
#[no_mangle]
pub unsafe extern "C" fn VM_ChangeLevel(
    issued: *mut c_int,
    hw: c_int,
    quake: c_int,
    flags: *const f32,
    new_hub: c_int,
) -> *const c_char {
    // SAFETY: the server owns this latch throughout command selection.
    if unsafe { *issued } != 0 {
        return ptr::null();
    }
    // SAFETY: latch before consulting game state, even if C later aborts.
    unsafe { *issued = 1; }
    // SAFETY: neither HW nor Quake needs a bound serverflags word.
    let new_unit = hw == 0 && quake == 0 && cvt_c(unsafe { *flags }) & new_hub != 0;
    rules::command(hw != 0, quake != 0 || new_unit)
}

/// # Safety
/// `s` must point to a readable, NUL-terminated VM string.
#[no_mangle]
pub unsafe extern "C" fn VM_Stof(s: *const c_char) -> f32 {
    // SAFETY: the string stays live for the libc conversion.
    (unsafe { atof(s) }) as f32
}

/// # Safety
/// No pointer preconditions; the linked libm must provide C `sqrt`.
#[no_mangle]
pub unsafe extern "C" fn VM_Sqrt(x: f32) -> f32 {
    // SAFETY: C libm accepts every double, including non-finite inputs.
    (unsafe { sqrt(x as f64) }) as f32
}

/// # Safety
/// No pointer preconditions; the linked libm must provide C `sin`.
#[no_mangle]
pub unsafe extern "C" fn VM_Sin(x: f32) -> f32 {
    // SAFETY: C libm accepts every double, including non-finite inputs.
    (unsafe { sin(x as f64) }) as f32
}

/// # Safety
/// No pointer preconditions; the linked libm must provide C `cos`.
#[no_mangle]
pub unsafe extern "C" fn VM_Cos(x: f32) -> f32 {
    // SAFETY: C libm accepts every double, including non-finite inputs.
    (unsafe { cos(x as f64) }) as f32
}

/// # Safety
/// `logs` contains two writable frag logs; both names are C strings
/// independent of the logs and the host's temporary `va` output slot.
/// The caller must consume the returned line before that slot is reused.
#[no_mangle]
pub unsafe extern "C" fn VM_LogFrag(
    logs: *mut SizeBufC,
    sequence: c_int,
    killer: *const c_char,
    killed: *const c_char,
) -> *const c_char {
    // SAFETY: two string arguments match the two %s conversions.
    let line = unsafe { va(c"\\%s\\%s\\\n".as_ptr(), killer, killed) };
    // SAFETY: masking selects one of the two logs, separate from `line`.
    unsafe { SZ_Print(logs.add((sequence & 1) as usize), line) };
    line
}

/// # Safety
/// For non-null `info`, it, `key` and any fallback must be readable C
/// strings across both lookups. The hook must return normally with a live
/// C string; its next call may invalidate the preceding result.
#[no_mangle]
pub unsafe extern "C" fn VM_InfoKey(
    lookup: unsafe extern "C" fn(*const c_char, *const c_char) -> *const c_char,
    key: *const c_char,
    info: *const c_char,
    fallback: *const c_char,
) -> *const c_char {
    if info.is_null() {
        return c"".as_ptr();
    }
    // SAFETY: the primary info string is present and the key is live.
    let result = unsafe { lookup(info, key) };
    // SAFETY: inspect only the first byte before any subsequent lookup.
    if !fallback.is_null() && unsafe { *result == 0 } {
        // SAFETY: the fallback is present; no borrow of `result` survives.
        unsafe { lookup(fallback, key) }
    } else {
        result
    }
}

#[no_mangle]
pub extern "C" fn VM_NetInt(x: f32) -> c_int {
    cvt_c(x)
}

/// # Safety
/// `buf` must be a live, exclusively writable engine sizebuf.
#[no_mangle]
pub unsafe extern "C" fn VM_WritePlaque(buf: *mut SizeBufC, index: c_int) {
    // SAFETY: append the HW opcode, then the index as a separate field.
    unsafe { MSG_WriteByte(buf, 51) }; // HW svc_plaque
    // SAFETY: the buffer remains writable after the opcode.
    unsafe { MSG_WriteShort(buf, index) };
}

/// # Safety
/// `index` must be writable even for a rejected plaque.
#[no_mangle]
pub unsafe extern "C" fn VM_Plaque(value: f32, count: c_int, index: *mut c_int) -> c_int {
    let value = cvt_c(value);
    // SAFETY: publish the converted QC index before reporting validity.
    unsafe { *index = value };
    (0..=count).contains(&value) as c_int // Zero clears the plaque.
}

#[repr(C)]
pub struct Rain {
    origin: [f32; 3],
    x: c_int,
    y: c_int,
    color: c_int,
    count: c_int,
}

/// # Safety
/// `min`, `max` and `dir` point to readable three-word VM vectors.
#[no_mangle]
pub unsafe extern "C" fn VM_Rain(
    min: *const f32,
    max: *const f32,
    dir: *const f32,
    color: f32,
    count: f32,
) -> Rain {
    // SAFETY: read the requested components of the three QC vectors.
    let (origin, x, y) = unsafe { ([*min, *min.add(1), *max.add(2)], *dir, *dir.add(1)) };
    Rain {
        origin,
        x: cvt_c(x),
        y: cvt_c(y),
        color: cvt_c(color),
        count: cvt_c(count),
    }
}

/// # Safety
/// `xyz` points to three readable floats outside the writable `buf`.
unsafe fn coords(buf: *mut SizeBufC, xyz: *const f32) {
    for i in 0..3 {
        // SAFETY: `i` is in bounds and only the sizebuf is modified.
        unsafe { MSG_WriteCoord(buf, *xyz.add(i)) };
    }
}

/// # Safety
/// `rain` and the three `size` floats stay readable and separate from
/// the writable sizebuf throughout the individual message writes.
#[no_mangle]
pub unsafe extern "C" fn VM_WriteRain(
    buf: *mut SizeBufC,
    opcode: c_int,
    rain: *const Rain,
    size: *const f32,
    wide: c_int,
) {
    // SAFETY: append the opcode to the caller's live message.
    unsafe { MSG_WriteByte(buf, opcode) };
    // SAFETY: both vectors have three components; retain no buffer borrow.
    unsafe {
        coords(buf, (&raw const (*rain).origin).cast());
        coords(buf, size);
    }
    // SAFETY: the remaining fields come from the separate C rain record.
    unsafe {
        VM_WriteAngle(buf, (*rain).x as f32, wide);
        VM_WriteAngle(buf, (*rain).y as f32, wide);
        MSG_WriteShort(buf, (*rain).color);
        MSG_WriteShort(buf, (*rain).count);
    }
}

/// # Safety
/// `origin` points to three readable floats outside the writable `buf`.
#[no_mangle]
pub unsafe extern "C" fn VM_ParticleExplosion(
    buf: *mut SizeBufC,
    opcode: c_int,
    origin: *const f32,
    color: f32,
    radius: f32,
    count: f32,
) {
    // SAFETY: the VM vector stays live while writing the message prefix.
    unsafe {
        MSG_WriteByte(buf, opcode);
        coords(buf, origin);
    }
    for value in [cvt_c(color), cvt_c(radius), cvt_c(count)] {
        // SAFETY: each suffix field appends separately to the same sizebuf.
        unsafe { MSG_WriteShort(buf, value) };
    }
}

// Optional QUAKE2 builtin. The C adapter supplies the actual field addresses
// and plays each sound between polls, before the corresponding state change.
#[repr(C)]
pub struct Water {
    movetype: f32,
    health: f32,
    deadflag: f32,
    level: f32,
    kind: f32,
    flags: *mut f32,
    air: *mut f32,
    pain: *mut f32,
    dmg: *mut f32,
    dmgtime: *mut f32,
    suit: *const f32,
    velocity: *mut f32,
    damage: f32,
    phase: c_int,
    channel: c_int,
}

const SWIM: c_int = 2;
const IN_WATER: c_int = 16;
const GOD: c_int = 64;
const WATER_JUMP: c_int = 2048;
const IMMUNE_WATER: c_int = 131072;
const IMMUNE_SLIME: c_int = 262144;
const IMMUNE_LAVA: c_int = 524288;
const WATER: c_int = -3;
const SLIME: c_int = -4;
const LAVA: c_int = -5;

/// # Safety
/// `w` is C's exclusive poll record. Its field pointers designate distinct
/// live edict floats (three for velocity), writable except for the suit.
/// C may play the returned sample only after this poll has returned.
#[no_mangle]
pub unsafe extern "C" fn VM_WaterMove(w: *mut Water, now: f64, dt: f64) -> *const c_char {
    // SAFETY: these are separate members of one edict, not part of the C
    // poll record. Reborrow them afresh on every side of a sound callback.
    let w = unsafe { &mut *w };
    // SAFETY: the field addresses and exclusive access hold for this poll.
    let fields = unsafe {
        rules::Fields {
            flags: &mut *w.flags,
            air: &mut *w.air,
            pain: &mut *w.pain,
            dmg: &mut *w.dmg,
            dmgtime: &mut *w.dmgtime,
            suit: &*w.suit,
            velocity: &mut *w.velocity.cast::<[f32; 3]>(),
        }
    };
    rules::water(w, fields, now, dt)
}

mod rules {
    #![forbid(unsafe_code)]

    use super::*;

    pub(super) fn destination(
        dest: c_int, reliable: *mut SizeBufC, signon: *mut SizeBufC,
        multicast: *mut SizeBufC, loading: bool,
    ) -> Destination {
        let hw = !multicast.is_null();
        let (buffer, action) = match dest {
            0 => (ptr::null_mut(), 0), // guarded broadcast destination
            1 => (ptr::null_mut(), 1), // client lookup
            2 => (reliable, 0),
            3 if !hw => (signon, 1024),
            3 if loading => (signon, 0),
            3 => (ptr::null_mut(), -2),
            4 if hw => (multicast, 0),
            _ => (ptr::null_mut(), -1),
        };
        Destination { buffer, action }
    }

    pub(super) fn reserve(count: &mut c_int) -> c_int {
        *count = count.wrapping_add(1);
        if *count > 256 { 0 } else { 27 }
    }

    pub(super) fn static_bytes(scale: f32, abslight: f32) -> (c_int, c_int) {
        (cvt_c_f64(scale as f64 * 100.0) & 255, cvt_c_f64(abslight as f64 * 255.0) & 255)
    }

    pub(super) fn command(hw: bool, change: bool) -> *const c_char {
        let command = if hw { c"map" } else if change { c"changelevel" } else { c"changelevel2" };
        command.as_ptr()
    }

    pub(super) struct Fields<'a> {
        pub flags: &'a mut f32,
        pub air: &'a mut f32,
        pub pain: &'a mut f32,
        pub dmg: &'a mut f32,
        pub dmgtime: &'a mut f32,
        pub suit: &'a f32,
        pub velocity: &'a mut [f32; 3],
    }

    pub(super) fn water(w: &mut Water, fields: Fields<'_>, now: f64, dt: f64) -> *const c_char {
        if w.movetype == 8.0 { // MOVETYPE_NOCLIP
            *fields.air = (now + 12.0) as f32;
            return ptr::null();
        }
        if w.health < 0.0 {
            return ptr::null();
        }
        let flags = cvt_c(*fields.flags);
        let level = cvt_c(w.level);
        let kind = cvt_c(w.kind);
        let drown = if w.deadflag == 0.0 { 3 } else { 1 };
        if w.phase <= 1 && flags & (IMMUNE_WATER | GOD) == 0 {
            // The original also drowns swimmers below the threshold.
            if flags & SWIM != 0 || level >= drown {
                if (*fields.air as f64) < now && (*fields.pain as f64) < now {
                    *fields.dmg += 2.0;
                    if *fields.dmg > 15.0 {
                        *fields.dmg = 10.0;
                    }
                    w.damage = *fields.dmg;
                    *fields.pain = (now + 1.0) as f32;
                }
            } else {
                if w.phase == 0 && (*fields.air as f64) < now + 9.0 {
                    w.phase = 1;
                    w.channel = 2;
                    return if (*fields.air as f64) < now {
                        c"raven/gasp2.wav".as_ptr()
                    } else {
                        c"raven/gasp1.wav".as_ptr()
                    };
                }
                *fields.air = (now + 12.0) as f32;
                *fields.dmg = 2.0;
            }
        }
        w.channel = 4;
        if level == 0 {
            if flags & IN_WATER != 0 {
                if w.phase != 2 {
                    w.phase = 2;
                    return c"raven/outwater.wav".as_ptr();
                }
                *fields.flags = (flags & !IN_WATER) as f32;
            }
            *fields.air = (now + 12.0) as f32;
            return ptr::null();
        }
        if w.phase != 3 && (*fields.dmgtime as f64) < now {
            let exposed = (*fields.suit as f64) < now;
            if kind == LAVA && flags & (IMMUNE_LAVA | GOD) == 0 {
                *fields.dmgtime = (now + if exposed { 0.2 } else { 1.0 }) as f32;
                w.damage = level.wrapping_mul(10) as f32;
            } else if kind == SLIME && flags & (IMMUNE_SLIME | GOD) == 0 && exposed {
                *fields.dmgtime = (now + 1.0) as f32;
                w.damage = level.wrapping_mul(4) as f32;
            }
        }
        if flags & IN_WATER == 0 {
            if w.phase != 3 {
                w.phase = 3;
                match kind {
                    LAVA => return c"raven/inlava.wav".as_ptr(),
                    WATER => return c"raven/inh2o.wav".as_ptr(),
                    SLIME => return c"player/slimbrn1.wav".as_ptr(),
                    _ => (),
                }
            }
            *fields.flags = (flags | IN_WATER) as f32;
            *fields.dmgtime = 0.0;
        }
        if flags & WATER_JUMP == 0 {
            let drag = -0.8 * w.level as f64 * dt;
            for v in fields.velocity {
                *v = (*v as f64 + drag * *v as f64) as f32;
            }
        }
        ptr::null()
    }
}
