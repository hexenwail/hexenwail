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
const SVC_NOP: u8 = 1;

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
    fn fprintf(file: *mut c_void, fmt: *const c_char, ...) -> c_int;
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

unsafe fn clock(time: f64, mtime: f64) -> Clock {
    Clock {
        time, mtime, realtime, speed: cls.demospeed, start_time: cls.td_starttime,
        frame: host_framecount, last_frame: cls.td_lastframe, start_frame: cls.td_startframe,
        signon: cls.signon, playback: cls.demoplayback, timedemo: cls.timedemo,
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

// Keep the rewind target separate: the client time is committed by the
// seek continuation after it restores a keyframe.
pub(crate) unsafe fn advance_time() -> DemoResult<()> {
    let mut clock = clock(*Demo_Fields.time, *Demo_Fields.mtime);
    *Demo_Fields.oldtime = *Demo_Fields.time;
    let (direction, slow) = if cls.demoplayback != 0 && Key_GetDest() == 0 {
        (Key_IsDown(131) - Key_IsDown(130), (Key_IsDown(134) != 0 || Key_IsDown(133) != 0) as c_int)
    } else {
        (0, 0)
    };
    let rewind = advance(&mut clock, host_frametime, cls.basedemospeed, cls.demopaused, direction, slow);
    cls.demospeed = clock.speed;
    if rewind != 0 { return seek(clock.time, true); }
    *Demo_Fields.time = clock.time;
    Ok(())
}

// A short item only overwrites bytes actually read. Seed the first word
// from the old view and carry the previous word through subsequent reads.
unsafe fn read_angles(file: *mut crate::quakefs::FSHandleC, views: &mut [[f32; 3]; 2]) {
    views[1] = views[0];
    let mut word = views[0][0].to_bits().to_le();
    for angle in &mut views[0] {
        FS_fread((&raw mut word).cast(), 4, 1, file);
        *angle = f32::from_bits(u32::from_le(word));
    }
}

// The diagnostic count spans playbacks, as in CL_ReadDemoMessage.
static mut MESSAGES: c_int = 0;

unsafe fn receive(force: bool) -> DemoResult<c_int> {
    if !force && cls.demoplayback == 0 {
        loop {
            let result = NET_GetMessage(cls.netcon);
            if result != 1 && result != 2 { return Ok(result); }
            if net_message.cursize == 1 && *net_message.data == SVC_NOP {
                CON_Printf(0, c"<-- server to client keepalive\n".as_ptr());
                continue;
            }
            if cls.demorecording != 0 { write_packet(); }
            return Ok(result);
        }
    }
    let mut clock = clock(*Demo_Fields.time, *Demo_Fields.mtime);
    if !force && !clock.due() { return Ok(0); }
    cls.td_lastframe = clock.last_frame;
    cls.td_starttime = clock.start_time;
    let file = &raw mut cls.demofh;
    if FS_fread((&raw mut net_message.cursize).cast(), 4, 1, file) != 1 {
        CON_Printf(2, c"CL_GetDemoMessage: EOF reached after %d messages\n".as_ptr(), MESSAGES);
        stop_playback()?;
        return Ok(0);
    }
    read_angles(file, &mut *Demo_Fields.views);
    net_message.cursize = c_int::from_le(net_message.cursize);
    let limit = 32768; // MAX_MSGLEN, checked by the target layout
    let length = net_message.cursize;
    if !(0..=limit).contains(&length) { return Err(Failure::BadLength); }
    if FS_fread(net_message.data.cast(), length as usize, 1, file) != 1 {
        stop_playback()?;
        return Ok(0);
    }
    MESSAGES = MESSAGES.wrapping_add(1);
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

// Drain before testing the provisional connection deadline. A signon may
// already be waiting after a slow map load; a keepalive is not a signon.
pub(crate) unsafe fn drain() -> DemoResult<c_int> {
    advance_time()?;
    loop {
        match receive(false)? {
            result @ (-1 | 0) => return Ok(result),
            _ => (),
        }
        // Serverinfo may clear cl. Publish the arrival time after parsing,
        // not the later time at which the renderer finished loading.
        let received = realtime;
        invoke(CL_ParseServerMessage)?;
        CL_MessageReceived(received);
        CL_DemoKeyframe();
        #[cfg(feature = "cl_entities_hw")]
        if cls.signon > 0 {
            extern "C" { static mut cl_auto_h2_pending: c_int; }
            cl_auto_h2_pending = 0;
        }
        if cls.state != CONNECTED { return Ok(0); }
    }
}

unsafe fn write_header(out: *mut u8, len: c_int, angles: *const [f32; 3]) {
    let words = out.cast::<[u8; 4]>();
    words.write(len.to_le_bytes());
    for (i, angle) in (*angles).iter().enumerate() {
        words.add(i + 1).write(angle.to_le_bytes());
    }
}

unsafe fn write_packet() {
    let net = &raw const net_message;
    let mut header = MaybeUninit::<[u8; 16]>::uninit();
    write_header(header.as_mut_ptr().cast(), (*net).cursize, Demo_Fields.angles);
    fwrite(header.as_ptr().cast(), 16, 1, cls.demofile);
    fwrite((*net).data.cast(), (*net).cursize as usize, 1, cls.demofile);
    fflush(cls.demofile);
}

unsafe fn close_playback() {
    FS_fclose(&raw mut cls.demofh);
    cls.demofh = core::mem::zeroed();
}

// -------------------------------------------------------------------------
// Keyframes. Hexen II entities are relative to an evolving delta frame, so
// running the last packet backwards cannot undo it. Index complete snapshots
// by server time and by the file position *after* the corresponding packet.
// Keys and the reusable decode workspace are private to the main thread.

#[derive(Clone, Copy)]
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

    // All three buffers (snapshot, compressed key, decode scratch) grow
    // geometrically. On failure the original allocation is still owned.
    fn reserve(&mut self, need: usize) -> Result<(), usize> {
        if need <= self.cap { return Ok(()); }
        let cap = need.max(65536).checked_next_power_of_two().ok_or(need)?;
        let data = unsafe { realloc(self.data.cast(), cap) };
        if data.is_null() { return Err(cap); }
        self.data = data.cast();
        self.cap = cap;
        Ok(())
    }

    fn append(&mut self, zeros: usize, literal: &[u8]) -> bool {
        let end = self.size.saturating_add(8).saturating_add(literal.len());
        unsafe {
            if self.reserve(end).is_err() {
                return false;
            }
            let out = self.data.add(self.size);
            // Private in-process representation, not part of the .dem file.
            out.cast::<u32>().write_unaligned(zeros as u32);
            out.add(4).cast::<u32>().write_unaligned(literal.len() as u32);
            ptr::copy_nonoverlapping(literal.as_ptr(), out.add(8), literal.len());
        }
        self.size = end;
        true
    }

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
        // Both slices have just been split to exactly n bytes, and the
        // compressed key and decode workspace are separate allocations.
        unsafe { ptr::copy_nonoverlapping(src.as_ptr(), dst.as_mut_ptr().cast(), n) };
        packed = rest;
        raw = tail;
    }
    Some(size - raw.len())
}

#[derive(Clone, Copy)]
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
        for key in &self.keys[..self.count] {
            unsafe { free(key.packed.data.cast()) };
        }
        self.count = 0;
        self.interval = 1.0;
    }

    fn push(&mut self, key: Key) {
        if self.count == MAX_KEYS {
            // Preserve the very first key (rewind backstop) and every even key.
            for i in 0..MAX_KEYS / 2 {
                unsafe { free(self.keys[2 * i + 1].packed.data.cast()) };
                self.keys[i] = self.keys[2 * i];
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
        unsafe {
            let packed = slice::from_raw_parts(key.packed.data, key.packed.size);
            let raw = slice::from_raw_parts_mut(self.scratch.data.cast(), key.raw_size);
            let used = decode(packed, raw).ok_or(Failure::Corrupt)?;
            if used != key.raw_size { return Err(Failure::ShortDecode(used, key.raw_size)); }
            // Only publish the initialized prefix, borrowed until restoration.
            let raw = slice::from_raw_parts(self.scratch.data, used);
            Ok(Some(Restore { target, offset: key.offset, raw }))
        }
    }
}

struct Restore<'a> {
    target: f64,
    offset: c_long,
    raw: &'a [u8],
}

#[no_mangle]
pub unsafe extern "C" fn CL_DemoKeys_Clear() {
    (*(&raw mut HISTORY)).clear();
}

#[no_mangle]
pub unsafe extern "C" fn CL_DemoKeyframe() {
    let h = &mut *(&raw mut HISTORY);
    let mtime = *Demo_Fields.mtime;
    if cls.demoplayback == 0 || cls.timedemo != 0 || cls.signon != SIGNONS
        || (cls.demospeed <= 0.0 && cls.demoseeking == 0)
        || (h.count != 0 && mtime < h.keys[h.count - 1].time + h.interval)
    {
        return;
    }
    // Capture and restore never overlap. Reuse the decoder allocation
    // instead of allocating and freeing an entire world image per key.
    h.scratch.size = 0;
    Snapshot::Save(&mut h.scratch).visit();
    let raw_size = h.scratch.size;
    let mut packed = Buffer::EMPTY;
    if !packed.encode(slice::from_raw_parts(h.scratch.data, raw_size)) {
        free(packed.data.cast());
        Sys_Error(c"DemoKey_Encode: out of memory".as_ptr());
    }
    h.push(Key { time: mtime, offset: FS_ftell(&raw mut cls.demofh), packed, raw_size });
}

unsafe fn put(buf: &mut Buffer, src: *const u8, len: usize) {
    if len == 0 { return; }
    let end = buf.size.saturating_add(len);
    if let Err(cap) = buf.reserve(end) {
        Sys_Error(c"DemoState_Put: out of memory (%lu bytes)".as_ptr(), cap as core::ffi::c_ulong);
    }
    ptr::copy_nonoverlapping(src, buf.data.add(buf.size), len);
    buf.size = end;
}

unsafe fn get(cur: &mut *const u8, dst: *mut u8, len: usize) {
    ptr::copy_nonoverlapping(*cur, dst, len);
    *cur = (*cur).add(len);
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

enum Snapshot<'a> {
    Save(&'a mut Buffer),
    Restore(&'a mut *const u8),
}

impl Snapshot<'_> {
    unsafe fn transfer(&mut self, region: Region) {
        match self {
            Self::Save(buf) => put(buf, region.data, region.size),
            Self::Restore(cursor) => get(cursor, region.data, region.size),
        }
    }

    // Never store the unused tails of the three delta bases. On restore
    // each count and the scoreboard pointer must be read from the restored
    // client, not from the level state being replaced.
    unsafe fn visit(mut self) {
        let f = &Demo_Fields;
        self.transfer(f.prefix);
        for frame in &f.frames {
            self.transfer(Region { data: frame.count.cast(), size: core::mem::size_of::<c_int>() });
            self.transfer(Region { data: frame.states, size: *frame.count as usize * f.state_size });
        }
        self.transfer(f.tail);
        if !(*f.scores).is_null() && *f.maxclients > 0 {
            self.transfer(Region { data: *f.scores, size: *f.maxclients as usize * f.score_size });
        }
        self.transfer(Region { data: f.entities, size: *f.num_entities as usize * f.entity_size });
        self.transfer(f.styles);
        self.transfer(f.lights);
        for regions in [&CL_TEnts_Regions[..], &CL_Effects_Regions, &CL_Muzzle_Regions, &V_Regions] {
            for &region in regions {
                self.transfer(region);
            }
        }
        if matches!(self, Self::Restore(_)) {
            CL_Muzzle_AfterRestore();
        }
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
const Demo_Fields: Fields = unsafe {
    use crate::cl_storage::{cl, cl_dlights, cl_entities, cl_lightstyle, ClientState, RenderEntity};
    use crate::cl_parse_h2::{Frame, Score, State};
    use core::mem::{offset_of, size_of};
    const PREFIX: usize = offset_of!(ClientState, frames);
    const TAIL: usize = PREFIX + size_of::<[Frame; 3]>();
    const unsafe fn delta(i: usize) -> DeltaFrame {
        DeltaFrame {
            count: &raw mut cl.frames[i].count,
            states: (&raw mut cl.frames[i].states).cast(),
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
    fn va(fmt: *const c_char, ...) -> *mut c_char;
    fn q_snprintf(out: *mut c_char, cap: usize, fmt: *const c_char, ...) -> c_int;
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

// C consumes this result immediately, before another va() call can reuse
// the diagnostic. Neither fatal nor recoverable exits cross a Rust frame.
pub(crate) unsafe fn outcome(result: DemoResult<c_int>) -> Outcome {
    use core::ffi::c_ulong;
    let mut out = Outcome { result: 0, cancelled: 0, fatal: core::ptr::null() };
    match result {
        Ok(value) => out.result = value,
        Err(Failure::Cancelled) => out.cancelled = 1,
        Err(Failure::BadLength) => out.fatal = c"Demo message > MAX_MSGLEN".as_ptr(),
        Err(Failure::NoMemory) => out.fatal = c"DemoKey_Decode: out of memory".as_ptr(),
        Err(Failure::Corrupt) => out.fatal = c"DemoKey_Decode: corrupt keyframe".as_ptr(),
        Err(Failure::ShortDecode(n, expected)) => {
            out.fatal = va(c"DemoKey_Decode: keyframe decoded to %lu of %lu bytes".as_ptr(),
                           n as c_ulong, expected as c_ulong);
        }
        Err(Failure::Layout(n, expected)) => {
            out.fatal = va(c"CL_DemoKey_Restore: keyframe read %lu of %lu bytes".as_ptr(),
                           n as c_ulong, expected as c_ulong);
        }
    }
    out
}

// The command runner observes cancellation after the callback returns.
// Only seek and packet reads can also report fatal demo format errors.
#[no_mangle]
pub unsafe extern "C" fn CL_Record_f() {
    if cmd_source == SRC_COMMAND { let _ = record(); }
}

#[no_mangle]
pub unsafe extern "C" fn CL_PlayDemo_f() {
    if cmd_source == SRC_COMMAND { let _ = play(false); }
}

#[no_mangle]
pub unsafe extern "C" fn CL_TimeDemo_f() {
    if cmd_source == SRC_COMMAND { let _ = play(true); }
}

#[no_mangle]
pub unsafe extern "C" fn Demo_StopPlayback() -> c_int {
    stop_playback().is_err() as c_int
}

#[no_mangle]
pub unsafe extern "C" fn Demo_Poll() -> Outcome { outcome(receive(false)) }

#[no_mangle]
pub unsafe extern "C" fn Demo_Seek() -> Outcome {
    if cls.demoplayback == 0 || cls.signon != SIGNONS || cls.timedemo != 0 {
        CON_Printf(0, c"demoseek: not playing a demo\n".as_ptr());
    } else if Cmd_Argc() != 2 {
        CON_Printf(0, c"demo time %.3f\n".as_ptr(), *Demo_Fields.time);
    } else {
        let target = atof(Cmd_Argv(1));
        return outcome(seek(target, target < *Demo_Fields.time).map(|()| 0));
    }
    outcome(Ok(0))
}

#[no_mangle]
pub unsafe extern "C" fn CL_Stop_f() {
    if cmd_source == SRC_COMMAND { stop(); }
}

unsafe fn stop() {
    if cls.demorecording == 0 {
        CON_Printf(0, c"Not recording a demo.\n".as_ptr());
        return;
    }
    intro_playing = 0;
    crate::sizebuf::SZ_Clear(&raw mut net_message);
    crate::msg_io::MSG_WriteByte(&raw mut net_message, 2); // svc_disconnect
    write_packet();
    fclose(cls.demofile);
    cls.demofile = ptr::null_mut();
    cls.demorecording = 0;
    CON_Printf(0, c"Completed demo\n".as_ptr());
}

unsafe fn record() -> crate::vm_callback::VmResult<()> {
    if cls.demorecording != 0 { stop(); }
    let argc = Cmd_Argc();
    if !(2..=4).contains(&argc) {
        CON_Printf(0, c"record <demoname> [<map> [cd track]]\n".as_ptr());
        return Ok(());
    }
    let arg = Cmd_Argv(1);
    let name = CStr::from_ptr(arg).to_bytes();
    if name.starts_with(b".") || name.windows(2).any(|pair| pair == b"..") {
        CON_Printf(0, c"Invalid demo name.\n".as_ptr());
        return Ok(());
    }
    if argc == 2 && cls.state == CONNECTED {
        CON_Printf(0, c"Can not record - already connected to server\nClient demo recording must be started before connecting\n".as_ptr());
        return Ok(());
    }
    let track = if argc == 4 {
        let track = atoi(Cmd_Argv(3));
        // Raven printed the previous setting, not the requested track.
        CON_Printf(0, c"Forcing CD track to %i\n".as_ptr(), cls.forcetrack);
        track
    } else { -1 };
    // map replaces the command tokens. Finish resolving the path first.
    let mut path = MaybeUninit::<Path>::uninit();
    let dst = path.as_mut_ptr().cast();
    FS_MakePath_BUF(MAKEPATH_USERDIR, ptr::null_mut(), dst, PATH_MAX, arg);
    if argc > 2 {
        execute_string(va(c"map %s".as_ptr(), Cmd_Argv(2)), SRC_COMMAND)?;
        if cls.state != CONNECTED { return Ok(()); }
    }
    COM_AddExtension(dst, c".dem".as_ptr(), PATH_MAX);
    CON_Printf(0, c"recording to %s.\n".as_ptr(), dst);
    cls.demofile = Sys_fopen(dst, c"wb".as_ptr());
    if cls.demofile.is_null() {
        CON_Printf(0, c"ERROR: couldn't create %s\n".as_ptr(), dst);
    } else {
        cls.forcetrack = track;
        fprintf(cls.demofile, c"%i\n".as_ptr(), track);
        cls.demorecording = 1;
    }
    Ok(())
}

// fscanf("%i\n") would consume whitespace from the packet length. The
// header permits an optional minus, decimal digits and exactly one LF.
unsafe fn read_track() -> bool {
    let file = &raw mut cls.demofh;
    let mut ch = FS_fgetc(file);
    let negative = ch == 45;
    if negative { ch = FS_fgetc(file); }
    let digits = (48..=57).contains(&ch);
    let mut track = 0i32;
    while (48..=57).contains(&ch) {
        track = track.wrapping_mul(10).wrapping_add(ch - 48);
        ch = FS_fgetc(file);
    }
    cls.forcetrack = if negative { track.wrapping_neg() } else { track };
    digits && ch == 10
}

unsafe fn hook(suffix: &CStr) {
    let stem = (&raw const cls.demopath).cast::<c_char>();
    if *stem == 0 { return; }
    let mut command = MaybeUninit::<[c_char; COMMAND_SIZE + 1]>::uninit();
    let out = command.as_mut_ptr().cast();
    q_snprintf(out, COMMAND_SIZE + 1, c"exec \"%s%s.cfg\"\n".as_ptr(), stem, suffix.as_ptr());
    Cbuf_InsertText(out);
}

unsafe fn copy_name(dst: *mut u8, src: &[u8]) {
    ptr::copy_nonoverlapping(src.as_ptr(), dst, src.len());
    *dst.add(src.len()) = 0;
}

unsafe fn label_demo(path: *mut c_char) {
    COM_StripExtension(path, path, PATH_MAX);
    let label = CStr::from_ptr(COM_SkipPath(path)).to_bytes();
    let dst = (&raw mut cls.demofilename).cast::<u8>();
    if label.len() >= DEMO_LABEL_SIZE {
        ptr::copy_nonoverlapping(label.as_ptr(), dst, DEMO_LABEL_SIZE - 4);
        copy_name(dst.add(DEMO_LABEL_SIZE - 4), b"...");
    } else {
        copy_name(dst, label);
    }
    let stem = CStr::from_ptr(path).to_bytes();
    let dst = (&raw mut cls.demopath).cast::<u8>();
    if stem.len() >= DEMO_STEM_SIZE {
        *dst = 0;
        CON_Printf(0, c"Demo path too long for start/end configs\n".as_ptr());
    } else {
        copy_name(dst, stem);
        hook(c"start");
    }
}

unsafe fn play(timed: bool) -> crate::vm_callback::VmResult<()> {
    if Cmd_Argc() != 2 {
        let usage = if timed { c"timedemo <demoname> : gets demo speeds\n" }
                    else { c"playdemo <demoname> : plays a demo\n" };
        CON_Printf(0, usage.as_ptr());
        return Ok(());
    }
    let arg = Cmd_Argv(1);
    if timed { CON_Printf(2, c"CL_TimeDemo_f: Starting timedemo '%s'\n".as_ptr(), arg); }
    let name = CStr::from_ptr(arg).to_bytes();
    let extension = if name.ends_with(b".dem") { 0 } else { 4 };
    if name.iter().any(|b| matches!(*b, b'"' | b'\r' | b'\n')) || name.len() + extension >= PATH_MAX {
        // Invalid names leave an existing playback running. A timedemo can
        // therefore still time that playback, as in the original client.
        CON_Printf(0, c"Invalid or overlong demo name\n".as_ptr());
    } else {
        let mut path = MaybeUninit::<Path>::uninit();
        let dst = path.as_mut_ptr().cast::<c_char>();
        copy_name(dst.cast(), name);
        #[cfg(feature = "engine_storage")]
        crate::host_client_commands::disconnect()?;
        #[cfg(not(feature = "engine_storage"))]
        invoke(CL_Disconnect)?;
        let name = CStr::from_ptr(dst).to_bytes();
        intro_playing = (crate::quakefs::gameflags & GAME_PORTALS != 0 && name.eq_ignore_ascii_case(b"t9")) as c_int;
        COM_AddExtension(dst, c".dem".as_ptr(), PATH_MAX);
        CON_Printf(2, c"CL_PlayDemo_f: Opening demo '%s' (intro=%d)\n".as_ptr(), dst, intro_playing);
        CON_Printf(0, c"Playing demo from %s.\n".as_ptr(), dst);
        if FS_OpenFileHandle(dst, &raw mut cls.demofh, ptr::null_mut()) < 0 {
            CON_Printf(0, c"ERROR: couldn't open %s\n".as_ptr(), dst);
            cls.demonum = -1;
            return Ok(());
        }
        CON_Printf(2, c"CL_PlayDemo_f: Demo file opened successfully\n".as_ptr());
        if !read_track() {
            cls.demonum = -1;
            close_playback();
            CON_Printf(0, c"ERROR: demo \"%s\" is invalid\n".as_ptr(), dst);
            return Ok(());
        }
        cls.demoplayback = 1;
        cls.state = CONNECTED;
        cls.demopaused = 0;
        cls.demospeed = 1.0;
        if cls.basedemospeed == 0.0 { cls.basedemospeed = 1.0; }
        CON_Printf(2, c"CL_PlayDemo_f: CD track = %d\n".as_ptr(), cls.forcetrack);
        CON_Printf(2, c"CL_PlayDemo_f: Demo playback started, state=%d\n".as_ptr(), cls.state);
        label_demo(dst);
        Key_SetDest(0);
    }
    if timed && cls.demoplayback != 0 {
        cls.timedemo = 1;
        cls.td_startframe = host_framecount;
        cls.td_lastframe = -1;
        CON_Printf(2, c"CL_TimeDemo_f: Timedemo initialized (startframe=%d)\n".as_ptr(), cls.td_startframe);
    }
    Ok(())
}

pub(crate) unsafe fn stop_playback() -> crate::vm_callback::VmResult<()> {
    if cls.demoplayback == 0 { return Ok(()); }
    CON_Printf(2, c"CL_StopPlayback: Stopping demo playback (timedemo=%d)\n".as_ptr(), cls.timedemo);
    if intro_playing != 0 { invoke(M_ToggleMenu_f)?; } else { Key_SetDest(0); }
    intro_playing = 0;
    close_playback();
    cls.demoplayback = 0;
    cls.state = DISCONNECTED;
    cls.signon = 0;
    cls.demopaused = 0;
    cls.demospeed = 1.0;
    CL_DemoKeys_Clear();
    hook(c"end");
    cls.demopath[0] = 0;
    cls.demofilename[0] = 0;
    if cls.timedemo != 0 {
        CON_Printf(2, c"CL_FinishTimeDemo: Finishing timedemo\n".as_ptr());
        cls.timedemo = 0;
        let frames = host_framecount.wrapping_sub(cls.td_startframe).wrapping_sub(1);
        let mut elapsed = (realtime - f64::from(cls.td_starttime)) as f32;
        if elapsed == 0.0 { elapsed = 1.0; }
        let fps = frames as f32 / elapsed;
        CON_Printf(0, c"%i frames %5.1f seconds %5.1f fps\n".as_ptr(), frames, elapsed as f64, fps as f64);
    }
    Ok(())
}

unsafe fn seek(mut target: f64, backward: bool) -> DemoResult<()> {
    if backward {
        let Some(key) = (*(&raw mut HISTORY)).rewind(target)? else { return Ok(()) };
        target = key.target;
        let mut cursor = key.raw.as_ptr();
        Snapshot::Restore(&mut cursor).visit();
        let used = cursor.offset_from(key.raw.as_ptr()) as usize;
        if used != key.raw.len() { return Err(Failure::Layout(used, key.raw.len())); }
        FS_fseek(&raw mut cls.demofh, key.offset, 0);
    }
    cls.demoseeking = 1;
    snd_mute_starts += 1;
    *Demo_Fields.time = target;
    while *Demo_Fields.time > *Demo_Fields.mtime && cls.demoplayback != 0 && cls.state == CONNECTED {
        if receive(true)? == 0 { break; }
        // A parse can replace the level, stop playback or abort the host.
        // Never retain a reference into HISTORY across this callback.
        invoke(CL_ParseServerMessage)?;
        if !backward { CL_DemoKeyframe(); }
    }
    snd_mute_starts -= 1;
    cls.demoseeking = 0;
    if backward || cls.demoplayback != 0 {
        *Demo_Fields.time = target;
        *Demo_Fields.oldtime = target;
        R_ClearParticles();
    }
    Ok(())
}
