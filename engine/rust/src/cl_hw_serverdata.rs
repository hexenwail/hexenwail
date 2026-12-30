// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld serverdata from engine/hexen2/cl_hw.c (#1735).
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_long};

use crate::msg_io::{msg_badread, msg_readcount, MSG_ReadByte, MSG_ReadLong, MSG_ReadShort, MSG_ReadString};
use crate::sizebuf::SizeBufC;

#[path = "info_pair.rs"]
mod info_pair;

extern "C" {
    fn HWCL_ReliableMessage() -> *mut crate::sizebuf::SizeBufC;
    fn q_snprintf(out: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;
}

// Limits count emitted bytes, not skipped separators or quotes.
#[forbid(unsafe_code)]
fn clean_value(dst: &mut [c_char], src: &core::ffi::CStr) {
    let mut used = 0;
    for &b in src.to_bytes() {
        if used == dst.len() - 1 { break; }
        if b != b'\\' && b != b'"' {
            dst[used] = b as c_char;
            used += 1;
        }
    }
    dst[used] = 0;
}

/// # Safety
/// The client thread owns the netchan. `text` must be a terminated string
/// disjoint from the reliable queue and stable across overflow diagnostics.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ForwardCommand(text: *const c_char) -> c_int {
    // SAFETY: the client thread owns the channel and its connection state.
    let message = unsafe { HWCL_ReliableMessage() };
    if message.is_null() { return 0; }
    // SAFETY: a connected channel returned its live queue, disjoint from text.
    unsafe { crate::msg_io::MSG_WriteStringCmd(message, text) };
    1
}

/// # Safety
/// The client thread supplies a fixed userinfo key and terminated value.
/// The queue is used synchronously; no borrow spans a sizebuf diagnostic.
#[no_mangle]
pub unsafe extern "C" fn HWCL_SetInfo(key: *const c_char, value: *const c_char) {
    // SAFETY: the client thread owns the channel and its connection state.
    let message = unsafe { HWCL_ReliableMessage() };
    if message.is_null() { return; }
    let mut clean = [0; 64];
    // SAFETY: the cvar value is terminated and stable while filtering.
    clean_value(&mut clean, unsafe { core::ffi::CStr::from_ptr(value) });
    // The longest live key is "bottomcolor". Keep the formatted command
    // off the rotating va buffers used by console diagnostics.
    let mut line = [0; 96];
    // SAFETY: both strings are terminated and disjoint from the local output.
    unsafe { q_snprintf(line.as_mut_ptr(), line.len(), c"setinfo \"%s\" \"%s\"".as_ptr(), key, clean.as_ptr()) };
    // SAFETY: the queue is live and the local command survives diagnostics.
    unsafe { crate::msg_io::MSG_WriteStringCmd(message, line.as_ptr()) };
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
    // SAFETY: both cvars are terminated and stable through formatting.
    let (name, spectator) = unsafe {
        (core::ffi::CStr::from_ptr(name), core::ffi::CStr::from_ptr(spectator))
    };
    clean_value(&mut player, name);
    // Check the raw cvar: a nonempty password may filter down to empty.
    let prefix = if matches!(spectator.to_bytes(), b"" | b"0") {
        c""
    } else {
        clean_value(&mut value, spectator);
        c"\\spectator\\"
    };
    // Even with two signed decimal integers and both maximum-length
    // strings the packet fits. The trailing NUL is not sent.
    // SAFETY: the packet has 512 writable bytes and all arguments match the format.
    unsafe { q_snprintf(packet, 512,
        c"%c%c%c%cconnect %d \"\\name\\%s\\playerclass\\%d\\topcolor\\%d\\bottomcolor\\%d%s%s\\*cap\\A\"\n".as_ptr(),
        255, 255, 255, 255, portals, player.as_ptr(), class, (colors >> 4) & 15, colors & 15,
        prefix.as_ptr(), value.as_ptr()) }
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
    // SAFETY: HWCL_ProcessPacket selected the reader at the checked marker.
    let reply = unsafe { MSG_ReadLong(); MSG_ReadByte() };
    match reply {
        S2C_CONNECTION => return (connecting != 0) as c_int,
        A2C_PRINT => {
            // The decoded datagram itself is not necessarily terminated.
            // SAFETY: consume the cursor and inspect its error before another read.
            let (message, failed) = unsafe { (MSG_ReadString(), msg_badread) };
            if failed == 0 {
                *text = message;
            }
        }
        _ => {}
    }
    0
}

/// Each visitor borrows a pair only until the next field, including when
/// the legacy 511-byte boundary splits one.
///
/// # Safety
/// `p` must remain a readable, terminated string throughout iteration,
/// including while `visit` runs.
pub(crate) unsafe fn userinfo(mut p: *const c_char,
    mut visit: impl FnMut(&[u8], &core::ffi::CStr)) {
    let mut key = [0; info_pair::WIDTH];
    let mut value = [0; info_pair::WIDTH];
    // SAFETY: the input is readable through its first NUL. Consume only
    // actual separators; every read returns at or before that NUL.
    if unsafe { *p } == b'\\' as c_char {
        p = p.wrapping_add(1);
    }
    // SAFETY: p still points into the caller's terminated input.
    while unsafe { *p } != 0 {
        // SAFETY: both WIDTH-byte scratch arrays are disjoint from the
        // remaining input. Client mode accepts a missing value at NUL.
        p = unsafe { info_pair::read::<true>(p, &mut key, value.as_mut_ptr()) }.unwrap();
        // SAFETY: read terminated both scratch arrays, and neither is reused
        // until the visitor has released its borrows.
        let (key, value) = unsafe {
            (core::ffi::CStr::from_ptr(key.as_ptr()), core::ffi::CStr::from_ptr(value.as_ptr()))
        };
        visit(key.to_bytes(), value);
        // SAFETY: the pair reader stopped at a separator, width limit or NUL.
        if unsafe { *p } == b'\\' as c_char {
            p = p.wrapping_add(1);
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
#[forbid(unsafe_code)]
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

/// Leave logging, network writes and potentially aborting transitions in C.
///
/// # Safety
/// The client thread owns the active reader and its string scratch space.
/// `text` must point to a writable output slot disjoint from the reader.
/// Consume any returned string before the next MSG_ReadString.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadSignonCommand(text: *mut *const c_char) -> SignonAction {
    // SAFETY: read one command and check the same cursor before another read.
    let (line, failed) = unsafe { (MSG_ReadString(), msg_badread) };
    if failed != 0 {
        // SAFETY: initialize the caller's output even on a truncated command.
        unsafe { *text = core::ptr::null() };
        return SignonAction::Ignore;
    }
    // SAFETY: the output slot is disjoint from the terminated scratch string,
    // which is not reused during classification.
    unsafe { *text = line };
    signon_action(unsafe { core::ffi::CStr::from_ptr(line) }.to_bytes())
}

/// A long level name is truncated; an oversized game directory is rejected.
///
/// # Safety
/// Own the active message reader and provide a writable array disjoint from
/// its string scratch. Consume the scratch before reading another string.
unsafe fn read_name<const N: usize>(dst: *mut [c_char; N]) -> bool {
    // SAFETY: MSG_ReadString terminates its scratch even on a short read,
    // and the destination array has exactly N bytes.
    unsafe { crate::strlcpy::q_strlcpy(dst.cast(), MSG_ReadString(), N) < N }
}

// Windows strips trailing spaces and dots and recognizes devices even
// with spaces before an extension. Check directories as well as the leaf.
fn download_component(part: &[u8]) -> bool {
    if matches!(part.last(), None | Some(b'.' | b' ')) { return false; }
    let stem = part.split(|&c| c == b'.').next().unwrap().trim_ascii_end();
    match stem {
        [prefix @ .., b'1'..=b'9'] =>
            !prefix.eq_ignore_ascii_case(b"com") && !prefix.eq_ignore_ascii_case(b"lpt"),
        _ => ![b"con", b"prn", b"aux", b"nul"].iter().any(|&s| stem.eq_ignore_ascii_case(s)),
    }
}

fn download_name(name: &[u8]) -> bool {
    // Require a subdirectory: the gamedir root holds config.cfg and paks.
    name.len() < 64 && name.contains(&b'/') && !name.starts_with(b".") &&
        !name.windows(2).any(|pair| pair == b"..") &&
        !name.iter().any(|&c| c.is_ascii_control() || b"\\:<>\"|?*".contains(&c)) &&
        name.split(|&c| c == b'/').all(download_component)
}

/// # Safety
/// Supply a readable, terminated file name for this call.
#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadNameIsSafe(name: *const c_char) -> c_int {
    // SAFETY: validation borrows the terminated name without calling the host.
    download_name(unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes()) as c_int
}

#[repr(C)]
pub struct DownloadProgress {
    bytes: c_long,
    percent: c_int,
}

// Plan the update before writing. The host commits the byte count only
// after fwrite and publishes 100% only after a successful rename.
#[no_mangle]
pub extern "C" fn HWCL_NextDownloadProgress(
    current: DownloadProgress, size: c_int, percent: c_int, limit: c_long,
) -> DownloadProgress {
    // c_long is only 32 bits on Windows and wasm.
    let bytes = current.bytes.checked_add(c_long::from(size))
        .filter(|&total| total <= limit).unwrap_or(-1);
    // Old hwsv overflows downloadcount * 100 past ~21 MB. Only exactly
    // 100 completes a transfer; regressions must not rewind the display.
    let percent = if percent <= 100 { current.percent.max(percent) } else { current.percent };
    DownloadProgress { bytes, percent }
}

/// Consume a valid payload exactly once, even when the host will discard
/// it. An overrun is a disconnect, not a scalar badread: leave the cursor
/// just past the header and return no payload for the positive size.
///
/// # Safety
/// Own the selected MSG reader and pass its current packet, disjoint from
/// both outputs. Consume the returned payload before reusing the packet.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadDownload(
    packet: &SizeBufC, size: &mut c_int, percent: &mut c_int,
) -> *const u8 {
    // SAFETY: the packet thread owns the cursor. Read both header fields
    // before checking the sticky error, even on a truncated short.
    let (failed, start) = unsafe {
        *size = MSG_ReadShort();
        *percent = MSG_ReadByte();
        (msg_badread, msg_readcount)
    };
    if failed != 0 || *size <= 0 || *size > packet.cursize - start {
        return core::ptr::null();
    }
    // SAFETY: the whole positive payload is within the selected packet.
    unsafe {
        msg_readcount = start + *size;
        packet.data.add(start as usize)
    }
}

// Both lists reserve slot zero. Inline brush models live in the map and
// have no standalone file. Return an index, not a borrow across host I/O.
fn next_precache(names: &[[c_char; 64]], start: usize, models: bool) -> Option<usize> {
    (start.max(1)..names.len()).find(|&i| {
        let first = names[i][0];
        first != 0 && !(models && first == b'*' as c_char)
    })
}

/// # Safety
/// Supply the initialized precache table with at least `count` slots.
#[no_mangle]
pub unsafe extern "C" fn HWCL_NextPrecache(
    names: *const [c_char; 64], count: c_int, start: c_int, models: c_int,
) -> c_int {
    // SAFETY: the precache list reader bounds count by the table capacity.
    let names = unsafe { core::slice::from_raw_parts(names, count as usize) };
    next_precache(names, start as usize, models != 0).unwrap_or(0) as c_int
}

/// The server sends zero-based chunk offsets, but slot zero is reserved.
/// Consume excess entries without growing the bound used by the loaders.
///
/// # Safety
/// Own the active reader and supply `limit` writable slots disjoint from
/// the reader's scratch and the continuation output.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPrecacheList(
    chunked: c_int,
    names: *mut [c_char; 64],
    limit: c_int,
    next: &mut c_int,
) -> c_int {
    // SAFETY: the packet thread owns the active cursor throughout this read.
    let read_offset = || if chunked != 0 { unsafe { MSG_ReadLong() } } else { 0 };
    let offset = read_offset();
    // Check before adding one. A short offset also yields -1.
    if !(0..limit).contains(&offset) { return -1; }
    let mut index = offset + 1;
    loop {
        // SAFETY: the terminated scratch stays live until the next string read.
        let entry = unsafe { MSG_ReadString() };
        if unsafe { msg_badread } != 0 { return 0; }
        if unsafe { *entry } == 0 { break; }
        if index < limit {
            // SAFETY: the validated index selects one disjoint 64-byte slot.
            unsafe { crate::strlcpy::q_strlcpy(names.add(index as usize).cast(), entry, 64) };
            index += 1;
        }
    }
    let continuation = read_offset();
    // SAFETY: the same reader is still exclusively owned by this thread.
    if unsafe { msg_badread } != 0 { return 0; }
    *next = continuation;
    index
}

/// Stop before reading the player: FS_HWGamedir can reject the directory
/// or abort the frame. Unsupported protocols never consume the server count.
///
/// # Safety
/// Run on the client thread with an active packet cursor. The caller
/// supplies distinct aligned writable outputs outside the reader's storage.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadServerHeader(
    data: *mut ServerData,
    protocol: *mut c_int,
    servercount: *mut c_int,
) -> c_int {
    // SAFETY: signon owns the cursor and the protocol output.
    let version = unsafe { MSG_ReadLong() };
    unsafe { *protocol = version };
    if !matches!(version, 24 | 25 | 26 | 100) {
        return 0;
    }
    // SAFETY: both outputs are disjoint from the message and its scratch.
    unsafe { *servercount = MSG_ReadLong() };
    // SAFETY: project only the writable field of the partially filled record.
    if unsafe { !read_name(&raw mut (*data).gamedir) || msg_badread != 0 } {
        return -1;
    }
    1
}

/// # Safety
/// Resume signon on the client thread after mounting the game directory.
/// `data` must be writable and disjoint from the reader and movement state.
/// The client must retain exclusive access to the reader and movement settings.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadServerPlayer(data: *mut ServerData, protocol: c_int) -> c_int {
    // SAFETY: the caller owns the resumed cursor and writable level name.
    let slot = unsafe { MSG_ReadByte() };
    unsafe { read_name(&raw mut (*data).levelname) };
    // Even on badread the original finishes the state reset / partial reads.
    // SAFETY: signon owns both the active reader and the prediction settings.
    unsafe { crate::pmove::read_movevars(protocol >= 25) };
    // SAFETY: this is the same reader's error flag after all ordered reads.
    if unsafe { msg_badread != 0 } {
        return 0;
    }
    // SAFETY: publish the remaining fields only after a complete read.
    unsafe {
        (*data).player = slot & 127;
        (*data).spectator = (slot & 128 != 0) as c_int;
    }
    1
}
