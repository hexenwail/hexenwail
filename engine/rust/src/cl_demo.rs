// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II demo recording, playback and rewind (cl_demo/tests/cl_demo.c).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// A demo wraps packets, not service commands: all H2 dialects go to the
// ordinary parser, including during a silent seek. Disconnect, map and message parsing may
// re-enter the demo API or abort the host. Run them under checked calls;
// never borrow a client field, command token or key across those calls.

use crate::cmd::{cmd_source, execute_string, Cbuf_InsertText, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::packet_error::{trace_text, Fixed};
use crate::fs_bases::MAKEPATH_USERDIR;
use crate::quakefs::{FS_fclose, FS_fgetc, FS_fread, FS_fseek, FS_ftell, FS_MakePath_BUF, FS_OpenFileHandle, GAME_PORTALS};
use crate::quakestore::{Path, PATH_MAX};
use crate::vm_callback::invoke;
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int, c_long, c_void, CStr};
use core::mem::MaybeUninit;
use core::{ptr, slice};

const SIGNONS: c_int = 4;
const CONNECTED: c_int = 2;
const DISCONNECTED: c_int = 1;
const SVC_NOP: u8 = crate::svc_ops::SVC_NOP as u8;

use crate::client_static::{cls, COMMAND_SIZE, DEMO_LABEL_SIZE, DEMO_STEM_SIZE};

#[no_mangle]
pub static mut intro_playing: c_int = 0;

extern "C" {
    static mut snd_mute_starts: c_int;
    static mut host_framecount: c_int;
    static mut realtime: f64;
    fn fwrite(data: *const c_void, size: usize, count: usize, file: *mut c_void) -> usize;
    fn fflush(file: *mut c_void) -> c_int;
    fn fclose(file: *mut c_void) -> c_int;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    static mut net_message: SizeBufC;
    static mut host_frametime: f64;
    fn Key_GetDest() -> c_int;
    fn Key_IsDown(key: c_int) -> c_int;
    fn NET_GetMessage(socket: *mut c_void) -> c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    #[cfg(not(feature = "engine_storage"))]
    static CL_TEnts_Regions: [Region; 3];
    #[cfg(not(feature = "engine_storage"))]
    static CL_Effects_Regions: [Region; 3];
    static CL_Muzzle_Regions: [Region; 2];
    #[cfg(not(feature = "engine_storage"))]
    static V_Regions: [Region; 5];
    fn CL_Muzzle_AfterRestore();
}

/// # Safety
/// The host thread owns the live demo fields and frame clock.
unsafe fn clock() -> Clock {
    // SAFETY: copy only scalars from the live client before any callbacks.
    let (time, mtime, now, frame) = unsafe {
        (*Demo_Fields.time, *Demo_Fields.mtime, realtime, host_framecount)
    };
    // SAFETY: the same thread owns the persistent playback state.
    let client = unsafe { &*(&raw const cls) };
    Clock {
        time, mtime, realtime: now, speed: client.demospeed, start_time: client.td_starttime,
        frame, last_frame: client.td_lastframe, start_frame: client.td_startframe,
        signon: client.signon, playback: client.demoplayback, timedemo: client.timedemo,
    }
}


// -------------------------------------------------------------------------
// Clocks and packet transport. No parser or protocol-specific state here.

struct Clock {
    time: f64,
    mtime: f64,
    realtime: f64,
    speed: f32,
    start_time: f32,
    frame: c_int,
    last_frame: c_int,
    start_frame: c_int,
    signon: c_int,
    playback: c_int,
    timedemo: c_int,
}

#[forbid(unsafe_code)]
impl Clock {
    fn due(&mut self) -> bool {
        if self.signon != SIGNONS {
            return true;
        }
        if self.timedemo != 0 {
            if self.frame == self.last_frame {
                return false;
            }
            self.last_frame = self.frame;
            // The first frame includes load time. Raven stored this as float.
            if self.frame == self.start_frame.wrapping_add(1) {
                self.start_time = self.realtime as f32;
            }
            return true;
        }
        // Pause takes effect even if the clock was ahead when it was pressed.
        !(self.speed <= 0.0 || self.time <= self.mtime)
    }
}

/// Always return the target time, but don't advance past the backstop on a
/// rewind: the seek continuation will publish the actual time after restore.
#[forbid(unsafe_code)]
fn advance(
    c: &mut Clock,
    delta: f64,
    base: f32,
    paused: c_int,
    direction: c_int,
    slow: c_int,
) -> c_int {
    if c.playback == 0 {
        c.time += delta;
        return 0;
    }
    c.speed = if direction != 0 {
        let scale = if base == 0.0 { 1.0 } else { base };
        if direction > 0 { 5.0 * scale } else { -5.0 * scale }
    } else if paused != 0 {
        0.0
    } else {
        base
    };
    if slow != 0 {
        c.speed *= 0.25;
    }
    c.time += f64::from(c.speed) * delta;
    (c.speed < 0.0 && c.signon == SIGNONS && c.timedemo == 0) as c_int
}

/// Keep the rewind target separate: the client time is committed by the
/// seek continuation after it restores a keyframe.
///
/// # Safety
/// Run on the host thread with live client and input state. Playback owns
/// its handle and current-level history; seeking may reenter the parser.
pub(crate) unsafe fn advance_time() -> DemoResult<()> {
    // SAFETY: snapshot the clock and publish oldtime on the host thread.
    let mut clock = unsafe { clock() };
    unsafe { *Demo_Fields.oldtime = clock.time };
    // SAFETY: input queries read this frame's keyboard state.
    let (direction, slow) = if clock.playback != 0 && unsafe { Key_GetDest() == 0 } {
        // SAFETY: these are the engine's fixed arrow and modifier key codes.
        unsafe { (Key_IsDown(131) - Key_IsDown(130), (Key_IsDown(134) != 0 || Key_IsDown(133) != 0) as c_int) }
    } else {
        (0, 0)
    };
    // SAFETY: copy the host frame and persistent demo controls by value.
    let (delta, base, paused) = unsafe { (host_frametime, cls.basedemospeed, cls.demopaused) };
    let rewind = advance(&mut clock, delta, base, paused, direction, slow);
    // SAFETY: no references to client storage cross a possible seek.
    unsafe { cls.demospeed = clock.speed };
    if rewind != 0 {
        // SAFETY: advance requests rewind only for signed-on playback.
        return unsafe { seek(clock.time, true) };
    }
    // SAFETY: publish the new time in the same live client.
    unsafe { *Demo_Fields.time = clock.time };
    Ok(())
}

/// A short item only overwrites bytes actually read. Seed the first word
/// from the old view and carry the previous word through subsequent reads.
///
/// # Safety
/// `file` must be an exclusively held open member disjoint from `views`.
unsafe fn read_angles(file: *mut crate::quakefs::FSHandleC, views: &mut [[f32; 3]; 2]) {
    views[1] = views[0];
    let mut word = views[0][0].to_bits().to_le();
    for angle in &mut views[0] {
        // SAFETY: one four-byte item fits the local word, separate from file.
        unsafe { FS_fread((&raw mut word).cast(), 4, 1, file) };
        *angle = f32::from_bits(u32::from_le(word));
    }
}

// The diagnostic count spans playbacks, as in CL_ReadDemoMessage.
static mut MESSAGES: c_int = 0;

/// # Safety
/// The host thread owns the message buffer and a live socket or demo
/// handle. Forced reads require playback. Recording owns a writable file.
unsafe fn receive(force: bool) -> DemoResult<c_int> {
    // SAFETY: client transport selection is serialized by the host.
    if !force && unsafe { cls.demoplayback == 0 } {
        loop {
            // SAFETY: the live transport fills the engine's message buffer.
            let result = unsafe { NET_GetMessage(cls.netcon) };
            if result != 1 && result != 2 { return Ok(result); }
            // SAFETY: successful transport initialized cursize bytes. Read
            // the first only when it is the entire message.
            if unsafe { net_message.cursize == 1 && *net_message.data == SVC_NOP } {
                // SAFETY: static format without substitutions.
                unsafe { CON_Printf(0, c"<-- server to client keepalive\n".as_ptr()) };
                continue;
            }
            // SAFETY: the recording flag denotes an open file; the just-read
            // packet remains valid until the next transport operation.
            if unsafe { cls.demorecording != 0 } { unsafe { write_packet() }; }
            return Ok(result);
        }
    }
    // SAFETY: playback has live client clocks on this thread.
    let mut clock = unsafe { clock() };
    if !force && !clock.due() { return Ok(0); }
    // SAFETY: publish timedemo progress before attempting the file read.
    let file = unsafe {
        cls.td_lastframe = clock.last_frame;
        cls.td_starttime = clock.start_time;
        &raw mut cls.demofh
    };
    // SAFETY: the length slot holds one four-byte item and is disjoint
    // from the open playback member. Preserve partial-item reads.
    if unsafe { FS_fread((&raw mut net_message.cursize).cast(), 4, 1, file) } != 1 {
        // SAFETY: the counter is a C int; no client borrow crosses stop.
        unsafe { CON_Printf(2, c"CL_GetDemoMessage: EOF reached after %d messages\n".as_ptr(), MESSAGES) };
        unsafe { stop_playback()? };
        return Ok(0);
    }
    // SAFETY: the permanent view history and playback file are disjoint.
    unsafe { read_angles(file, &mut *Demo_Fields.views) };
    // SAFETY: the live buffer owns its length and capacity fields.
    let (length, limit) = unsafe {
        net_message.cursize = c_int::from_le(net_message.cursize);
        (net_message.cursize, net_message.maxsize.min(32768)) // MAX_MSGLEN
    };
    if !(0..=limit).contains(&length) { return Err(Failure::BadLength); }
    // SAFETY: length is nonnegative and fits the disjoint packet buffer.
    if unsafe { FS_fread(net_message.data.cast(), length as usize, 1, file) } != 1 {
        // SAFETY: the member is still open and no read borrows survive.
        unsafe { stop_playback()? };
        return Ok(0);
    }
    // SAFETY: only the host thread increments the process-wide counter.
    unsafe { MESSAGES = MESSAGES.wrapping_add(1) };
    Ok(1)
}

/// Publish the packet's arrival, not the time a map finished loading.
/// Both protocols restore this HUD clock after clearing client map state.
///
/// # Safety
/// The client thread owns the live last_received field. No reference to
/// the client state may span this write.
#[no_mangle]
pub unsafe extern "C" fn CL_MessageReceived(arrival: f64) {
    // SAFETY: the field is in stationary client storage, not the map hunk.
    unsafe { *Demo_Fields.last_received = arrival as f32 };
}

/// Drain before testing the provisional connection deadline. A signon may
/// already be waiting after a slow map load; a keepalive is not a signon.
///
/// # Safety
/// Run on the client thread with a live transport and packet storage.
/// Hold no borrows into state that parsing or a rewind may replace.
pub(crate) unsafe fn drain() -> DemoResult<c_int> {
    // SAFETY: this frame owns the clock and any playback continuation.
    unsafe { advance_time()? };
    loop {
        // SAFETY: consult the current transport after every parsed packet.
        match unsafe { receive(false)? } {
            result @ (-1 | 0) => return Ok(result),
            _ => (),
        }
        // Serverinfo may clear cl. Publish the arrival time after parsing,
        // not the later time at which the renderer finished loading.
        // SAFETY: retain only the arrival timestamp across checked parsing.
        let received = unsafe { realtime };
        unsafe { invoke(CL_ParseServerMessage)? };
        // SAFETY: re-fetch the live client after the callback and snapshot
        // only its current level. No borrow spans key capture.
        unsafe {
            CL_MessageReceived(received);
            CL_DemoKeyframe();
        }
        #[cfg(feature = "cl_entities_hw")]
        // SAFETY: the signon and provisional flag belong to this connection.
        if unsafe { cls.signon > 0 } {
            extern "C" { static mut cl_auto_h2_pending: c_int; }
            unsafe { cl_auto_h2_pending = 0 };
        }
        // SAFETY: parsing may have closed this thread's transport.
        if unsafe { cls.state != CONNECTED } { return Ok(0); }
    }
}

#[forbid(unsafe_code)]
fn header(len: c_int, angles: [f32; 3]) -> [[u8; 4]; 4] {
    let [x, y, z] = angles.map(|angle| angle.to_le_bytes());
    [len.to_le_bytes(), x, y, z]
}

/// # Safety
/// `out` has 16 writable bytes and `angles` names three readable floats.
unsafe fn write_header(out: *mut u8, len: c_int, angles: *const [f32; 3]) {
    // SAFETY: read the three angles by value before publishing any bytes.
    let words = header(len, unsafe { *angles });
    // SAFETY: four byte arrays occupy exactly 16 bytes with alignment one.
    unsafe { out.cast::<[[u8; 4]; 4]>().write(words) };
}

/// # Safety
/// The host owns an open recording stream and an initialized message
/// whose nonnegative length is within its data allocation.
unsafe fn write_packet() {
    // SAFETY: the packet and output stream are stable through these writes.
    let (len, data, file) = unsafe { (net_message.cursize, net_message.data, cls.demofile) };
    let mut header = MaybeUninit::<[u8; 16]>::uninit();
    // SAFETY: the header has 16 bytes and the client has three live angles.
    unsafe { write_header(header.as_mut_ptr().cast(), len, Demo_Fields.angles) };
    // SAFETY: both input ranges are initialized and disjoint from the FILE.
    unsafe {
        fwrite(header.as_ptr().cast(), 16, 1, file);
        fwrite(data.cast(), len as usize, 1, file);
        fflush(file);
    }
}

/// # Safety
/// The client thread exclusively owns the open demo handle.
unsafe fn close_playback() {
    // SAFETY: release the member before resetting its scalar/pointer fields.
    unsafe { FS_fclose(&raw mut cls.demofh) };
    // SAFETY: the C handle uses the all-zero closed representation.
    unsafe { cls.demofh = core::mem::zeroed() };
}

// -------------------------------------------------------------------------
// Keyframes. Hexen II entities are relative to an evolving delta frame, so
// running the last packet backwards cannot undo it. Index complete snapshots
// by server time and by the file position *after* the corresponding packet.
// Keys and the reusable decode workspace are private to the main thread.

struct Buffer {
    data: *mut u8,
    size: usize,
    cap: usize,
}

extern "C" {
    fn realloc(data: *mut c_void, size: usize) -> *mut c_void;
    fn free(data: *mut c_void);
}

impl Buffer {
    const EMPTY: Self = Self { data: ptr::null_mut(), size: 0, cap: 0 };

    fn release(&mut self) {
        let old = core::mem::replace(self, Self::EMPTY);
        // SAFETY: buffers are not Copy. Each owns one realloc allocation or null.
        unsafe { free(old.data.cast()) };
    }

    fn bytes(&self) -> &[u8] {
        if self.size == 0 { return &[]; }
        // SAFETY: reserve bounds capacity by isize::MAX; writers commit
        // size only after initializing the entire prefix.
        unsafe { slice::from_raw_parts(self.data, self.size) }
    }

    // All three buffers (snapshot, compressed key, decode scratch) grow
    // geometrically. On failure the original allocation is still owned.
    fn reserve(&mut self, need: usize) -> Result<(), usize> {
        if need <= self.cap { return Ok(()); }
        let cap = need.max(65536).checked_next_power_of_two().ok_or(need)?;
        if cap > isize::MAX as usize { return Err(need); }
        // SAFETY: exclusive ownership of a realloc allocation or null;
        // cap is nonzero and a failure leaves the old allocation intact.
        let data = unsafe { realloc(self.data.cast(), cap) };
        if data.is_null() { return Err(cap); }
        self.data = data.cast();
        self.cap = cap;
        Ok(())
    }

    fn append(&mut self, zeros: usize, literal: &[u8]) -> bool {
        let end = self.size.saturating_add(8).saturating_add(literal.len());
        if self.reserve(end).is_err() { return false; }
        // SAFETY: the reservation covers the two unaligned counts and the
        // literal, which comes from a separate snapshot allocation.
        unsafe {
            let out = self.data.add(self.size);
            // Private in-process representation, not part of the .dem file.
            out.cast::<u32>().write_unaligned(zeros as u32);
            out.add(4).cast::<u32>().write_unaligned(literal.len() as u32);
            ptr::copy_nonoverlapping(literal.as_ptr(), out.add(8), literal.len());
        }
        self.size = end;
        true
    }

    #[forbid(unsafe_code)]
    fn encode(&mut self, mut raw: &[u8]) -> bool {
        while !raw.is_empty() {
            let zeros = raw.iter().position(|&b| b != 0).unwrap_or(raw.len());
            let start = zeros;
            let mut end = start;
            // Keep short interior gaps literal: a pair of counts costs eight
            // bytes. Even a short trailing gap gets its own zero run.
            while end < raw.len() {
                let mut next = end;
                while next < raw.len() && next - end < 8 && raw[next] == 0 {
                    next += 1;
                }
                if next == raw.len() || next - end == 8 {
                    break;
                }
                end = next + 1;
            }
            if !self.append(zeros, &raw[start..end]) {
                return false;
            }
            raw = &raw[end..];
        }
        true
    }
}

#[forbid(unsafe_code)]
fn decode(mut packed: &[u8], mut raw: &mut [MaybeUninit<u8>]) -> Option<usize> {
    let size = raw.len();
    while !packed.is_empty() {
        let (counts, rest) = packed.split_at_checked(8)?;
        let zeros = u32::from_ne_bytes(counts[..4].try_into().ok()?) as usize;
        let n = u32::from_ne_bytes(counts[4..].try_into().ok()?) as usize;
        let (gap, tail) = raw.split_at_mut_checked(zeros)?;
        let (dst, tail) = tail.split_at_mut_checked(n)?;
        let (src, rest) = rest.split_at_checked(n)?;
        gap.fill(MaybeUninit::new(0));
        for (out, &byte) in dst.iter_mut().zip(src) {
            out.write(byte);
        }
        packed = rest;
        raw = tail;
    }
    Some(size - raw.len())
}

struct Key {
    time: f64,
    offset: c_long,
    packed: Buffer,
    raw_size: usize,
}

impl Key {
    const EMPTY: Self = Self { time: 0.0, offset: 0, packed: Buffer::EMPTY, raw_size: 0 };
}

const MAX_KEYS: usize = 256;
struct History {
    keys: [Key; MAX_KEYS],
    count: usize,
    interval: f64,
    scratch: Buffer,
}

static mut HISTORY: History = History {
    keys: [Key::EMPTY; MAX_KEYS], count: 0, interval: 1.0, scratch: Buffer::EMPTY,
};

impl History {
    fn clear(&mut self) {
        for key in &mut self.keys[..self.count] {
            key.packed.release();
        }
        self.count = 0;
        self.interval = 1.0;
    }

    fn push(&mut self, key: Key) {
        if self.count == MAX_KEYS {
            // Preserve the very first key (rewind backstop) and every even key.
            for i in 0..MAX_KEYS / 2 {
                self.keys[2 * i + 1].packed.release();
                self.keys.swap(i, 2 * i);
            }
            self.count /= 2;
            self.interval *= 2.0;
        }
        self.keys[self.count] = key;
        self.count += 1;
    }

    fn rewind(&mut self, mut target: f64) -> DemoResult<Option<Restore<'_>>> {
        let keys = &self.keys[..self.count];
        let Some(first) = keys.first() else { return Ok(None) };
        let key = keys.iter().rev().find(|k| k.time <= target).unwrap_or(first);
        if target < first.time { target = first.time; }
        self.scratch.reserve(key.raw_size).map_err(|_| Failure::NoMemory)?;
        // SAFETY: every key has a nonempty image and reserve obtained that
        // many bytes. Only MaybeUninit is exposed until decode completes.
        let raw = unsafe { slice::from_raw_parts_mut(self.scratch.data.cast(), key.raw_size) };
        let used = decode(key.packed.bytes(), raw).ok_or(Failure::Corrupt)?;
        if used != key.raw_size { return Err(Failure::ShortDecode(used, key.raw_size)); }
        self.scratch.size = used;
        Ok(Some(Restore { target, offset: key.offset, raw: self.scratch.bytes() }))
    }
}

struct Restore<'a> {
    target: f64,
    offset: c_long,
    raw: &'a [u8],
}

/// # Safety
/// Run on the host thread with no outstanding key or snapshot borrows.
#[no_mangle]
pub unsafe extern "C" fn CL_DemoKeys_Clear() {
    // SAFETY: the host exclusively owns history; clear calls only free.
    unsafe { (*(&raw mut HISTORY)).clear() };
}

/// # Safety
/// Run on the client thread after parsing. The level's snapshot regions
/// must be byte-readable, including layout gaps; all live prefixes and
/// the scoreboard must stay allocated until the next history clear.
#[no_mangle]
pub unsafe extern "C" fn CL_DemoKeyframe() {
    // SAFETY: the client thread owns history and all playback controls.
    // No parser or command callbacks run while history is borrowed.
    let h = unsafe { &mut *(&raw mut HISTORY) };
    // SAFETY: snapshot the current level's clock and playback controls.
    let (mtime, playing, timed, signon, speed, seeking) = unsafe {
        (*Demo_Fields.mtime, cls.demoplayback, cls.timedemo, cls.signon, cls.demospeed, cls.demoseeking)
    };
    if playing == 0 || timed != 0 || signon != SIGNONS
        || (speed <= 0.0 && seeking == 0)
        || (h.count != 0 && mtime < h.keys[h.count - 1].time + h.interval)
    {
        return;
    }
    // Capture and restore never overlap. Reuse the decoder allocation
    // instead of allocating and freeing an entire world image per key.
    h.scratch.size = 0;
    // SAFETY: the live regions are independent of private history scratch.
    if unsafe { Snapshot::Save(&mut h.scratch).visit() }.is_err() {
        // SAFETY: invalid live counts cannot be encoded; fatal literal only.
        unsafe { Sys_Error(c"DemoState_Put: invalid snapshot region".as_ptr()) };
    }
    let raw_size = h.scratch.size;
    let mut packed = Buffer::EMPTY;
    if !packed.encode(h.scratch.bytes()) {
        packed.release();
        // SAFETY: fatal literal with no format arguments.
        unsafe { Sys_Error(c"DemoKey_Encode: out of memory".as_ptr()) };
    }
    // SAFETY: active playback owns the open member; tell cannot parse.
    let offset = unsafe { FS_ftell(&raw mut cls.demofh) };
    h.push(Key { time: mtime, offset, packed, raw_size });
}

/// # Safety
/// `src` names `len` byte-readable bytes outside the snapshot allocation.
unsafe fn put(buf: &mut Buffer, src: *const u8, len: usize) {
    if len == 0 { return; }
    let end = buf.size.saturating_add(len);
    if let Err(cap) = buf.reserve(end) {
        // SAFETY: the diagnostic expects exactly one C unsigned long.
        unsafe { Sys_Error(c"DemoState_Put: out of memory (%lu bytes)".as_ptr(), cap as core::ffi::c_ulong) };
    }
    // SAFETY: reserve made room for the disjoint source before the copy.
    unsafe { ptr::copy_nonoverlapping(src, buf.data.add(buf.size), len) };
    buf.size = end;
}

// -------------------------------------------------------------------------
#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Region {
    data: *mut u8,
    size: usize,
}

#[cfg(feature = "engine_storage")]
pub(crate) const fn region<T>(data: *mut T) -> Region {
    Region { data: data.cast(), size: core::mem::size_of::<T>() }
}

// Keep the original snapshot order: streams, persistent entities and RNG,
// muzzle state, then view state. Replay fixtures supply their own regions.
#[cfg(feature = "engine_storage")]
use crate::{cl_stream::REWIND as CL_TEnts_Regions, cl_effect::REWIND as CL_Effects_Regions};
#[cfg(feature = "engine_storage")]
use crate::cl_view::REWIND as V_Regions;

#[repr(C)]
struct DeltaFrame {
    count: *mut c_int,
    states: *mut u8,
}

enum Snapshot<'a, 'image> {
    Save(&'a mut Buffer),
    Restore(&'a mut &'image [u8]),
}

#[forbid(unsafe_code)]
fn counted(data: *mut u8, count: c_int, limit: usize, stride: usize) -> DemoResult<Region> {
    let n = count as usize;
    if n > limit { return Err(Failure::Corrupt); }
    let size = n.checked_mul(stride).ok_or(Failure::Corrupt)?;
    Ok(Region { data, size })
}

impl Snapshot<'_, '_> {
    /// # Safety
    /// The region is disjoint from history storage and valid for reading
    /// (saving) or writing (restoring) its entire declared extent.
    unsafe fn transfer(&mut self, region: Region) -> DemoResult<()> {
        if region.size == 0 { return Ok(()); }
        match self {
            // SAFETY: the live region is byte-readable and outside scratch.
            Self::Save(buf) => unsafe { put(buf, region.data, region.size) },
            Self::Restore(cursor) => {
                let (source, rest) = (**cursor).split_at_checked(region.size).ok_or(Failure::Corrupt)?;
                // SAFETY: the split proves the source extent before copying
                // to the disjoint destination, even on a layout mismatch.
                unsafe { ptr::copy_nonoverlapping(source.as_ptr(), region.data, region.size) };
                **cursor = rest;
            }
        }
        Ok(())
    }

    /// Never store the unused tails of the three delta bases. On restore
    /// read each count and scoreboard pointer from the restored client.
    ///
    /// # Safety
    /// The client thread owns all snapshot regions, separate from history.
    /// Restore only this level's private images, never external demo bytes.
    unsafe fn visit(mut self) -> DemoResult<()> {
        #[cfg(feature = "engine_storage")]
        let (states_limit, entities_limit, clients_limit) = {
            use crate::server_client_h2::{map::{MAX_CLIENT_STATES, MAX_EDICTS}, MAX_CLIENTS};
            (MAX_CLIENT_STATES * 2, MAX_EDICTS as usize, MAX_CLIENTS)
        };
        #[cfg(not(feature = "engine_storage"))]
        let (states_limit, entities_limit, clients_limit) = (8192 * 2, 32000, 16);
        #[cfg(feature = "engine_storage")]
        let f = &Demo_Fields;
        #[cfg(not(feature = "engine_storage"))]
        // SAFETY: the immutable descriptor addresses the permanent client.
        let f = unsafe { &Demo_Fields };
        // SAFETY: prefix excludes the embedded variable-length frame data.
        unsafe { self.transfer(f.prefix)? };
        for frame in &f.frames {
            // SAFETY: each descriptor names one live, aligned count slot.
            let count = unsafe {
                self.transfer(Region { data: frame.count.cast(), size: core::mem::size_of::<c_int>() })?;
                *frame.count
            };
            let states = counted(frame.states, count, states_limit, f.state_size)?;
            // SAFETY: each delta base holds twice MAX_CLIENT_STATES entries.
            unsafe { self.transfer(states)? };
        }
        // SAFETY: tail starts after all three frames. Fetch live pointers
        // only after restoring their containing fields.
        let (scores, clients, entities) = unsafe {
            self.transfer(f.tail)?;
            (*f.scores, *f.maxclients, *f.num_entities)
        };
        if !scores.is_null() && clients > 0 {
            let scores = counted(scores, clients, clients_limit, f.score_size)?;
            // SAFETY: the level retains the scoreboard allocated at signon.
            unsafe { self.transfer(scores)? };
        }
        let entities = counted(f.entities, entities, entities_limit, f.entity_size)?;
        // SAFETY: bounded entity prefix and the two fixed client arrays.
        unsafe {
            self.transfer(entities)?;
            self.transfer(f.styles)?;
            self.transfer(f.lights)?;
        }
        // SAFETY: immutable descriptors supplied by the engine or the
        // layout-matched replay adapter, separate from the regions they name.
        let groups: [&[Region]; 4] = unsafe {
            [&CL_TEnts_Regions, &CL_Effects_Regions, &CL_Muzzle_Regions, &V_Regions]
        };
        for regions in groups {
            for &region in regions {
                // SAFETY: these fixed regions live for the whole level.
                unsafe { self.transfer(region)? };
            }
        }
        Ok(())
    }
}

// Only client_state_t depends on the renderer. Pointers refer to fields of
// the permanent cl object, not to allocations replaced by a map change.
#[repr(C)]
struct Fields {
    time: *mut f64,
    oldtime: *mut f64,
    mtime: *const f64,
    angles: *const [f32; 3],
    views: *mut [[f32; 3]; 2],
    prefix: Region,
    tail: Region,
    styles: Region,
    lights: Region,
    frames: [DeltaFrame; 3],
    state_size: usize,
    scores: *const *mut u8,
    maxclients: *const c_int,
    score_size: usize,
    entities: *mut u8,
    num_entities: *const c_int,
    entity_size: usize,
    last_received: *mut f32,
}

// Derive the live snapshot from the same storage used by the parser and
// renderer. The isolated replay instead supplies the target C layout.
#[cfg(feature = "engine_storage")]
// SAFETY: these are raw addresses in permanent client storage. TAIL is
// the byte offset immediately after the three embedded frames.
const Demo_Fields: Fields = unsafe {
    use crate::cl_storage::{cl, cl_dlights, cl_entities, cl_lightstyle, ClientState, RenderEntity};
    use crate::cl_parse_h2::{Frame, Score, State};
    use core::mem::{offset_of, size_of};
    const PREFIX: usize = offset_of!(ClientState, frames);
    const TAIL: usize = PREFIX + size_of::<[Frame; 3]>();
    const fn delta(i: usize) -> DeltaFrame {
        // SAFETY: i is a checked frame index. Form only raw field pointers.
        unsafe {
            DeltaFrame {
                count: &raw mut cl.frames[i].count,
                states: (&raw mut cl.frames[i].states).cast(),
            }
        }
    }
    let base = (&raw mut cl).cast::<u8>();
    Fields {
        time: &raw mut cl.time,
        oldtime: &raw mut cl.old_time,
        mtime: (&raw const cl.msg_time).cast(),
        angles: &raw const cl.view_angles,
        views: &raw mut cl.demo_angles,
        prefix: Region { data: base, size: PREFIX },
        tail: Region { data: base.add(TAIL), size: size_of::<ClientState>() - TAIL },
        styles: region(&raw mut cl_lightstyle),
        lights: region(&raw mut cl_dlights),
        frames: [delta(0), delta(1), delta(2)],
        state_size: size_of::<State>(),
        scores: (&raw const cl.scores).cast(),
        maxclients: &raw const cl.max_clients,
        score_size: size_of::<Score>(),
        entities: (&raw mut cl_entities).cast(),
        num_entities: &raw const cl.num_entities,
        entity_size: size_of::<RenderEntity>(),
        last_received: &raw mut cl.last_received,
    }
};

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    static Demo_Fields: Fields;
    #[cfg(not(feature = "engine_storage"))]
    fn CL_Disconnect();
    fn M_ToggleMenu_f();
    fn CL_ParseServerMessage();
    fn Key_SetDest(dest: c_int);
    fn R_ClearParticles();
    fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
    fn COM_AddExtension(path: *mut c_char, ext: *const c_char, cap: usize);
    fn COM_StripExtension(path: *const c_char, dst: *mut c_char, cap: usize);
    fn COM_SkipPath(path: *const c_char) -> *const c_char;
    fn atoi(value: *const c_char) -> c_int;
    fn atof(value: *const c_char) -> f64;
}

#[derive(Debug)]
pub(crate) enum Failure {
    Cancelled,
    BadLength,
    NoMemory,
    Corrupt,
    ShortDecode(usize, usize),
    Layout(usize, usize),
}

impl From<crate::vm_callback::Cancelled> for Failure {
    fn from(_: crate::vm_callback::Cancelled) -> Self { Self::Cancelled }
}

pub(crate) type DemoResult<T> = Result<T, Failure>;

#[repr(C)]
pub struct Outcome {
    result: c_int,
    cancelled: c_int,
    fatal: *const c_char,
}

// Longest label plus two 20-digit unsigned longs, separators and NUL.
type KeyError = [u8; 96];

#[forbid(unsafe_code)]
fn key_error(text: &mut KeyError, failure: Failure) {
    use core::ffi::c_ulong;
    let (label, used, expected) = match failure {
        Failure::ShortDecode(n, size) => ("DemoKey_Decode: keyframe decoded to", n, size),
        Failure::Layout(n, size) => ("CL_DemoKey_Restore: keyframe read", n, size),
        _ => unreachable!(),
    };
    trace_text(text, format_args!("{label} {} of {} bytes", used as c_ulong, expected as c_ulong));
}

/// Neither fatal nor recoverable exits cross a Rust frame.
///
/// # Safety
/// Run on the host thread. C must consume the returned diagnostic before
/// another keyframe failure can overwrite it.
pub(crate) unsafe fn outcome(result: DemoResult<c_int>) -> Outcome {
    let mut out = Outcome { result: 0, cancelled: 0, fatal: core::ptr::null() };
    match result {
        Ok(value) => out.result = value,
        Err(Failure::Cancelled) => out.cancelled = 1,
        Err(Failure::BadLength) => out.fatal = c"Demo message > MAX_MSGLEN".as_ptr(),
        Err(Failure::NoMemory) => out.fatal = c"DemoKey_Decode: out of memory".as_ptr(),
        Err(Failure::Corrupt) => out.fatal = c"DemoKey_Decode: corrupt keyframe".as_ptr(),
        Err(failure @ (Failure::ShortDecode(..) | Failure::Layout(..))) => {
            // SAFETY: only the host thread publishes fatal outcomes. Formatting
            // calls no host code, and the bytes must outlive this Rust frame.
            static mut MESSAGE: KeyError = [0; 96];
            let text = &raw mut MESSAGE;
            key_error(unsafe { &mut *text }, failure);
            out.fatal = text.cast();
        }
    }
    out
}

// The command runner observes cancellation after the callback returns.
// Only seek and packet reads can also report fatal demo format errors.
/// # Safety
/// Dispatch on the host thread with live command tokens, filesystem and
/// client state. A map command may reenter the client.
#[no_mangle]
pub unsafe extern "C" fn CL_Record_f() {
    // SAFETY: only the local command dispatcher can initiate recording.
    if unsafe { cmd_source == SRC_COMMAND } { let _ = unsafe { record() }; }
}

/// # Safety
/// Dispatch on the client thread with initialized commands and filesystem;
/// disconnect may replace command tokens and client state.
#[no_mangle]
pub unsafe extern "C" fn CL_PlayDemo_f() {
    // SAFETY: local command dispatch owns the playback transition.
    if unsafe { cmd_source == SRC_COMMAND } { let _ = unsafe { play(false) }; }
}

/// # Safety
/// Same client-thread, command and filesystem requirements as CL_PlayDemo_f.
#[no_mangle]
pub unsafe extern "C" fn CL_TimeDemo_f() {
    // SAFETY: local command dispatch owns the timed playback transition.
    if unsafe { cmd_source == SRC_COMMAND } { let _ = unsafe { play(true) }; }
}

/// # Safety
/// Run on the client thread with no outstanding demo or history borrows.
#[no_mangle]
pub unsafe extern "C" fn Demo_StopPlayback() -> c_int {
    // SAFETY: caller owns the client and permits menu reentry.
    unsafe { stop_playback() }.is_err() as c_int
}

/// # Safety
/// The host owns a live transport and packet storage. Consume any fatal
/// diagnostic before dispatching another demo operation.
#[no_mangle]
pub unsafe extern "C" fn Demo_Poll() -> Outcome {
    // SAFETY: poll the current transport without holding client borrows.
    let result = unsafe { receive(false) };
    // SAFETY: the C boundary consumes the diagnostic immediately.
    unsafe { outcome(result) }
}

/// # Safety
/// Dispatch on the client thread with live command tokens and playback
/// state. Permit parser reentry and immediately consume the diagnostic.
#[no_mangle]
pub unsafe extern "C" fn Demo_Seek() -> Outcome {
    // SAFETY: the host owns all playback flags and command tokens.
    let enabled = unsafe { cls.demoplayback != 0 && cls.signon == SIGNONS && cls.timedemo == 0 };
    let result = if !enabled {
        // SAFETY: literal diagnostic without substitutions.
        unsafe { CON_Printf(0, c"demoseek: not playing a demo\n".as_ptr()) };
        Ok(0)
    } else if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: snapshot the signed-on clock before console dispatch.
        let now = Fixed(unsafe { *Demo_Fields.time });
        let mut text = [0; 336]; // sign, 309 integral digits, fraction and label
        trace_text(&mut text, format_args!("demo time {now:.3}\n"));
        // SAFETY: the console consumes the terminated stack copy synchronously.
        unsafe { CON_Printf(0, c"%s".as_ptr(), text.as_ptr().cast::<c_char>()) };
        Ok(0)
    } else {
        // SAFETY: argument one is a live C string. Only scalars survive
        // into seek, which may replace both the level and command tokens.
        let (target, now) = unsafe { (atof(Cmd_Argv(1)), *Demo_Fields.time) };
        // SAFETY: signed-on, non-timed playback owns the seek continuation.
        unsafe { seek(target, target < now) }.map(|()| 0)
    };
    // SAFETY: the C boundary consumes the diagnostic immediately.
    unsafe { outcome(result) }
}

/// # Safety
/// Dispatch on the client thread with the packet buffer and any recording
/// stream exclusively owned by the command.
#[no_mangle]
pub unsafe extern "C" fn CL_Stop_f() {
    // SAFETY: only local command dispatch may close a recording.
    if unsafe { cmd_source == SRC_COMMAND } { unsafe { stop() }; }
}

/// # Safety
/// The client owns the initialized packet writer and any recording stream.
unsafe fn stop() {
    // SAFETY: the host thread owns the recording flag.
    if unsafe { cls.demorecording == 0 } {
        // SAFETY: static format without arguments.
        unsafe { CON_Printf(0, c"Not recording a demo.\n".as_ptr()) };
        return;
    }
    // SAFETY: reset the live buffer and emit a one-byte disconnect packet.
    unsafe {
        intro_playing = 0;
        crate::sizebuf::SZ_Clear(&raw mut net_message);
        crate::msg_io::MSG_WriteByte(&raw mut net_message, 2); // svc_disconnect
        write_packet();
    }
    // SAFETY: recording owns this open FILE; invalidate it before reporting.
    unsafe {
        fclose(cls.demofile);
        cls.demofile = ptr::null_mut();
        cls.demorecording = 0;
    }
    // SAFETY: static format without arguments.
    unsafe { CON_Printf(0, c"Completed demo\n".as_ptr()) };
}

#[forbid(unsafe_code)]
fn invalid_record_name(name: &[u8]) -> bool {
    name.starts_with(b".") || name.windows(2).any(|pair| pair == b"..")
}

/// # Safety
/// The local command dispatcher owns the client, filesystem and tokens.
/// Executing map may invalidate those tokens or abort the host frame.
unsafe fn record() -> crate::vm_callback::VmResult<()> {
    // SAFETY: an active recording owns the stream and packet buffer.
    if unsafe { cls.demorecording != 0 } { unsafe { stop() }; }
    // SAFETY: host-thread command dispatch has live arguments.
    let argc = unsafe { Cmd_Argc() };
    if !(2..=4).contains(&argc) {
        // SAFETY: literal usage message.
        unsafe { CON_Printf(0, c"record <demoname> [<map> [cd track]]\n".as_ptr()) };
        return Ok(());
    }
    // SAFETY: argc guarantees a terminated first argument. Do not retain
    // a token borrow over command execution.
    let arg = unsafe { Cmd_Argv(1) };
    if invalid_record_name(unsafe { CStr::from_ptr(arg) }.to_bytes()) {
        // SAFETY: static diagnostic without arguments.
        unsafe { CON_Printf(0, c"Invalid demo name.\n".as_ptr()) };
        return Ok(());
    }
    // SAFETY: inspect the current connection before starting any map.
    if argc == 2 && unsafe { cls.state == CONNECTED } {
        // SAFETY: static diagnostic without arguments.
        unsafe { CON_Printf(0, c"Can not record - already connected to server\nClient demo recording must be started before connecting\n".as_ptr()) };
        return Ok(());
    }
    let track = if argc == 4 {
        // SAFETY: argc guarantees argument three. Raven printed the previous
        // setting, a C int, not the requested track.
        let track = unsafe { atoi(Cmd_Argv(3)) };
        unsafe { CON_Printf(0, c"Forcing CD track to %i\n".as_ptr(), cls.forcetrack) };
        track
    } else { -1 };
    // map replaces the command tokens. Finish resolving the path first.
    let mut path = MaybeUninit::<Path>::uninit();
    let dst = path.as_mut_ptr().cast();
    // SAFETY: PATH_MAX local bytes disjoint from the still-live name.
    unsafe { FS_MakePath_BUF(MAKEPATH_USERDIR, ptr::null_mut(), dst, PATH_MAX, arg) };
    if argc > 2 {
        // Match common.c's va capacity without borrowing its rotating buffers
        // across a map command that can itself dispatch other commands.
        const CAP: usize = if PATH_MAX > COMMAND_SIZE { PATH_MAX } else { COMMAND_SIZE };
        let mut command = [MaybeUninit::uninit(); CAP];
        // SAFETY: argument two is terminated and live until command reentry.
        let map = unsafe { CStr::from_ptr(Cmd_Argv(2)) }.to_bytes();
        if command_text(&mut command, &[b"map ", map]) {
            // SAFETY: preserve va's developer warning after releasing the token.
            unsafe { CON_Printf(2, c"va: overflow (string truncated)\n".as_ptr()) };
        }
        // SAFETY: the terminated stack copy remains live through checked dispatch.
        unsafe { execute_string(command.as_ptr().cast(), SRC_COMMAND)? };
        // SAFETY: re-read connection state after the map command.
        if unsafe { cls.state != CONNECTED } { return Ok(()); }
    }
    // SAFETY: the resolved path is terminated in a PATH_MAX stack buffer.
    let file = unsafe {
        COM_AddExtension(dst, c".dem".as_ptr(), PATH_MAX);
        CON_Printf(0, c"recording to %s.\n".as_ptr(), dst);
        Sys_fopen(dst, c"wb".as_ptr())
    };
    // SAFETY: the host owns the recording slot.
    unsafe { cls.demofile = file };
    if file.is_null() {
        // SAFETY: the local path still supplies the single %s.
        unsafe { CON_Printf(0, c"ERROR: couldn't create %s\n".as_ptr(), dst) };
    } else {
        // Eleven signed decimal bytes at most, followed by exactly one LF.
        let mut header = [0u8; 12];
        header[11] = b'\n';
        let start = crate::packet_error::prepend_decimal(&mut header[..11], track);
        // SAFETY: the new stream consumes the initialized suffix synchronously.
        unsafe {
            cls.forcetrack = track;
            fwrite(header[start..].as_ptr().cast(), 1, header.len() - start, file);
            cls.demorecording = 1;
        }
    }
    Ok(())
}

// fscanf("%i\n") would consume whitespace from the packet length. The
// header permits an optional minus, decimal digits and exactly one LF.
#[forbid(unsafe_code)]
fn read_track(mut next: impl FnMut() -> c_int) -> (c_int, bool) {
    let mut ch = next();
    let negative = ch == 45;
    if negative { ch = next(); }
    let digits = (48..=57).contains(&ch);
    let mut track = 0i32;
    while (48..=57).contains(&ch) {
        track = track.wrapping_mul(10).wrapping_add(ch - 48);
        ch = next();
    }
    let signed = if negative { track.wrapping_neg() } else { track };
    (signed, digits && ch == 10)
}

// Join raw command bytes, reserving the last slot for NUL. Return whether
// any input was clipped, including a later part after an exact fit.
#[forbid(unsafe_code)]
fn command_text(dst: &mut [MaybeUninit<u8>], parts: &[&[u8]]) -> bool {
    let mut used = 0;
    for part in parts {
        let n = part.len().min(dst.len() - 1 - used);
        for (out, &byte) in dst[used..used + n].iter_mut().zip(*part) { out.write(byte); }
        used += n;
        if n != part.len() {
            dst[used].write(0);
            return true;
        }
    }
    dst[used].write(0);
    false
}

/// # Safety
/// The client thread owns a terminated demo stem and the command queue.
unsafe fn hook(suffix: &[u8]) {
    // SAFETY: the client's fixed stem is initialized and terminated.
    let stem = unsafe { CStr::from_ptr((&raw const cls.demopath).cast()) }.to_bytes();
    if stem.is_empty() { return; }
    // DEMO_STEM_SIZE reserves the longer start hook. Keep the LF and NUL
    // separate from the stem so a maximum-length command remains complete.
    let mut command = [MaybeUninit::<u8>::uninit(); COMMAND_SIZE + 1];
    let clipped = command_text(&mut command, &[b"exec \"", stem, suffix, b".cfg\"\n"]);
    debug_assert!(!clipped);
    // SAFETY: the initialized prefix ends in NUL. No stem borrow crosses insertion.
    unsafe { Cbuf_InsertText(command.as_ptr().cast()) };
}

#[forbid(unsafe_code)]
fn copy_name(dst: &mut [c_char], src: &[u8]) {
    let (name, tail) = dst.split_at_mut(src.len());
    for (out, &byte) in name.iter_mut().zip(src) { *out = byte as c_char; }
    tail[0] = 0;
}

/// # Safety
/// `path` names a writable PATH_MAX-byte terminated stack path separate
/// from the host-owned client and command buffer.
unsafe fn label_demo(path: *mut c_char) {
    // SAFETY: strip in place; SkipPath returns a terminated suffix of path.
    unsafe { COM_StripExtension(path, path, PATH_MAX) };
    let label = unsafe { CStr::from_ptr(COM_SkipPath(path)) }.to_bytes();
    // SAFETY: the host owns both fixed slots; release before queue insertion.
    let dst = unsafe { &mut *(&raw mut cls.demofilename) };
    if label.len() >= DEMO_LABEL_SIZE {
        copy_name(dst, &label[..DEMO_LABEL_SIZE - 4]);
        copy_name(&mut dst[DEMO_LABEL_SIZE - 4..], b"...");
    } else {
        copy_name(dst, label);
    }
    // SAFETY: the stack path remains terminated and disjoint from the stem.
    let stem = unsafe { CStr::from_ptr(path) }.to_bytes();
    let dst = unsafe { &mut *(&raw mut cls.demopath) };
    if stem.len() >= DEMO_STEM_SIZE {
        dst[0] = 0;
        // SAFETY: no client borrows survive the console call.
        unsafe { CON_Printf(0, c"Demo path too long for start/end configs\n".as_ptr()) };
    } else {
        copy_name(dst, stem);
        // SAFETY: the completed stem is terminated before queue insertion.
        unsafe { hook(b"start") };
    }
}

#[forbid(unsafe_code)]
fn invalid_play_name(name: &[u8]) -> bool {
    let extension = if name.ends_with(b".dem") { 0 } else { 4 };
    name.iter().any(|b| matches!(*b, b'"' | b'\r' | b'\n')) || name.len() + extension >= PATH_MAX
}

/// # Safety
/// Local command dispatch owns the client, filesystem and input state.
/// Disconnect may invalidate client state and replace the current tokens.
unsafe fn play(timed: bool) -> crate::vm_callback::VmResult<()> {
    // SAFETY: command dispatch owns the argument list.
    if unsafe { Cmd_Argc() } != 2 {
        let usage = if timed { c"timedemo <demoname> : gets demo speeds\n" }
                    else { c"playdemo <demoname> : plays a demo\n" };
        // SAFETY: both usage strings are literal formats without arguments.
        unsafe { CON_Printf(0, usage.as_ptr()) };
        return Ok(());
    }
    // SAFETY: the sole command argument is a live C string until disconnect.
    let arg = unsafe { Cmd_Argv(1) };
    if timed {
        // SAFETY: the token supplies the single %s.
        unsafe { CON_Printf(2, c"CL_TimeDemo_f: Starting timedemo '%s'\n".as_ptr(), arg) };
    }
    // SAFETY: borrow the token only for validation and copying.
    let name = unsafe { CStr::from_ptr(arg) }.to_bytes();
    if invalid_play_name(name) {
        // Invalid names leave an existing playback running. A timedemo can
        // therefore still time that playback, as in the original client.
        // SAFETY: literal diagnostic without arguments.
        unsafe { CON_Printf(0, c"Invalid or overlong demo name\n".as_ptr()) };
    } else {
        let mut path = MaybeUninit::<Path>::uninit();
        let dst = path.as_mut_ptr().cast::<c_char>();
        // SAFETY: validation reserved room for the name and its NUL. Copy
        // both into independent stack storage before checked disconnect.
        unsafe { ptr::copy_nonoverlapping(arg, dst, name.len() + 1) };
        #[cfg(feature = "engine_storage")]
        // SAFETY: no token or client references survive disconnect.
        unsafe { crate::host_client_commands::disconnect()? };
        #[cfg(not(feature = "engine_storage"))]
        // SAFETY: the replay adapter supplies the same checked transition.
        unsafe { invoke(CL_Disconnect)? };
        // SAFETY: use only the independent stack copy after disconnect.
        let name = unsafe { CStr::from_ptr(dst) }.to_bytes();
        // SAFETY: the client owns the current game flags and intro marker.
        let portals = unsafe { crate::quakefs::gameflags & GAME_PORTALS != 0 };
        let intro = (portals && name.eq_ignore_ascii_case(b"t9")) as c_int;
        // SAFETY: the terminated path has PATH_MAX bytes. The diagnostics
        // consume that path and a C int, not borrowed command tokens.
        unsafe {
            intro_playing = intro;
            COM_AddExtension(dst, c".dem".as_ptr(), PATH_MAX);
            CON_Printf(2, c"CL_PlayDemo_f: Opening demo '%s' (intro=%d)\n".as_ptr(), dst, intro);
            CON_Printf(0, c"Playing demo from %s.\n".as_ptr(), dst);
        }
        // SAFETY: disconnect released the old handle and dst is terminated.
        let file = unsafe { &raw mut cls.demofh };
        if unsafe { FS_OpenFileHandle(dst, file, ptr::null_mut()) } < 0 {
            // SAFETY: report the stack path and cancel the host's demo loop.
            unsafe {
                CON_Printf(0, c"ERROR: couldn't open %s\n".as_ptr(), dst);
                cls.demonum = -1;
            }
            return Ok(());
        }
        // SAFETY: the host exclusively owns the newly opened member. Each
        // get consumes a byte or returns EOF, which terminates the parser.
        unsafe { CON_Printf(2, c"CL_PlayDemo_f: Demo file opened successfully\n".as_ptr()) };
        let (track, valid) = read_track(|| unsafe { FS_fgetc(file) });
        // SAFETY: even malformed headers update the client's forced track.
        unsafe { cls.forcetrack = track };
        if !valid {
            // SAFETY: the member remains open, and the stack path is live.
            unsafe {
                cls.demonum = -1;
                close_playback();
                CON_Printf(0, c"ERROR: demo \"%s\" is invalid\n".as_ptr(), dst);
            }
            return Ok(());
        }
        // SAFETY: publish a validated playback handle on the host thread.
        unsafe {
            cls.demoplayback = 1;
            cls.state = CONNECTED;
            cls.demopaused = 0;
            cls.demospeed = 1.0;
            if cls.basedemospeed == 0.0 { cls.basedemospeed = 1.0; }
        }
        // SAFETY: both diagnostics consume C ints. Labeling takes the
        // terminated stack path and releases client slots before queuing.
        unsafe {
            CON_Printf(2, c"CL_PlayDemo_f: CD track = %d\n".as_ptr(), cls.forcetrack);
            CON_Printf(2, c"CL_PlayDemo_f: Demo playback started, state=%d\n".as_ptr(), cls.state);
            label_demo(dst);
            Key_SetDest(0);
        }
    }
    // SAFETY: inspect the active client even if validation retained a demo.
    if timed && unsafe { cls.demoplayback != 0 } {
        // SAFETY: initialize host-owned timing fields and print a C int.
        unsafe {
            cls.timedemo = 1;
            cls.td_startframe = host_framecount;
            cls.td_lastframe = -1;
            CON_Printf(2, c"CL_TimeDemo_f: Timedemo initialized (startframe=%d)\n".as_ptr(), cls.td_startframe);
        }
    }
    Ok(())
}

/// # Safety
/// The host thread owns the active demo handle, command queue and history.
/// The menu callback may reenter the client; hold no outstanding borrows.
pub(crate) unsafe fn stop_playback() -> crate::vm_callback::VmResult<()> {
    // SAFETY: only active playback owns a handle to close.
    if unsafe { cls.demoplayback == 0 } { return Ok(()); }
    // SAFETY: the timedemo flag is a C int and input is host-owned.
    unsafe { CON_Printf(2, c"CL_StopPlayback: Stopping demo playback (timedemo=%d)\n".as_ptr(), cls.timedemo) };
    if unsafe { intro_playing != 0 } {
        // SAFETY: no references into client state cross the checked menu.
        unsafe { invoke(M_ToggleMenu_f)? };
    } else {
        // SAFETY: return input to the game on the client thread.
        unsafe { Key_SetDest(0) };
    }
    // SAFETY: retire the playback handle and its per-level history before
    // inserting the end hook. No references were kept across the callback.
    unsafe {
        intro_playing = 0;
        close_playback();
        cls.demoplayback = 0;
        cls.state = DISCONNECTED;
        cls.signon = 0;
        cls.demopaused = 0;
        cls.demospeed = 1.0;
        CL_DemoKeys_Clear();
    }
    // SAFETY: consume the terminated stem before clearing both names.
    let timed = unsafe {
        hook(b"end");
        cls.demopath[0] = 0;
        cls.demofilename[0] = 0;
        cls.timedemo != 0
    };
    if timed {
        // SAFETY: finish and snapshot host-owned timing fields by value.
        let (frame, start_frame, now, start_time) = unsafe {
            CON_Printf(2, c"CL_FinishTimeDemo: Finishing timedemo\n".as_ptr());
            cls.timedemo = 0;
            (host_framecount, cls.td_startframe, realtime, cls.td_starttime)
        };
        let frames = frame.wrapping_sub(start_frame).wrapping_sub(1);
        let mut elapsed = (now - f64::from(start_time)) as f32;
        if elapsed == 0.0 { elapsed = 1.0; }
        let fps = frames as f32 / elapsed;
        let mut text = [0; 128]; // signed frame count and two fixed-point f32 values
        trace_text(&mut text, format_args!("{frames} frames {:5.1} seconds {:5.1} fps\n",
            Fixed(elapsed.into()), Fixed(fps.into())));
        // SAFETY: no client borrows survive into the synchronous string print.
        unsafe { CON_Printf(0, c"%s".as_ptr(), text.as_ptr().cast::<c_char>()) };
    }
    Ok(())
}

/// # Safety
/// The client thread owns signed-on playback and current-level history.
/// The parser may replace all client state, stop playback or abort the frame.
unsafe fn seek(mut target: f64, backward: bool) -> DemoResult<()> {
    if backward {
        // SAFETY: the client owns history until snapshot transfer returns.
        let Some(key) = (unsafe { (*(&raw mut HISTORY)).rewind(target)? }) else { return Ok(()) };
        target = key.target;
        let offset = key.offset;
        let expected = key.raw.len();
        let mut remaining = key.raw;
        // SAFETY: only a private image of this live level can be restored.
        unsafe { Snapshot::Restore(&mut remaining).visit()? };
        let used = expected - remaining.len();
        // SAFETY: restoration released all history borrows before the hook.
        unsafe { CL_Muzzle_AfterRestore() };
        if used != expected { return Err(Failure::Layout(used, expected)); }
        // SAFETY: offset came from this same open playback member.
        unsafe { FS_fseek(&raw mut cls.demofh, offset, 0) };
    }
    // SAFETY: host-owned seek flags, nested sound counter and client clock.
    unsafe {
        cls.demoseeking = 1;
        snd_mute_starts += 1;
        *Demo_Fields.time = target;
    }
    // SAFETY: re-read the permanent client fields after every callback.
    while unsafe { *Demo_Fields.time > *Demo_Fields.mtime && cls.demoplayback != 0 && cls.state == CONNECTED } {
        // SAFETY: force a packet only while the playback handle is active.
        if unsafe { receive(true)? } == 0 { break; }
        // SAFETY: no references into history or the packet survive parsing.
        unsafe { invoke(CL_ParseServerMessage)? };
        if !backward {
            // SAFETY: capture the parser's current level, not the prior one.
            unsafe { CL_DemoKeyframe() };
        }
    }
    // SAFETY: normal completion balances this host's nested mute and seek.
    let playing = unsafe {
        snd_mute_starts -= 1;
        cls.demoseeking = 0;
        cls.demoplayback != 0
    };
    if backward || playing {
        // SAFETY: publish both clocks before clearing host-owned particles.
        unsafe {
            *Demo_Fields.time = target;
            *Demo_Fields.oldtime = target;
            R_ClearParticles();
        }
    }
    Ok(())
}
