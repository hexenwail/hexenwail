// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld serverdata from engine/hexen2/cl_hw.c (#1735).
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use crate::msg_io::{
    msg_badread, msg_readcount, MSG_ReadByte, MSG_ReadLong, MSG_ReadShort, MSG_ReadString,
};

#[path = "info_pair.rs"]
mod info_pair;

extern "C" {
    fn HWCL_ReliableMessage() -> *mut crate::sizebuf::SizeBufC;
    fn q_snprintf(out: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;
}

fn download_component(component: &[u8]) -> bool {
    // Windows strips trailing spaces and dots, and recognizes devices
    // even with spaces before an extension. Apply the same rules everywhere.
    if matches!(component.last(), None | Some(b'.' | b' ')) { return false; }
    let mut stem = component.split(|&b| b == b'.').next().unwrap_or_default();
    while let Some(shorter) = stem.strip_suffix(b" ") { stem = shorter; }
    match stem {
        [_, _, _] => ![b"con", b"prn", b"aux", b"nul"].iter()
            .any(|device| stem.eq_ignore_ascii_case(*device)),
        [prefix @ .., b'1'..=b'9'] if prefix.len() == 3 =>
            !prefix.eq_ignore_ascii_case(b"com") && !prefix.eq_ignore_ascii_case(b"lpt"),
        _ => true,
    }
}

/// # Safety
/// The caller supplies a terminated precache or skin path for this call.
#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadNameIsSafe(name: *const c_char) -> c_int {
    // SAFETY: name is terminated and valid through this call.
    let path = unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes();
    // Require a subdirectory: never write beside the gamedir's config or paks.
    (path.len() < 64 && !path.starts_with(b".") && path.contains(&b'/')
        && !path.windows(2).any(|pair| pair == b"..")
        && !path.iter().any(|&b| b < 32 || b == 127 || b"\\:<>\"|?*".contains(&b))
        && path.split(|&b| b == b'/').all(download_component)) as c_int
}

/// # Safety
/// `names` contains `count` terminated MAX_QPATH rows. The cursor and
/// sound path scratch are exclusive. C consumes the result before resuming.
#[no_mangle]
pub unsafe extern "C" fn HWCL_NextPrecacheFile(
    names: *const [c_char; 64], count: c_int, models: c_int, cursor: &mut c_int,
    sound: &mut core::mem::MaybeUninit<[u8; 70]>,
) -> *const c_char {
    *cursor = (*cursor).max(1);
    while *cursor < count {
        // SAFETY: cursor is a checked index into the initialized rows.
        let row = unsafe { &*names.add(*cursor as usize) };
        *cursor += 1;
        if row[0] == 0 { continue; }
        if models != 0 {
            if row[0] == b'*' as c_char { continue; } // inline brush
            return row.as_ptr();
        }
        // Preserve the full prefixed name: the path policy must reject
        // overlong requests rather than opening a truncated sibling.
        let dst = sound.as_mut_ptr().cast::<u8>();
        // SAFETY: The two disjoint writes fill the entire 70-byte scratch row.
        unsafe {
            core::ptr::copy_nonoverlapping(b"sound/".as_ptr(), dst, 6);
            core::ptr::copy_nonoverlapping(row.as_ptr().cast(), dst.add(6), row.len());
        }
        return dst.cast();
    }
    core::ptr::null()
}

#[repr(C)]
pub struct DownloadMeter {
    percent: c_int,
    bar: [u8; 11],
}

// Legacy hwsv arithmetic can wrap mid-file. Keep the last high-water
// mark rather than clamping an overflowed report to apparent completion.
#[no_mangle]
pub extern "C" fn HWCL_DownloadMeter(previous: c_int, reported: c_int) -> DownloadMeter {
    let percent = if reported <= 100 { previous.max(reported) } else { previous };
    let mut bar = *b"          \0";
    for (i, cell) in bar[..10].iter_mut().enumerate() {
        if percent < (i as c_int + 1) * 10 { break; }
        *cell = b'=';
    }
    DownloadMeter { percent, bar }
}

// Matches hwcl_block_t. Even ignored and over-limit payloads must be consumed.
#[repr(i32)]
pub enum DownloadBlock {
    Ignore, Refused, Overrun, Empty, Limit, More, Complete,
}

#[repr(C)]
pub struct DownloadPacket {
    kind: DownloadBlock,
    size: c_int,
    percent: c_int,
    payload: c_int,
}

/// # Safety
/// The packet thread owns MSG and supplies the selected buffer's cursize.
#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadBlock(
    requested: c_int, packet_size: c_int, received: core::ffi::c_long, limit: core::ffi::c_long,
) -> DownloadPacket {
    use DownloadBlock::*;
    // Read both fields even on a short packet to preserve MSG's sticky error
    // and the exact cursor left by the two scalar reads.
    // SAFETY: exclusive packet cursor, sampled after both header reads.
    let (size, percent, payload, failed) = unsafe {
        (MSG_ReadShort(), MSG_ReadByte(), msg_readcount, msg_badread)
    };
    let kind = if failed != 0 {
        Ignore
    } else if size < 0 {
        if requested != 0 { Refused } else { Ignore }
    } else if size > packet_size - payload {
        Overrun
    } else {
        // SAFETY: the payload fits within the selected packet.
        unsafe { msg_readcount += size; }
        if requested == 0 { Ignore }
        else if size == 0 { Empty }
        else if received > limit - core::ffi::c_long::from(size) { Limit }
        // Legacy hwsv percentage arithmetic can overflow above 100 mid-file.
        else if percent == 100 { Complete }
        else { More }
    };
    DownloadPacket { kind, size, percent, payload }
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

#[cfg(feature = "cl_parse_h2")]
#[repr(C)]
pub struct ServerSettings {
    cdtrack: c_int,
    chokecount: c_int,
    piv: c_int,
    midi_name: [c_char; 64],
}

/// Return the next unconsumed handler opcode, -1 on EOF/error, or -2 to
/// latch a decoded fixangle before reading any subsequent record.
///
/// # Safety
/// The packet thread owns MSG, the snapshot and live prediction settings.
/// `packet_size` is the selected message's cursize.
#[cfg(feature = "cl_parse_h2")]
#[no_mangle]
pub unsafe extern "C" fn HWCL_NextCommand(
    packet_size: c_int, settings: &mut ServerSettings, stats: &mut [c_int; 32],
    entity: &mut c_int, flags: &mut c_int,
) -> c_int {
    use crate::cl_parse_h2 as parse;
    // SAFETY: all readers below advance the same exclusive cursor. No callback
    // can replace MSG or the disjoint outputs until control returns to C.
    unsafe {
        while msg_badread == 0 && msg_readcount < packet_size {
            match MSG_ReadByte() {
                1 => {} // svc_nop
                command @ (3 | 38) => {
                    // Unlike H2, HW consumes the value even for an invalid slot.
                    parse::hw_stat(stats, command == 3);
                }
                command @ (5 | 10 | 34 | 35 | 53 | 56 | 57) => {
                    if parse::hw_view(command, entity, flags) {
                        return -2;
                    }
                }
                12 => { parse::read_lightstyle(true); }
                command @ (14 | 37) => parse::hw_score(command),
                32 => settings.cdtrack = MSG_ReadByte(),
                44 => settings.chokecount = MSG_ReadByte(),
                command @ (49 | 50) => crate::pmove::HWCL_ReadMoveVar(command),
                65 => { read_name(&raw mut settings.midi_name); }
                72 => settings.piv = MSG_ReadLong(),
                command if parse::hw_skip_presentation(command) => {}
                command => return command,
            }
        }
    }
    -1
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
