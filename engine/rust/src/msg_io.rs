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
//    symbols do not exist in a Hexen II binary at all. Each target's Rust
//    archive exports the union of the original C symbols. Only the client
//    adds MSG_WriteStringCmd to send commands to either server.
//
//    Those functions are additive. The integrated HexenWorld client shares
//    the wire encoder through HWCL_MovePacket in cl_predict_hw.rs, not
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

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_float, c_int};

use crate::sizebuf::{SizeBufC, SZ_GetSpace, SZ_Write};

use crate::libc_ffi::{memset, net_message, strlen};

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

// Within each group the bit order is also the byte order on the wire.
const MOVE_BITS: [c_int; 3] = [CM_FORWARD, CM_SIDE, CM_UP];
const CONTROL_BITS: [c_int; 3] = [CM_BUTTONS, CM_IMPULSE, CM_MSEC];

fn selected(bits: c_int, flags: [c_int; 3]) -> impl Iterator<Item = usize> {
    flags.into_iter().enumerate().filter_map(move |(i, flag)| (bits & flag != 0).then_some(i))
}

impl UsercmdC {
    // The server caps the double; PlayerMove narrows only after scaling.
    pub(crate) fn seconds(&self) -> f64 {
        self.msec as f64 * 0.001
    }
}

// Both prediction and SV_RunCmd replay equal leaves. Truncate at every
// split (101 ms becomes two 50 ms steps), not just at the end of a frame.
// Only the first step carries the impulse; callers own their replay cursors.
pub(crate) fn command_steps(mut msec: c_int) -> (c_int, c_int) {
    let mut count = 1;
    while msec > 50 {
        msec /= 2;
        count *= 2;
    }
    (msec, count)
}

const MOVE_UNIT: c_int = 4;

// HW transmits each movement axis as a signed byte in four-unit steps.
fn move_distance(steps: c_int) -> c_int {
    steps * MOVE_UNIT
}

//============================================================================
// writing
//============================================================================

#[forbid(unsafe_code)]
pub(crate) mod wire {
    use super::*;

    pub(super) fn char_byte(c: c_int) -> u8 {
        c as u8
    }

    pub(super) fn byte(c: c_int) -> u8 {
        c as u8
    }

    pub(super) fn short(c: c_int) -> [u8; 2] {
        (c as i16).to_le_bytes()
    }

    pub(super) fn long(c: c_int) -> [u8; 4] {
        c.to_le_bytes()
    }

    pub(super) fn float(f: c_float) -> [u8; 4] {
        f.to_bits().to_le_bytes()
    }

    // The x86-64 reference compiler emits cvttss2si for the C (int)
    // conversion. Where C leaves overflow undefined, this produces INT_MIN.
    // Rust's saturating cast agrees in the transmitted low bits for NaN and
    // negative overflow, but not for positive overflow. QuakeC can send all
    // of these (including the result of division by zero). Match the fixture
    // platform on every target instead of filtering inputs from the oracle.
    #[inline]
    fn quantize(f: c_float) -> c_int {
        if f >= 2147483648.0 {
            c_int::MIN
        } else {
            f as c_int
        }
    }

    pub(super) fn coord(f: c_float) -> c_int {
        if f >= 0.0 {
            quantize(f * 8.0 + 0.5)
        } else {
            quantize(f * 8.0 - 0.5)
        }
    }

    // Round to nearest on both sides of zero before masking.
    pub(super) fn angle(f: c_float) -> c_int {
        if f >= 0.0 {
            quantize(f * (256.0 / 360.0) + 0.5) & 255
        } else {
            quantize(f * (256.0 / 360.0) - 0.5) & 255
        }
    }

    #[inline]
    pub(crate) fn angle16(angle: c_float) -> c_int {
        let bias = if angle >= 0.0 { 0.5 } else { -0.5 };
        quantize(angle * (65536.0 / 360.0) + bias) & 65535
    }

    // Raw server commands narrow without clamping. Client commands arrive
    // clamped but not scaled: a nonzero move of -1 still sets its flag.
    pub(crate) fn client_move(value: c_int) -> c_int {
        value.clamp(move_distance(i8::MIN.into()), move_distance(i8::MAX.into()))
    }

    fn move_byte(value: c_int) -> c_int {
        value / MOVE_UNIT
    }

    pub(crate) fn predicted_move(value: c_int) -> c_int {
        move_distance(move_byte(value))
    }

    pub(crate) fn predicted_angle(angle: c_float) -> c_float {
        scalar::angle16(angle16(angle) as i16 as c_int)
    }

    // Prediction supplies full-width values from a stable client command.
    pub(crate) fn command(
        angles: [c_float; 3],
        movement: [c_int; 3],
        controls: [c_int; 3],
        light: Option<c_int>,
        emit: impl FnMut(&[u8]),
    ) {
        write_command(
            |i| angles[i], |i| movement[i], |i| controls[i], light.map(|v| move || v), emit,
        );
    }

    fn presence(flags: [c_int; 3], value: impl Fn(usize) -> c_int) -> c_int {
        let mut bits = 0;
        for (i, flag) in flags.into_iter().enumerate() {
            if value(i) != 0 {
                bits |= flag;
            }
        }
        bits
    }

    // Select fields before scaling or narrowing (even -1 movement and 256
    // impulse are present). Only the mask is fixed: each reservation can
    // trigger a diagnostic that changes the values of subsequent fields.
    pub(super) fn write_command(
        angle: impl Fn(usize) -> c_float,
        movement: impl Fn(usize) -> c_int,
        control: impl Fn(usize) -> c_int,
        light: Option<impl FnOnce() -> c_int>,
        mut emit: impl FnMut(&[u8]),
    ) {
        let mut bits = presence(MOVE_BITS, &movement) | presence(CONTROL_BITS, &control);
        if angle(0) != 0.0 {
            bits |= CM_ANGLE1;
        }
        if angle(2) != 0.0 {
            bits |= CM_ANGLE3;
        }

        emit(&[byte(bits)]);
        if let Some(light) = light {
            emit(&[byte(light())]);
        }
        if bits & CM_ANGLE1 != 0 {
            emit(&short(angle16(angle(0))));
        }
        emit(&short(angle16(angle(1))));
        if bits & CM_ANGLE3 != 0 {
            emit(&short(angle16(angle(2))));
        }
        for i in selected(bits, MOVE_BITS) {
            emit(&[char_byte(move_byte(movement(i)))]);
        }
        for i in selected(bits, CONTROL_BITS) {
            emit(&[byte(control(i))]);
        }
    }
}

use wire::angle16;

/// # Safety
/// Uphold `MSG_WriteChar`'s contract for the field width. `bytes` must be
/// disjoint from the destination and fit in a C int.
#[inline]
unsafe fn put(sb: *mut SizeBufC, bytes: &[u8]) {
    // SAFETY: reserve this field before borrowing any destination storage.
    let dst = unsafe { SZ_GetSpace(sb, bytes.len() as c_int) };
    // SAFETY: a successful reservation covers exactly these disjoint bytes.
    unsafe { core::ptr::copy_nonoverlapping(bytes.as_ptr(), dst.cast(), bytes.len()) };
}

/// # Safety
/// On the engine thread supply an initialized, writable sizebuf with valid
/// storage, cursor and optional C name per `SZ_GetSpace`. Keep it live across
/// diagnostics and ensure the cursor plus field width fits a C int.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteChar(sb: *mut SizeBufC, c: c_int) {
    let bytes = [wire::char_byte(c)];
    // SAFETY: the caller grants a one-byte reservation; bytes are local.
    unsafe { put(sb, &bytes) };
}

/// # Safety
/// Uphold `MSG_WriteChar`'s contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteByte(sb: *mut SizeBufC, c: c_int) {
    let bytes = [wire::byte(c)];
    // SAFETY: the caller grants a one-byte reservation; bytes are local.
    unsafe { put(sb, &bytes) };
}

/// # Safety
/// Uphold `MSG_WriteChar`'s contract for two bytes.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteShort(sb: *mut SizeBufC, c: c_int) {
    let bytes = wire::short(c);
    // SAFETY: the caller grants a two-byte reservation; bytes are local.
    unsafe { put(sb, &bytes) };
}

/// # Safety
/// Uphold `MSG_WriteChar`'s contract for four bytes.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteLong(sb: *mut SizeBufC, c: c_int) {
    let bytes = wire::long(c);
    // SAFETY: the caller grants a four-byte reservation; bytes are local.
    unsafe { put(sb, &bytes) };
}

/// # Safety
/// Uphold `MSG_WriteChar`'s contract for four bytes.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteFloat(sb: *mut SizeBufC, f: c_float) {
    let bytes = wire::float(f);
    // SAFETY: the caller grants a four-byte reservation; bytes are local.
    unsafe { SZ_Write(sb, bytes.as_ptr().cast(), 4) };
}

/// Write consecutive floats with a separate sizebuf reservation per lane.
/// An overflow callback can change values not yet read.
///
/// # Safety
/// Uphold `MSG_WriteFloat`'s contract for N writes. `v` must point to N
/// aligned, readable floats outside the buffer through any callbacks.
pub(crate) unsafe fn write_floats<const N: usize>(sb: *mut SizeBufC, v: *const f32) {
    for i in 0..N {
        // SAFETY: read the current lane by value before its reservation.
        unsafe { MSG_WriteFloat(sb, *v.add(i)) };
    }
}

/// # Safety
/// Uphold `MSG_WriteChar`'s contract for the string including NUL. `s`
/// must be null or a disjoint C string, stable across diagnostics.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteString(sb: *mut SizeBufC, s: *const c_char) {
    let (src, len) = if s.is_null() {
        (c"".as_ptr(), 1)
    } else {
        // SAFETY: the caller guarantees a terminated string of C int size.
        (s, unsafe { strlen(s) } as c_int + 1)
    };
    // SAFETY: both branches supply the full disjoint string, including NUL.
    unsafe { SZ_Write(sb, src.cast(), len) };
}

pub(crate) enum TextOpcode {
    Byte(c_int),
    Char(c_int),
}

/// A diagnostic can change the active channel or the data used to format
/// the text. Build the string after the opcode, then resolve its destination.
///
/// # Safety
/// Each `out` result must accept its own MSG write. `text` must return null
/// or a disjoint C string valid through the second lookup and reservation.
pub(crate) unsafe fn write_text(
    out: impl Fn() -> *mut SizeBufC,
    opcode: TextOpcode,
    text: impl FnOnce() -> *const c_char,
) {
    // SAFETY: The caller supplies live buffers and a stable string. Keep
    // separate reservations so an overflow can discard just the prefix.
    unsafe {
        match opcode {
            TextOpcode::Byte(code) => MSG_WriteByte(out(), code),
            TextOpcode::Char(code) => MSG_WriteChar(out(), code),
        }
        let value = text();
        MSG_WriteString(out(), value);
    }
}

/// Both client protocols frame a reliable command as clc_stringcmd and
/// one NUL-terminated string.
///
/// # Safety
/// Uphold `MSG_WriteByte` and `MSG_WriteString`'s contracts. The command
/// must remain valid across diagnostics from either reservation.
#[cfg(not(any(feature = "sys_unix_server", feature = "h2ded_target", feature = "hwsv_target")))]
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteStringCmd(sb: *mut SizeBufC, command: *const c_char) {
    let opcode = TextOpcode::Byte(crate::clc_ops::CLC_STRINGCMD.into());
    // SAFETY: the caller supplies the live buffer and disjoint command.
    unsafe { write_text(|| sb, opcode, || command) };
}

/// # Safety
/// Supply the live HW reliable queue. Transmission belongs to the caller.
#[cfg(not(any(feature = "sys_unix_server", feature = "h2ded_target", feature = "hwsv_target")))]
pub(crate) unsafe fn queue_hw_signon(message: *mut SizeBufC) {
    // SAFETY: the static command is disjoint from both queue reservations.
    unsafe { MSG_WriteStringCmd(message, c"new".as_ptr()) };
}

/// # Safety
/// Uphold `MSG_WriteShort`'s contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteCoord(sb: *mut SizeBufC, f: c_float) {
    let value = wire::coord(f);
    // SAFETY: a coordinate is a single short reservation.
    unsafe { MSG_WriteShort(sb, value) };
}

/// Write a contiguous XYZ triple. An overflow diagnostic can change the
/// remaining components, so load each just before its own short reservation.
///
/// # Safety
/// Uphold `MSG_WriteCoord`'s contract for all three writes. `v` must point
/// to three aligned, readable floats outside the buffer through any callbacks.
pub(crate) unsafe fn write_coords(sb: *mut SizeBufC, v: *const f32) {
    for i in 0..3 {
        // SAFETY: each live component is read by value; no borrow spans a write.
        unsafe { MSG_WriteCoord(sb, *v.add(i)) };
    }
}

/// # Safety
/// Uphold `MSG_WriteByte`'s contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteAngle(sb: *mut SizeBufC, f: c_float) {
    let value = wire::angle(f);
    // SAFETY: the compact angle occupies one byte.
    unsafe { MSG_WriteByte(sb, value) };
}

/// Native H2 and HW use byte angles. JS protocol 19 sends the original
/// float, not the 16-bit angle used in HW movement commands.
///
/// # Safety
/// Uphold `MSG_WriteChar`'s contract for one byte or, if wide, four bytes.
#[inline]
pub(crate) unsafe fn write_angle(msg: *mut SizeBufC, angle: f32, wide: bool) {
    // SAFETY: the caller grants one reservation at the selected width.
    unsafe {
        if wide {
            MSG_WriteFloat(msg, angle);
        } else {
            MSG_WriteAngle(msg, angle);
        }
    }
}

/// # Safety
/// Uphold `MSG_WriteShort`'s contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteAngle16(sb: *mut SizeBufC, f: c_float) {
    let value = angle16(f);
    // SAFETY: the high precision angle occupies one short.
    unsafe { MSG_WriteShort(sb, value) };
}

/// # Safety
/// Uphold `MSG_WriteChar`'s contract for successive byte and short fields.
/// Keep `cmd` aligned, readable and disjoint from the buffer across any
/// diagnostics. Only the long format requires an initialized light level.
#[no_mangle]
pub unsafe extern "C" fn MSG_WriteUsercmd(
    buf: *mut SizeBufC,
    cmd: *const UsercmdC,
    long_msg: c_int,
) {
    // SAFETY: no command borrow spans a reservation. The getters read live
    // fields and the encoder emits disjoint locals of one or two bytes.
    unsafe {
        wire::write_command(
            |i| (*cmd).angles[i],
            |i| [(*cmd).forwardmove, (*cmd).sidemove, (*cmd).upmove][i].into(),
            |i| [(*cmd).buttons, (*cmd).impulse, (*cmd).msec][i].into(),
            (long_msg != 0).then_some(|| (*cmd).light_level.into()),
            |field| put(buf, field),
        );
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

/// # Safety
/// Serialize reader access on the engine thread. The selected descriptor and
/// payload must satisfy `MSG_ReadChar`'s contract whenever a read occurs.
#[no_mangle]
pub unsafe extern "C" fn MSG_BeginReadingFrom(message: *mut SizeBufC) {
    // SAFETY: exclusive reader access allows changing the active descriptor.
    unsafe { MSG_READBUF = message };
    // SAFETY: no other read can observe a partially reset cursor/error pair.
    unsafe {
        msg_readcount = 0;
        msg_badread = 0;
    }
}

/// # Safety
/// Uphold `MSG_BeginReadingFrom`'s contract for `net_message`.
#[no_mangle]
pub unsafe extern "C" fn MSG_BeginReading() {
    let default = &raw mut net_message;
    // SAFETY: the default message is selected under the same exclusive access.
    unsafe { MSG_BeginReadingFrom(default) };
}

#[forbid(unsafe_code)]
mod scalar {
    use super::*;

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

    pub(super) fn angle(value: c_int) -> c_float {
        value as c_float * (360.0 / 256.0)
    }

    pub(super) fn angle16(value: c_int) -> c_float {
        value as c_float * (360.0 / 65536.0)
    }

    pub(super) struct Reader<'a> {
        pub packet: &'a [u8],
        pub cursor: c_int,
        pub badread: c_int,
    }

    impl Reader<'_> {
        pub fn next<const N: usize>(&mut self) -> Option<[u8; N]> {
            let Some((bytes, end)) = take(self.packet, self.cursor) else {
                self.badread = 1;
                return None;
            };
            self.cursor = end;
            Some(bytes)
        }

        pub fn string(&mut self, out: &mut [c_char; 2048], line: bool) -> usize {
            let mut l = 0;
            while l < 2048 - 1 {
                let c = byte(self.next());
                if c == -1 || c == 0 || (line && c == b'\n' as c_int) {
                    break;
                }
                out[l] = c as c_char;
                l += 1;
            }
            out[l] = 0;
            l
        }

        // Keep non-finite values and out-of-range fixed-point conversions
        // away from anglemod. Preserve ordinary angles, including signed zero.
        pub fn js_angle(&mut self) -> f32 {
            let angle = float(self.next());
            if !angle.is_finite() {
                self.badread = 1;
                0.0
            } else if angle.abs() > 360.0 * 32767.0 {
                angle % 360.0
            } else {
                angle
            }
        }

        pub fn coord(&mut self) -> c_float {
            short(self.next()) as c_float * (1.0 / 8.0)
        }

        fn angle16(&mut self) -> c_float {
            angle16(short(self.next()))
        }

        // The destination is already zeroed, including padding. Keep reading
        // after truncation: an unsuccessful short can leave one valid byte.
        pub fn command(&mut self, cmd: &mut UsercmdC, long_msg: c_int) {
            let bits = byte(self.next());
            if long_msg != 0 {
                cmd.light_level = byte(self.next()) as u8;
            }
            if bits & CM_ANGLE1 != 0 {
                cmd.angles[0] = self.angle16();
            }
            cmd.angles[1] = self.angle16();
            if bits & CM_ANGLE3 != 0 {
                cmd.angles[2] = self.angle16();
            }
            let movement = [&mut cmd.forwardmove, &mut cmd.sidemove, &mut cmd.upmove];
            for i in selected(bits, MOVE_BITS) {
                *movement[i] = move_distance(signed_byte(self.next())) as i16;
            }
            let controls = [&mut cmd.buttons, &mut cmd.impulse, &mut cmd.msec];
            for i in selected(bits, CONTROL_BITS) {
                *controls[i] = byte(self.next()) as u8;
            }
        }
    }
}

/// # Safety
/// The selected descriptor and its data must remain live for the entire
/// preflight. Use only the current packet size and do not retain the pointer.
#[cfg(all(feature = "cl_entities_hw", feature = "cl_hw_serverdata"))]
pub(crate) unsafe fn packet_data() -> *const u8 {
    // SAFETY: the packet thread owns the selected descriptor.
    unsafe { (*MSG_READBUF).data }
}

mod scalar_readers {
    use super::{c_float, c_int, msg_badread, msg_readcount, scalar, MSG_READBUF};

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    /// Decode synchronously, without callbacks or access to the reader globals.
    #[inline]
    pub(super) unsafe fn read<R>(decode: impl FnOnce(&mut scalar::Reader<'_>) -> R) -> R {
        // SAFETY: the engine thread owns the reader state and the selected
        // descriptor stays live and stable for this call.
        let (data, len, cursor, badread) = unsafe {
            let msg = MSG_READBUF;
            ((*msg).data, (*msg).cursize, msg_readcount, msg_badread)
        };
        let packet = if len > 0 {
            // SAFETY: the caller supplies one initialized, immutable extent.
            // Positive c_int lengths fit isize; an empty buffer may be null.
            unsafe { core::slice::from_raw_parts(data, len as usize) }
        } else {
            &[]
        };
        let mut reader = scalar::Reader { packet, cursor, badread };
        let result = decode(&mut reader);
        // SAFETY: no callback can intervene between snapshot and publication.
        unsafe {
            msg_readcount = reader.cursor;
            msg_badread = reader.badread;
        }
        result
    }

    /// # Safety
    /// Call on the engine thread with exclusive, non-reentrant access to the
    /// reader globals. The selected `SizeBufC` must be live, aligned and stable
    /// for the call. For positive `cursize`, `data` must cover that many
    /// initialized bytes in one allocation, readable and unchanged for the call.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadChar() -> c_int {
        // SAFETY: the caller provides the selected message and reader state.
        scalar::signed_byte(unsafe { read(|r| r.next()) })
    }

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadByte() -> c_int {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::byte(unsafe { read(|r| r.next()) })
    }

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadShort() -> c_int {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::short(unsafe { read(|r| r.next()) })
    }

    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadLong() -> c_int {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::long(unsafe { read(|r| r.next()) })
    }

    /// A truncated float sets msg_badread and returns positive zero.
    ///
    /// # Safety
    /// The caller must uphold `MSG_ReadChar`'s message and reader-state contract.
    #[no_mangle]
    pub unsafe extern "C" fn MSG_ReadFloat() -> c_float {
        // SAFETY: same contract as MSG_ReadChar.
        scalar::float(unsafe { read(|r| r.next()) })
    }
}

pub use scalar_readers::{MSG_ReadByte, MSG_ReadChar, MSG_ReadFloat, MSG_ReadLong, MSG_ReadShort};
use scalar_readers::read;

/// The two string readers each own a 2048-byte static buffer, exactly as the C
/// does -- so they do not clobber one another -- and the returned pointer is
/// only valid until the next call to the same function.  The loop bound is the
/// C's `l < sizeof(string) - 1`, which leaves room for the terminator at
/// string[2047] and never overruns.
static mut MSG_STRING: [c_char; 2048] = [0; 2048];
static mut MSG_STRING_LINE: [c_char; 2048] = [0; 2048];

/// # Safety
/// Uphold `MSG_ReadChar`'s contract and grant exclusive access to this
/// function's static output, disjoint from the message, until return.
#[no_mangle]
pub unsafe extern "C" fn MSG_ReadString() -> *const c_char {
    let string = &raw mut MSG_STRING;
    // SAFETY: this non-reentrant call owns both reader and disjoint output.
    unsafe { read(|r| r.string(&mut *string, false)) };
    string.cast()
}

pub enum PrecacheEntry {
    End,
    Full,
    Stored(*const c_char),
}

/// Consume one model or sound path. H2 touches the full scratch string even
/// when the stored path was shortened; HW rejects incomplete entries instead.
/// # Safety
/// Uphold MSG_ReadString's contract. Supply a separate table of `limit` writable
/// rows and consume the returned pointer before the next MSG string read.
pub unsafe fn read_precache_path(
    names: *mut crate::QPath, limit: c_int, index: &mut c_int, reject_partial: bool,
) -> PrecacheEntry {
    let scratch = &raw mut MSG_STRING;
    // SAFETY: the packet thread owns the reader and its disjoint string buffer.
    let len = unsafe { read(|r| r.string(&mut *scratch, false)) };
    if len == 0 || (reject_partial && unsafe { msg_badread } != 0) {
        return PrecacheEntry::End;
    }
    if !(1..limit).contains(index) { return PrecacheEntry::Full; }
    let n = len.min(crate::shared_consts::MAX_QPATH - 1);
    // SAFETY: the checked one-based slot has room for the prefix and NUL.
    unsafe {
        let dst = names.add(*index as usize).cast::<c_char>();
        core::ptr::copy_nonoverlapping(scratch.cast(), dst, n);
        *dst.add(n) = 0;
    }
    *index += 1;
    PrecacheEntry::Stored(scratch.cast())
}

/// # Safety
/// Uphold `MSG_ReadString`'s contract for the separate line output.
#[no_mangle]
pub unsafe extern "C" fn MSG_ReadStringLine() -> *const c_char {
    let string = &raw mut MSG_STRING_LINE;
    // SAFETY: this non-reentrant call owns both reader and disjoint line output.
    unsafe { read(|r| r.string(&mut *string, true)) };
    string.cast()
}

/// # Safety
/// Uphold `MSG_ReadChar`'s message and reader-state contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_ReadCoord() -> c_float {
    // SAFETY: only a checked short read uses the selected message.
    unsafe { read(|r| r.coord()) }
}

/// Read contiguous XYZ as three independent shorts. A partial final short
/// remains available to a following byte read, even with sticky badread.
///
/// # Safety
/// Uphold `MSG_ReadChar`'s message and reader-state contract for all three fields.
pub unsafe fn read_coords() -> [f32; 3] {
    // SAFETY: no callback or other reader can intervene between components.
    unsafe { read(|r| core::array::from_fn(|_| r.coord())) }
}

/// Read consecutive wire floats without publishing intermediate cursor states.
/// Each incomplete lane returns +0 and leaves its bytes for a narrower read.
///
/// # Safety
/// Uphold `MSG_ReadChar`'s message and reader-state contract for all N fields.
pub unsafe fn read_floats<const N: usize>() -> [f32; N] {
    // SAFETY: only checked scalar reads run while the cursor is local.
    unsafe { read(|r| core::array::from_fn(|_| scalar::float(r.next()))) }
}

/// # Safety
/// Uphold `MSG_ReadChar`'s message and reader-state contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_ReadAngle() -> c_float {
    // SAFETY: only a checked signed byte read uses the selected message.
    scalar::angle(unsafe { MSG_ReadChar() })
}

/// Only jsHexen2 protocol 19 replaces Raven's signed byte with a float.
///
/// # Safety
/// Uphold `MSG_ReadChar`'s message and reader-state contract.
pub unsafe fn read_h2_angle(js19: bool) -> f32 {
    // SAFETY: either dialect consumes one checked field on the selected reader.
    unsafe {
        if js19 { read(|r| r.js_angle()) } else { MSG_ReadAngle() }
    }
}

/// # Safety
/// Uphold `MSG_ReadChar`'s message and reader-state contract.
#[no_mangle]
pub unsafe extern "C" fn MSG_ReadAngle16() -> c_float {
    // SAFETY: only a checked short read uses the selected message.
    scalar::angle16(unsafe { MSG_ReadShort() })
}

/// # Safety
/// Uphold `MSG_ReadChar`'s contract. `move_` must be aligned, writable and
/// exclusively accessible for a HexenWorld command, disjoint from the reader.
#[no_mangle]
pub unsafe extern "C" fn MSG_ReadUsercmd(move_: *mut UsercmdC, long_msg: c_int) {
    // SAFETY: all 28 bytes including padding are writable, and all-zero
    // fields form a valid command before the first reference is created.
    unsafe { memset(move_.cast(), 0, core::mem::size_of::<UsercmdC>()) };
    // SAFETY: the disjoint output and selected message remain live and
    // exclusive throughout the synchronous, callback-free decode.
    unsafe { read(|r| r.command(&mut *move_, long_msg)) };
}
