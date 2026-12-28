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

#[cfg(feature = "engine_storage")]
unsafe fn send_text(client: *mut ServerClient, opcode: c_int, text: *const c_char) {
    let message = &raw mut (*client).message;
    MSG_WriteByte(message, opcode);
    MSG_WriteString(message, text);
}

#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn print_client(client: *mut ServerClient, text: *const c_char) {
    send_text(client, SVC_PRINT, text);
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_PrintClient(text: *const c_char) {
    print_client(crate::server_client_h2::host_client, text);
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_StuffClient(text: *const c_char) {
    send_text(crate::server_client_h2::host_client, SVC_STUFFTEXT, text);
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_PrintAll(text: *const c_char) {
    for i in 0..svs.maxclients {
        let client = svs.clients.add(i as usize);
        if (*client).active != 0 && (*client).spawned != 0 {
            print_client(client, text);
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
#[no_mangle]
pub unsafe extern "C" fn SvMainConnect_TestFmt42(buf: *mut u8, v: c_double) -> usize {
    let n = fmt_4_2f(core::slice::from_raw_parts_mut(buf, 32), v);
    *buf.add(n) = 0;
    n
}
#[no_mangle]
pub unsafe extern "C" fn SvMainConnect_TestFmtInt(buf: *mut u8, v: c_int) -> usize {
    let n = fmt_int(core::slice::from_raw_parts_mut(buf, 12), v);
    *buf.add(n) = 0;
    n
}
#[no_mangle]
pub unsafe extern "C" fn SvMainConnect_TestFmt02d(buf: *mut u8, v: c_int) -> usize {
    let n = fmt_02d(core::slice::from_raw_parts_mut(buf, 12), v);
    *buf.add(n) = 0;
    n
}

/// The name for the selected server wire format, or NULL for an unknown number.
#[no_mangle]
pub unsafe extern "C" fn SV_ProtocolName(protocol: c_int) -> *const c_char {
    if protocol == PROTOCOL_RAVEN_111 {
        c"Raven/H2/1.11".as_ptr()
    } else if is_js19(protocol) {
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

/// SV_SignonBufferCount: the sealed buffers plus the one being filled.
#[inline(always)]
unsafe fn signon_buffer_count() -> c_int {
    sv.map.num_signon_buffers + 1
}

/// SV_SignonBufferSize: sealed buffers read sv.signon_size[i]; the filling
/// buffer's length is sv.signon.cursize.
#[inline(always)]
unsafe fn signon_buffer_size(i: c_int) -> c_int {
    if i < sv.map.num_signon_buffers {
        sv.map.signon_size[i as usize]
    } else {
        sv.map.signon.cursize
    }
}

/// SV_SendServerinfo: the first reliable message to a connected client.
#[no_mangle]
pub unsafe extern "C" fn SV_SendServerinfo(client: *mut ServerClient) {
    let msg = &raw mut (*client).message;

    MSG_WriteByte(msg, SVC_PRINT);
    // sprintf(message, "%c\nVERSION %4.2f SERVER (%i CRC)", 2,
    //         ENGINE_VERSION, pr_crc)
    let mut message = [0u8; 2048];
    let mut n = 0;
    message[n] = 2;
    n += 1;
    n += write_str(&mut message[n..], b"\nVERSION ");
    n += fmt_4_2f(&mut message[n..], ENGINE_VERSION);
    n += write_str(&mut message[n..], b" SERVER (");
    n += fmt_int(&mut message[n..], pr_crc as c_int);
    n += write_str(&mut message[n..], b" CRC)");
    message[n] = 0;
    MSG_WriteString(msg, message.as_ptr().cast::<c_char>());

    // Con_DPrintf ("%s: %s, protocol %i (%s), datagram %i, reliable %i\n", ...)
    // The C evaluates NET_IsLocalConnection three times; the harness's
    // call log records every stub call, so this does too.
    let netconnection = (*client).netconnection.cast();
    let proto = sv_protocol;
    CON_Printf(
        PRINT_DEVEL,
        c"%s: %s, protocol %i (%s), datagram %i, reliable %i\n".as_ptr(),
        c"SV_SendServerinfo".as_ptr(),
        if NET_IsLocalConnection(netconnection) != 0 {
            c"local".as_ptr()
        } else {
            c"remote".as_ptr()
        },
        proto,
        SV_ProtocolName(proto),
        if NET_IsLocalConnection(netconnection) != 0 {
            NET_MaxUnreliableMessage(netconnection)
        } else {
            SV_MaxDatagram()
        },
        if NET_IsLocalConnection(netconnection) != 0 {
            crate::net_loop_h2::NET_MAXMESSAGE as c_int
        } else {
            SV_MaxReliableMessage()
        },
    );

    MSG_WriteByte(msg, SVC_SERVERINFO);
    MSG_WriteLong(msg, proto);
    MSG_WriteByte(msg, svs.maxclients);

    if coop.integer == 0 && deathmatch.integer != 0 {
        MSG_WriteByte(msg, GAME_DEATHMATCH);
        if proto > PROTOCOL_RAVEN_111 {
            MSG_WriteShort(msg, crate::sv_settings_h2::sv_kingofhill);
        }
    } else {
        MSG_WriteByte(msg, GAME_COOP);
    }

    // send full levelname
    MSG_WriteString(msg, SV_GetLevelname());

    // The precache walks rely on the NULL terminator; a completely full
    // array stops at MAX_MODELS/MAX_SOUNDS, as the C's `i <` guard does.
    let model_precache = (&raw const sv.map.model_precache).cast::<*const c_char>();
    let mut i = 1;
    while i < MAX_MODELS as c_int {
        let s = *model_precache.add(i as usize);
        if s.is_null() {
            break;
        }
        MSG_WriteString(msg, s);
        i += 1;
    }
    MSG_WriteByte(msg, 0);

    let sound_precache = (&raw const sv.map.sound_precache).cast::<*const c_char>();
    i = 1;
    while i < MAX_SOUNDS as c_int {
        let s = *sound_precache.add(i as usize);
        if s.is_null() {
            break;
        }
        MSG_WriteString(msg, s);
        i += 1;
    }
    MSG_WriteByte(msg, 0);

    if proto >= PROTOCOL_UH2_114 {
        // Only GL builds send model effects.
        let models = (&raw mut sv.map.models).cast::<*mut u8>();
        i = 1;
        while i < MAX_MODELS as c_int {
            let s = *model_precache.add(i as usize);
            if s.is_null() {
                break;
            }
            if matches!(MODEL_KIND, Kind::Gl) {
                let model = (*models.add(i as usize)).cast::<GlModel>();
                if !model.is_null() && GlModel::flags(model) != 0 {
                    MSG_WriteString(msg, s);
                    MSG_WriteShort(msg, GlModel::flags(model));
                    let glow = (&raw const (*model).glow).cast::<f32>();
                    MSG_WriteFloat(msg, *glow.add(0));
                    MSG_WriteFloat(msg, *glow.add(1));
                    MSG_WriteFloat(msg, *glow.add(2));
                    MSG_WriteFloat(msg, *glow.add(3));
                }
            }
            i += 1;
        }
        MSG_WriteByte(msg, 0);

        // send inventory extension info: only new/changed artifacts
        let num_ex_items = sv.map.num_ex_items;
        let ex_items = sv.map.ex_items;
        let mut tmp = [0u8; 64];
        i = 0;
        while i < num_ex_items {
            let item = ex_items.add(i as usize);
            let id = (*item).id;
            let icon = (&raw const (*item).icon).cast::<c_char>();
            // va("gfx/arti%02d.lmp", id)
            let mut n = write_str(&mut tmp, b"gfx/arti");
            n += fmt_02d(&mut tmp[n..], id);
            n += write_str(&mut tmp[n..], b".lmp");
            tmp[n] = 0;
            if strcmp(tmp.as_ptr().cast::<c_char>(), icon) == 0 || id > 15 {
                MSG_WriteByte(msg, id);
                MSG_WriteString(msg, icon);
            }
            i += 1;
        }
        MSG_WriteByte(msg, 0);
    }

    // send music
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

    // set view
    MSG_WriteByte(msg, SVC_SETVIEW);
    let edict = (*client).edict.cast::<u8>();
    let edicts = sv.map.edicts.cast::<u8>();
    let edict_size = crate::server_client_h2::pr_edict_size as usize;
    MSG_WriteShort(msg, ((edict as usize - edicts as usize) / edict_size) as c_int);

    MSG_WriteByte(msg, SVC_SIGNONNUM);
    MSG_WriteByte(msg, 1);

    (*client).sendsignon = 1;
    (*client).spawned = 0;
    // Void anything the previous map's signon list still owed this client
    // (uhexen2-z5wt): prespawn restarts the list from 0.
    (*client).signon_buffer = -1;
}

/// SV_ConnectClient: initialize a client_t for a new net connection.
/// Private: only SV_CheckForNewClients calls it.
unsafe fn sv_connect_client(clientnum: c_int) {
    let clients = svs.clients;
    let client = clients.add(clientnum as usize);

    CON_Printf(
        PRINT_DEVEL,
        c"Client %s connected\n".as_ptr(),
        NET_QSocketGetAddressString((*client).netconnection.cast()),
    );

    let edictnum = clientnum + 1;
    let ent = sv.map.edicts.cast::<u8>().add(edictnum as usize * crate::server_client_h2::pr_edict_size as usize);

    // set up the client_t: netconnection always survives the memset,
    // spawn_parms only when loading a game.
    let netconnection = (*client).netconnection;
    let saved = (sv.loadgame != 0).then(|| (*client).spawn_parms);
    core::ptr::write_bytes(client, 0, 1);
    (*client).send_all_v = 1;
    (*client).netconnection = netconnection;

    // strcpy (client->name, "unconnected")
    let name = c"unconnected".to_bytes_with_nul();
    core::ptr::copy_nonoverlapping(name.as_ptr(), (&raw mut (*client).name).cast(), name.len());
    (*client).active = 1;
    (*client).spawned = 0;
    (*client).signon_buffer = -1;
    (*client).edict = ent.cast();

    (*client).ex_inventory = SV_ClientInventoryPage(clientnum);

    let msg = &raw mut (*client).message;
    SZ_Init(
        msg,
        (&raw mut (*client).msgbuf).cast(),
        crate::net_loop_h2::NET_MAXMESSAGE as c_int,
    );
    (*msg).allowoverflow = 1; // we can catch it
    SZ_Init(
        &raw mut (*client).datagram,
        (&raw mut (*client).datagram_buf).cast(),
        crate::net_loop_h2::NET_MAXMESSAGE as c_int,
    );

    core::ptr::write_bytes(sv.map.states.add(clientnum as usize), 0, 1);

    if let Some(parms) = saved {
        (*client).spawn_parms = parms;
    }
    SV_SendServerinfo(client);
}

/// SV_CheckForNewClients: accept pending sockets into free client slots.
/// #[no_mangle]: called from host.c and HexenWorld's host.c.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckForNewClients() {
    let clients = svs.clients;
    let maxclients = svs.maxclients;
    loop {
        let ret = NET_CheckNewConnections();
        if ret.is_null() {
            break;
        }
        let mut i = 0;
        while i < maxclients {
            if (*clients.add(i as usize)).active == 0 {
                break;
            }
            i += 1;
        }
        if i == maxclients {
            Sys_Error(
                c"%s: no free clients".as_ptr(),
                c"SV_CheckForNewClients".as_ptr(),
            );
        }
        let client = clients.add(i as usize);
        (*client).netconnection = ret.cast();
        sv_connect_client(i);
        net_activeconnections += 1;
    }
}

/// SV_ModelIndex: the precache index of a model name, 0 for NULL, empty,
/// or not precached (with a console line naming the miss).
#[no_mangle]
pub unsafe extern "C" fn SV_ModelIndex(name: *const c_char) -> c_int {
    if let Some(i) = model_index::lookup(name, (&raw const sv.map.model_precache).cast::<*const c_char>(), MAX_MODELS as c_int) {
        i
    } else {
        CON_Printf(
            PRINT_NORMAL,
            c"%s: model %s not precached\n".as_ptr(),
            c"SV_ModelIndex".as_ptr(),
            name,
        );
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

#[cfg_attr(not(feature = "engine_storage"), export_name = "SvMain_TryReserveSignonSpace")]
unsafe extern "C" fn try_reserve(length: c_int) -> ReserveResult {
    let js = js_protocol19();
    if length > SIGNON_SIZE as c_int - signon_trailer(js) {
        return ReserveResult::TooLarge;
    }
    if reserve_signon_space(length, js) {
        ReserveResult::Ok
    } else {
        ReserveResult::Full
    }
}

unsafe fn signon_full() -> *const c_char {
    va(
        c"Too much signon data for this map: %d buffers of %d bytes are full.  Raise MAX_SIGNON_BUFFERS (server.h) or cut static entities / ambient sounds.".as_ptr(),
        SIGNON_BUFFERS as c_int,
        SIGNON_SIZE as c_int,
    )
}

crate::vm_export!(SV_ReserveSignonSpace, SV_TryReserveSignonSpace, reserve_record(length: c_int));
unsafe fn reserve_record(length: c_int) -> crate::vm_callback::VmResult<()> {
    match try_reserve(length) {
        ReserveResult::Ok => Ok(()),
        ReserveResult::TooLarge => Sys_Error(
            c"SV_ReserveSignonSpace: %d byte record does not fit a %d byte signon buffer".as_ptr(),
            length,
            SIGNON_SIZE as c_int,
        ),
        ReserveResult::Full => crate::vm_callback::host_error(signon_full()),
    }
}

// The final reliable packet also has to fit svc_signonnum and its byte.
fn signon_trailer(js: bool) -> c_int {
    if js { 2 } else { 0 }
}

/// Reserve one record known to fit an empty buffer. On exhaustion do not
/// seal the current buffer or advance the cursor.
unsafe fn reserve_signon_space(length: c_int, js: bool) -> bool {
    let signon = &raw mut sv.map.signon;
    if (*signon).cursize + length <= (*signon).maxsize - signon_trailer(js) {
        return true;
    }
    if sv.map.num_signon_buffers + 1 >= SIGNON_BUFFERS as c_int {
        return false;
    }
    sv.map.signon_size[sv.map.num_signon_buffers as usize] = (*signon).cursize;
    sv.map.num_signon_buffers += 1;
    SZ_Init(
        signon,
        (&raw mut sv.map.signon_bufs[sv.map.num_signon_buffers as usize]).cast(),
        SIGNON_SIZE as c_int,
    );
    (*signon).name = c"sv.signon".as_ptr();
    true
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_PreSpawn_f() {
    use crate::cmd::{Cmd_Argv, SRC_COMMAND};
    use crate::server_client_h2::host_client;
    if cmd_source == SRC_COMMAND {
        CON_Printf(PRINT_NORMAL, c"prespawn is not valid from the console\n".as_ptr());
        return;
    }
    if (*host_client).spawned != 0 {
        CON_Printf(PRINT_NORMAL, c"prespawn not valid -- already spawned\n".as_ptr());
        return;
    }
    (*host_client).printcmds = (strcmp(Cmd_Argv(1), c"printcmds".as_ptr()) == 0) as i32;
    (*host_client).signon_buffer = 0;
    SV_SendSignonBuffer(host_client);
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_Begin_f() {
    use crate::server_client_h2::host_client;
    extern "C" {
        fn PR_RestoreTorchSound();
    }
    if cmd_source == crate::cmd::SRC_COMMAND {
        CON_Printf(PRINT_NORMAL, c"begin is not valid from the console\n".as_ptr());
        return;
    }
    // Sound restoration may abort through the VM. Return to the C command
    // boundary before propagating the error and never publish a partial spawn.
    if crate::vm_callback::invoke(PR_RestoreTorchSound).is_ok() {
        (*host_client).spawned = 1;
    }
}

/// SV_SendSignonBuffer: hand a client the next signon buffer it is owed,
/// or the signon-stage marker once the last one has gone.
/// #[no_mangle]: called from SV_SendClientMessages (slice C) and
/// Host_PreSpawn_f.
#[no_mangle]
pub unsafe extern "C" fn SV_SendSignonBuffer(client: *mut ServerClient) {
    let msg = &raw mut (*client).message;
    let i = (*client).signon_buffer;
    if i < 0 || i >= signon_buffer_count() {
        (*client).signon_buffer = -1;
        return;
    }
    SZ_Write(
        msg,
        (&raw const sv.map.signon_bufs[i as usize]).cast::<c_void>(),
        signon_buffer_size(i),
    );
    if i + 1 < signon_buffer_count() {
        (*client).signon_buffer = i + 1;
    } else {
        (*client).signon_buffer = -1;
        MSG_WriteByte(msg, SVC_SIGNONNUM);
        MSG_WriteByte(msg, 2);
    }
    (*client).sendsignon = 1;
}

// A float-angle record and the final trailer fit in an empty buffer.
const _: () = assert!(SIGNON_SIZE >= 29 + 2);

/// SV_CreateBaseline: per-entity baselines for every non-free edict with
/// a model. Return NULL on success; consume any diagnostic before the next va call.
#[no_mangle]
pub unsafe extern "C" fn SvMain_TryCreateBaseline() -> *const c_char {
    let js = js_protocol19();
    if js && !sv.map.model_precache[512].is_null() {
        return c"jsHexen2 protocol 19 supports only 511 model precaches".as_ptr();
    }
    let signon = &raw mut sv.map.signon;
    let edicts = sv.map.edicts;
    let edict_size = crate::server_client_h2::pr_edict_size as usize;
    let num_edicts = sv.map.num_edicts;
    let maxclients = svs.maxclients;
    let mut entnum = 0;
    while entnum < num_edicts {
        let svent = edicts.byte_add(entnum as usize * edict_size);
        if (*svent).free != 0 {
            entnum += 1;
            continue;
        }
        if entnum > maxclients && (*svent).v.modelindex == 0.0 {
            entnum += 1;
            continue;
        }

        // create entity baseline
        let baseline = &raw mut (*svent).baseline;
        let vars = &raw const (*svent).v;
        (*baseline).origin = (*vars).origin;
        (*baseline).angles = (*vars).angles;
        (*baseline).frame = cvt_c((*vars).frame) as u8;
        (*baseline).skin = cvt_c((*vars).skin) as u8;
        (*baseline).scale = percent_byte((*vars).scale) as u8;
        (*baseline).drawflags = cvt_c((*vars).drawflags) as u8;
        (*baseline).abslight = light_byte((*vars).abslight) as u8;
        let val = GetEdictFieldValue(svent.cast(), c"alpha".as_ptr());
        (*baseline).alpha = if val.is_null() {
            ENTALPHA_DEFAULT as u8
        } else {
            entalpha_encode(ENTALPHA_DEFAULT, *val)
        };
        if entnum > 0 && entnum <= maxclients {
            (*baseline).colormap = entnum as u8;
            (*baseline).modelindex = 0;
        } else {
            (*baseline).colormap = 0;
            (*baseline).modelindex = SV_ModelIndex(PR_GetString((*vars).model)) as i16;
        }
        (*baseline).clear_count = [99; 32];

        // Keep the native reservation; a float-angle record is 11 + 3*(2+4).
        if !reserve_signon_space(if js { 29 } else { 24 }, js) {
            return signon_full();
        }
        let b = &*baseline;
        baseline::write(
            signon, SVC_SPAWNBASELINE, entnum, b.modelindex as u16 as c_int,
            [b.frame, b.colormap, b.skin, b.scale, b.drawflags, b.abslight].map(c_int::from),
            b.origin.as_ptr(), b.angles.as_ptr(), |a| write_angle(signon, a, js),
        );
        entnum += 1;
    }
    core::ptr::null()
}

crate::vm_export!(SV_SendReconnect, SV_TrySendReconnect, send_reconnect());
/// SV_SendReconnect: tell all clients the server is changing levels.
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
    MSG_WriteChar(&mut msg as *mut SizeBufC, SVC_STUFFTEXT);
    MSG_WriteString(&mut msg as *mut SizeBufC, c"reconnect\n".as_ptr());
    // The C original ignores the count of clients reached.
    let _ = NET_SendToAll(&mut msg as *mut SizeBufC, 5.0);
    // The C's `#if !defined(SERVERONLY)` listen-server arm: the local
    // client runs Host_Reconnect_f synchronously here, instead of only
    // through the loopback stufftext on its next frame (loading plaque
    // and cls.signon reset before the spawn, not after).  h2ded's
    // isDedicated is always true, so this is dead there -- exactly where
    // the C's #if removed it -- and the SERVERONLY harness never takes
    // it either.
    if isDedicated == 0 {
        #[cfg(feature = "cmd")]
        crate::cmd::execute_string(c"reconnect\n".as_ptr(), cmd_source)?;
        #[cfg(not(feature = "cmd"))]
        Cmd_ExecuteString(c"reconnect\n".as_ptr(), cmd_source);
    }
    Ok(())
}
