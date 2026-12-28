// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II demo recording, playback and rewind (hexen2/cl_demo.c).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// A demo wraps packets, not service commands: all H2 dialects go to the
// ordinary parser, including during a silent seek. C supplies the renderer-
// dependent snapshot layout and dispatches escaping calls. Each
// operation has its own stack-local continuation. In particular, disconnect,
// map and message parsing can re-enter the demo API or leave by longjmp;
// never borrow a client field, command token or key across those calls.

use crate::quakefs::{FS_fclose, FS_fgetc, FS_fread, FS_ftell};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int, c_long, c_void, CStr};
use core::mem::MaybeUninit;
use core::{ptr, slice};

const SIGNONS: c_int = 4;
const CONNECTED: c_int = 2;
const DISCONNECTED: c_int = 1;
const SVC_NOP: u8 = 1;

use crate::client_static::cls;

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
    static Demo_MTime: *const f64;
    static Demo_ViewAngles: *const [f32; 3];
    static mut net_message: SizeBufC;
    static mut host_frametime: f64;
    fn Key_GetDest() -> c_int;
    fn Key_IsDown(key: c_int) -> c_int;
    fn NET_GetMessage(socket: *mut c_void) -> c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn DemoSnapshot(save: *mut Buffer, cursor: *mut *const u8);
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
#[no_mangle]
pub unsafe extern "C" fn Demo_Advance(time: *mut f64, oldtime: *mut f64, target: *mut f64) -> c_int {
    let mut clock = clock(*time, *Demo_MTime);
    *oldtime = *time;
    let (direction, slow) = if cls.demoplayback != 0 && Key_GetDest() == 0 {
        (Key_IsDown(131) - Key_IsDown(130), (Key_IsDown(134) != 0 || Key_IsDown(133) != 0) as c_int)
    } else {
        (0, 0)
    };
    let rewind = advance(&mut clock, host_frametime, cls.basedemospeed, cls.demopaused, direction, slow);
    cls.demospeed = clock.speed;
    if rewind != 0 { *target = clock.time; } else { *time = clock.time; }
    rewind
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

// NET_GetMessage returns -1 through 2. The two lower values hand control
// back to C before stopping playback or raising a packet error.
const STOP_PLAYBACK: c_int = -2;
const BAD_LENGTH: c_int = -3;

#[no_mangle]
pub unsafe extern "C" fn Demo_Receive(read: c_int, time: f64, views: *mut [[f32; 3]; 2], limit: c_int) -> c_int {
    if read == 0 && cls.demoplayback == 0 {
        loop {
            let result = NET_GetMessage(cls.netcon);
            if result != 1 && result != 2 { return result; }
            if net_message.cursize == 1 && *net_message.data == SVC_NOP {
                CON_Printf(0, c"<-- server to client keepalive\n".as_ptr());
                continue;
            }
            if cls.demorecording != 0 { write_packet(); }
            return result;
        }
    }
    let mut clock = clock(time, *Demo_MTime);
    if read == 0 && !clock.due() { return 0; }
    cls.td_lastframe = clock.last_frame;
    cls.td_starttime = clock.start_time;
    let file = &raw mut cls.demofh;
    if FS_fread((&raw mut net_message.cursize).cast(), 4, 1, file) != 1 {
        CON_Printf(2, c"CL_GetDemoMessage: EOF reached after %d messages\n".as_ptr(), MESSAGES);
        return STOP_PLAYBACK;
    }
    read_angles(file, &mut *views);
    net_message.cursize = c_int::from_le(net_message.cursize);
    if !(0..=limit).contains(&net_message.cursize) { return BAD_LENGTH; }
    if FS_fread(net_message.data.cast(), net_message.cursize as usize, 1, file) != 1 {
        return STOP_PLAYBACK;
    }
    MESSAGES = MESSAGES.wrapping_add(1);
    1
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
    write_header(header.as_mut_ptr().cast(), (*net).cursize, Demo_ViewAngles);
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
#[repr(C)]
pub struct Buffer {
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

    fn rewind(&mut self, cmd: &mut Command) -> Action {
        let keys = &self.keys[..self.count];
        let Some(first) = keys.first() else { return Action::Done };
        let key = keys.iter().rev().find(|k| k.time <= cmd.target).unwrap_or(first);
        if cmd.target < first.time {
            cmd.target = first.time;
        }
        cmd.backward = 1;
        cmd.offset = key.offset;
        cmd.raw_size = key.raw_size;
        let decoded = unsafe {
            if self.scratch.reserve(key.raw_size).is_err() {
                return Action::NoMemory;
            }
            cmd.raw = self.scratch.data;
            decode(slice::from_raw_parts(key.packed.data, key.packed.size),
                   slice::from_raw_parts_mut(self.scratch.data.cast(), key.raw_size))
        };
        match decoded {
            None => Action::Corrupt,
            Some(n) if n != key.raw_size => {
                cmd.used = n;
                Action::ShortDecode
            }
            Some(_) => Action::Restore,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_DemoKeys_Clear() {
    (*(&raw mut HISTORY)).clear();
}

#[no_mangle]
pub unsafe extern "C" fn CL_DemoKeyframe() {
    let h = &mut *(&raw mut HISTORY);
    let mtime = *Demo_MTime;
    if cls.demoplayback == 0 || cls.timedemo != 0 || cls.signon != SIGNONS
        || (cls.demospeed <= 0.0 && cls.demoseeking == 0)
        || (h.count != 0 && mtime < h.keys[h.count - 1].time + h.interval)
    {
        return;
    }
    // Capture and restore never overlap. Reuse the decoder allocation
    // instead of allocating and freeing an entire world image per key.
    h.scratch.size = 0;
    DemoSnapshot(&raw mut h.scratch, ptr::null_mut());
    let raw_size = h.scratch.size;
    let mut packed = Buffer::EMPTY;
    if !packed.encode(slice::from_raw_parts(h.scratch.data, raw_size)) {
        free(packed.data.cast());
        Sys_Error(c"DemoKey_Encode: out of memory".as_ptr());
    }
    h.push(Key { time: mtime, offset: FS_ftell(&raw mut cls.demofh), packed, raw_size });
}

#[no_mangle]
pub unsafe extern "C" fn DemoState_Put(buf: *mut Buffer, src: *const u8, len: usize) {
    if len == 0 { return; }
    let buf = &mut *buf;
    let end = buf.size.saturating_add(len);
    if let Err(cap) = buf.reserve(end) {
        Sys_Error(c"DemoState_Put: out of memory (%lu bytes)".as_ptr(), cap as core::ffi::c_ulong);
    }
    ptr::copy_nonoverlapping(src, buf.data.add(buf.size), len);
    buf.size = end;
}

#[no_mangle]
pub unsafe extern "C" fn DemoState_Get(cur: *mut *const u8, dst: *mut u8, len: usize) {
    ptr::copy_nonoverlapping(*cur, dst, len);
    *cur = (*cur).add(len);
}

// -------------------------------------------------------------------------
// Commands and silent replay. State is gathered anew on each resume, so map,
// disconnect, intro menu callbacks and parsing can replace it underneath us.

struct State {
    clock: Clock,
    oldtime: f64,
    base: f32,
    paused: c_int,
    recording: c_int,
    seeking: c_int,
    mute: c_int,
    connection: c_int,
    intro: c_int,
    track: c_int,
    number: c_int,
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum Action {
    Stop, Record, Play, Timed, StopPlayback, Seek, Rewind,
    StopRecording, RecordArgs, RecordPath,
    Map, Create, PlayArgs, Disconnect, Open, BadTrack,
    Label, LongPath, StartHook, Game, StartedTimed, Stopping, Menu, LeaveGame,
    EndHook, Finish, Report, SeekArgs, ShowTime, Restore, Read, Parse,
    Capture, Particles, Print, NoMemory, Corrupt, ShortDecode, Done,
}

#[repr(C)]
pub struct Command {
    action: Action,
    local: c_int,
    result: c_int,
    argc: c_int,
    track: c_int,
    timed: c_int,
    backward: c_int,
    portals: c_int,
    frames: c_int,
    elapsed: f32,
    fps: f32,
    target: f64,
    offset: c_long,
    raw: *const u8,
    raw_size: usize,
    used: usize,
    arg: *const c_char,
    text: *const c_char,
    name: *mut u8,
    capacity: usize,
    label: *mut u8,
    label_size: usize,
    stem: *mut u8,
    stem_size: usize,
}

impl Command {
    fn print(&mut self, s: &'static CStr) -> Action {
        self.text = s.as_ptr();
        Action::Print
    }

    fn replay(&self, s: &mut State) -> Action {
        if s.clock.time > s.clock.mtime && s.clock.playback != 0 && s.connection == CONNECTED {
            return Action::Read;
        }
        s.mute -= 1;
        s.seeking = 0;
        if self.backward != 0 || s.clock.playback != 0 {
            s.clock.time = self.target;
            s.oldtime = self.target;
            Action::Particles
        } else {
            Action::Done
        }
    }

    fn begin_replay(&self, s: &mut State) -> Action {
        s.seeking = 1;
        s.mute += 1;
        s.clock.time = self.target;
        self.replay(s)
    }

    unsafe fn read_track(s: &mut State) -> Action {
        // Do not consume whitespace from the following packet length.
        let file = &raw mut cls.demofh;
        let mut ch = FS_fgetc(file);
        let negative = ch == 45;
        if negative { ch = FS_fgetc(file); }
        let digits = (48..=57).contains(&ch);
        s.track = 0;
        while (48..=57).contains(&ch) {
            s.track = s.track.wrapping_mul(10).wrapping_add(ch - 48);
            ch = FS_fgetc(file);
        }
        if negative { s.track = s.track.wrapping_neg(); }
        if !digits || ch != 10 {
            s.number = -1;
            close_playback();
            return Action::BadTrack;
        }
        s.clock.playback = 1;
        s.connection = CONNECTED;
        s.paused = 0;
        s.clock.speed = 1.0;
        if s.base == 0.0 { s.base = 1.0; }
        Action::Label
    }

    fn next(&mut self, s: &mut State, history: &mut History) -> Action {
        use Action::*;
        match self.action {
            Stop | Record | Play | Timed if self.local == 0 => Done,
            Stop if s.recording == 0 => self.print(c"Not recording a demo.\n"),
            Stop => {
                s.intro = 0;
                unsafe {
                    crate::sizebuf::SZ_Clear(&raw mut net_message);
                    crate::msg_io::MSG_WriteByte(&raw mut net_message, 2); // svc_disconnect
                    write_packet();
                    fclose(cls.demofile);
                    cls.demofile = ptr::null_mut();
                }
                s.recording = 0;
                self.print(c"Completed demo\n")
            }
            Record if s.recording != 0 => StopRecording,
            Record | StopRecording => RecordArgs,
            RecordArgs => {
                if !(2..=4).contains(&self.argc) {
                    return self.print(c"record <demoname> [<map> [cd track]]\n");
                }
                let name = unsafe { CStr::from_ptr(self.arg).to_bytes() };
                if name.starts_with(b".") || name.windows(2).any(|pair| pair == b"..") {
                    return self.print(c"Invalid demo name.\n");
                }
                if self.argc == 2 && s.connection == CONNECTED {
                    return self.print(c"Can not record - already connected to server\nClient demo recording must be started before connecting\n");
                }
                if self.argc != 4 { self.track = -1; }
                RecordPath
            }
            RecordPath if self.argc > 2 => Map,
            Map if s.connection != CONNECTED => Done,
            Map | RecordPath => Create,
            Create if self.result == 0 => Done,
            Create => {
                s.track = self.track;
                unsafe { fprintf(cls.demofile, c"%i\n".as_ptr(), s.track); }
                s.recording = 1;
                Done
            }
            Timed | Play => {
                self.timed = (self.action == Timed) as c_int;
                PlayArgs
            }
            PlayArgs => {
                if self.argc != 2 {
                    return self.print(if self.timed != 0 { c"timedemo <demoname> : gets demo speeds\n" }
                                      else { c"playdemo <demoname> : plays a demo\n" });
                }
                let name = unsafe { CStr::from_ptr(self.arg).to_bytes() };
                let extension = if name.ends_with(b".dem") { 0 } else { 4 };
                if name.iter().any(|b| matches!(*b, b'"' | b'\r' | b'\n')) || name.len() + extension >= self.capacity {
                    // A failed validation has not disconnected an existing demo.
                    return self.print(c"Invalid or overlong demo name\n");
                }
                unsafe { copy_name(self.name, name) };
                Disconnect
            }
            Disconnect => {
                let name = unsafe { CStr::from_ptr(self.name.cast()).to_bytes() };
                s.intro = (self.portals != 0 && name.eq_ignore_ascii_case(b"t9")) as c_int;
                Open
            }
            Open if self.result == 0 => {
                s.number = -1;
                Done
            }
            Open => unsafe { Self::read_track(s) },
            Label => unsafe {
                let label = CStr::from_ptr(self.arg).to_bytes();
                if label.len() >= self.label_size {
                    let n = self.label_size - 4;
                    ptr::copy_nonoverlapping(label.as_ptr(), self.label, n);
                    copy_name(self.label.add(n), b"...");
                } else {
                    copy_name(self.label, label);
                }
                let path = CStr::from_ptr(self.name.cast()).to_bytes();
                if path.len() >= self.stem_size {
                    *self.stem = 0;
                    LongPath
                } else {
                    copy_name(self.stem, path);
                    if path.is_empty() { Game } else { StartHook }
                }
            },
            LongPath | StartHook => Game,
            Game | Print if self.argc == 2 && self.timed != 0 && s.clock.playback != 0 => {
                s.clock.timedemo = 1;
                s.clock.start_frame = s.clock.frame;
                s.clock.last_frame = -1;
                StartedTimed
            }
            StopPlayback if s.clock.playback == 0 => Done,
            StopPlayback => Stopping,
            Stopping if s.intro != 0 => Menu,
            Stopping => LeaveGame,
            Menu | LeaveGame => {
                s.intro = 0;
                unsafe { close_playback(); }
                s.clock.playback = 0;
                s.connection = DISCONNECTED;
                s.clock.signon = 0;
                s.paused = 0;
                s.clock.speed = 1.0;
                history.clear();
                if unsafe { *self.stem } != 0 { return EndHook; }
                self.finish(s)
            }
            EndHook => self.finish(s),
            Finish => {
                s.clock.timedemo = 0;
                self.frames = s.clock.frame.wrapping_sub(s.clock.start_frame).wrapping_sub(1);
                self.elapsed = (s.clock.realtime - f64::from(s.clock.start_time)) as f32;
                if self.elapsed == 0.0 { self.elapsed = 1.0; }
                self.fps = self.frames as f32 / self.elapsed;
                Report
            }
            Seek if s.clock.playback == 0 || s.clock.signon != SIGNONS || s.clock.timedemo != 0 =>
                self.print(c"demoseek: not playing a demo\n"),
            Seek => SeekArgs,
            SeekArgs if self.argc != 2 => ShowTime,
            SeekArgs if self.target < s.clock.time => history.rewind(self),
            Rewind => history.rewind(self),
            SeekArgs | Restore => self.begin_replay(s),
            Read if self.result != 0 => Parse,
            Parse if self.backward == 0 => Capture,
            Read | Parse | Capture => self.replay(s),
            BadTrack | Game | StartedTimed | Report | ShowTime | Particles | Print |
            NoMemory | Corrupt | ShortDecode | Done => Done,
        }
    }

    fn finish(&self, s: &State) -> Action {
        unsafe {
            *self.stem = 0;
            *self.label = 0;
        }
        if s.clock.timedemo != 0 { Action::Finish } else { Action::Done }
    }
}

unsafe fn copy_name(dst: *mut u8, src: &[u8]) {
    ptr::copy_nonoverlapping(src.as_ptr(), dst, src.len());
    *dst.add(src.len()) = 0;
}

#[no_mangle]
pub unsafe extern "C" fn Demo_Command(
    cmd: *mut Command, time: *mut f64, oldtime: *mut f64, mtime: f64,
) -> Action {
    let mut s = State {
        clock: clock(*time, mtime), oldtime: *oldtime,
        base: cls.basedemospeed, paused: cls.demopaused,
        recording: cls.demorecording, seeking: cls.demoseeking,
        mute: snd_mute_starts, connection: cls.state, intro: intro_playing,
        track: cls.forcetrack, number: cls.demonum,
    };
    let cmd = &mut *cmd;
    cmd.action = cmd.next(&mut s, &mut *(&raw mut HISTORY));
    *time = s.clock.time;
    *oldtime = s.oldtime;
    cls.demospeed = s.clock.speed;
    cls.basedemospeed = s.base;
    cls.demopaused = s.paused;
    cls.td_lastframe = s.clock.last_frame;
    cls.td_startframe = s.clock.start_frame;
    cls.signon = s.clock.signon;
    cls.demoplayback = s.clock.playback;
    cls.timedemo = s.clock.timedemo;
    cls.demorecording = s.recording;
    cls.demoseeking = s.seeking;
    snd_mute_starts = s.mute;
    cls.state = s.connection;
    intro_playing = s.intro;
    cls.forcetrack = s.track;
    cls.demonum = s.number;
    cmd.action
}
