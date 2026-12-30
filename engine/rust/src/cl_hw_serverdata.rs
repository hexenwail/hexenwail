// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld serverdata from engine/hexen2/cl_hw.c (#1735).
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int, c_long};

use crate::msg_io::{msg_badread, msg_readcount, MSG_ReadByte, MSG_ReadLong, MSG_ReadShort, MSG_ReadString};
use crate::sizebuf::SizeBufC;

#[path = "info_pair.rs"]
mod info_pair;

// Unlike hwsv's rotating slots, this result lasts only until the next lookup.
#[no_mangle]
pub unsafe extern "C" fn HWCL_InfoValue(mut p: *const c_char, key: *const c_char) -> *const c_char {
    static mut VALUE: [c_char; info_pair::WIDTH] = [0; info_pair::WIDTH];
    let value = (&raw mut VALUE).cast::<c_char>();
    let mut current = [0; info_pair::WIDTH];
    if *p == b'\\' as c_char {
        p = p.add(1);
    }
    while *p != 0 {
        p = info_pair::read::<true>(p, &mut current, value).unwrap();
        if core::ffi::CStr::from_ptr(current.as_ptr()) == core::ffi::CStr::from_ptr(key) {
            return value;
        }
        if *p == b'\\' as c_char {
            p = p.add(1);
        }
    }
    c"".as_ptr()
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

#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadNameIsSafe(name: *const c_char) -> c_int {
    download_name(core::ffi::CStr::from_ptr(name).to_bytes()) as c_int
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

// Consume a valid payload exactly once, even when the host will discard
// it. An overrun is a disconnect, not a scalar badread: leave the cursor
// just past the header and return no payload for the positive size.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadDownload(
    packet: &SizeBufC, size: &mut c_int, percent: &mut c_int,
) -> *const u8 {
    *size = MSG_ReadShort();
    *percent = MSG_ReadByte();
    if msg_badread != 0 || *size <= 0 { return core::ptr::null(); }
    let start = msg_readcount;
    if *size > packet.cursize - start { return core::ptr::null(); }
    msg_readcount = start + *size;
    packet.data.add(start as usize)
}

// Both lists reserve slot zero. Inline brush models live in the map and
// have no standalone file. Return an index, not a borrow across host I/O.
fn next_precache(names: &[[c_char; 64]], start: usize, models: bool) -> Option<usize> {
    (start.max(1)..names.len()).find(|&i| {
        let first = names[i][0];
        first != 0 && !(models && first == b'*' as c_char)
    })
}

#[no_mangle]
pub unsafe extern "C" fn HWCL_NextPrecache(
    names: *const [c_char; 64], count: c_int, start: c_int, models: c_int,
) -> c_int {
    let names = core::slice::from_raw_parts(names, count as usize);
    next_precache(names, start as usize, models != 0).unwrap_or(0) as c_int
}

// The server sends zero-based chunk offsets, but slot zero is reserved.
// Consume excess entries without growing the bound used by the loaders.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPrecacheList(
    chunked: c_int,
    names: *mut [c_char; 64],
    limit: c_int,
    next: &mut c_int,
) -> c_int {
    let offset = if chunked != 0 { MSG_ReadLong() } else { 0 };
    // Check before adding one. A short offset also yields -1.
    if !(0..limit).contains(&offset) { return -1; }
    let mut index = offset + 1;
    loop {
        let entry = MSG_ReadString();
        if msg_badread != 0 { return 0; }
        if *entry == 0 { break; }
        if index < limit {
            crate::strlcpy::q_strlcpy(names.add(index as usize).cast(), entry, 64);
            index += 1;
        }
    }
    let continuation = if chunked != 0 { MSG_ReadLong() } else { 0 };
    if msg_badread != 0 { return 0; }
    *next = continuation;
    index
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
