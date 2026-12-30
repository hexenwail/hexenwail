// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld serverdata from engine/hexen2/cl_hw.c (#1735).
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use crate::msg_io::{msg_badread, MSG_ReadByte, MSG_ReadLong, MSG_ReadString};

#[path = "info_pair.rs"]
mod info_pair;

extern "C" {
    fn HWCL_ReliableMessage() -> *mut crate::sizebuf::SizeBufC;
    fn q_snprintf(out: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;
}

// Keep legacy high bytes. The limits count emitted bytes, not skipped
// userinfo separators and quotes.
unsafe fn clean_value(mut dst: *mut c_char, mut src: *const c_char, mut remaining: usize) {
    while remaining != 0 && *src != 0 {
        if *src != b'\\' as c_char && *src != b'"' as c_char {
            dst.write(*src);
            dst = dst.add(1);
            remaining -= 1;
        }
        src = src.add(1);
    }
    dst.write(0);
}

/// # Safety
/// The client thread owns the netchan. `text` must be a terminated string
/// disjoint from the reliable queue and stable across overflow diagnostics.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ForwardCommand(text: *const c_char) -> c_int {
    let message = HWCL_ReliableMessage();
    if message.is_null() { return 0; }
    crate::msg_io::MSG_WriteStringCmd(message, text);
    1
}

/// # Safety
/// The client thread supplies a fixed userinfo key and terminated value.
/// The queue is used synchronously; no borrow spans a sizebuf diagnostic.
#[no_mangle]
pub unsafe extern "C" fn HWCL_SetInfo(key: *const c_char, value: *const c_char) {
    let message = HWCL_ReliableMessage();
    if message.is_null() { return; }
    let mut clean = [0; 64];
    clean_value(clean.as_mut_ptr(), value, clean.len() - 1);
    // The longest live key is "bottomcolor". Keep the formatted command
    // off the rotating va buffers used by console diagnostics.
    let mut line = [0; 96];
    q_snprintf(line.as_mut_ptr(), line.len(), c"setinfo \"%s\" \"%s\"".as_ptr(), key, clean.as_ptr());
    crate::msg_io::MSG_WriteStringCmd(message, line.as_ptr());
}

/// # Safety
/// The client supplies a writable 512-byte packet and two disjoint-from-output
/// terminated cvar strings. No formatted field borrows the packet itself.
#[no_mangle]
pub unsafe extern "C" fn HWCL_BuildConnect(
    packet: *mut c_char, portals: c_int, name: *const c_char, class: c_int,
    colors: c_int, spectator: *const c_char,
) -> c_int {
    let mut player = [0; 32];
    let mut value = [0; 48];
    clean_value(player.as_mut_ptr(), name, player.len() - 1);
    // Check the raw cvar: a nonempty password may filter down to empty.
    let prefix = if *spectator == 0 || (*spectator == b'0' as c_char && *spectator.add(1) == 0) {
        c""
    } else {
        clean_value(value.as_mut_ptr(), spectator, value.len() - 1);
        c"\\spectator\\"
    };
    // Even with two signed decimal integers and both maximum-length
    // strings the packet fits. The trailing NUL is not sent.
    q_snprintf(packet, 512,
        c"%c%c%c%cconnect %d \"\\name\\%s\\playerclass\\%d\\topcolor\\%d\\bottomcolor\\%d%s%s\\*cap\\A\"\n".as_ptr(),
        255, 255, 255, 255, portals, player.as_ptr(), class, (colors >> 4) & 15, colors & 15,
        prefix.as_ptr(), value.as_ptr())
}

#[repr(C)]
pub struct Handshake {
    started: f64,
    sent: f64,
    attempts: c_int,
}

/// Start a handshake or poll one in progress. Return the one-based send
/// number, zero while waiting, or -1 when the connection has timed out.
#[no_mangle]
pub extern "C" fn HWCL_HandshakeStep(state: &mut Handshake, now: f64, start: c_int) -> c_int {
    if start != 0 {
        *state = Handshake { started: now, sent: now, attempts: 1 };
    } else if now - state.started > 15.0 {
        return -1;
    } else if now - state.sent > 5.0 {
        // A delayed frame sends once, not a burst of missed retries.
        state.sent = now;
        state.attempts += 1;
    } else {
        return 0;
    }
    state.attempts
}

/// Read a connectionless packet after the endpoint and marker checks.
/// Only a pending connection may start a channel; prints are independent.
///
/// # Safety
/// The packet thread owns the fresh MSG cursor and string scratch space.
/// Consume any returned text before the next MSG_ReadString.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadReply(connecting: c_int, text: &mut *const c_char) -> c_int {
    const S2C_CONNECTION: c_int = b'j' as c_int;
    const A2C_PRINT: c_int = b'n' as c_int;

    *text = core::ptr::null();
    MSG_ReadLong(); // HWCL_ProcessPacket selected the reader at the marker
    match MSG_ReadByte() {
        S2C_CONNECTION => return (connecting != 0) as c_int,
        A2C_PRINT => {
            // The decoded datagram itself is not necessarily terminated.
            let message = MSG_ReadString();
            if msg_badread == 0 {
                *text = message;
            }
        }
        _ => {}
    }
    0
}

// Each visitor borrows a pair only until the next field, including when
// the legacy 511-byte boundary splits one.
pub(crate) unsafe fn userinfo(mut p: *const c_char,
    mut visit: impl FnMut(&[u8], &core::ffi::CStr)) {
    let mut key = [0; info_pair::WIDTH];
    let mut value = [0; info_pair::WIDTH];
    if *p == b'\\' as c_char {
        p = p.add(1);
    }
    while *p != 0 {
        p = info_pair::read::<true>(p, &mut key, value.as_mut_ptr()).unwrap();
        visit(core::ffi::CStr::from_ptr(key.as_ptr()).to_bytes(),
              core::ffi::CStr::from_ptr(value.as_ptr()));
        if *p == b'\\' as c_char {
            p = p.add(1);
        }
    }
}

// Stack-owned by the client, including across the filesystem mount. Neither
// string may borrow MSG_ReadString's scratch buffer after the next read.
#[repr(C)]
pub struct ServerData {
    gamedir: [c_char; 64],
    levelname: [c_char; 1024],
    player: c_int,
    spectator: c_int,
}

#[repr(C)]
pub enum SignonAction {
    Ignore, Forward, Spawn, Skins, Changing, Reconnect,
}

// HW stufftext is not an H2 console command. The three handshake
// prefixes carry server arguments; map and download transitions must
// match the entire line, including its newline.
fn signon_action(line: &[u8]) -> SignonAction {
    use SignonAction::*;
    let starts = |prefix: &[u8]| line.get(..prefix.len())
        .is_some_and(|head| head.eq_ignore_ascii_case(prefix));
    if starts(b"cmd spawn ") { Spawn }
    else if starts(b"cmd prespawn ") || starts(b"cmd begin") { Forward }
    else if line.eq_ignore_ascii_case(b"skins\n") { Skins }
    else if line.eq_ignore_ascii_case(b"changing\n") { Changing }
    else if line.eq_ignore_ascii_case(b"reconnect\n") { Reconnect }
    else { Ignore }
}

// Leave logging, network writes and potentially aborting transitions in C.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadSignonCommand(text: &mut *const c_char) -> SignonAction {
    let line = MSG_ReadString();
    if msg_badread != 0 {
        *text = core::ptr::null();
        return SignonAction::Ignore;
    }
    *text = line;
    signon_action(core::ffi::CStr::from_ptr(line).to_bytes())
}

// A long level name is truncated; an oversized game directory is rejected.
unsafe fn read_name<const N: usize>(dst: *mut [c_char; N]) -> bool {
    crate::strlcpy::q_strlcpy(dst.cast(), MSG_ReadString(), N) < N
}

/// Stop before reading the player: FS_HWGamedir can reject the directory
/// or abort the frame. Unsupported protocols never consume the server count.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadServerHeader(
    data: *mut ServerData,
    protocol: *mut c_int,
    servercount: *mut c_int,
) -> c_int {
    *protocol = MSG_ReadLong();
    if !matches!(*protocol, 24 | 25 | 26 | 100) {
        return 0;
    }
    *servercount = MSG_ReadLong();
    if !read_name(&raw mut (*data).gamedir) || msg_badread != 0 {
        return -1;
    }
    1
}

#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadServerPlayer(data: *mut ServerData, protocol: c_int) -> c_int {
    let slot = MSG_ReadByte();
    read_name(&raw mut (*data).levelname);
    // Even on badread the original finishes the state reset / partial reads.
    crate::pmove::read_movevars(protocol >= 25);
    if msg_badread != 0 {
        return 0;
    }
    (*data).player = slot & 127;
    (*data).spectator = (slot & 128 != 0) as c_int;
    1
}
