// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld serverdata from engine/hexen2/cl_hw.c (#1735).
// Join addresses and recent servers from engine/hexen2/menu.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use crate::shared_consts::{H2_MAX_MODELS, H2_MAX_SOUNDS, MAX_QPATH};
use crate::QPath;
use crate::cl_colors::color_components;
use crate::fs_api::{fs_gamedir_nopath, FS_GetBasedir, FS_GetUserbase};
use crate::hw_protocol::{
    self, A2C_PRINT, OLD_PROTOCOL_VERSION, PROTOCOL_VERSION, PROTOCOL_VERSION_EXT, S2C_CONNECTION,
};
use crate::msg_io::{
    msg_badread, msg_readcount, MSG_ReadByte, MSG_ReadLong, MSG_ReadShort, MSG_ReadString,
};
use crate::packet_error::{numeric_report, Disposition, Host_PacketError};
use crate::prepend_decimal;
#[cfg(all(feature = "cl_entities_hw", feature = "cl_predict_hw"))]
use crate::entity_update::hw::MAX_PACKED_PROJECTILES;
#[cfg(all(feature = "cl_entities_hw", feature = "cl_predict_hw"))]
use crate::shared_consts::HW_MAX_CLIENTS;

#[path = "info_pair.rs"]
mod info_pair;
use crate::libc_ffi::{
    Cmd_TryInvoke, Host_TryHWDisconnect, Host_TryLoadingStatus, Host_TryPacketPrint,
    Host_TryWaitingForServer,
};

extern "C" {
    fn HWCL_ReliableMessage() -> *mut crate::sizebuf::SizeBufC;
    fn Host_TryHWRequestNextDownload(list: DownloadList) -> c_int;
    fn Host_TrySendConnect(send: unsafe extern "C" fn(c_int, *mut c_char),
                           length: c_int, data: *mut c_char) -> c_int;
    fn Host_TryLoadingRetry(text: *const c_char) -> c_int;
    fn Host_TryDownloadProgress(text: *const c_char, ended: *mut c_int) -> c_int;
}

const RECENT: usize = 8;
type Address = [core::mem::MaybeUninit<u8>; 59];

// Strip a typed scheme once. Never truncate a quoted connect argument:
// a shortened address could name a different server.
fn join_address(src: &core::ffi::CStr) -> Option<&[u8]> {
    let mut host = src;
    while host.to_bytes().first() == Some(&b' ') { host = &host[1..]; }
    let mut s = crate::cl_join::world_address(host).unwrap_or(host).to_bytes();
    while let Some(rest) = s.strip_suffix(b" ") { s = rest; }
    if s.is_empty() || s.len() >= core::mem::size_of::<Address>() ||
        s.iter().any(|&b| !matches!(b, 32..=126) || matches!(b, b'"' | b';')) {
        return None;
    }
    Some(s)
}

fn store_address(dst: &mut Address, address: &[u8]) {
    for (slot, &byte) in dst.iter_mut().zip(address) { slot.write(byte); }
    dst[address.len()].write(0);
}

/// # Safety
/// Supply a terminated input separate from the writable 59-byte join buffer.
#[no_mangle]
pub unsafe extern "C" fn HWCL_NormalizeAddress(dst: &mut Address, src: *const c_char) -> c_int {
    // SAFETY: the menu keeps its input alive throughout the copy.
    let Some(address) = join_address(unsafe { core::ffi::CStr::from_ptr(src) }) else { return 0; };
    store_address(dst, address);
    1
}

/// Return the populated prefix length, or zero to leave history unchanged.
/// # Safety
/// All input strings are terminated, stable and separate from the output
/// rows until the menu publishes the result to its archived cvars.
#[no_mangle]
pub unsafe extern "C" fn HWCL_RecentServers(
    list: &mut [Address; RECENT], address: *const c_char, previous: &[*const c_char; RECENT],
) -> c_int {
    // SAFETY: no cvar writes occur until after this function returns.
    let Some(first) = join_address(unsafe { core::ffi::CStr::from_ptr(address) }) else { return 0; };
    store_address(&mut list[0], first);
    let mut count = 1;
    for &src in previous {
        // SAFETY: each archived string remains live for this entire pass.
        let Some(old) = join_address(unsafe { core::ffi::CStr::from_ptr(src) }) else { continue; };
        if old.eq_ignore_ascii_case(first) { continue; }
        store_address(&mut list[count], old);
        count += 1;
        if count == RECENT { break; }
    }
    count as c_int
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

fn valid_download(path: &[u8]) -> bool {
    // Require a subdirectory: never write beside the gamedir's config or paks.
    path.len() < MAX_QPATH && !path.starts_with(b".") && path.contains(&b'/')
        && !path.windows(2).any(|pair| pair == b"..")
        && !path.iter().any(|&b| b < 32 || b == 127 || b"\\:<>\"|?*".contains(&b))
        && path.split(|&b| b == b'/').all(download_component)
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum DownloadList { None, Sound, Model, Skin }

#[repr(C)]
pub struct Transfer {
    name: QPath,
    tempname: [c_char; MAX_QPATH + 4],
    percent: c_int,
    bytes: core::ffi::c_long,
    pub(crate) list: DownloadList,
    pub(crate) cursor: c_int,
}

impl Transfer {
    pub(crate) fn clear_file(&mut self) {
        self.name[0] = 0;
        self.tempname[0] = 0;
        self.percent = 0;
        self.bytes = 0;
    }
}

/// # Safety
/// The callback, if present, closes the stream belonging to this transfer.
unsafe fn discard_partial(file: *mut Transfer, cleanup: Option<unsafe extern "C" fn()>) -> c_int {
    if let Some(remove) = cleanup {
        // SAFETY: no transfer borrow spans the checked stream callback.
        let result = unsafe { Cmd_TryInvoke(remove) };
        if result != 0 { return result; }
    }
    // SAFETY: cleanup has returned and no longer needs the temporary path.
    unsafe { (*file).clear_file() };
    0
}

/// # Safety
/// The client owns the transfer and queue. Supply the matching stream cleanup
/// callback when a partial file is open. It consumes the live temporary name.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryCancelDownload(
    file: *mut Transfer, message: *mut crate::sizebuf::SizeBufC,
    cleanup: Option<unsafe extern "C" fn()>,
) -> c_int {
    // SAFETY: snapshot progress before cleanup and reset the walk only
    // after both checked operations return without interrupting the host.
    unsafe {
        let result = download_progress(file, (*file).percent, Progress::Canceled, message);
        if result != 0 { return result; }
        let result = discard_partial(file, cleanup);
        if result != 0 { return result; }
        (*file).list = DownloadList::None;
        (*file).cursor = 0;
    }
    0
}

#[forbid(unsafe_code)]
fn stage_download(file: &mut Transfer, path: &[u8]) {
    file.bytes = 0;
    file.percent = 0;
    for (i, &byte) in path.iter().enumerate() {
        file.name[i] = byte as c_char;
        file.tempname[i] = byte as c_char;
    }
    file.name[path.len()] = 0;
    file.tempname[path.len()..path.len() + 5].copy_from_slice(&b".tmp\0".map(|b| b as c_char));
}

/// # Safety
/// The terminated precache or skin name stays live and unchanged through
/// lookup. The client owns disjoint transfer, queue and result storage.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryCheckDownload(
    name: *const c_char, file: *mut Transfer, message: *mut crate::sizebuf::SizeBufC,
    requested: *mut c_int,
) -> c_int {
    const PREFIX: &[u8] = b"download ";
    const TITLE: &[u8] = b"Downloading ";
    extern "C" {
        fn Host_TryHWFileExists(name: *const c_char, found: *mut c_int) -> c_int;
    }
    // SAFETY: the name is terminated and immutable through lookup. Only a
    // queued request suspends the walk; a refusal or cache hit owns nothing.
    unsafe { *requested = 0 };
    let path = unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes();
    if !valid_download(path) {
        let mut line = [0u8; 128];
        let mut out = ByteWriter { buf: &mut line, len: 0 };
        out.put(b"Refusing to download unsafe path ");
        let room = out.buf.len() - out.len - 1;
        out.put(&path[..path.len().min(room)]);
        if path.len() < room { out.put(b"\n"); }
        // SAFETY: the last byte remains zero even for a clipped diagnostic.
        return unsafe { Host_TryPacketPrint(line.as_ptr().cast()) };
    }
    let mut found = 0;
    // SAFETY: the checked lookup retains neither the name nor the stack result.
    let result = unsafe { Host_TryHWFileExists(name, &mut found) };
    if result != 0 || found != 0 { return result; }
    let mut command = [0; PREFIX.len() + MAX_QPATH];
    let mut status = [0; TITLE.len() + 63 + 5];
    // SAFETY: the checked miss leaves the transfer exclusively ours.
    stage_download(unsafe { &mut *file }, path);
    let mut cmd = ByteWriter { buf: &mut command, len: 0 };
    cmd.put(PREFIX);
    cmd.put(path);
    let mut notice = ByteWriter { buf: &mut status, len: 0 };
    notice.put(TITLE);
    notice.put(path);
    let title_end = notice.len;
    notice.put(b"...\n");
    // The plaque update restarts the loading timeout. Do not queue a request
    // if either callback aborts, or hold a transfer borrow across the calls.
    // SAFETY: both stack strings remain terminated through reliable submission.
    let result = unsafe { Host_TryPacketPrint(status.as_ptr().cast()) };
    if result != 0 { return result; }
    status[title_end] = 0;
    let result = unsafe { Host_TryLoadingStatus(status.as_ptr().cast()) };
    if result != 0 { return result; }
    unsafe {
        crate::msg_io::MSG_WriteStringCmd(message, command.as_ptr().cast());
        *requested = 1;
    }
    0
}

/// Advance past holes without renumbering wire slots. Downloads resume at
/// the next row after yielding to the filesystem; loaders use the same walk.
/// # Safety
/// The client owns count terminated MAX_QPATH rows. Keep the table live
/// through use of the returned pointer, including any loading callbacks.
pub(crate) unsafe fn next_precache(
    names: *const QPath, count: c_int, cursor: &mut c_int,
) -> Option<(c_int, *const c_char)> {
    *cursor = (*cursor).max(1);
    while *cursor < count {
        let index = *cursor;
        *cursor += 1;
        // SAFETY: the one-based index is below the finalized table bound.
        let name = unsafe { names.add(index as usize).cast::<c_char>() };
        if unsafe { *name } != 0 { return Some((index, name)); }
    }
    None
}

// Validate the complete candidate, even when its decoration takes it past
// MAX_QPATH. The longest form is skins/<63 bytes>.pcx plus the terminator.
pub(crate) const DOWNLOAD_PATH_LEN: usize = 6 + MAX_QPATH + 4;

#[forbid(unsafe_code)]
pub(crate) fn download_path(
    path: &mut [u8; DOWNLOAD_PATH_LEN], prefix: &[u8], name: &[u8], suffix: &[u8],
) {
    let mut out = ByteWriter { buf: path, len: 0 };
    out.put(prefix);
    out.put(name);
    out.put(suffix);
    out.put(b"\0");
}

/// # Safety
/// The finalized table holds `count` terminated rows throughout the walk.
/// The transfer, queue and server count stay live across checked callbacks.
/// The loader may return a terminated missing world row live through reporting.
/// Supply the partial stream cleanup callback as for HWCL_TryCancelDownload.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryPrecacheDownloads(
    names: *const QPath, count: c_int, list: DownloadList, file: *mut Transfer,
    message: *mut crate::sizebuf::SizeBufC, server: *const c_int,
    cleanup: Option<unsafe extern "C" fn()>,
    load: unsafe extern "C" fn(c_int, *mut *const c_char) -> c_int,
) -> c_int {
    let mut sound = [0; DOWNLOAD_PATH_LEN];
    // SAFETY: the cursor borrow ends before lookup or any host callback.
    unsafe { (*file).list = list };
    let mut requested = 0;
    while let Some((_, name)) = unsafe { next_precache(names, count, &mut (*file).cursor) } {
        let path = if list == DownloadList::Model {
            // Inline brushes are loaded from the BSP, never downloaded.
            if unsafe { *name } == b'*' as c_char { continue; }
            name
        } else {
            // SAFETY: the finalized row is terminated. Copy only its live
            // prefix and release the table borrow before the checked lookup.
            let row = unsafe { core::ffi::CStr::from_ptr(name) };
            download_path(&mut sound, b"sound/", row.to_bytes(), b"");
            sound.as_ptr().cast()
        };
        // SAFETY: both paths stay live through synchronous validation and submission.
        let result = unsafe { HWCL_TryCheckDownload(path, file, message, &mut requested) };
        if result != 0 || requested != 0 { return result; }
    }
    // SAFETY: the walk is exhausted and no row or transfer borrow remains.
    let result = unsafe { HWCL_TryCancelDownload(file, message, cleanup) };
    if result != 0 { return result; }
    let models = list == DownloadList::Model;
    let mut missing = core::ptr::null();
    // SAFETY: load returns a live table row on world failure. Sample the
    // current server count after loading, not before the filesystem callbacks.
    unsafe {
        let result = load(models as c_int, &mut missing);
        if result != 0 { return result; }
        if missing.is_null() {
            let step = if models { SignonStep::Prespawn } else { SignonStep::ModelList };
            return try_send_signon(message, step, *server);
        }
        let name = if *missing == 0 { c"(none)".as_ptr() } else { missing };
        let result = missing_asset::<true>(name);
        if result != 0 { return result; }
        Host_TryHWDisconnect()
    }
}

enum Progress { More, Canceled, Failed, Complete }

#[forbid(unsafe_code)]
fn progress_line(line: &mut [u8; 65], file: &Transfer, status: &Progress) -> usize {
    let mut out = ByteWriter { buf: line, len: 0 };
    let cells = (file.percent / 10).clamp(0, 10) as usize;
    out.put(b"[");
    out.put(&b"=========="[..cells]);
    out.put(&b"          "[cells..]);
    out.put(b"] ");
    let mut digits = [0; 11];
    let start = prepend_decimal(&mut digits, file.percent);
    out.put(&b"   "[..3usize.saturating_sub(digits.len() - start)]);
    out.put(&digits[start..]);
    out.put(b"% ");
    out.number(file.bytes);
    out.put(b" B");
    match status {
        Progress::More => {}
        Progress::Canceled => out.put(b" canceled"),
        Progress::Failed => out.put(b" failed"),
        Progress::Complete => out.put(b" complete"),
    }
    out.len
}

/// # Safety
/// The client owns the transfer and reliable queue. Only a committed
/// intermediate block may request another block.
/// Checked progress and plaque callbacks consume their inputs synchronously.
unsafe fn download_progress(
    file: *mut Transfer, reported: c_int, status: Progress,
    message: *mut crate::sizebuf::SizeBufC,
) -> c_int {
    // SAFETY: release the transfer borrow before any host callback.
    let file = unsafe { &mut *file };
    // Legacy hwsv arithmetic can wrap mid-file. Don't turn overflow into 100%.
    if reported <= 100 { file.percent = file.percent.max(reported); }
    let mut line = [0; 65]; // reserve a newline for one-block completion
    let len = progress_line(&mut line, file, &status);
    if !matches!(status, Progress::More) {
        let mut ended = 0;
        // SAFETY: the zero-filled suffix terminates the local line. The host
        // reports whether it replaced a transient line through the local flag.
        let result = unsafe { Host_TryDownloadProgress(line.as_ptr().cast(), &mut ended) };
        if result != 0 || ended != 0 || reported != 100 { return result; }
        // A one-block file never opened a transient line. Print it once.
        line[len] = b'\n';
        // SAFETY: the extra zero byte keeps the line terminated.
        return unsafe { Host_TryPacketPrint(line.as_ptr().cast()) };
    }

    // Keep numbers first so only the filename can be clipped by the plaque.
    let mut plaque = [0; 64];
    let mut out = ByteWriter { buf: &mut plaque, len: 0 };
    out.put(b"Downloading ");
    out.number(file.percent);
    out.put(b"% (");
    out.number(file.bytes / 1024);
    out.put(b" KB) ");
    out.path(&file.name[..63 - out.len]);
    // SAFETY: both strings are bounded and independent of the transfer before
    // the first checked callback. Only successful updates request another block.
    unsafe {
        let result = Host_TryDownloadProgress(line.as_ptr().cast(), core::ptr::null_mut());
        if result != 0 { return result; }
        let result = Host_TryLoadingStatus(plaque.as_ptr().cast());
        if result != 0 { return result; }
        crate::msg_io::MSG_WriteStringCmd(message, c"nextdl".as_ptr());
    }
    0
}

// Even ignored and over-limit payloads must be consumed.
enum DownloadBlock {
    Ignore, Refused, Overrun, Empty, Limit, More, Complete, ShortHeader, OpenError, WriteError,
}

struct DownloadPacket {
    kind: DownloadBlock,
    size: c_int,
    percent: c_int,
    payload: c_int,
    total: core::ffi::c_long,
}

/// # Safety
/// The packet thread owns MSG and supplies the selected buffer's cursize.
unsafe fn read_download_block(
    file: &Transfer, packet_size: c_int, limit: core::ffi::c_long,
) -> DownloadPacket {
    use DownloadBlock::*;
    let requested = file.list != DownloadList::None && file.name[0] != 0;
    let mut total = file.bytes;
    // Read both fields even on a short packet to preserve MSG's sticky error
    // and the exact cursor left by the two scalar reads.
    // SAFETY: exclusive packet cursor, sampled after both header reads.
    let (size, percent, payload, failed) = unsafe {
        (MSG_ReadShort(), MSG_ReadByte(), msg_readcount, msg_badread)
    };
    let kind = if failed != 0 {
        ShortHeader
    } else if size < 0 {
        if requested { Refused } else { Ignore }
    } else if size > packet_size - payload {
        Overrun
    } else {
        // SAFETY: the payload fits within the selected packet.
        unsafe { msg_readcount += size; }
        if !requested { Ignore }
        else if size == 0 { Empty }
        else if total > limit - core::ffi::c_long::from(size) { Limit }
        else {
            // Commit the proposed total only after a full fwrite.
            total += core::ffi::c_long::from(size);
            // Legacy hwsv percentage arithmetic can overflow above 100 mid-file.
            if percent == 100 { Complete } else { More }
        }
    };
    DownloadPacket { kind, size, percent, payload, total }
}

/// # Safety
/// The packet thread owns MSG, supplies its selected buffer's cursize and
/// keeps it live through the checked write. The host uses this transfer and queue.
/// Cleanup must remove the current partial file if open.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryDownloadBlock(
    file: *mut Transfer, packet_size: c_int, limit: core::ffi::c_long,
    message: *mut crate::sizebuf::SizeBufC,
    cleanup: Option<unsafe extern "C" fn()>,
) -> c_int {
    use DownloadBlock::*;
    // SAFETY: end the shared transfer borrow before any checked file I/O.
    let packet = unsafe { read_download_block(&*file, packet_size, limit) };
    if matches!(packet.kind, Ignore) { return 0; }
    extern "C" {
        fn Host_TryHWWriteBlock(offset: c_int, size: c_int, written: *mut c_int) -> c_int;
        fn Host_TryHWInstallDownload() -> c_int;
    }
    let mut written = 0;
    if matches!(packet.kind, More | Complete | Limit) {
        // Open before reporting the limit, but never write an over-limit byte.
        let size = if matches!(packet.kind, Limit) { 0 } else { packet.size };
        // SAFETY: decoding checked the payload range. The host writes the
        // count synchronously and no transfer borrow spans filesystem calls.
        let result = unsafe { Host_TryHWWriteBlock(packet.payload, size, &mut written) };
        if result != 0 { return result; }
    }
    let block = match packet.kind {
        _ if written < 0 => OpenError,
        More | Complete if written != packet.size => WriteError,
        More | Complete => {
            // SAFETY: publish the committed total before progress callbacks.
            unsafe { (*file).bytes = packet.total };
            if matches!(packet.kind, Complete) {
                // SAFETY: the full write left the matching stream open. Read
                // the live list only after installation and reporting succeed.
                let result = unsafe { Host_TryHWInstallDownload() };
                if result != 0 { return result; }
                return unsafe { Host_TryHWRequestNextDownload((*file).list) };
            }
            // SAFETY: no transfer borrow spans the checked progress update.
            return unsafe { download_progress(file, packet.percent, Progress::More, message) };
        }
        failure => failure,
    };
    let mut line = [0; 160];
    // SAFETY: snapshot the diagnostic before progress can call back into C.
    let transfer = unsafe { &*file };
    let percent = transfer.percent;
    let mut out = ByteWriter { buf: &mut line, len: 0 };
    match block {
        Refused => out.path_line(b"Server cannot send ", &transfer.name, b".\n"),
        Empty => out.path_line(b"Server sent an empty ", &transfer.name, b"; skipping it.\n"),
        Limit => {
            out.path(&transfer.name);
            out.put(b" exceeds the ");
            out.number(limit / (1024 * 1024));
            out.put(b" MB download limit; abandoned.\n\0");
        }
        OpenError => out.path_line(b"Unable to open ", &transfer.tempname, b" for writing.\n"),
        WriteError => out.path_line(b"Write error while downloading ", &transfer.name, b".\n"),
        _ => {}
    }
    // SAFETY: terminal progress never queues nextdl. Only print after the
    // transient line has closed successfully; no transfer borrow survives.
    let result = unsafe { download_progress(file, percent, Progress::Failed, message) };
    if result != 0 { return result; }
    let text = match block {
        ShortHeader => return 0,
        Overrun => c"HexenWorld download block overruns its packet.\n".as_ptr(),
        _ => line.as_ptr().cast(),
    };
    // SAFETY: report before removing the partial file. A skipped entry
    // retains its list and cursor; disconnect owns its own cancellation.
    let result = unsafe { Host_TryPacketPrint(text) };
    if result != 0 { return result; }
    if matches!(block, Overrun) { return unsafe { Host_TryHWDisconnect() }; }
    // SAFETY: cleanup releases the stream before the next walk can open one.
    let result = unsafe { discard_partial(file, cleanup) };
    if result != 0 { return result; }
    unsafe { Host_TryHWRequestNextDownload((*file).list) }
}

#[derive(Clone, Copy)]
pub(crate) enum Install { Installed, PathError, Exists, RenameError }

/// # Safety
/// A non-null target requires two terminated, resolved userdir paths and a
/// closed temporary stream. Null indicates that path resolution failed.
pub(crate) unsafe fn install_download(temp: *const c_char, target: *const c_char) -> Install {
    use crate::libc_ffi::{Sys_FileType, Sys_rename};
    extern "C" {
        fn FS_LookupBatchInvalidate();
    }
    if target.is_null() { return Install::PathError; }
    // SAFETY: synchronous filesystem calls consume the resolved paths.
    // Preserve a local file or directory that appeared during transfer.
    unsafe {
        if Sys_FileType(target) != 0 { return Install::Exists; }
        if Sys_rename(temp, target) != 0 { return Install::RenameError; }
        // The next precache lookup runs in the same loading batch.
        FS_LookupBatchInvalidate();
    }
    Install::Installed
}

/// # Safety
/// Same exclusive transfer, queue and synchronous callbacks as progress.
pub(crate) unsafe fn report_install(
    file: *mut Transfer, outcome: Install, message: *mut crate::sizebuf::SizeBufC,
) -> c_int {
    // SAFETY: finish reading the transfer before any checked host call.
    let transfer = unsafe { &*file };
    let percent = transfer.percent;
    let mut line = [0; 128];
    let mut out = ByteWriter { buf: &mut line, len: 0 };
    match outcome {
        Install::PathError => out.path_line(b"Download path for ", &transfer.name, b" is too long.\n"),
        Install::Exists => out.path_line(b"", &transfer.name, b" already exists; discarding the download.\n"),
        Install::RenameError => out.path_line(b"Failed to rename ", &transfer.tempname, b".\n"),
        // SAFETY: completion consumes the live transfer and queue synchronously.
        Install::Installed => return unsafe { download_progress(file, 100, Progress::Complete, message) },
    }
    // SAFETY: no transfer borrow survives either checked call.
    let result = unsafe { download_progress(file, percent, Progress::Failed, message) };
    if result != 0 { return result; }
    unsafe { Host_TryPacketPrint(line.as_ptr().cast()) }
}

// Limits count emitted bytes, not skipped separators or quotes.
#[forbid(unsafe_code)]
fn clean_value(dst: &mut [u8], src: &core::ffi::CStr) -> usize {
    let mut used = 0;
    for &b in src.to_bytes() {
        if used == dst.len() { break; }
        if b != b'\\' && b != b'"' {
            dst[used] = b;
            used += 1;
        }
    }
    used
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
/// The client owns the live reliable queue. Only fixed setinfo and signon
/// labels may be used; quoted playerclass is the longest complete command.
unsafe fn send_numbers(message: *mut crate::sizebuf::SizeBufC, fields: &[(&[u8], c_int)], tail: &[u8]) {
    let mut text = [0; b"setinfo \"playerclass\" \"-2147483648\"\0".len()];
    let line = numeric_report(&mut text, fields, tail, b"");
    // SAFETY: the terminated stack suffix survives both writes.
    unsafe { crate::msg_io::MSG_WriteStringCmd(message, line.as_ptr().cast()) };
}

/// # Safety
/// Run on the client thread with a fixed class or color command prefix.
unsafe fn set_info_number(prefix: &[u8], value: c_int) {
    // SAFETY: check the live channel before formatting each command.
    let message = unsafe { HWCL_ReliableMessage() };
    if message.is_null() { return; }
    // SAFETY: the live channel accepts one quoted class or color.
    unsafe { send_numbers(message, &[(prefix, value)], b"\"") };
}

/// # Safety
/// The client thread owns the current connection.
#[no_mangle]
pub unsafe extern "C" fn HWCL_SetPlayerClass(class: c_int) {
    // SAFETY: the client owns the current queue.
    unsafe { set_info_number(b"setinfo \"playerclass\" \"", class) };
}

/// # Safety
/// The client thread owns the current connection.
#[no_mangle]
pub unsafe extern "C" fn HWCL_SetColors(packed: c_int) {
    let (top, bottom) = color_components(packed);
    // SAFETY: reacquire the live queue for each ordered update.
    unsafe {
        set_info_number(b"setinfo \"topcolor\" \"", top);
        set_info_number(b"setinfo \"bottomcolor\" \"", bottom);
    }
}

/// # Safety
/// The client thread supplies a terminated player name.
/// The queue is used synchronously; no borrow spans a sizebuf diagnostic.
#[no_mangle]
pub unsafe extern "C" fn HWCL_SetPlayerName(name: *const c_char) {
    // SAFETY: the client thread owns the channel and its connection state.
    let message = unsafe { HWCL_ReliableMessage() };
    if message.is_null() { return; }
    const PREFIX: &[u8] = b"setinfo \"name\" \"";
    // Live updates allow 63 filtered bytes, unlike the 31-byte connect field.
    let mut line = [0; PREFIX.len() + 63 + 2];
    line[..PREFIX.len()].copy_from_slice(PREFIX);
    // SAFETY: the name remains terminated and stable through filtering.
    let name = unsafe { core::ffi::CStr::from_ptr(name) };
    let used = clean_value(&mut line[PREFIX.len()..PREFIX.len() + 63], name);
    line[PREFIX.len() + used] = b'"';
    // SAFETY: the queue is live and the local command survives diagnostics.
    unsafe { crate::msg_io::MSG_WriteStringCmd(message, line.as_ptr().cast()) };
}

#[repr(C)]
pub struct ConnectInfo {
    name: *const c_char,
    spectator: *const c_char,
    portals: c_int,
    class: c_int,
    colors: c_int,
}

const CONNECT_NAME_MAX: usize = crate::shared_consts::MAX_SCOREBOARDNAME - 1;
// Fixed wire bytes, two signed integers, two color nibbles and filtered text.
const CONNECT_MAX: usize =
    b"\xff\xff\xff\xffconnect  \"\\name\\\\playerclass\\\\topcolor\\\\bottomcolor\\\\spectator\\\\*cap\\A\"\n".len()
    + 2 * 11 + 2 * 2 + CONNECT_NAME_MAX + 47;

struct ByteWriter<'a> {
    buf: &'a mut [u8],
    len: usize,
}

#[forbid(unsafe_code)]
impl ByteWriter<'_> {
    fn put(&mut self, bytes: &[u8]) {
        let end = self.len + bytes.len();
        self.buf[self.len..end].copy_from_slice(bytes);
        self.len = end;
    }

    fn number(&mut self, value: impl Into<i64>) {
        let mut digits = [0; 20];
        let start = prepend_decimal(&mut digits, value);
        self.put(&digits[start..]);
    }

    fn path(&mut self, path: &[c_char]) {
        for &byte in path {
            if byte == 0 { break; }
            self.buf[self.len] = byte as u8;
            self.len += 1;
        }
    }

    fn path_line(&mut self, prefix: &[u8], path: &[c_char], suffix: &[u8]) {
        self.put(prefix);
        self.path(path);
        self.put(suffix);
        self.put(b"\0");
    }

    fn field(&mut self, value: &core::ffi::CStr, limit: usize) {
        self.len += clean_value(&mut self.buf[self.len..self.len + limit], value);
    }
}

#[forbid(unsafe_code)]
fn build_connect(
    packet: &mut [u8; CONNECT_MAX], name: &core::ffi::CStr, spectator: &core::ffi::CStr,
    portals: c_int, class: c_int, colors: c_int,
) -> usize {
    let mut out = ByteWriter { buf: packet, len: 0 };
    let (top, bottom) = color_components(colors);
    out.put(b"\xff\xff\xff\xffconnect ");
    out.number(portals);
    out.put(b" \"\\name\\");
    out.field(name, CONNECT_NAME_MAX);
    out.put(b"\\playerclass\\");
    out.number(class);
    out.put(b"\\topcolor\\");
    out.number(top);
    out.put(b"\\bottomcolor\\");
    out.number(bottom);
    // Check the raw cvar: a nonempty password may filter down to empty.
    if !matches!(spectator.to_bytes(), b"" | b"0") {
        out.put(b"\\spectator\\");
        out.field(spectator, 47);
    }
    out.put(b"\\*cap\\A\"\n");
    out.len
}

#[forbid(unsafe_code)]
fn connect_notice(buf: &mut [u8; CONNECT_MAX], address: &core::ffi::CStr, loading: Option<c_int>) {
    let mut out = ByteWriter { buf, len: 0 };
    out.put(b"Connecting to ");
    if loading.is_none() { out.put(b"HexenWorld server "); }
    out.put(address.to_bytes());
    out.put(b"...");
    match loading {
        None => out.put(b"\n"),
        Some(1) => {}
        Some(attempt) => {
            out.put(b" (retry ");
            out.number(attempt - 1);
            out.put(b")");
        }
    }
    out.put(b"\0");
}

#[repr(C)]
pub struct Handshake {
    started: f64,
    sent: f64,
    attempts: c_int,
}

/// Start a handshake or poll one in progress. Return the one-based send
/// number, zero while waiting, or -1 when the connection has timed out.
fn handshake_step(state: &mut Handshake, now: f64, start: c_int) -> c_int {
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

/// Return the checked host status for expiry, send and loading notices.
///
/// # Safety
/// The client thread owns the handshake. The non-exiting info getter returns
/// terminated cvars live through formatting. Send consumes only the supplied
/// prefix synchronously, without retaining the stack buffer. The server
/// address must not exit and returns a terminated HW address (64-byte buffer)
/// valid until the next conversion. No callback retains the formatted text.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryHandshake(
    state: *mut Handshake, now: f64, start: c_int, info: unsafe extern "C" fn() -> ConnectInfo,
    send_connect: unsafe extern "C" fn(c_int, *mut c_char),
    address: unsafe extern "C" fn() -> *const c_char,
) -> c_int {
    // SAFETY: release the handshake borrow before any checked host action.
    let attempt = unsafe { handshake_step(&mut *state, now, start) };
    if attempt < 0 {
        // SAFETY: the host copies the static message before returning to Rust.
        return unsafe {
            Host_PacketError(Disposition::Drop,
                c"No HexenWorld response after 15 seconds; check server address, port and firewall".as_ptr())
        };
    }
    if attempt == 0 { return 0; }
    // SAFETY: consume each address before another host call can overwrite
    // it. Both formats fit even with a full address and signed retry count.
    unsafe {
        // SAFETY: the due send samples terminated cvars. Both borrows end
        // before the transport callback, which consumes only the wire bytes.
        let ConnectInfo { name, spectator, portals, class, colors } = info();
        let mut packet = [0; CONNECT_MAX];
        let length = build_connect(&mut packet, core::ffi::CStr::from_ptr(name),
            core::ffi::CStr::from_ptr(spectator), portals, class, colors);
        let result = Host_TrySendConnect(send_connect, length as c_int, packet.as_mut_ptr().cast());
        if result != 0 { return result; }
        // The synchronous send is finished. Reuse its storage for each notice.
        connect_notice(&mut packet, core::ffi::CStr::from_ptr(address()), None);
        let result = Host_TryPacketPrint(packet.as_ptr().cast());
        if result != 0 { return result; }
        connect_notice(&mut packet, core::ffi::CStr::from_ptr(address()), Some(attempt));
        if attempt == 1 {
            Host_TryLoadingStatus(packet.as_ptr().cast())
        } else {
            // A retry changes the text without restarting the loading clock.
            Host_TryLoadingRetry(packet.as_ptr().cast())
        }
    }
}

#[cfg(feature = "cl_parse_h2")]
#[repr(C)]
pub struct ServerSettings {
    cdtrack: c_int,
    chokecount: c_int,
    piv: c_int,
    midi_name: [c_char; 64],
}

// Immutable addresses, not a snapshot: earlier services can change the fields.
#[cfg(all(feature = "cl_entities_hw", feature = "cl_predict_hw"))]
#[repr(C)]
pub struct CommandFields {
    settings: *mut ServerSettings,
    stats: *mut crate::ClientStats,
    entity: *mut c_int,
    flags: *mut c_int,
    clock: *mut crate::cl_clock::Clock,
    now: *const f64,
    ravens: *mut [crate::cl_packed_hw::Raven; MAX_PACKED_PROJECTILES],
    raven_count: *mut c_int,
    missiles: *mut [crate::cl_packed_hw::Missile; MAX_PACKED_PROJECTILES],
    missile_count: *mut c_int,
    baselines: *mut [crate::cl_entities_hw::Entity; crate::cl_entities_hw::ENTITIES],
    entities: *mut [crate::cl_entities_hw::Entity; crate::cl_entities_hw::ENTITIES],
    entity_sequence: *mut c_int,
    incoming_sequence: *const c_int,
    presentation: *mut [crate::cl_parse_h2::Presentation; HW_MAX_CLIENTS],
    levels: *mut [c_int; HW_MAX_CLIENTS],
    players: *mut crate::cl_entities_hw::Players,
    local: *const c_int,
    movement: *mut crate::cl_predict_hw::Flags,
    predictor: *mut crate::cl_predict_hw::Predictor,
    ack: *const c_int,
    oldbuttons: *const c_int,
    realtime: *const f64,
    teleport_until: *mut f64,
    trace: *const c_int,
    outgoing: *const c_int,
    snap: f32,
    reliable: *mut crate::sizebuf::SizeBufC,
    lists: *const [PrecacheList; 2],
    protocol: *mut c_int,
    servercount: *mut c_int,
    models_dirty: *mut c_int,
    particle_map: *const crate::cl_parse_h2::ParticleMap,
    transfer: *mut Transfer,
    download_limit: core::ffi::c_long,
    cleanup: unsafe extern "C" fn(),
}

/// # Safety
/// Same live packet and address table as HWCL_TryNextCommand. The selected
/// message remains current until a handler disconnects or aborts.
#[cfg(all(feature = "cl_entities_hw", feature = "cl_predict_hw"))]
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryServerMessage(packet_size: c_int, fields: &CommandFields) -> c_int {
    extern "C" {
        fn Host_TryHWRestartHandshake() -> c_int;
    }
    use crate::libc_ffi::HWCL_Active;
    use crate::svc_ops::*;
    loop {
        let mut command = -1;
        // SAFETY: only the address table survives checked calls. A handler
        // may replace level storage or drop the connection owning this packet.
        unsafe {
            let result = HWCL_TryNextCommand(packet_size, fields, &mut command);
            if result != 0 || command < 0 { return result; }
            let result = match command {
                SVC_DISCONNECT => return Host_TryHWDisconnect(),
                HW_SVC_SERVERDATA => crate::cl_parse_h2::try_server_signon(
                    fields.protocol, fields.servercount, fields.presentation, fields.entity, fields.reliable,
                ),
                HW_SVC_DOWNLOAD => HWCL_TryDownloadBlock(fields.transfer, packet_size, fields.download_limit,
                                            fields.reliable, Some(fields.cleanup)),
                action if action == SignonAction::Reconnect as c_int => {
                    // Recheck after the transition notice. A live channel keeps
                    // queued commands and sends `new` on its next normal frame.
                    let queue = HWCL_ReliableMessage();
                    if !queue.is_null() {
                        crate::msg_io::queue_hw_signon(queue);
                        continue;
                    }
                    let result = Host_TryHWDisconnect();
                    if result != 0 { return result; }
                    Host_TryHWRestartHandshake()
                }
                HW_SVC_MODELLIST => Host_TryHWRequestNextDownload(DownloadList::Model),
                HW_SVC_SOUNDLIST => Host_TryHWRequestNextDownload(DownloadList::Sound),
                action if action == SignonAction::Skins as c_int =>
                    Host_TryHWRequestNextDownload(DownloadList::Skin),
                _ => unreachable!("unhandled HW packet action"),
            };
            if result != 0 || HWCL_Active() == 0 { return result; }
        }
    }
}

/// Publish the next unconsumed handler opcode or -1 on EOF/error. A failed
/// fixangle callback returns its host status without reading the next opcode.
///
/// # Safety
/// The packet thread owns MSG and all disjoint live fields, including the
/// initialized entity and baseline tables and packed pools with counts in 0..=32. The
/// address table stays valid across callbacks. Use the selected packet size.
#[cfg(all(feature = "cl_entities_hw", feature = "cl_predict_hw"))]
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryNextCommand(
    packet_size: c_int, fields: &CommandFields, next: *mut c_int,
) -> c_int {
    use crate::cl_parse_h2::{self as parse, EffectReport};
    use crate::cl_packed_hw::{HWCL_ReadPackedMissiles, HWCL_ReadPackedRavens};
    use crate::libc_ffi::Host_TryHWCancelDownload;
    use crate::svc_ops::*;
    let settings = fields.settings;
    // SAFETY: the packet thread owns the cursor and disjoint live fields.
    // Borrow only for each decoder, never across the latch callback.
    unsafe {
        *next = -1;
        while msg_badread == 0 && msg_readcount < packet_size {
            match MSG_ReadByte() {
                SVC_NOP => {}
                command @ SVC_DISCONNECT => {
                    // Only hand the disconnect to C after the announcement.
                    let status = Host_TryPacketPrint(c"HexenWorld server disconnected.\n".as_ptr());
                    if status != 0 { return status; }
                    *next = command;
                    return 0;
                }
                command @ (SVC_UPDATESTAT | SVC_UPDATEFRAGS | HW_SVC_UPDATEENTERTIME | HW_SVC_UPDATESTATLONG) => parse::hw_hud(command, &mut *fields.stats),
                SVC_TIME => crate::cl_clock::read_server_time(&mut *fields.clock, *fields.now),
                SVC_STUFFTEXT => {
                    let mut action = SignonAction::Ignore;
                    let status = HWCL_TrySignonCommand(fields.reliable, &mut action);
                    if status != 0 { return status; }
                    match action {
                        SignonAction::Ignore | SignonAction::Spawn | SignonAction::Forward => continue,
                        SignonAction::Changing | SignonAction::Reconnect => {
                            extern "C" { fn Host_TryHWTransition(changing: c_int) -> c_int; }
                            // End old-level transfers and sounds before the notice.
                            // Only a completed reconnect notice may restart signon.
                            let changing = matches!(action, SignonAction::Changing);
                            let status = Host_TryHWTransition(changing as c_int);
                            if status != 0 { return status; }
                            let notice = if changing { c"\nChanging map...\n" } else { c"reconnecting...\n" };
                            let status = Host_TryPacketPrint(notice.as_ptr());
                            if status != 0 { return status; }
                            if changing { continue; }
                        }
                        SignonAction::Skins => {}
                    }
                    *next = action as c_int;
                    return 0;
                }
                command @ (SVC_SETVIEW | SVC_SETANGLE | HW_SVC_SMALLKICK | HW_SVC_BIGKICK
                    | HW_SVC_SET_VIEW_TINT | HW_SVC_SET_VIEW_FLAGS | HW_SVC_CLEAR_VIEW_FLAGS) => {
                    if parse::hw_view(command, &mut *fields.entity, &mut *fields.flags) {
                        // Even a partial fixangle is latched before testing badread.
                        let result = parse::latch_fixangle();
                        if result != 0 { return result; }
                    }
                }
                SVC_LIGHTSTYLE => { parse::read_lightstyle(true); }
                SVC_SPAWNBASELINE => crate::cl_entities_hw::HWCL_ReadBaseline(&mut *fields.baselines),
                SVC_CDTRACK => (*settings).cdtrack = MSG_ReadByte(),
                command @ (HW_SVC_UPDATEUSERINFO | HW_SVC_UPDATEPCLASS) => {
                    let result = parse::hw_identity(command, fields.presentation, fields.levels);
                    if result != 0 { return result; }
                }
                HW_SVC_PLAYERINFO => {
                    let result = crate::cl_entities_hw::HWCL_TryPlayerInfo(
                        fields.players, *fields.local, fields.movement, fields.predictor,
                        *fields.ack, *fields.oldbuttons, *fields.realtime, *fields.teleport_until,
                        fields.snap, *fields.entity, *fields.trace, *fields.outgoing,
                    );
                    if result != 0 { return result; }
                }
                HW_SVC_NAILS => HWCL_ReadPackedRavens(&mut *fields.ravens, &mut *fields.raven_count),
                HW_SVC_CHOKECOUNT => (*settings).chokecount = MSG_ReadByte(),
                command @ (HW_SVC_MODELLIST | HW_SVC_SOUNDLIST) => {
                    let models = command == HW_SVC_MODELLIST;
                    let mut end = 0;
                    let status = HWCL_TryPrecacheList(
                        &*fields.lists, models as c_int, *fields.protocol,
                        fields.models_dirty, *fields.servercount, fields.reliable, &mut end,
                    );
                    if status != 0 { return status; }
                    if end < 0 {
                        *next = SVC_DISCONNECT; // Disconnect without a second announcement.
                        return 0;
                    }
                    // Continuations are already queued. The old walk owns its
                    // count until cancellation and partial-file cleanup succeed.
                    if end > 0 {
                        let status = Host_TryHWCancelDownload();
                        if status != 0 { return status; }
                        *(*fields.lists)[models as usize].count = end;
                        *next = command;
                        return 0;
                    }
                }
                command @ (HW_SVC_PACKETENTITIES | HW_SVC_DELTAPACKETENTITIES) => crate::cl_entities_hw::HWCL_ReadPacketEntities(
                    &mut *fields.entities, &*fields.baselines, &mut *fields.entity_sequence,
                    *fields.incoming_sequence, (command == HW_SVC_DELTAPACKETENTITIES) as c_int, &mut *fields.clock, *fields.now,
                ),
                command @ (HW_SVC_MAXSPEED | HW_SVC_ENTGRAVITY) => crate::pmove::HWCL_ReadMoveVar(command),
                HW_SVC_UPDATE_INV => {
                    let result = parse::hw_inventory(
                        &raw mut (*fields.movement).movetype, &raw mut (*fields.movement).hasted,
                        fields.teleport_until,
                    );
                    if result != 0 { return result; }
                }
                HW_SVC_MIDI_NAME => { read_name(&raw mut (*settings).midi_name); }
                HW_SVC_PACKMISSILE => HWCL_ReadPackedMissiles(&mut *fields.missiles, &mut *fields.missile_count),
                HW_SVC_UPDATE_PIV => (*settings).piv = MSG_ReadLong(),
                command if parse::hw_skip_presentation(command) => {}
                HW_SVC_MUZZLEFLASH => crate::cl_entities_hw::HWCL_ParseMuzzleFlash(fields.players, fields.entities),
                HW_SVC_END_EFFECT => if parse::CL_EndHWEffect() == 0 { return 0; },
                HW_SVC_TURN_EFFECT => if parse::CL_TurnHWEffect() == 0 { return 0; },
                HW_SVC_UPDATE_EFFECT => {
                    let wire = parse::CL_UpdateHWEffect();
                    if msg_badread != 0 { return 0; }
                    if wire >= 0 {
                        let status = parse::report_effect(EffectReport::Update, wire as u8);
                        if status != 0 { return status; }
                    }
                }
                HW_SVC_MULTIEFFECT => {
                    let mut unknown = -1;
                    let status = parse::CL_TryMultiHWEffect(&mut unknown);
                    if status != 0 || msg_badread != 0 { return status; }
                    if unknown >= 0 { return parse::report_effect(EffectReport::Volley, unknown as u8); }
                }
                HW_SVC_START_EFFECT => {
                    let packet = crate::msg_io::packet_data();
                    let Ok(result) = crate::cl_effect::parse_hw_effect(packet, packet_size) else { return 1; };
                    if msg_badread != 0 { return 0; }
                    if result.wire >= 0 {
                        let known = result.known_layout != 0;
                        let status = parse::report_effect(EffectReport::Start { known }, result.wire as u8);
                        if status != 0 || !known { return status; }
                    }
                }
                SVC_TEMP_ENTITY => match crate::cl_tent::hw_temp_entity(*fields.now) {
                    0 => {}
                    -1 => return 0, // Missing or unknown type: no payload boundary.
                    status => return status,
                },
                command @ (HW_SVC_SERVERDATA | HW_SVC_DOWNLOAD) => {
                    *next = command;
                    return 0;
                }
                command => match parse::hw_presentation(command, &*fields.particle_map) {
                    0 => {}
                    -1 => return 0, // Unknown payload length: stop at the opcode.
                    status => return status,
                },
            }
        }
        if msg_badread != 0 {
            return Host_TryPacketPrint(c"Malformed HexenWorld server message.\n".as_ptr());
        }
    }
    0
}

/// Read a connectionless packet after the endpoint and marker checks.
/// Only a pending connection may start a channel; prints are independent.
///
/// # Safety
/// The packet thread owns the fresh MSG cursor and string scratch space.
/// Both callbacks must be synchronous client-thread actions. The channel
/// callback uses the packet's validated source address before any print.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryReply(
    connecting: c_int, accept_channel: unsafe extern "C" fn(), remember: unsafe extern "C" fn(),
) -> c_int {
    // SAFETY: HWCL_ProcessPacket selected the reader at the checked marker.
    let reply = unsafe { MSG_ReadLong(); MSG_ReadByte() };
    match reply {
        S2C_CONNECTION if connecting != 0 => {
            // SAFETY: each host boundary catches exits. No MSG or channel
            // borrow spans a callback. Record history only after both notices.
            unsafe {
                let result = Cmd_TryInvoke(accept_channel);
                if result != 0 { return result; }
                let result = Host_TryPacketPrint(c"HexenWorld connection accepted.\n".as_ptr());
                if result != 0 { return result; }
                let result = Host_TryWaitingForServer();
                if result != 0 { return result; }
                return Cmd_TryInvoke(remember);
            }
        }
        A2C_PRINT => {
            // The decoded datagram itself is not necessarily terminated.
            // SAFETY: consume the cursor and inspect its error before another read.
            let (message, failed) = unsafe { (MSG_ReadString(), msg_badread) };
            if failed == 0 {
                // SAFETY: the checked sink consumes terminated MSG scratch
                // as literal text before another string can overwrite it.
                return unsafe { Host_TryPacketPrint(message) };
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
    pub(crate) gamedir: [c_char; 64],
    pub(crate) levelname: [c_char; 1024],
    pub(crate) player: c_int,
    pub(crate) spectator: c_int,
}

// The wire names can be longer than their client display copies.
#[forbid(unsafe_code)]
pub(crate) fn level_notice(
    text: &mut [u8; 64 + 1024 + 128], protocol: c_int, game: &core::ffi::CStr,
    level: &core::ffi::CStr, player: c_int, spectator: bool,
) {
    let mut out = ByteWriter { buf: text, len: 0 };
    out.put(b"HexenWorld protocol ");
    out.number(protocol);
    out.put(b", game ");
    out.put(game.to_bytes());
    out.put(b", level ");
    out.put(level.to_bytes());
    out.put(b" (player ");
    out.number(player);
    if spectator { out.put(b", spectator"); }
    out.put(b").\n\0");
}

#[repr(C)]
pub enum SignonAction {
    Ignore, Forward, Spawn,
    // Local lifecycle actions share the dispatch result with wire bytes.
    Skins = 256, Changing, Reconnect,
}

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

/// # Safety
/// The client thread owns the active reader, separate reliable queue and
/// action output. The checked console and loading callbacks are installed.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TrySignonCommand(
    message: *mut crate::sizebuf::SizeBufC, action: *mut SignonAction,
) -> c_int {
    use crate::libc_ffi::Host_TryPacketDebug;
    // SAFETY: sample the same reader before dispatching any host calls.
    let (line, failed) = unsafe { (MSG_ReadString(), msg_badread) };
    unsafe { *action = SignonAction::Ignore };
    if failed != 0 { return 0; }

    // Keep the exact command in the diagnostic buffer: a callback can reuse
    // MSG scratch before we forward the original spelling and trailing LF.
    const PREFIX: &[u8] = b"HexenWorld server command: ";
    let mut text = [core::mem::MaybeUninit::<u8>::uninit(); PREFIX.len() + 2048];
    // SAFETY: MSG scratch is terminated and stable until the first callback.
    let input = unsafe { core::ffi::CStr::from_ptr(line) };
    let command = signon_action(input.to_bytes());
    let bytes = input.to_bytes_with_nul();
    let snapshot = &mut text[..PREFIX.len() + bytes.len()];
    for (dst, &byte) in snapshot.iter_mut().zip(PREFIX.iter().chain(bytes)) {
        dst.write(byte);
    }
    // SAFETY: both checked callbacks consume stack or static text synchronously.
    let status = unsafe { Host_TryPacketDebug(snapshot.as_ptr().cast()) };
    if status != 0 { return status; }
    if matches!(command, SignonAction::Spawn) {
        let status = unsafe { Host_TryLoadingStatus(c"Spawning".as_ptr()) };
        if status != 0 { return status; }
    }
    if matches!(command, SignonAction::Spawn | SignonAction::Forward) {
        // SAFETY: both cases have the four-byte cmd prefix. The queue is
        // disjoint from the snapshot and the terminator is still live.
        let payload = &snapshot[PREFIX.len() + b"cmd ".len()..];
        unsafe { crate::msg_io::MSG_WriteStringCmd(message, payload.as_ptr().cast()) };
    }
    // SAFETY: publish only after all checked calls succeeded.
    unsafe { *action = command };
    0
}

/// # Safety
/// Own the active message reader and provide a writable array disjoint from
/// its string scratch. Consume the scratch before reading another string.
unsafe fn read_name<const N: usize>(dst: *mut [c_char; N]) -> bool {
    // SAFETY: MSG_ReadString terminates its scratch even on a short read.
    unsafe { crate::strlcpy::q_strlcpy(dst.cast(), MSG_ReadString(), N) < N }
}

pub(crate) enum SignonStep {
    SoundList, ModelList, Prespawn, Begin,
}

/// # Safety
/// The packet thread owns the reliable queue and supplies a local step.
unsafe fn send_signon(
    message: *mut crate::sizebuf::SizeBufC, step: SignonStep, server: c_int, offset: c_int,
) {
    let prefix: &[u8] = match step {
        SignonStep::SoundList => b"soundlist ",
        SignonStep::ModelList => b"modellist ",
        SignonStep::Prespawn => b"prespawn ",
        SignonStep::Begin => b"begin ",
    };
    let fields: [(&[u8], c_int); 2] = [(prefix, server), (b" ", offset)];
    let count = if matches!(step, SignonStep::Begin) { 1 } else { 2 };
    // SAFETY: the packet thread owns the queue; only begin omits the offset.
    unsafe { send_numbers(message, &fields[..count], b"") };
}

// Only phase transitions update the plaque. List continuations use send_signon
// directly, without restarting the loading timeout or repeating announcements.
unsafe fn announce_phase(text: Option<&core::ffi::CStr>, plaque: &core::ffi::CStr) -> c_int {
    // SAFETY: both checked callbacks consume terminated strings synchronously.
    if let Some(text) = text {
        let result = unsafe { Host_TryPacketPrint(text.as_ptr()) };
        if result != 0 { return result; }
    }
    unsafe { Host_TryLoadingStatus(plaque.as_ptr()) }
}

/// # Safety
/// Called on the client thread with checked console and plaque callbacks.
pub(crate) unsafe fn announce_skins(cursor: c_int) -> c_int {
    let text = (cursor == 0).then_some(c"Checking HexenWorld player skins...\n");
    // SAFETY: resuming the walk refreshes only the plaque.
    unsafe { announce_phase(text, c"Checking player skins") }
}

/// # Safety
/// The asset name and installed filesystem roots must remain terminated and
/// live on the precache thread. The checked sink copies the stack text.
#[cold]
pub(crate) unsafe fn missing_asset<const WORLD: bool>(name: *const c_char) -> c_int {
    // SAFETY: consume the installed paths on the precache thread before
    // invoking either checked sink. No filesystem storage is retained.
    let (asset, game, base, user) = unsafe {
        use core::ffi::CStr;
        (CStr::from_ptr(name).to_bytes(),
         CStr::from_ptr((&raw const fs_gamedir_nopath).cast()).to_bytes(),
         CStr::from_ptr(FS_GetBasedir()).to_bytes(),
         CStr::from_ptr(FS_GetUserbase()).to_bytes())
    };
    let parts: [&[u8]; 9] = if WORLD {
        [b"\nHexenWorld: the map ", asset, b" could not be found or downloaded (gamedir ", game,
         b").  Disconnecting.\nInstall hw/pak4.pak and the server's mod assets under ",
         base, b" (or ", user, b").\n\n"]
    } else {
        [b"HexenWorld missing model: ", asset, b"\nInstall hw/pak4.pak and the server's ", game,
         b" mod assets under ", base, b" (or ", user,
         b").\nSiege additionally needs siege/maps/siege.bsp and its mod assets."]
    };
    // Preserve the former snprintf bound without clearing two full paths.
    let mut text = [core::mem::MaybeUninit::<u8>::uninit(); 2 * 4096 + 320];
    let mut used = 0;
    for byte in parts.into_iter().flatten().take(text.len() - 1) {
        text[used].write(*byte);
        used += 1;
    }
    text[used].write(0);
    let out = text.as_ptr().cast();
    // SAFETY: the initialized prefix ends in NUL and outlives the checked call.
    unsafe {
        if WORLD { Host_TryPacketPrint(out) } else { Host_PacketError(Disposition::Drop, out) }
    }
}

/// # Safety
/// The client thread owns the live netchan queue and supplies a local step.
/// The command stays on the stack through both reliable buffer reservations.
pub(crate) unsafe fn try_send_signon(
    message: *mut crate::sizebuf::SizeBufC, step: SignonStep, server: c_int,
) -> c_int {
    // SAFETY: checked calls consume static text before queue submission.
    let result = unsafe {
        match step {
            SignonStep::SoundList => announce_phase(None, c"Receiving sound list"),
            SignonStep::ModelList => announce_phase(None, c"Receiving model list"),
            SignonStep::Prespawn => announce_phase(
                Some(c"HexenWorld precache lists received; requesting signon.\n"),
                c"Receiving world state",
            ),
            SignonStep::Begin => 0,
        }
    };
    if result != 0 { return result; }
    // SAFETY: initial requests always start at offset zero.
    unsafe { send_signon(message, step, server, 0) };
    0
}

// Chunks can populate sparse rows before publishing the final count. Clear
// both full tables so a gap on the next map cannot expose an old filename.
#[no_mangle]
pub extern "C" fn HWCL_ResetPrecache(
    models: &mut [QPath; H2_MAX_MODELS], sounds: &mut [QPath; H2_MAX_SOUNDS],
    model_count: &mut c_int, sound_count: &mut c_int, models_dirty: &mut c_int,
) {
    models.fill([0; MAX_QPATH]);
    sounds.fill([0; MAX_QPATH]);
    // Slot zero is reserved in both lists.
    *model_count = 1;
    *sound_count = 1;
    *models_dirty = 1;
}

#[repr(C)]
pub struct PrecacheList {
    names: *mut QPath,
    limit: c_int,
    count: *mut c_int,
}

/// # Safety
/// The client owns sound and model tables with the stated capacities and live
/// counts. The dirty flag, result, reader and reliable queue are disjoint.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryPrecacheList(
    lists: &[PrecacheList; 2], models: c_int, protocol: c_int, models_dirty: *mut c_int,
    server: c_int, message: *mut crate::sizebuf::SizeBufC, completed: *mut c_int,
) -> c_int {
    let models = models != 0;
    let list = &lists[models as usize];
    let dirty = if models { models_dirty } else { core::ptr::null_mut() };
    // SAFETY: the selected capacity and count belong to the same table.
    let end = unsafe {
        read_precache_list(list.names, list.limit, protocol >= PROTOCOL_VERSION_EXT,
            *list.count, dirty, server, message)
    };
    if end < 0 {
        let text = if models { c"HexenWorld model list offset out of range.\n" }
                   else { c"HexenWorld sound list offset out of range.\n" };
        // SAFETY: the checked callback consumes static text synchronously.
        let result = unsafe { Host_TryPacketPrint(text.as_ptr()) };
        if result != 0 { return result; }
    }
    // SAFETY: the caller publishes the new high-water mark after cancellation.
    unsafe { *completed = end };
    0
}

/// Return the final high-water count, zero while incomplete, or -1 for a
/// bad offset. Only a complete non-final chunk produces a signon reply.
/// # Safety
/// The packet thread owns limit writable MAX_QPATH rows, a separate live
/// reliable queue and, for models only, an exclusive cache invalidation flag.
unsafe fn read_precache_list(
    names: *mut QPath, limit: c_int, chunked: bool, count: c_int,
    models_dirty: *mut c_int, server: c_int, message: *mut crate::sizebuf::SizeBufC,
) -> c_int {
    let read_offset = || if chunked { unsafe { MSG_ReadLong() } } else { 0 };
    let offset = read_offset();
    // Validate before converting the zero-based offset to a one-based slot.
    if !(0..limit).contains(&offset) { return -1; }
    // A short record can still replace names before the read fails.
    if let Some(dirty) = unsafe { models_dirty.as_mut() } { *dirty = 1; }
    let mut index = offset + 1;
    loop {
        // HW drains excess names to reach the continuation, unlike H2.
        // SAFETY: the caller owns the reader and all limit rows of this table.
        let entry = unsafe { crate::msg_io::read_precache_path(names, limit, &mut index, true) };
        if unsafe { msg_badread } != 0 { return 0; }
        if matches!(entry, crate::msg_io::PrecacheEntry::End) { break; }
    }
    let continuation = read_offset();
    if unsafe { msg_badread } != 0 { return 0; }
    if continuation != 0 {
        let step = if models_dirty.is_null() { SignonStep::SoundList } else { SignonStep::ModelList };
        // SAFETY: the trailer is complete and the outgoing queue is disjoint.
        unsafe { send_signon(message, step, server, continuation) };
        return 0;
    }
    count.max(index)
}

/// Stop before reading the player: FS_HWGamedir can reject the directory
/// or abort the frame. Unsupported protocols never consume the server count.
///
/// # Safety
/// Run on the client thread with an active packet cursor. The caller
/// supplies distinct aligned writable outputs outside the reader's storage.
/// The checked mount consumes a terminated name or null synchronously and
/// must not replace the selected packet or retain pointers into the record.
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryReadServerData(
    data: *mut ServerData,
    protocol: *mut c_int,
    servercount: *mut c_int,
    status: *mut c_int,
) -> c_int {
    extern "C" {
        fn Host_TryHWMount(dir: *const c_char, mounted: *mut c_int) -> c_int;
    }
    // SAFETY: signon owns the cursor and the protocol output.
    let version = unsafe { MSG_ReadLong() };
    unsafe { *protocol = version };
    if version != OLD_PROTOCOL_VERSION && !hw_protocol::supported(version) {
        let mut line = [0; 80];
        let mut out = ByteWriter { buf: &mut line, len: 0 };
        out.put(b"HexenWorld server returned unsupported protocol ");
        out.number(version);
        out.put(b".\n\0");
        // SAFETY: no client borrow spans the checked diagnostic, and
        // cancellation preempts disconnect.
        unsafe {
            let result = Host_TryPacketPrint(line.as_ptr().cast());
            if result != 0 { return result; }
            *status = 0;
        }
        return 0;
    }
    // SAFETY: both outputs are disjoint from the message and its scratch.
    unsafe { *servercount = MSG_ReadLong() };
    // Reset the previous level even on an invalid directory, but never
    // pass a truncated name to the filesystem. No borrow spans the mount.
    let dir = unsafe { &raw mut (*data).gamedir };
    // SAFETY: the directory field is writable and separate from MSG scratch.
    let valid = unsafe { read_name(dir) && msg_badread == 0 };
    let mut mounted = 0;
    // SAFETY: the checked host consumes the name synchronously and writes
    // only the disjoint result. A null name resets without mounting.
    let name: *const c_char = if valid { dir.cast() } else { core::ptr::null() };
    let result = unsafe { Host_TryHWMount(name, &mut mounted) };
    if result != 0 { return result; }
    if !valid {
        // SAFETY: the reset completed and the host copies this static message.
        return unsafe {
            Host_PacketError(Disposition::Drop, c"Invalid HexenWorld server game directory".as_ptr())
        };
    }
    let mut line = [0; 112];
    let mut out = ByteWriter { buf: &mut line, len: 0 };
    // SAFETY: read_name initialized only the prefix through the first NUL.
    let game = unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes();
    if mounted == 0 {
        out.put(b"Invalid HexenWorld server game directory: ");
        out.put(game);
        out.put(b"\0");
        // SAFETY: report the terminated diagnostic without publishing the header.
        return unsafe { Host_PacketError(Disposition::Drop, line.as_ptr().cast()) };
    }
    out.put(b"HexenWorld server set the gamedir to ");
    out.put(game);
    out.put(b"\n\0");
    // SAFETY: publish the accepted header before the checked print.
    unsafe {
        *status = 1;
        let result = Host_TryPacketPrint(line.as_ptr().cast());
        if result != 0 { return result; }
    }
    // SAFETY: the caller owns the resumed cursor and writable level name.
    let slot = unsafe { MSG_ReadByte() };
    unsafe { read_name(&raw mut (*data).levelname) };
    // Even on badread the original finishes the state reset / partial reads.
    // SAFETY: signon owns both the active reader and the prediction settings.
    unsafe { crate::pmove::read_movevars(version >= PROTOCOL_VERSION) };
    // SAFETY: this is the same reader's error flag after all ordered reads.
    if unsafe { msg_badread != 0 } {
        return 0;
    }
    // SAFETY: publish the remaining fields only after a complete read.
    unsafe {
        (*data).player = slot & 127;
        (*data).spectator = (slot & 128 != 0) as c_int;
    }
    0
}
