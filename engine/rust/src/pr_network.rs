// SPDX-License-Identifier: GPL-2.0-or-later
// Message, map and water builtins from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Host errors, edict/string resolution, signon rollover and server callbacks
// stay on the C side. Only the engine's leaf wire writers run here.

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
    let hw = !multicast.is_null();
    let (buffer, action) = match cvt_c(dest) {
        0 => (ptr::null_mut(), 0), // guarded broadcast destination
        1 => (ptr::null_mut(), 1), // client lookup
        2 => (reliable, 0),
        3 if !hw => (signon, 1024),
        3 if loading != 0 => (signon, 0),
        3 => (ptr::null_mut(), -2),
        4 if hw => (multicast, 0),
        _ => (ptr::null_mut(), -1),
    };
    Destination { buffer, action }
}

// A Quake svc_temp_entity marks only the next byte, and only at the
// post-write cursor in this very buffer. Keep the marker across VM swaps.
static mut TENT_BUFFER: *mut SizeBufC = ptr::null_mut();
static mut TENT_CURSOR: c_int = -1;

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
        if buf == TENT_BUFFER && (*buf).cursize == TENT_CURSOR {
            byte = translate(byte);
        }
        TENT_BUFFER = ptr::null_mut();
    }
    MSG_WriteByte(buf, byte);
    if byte == temp_entity && is_quake.is_some_and(|active| active() != 0) {
        TENT_BUFFER = buf;
        TENT_CURSOR = (*buf).cursize;
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteChar(buf: *mut SizeBufC, value: f32) {
    MSG_WriteChar(buf, cvt_c(value));
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteShort(buf: *mut SizeBufC, value: f32) {
    MSG_WriteShort(buf, cvt_c(value));
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteLong(buf: *mut SizeBufC, value: f32) {
    MSG_WriteLong(buf, cvt_c(value));
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteAngle(buf: *mut SizeBufC, value: f32, wide: c_int) {
    if wide != 0 {
        MSG_WriteFloat(buf, value);
    } else {
        MSG_WriteAngle(buf, value);
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_StaticReserve(wide: c_int, count: *mut c_int) -> c_int {
    if wide == 0 {
        return 24;
    }
    *count = (*count).wrapping_add(1);
    if *count > 256 { 0 } else { 27 }
}

// The opcode precedes the potentially failing model lookup. The remainder
// and ED_Free must only happen after a successful lookup.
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
    MSG_WriteShort(buf, index);
    MSG_WriteByte(buf, cvt_c(frame));
    MSG_WriteByte(buf, cvt_c(colormap));
    MSG_WriteByte(buf, cvt_c(skin));
    MSG_WriteByte(buf, cvt_c_f64(scale as f64 * 100.0) & 255);
    MSG_WriteByte(buf, cvt_c(drawflags));
    MSG_WriteByte(buf, cvt_c_f64(abslight as f64 * 255.0) & 255);
    for i in 0..3 {
        MSG_WriteCoord(buf, *origin.add(i));
        VM_WriteAngle(buf, *angles.add(i), wide);
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_SetSpawnParms(dst: *mut f32, src: *const f32, count: usize) {
    ptr::copy_nonoverlapping(src, dst, count);
}

#[no_mangle]
pub unsafe extern "C" fn VM_ChangeLevel(
    issued: *mut c_int,
    hw: c_int,
    quake: c_int,
    flags: *const f32,
    new_hub: c_int,
) -> *const c_char {
    if *issued != 0 {
        return ptr::null();
    }
    *issued = 1;
    if hw != 0 {
        c"map".as_ptr()
    } else if quake != 0 || cvt_c(*flags) & new_hub != 0 {
        c"changelevel".as_ptr()
    } else {
        c"changelevel2".as_ptr()
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_Stof(s: *const c_char) -> f32 {
    atof(s) as f32
}

#[no_mangle]
pub unsafe extern "C" fn VM_Sqrt(x: f32) -> f32 {
    sqrt(x as f64) as f32
}

#[no_mangle]
pub unsafe extern "C" fn VM_Sin(x: f32) -> f32 {
    sin(x as f64) as f32
}

#[no_mangle]
pub unsafe extern "C" fn VM_Cos(x: f32) -> f32 {
    cos(x as f64) as f32
}

#[no_mangle]
pub unsafe extern "C" fn VM_LogFrag(
    logs: *mut SizeBufC,
    sequence: c_int,
    killer: *const c_char,
    killed: *const c_char,
) -> *const c_char {
    let line = va(c"\\%s\\%s\\\n".as_ptr(), killer, killed);
    SZ_Print(logs.add((sequence & 1) as usize), line);
    line
}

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
    let result = lookup(info, key);
    if !fallback.is_null() && *result == 0 {
        lookup(fallback, key)
    } else {
        result
    }
}

#[no_mangle]
pub extern "C" fn VM_NetInt(x: f32) -> c_int {
    cvt_c(x)
}

#[no_mangle]
pub unsafe extern "C" fn VM_WritePlaque(buf: *mut SizeBufC, index: c_int) {
    MSG_WriteByte(buf, 51); // HW svc_plaque
    MSG_WriteShort(buf, index);
}

#[no_mangle]
pub unsafe extern "C" fn VM_Plaque(value: f32, count: c_int, index: *mut c_int) -> c_int {
    *index = cvt_c(value);
    // Zero clears the plaque.
    (*index >= 0 && *index <= count) as c_int
}

#[repr(C)]
pub struct Rain {
    origin: [f32; 3],
    x: c_int,
    y: c_int,
    color: c_int,
    count: c_int,
}

#[no_mangle]
pub unsafe extern "C" fn VM_Rain(
    min: *const f32,
    max: *const f32,
    dir: *const f32,
    color: f32,
    count: f32,
) -> Rain {
    Rain {
        origin: [*min, *min.add(1), *max.add(2)],
        x: cvt_c(*dir),
        y: cvt_c(*dir.add(1)),
        color: cvt_c(color),
        count: cvt_c(count),
    }
}

unsafe fn coords(buf: *mut SizeBufC, xyz: *const f32) {
    for i in 0..3 {
        MSG_WriteCoord(buf, *xyz.add(i));
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_WriteRain(
    buf: *mut SizeBufC,
    opcode: c_int,
    rain: *const Rain,
    size: *const f32,
    wide: c_int,
) {
    MSG_WriteByte(buf, opcode);
    coords(buf, (*rain).origin.as_ptr());
    coords(buf, size);
    VM_WriteAngle(buf, (*rain).x as f32, wide);
    VM_WriteAngle(buf, (*rain).y as f32, wide);
    MSG_WriteShort(buf, (*rain).color);
    MSG_WriteShort(buf, (*rain).count);
}

#[no_mangle]
pub unsafe extern "C" fn VM_ParticleExplosion(
    buf: *mut SizeBufC,
    opcode: c_int,
    origin: *const f32,
    color: f32,
    radius: f32,
    count: f32,
) {
    MSG_WriteByte(buf, opcode);
    coords(buf, origin);
    MSG_WriteShort(buf, cvt_c(color));
    MSG_WriteShort(buf, cvt_c(radius));
    MSG_WriteShort(buf, cvt_c(count));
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

#[no_mangle]
pub unsafe extern "C" fn VM_WaterMove(w: *mut Water, now: f64, dt: f64) -> *const c_char {
    let w = &mut *w;
    if w.movetype == 8.0 { // MOVETYPE_NOCLIP
        *w.air = (now + 12.0) as f32;
        return ptr::null();
    }
    if w.health < 0.0 {
        return ptr::null();
    }
    let flags = cvt_c(*w.flags);
    let level = cvt_c(w.level);
    let kind = cvt_c(w.kind);
    let drown = if w.deadflag == 0.0 { 3 } else { 1 };
    if w.phase <= 1 && flags & (IMMUNE_WATER | GOD) == 0 {
        // The original also drowns swimmers below the threshold.
        if flags & SWIM != 0 || level >= drown {
            if (*w.air as f64) < now && (*w.pain as f64) < now {
                *w.dmg += 2.0;
                if *w.dmg > 15.0 {
                    *w.dmg = 10.0;
                }
                w.damage = *w.dmg;
                *w.pain = (now + 1.0) as f32;
            }
        } else {
            if w.phase == 0 && (*w.air as f64) < now + 9.0 {
                w.phase = 1;
                w.channel = 2;
                return if (*w.air as f64) < now {
                    c"raven/gasp2.wav".as_ptr()
                } else {
                    c"raven/gasp1.wav".as_ptr()
                };
            }
            *w.air = (now + 12.0) as f32;
            *w.dmg = 2.0;
        }
    }
    w.channel = 4;
    if level == 0 {
        if flags & IN_WATER != 0 {
            if w.phase != 2 {
                w.phase = 2;
                return c"raven/outwater.wav".as_ptr();
            }
            *w.flags = (flags & !IN_WATER) as f32;
        }
        *w.air = (now + 12.0) as f32;
        return ptr::null();
    }
    if w.phase != 3 && (*w.dmgtime as f64) < now {
        let exposed = (*w.suit as f64) < now;
        if kind == LAVA && flags & (IMMUNE_LAVA | GOD) == 0 {
            *w.dmgtime = (now + if exposed { 0.2 } else { 1.0 }) as f32;
            w.damage = level.wrapping_mul(10) as f32;
        } else if kind == SLIME && flags & (IMMUNE_SLIME | GOD) == 0 && exposed {
            *w.dmgtime = (now + 1.0) as f32;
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
        *w.flags = (flags | IN_WATER) as f32;
        *w.dmgtime = 0.0;
    }
    if flags & WATER_JUMP == 0 {
        let drag = -0.8 * w.level as f64 * dt;
        for i in 0..3 {
            let v = w.velocity.add(i);
            *v = (*v as f64 + drag * *v as f64) as f32;
        }
    }
    ptr::null()
}
