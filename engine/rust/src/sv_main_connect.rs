// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the connect and signon of engine/hexen2/sv_main.c:
// SV_SendServerinfo, SV_ConnectClient, SV_CheckForNewClients, SV_ModelIndex,
// SV_SignonBufferCount, SV_SignonBufferSize, SV_ReserveSignonSpace,
// SV_SendSignonBuffer, SV_CreateBaseline, SV_SendReconnect and the
// logging-only SV_ProtocolName.  #469 slice D, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// A client connects in three stages.  SV_CheckForNewClients accepts the
// socket and SV_ConnectClient zeroes the client_t around the saved
// netconnection (and spawn_parms, when loading), then SV_SendServerinfo
// writes the first reliable message: version banner, serverinfo, the
// precache lists, model effects (GL builds), ex-inventory icons, music,
// setview and signonnum 1, arming the signon state machine.  Later,
// SV_CreateBaseline appends one svc_spawnbaseline (20 bytes, 29 with float angles) per
// visible edict to sv.signon, sealing full buffers or returning an error
// to the spawn driver past MAX_SIGNON_BUFFERS. SV_SendSignonBuffer
// hands those buffers to each client one per reliable message.  The C
// originals moved verbatim into engine/rust/sv_main/tests/sv_main_connect_h2.c.
//
// Hexen II only. Protocol limits come from sv_main_sound.rs.
//
// C SEMANTICS KEPT
//
//   * Baselines convert frame, skin and drawflags from float; scale and
//     abslight multiply in double before conversion (c_cast.rs).
//   * `!svent->v.modelindex` is a float truthiness test, as in C.
//   * The `va("gfx/arti%02d.lmp", id)` comparison and the
//     `sprintf(message, "%c\nVERSION %4.2f SERVER (%i CRC)", ...)` banner
//     are byte-exact via the tiny formatters below (no_std has no
//     format!); the harness fuzzes them against libc.
//   * `Con_DPrintf`/`Con_Printf`/`Sys_Error` are the engine's
//     variadic C functions, called as such -- their formatting is C's.
//   * `__thisfunc__`/`__func__` become explicit string literals; the
//     harness normalizes the fixture's `c_`-prefixed rename, as slice C's
//     does.
//   * SV_ConnectClient saves `netconnection` (always) and `spawn_parms`
//     (only when `sv.loadgame`) across the whole-struct memset, then
//     reattaches `msgbuf`/`datagram_buf` with SZ_Init -- in that order.
//   * SV_CheckForNewClients' `while (1)` breaks only on a NULL return from
//     NET_CheckNewConnections; the full-server Sys_Error aborts, as C's
//     does (FUNC_NORETURN).
//   * The model-effects loop honors the target's build: the
//     `!SERVERONLY && GLQUAKE` block runs only on the GL model layout.
//   * SV_SendReconnect's `#if !defined(SERVERONLY)` listen-server arm is
//     a runtime `isDedicated` check instead: h2ded defines
//     isDedicated true, so it is dead there exactly where the C's #if
//     removed it, and the SERVERONLY differential fixture never takes
//     it.  The command goes through the Rust cmd port's
//     Cmd_ExecuteString with the live cmd_source, as the C's
//     `src_command` global.
//
// DEPARTURES FROM THE C
//
//   * SV_ProtocolName returns a nullable `*const c_char`; a NULL passed
//     to `%s` prints `(null)` under glibc, exactly as the C's does.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::sv_settings_h2::{coop, deathmatch};
use crate::server_client_h2::map::{MAX_MODELS, MAX_SOUNDS, SIGNON_BUFFERS, SIGNON_SIZE};
use crate::server_client_h2::{
    PROTOCOL_HEXENWAIL_1, PROTOCOL_RAVEN_111, PROTOCOL_RAVEN_112, PROTOCOL_UH2_114, PROTOCOL_UQE_113,
};
use crate::server_client_h2::{is_js19, sv, sv_protocol, svs, ServerClient};
use core::ffi::{c_char, c_double, c_int, c_uint, c_ushort, c_void};

use crate::msg_io::{
    MSG_WriteByte, MSG_WriteChar, MSG_WriteFloat,
    MSG_WriteLong, MSG_WriteShort, MSG_WriteString,
};
use crate::sizebuf::{SZ_Init, SZ_Write, SizeBufC};
use crate::sv_appearance::{entalpha_encode, light_byte, percent_byte};
use crate::c_cast::cvt_c;
use crate::sv_main_sound::{js_protocol19, SV_MaxDatagram, SV_MaxReliableMessage};
use crate::server_client_h2::write_angle;

#[path = "sv_model_index.rs"]
mod model_index;

#[path = "sv_baseline.rs"]
mod baseline;

/// # Safety
/// `client` must have a live writable reliable buffer; `text` must be a
/// terminated string outside that buffer and survive both writes.
#[cfg(feature = "engine_storage")]
unsafe fn send_text(client: *mut ServerClient, opcode: c_int, text: *const c_char) {
    // SAFETY: Project only the live message; keep no borrow across writes.
    let message = unsafe { &raw mut (*client).message };
    // SAFETY: The caller supplies the buffer and disjoint C string.
    unsafe {
        MSG_WriteByte(message, opcode);
        MSG_WriteString(message, text);
    }
}

/// # Safety
/// The client and print string must meet `send_text`'s contract.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn print_client(client: *mut ServerClient, text: *const c_char) {
    // SAFETY: Forward the live client and text unchanged.
    unsafe { send_text(client, SVC_PRINT, text) };
}

/// # Safety
/// Dispatch on the host thread with a current client and a terminated
/// string that remains readable outside the client's reliable buffer.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_PrintClient(text: *const c_char) {
    // SAFETY: The command owns the current client for this dispatch.
    unsafe { print_client(crate::server_client_h2::host_client, text) };
}

/// # Safety
/// As for `Host_PrintClient`, the host must retain the current client
/// and the disjoint command string through both message writes.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_StuffClient(text: *const c_char) {
    // SAFETY: The dispatch contract supplies the live client and command.
    unsafe { send_text(crate::server_client_h2::host_client, SVC_STUFFTEXT, text) };
}

/// # Safety
/// The host must retain the client list and each spawned client's message
/// buffer. `text` must stay NUL-terminated and disjoint from all of them.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_PrintAll(text: *const c_char) {
    // SAFETY: The server thread owns this many client slots.
    let count = unsafe { svs.maxclients };
    for i in 0..count {
        // SAFETY: The bounded slot remains live while its flags are read.
        let client = unsafe { svs.clients.add(i as usize) };
        if unsafe { (*client).active != 0 && (*client).spawned != 0 } {
            // SAFETY: A spawned client has its own initialized buffer.
            unsafe { print_client(client, text) };
        }
    }
}

const SVC_SETVIEW: c_int = 5;
const SVC_PRINT: c_int = 8;
const SVC_STUFFTEXT: c_int = 9;
const SVC_SERVERINFO: c_int = 11;
const SVC_SPAWNBASELINE: c_int = 22;
const SVC_SIGNONNUM: c_int = 25;
const SVC_CDTRACK: c_int = 32;
const SVC_MIDI_NAME: c_int = 36;
const SVC_MOD_NAME: c_int = 54;
const SVC_SKYBOX: c_int = 55;
const GAME_COOP: c_int = 0;
const GAME_DEATHMATCH: c_int = 1;
const ENTALPHA_DEFAULT: c_int = 0;

use crate::sv_model_h2::{GlModel, Kind, MODEL_KIND};
pub(crate) const ENGINE_VERSION: f64 = include!(concat!(env!("OUT_DIR"), "/engine_version.rs"));

use crate::server_client_h2::{PRINT_DEVEL, PRINT_NORMAL};

#[cfg(feature = "cmd")]
use crate::cmd::cmd_source;
#[cfg(not(feature = "cmd"))]
extern "C" {
    static cmd_source: c_int;
}
#[cfg(feature = "net_dispatch_h2")]
use crate::net_dispatch_h2::{
    NET_CheckNewConnections, NET_IsLocalConnection, NET_MaxUnreliableMessage, NET_SendToAll,
};
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
    fn NET_CheckNewConnections() -> *mut u8;
    fn NET_IsLocalConnection(sock: *mut u8) -> c_int;
    fn NET_MaxUnreliableMessage(sock: *mut u8) -> c_int;
    fn NET_SendToAll(data: *mut SizeBufC, blocktime: c_double) -> c_int;
}
#[cfg(feature = "net_main_h2")]
use crate::net_main_h2::NET_QSocketGetAddressString;
#[cfg(not(feature = "net_main_h2"))]
extern "C" {
    fn NET_QSocketGetAddressString(sock: *const u8) -> *const c_char;
}
#[cfg(feature = "sv_main_inv")]
use crate::sv_main_inv::{SV_ClientInventoryPage, SV_GetLevelname};
#[cfg(not(feature = "sv_main_inv"))]
extern "C" {
    fn SV_ClientInventoryPage(clientnum: c_int) -> *mut crate::server_client_h2::InventoryPage;
    fn SV_GetLevelname() -> *const c_char;
}

extern "C" {
    fn va(format: *const c_char, ...) -> *mut c_char;
    static mut pr_crc: c_ushort;
    static mut net_activeconnections: c_int;
    static mut isDedicated: c_int;

    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Sys_Error(error: *const c_char, ...) -> !;
    #[cfg(not(feature = "cmd"))]
    fn Cmd_ExecuteString(text: *const c_char, src: c_int);
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn strcmp(s1: *const c_char, s2: *const c_char) -> c_int;
}

/// Copy a byte string into `buf`; returns bytes written.
#[forbid(unsafe_code)]
fn write_str(buf: &mut [u8], s: &[u8]) -> usize {
    buf[..s.len()].copy_from_slice(s);
    s.len()
}

/// `%4.2f`: fixed-point, 2 decimals, minimum field width 4, space-padded
/// left.  Byte-exact with glibc's sprintf: the rounding is done on the
/// exact binary value via integer arithmetic on the mantissa and
/// exponent (a floating-point `v * 100.0` would not be exact, and
/// round-half-to-even needs the true halfway cases).  `buf` must hold at
/// least 32 bytes.  Returns bytes written.  Values whose integer part
/// exceeds u64::MAX saturate; production input is ENGINE_VERSION (1.29).
#[forbid(unsafe_code)]
fn fmt_4_2f(buf: &mut [u8], v: f64) -> usize {
    // glibc's shapes for the non-finite values, width-padded like the rest.
    if v.is_nan() {
        return write_padded(buf, b"nan", 4);
    }
    if v.is_infinite() {
        if v > 0.0 {
            return write_padded(buf, b"inf", 4);
        }
        return write_padded(buf, b"-inf", 4);
    }
    let neg = v.is_sign_negative();
    let a = v.abs();
    // Exact round(a * 100), half to even: decompose a = m * 2^e with a
    // 53-bit integer mantissa, then scale by 100 in integers.
    let bits = a.to_bits();
    let exp = ((bits >> 52) & 0x7ff) as i32;
    let (m, e): (u64, i32) = if exp == 0 {
        // Subnormal: no implicit leading 1.
        ((bits & 0xfffffffffffff) as u64, -1074)
    } else {
        (((bits & 0xfffffffffffff) | 0x10000000000000) as u64, exp - 1075)
    };
    // m * 100 < 2^60: fits in u64.
    let scaled_m = m * 100;
    let n: u64 = if e >= 0 {
        let e = e as u32;
        if e >= 64 || scaled_m > u64::MAX >> e {
            u64::MAX
        } else {
            scaled_m << e
        }
    } else {
        let k = (-e) as u32;
        if k >= 61 {
            // scaled_m < 2^60 <= 2^(k-1): below half, rounds to 0.
            0
        } else {
            let q = scaled_m >> k;
            let r = scaled_m & ((1u64 << k) - 1);
            let half = 1u64 << (k - 1);
            if r > half || (r == half && q & 1 == 1) {
                q + 1
            } else {
                q
            }
        }
    };
    let ip = n / 100;
    let fp = (n % 100) as u8;
    // Digits in forward order: [sign] int "." frac.
    let mut tmp = [0u8; 32];
    let mut len = 0;
    if neg {
        tmp[len] = b'-';
        len += 1;
    }
    let mut digits = [0u8; 20];
    let mut nd = 0;
    let mut x = ip;
    if x == 0 {
        digits[nd] = b'0';
        nd += 1;
    }
    while x > 0 {
        digits[nd] = b'0' + (x % 10) as u8;
        nd += 1;
        x /= 10;
    }
    while nd > 0 {
        nd -= 1;
        tmp[len] = digits[nd];
        len += 1;
    }
    tmp[len] = b'.';
    len += 1;
    tmp[len] = b'0' + fp / 10;
    len += 1;
    tmp[len] = b'0' + fp % 10;
    len += 1;
    let width = len.max(4);
    let mut out = 0;
    for _ in 0..(width - len) {
        buf[out] = b' ';
        out += 1;
    }
    buf[out..out + len].copy_from_slice(&tmp[..len]);
    out + len
}

/// Left-pad `s` with spaces to `width`; returns bytes written.
#[forbid(unsafe_code)]
fn write_padded(buf: &mut [u8], s: &[u8], width: usize) -> usize {
    let mut out = 0;
    for _ in s.len()..width {
        buf[out] = b' ';
        out += 1;
    }
    buf[out..out + s.len()].copy_from_slice(s);
    out + s.len()
}

/// `%i` / `%d`: decimal int, no padding.  `buf` must hold at least 12
/// bytes.  Returns bytes written.
#[forbid(unsafe_code)]
fn fmt_int(buf: &mut [u8], v: c_int) -> usize {
    let neg = v < 0;
    // i64 so abs(INT_MIN) does not overflow.
    let mut x = if neg { -(v as i64) } else { v as i64 } as u64;
    let mut digits = [0u8; 20];
    let mut nd = 0;
    if x == 0 {
        digits[nd] = b'0';
        nd += 1;
    }
    while x > 0 {
        digits[nd] = b'0' + (x % 10) as u8;
        nd += 1;
        x /= 10;
    }
    let mut out = 0;
    if neg {
        buf[out] = b'-';
        out += 1;
    }
    while nd > 0 {
        nd -= 1;
        buf[out] = digits[nd];
        out += 1;
    }
    out
}

/// `%02d`: decimal int, minimum width 2, zero-padded; the sign counts
/// toward the width (`5` -> `"05"`, `-5` -> `"-5"`, `123` -> `"123"`).
/// `buf` must hold at least 12 bytes.  Returns bytes written.
#[forbid(unsafe_code)]
fn fmt_02d(buf: &mut [u8], v: c_int) -> usize {
    let neg = v < 0;
    let mut x = if neg { -(v as i64) } else { v as i64 } as u64;
    let mut digits = [0u8; 20];
    let mut nd = 0;
    if x == 0 {
        digits[nd] = b'0';
        nd += 1;
    }
    while x > 0 {
        digits[nd] = b'0' + (x % 10) as u8;
        nd += 1;
        x /= 10;
    }
    let width = (nd + if neg { 1 } else { 0 }).max(2);
    let mut out = 0;
    if neg {
        buf[out] = b'-';
        out += 1;
    }
    for _ in (nd + if neg { 1 } else { 0 })..width {
        buf[out] = b'0';
        out += 1;
    }
    while nd > 0 {
        nd -= 1;
        buf[out] = digits[nd];
        out += 1;
    }
    out
}

// Test hooks for the differential harness: the formatters above, callable
// from C.  Each writes into the caller's buffer (32 bytes for %4.2f, 12
// for the ints) and returns the bytes written, NUL-terminated.
/// # Safety
/// `buf` must be writable for 32 bytes, including the terminator.
#[no_mangle]
pub unsafe extern "C" fn SvMainConnect_TestFmt42(buf: *mut u8, v: c_double) -> usize {
    let mut out = [0u8; 32];
    let n = fmt_4_2f(&mut out, v);
    // SAFETY: The caller's output may be uninitialized. Copy exactly the
    // formatted prefix plus its NUL from the disjoint local buffer.
    unsafe { core::ptr::copy_nonoverlapping(out.as_ptr(), buf, n + 1) };
    n
}
/// # Safety
/// `buf` must be writable for 12 bytes, including the terminator.
#[no_mangle]
pub unsafe extern "C" fn SvMainConnect_TestFmtInt(buf: *mut u8, v: c_int) -> usize {
    let mut out = [0u8; 12];
    let n = fmt_int(&mut out, v);
    // SAFETY: At most eleven characters and a NUL fit in either buffer.
    unsafe { core::ptr::copy_nonoverlapping(out.as_ptr(), buf, n + 1) };
    n
}
/// # Safety
/// `buf` must be writable for 12 bytes, including the terminator.
#[no_mangle]
pub unsafe extern "C" fn SvMainConnect_TestFmt02d(buf: *mut u8, v: c_int) -> usize {
    let mut out = [0u8; 12];
    let n = fmt_02d(&mut out, v);
    // SAFETY: Zero padding to width two cannot exceed the eleven-digit bound.
    unsafe { core::ptr::copy_nonoverlapping(out.as_ptr(), buf, n + 1) };
    n
}

/// The name for the selected server wire format, or NULL for an unknown number.
///
/// # Safety
/// The host thread must own the server's protocol settings.
#[no_mangle]
pub unsafe extern "C" fn SV_ProtocolName(protocol: c_int) -> *const c_char {
    // SAFETY: The host serializes the dialect flag with protocol selection.
    let js = unsafe { is_js19(protocol) };
    protocol_name(protocol, js)
}

#[forbid(unsafe_code)]
fn protocol_name(protocol: c_int, js: bool) -> *const c_char {
    if protocol == PROTOCOL_RAVEN_111 {
        c"Raven/H2/1.11".as_ptr()
    } else if js {
        c"jsHexen2/1.21".as_ptr()
    } else if protocol == PROTOCOL_RAVEN_112 {
        c"Raven/MP/1.12".as_ptr()
    } else if protocol == PROTOCOL_UQE_113 {
        c"UQE/1.13".as_ptr()
    } else if protocol == PROTOCOL_UH2_114 {
        c"Raven/MP/1.14".as_ptr()
    } else if protocol == PROTOCOL_HEXENWAIL_1 {
        c"Hexenwail/1".as_ptr()
    } else {
        core::ptr::null()
    }
}

#[forbid(unsafe_code)]
fn banner(message: &mut [u8; 2048], crc: c_ushort) {
    let mut n = 0;
    message[n] = 2;
    n += 1;
    n += write_str(&mut message[n..], b"\nVERSION ");
    n += fmt_4_2f(&mut message[n..], ENGINE_VERSION);
    n += write_str(&mut message[n..], b" SERVER (");
    n += fmt_int(&mut message[n..], crc as c_int);
    n += write_str(&mut message[n..], b" CRC)");
    message[n] = 0;
}

#[forbid(unsafe_code)]
fn default_icon(tmp: &mut [u8; 64], id: c_int) {
    let mut n = write_str(tmp, b"gfx/arti");
    n += fmt_02d(&mut tmp[n..], id);
    n += write_str(&mut tmp[n..], b".lmp");
    tmp[n] = 0;
}

/// # Safety
/// `list` must have `limit` readable slots up to the first null, with
/// terminated names retained by the map. `msg` must be writable and disjoint.
unsafe fn send_precache(msg: *mut SizeBufC, list: *const *const c_char, limit: usize) {
    for i in 1..limit {
        // SAFETY: Both the array bound and the previous entries permit this slot.
        let name = unsafe { *list.add(i) };
        if name.is_null() {
            break;
        }
        // SAFETY: Only the copied name pointer spans the message write.
        unsafe { MSG_WriteString(msg, name) };
    }
    // SAFETY: End the list in the same initialized reliable message.
    unsafe { MSG_WriteByte(msg, 0) };
}

/// # Safety
/// The host must retain the current map's precaches, target-specific models
/// and inventory icons, and a writable client message disjoint from them.
unsafe fn send_extensions(msg: *mut SizeBufC) {
    for i in 1..MAX_MODELS {
        // SAFETY: The map owns both fixed-size arrays. Only the GL layout
        // has the effect fields, and the first null ends the name list.
        let name = unsafe { sv.map.model_precache[i] };
        if name.is_null() {
            break;
        }
        // SAFETY: The target selector matches the live model prefix.
        let model = unsafe {
            if !matches!(MODEL_KIND, Kind::Gl) {
                continue;
            }
            sv.map.models[i].cast::<GlModel>()
        };
        // SAFETY: Non-null GL models expose the flags and glow array.
        if !model.is_null() && unsafe { GlModel::flags(model) } != 0 {
            // SAFETY: Emit the retained name, flags and first four floats
            // without borrowing the model across message callbacks.
            unsafe {
                MSG_WriteString(msg, name);
                MSG_WriteShort(msg, GlModel::flags(model));
                for j in 0..4 {
                    MSG_WriteFloat(msg, (*model).glow[j]);
                }
            }
        }
    }
    // SAFETY: End the model list, then read the map's live item array.
    let (count, items) = unsafe {
        MSG_WriteByte(msg, 0);
        (sv.map.num_ex_items, sv.map.ex_items)
    };
    let mut tmp = [0u8; 64];
    for i in 0..count {
        // SAFETY: i is below the allocated item count; the icon stays in the map.
        let (id, icon) = unsafe {
            let item = items.add(i as usize);
            ((*item).id, (&raw const (*item).icon).cast::<c_char>())
        };
        default_icon(&mut tmp, id);
        // SAFETY: Both paths are NUL-terminated and live for the comparison.
        if unsafe { strcmp(tmp.as_ptr().cast(), icon) } == 0 || id > 15 {
            // SAFETY: The retained icon is disjoint from the reliable buffer.
            unsafe {
                MSG_WriteByte(msg, id);
                MSG_WriteString(msg, icon);
            }
        }
    }
    // SAFETY: Terminate the item list on the same message.
    unsafe { MSG_WriteByte(msg, 0) };
}

/// SV_SendServerinfo: the first reliable message to a connected client.
///
/// # Safety
/// Run on the host thread. The connected client's socket, message and edict
/// must remain live through all writes. The loaded map must retain its VM,
/// strings, precaches and model data with the selected target's layout.
#[no_mangle]
pub unsafe extern "C" fn SV_SendServerinfo(client: *mut ServerClient) {
    // SAFETY: The connected client has an initialized reliable message.
    let msg = unsafe { &raw mut (*client).message };
    // SAFETY: Write the opcode before reading the live progs checksum.
    let crc = unsafe {
        MSG_WriteByte(msg, SVC_PRINT);
        pr_crc
    };
    let mut message = [0u8; 2048];
    banner(&mut message, crc);
    // SAFETY: The banner is a local terminated string; read the socket
    // and protocol only after it has been copied into the client message.
    let (netconnection, proto) = unsafe {
        MSG_WriteString(msg, message.as_ptr().cast::<c_char>());
        ((*client).netconnection.cast(), sv_protocol)
    };

    // SAFETY: The socket stays connected through all three queries. Preserve
    // the C call order, including the protocol lookup between the first two.
    let (kind, name, datagram, reliable) = unsafe {
        let kind = if NET_IsLocalConnection(netconnection) != 0 { c"local" } else { c"remote" };
        let name = SV_ProtocolName(proto);
        let datagram = if NET_IsLocalConnection(netconnection) != 0 {
            NET_MaxUnreliableMessage(netconnection)
        } else {
            SV_MaxDatagram()
        };
        let reliable = if NET_IsLocalConnection(netconnection) != 0 {
            crate::net_loop_h2::NET_MAXMESSAGE as c_int
        } else {
            SV_MaxReliableMessage()
        };
        (kind, name, datagram, reliable)
    };
    // SAFETY: The server uses a validated protocol. Names have static storage
    // and the remaining format arguments are C ints.
    unsafe {
        CON_Printf(
            PRINT_DEVEL,
            c"%s: %s, protocol %i (%s), datagram %i, reliable %i\n".as_ptr(),
            c"SV_SendServerinfo".as_ptr(), kind.as_ptr(), proto, name, datagram, reliable,
        );
    }

    // SAFETY: Only raw pointers cross the writes. Read the cvars afterwards
    // since a callback can change them.
    let competitive = unsafe {
        MSG_WriteByte(msg, SVC_SERVERINFO);
        MSG_WriteLong(msg, proto);
        MSG_WriteByte(msg, svs.maxclients);
        coop.integer == 0 && deathmatch.integer != 0
    };
    if competitive {
        // SAFETY: The host supplies the live king-of-hill slot on newer protocols.
        unsafe {
            MSG_WriteByte(msg, GAME_DEATHMATCH);
            if proto > PROTOCOL_RAVEN_111 {
                MSG_WriteShort(msg, crate::sv_settings_h2::sv_kingofhill);
            }
        }
    } else {
        // SAFETY: The client message remains writable.
        unsafe { MSG_WriteByte(msg, GAME_COOP) };
    }

    // SAFETY: The title and each name belong to the loaded map. Both
    // precache bounds are the corresponding fixed array lengths.
    unsafe {
        MSG_WriteString(msg, SV_GetLevelname());
        send_precache(msg, (&raw const sv.map.model_precache).cast(), MAX_MODELS);
        send_precache(msg, (&raw const sv.map.sound_precache).cast(), MAX_SOUNDS);
    }
    if proto >= PROTOCOL_UH2_114 {
        // SAFETY: The target's model layout and the item array are live.
        unsafe { send_extensions(msg) };
    }

    // SAFETY: Music names and the skybox are terminated map fields, disjoint
    // from the message. Read the track twice as the original writer does.
    unsafe {
        MSG_WriteByte(msg, SVC_CDTRACK);
        MSG_WriteByte(msg, sv.map.cd_track as c_int);
        MSG_WriteByte(msg, sv.map.cd_track as c_int);
        MSG_WriteByte(msg, SVC_MIDI_NAME);
        MSG_WriteString(msg, (&raw const sv.map.midi_name).cast());
        if proto >= PROTOCOL_UQE_113 {
            MSG_WriteByte(msg, SVC_MOD_NAME);
            MSG_WriteString(msg, (&raw const sv.map.mod_name).cast());
            MSG_WriteByte(msg, SVC_SKYBOX);
            MSG_WriteString(msg, (&raw const sv.map.skybox).cast());
        }
    }

    // SAFETY: The client's edict is in the VM arena, with a positive stride.
    let (edict, edicts, stride) = unsafe {
        MSG_WriteByte(msg, SVC_SETVIEW);
        ((*client).edict, sv.map.edicts, crate::server_client_h2::pr_edict_size as usize)
    };
    let view = ((edict as usize - edicts as usize) / stride) as c_int;
    // SAFETY: Complete the message before publishing the new signon state.
    // Prespawn restarts from zero; discard any previous map's pending list.
    unsafe {
        MSG_WriteShort(msg, view);
        MSG_WriteByte(msg, SVC_SIGNONNUM);
        MSG_WriteByte(msg, 1);
        (*client).sendsignon = 1;
        (*client).spawned = 0;
        (*client).signon_buffer = -1;
    }
}

/// SV_ConnectClient: initialize a client_t for a new net connection.
/// Private: only SV_CheckForNewClients calls it.
///
/// # Safety
/// `clientnum` must be a free slot with a new socket, corresponding VM
/// edict and frame state. The server must be ready to send map information.
unsafe fn sv_connect_client(clientnum: c_int) {
    // SAFETY: The reserved client slot contains the accepted socket.
    let client = unsafe { svs.clients.add(clientnum as usize) };
    // SAFETY: The socket retains its terminated address during the print.
    unsafe {
        CON_Printf(
            PRINT_DEVEL,
            c"Client %s connected\n".as_ptr(),
            NET_QSocketGetAddressString((*client).netconnection.cast()),
        );
    }

    let edictnum = clientnum + 1;
    // SAFETY: Slots 1..=maxclients follow the world at the VM's byte stride.
    let ent = unsafe {
        sv.map.edicts.byte_add(edictnum as usize * crate::server_client_h2::pr_edict_size as usize)
    };
    let name = c"unconnected".to_bytes_with_nul();
    // SAFETY: This slot is exclusively reserved. Its scalar and raw pointer
    // fields accept zero. Preserve the socket and only saved-game parms;
    // the literal with its terminator fits the 32-byte name.
    let saved = unsafe {
        let netconnection = (*client).netconnection;
        let saved = (sv.loadgame != 0).then(|| (*client).spawn_parms);
        core::ptr::write_bytes(client, 0, 1);
        (*client).send_all_v = 1;
        (*client).netconnection = netconnection;
        core::ptr::copy_nonoverlapping(name.as_ptr(), (&raw mut (*client).name).cast(), name.len());
        (*client).active = 1;
        (*client).spawned = 0;
        (*client).signon_buffer = -1;
        (*client).edict = ent;
        saved
    };

    // SAFETY: The map owns the page pool; both client buffers have exactly
    // NET_MAXMESSAGE bytes and remain at these addresses across map changes.
    unsafe {
        (*client).ex_inventory = SV_ClientInventoryPage(clientnum);
        let msg = &raw mut (*client).message;
        SZ_Init(msg, (&raw mut (*client).msgbuf).cast(), crate::net_loop_h2::NET_MAXMESSAGE as c_int);
        (*msg).allowoverflow = 1;
        SZ_Init(
            &raw mut (*client).datagram,
            (&raw mut (*client).datagram_buf).cast(),
            crate::net_loop_h2::NET_MAXMESSAGE as c_int,
        );
    }

    // SAFETY: The map allocates one numeric frame history per client.
    unsafe { core::ptr::write_bytes(sv.map.states.add(clientnum as usize), 0, 1) };

    if let Some(parms) = saved {
        // SAFETY: Restore the private slot after clearing its frame history.
        unsafe { (*client).spawn_parms = parms };
    }
    // SAFETY: Socket, edict, buffers, and inventory are now installed.
    unsafe { SV_SendServerinfo(client) };
}

/// SV_CheckForNewClients: accept pending sockets into free client slots.
/// #[no_mangle]: called from host.c and HexenWorld's host.c.
///
/// # Safety
/// Run on the host thread with network dispatch active, a stable client
/// array and a loaded map with edict and frame storage for every slot.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckForNewClients() {
    // SAFETY: The host retains these slots throughout the accept loop.
    let (clients, maxclients) = unsafe { (svs.clients, svs.maxclients) };
    loop {
        // SAFETY: Poll the initialized host network drivers synchronously.
        let ret = unsafe { NET_CheckNewConnections() };
        if ret.is_null() {
            break;
        }
        let mut i = 0;
        while i < maxclients {
            // SAFETY: i is below the live client count.
            if unsafe { (*clients.add(i as usize)).active } == 0 {
                break;
            }
            i += 1;
        }
        if i == maxclients {
            // SAFETY: The format consumes one static function name.
            unsafe { Sys_Error(c"%s: no free clients".as_ptr(), c"SV_CheckForNewClients".as_ptr()) };
        }
        // SAFETY: The search found a free slot. Install the new socket
        // before initializing it and count it only once initialization returns.
        unsafe {
            (*clients.add(i as usize)).netconnection = ret.cast();
            sv_connect_client(i);
            net_activeconnections += 1;
        }
    }
}

/// SV_ModelIndex: the precache index of a model name, 0 for NULL, empty,
/// or not precached (with a console line naming the miss).
///
/// # Safety
/// `name` is null or a terminated string readable through any diagnostic.
/// The host must retain the map's model precache and its terminated names.
#[no_mangle]
pub unsafe extern "C" fn SV_ModelIndex(name: *const c_char) -> c_int {
    // SAFETY: The map supplies MAX_MODELS slots and lookup stops at null.
    let index = unsafe {
        model_index::lookup(name, (&raw const sv.map.model_precache).cast(), MAX_MODELS as c_int)
    };
    if let Some(i) = index {
        i
    } else {
        // SAFETY: A miss is necessarily a nonempty live string.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: model %s not precached\n".as_ptr(),
                c"SV_ModelIndex".as_ptr(),
                name,
            );
        }
        0
    }
}

/// The QC paths are ambientsound,
/// makestatic and MSG_INIT. An oversized record is a system, not host, error.
#[repr(C)]
pub enum ReserveResult {
    Ok,
    TooLarge,
    Full,
}

/// # Safety
/// Run on the host thread with a live signon cursor and protocol settings.
#[cfg_attr(not(feature = "engine_storage"), export_name = "SvMain_TryReserveSignonSpace")]
unsafe extern "C" fn try_reserve(length: c_int) -> ReserveResult {
    // SAFETY: The active protocol and dialect belong to this host.
    let js = unsafe { js_protocol19() };
    if length > SIGNON_SIZE as c_int - signon_trailer(js) {
        return ReserveResult::TooLarge;
    }
    // SAFETY: The record fits a fresh buffer, including its protocol trailer.
    if unsafe { reserve_signon_space(length, js) } {
        ReserveResult::Ok
    } else {
        ReserveResult::Full
    }
}

/// # Safety
/// Use the host thread's va ring; consume the result before it wraps.
unsafe fn signon_full() -> *const c_char {
    // SAFETY: Both limits are promoted C ints matching the two %d fields.
    unsafe {
        va(
            c"Too much signon data for this map: %d buffers of %d bytes are full.  Raise MAX_SIGNON_BUFFERS (server.h) or cut static entities / ambient sounds.".as_ptr(),
            SIGNON_BUFFERS as c_int,
            SIGNON_SIZE as c_int,
        )
    }
}

crate::vm_export!(SV_ReserveSignonSpace, SV_TryReserveSignonSpace, reserve_record(length: c_int));
/// # Safety
/// The VM host must own the map's signon state and its error boundary.
unsafe fn reserve_record(length: c_int) -> crate::vm_callback::VmResult<()> {
    // SAFETY: The VM requests space on the live signon cursor.
    match unsafe { try_reserve(length) } {
        ReserveResult::Ok => Ok(()),
        // SAFETY: Two C ints match the fatal diagnostic.
        ReserveResult::TooLarge => unsafe {
            Sys_Error(
                c"SV_ReserveSignonSpace: %d byte record does not fit a %d byte signon buffer".as_ptr(),
                length,
                SIGNON_SIZE as c_int,
            )
        },
        // SAFETY: Consume the va diagnostic immediately at the VM boundary.
        ReserveResult::Full => unsafe { crate::vm_callback::host_error(signon_full()) },
    }
}

// The final reliable packet also has to fit svc_signonnum and its byte.
#[forbid(unsafe_code)]
fn signon_trailer(js: bool) -> c_int {
    if js { 2 } else { 0 }
}

#[forbid(unsafe_code)]
fn signon_slot(used: c_int, capacity: c_int, sealed: c_int, length: c_int, js: bool) -> Option<c_int> {
    if used + length <= capacity - signon_trailer(js) {
        Some(sealed)
    } else if sealed + 1 < SIGNON_BUFFERS as c_int {
        Some(sealed + 1)
    } else {
        None
    }
}

/// Reserve one record known to fit an empty buffer. On exhaustion do not
/// seal the current buffer or advance the cursor.
///
/// # Safety
/// The map's filling buffer must be initialized at a valid signon index.
/// The host must own the cursor and the record must fit an empty buffer.
unsafe fn reserve_signon_space(length: c_int, js: bool) -> bool {
    // SAFETY: Read the live cursor without borrowing its backing array.
    let (signon, used, capacity, sealed) = unsafe {
        (&raw mut sv.map.signon, sv.map.signon.cursize, sv.map.signon.maxsize, sv.map.num_signon_buffers)
    };
    let Some(slot) = signon_slot(used, capacity, sealed, length, js) else {
        return false;
    };
    if slot == sealed {
        return true;
    }
    // SAFETY: Both slots are in bounds. Seal before binding the cursor to
    // the next disjoint SIGNON_SIZE-byte array, whose address is stable.
    unsafe {
        sv.map.signon_size[sealed as usize] = used;
        sv.map.num_signon_buffers = slot;
        SZ_Init(signon, (&raw mut sv.map.signon_bufs[slot as usize]).cast(), SIGNON_SIZE as c_int);
        (*signon).name = c"sv.signon".as_ptr();
    }
    true
}

/// # Safety
/// Dispatch on the command thread. A remote command requires a current
/// connected client, live argv and an initialized map signon list.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_PreSpawn_f() {
    use crate::cmd::{Cmd_Argv, SRC_COMMAND};
    use crate::server_client_h2::host_client;
    // SAFETY: Only remote commands have a current host_client.
    if unsafe { cmd_source } == SRC_COMMAND {
        // SAFETY: Literal diagnostic without arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"prespawn is not valid from the console\n".as_ptr()) };
        return;
    }
    // SAFETY: Dispatch selected a live remote client.
    if unsafe { (*host_client).spawned } != 0 {
        // SAFETY: Literal diagnostic without arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"prespawn not valid -- already spawned\n".as_ptr()) };
        return;
    }
    // SAFETY: Cmd_Argv returns a terminated word or the empty string.
    let printcmds = unsafe { strcmp(Cmd_Argv(1), c"printcmds".as_ptr()) == 0 };
    // SAFETY: Start at the first signon slot with the current client's
    // writable reliable message. No borrow crosses the send.
    unsafe {
        (*host_client).printcmds = printcmds as i32;
        (*host_client).signon_buffer = 0;
        SV_SendSignonBuffer(host_client);
    }
}

/// # Safety
/// Run under the host command boundary. Remote dispatch supplies a current
/// client and a live VM, restoring the client on successful callback return.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_Begin_f() {
    use crate::server_client_h2::host_client;
    extern "C" {
        fn PR_RestoreTorchSound();
    }
    // SAFETY: The dispatcher owns the command source.
    if unsafe { cmd_source } == crate::cmd::SRC_COMMAND {
        // SAFETY: Literal diagnostic without arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"begin is not valid from the console\n".as_ptr()) };
        return;
    }
    // Sound restoration may abort through the VM. Return to the C command
    // boundary before propagating the error and never publish a partial spawn.
    // SAFETY: The active VM supports the guarded sound callback.
    if unsafe { crate::vm_callback::invoke(PR_RestoreTorchSound) }.is_ok() {
        // SAFETY: Reacquire the dispatch client's pointer after reentry.
        unsafe { (*host_client).spawned = 1 };
    }
}

/// SV_SendSignonBuffer: hand a client the next signon buffer it is owed,
/// or the signon-stage marker once the last one has gone.
/// #[no_mangle]: called from SV_SendClientMessages (slice C) and
/// Host_PreSpawn_f.
///
/// # Safety
/// The host must retain `client`, its writable reliable buffer, and the map's
/// signon list with valid lengths for all sealed and filling buffers.
#[no_mangle]
pub unsafe extern "C" fn SV_SendSignonBuffer(client: *mut ServerClient) {
    // SAFETY: The list contains the sealed slots and the one being filled.
    let (msg, i, sealed) = unsafe {
        (&raw mut (*client).message, (*client).signon_buffer, sv.map.num_signon_buffers)
    };
    if i < 0 || i > sealed {
        // SAFETY: Invalidate the cursor without indexing the list.
        unsafe { (*client).signon_buffer = -1 };
        return;
    }
    // SAFETY: i is a live slot. Its recorded length (or the active cursor)
    // bounds a disjoint copy into the client's message.
    unsafe {
        let size = if i < sealed { sv.map.signon_size[i as usize] } else { sv.map.signon.cursize };
        SZ_Write(msg, (&raw const sv.map.signon_bufs[i as usize]).cast::<c_void>(), size);
    }
    // SAFETY: Re-read the filling index after the sizebuf call.
    if i < unsafe { sv.map.num_signon_buffers } {
        // SAFETY: The next slot exists and the client remains live.
        unsafe { (*client).signon_buffer = i + 1 };
    } else {
        // SAFETY: Mark the cursor complete before sending its final stage.
        unsafe {
            (*client).signon_buffer = -1;
            MSG_WriteByte(msg, SVC_SIGNONNUM);
            MSG_WriteByte(msg, 2);
        }
    }
    // SAFETY: Publish only after the complete buffer and any trailer.
    unsafe { (*client).sendsignon = 1 };
}

// A float-angle record and the final trailer fit in an empty buffer.
const _: () = assert!(SIGNON_SIZE >= 29 + 2);

#[forbid(unsafe_code)]
fn baseline_fields(b: &mut crate::edict_h2::EntityState, vars: &crate::edict_h2::EntVars) {
    b.origin = vars.origin;
    b.angles = vars.angles;
    b.frame = cvt_c(vars.frame) as u8;
    b.skin = cvt_c(vars.skin) as u8;
    b.scale = percent_byte(vars.scale) as u8;
    b.drawflags = cvt_c(vars.drawflags) as u8;
    b.abslight = light_byte(vars.abslight) as u8;
}

/// SV_CreateBaseline: per-entity baselines for every non-free edict with
/// a model. Return NULL on success; consume any diagnostic before the next va call.
///
/// # Safety
/// During spawn the host must retain the initialized VM edict arena, field
/// and string tables, model precache and writable map signon buffers.
#[no_mangle]
pub unsafe extern "C" fn SvMain_TryCreateBaseline() -> *const c_char {
    // SAFETY: The protocol and fixed precache array belong to this map.
    let js = unsafe { js_protocol19() };
    if js && unsafe { !sv.map.model_precache[512].is_null() } {
        return c"jsHexen2 protocol 19 supports only 511 model precaches".as_ptr();
    }
    // SAFETY: Snapshot only addresses and bounds. The VM's runtime stride
    // accounts for game-specific fields after each fixed edict prefix.
    let (signon, edicts, edict_size, num_edicts, maxclients) = unsafe {
        (
            &raw mut sv.map.signon, sv.map.edicts, crate::server_client_h2::pr_edict_size as usize,
            sv.map.num_edicts, svs.maxclients,
        )
    };
    for entnum in 0..num_edicts {
        // SAFETY: The arena contains num_edicts slots at this byte stride.
        let svent = unsafe { edicts.byte_add(entnum as usize * edict_size) };
        // SAFETY: Free edicts need not contain any initialized entity fields.
        if unsafe { (*svent).free != 0 } {
            continue;
        }
        // SAFETY: The live edict has disjoint baseline and VM variable fields.
        let (b, vars) = unsafe { (&raw mut (*svent).baseline, &raw const (*svent).v) };
        if entnum > maxclients && unsafe { (*vars).modelindex == 0.0 } {
            continue;
        }
        // SAFETY: Borrow these fields only for the scalar conversions, never
        // through field lookup, precache diagnostics or a message write.
        unsafe { baseline_fields(&mut *b, &*vars) };
        // SAFETY: Lookup on a live edict returns null or its readable float field.
        let val = unsafe { GetEdictFieldValue(svent.cast(), c"alpha".as_ptr()) };
        let alpha = if val.is_null() {
            ENTALPHA_DEFAULT as u8
        } else {
            // SAFETY: The returned field is still live; no callback intervened.
            entalpha_encode(ENTALPHA_DEFAULT, unsafe { *val })
        };
        let player = entnum > 0 && entnum <= maxclients;
        // SAFETY: The baseline stays writable during spawn. Install alpha and
        // colormap before looking up a non-player's model using its VM string.
        unsafe {
            (*b).alpha = alpha;
            (*b).colormap = if player { entnum as u8 } else { 0 };
            (*b).modelindex = if player { 0 } else { SV_ModelIndex(PR_GetString((*vars).model)) as i16 };
            (*b).clear_count = [99; 32];
        }

        // SAFETY: Both the native reservation and float-angle record fit a
        // fresh buffer including the trailer, as asserted above.
        if !unsafe { reserve_signon_space(if js { 29 } else { 24 }, js) } {
            // SAFETY: Return the va diagnostic directly to the spawn caller.
            return unsafe { signon_full() };
        }
        // SAFETY: Re-read the stored baseline after reservation. The two
        // three-float fields stay live and disjoint from the signon message.
        unsafe {
            baseline::write(
                signon, SVC_SPAWNBASELINE, entnum, (*b).modelindex as u16 as c_int,
                [(*b).frame, (*b).colormap, (*b).skin, (*b).scale, (*b).drawflags, (*b).abslight].map(c_int::from),
                (&raw const (*b).origin).cast(), (&raw const (*b).angles).cast(),
                |a| write_angle(signon, a, js),
            );
        }
    }
    core::ptr::null()
}

crate::vm_export!(SV_SendReconnect, SV_TrySendReconnect, send_reconnect());
/// SV_SendReconnect: tell all clients the server is changing levels.
///
/// # Safety
/// The host must have active network dispatch and, for a listen server,
/// a live command interpreter and VM error boundary.
pub(crate) unsafe fn send_reconnect() -> crate::vm_callback::VmResult<()> {
    let mut data = [0u8; 128];
    let mut msg = SizeBufC {
        allowoverflow: 0,
        overflowed: 0,
        data: data.as_mut_ptr(),
        maxsize: data.len() as c_int,
        cursize: 0,
        name: core::ptr::null(),
    };
    // SAFETY: The local sizebuf owns 128 disjoint bytes for this short
    // command. The network call consumes it synchronously without retaining it.
    unsafe {
        MSG_WriteChar(&raw mut msg, SVC_STUFFTEXT);
        MSG_WriteString(&raw mut msg, c"reconnect\n".as_ptr());
        let _ = NET_SendToAll(&raw mut msg, 5.0);
    }
    // The C's `#if !defined(SERVERONLY)` listen-server arm: the local
    // client runs Host_Reconnect_f synchronously here, instead of only
    // through the loopback stufftext on its next frame (loading plaque
    // and cls.signon reset before the spawn, not after).  h2ded's
    // isDedicated is always true, so this is dead there -- exactly where
    // the C's #if removed it -- and the SERVERONLY harness never takes
    // it either.
    // SAFETY: Read the host mode after network dispatch returns.
    if unsafe { isDedicated } == 0 {
        // SAFETY: Execute a static command with the live source. No engine
        // borrow crosses possible synchronous command reentry.
        unsafe {
            #[cfg(feature = "cmd")]
            crate::cmd::execute_string(c"reconnect\n".as_ptr(), cmd_source)?;
            #[cfg(not(feature = "cmd"))]
            Cmd_ExecuteString(c"reconnect\n".as_ptr(), cmd_source);
        }
    }
    Ok(())
}
