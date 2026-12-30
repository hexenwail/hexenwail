// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld serverdata from engine/hexen2/cl_hw.c (#1735).
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use crate::msg_io::{
    msg_badread, msg_readcount, MSG_ReadByte, MSG_ReadLong, MSG_ReadShort, MSG_ReadString,
};

#[path = "info_pair.rs"]
mod info_pair;

extern "C" {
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

/// Return the validated byte length, or zero for a rejected path.
/// # Safety
/// The caller supplies a terminated precache or skin path for this call.
#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadNameLength(name: *const c_char) -> usize {
    let path = core::ffi::CStr::from_ptr(name).to_bytes();
    // Require a subdirectory: never write beside the gamedir's config or paks.
    if path.len() < 64 && !path.starts_with(b".") && path.contains(&b'/')
        && !path.windows(2).any(|pair| pair == b"..")
        && !path.iter().any(|&b| b < 32 || b == 127 || b"\\:<>\"|?*".contains(&b))
        && path.split(|&b| b == b'/').all(download_component)
    {
        path.len()
    } else {
        0
    }
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum DownloadList { None, Sound, Model, Skin }

#[repr(i32)]
pub enum Retirement { Abandon, Cancel, Finish }

#[repr(C)]
pub struct Transfer {
    name: [c_char; 64],
    tempname: [c_char; 68],
    percent: c_int,
    bytes: core::ffi::c_long,
    pub(crate) list: DownloadList,
    pub(crate) cursor: c_int,
}

impl Transfer {
    pub(crate) fn retire(&mut self, why: Retirement) -> Option<usize> {
        self.name[0] = 0;
        self.tempname[0] = 0;
        self.percent = 0;
        self.bytes = 0;
        match why {
            Retirement::Cancel => {
                self.list = DownloadList::None;
                self.cursor = 0;
                None
            }
            Retirement::Finish if self.list == DownloadList::Skin && (1..=32).contains(&self.cursor) =>
                Some(self.cursor as usize - 1),
            Retirement::Finish | Retirement::Abandon => None,
        }
    }
}

/// # Safety
/// After a filesystem miss, name still holds the validated len bytes plus NUL.
/// The initialized transfer and 73-byte command are disjoint from the source.
#[no_mangle]
pub unsafe extern "C" fn HWCL_BuildDownloadRequest(
    name: *const c_char, len: usize, file: &mut Transfer, command: *mut c_char,
) {
    use core::ptr::copy_nonoverlapping as copy;
    const PREFIX: &[u8] = b"download ";
    const SUFFIX: &[u8] = b".tmp\0";
    file.bytes = 0;
    file.percent = 0;
    copy(name, file.name.as_mut_ptr(), len + 1);
    let temp = file.tempname.as_mut_ptr();
    copy(name, temp, len);
    copy(SUFFIX.as_ptr().cast(), temp.add(len), SUFFIX.len());
    copy(PREFIX.as_ptr().cast(), command, PREFIX.len());
    copy(name, command.add(PREFIX.len()), len + 1);
}

/// # Safety
/// `names` contains `count` terminated MAX_QPATH rows. The cursor and
/// sound path scratch are exclusive. C consumes the result before resuming.
#[no_mangle]
pub unsafe extern "C" fn HWCL_NextPrecacheFile(
    names: *const [c_char; 64], count: c_int, list: DownloadList, file: &mut Transfer,
    sound: &mut core::mem::MaybeUninit<[u8; 70]>,
) -> *const c_char {
    file.list = list;
    let cursor = &mut file.cursor;
    *cursor = (*cursor).max(1);
    while *cursor < count {
        let row = &*names.add(*cursor as usize);
        *cursor += 1;
        if row[0] == 0 { continue; }
        if list == DownloadList::Model {
            if row[0] == b'*' as c_char { continue; } // inline brush
            return row.as_ptr();
        }
        // Preserve the full prefixed name: the path policy must reject
        // overlong requests rather than opening a truncated sibling.
        let dst = sound.as_mut_ptr().cast::<u8>();
        core::ptr::copy_nonoverlapping(b"sound/".as_ptr(), dst, 6);
        core::ptr::copy_nonoverlapping(row.as_ptr().cast(), dst.add(6), row.len());
        return dst.cast();
    }
    core::ptr::null()
}

/// # Safety
/// The client owns two disjoint 64-byte outputs and a terminated name.
/// A non-null terminal status is terminated and leaves the plaque untouched.
#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadProgress(
    file: &mut Transfer, reported: c_int, status: *const c_char,
    line: *mut c_char, plaque: *mut c_char,
) {
    // Legacy hwsv arithmetic can wrap mid-file. Don't turn overflow into 100%.
    if reported <= 100 { file.percent = file.percent.max(reported); }
    let (percent, bytes) = (file.percent, file.bytes);
    let mut bar = *b"          \0";
    for (i, cell) in bar[..10].iter_mut().enumerate() {
        if percent < (i as c_int + 1) * 10 { break; }
        *cell = b'=';
    }
    // Put numbers first so only the filename is clipped by the loading plaque.
    if status.is_null() {
        q_snprintf(line, 64, b"[%s] %3d%% %ld B\0".as_ptr().cast(),
                   bar.as_ptr(), percent, bytes);
        q_snprintf(plaque, 64, b"Downloading %d%% (%ld KB) %s\0".as_ptr().cast(),
                   percent, bytes / 1024, file.name.as_ptr());
    } else {
        q_snprintf(line, 64, b"[%s] %3d%% %ld B %s\0".as_ptr().cast(),
                   bar.as_ptr(), percent, bytes, status);
    }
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
    total: core::ffi::c_long,
}

/// # Safety
/// The packet thread owns MSG and supplies the selected buffer's cursize.
#[no_mangle]
pub unsafe extern "C" fn HWCL_DownloadBlock(
    file: &Transfer, packet_size: c_int, limit: core::ffi::c_long,
) -> DownloadPacket {
    use DownloadBlock::*;
    let requested = file.list != DownloadList::None && file.name[0] != 0;
    let mut total = file.bytes;
    // Read both fields even on a short packet to preserve MSG's sticky error
    // and the exact cursor left by the two scalar reads.
    let size = MSG_ReadShort();
    let percent = MSG_ReadByte();
    let payload = msg_readcount;
    let kind = if msg_badread != 0 {
        Ignore
    } else if size < 0 {
        if requested { Refused } else { Ignore }
    } else if size > packet_size - payload {
        Overrun
    } else {
        msg_readcount += size;
        if !requested { Ignore }
        else if size == 0 { Empty }
        else if total > limit - core::ffi::c_long::from(size) { Limit }
        else {
            // C commits the proposed total only after a full fwrite.
            total += core::ffi::c_long::from(size);
            // Legacy hwsv percentage arithmetic can overflow above 100 mid-file.
            if percent == 100 { Complete } else { More }
        }
    };
    DownloadPacket { kind, size, percent, payload, total }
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

extern "C" {
    fn HWCL_ForwardCommand(text: *const c_char) -> c_int;
}

/// # Safety
/// The client supplies a fixed identity key (at most 11 bytes) and a
/// terminated cvar value. The reliable writer consumes the line synchronously.
#[no_mangle]
pub unsafe extern "C" fn HWCL_SetInfo(key: *const c_char, value: *const c_char) {
    let mut clean = [0; 64];
    let mut line = [0; 96];
    clean_value(clean.as_mut_ptr(), value, clean.len() - 1);
    q_snprintf(line.as_mut_ptr(), line.len(), c"setinfo \"%s\" \"%s\"".as_ptr(), key, clean.as_ptr());
    // During handshake the next connect packet reads the updated cvars.
    HWCL_ForwardCommand(line.as_ptr());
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

#[cfg(feature = "cl_parse_h2")]
#[repr(C)]
pub struct ServerSettings {
    cdtrack: c_int,
    chokecount: c_int,
    piv: c_int,
    maxspeed: f32,
    entgravity: f32,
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
    use crate::msg_io::MSG_ReadFloat;
    use crate::pmove::movevars;
    while msg_badread == 0 && msg_readcount < packet_size {
        match MSG_ReadByte() {
            1 => {} // svc_nop
            command @ (3 | 38) => {
                // Unlike H2, HW consumes the value even for an invalid slot.
                let index = MSG_ReadByte();
                crate::cl_parse_h2::read_stat(stats, index, command == 3);
            }
            command @ (5 | 10 | 34 | 35 | 53 | 56 | 57) => {
                if crate::cl_parse_h2::hw_view(command, entity, flags) {
                    return -2;
                }
            }
            12 => { crate::cl_parse_h2::read_lightstyle(true); }
            command @ (14 | 37) => crate::cl_parse_h2::hw_score(command),
            32 => settings.cdtrack = MSG_ReadByte(),
            44 => settings.chokecount = MSG_ReadByte(),
            49 => {
                settings.maxspeed = MSG_ReadFloat();
                movevars.maxspeed = settings.maxspeed;
            }
            50 => {
                settings.entgravity = MSG_ReadFloat();
                movevars.entgravity = settings.entgravity;
            }
            65 => {
                crate::strlcpy::q_strlcpy(
                    settings.midi_name.as_mut_ptr(), MSG_ReadString(), settings.midi_name.len(),
                );
            }
            72 => settings.piv = MSG_ReadLong(),
            command if crate::cl_parse_h2::hw_skip_presentation(command) => {}
            command => return command,
        }
    }
    -1
}

#[repr(i32)]
pub enum StuffText {
    Ignore, Forward, Spawn, Skins, Changing, Reconnect,
}

/// # Safety
/// The packet thread owns MSG. Consume the diagnostic or forwarding text
/// before the next string read, including for unrecognized commands.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadStuffText(text: &mut *const c_char) -> StuffText {
    use StuffText::*;
    let message = MSG_ReadString();
    if msg_badread != 0 {
        *text = core::ptr::null();
        return Ignore;
    }
    *text = message;
    let bytes = core::ffi::CStr::from_ptr(message).to_bytes();
    let starts = |prefix: &[u8]| {
        bytes.get(..prefix.len()).is_some_and(|s| s.eq_ignore_ascii_case(prefix))
    };
    // Legacy begin is a prefix without a required following space.
    // Level and skin notifications instead match the entire line.
    if starts(b"cmd prespawn ") || starts(b"cmd begin") { Forward }
    else if starts(b"cmd spawn ") { Spawn }
    else if bytes.eq_ignore_ascii_case(b"skins\n") { Skins }
    else if bytes.eq_ignore_ascii_case(b"changing\n") { Changing }
    else if bytes.eq_ignore_ascii_case(b"reconnect\n") { Reconnect }
    else { Ignore }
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
    MSG_ReadLong(); // connectionless marker already identified by HWCL_Frame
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

// A long level name is truncated; an oversized game directory is rejected.
unsafe fn read_name<const N: usize>(dst: *mut [c_char; N]) -> bool {
    crate::strlcpy::q_strlcpy(dst.cast(), MSG_ReadString(), N) < N
}

#[repr(i32)]
pub enum SignonStep {
    SoundList, ModelList, Prespawn, Begin,
}

/// # Safety
/// The caller supplies an exclusive 40-byte buffer and a local signon step,
/// never a wire opcode. Even two signed 32-bit fields fit with the terminator.
#[no_mangle]
pub unsafe extern "C" fn HWCL_BuildSignon(
    reply: *mut c_char, step: SignonStep, server: c_int, offset: c_int,
) {
    let format: &[u8] = match step {
        SignonStep::SoundList => b"soundlist %d %d\0",
        SignonStep::ModelList => b"modellist %d %d\0",
        SignonStep::Prespawn => b"prespawn %d %d\0",
        SignonStep::Begin => b"begin %d\0",
    };
    q_snprintf(reply, 40, format.as_ptr().cast(), server, offset);
}

/// Return the final high-water count, zero while incomplete, or -1 for a
/// bad offset. Only a complete non-final chunk produces a signon reply.
/// # Safety
/// The packet thread owns limit writable MAX_QPATH rows, a separate 40-byte
/// reply and, for models only, an exclusive cache invalidation flag.
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadPrecacheList(
    names: *mut [c_char; 64], limit: c_int, chunked: c_int, count: c_int,
    models_dirty: *mut c_int, server: c_int, reply: *mut c_char,
) -> c_int {
    *reply = 0;
    let offset = if chunked != 0 { MSG_ReadLong() } else { 0 };
    // Validate before converting the zero-based offset to a one-based slot.
    if !(0..limit).contains(&offset) { return -1; }
    // A short record can still replace names before the read fails.
    if !models_dirty.is_null() { *models_dirty = 1; }
    let mut index = offset + 1;
    loop {
        let name = MSG_ReadString();
        if msg_badread != 0 { return 0; }
        if *name == 0 { break; }
        // Drain excess names so the next service remains aligned.
        if index < limit {
            crate::strlcpy::q_strlcpy(names.add(index as usize).cast(), name, 64);
            index += 1;
        }
    }
    let continuation = if chunked != 0 { MSG_ReadLong() } else { 0 };
    if msg_badread != 0 { return 0; }
    if continuation != 0 {
        let step = if models_dirty.is_null() { SignonStep::SoundList } else { SignonStep::ModelList };
        HWCL_BuildSignon(reply, step, server, continuation);
        return 0;
    }
    count.max(index)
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
pub unsafe extern "C" fn HWCL_ReadServerPlayer(
    data: *mut ServerData,
    protocol: c_int,
    maxspeed: *mut f32,
    entgravity: *mut f32,
) -> c_int {
    let slot = MSG_ReadByte();
    read_name(&raw mut (*data).levelname);
    // Even on badread the original finishes the state reset / partial reads.
    crate::pmove::read_movevars(protocol >= 25, maxspeed, entgravity);
    if msg_badread != 0 {
        return 0;
    }
    (*data).player = slot & 127;
    (*data).spectator = (slot & 128 != 0) as c_int;
    1
}
