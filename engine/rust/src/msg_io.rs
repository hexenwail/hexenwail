// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/msg_io.c -- the little-endian message
// reader/writer that both Hexen II and HexenWorld speak through.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Three properties of the C original shape this port and are not obvious from
// the file itself.
//
// 1. The C file is compiled twice, with different code.  hwsv compiles it with
//    -DH2W, and that is the only build which defines MSG_WriteAngle16,
//    MSG_WriteUsercmd, MSG_ReadStringLine, MSG_ReadAngle16 and
//    MSG_ReadUsercmd; hexenwail and h2ded compile it without, so those five
//    symbols do not exist in a Hexen II binary at all.  The consolidated
//    static library is built once and linked into all three, so it cannot hold
//    two definitions of one symbol, and this module defines the union instead.
//
//    Those functions are additive. The integrated HexenWorld client shares
//    the wire encoder through HWCL_WriteUsercmd in cl_predict_hw.rs, not
//    the server's MSG_WriteUsercmd ABI: its raw inputs are full-width ints.
//
// 2. MSG_WriteUsercmd / MSG_ReadUsercmd therefore take the *HexenWorld*
//    usercmd_t, not Hexen II's.  The two structs have the same size (28 bytes)
//    and different layouts -- Hexen II is {vec3_t viewangles; float
//    forwardmove, sidemove, upmove; byte lightlevel} with forwardmove at
//    offset 12, HexenWorld is {byte msec; vec3_t angles; short forwardmove,
//    sidemove, upmove; byte buttons, impulse, light_level} with forwardmove at
//    offset 16.  UsercmdC below is the HexenWorld one, because that is what
//    every caller passes; its offsets are asserted at compile time here and
//    checked against the C layout by the msg_io fixture replay.
//
// 3. The PARANOID range checks at the top of the C writers are dead code in
//    every configuration this tree can produce: h2config.h ends its option
//    list with an unconditional `#undef PARANOID`, and no CMake target, flake
//    attribute or build script passes -DPARANOID.  They are deliberately not
//    ported.  If PARANOID is ever revived, the three checks are range tests on
//    the argument of MSG_WriteChar/MSG_WriteByte/MSG_WriteShort, fatal through
//    Sys_Error("%s: range error", __thisfunc__).
//
// The reading half keeps the C's single-piece state: a caller-owned buffer
// pointer (defaulting to the C global `net_message`), a read cursor and a
// sticky bad-read flag, all three reachable from C.  cl_hw.c assigns
// msg_readcount directly to rewind a packet, so these are real exported
// globals and not module-private state.

use core::ffi::{c_char, c_float, c_int, c_void};

use crate::sizebuf::SizeBufC;

#[cfg(feature = "sizebuf")]
use crate::sizebuf::{SZ_GetSpace, SZ_Write};
#[cfg(not(feature = "sizebuf"))]
extern "C" {
    fn SZ_GetSpace(buf: *mut SizeBufC, length: c_int) -> *mut c_void;
    fn SZ_Write(buf: *mut SizeBufC, data: *const c_void, length: c_int);
}

extern "C" {
    fn strlen(s: *const c_char) -> usize;
    fn memset(dst: *mut c_void, value: c_int, n: usize) -> *mut c_void;

    /// Shared receive buffer: net_state_h2 on Hexen II, net_udp_hw on hwsv.
    static mut net_message: SizeBufC;
}

//============================================================================
// usercmd_t, HexenWorld flavour
//============================================================================

/// `usercmd_t` from engine/hexenworld/shared/protocol.h, the one hwsv passes
/// to MSG_WriteUsercmd/MSG_ReadUsercmd.  See the module comment: Hexen II's
/// usercmd_t is the same size with different offsets, and no Hexen II caller
/// reaches these two functions.
#[repr(C)]
pub struct UsercmdC {
    pub msec: u8,
    pub angles: [c_float; 3],
    pub forwardmove: i16,
    pub sidemove: i16,
    pub upmove: i16,
    pub buttons: u8,
    pub impulse: u8,
    pub light_level: u8,
}

const _: () = {
    assert!(core::mem::offset_of!(UsercmdC, msec) == 0);
    assert!(core::mem::offset_of!(UsercmdC, angles) == 4);
    assert!(core::mem::offset_of!(UsercmdC, forwardmove) == 16);
    assert!(core::mem::offset_of!(UsercmdC, sidemove) == 18);
    assert!(core::mem::offset_of!(UsercmdC, upmove) == 20);
    assert!(core::mem::offset_of!(UsercmdC, buttons) == 22);
    assert!(core::mem::offset_of!(UsercmdC, impulse) == 23);
    assert!(core::mem::offset_of!(UsercmdC, light_level) == 24);
    assert!(core::mem::size_of::<UsercmdC>() == 28);
    assert!(core::mem::align_of::<UsercmdC>() == 4);
};

// The fixture replay compares these offsets with the actual HW usercmd_t.
#[no_mangle]
pub extern "C" fn UsercmdC_sizeof() -> usize {
    core::mem::size_of::<UsercmdC>()
}

#[no_mangle]
pub extern "C" fn UsercmdC_alignof() -> usize {
    core::mem::align_of::<UsercmdC>()
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_msec() -> usize {
    core::mem::offset_of!(UsercmdC, msec)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_angles() -> usize {
    core::mem::offset_of!(UsercmdC, angles)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_forwardmove() -> usize {
    core::mem::offset_of!(UsercmdC, forwardmove)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_sidemove() -> usize {
    core::mem::offset_of!(UsercmdC, sidemove)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_upmove() -> usize {
    core::mem::offset_of!(UsercmdC, upmove)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_buttons() -> usize {
    core::mem::offset_of!(UsercmdC, buttons)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_impulse() -> usize {
    core::mem::offset_of!(UsercmdC, impulse)
}

#[no_mangle]
pub extern "C" fn UsercmdC_offsetof_light_level() -> usize {
    core::mem::offset_of!(UsercmdC, light_level)
}

// CM_* from engine/hexenworld/shared/protocol.h: the usercmd bit flags.
const CM_ANGLE1: c_int = 1 << 0;
const CM_ANGLE3: c_int = 1 << 1;
const CM_FORWARD: c_int = 1 << 2;
const CM_SIDE: c_int = 1 << 3;
const CM_UP: c_int = 1 << 4;
const CM_BUTTONS: c_int = 1 << 5;
const CM_IMPULSE: c_int = 1 << 6;
const CM_MSEC: c_int = 1 << 7;

//============================================================================
// writing
//============================================================================

/// The C `(int)` conversion the quantizing writers use, reproducing what the
/// reference platform's compiler emits.
///
/// C leaves a float-to-int conversion whose value cannot be represented
/// undefined (C11 6.3.1.4), and x86-64 answers one with INT_MIN --
/// cvttss2si's "integer indefinite".  Rust's `as` saturates instead, which is
/// what AArch64 does, so the two disagree on every positive overflow: +Inf, a
/// coordinate at or past 2^31/8 = 268435456, an angle at or past about 3.0e9.
/// This reproduces the x86-64 answer, which is what makes the differential
/// harness a *total* oracle on the platform the gate runs on: every input it
/// compares is compared for real rather than excluded from the comparison.
///
/// There is deliberately no target_arch cfg.  A branch CI never compiles or
/// runs is untested code, and it would be the branch that matters least -- the
/// harness runs on x86-64, so that is where the port has to agree.  On
/// AArch64, where the C saturates instead, these inputs make the harness fail
/// loudly rather than hide a difference behind a conditional.
///
/// These inputs are reachable, not theoretical.  MSG_WriteCoord and
/// MSG_WriteAngle are QuakeC builtins exposed to every mod -- PF_WriteCoord and
/// PF_WriteAngle in engine/h2shared/pr_cmds.c, registered as builtins #56 and
/// #57 in the table both engines share -- and they take whatever float the mod
/// evaluates, including an ent->v.origin[i] / ent->v.angles[i] a mod assigned
/// directly and nothing anglemods.  QuakeC's division is unchecked (OP_DIV_F
/// in pr_exec.c), so a mod dividing by zero is what supplies the Inf and NaN
/// that arrive here.  MSG_WriteAngle16 is reachable the same way, through the
/// command sv_ents_hw.rs (once sv_ents.c) echoes back to clients.
///
/// NaN and negative overflow need no special case: MSG_WriteShort truncates
/// the saturated and the indefinite value to the same two bytes, and the angle
/// paths mask the same way, so those already agreed byte for byte with Rust's
/// `as` before this.  Only positive overflow changes anything.
#[inline]
fn quantize(f: c_float) -> c_int {
    if f >= 2147483648.0 {
        c_int::MIN
    } else {
        f as c_int
    }
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteChar(sb: *mut SizeBufC, c: c_int) {
    let buf = SZ_GetSpace(sb, 1).cast::<u8>();
    *buf = c as u8;
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteByte(sb: *mut SizeBufC, c: c_int) {
    let buf = SZ_GetSpace(sb, 1).cast::<u8>();
    *buf = c as u8;
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteShort(sb: *mut SizeBufC, c: c_int) {
    let buf = SZ_GetSpace(sb, 2).cast::<u8>();
    *buf = (c & 0xff) as u8;
    // C's `c >> 8` is an arithmetic shift, so a negative c yields 0xff here
    // once truncated to a byte.  Rust's signed shift is arithmetic too.
    *buf.add(1) = (c >> 8) as u8;
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteLong(sb: *mut SizeBufC, c: c_int) {
    let buf = SZ_GetSpace(sb, 4).cast::<u8>();
    *buf = (c & 0xff) as u8;
    *buf.add(1) = ((c >> 8) & 0xff) as u8;
    *buf.add(2) = ((c >> 16) & 0xff) as u8;
    *buf.add(3) = (c >> 24) as u8;
}

/// The C writes `dat.l` after `LittleLong`, i.e. the four bytes of the float's
/// bit pattern in little-endian order on any host.  `to_le_bytes` is that,
/// spelled portably.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteFloat(sb: *mut SizeBufC, f: c_float) {
    let bytes = f.to_bits().to_le_bytes();
    SZ_Write(sb, bytes.as_ptr().cast::<c_void>(), 4);
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteString(sb: *mut SizeBufC, s: *const c_char) {
    if s.is_null() {
        SZ_Write(sb, c"".as_ptr().cast::<c_void>(), 1);
    } else {
        SZ_Write(sb, s.cast::<c_void>(), strlen(s) as c_int + 1);
    }
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteCoord(sb: *mut SizeBufC, f: c_float) {
    if f >= 0.0 {
        MSG_WriteShort(sb, quantize(f * 8.0 + 0.5));
    } else {
        MSG_WriteShort(sb, quantize(f * 8.0 - 0.5));
    }
}

/// LordHavoc's change is load-bearing: this rounds to nearest rather than
/// toward zero, and both halves of the round-to-nearest happen in the sign
/// branch.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteAngle(sb: *mut SizeBufC, f: c_float) {
    if f >= 0.0 {
        MSG_WriteByte(sb, quantize(f * (256.0 / 360.0) + 0.5) & 255);
    } else {
        MSG_WriteByte(sb, quantize(f * (256.0 / 360.0) - 0.5) & 255);
    }
}

#[inline]
pub(crate) fn angle16(angle: c_float) -> c_int {
    let bias = if angle >= 0.0 { 0.5 } else { -0.5 };
    quantize(angle * (65536.0 / 360.0) + bias) & 65535
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteAngle16(sb: *mut SizeBufC, f: c_float) {
    MSG_WriteShort(sb, angle16(f));
}

#[no_mangle]
pub unsafe extern "C" fn MSG_WriteUsercmd(
    buf: *mut SizeBufC,
    cmd: *const UsercmdC,
    long_msg: c_int,
) {
    // The server doesn't clamp. Dividing a signed short by four truncates
    // toward zero exactly like C's (int)(move * 0.25f); WriteChar wraps it.
    write_hw_usercmd(
        buf,
        &(*cmd).angles,
        [(*cmd).forwardmove.into(), (*cmd).sidemove.into(), (*cmd).upmove.into()],
        [(*cmd).buttons.into(), (*cmd).impulse.into(), (*cmd).msec.into()],
        (long_msg != 0).then(|| (*cmd).light_level.into()),
        |value| value / 4,
    );
}

// Presence is determined before rounding, clamping or narrowing: even a
// move of -1 or a client impulse of 256 needs its zero byte on the wire.
pub(crate) unsafe fn write_hw_usercmd(
    buf: *mut SizeBufC,
    angles: &[c_float; 3],
    [forward, side, up]: [c_int; 3],
    [buttons, impulse, msec]: [c_int; 3],
    light: Option<c_int>,
    move_byte: impl Fn(c_int) -> c_int,
) {
    let mut bits: c_int = 0;
    if angles[0] != 0.0 {
        bits |= CM_ANGLE1;
    }
    if angles[2] != 0.0 {
        bits |= CM_ANGLE3;
    }
    if forward != 0 {
        bits |= CM_FORWARD;
    }
    if side != 0 {
        bits |= CM_SIDE;
    }
    if up != 0 {
        bits |= CM_UP;
    }
    if buttons != 0 {
        bits |= CM_BUTTONS;
    }
    if impulse != 0 {
        bits |= CM_IMPULSE;
    }
    if msec != 0 {
        bits |= CM_MSEC;
    }

    MSG_WriteByte(buf, bits);
    if let Some(light) = light {
        MSG_WriteByte(buf, light);
    }

    if bits & CM_ANGLE1 != 0 {
        MSG_WriteAngle16(buf, angles[0]);
    }
    MSG_WriteAngle16(buf, angles[1]);
    if bits & CM_ANGLE3 != 0 {
        MSG_WriteAngle16(buf, angles[2]);
    }

    if bits & CM_FORWARD != 0 {
        MSG_WriteChar(buf, move_byte(forward));
    }
    if bits & CM_SIDE != 0 {
        MSG_WriteChar(buf, move_byte(side));
    }
    if bits & CM_UP != 0 {
        MSG_WriteChar(buf, move_byte(up));
    }

    if bits & CM_BUTTONS != 0 {
        MSG_WriteByte(buf, buttons);
    }
    if bits & CM_IMPULSE != 0 {
        MSG_WriteByte(buf, impulse);
    }
    if bits & CM_MSEC != 0 {
        MSG_WriteByte(buf, msec);
    }
}

//============================================================================
// reading
//============================================================================

/// Read cursor into the selected message.  `cl_hw.c` writes this directly.
#[no_mangle]
pub static mut msg_readcount: c_int = 0;

/// Set by any read that runs off the end of the message, and sticky until the
/// next MSG_BeginReading/MSG_BeginReadingFrom.  qboolean is a four-byte C int
/// here, so this must not be a Rust bool.
#[no_mangle]
pub static mut msg_badread: c_int = 0;

/// The buffer the readers consume.  Defaults to `net_message`, so a read that
/// arrives before any MSG_BeginReading behaves as it did when net_message was
/// referenced directly, rather than dereferencing NULL.
static mut MSG_READBUF: *mut SizeBufC = &raw mut net_message;

#[no_mangle]
pub unsafe extern "C" fn MSG_BeginReadingFrom(message: *mut SizeBufC) {
    MSG_READBUF = message;
    msg_readcount = 0;
    msg_badread = 0;
}

#[no_mangle]
pub unsafe extern "C" fn MSG_BeginReading() {
    MSG_BeginReadingFrom(&raw mut net_message);
}

#[forbid(unsafe_code)]
mod scalar {
    // The cursor can be rewritten by C. Check it before doing any arithmetic;
    // a short field consumes nothing, so a narrower read can still succeed.
    pub(super) fn take<const N: usize>(packet: &[u8], cursor: i32) -> Option<([u8; N], i32)> {
        let start = usize::try_from(cursor).ok()?;
        let bytes = packet.get(start..)?.first_chunk::<N>()?;
        Some((*bytes, i32::try_from(start + N).ok()?))
    }

    pub(super) fn signed_byte(bytes: Option<[u8; 1]>) -> i32 {
        bytes.map_or(-1, |[b]| b as i8 as i32)
    }

    pub(super) fn byte(bytes: Option<[u8; 1]>) -> i32 {
        bytes.map_or(-1, |[b]| b as i32)
    }

    pub(super) fn short(bytes: Option<[u8; 2]>) -> i32 {
        bytes.map_or(-1, |b| i16::from_le_bytes(b) as i32)
    }

    pub(super) fn long(bytes: Option<[u8; 4]>) -> i32 {
        bytes.map_or(-1, i32::from_le_bytes)
    }

    pub(super) fn float(bytes: Option<[u8; 4]>) -> f32 {
        bytes.map_or(0.0, f32::from_le_bytes)
    }
}

#[deny(unsafe_op_in_unsafe_fn)]
mod scalar_readers {
    use super::{c_float, c_int, msg_badread, msg_readcount, scalar, MSG_READBUF};

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[inline]
    unsafe fn next<const N: usize>() -> Option<[u8; N]> {
        // SAFETY: the engine thread owns the reader state and the selected
        // descriptor stays live and stable for this call.
        let (data, len, cursor) = unsafe {
            let msg = MSG_READBUF;
            ((*msg).data, (*msg).cursize, msg_readcount)
        };
        let packet = if len > 0 {
            // SAFETY: the caller supplies one initialized, immutable extent.
            // Positive c_int lengths fit isize; an empty buffer may be null.
            unsafe { core::slice::from_raw_parts(data, len as usize) }
        } else {
            &[]
        };
        let Some((bytes, end)) = scalar::take(packet, cursor) else {
            // SAFETY: exclusive reader state; no callback can intervene.
            unsafe { msg_badread = 1 };
            return None;
        };
        // SAFETY: same exclusive access. Success never clears a prior error.
        unsafe { msg_readcount = end };
        Some(bytes)
    }

    /// # Safety
    /// Call on the engine thread with exclusive, non-reentrant access to the
    /// reader globals. The selected `SizeBufC` must be live, aligned and stable
    /// for the call. For positive `cursize`, `data` must cover that many
    /// initialized bytes in one allocation, readable and unchanged for the call.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadChar() -> c_int {
        // SAFETY: the caller provides the selected message and reader state.
        scalar::signed_byte(unsafe { next() })
    }

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadByte() -> c_int {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::byte(unsafe { next() })
    }

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadShort() -> c_int {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::short(unsafe { next() })
    }

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadLong() -> c_int {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::long(unsafe { next() })
    }

    /// A truncated float sets msg_badread and returns positive zero.
    ///
    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadFloat() -> c_float {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::float(unsafe { next() })
    }
}

pub use scalar_readers::{MSG_ReadByte, MSG_ReadChar, MSG_ReadFloat, MSG_ReadLong, MSG_ReadShort};

/// The two string readers each own a 2048-byte static buffer, exactly as the C
/// does -- so they do not clobber one another -- and the returned pointer is
/// only valid until the next call to the same function.  The loop bound is the
/// C's `l < sizeof(string) - 1`, which leaves room for the terminator at
/// string[2047] and never overruns.
static mut MSG_STRING: [c_char; 2048] = [0; 2048];
static mut MSG_STRING_LINE: [c_char; 2048] = [0; 2048];

#[no_mangle]
pub unsafe extern "C" fn MSG_ReadString() -> *const c_char {
    let string = (&raw mut MSG_STRING).cast::<c_char>();
    let mut l: usize = 0;

    loop {
        let c = MSG_ReadByte();
        if c == -1 || c == 0 {
            break;
        }
        *string.add(l) = c as c_char;
        l += 1;
        if l >= 2048 - 1 {
            break;
        }
    }

    *string.add(l) = 0;

    string
}

#[no_mangle]
pub unsafe extern "C" fn MSG_ReadStringLine() -> *const c_char {
    let string = (&raw mut MSG_STRING_LINE).cast::<c_char>();
    let mut l: usize = 0;

    loop {
        let c = MSG_ReadByte();
        if c == -1 || c == 0 || c == b'\n' as c_int {
            break;
        }
        *string.add(l) = c as c_char;
        l += 1;
        if l >= 2048 - 1 {
            break;
        }
    }

    *string.add(l) = 0;

    string
}

#[no_mangle]
pub unsafe extern "C" fn MSG_ReadCoord() -> c_float {
    MSG_ReadShort() as c_float * (1.0 / 8.0)
}

#[no_mangle]
pub unsafe extern "C" fn MSG_ReadAngle() -> c_float {
    MSG_ReadChar() as c_float * (360.0 / 256.0)
}

#[no_mangle]
pub unsafe extern "C" fn MSG_ReadAngle16() -> c_float {
    MSG_ReadShort() as c_float * (360.0 / 65536.0)
}

#[no_mangle]
pub unsafe extern "C" fn MSG_ReadUsercmd(move_: *mut UsercmdC, long_msg: c_int) {
    // The C memsets sizeof(*move) -- 28 bytes of the HexenWorld struct, and
    // the same 28 the Hexen II one occupies, so the memset size does not
    // depend on which struct the caller had in mind.
    memset(
        move_.cast::<c_void>(),
        0,
        core::mem::size_of::<UsercmdC>(),
    );

    let bits = MSG_ReadByte();
    if long_msg != 0 {
        (*move_).light_level = MSG_ReadByte() as u8;
    } else {
        (*move_).light_level = 0;
    }

    // read current angles
    if bits & CM_ANGLE1 != 0 {
        (*move_).angles[0] = MSG_ReadAngle16();
    } else {
        (*move_).angles[0] = 0.0;
    }
    (*move_).angles[1] = MSG_ReadAngle16();
    if bits & CM_ANGLE3 != 0 {
        (*move_).angles[2] = MSG_ReadAngle16();
    } else {
        (*move_).angles[2] = 0.0;
    }

    // read movement
    if bits & CM_FORWARD != 0 {
        (*move_).forwardmove = (MSG_ReadChar() * 4) as i16;
    }
    if bits & CM_SIDE != 0 {
        (*move_).sidemove = (MSG_ReadChar() * 4) as i16;
    }
    if bits & CM_UP != 0 {
        (*move_).upmove = (MSG_ReadChar() * 4) as i16;
    }

    // read buttons
    if bits & CM_BUTTONS != 0 {
        (*move_).buttons = MSG_ReadByte() as u8;
    } else {
        (*move_).buttons = 0;
    }

    if bits & CM_IMPULSE != 0 {
        (*move_).impulse = MSG_ReadByte() as u8;
    } else {
        (*move_).impulse = 0;
    }

    // read time to run command
    if bits & CM_MSEC != 0 {
        (*move_).msec = MSG_ReadByte() as u8;
    } else {
        (*move_).msec = 0;
    }
}
