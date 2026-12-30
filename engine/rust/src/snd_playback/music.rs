// SPDX-License-Identifier: GPL-2.0-or-later
// Background music playback from engine/h2shared/bgmusic.c.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2018 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Selection and fill return one request at a time, so the client can call
// out to drivers, codecs and the engine without borrowing their state.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{hw_snd_raw, SamplePair, MAX_RAW_SAMPLES};
use core::{ffi::{c_char, CStr}, slice};

#[cfg(any(feature = "playback_client", feature = "silent_client"))]
#[path = "midi.rs"]
pub(super) mod midi;
#[cfg(feature = "silent_client")]
#[path = "silent.rs"]
mod silent;
#[cfg(feature = "playback_client")]
#[path = "music_client.rs"]
mod music_client;

const MID: u32 = 1;
const DRIVER: u32 = 1 << 31;
const MP3: u32 = 1 << 4;
const VORBIS: u32 = 1 << 5;
const CD_RIPS: u32 = (1 << 2) | (1 << 3) | MP3 | VORBIS | (1 << 6) | (1 << 8);
const DIRECT: i32 = 0;
const NAMED: i32 = 1;
const RIP: i32 = 2;
const QUAKE: i32 = 3;
const PACK: i32 = 4;
const MENU: i32 = 5;
const MISS: i32 = 0;
const PROBE: i32 = 1;
const OPEN: i32 = 2;
const UNHANDLED: i32 = 3;

#[repr(C)]
pub struct Handler {
    codec: u32,
    available: i32,
    ext: *const c_char,
}

#[repr(C)]
pub struct Search {
    kind: i32,
    track: i32,
    external: i32,
    portal: i32,
    name: *const c_char,
    extension: *const c_char,
    ndirs: i32,
    subdirs: [[u8; 64]; 8],
    handler: i32,
    folder: i32,
    stage: i32,
    best: i32,
    best_folder: i32,
    second: i32,
    priority: u32,
    codec: u32,
    path: [u8; 64],
}

/// # Safety
/// A non-null `s` must point to a readable NUL-terminated string that
/// remains live and immutable for the returned borrow.
unsafe fn bytes<'a>(s: *const c_char) -> &'a [u8] {
    if s.is_null() {
        b""
    } else {
        // SAFETY: the caller bounds the borrow by the string's lifetime.
        unsafe { CStr::from_ptr(s) }.to_bytes()
    }
}

/// Continue after an unsuccessful open or the previous probe.
///
/// # Safety
/// `s` must be an exclusive, initially zeroed cursor with at most eight
/// subdirectories. Resume it unchanged with the same table of `count`
/// initialized handlers. Table storage and all non-null name, extension
/// and suffix strings must be readable, immutable and disjoint from `s`.
#[no_mangle]
pub unsafe extern "C" fn hw_bgm_search(s: &mut Search, table: *const Handler, count: i32, id: u32) -> i32 {
    // SAFETY: the caller provides a contiguous, aligned table for this call.
    let handlers = unsafe { slice::from_raw_parts(table, count as usize) };
    // SAFETY: both strings live outside the mutable cursor and are borrowed
    // only for this step. Resolve suffixes only for handlers the step visits.
    let (name, extension) = unsafe { (bytes(s.name), bytes(s.extension)) };
    policy::search(s, handlers, id, name, extension, |i| {
        // SAFETY: indexing is checked before borrowing the table's C string.
        unsafe { bytes(handlers[i].ext) }
    })
}

const REMAP: i32 = 10;
const DISC: i32 = 11;
const NO_HANDLERS: i32 = 12;
const DISABLED: i32 = 13;
const SKIP: i32 = 14;

#[no_mangle]
pub extern "C" fn hw_bgm_track(quake: i32, remapped: i32, disc: i32, registered: i32, external: i32, pack: i32) -> i32 {
    policy::track(quake, remapped, disc, registered, external, pack)
}

#[no_mangle]
pub extern "C" fn hw_bgm_portal(portals: u32, disconnected: i32, map: u32) -> i32 {
    policy::portal(portals, disconnected, map)
}

const NONE: i32 = 0;
const MIDI: i32 = 1;
const CD: i32 = 2;
const MUSIC_PACK: i32 = 3;

/// # Safety
/// `name` must be null or a readable C string for the duration of the call.
#[no_mangle]
pub unsafe extern "C" fn hw_bgm_mode(name: *const c_char) -> i32 {
    // SAFETY: the mode parser does not retain the borrowed string.
    policy::mode(unsafe { bytes(name) })
}

#[repr(C)]
pub struct MapMusic {
    mode: i32,
    have_name: i32,
    track: i32,
    stage: i32,
}

const MAP_DONE: i32 = 0;
const STOP_DISC: i32 = 1;
const STOP_PLAYER: i32 = 2;
const TRY_NAME: i32 = 3;
const TRY_TRACK: i32 = 4;
const FAILED: i32 = 5;

// Stop the previous map's stream unconditionally, but let CD audio keep a
// currently playing physical disc on the same track across a changelevel.
#[no_mangle]
pub extern "C" fn hw_bgm_map(m: &mut MapMusic, playing: i32) -> i32 {
    policy::map(m, playing)
}

const PENDING: i32 = 0;
const PLAYING: i32 = 1;
const DONE: i32 = 2;

#[no_mangle]
pub extern "C" fn hw_bgm_startup(state: &mut i32, mode: i32, external: i32, volume: f32, update: i32) -> i32 {
    policy::startup(state, mode, external, volume, update)
}

/// # Safety
/// `arg` must be null or a readable C string for the duration of the call.
#[no_mangle]
pub unsafe extern "C" fn hw_bgm_loop(current: i32, arg: *const c_char) -> i32 {
    // SAFETY: the loop parser does not retain the borrowed argument.
    policy::looping(current, unsafe { bytes(arg) })
}

const STREAM_PAUSE: i32 = 1;
const STREAM_PLAY: i32 = 2;

#[no_mangle]
pub extern "C" fn hw_bgm_control(command: i32, status: i32, startup: &mut i32, end: &mut i32) -> i32 {
    policy::control(command, status, startup, end)
}

#[repr(C)]
pub struct Fill {
    rate: i32,
    width: i32,
    channels: i32,
    speed: i32,
    status: i32,
    looping: i32,
    codec: u32,
    music: f32,
    midi: f32,
    requested: i32,
    rewound: i32,
}

const READ_BYTES: usize = 16384;
const FILLED: i32 = 0;
const REWIND: i32 = -1;
const FINISH: i32 = -2;
const BAD_FORMAT: i32 = -3;
const READ_ERROR: i32 = -4;
const SEEK_ERROR: i32 = -5;
const REPEAT_EOF: i32 = -6;

/// A positive result requests that many bytes. All other results are actions
/// from snd_music.h; the next call supplies the result of that read or seek.
///
/// # Safety
/// Supply exclusive, disjoint fill state, raw ring and end counter. Start
/// with zero requested/rewound and preserve the state between calls. After
/// a successful read `data` must contain at least min(result, requested)
/// initialized bytes disjoint from these outputs. Other steps ignore data.
#[no_mangle]
pub unsafe extern "C" fn hw_bgm_next(f: &mut Fill, out: &mut [SamplePair; MAX_RAW_SAMPLES],
    end: &mut i32, painted: i32, result: i32, data: *const u8) -> i32 {
    policy::next(f, end, painted, result, |f, end, frames, volume| {
        // SAFETY: next submits only whole frames from the reported prefix,
        // capped at the preceding request in the validated stream format.
        unsafe {
            hw_snd_raw(out, end, painted, f.speed, frames, f.rate, f.width, f.channels, data, volume);
        }
    })
}

mod policy {
    #![forbid(unsafe_code)]
    use super::*;

    impl Search {
        fn accepts(&self, h: &Handler, extension: &[u8], suffix: &[u8]) -> bool {
            h.available == 1 && match self.kind {
                DIRECT => extension.is_empty() || extension.eq_ignore_ascii_case(suffix),
                NAMED => self.external != 0 || matches!(h.codec, DRIVER | MID),
                PACK | MENU => matches!(h.codec, VORBIS | MP3),
                _ => h.codec & CD_RIPS != 0,
            }
        }

        fn folders(&self) -> i32 {
            match self.kind {
                NAMED => 1 + self.ndirs,
                RIP => 2 + self.ndirs,
                _ => 1,
            }
        }

        // Flat file, campaign pack (numbered tracks only), loose subfolders.
        // Never borrow a different campaign's rip.
        fn path(&mut self, codec: u32, folder: i32, name: &[u8], suffix: Option<&[u8]>) -> bool {
            let campaign: &[u8] = if self.portal != 0 { b"portal" } else { b"hexen2" };
            let sub: &[u8] = if self.kind == PACK || (self.kind == RIP && folder == 1) {
                campaign
            } else if folder == 0 {
                b""
            } else {
                let index = folder - if self.kind == RIP { 2 } else { 1 };
                let row = &self.subdirs[index as usize];
                let sub = row.split(|&b| b == 0).next().unwrap();
                if self.kind == RIP && (sub.eq_ignore_ascii_case(b"portal") || sub.eq_ignore_ascii_case(b"hexen2")) {
                    return false;
                }
                sub
            };
            write_path(&mut self.path, self.kind, self.track, codec, sub, name, suffix);
            self.codec = codec;
            true
        }
    }

    // As in q_snprintf, truncate the entire byte path at MAX_QPATH - 1.
    fn write_path(path: &mut [u8; 64], kind: i32, track: i32, codec: u32,
        sub: &[u8], name: &[u8], suffix: Option<&[u8]>) {
        let mut used = 0;
        let mut append = |s: &[u8]| {
            let n = s.len().min(63 - used);
            path[used..used + n].copy_from_slice(&s[..n]);
            used += n;
        };
        if kind == QUAKE { append(b"quake/"); }
        append(if matches!(codec, DRIVER | MID) { b"midi/" } else { b"music/" });
        if !sub.is_empty() { append(sub); append(b"/"); }
        match kind {
            DIRECT | NAMED => append(name),
            MENU => append(b"menu"),
            _ => {
                let n = track as u8;
                append(b"track");
                if n >= 100 { append(&[b'0' + n / 100]); }
                append(&[b'0' + n / 10 % 10, b'0' + n % 10]);
            }
        }
        if let Some(ext) = suffix { append(b"."); append(ext); }
        path[used] = 0;
    }

    #[cfg(feature = "silent_client")]
    pub(super) fn midi_path(name: &[u8]) -> [u8; 64] {
        let explicit = name.rsplit(|&b| b == b'/').next().unwrap().contains(&b'.');
        let mut path = [0; 64];
        write_path(&mut path, DIRECT, 0, DRIVER, b"", name, (!explicit).then_some(b"mid"));
        path
    }

    pub(super) fn search<'a>(s: &mut Search, handlers: &[Handler], id: u32, name: &[u8],
        extension: &[u8], suffix: impl Fn(usize) -> &'a [u8]) -> i32 {
        const SCAN: i32 = 0;
        const PROBED: i32 = 1;
        const TRIED: i32 = 2;
        const RETRIED: i32 = 3;
        let explicit = !extension.is_empty();
        if s.stage == RETRIED { return MISS; }
        if s.stage == TRIED {
            s.stage = RETRIED;
            // The winning MIDI driver's file may still play through the codec.
            if s.codec == DRIVER && handlers.iter().any(|h| h.codec == MID && h.available == 1) {
                s.codec = MID;
                return OPEN;
            }
            if s.second != 0 {
                let i = (s.second - 1) as usize;
                s.path(handlers[i].codec, 0, name, Some(suffix(i)));
                return OPEN;
            }
            return MISS;
        }
        if s.stage == PROBED {
            s.stage = SCAN;
            if s.kind == QUAKE && id != 0 { return OPEN; }
            if id != 0 {
                // Menu/campaign packs retry a damaged first choice in the other
                // format. Handler order breaks equal path-ID ties.
                if id > s.priority {
                    if matches!(s.kind, PACK | MENU) { s.second = s.best; }
                    s.best = s.handler + 1;
                    s.best_folder = s.folder - 1;
                    s.priority = id;
                } else if matches!(s.kind, PACK | MENU) {
                    s.second = s.handler + 1;
                }
            }
        }
        while let Some(h) = handlers.get(s.handler as usize) {
            let ext = suffix(s.handler as usize);
            if s.accepts(h, extension, ext) {
                while s.folder < s.folders() {
                    let folder = s.folder;
                    s.folder += 1;
                    if !s.path(h.codec, folder, name, (!explicit).then_some(ext)) { continue; }
                    if s.kind == DIRECT {
                        if explicit { s.stage = TRIED; }
                        return OPEN;
                    }
                    s.stage = PROBED;
                    return PROBE;
                }
                if h.codec == DRIVER && s.best == s.handler + 1 { break; }
            }
            s.folder = 0;
            s.handler += 1;
        }
        if s.best == 0 { return if explicit { UNHANDLED } else { MISS }; }
        let i = (s.best - 1) as usize;
        s.path(handlers[i].codec, s.best_folder, name, Some(suffix(i)));
        s.stage = TRIED;
        OPEN
    }

    pub(super) fn track(quake: i32, remapped: i32, disc: i32, registered: i32, external: i32, pack: i32) -> i32 {
        if quake == 0 && remapped != 0 { return REMAP; }
        if disc != 0 { return DISC; }
        if quake != 0 { return if registered != 0 && external != 0 { QUAKE } else { SKIP }; }
        if registered == 0 { return NO_HANDLERS; }
        if external == 0 { return DISABLED; }
        if pack != 0 { PACK } else { RIP }
    }

    pub(super) fn portal(portals: u32, disconnected: i32, map: u32) -> i32 {
        (portals != 0 && (disconnected != 0 || portals == map)) as i32
    }

    pub(super) fn mode(name: &[u8]) -> i32 {
        if name.eq_ignore_ascii_case(b"midi") { MIDI }
        else if name.eq_ignore_ascii_case(b"cd") { CD }
        else if name.eq_ignore_ascii_case(b"mp3") { MUSIC_PACK }
        else { NONE }
    }

    pub(super) fn map(m: &mut MapMusic, playing: i32) -> i32 {
        if playing != 0 { return MAP_DONE; }
        let cd = m.mode == CD && m.track != 0;
        let named_first = m.mode == MIDI;
        loop {
            m.stage += 1;
            match m.stage {
                1 if !cd => return STOP_DISC,
                2 => return STOP_PLAYER,
                3 if m.mode == NONE || (m.have_name == 0 && m.track == 0) => return MAP_DONE,
                3 if named_first && m.have_name != 0 => return TRY_NAME,
                4 if m.track != 0 => return TRY_TRACK,
                5 if cd => return STOP_DISC,
                6 if !named_first && m.have_name != 0 => return TRY_NAME,
                7 => return FAILED,
                _ => (),
            }
        }
    }

    pub(super) fn startup(state: &mut i32, mode: i32, external: i32, volume: f32, update: i32) -> i32 {
        let allowed = mode != NONE && external != 0;
        if update != 0 { return (*state == PLAYING && !allowed) as i32; }
        if *state != PENDING { return 0; }
        *state = DONE;
        (volume > 0.0 && allowed) as i32
    }

    pub(super) fn looping(current: i32, arg: &[u8]) -> i32 {
        if arg == b"0" || arg.eq_ignore_ascii_case(b"off") { 0 }
        else if arg == b"1" || arg.eq_ignore_ascii_case(b"on") { 1 }
        else if arg.eq_ignore_ascii_case(b"toggle") { (current == 0) as i32 }
        else { current }
    }

    pub(super) fn control(command: i32, status: i32, startup: &mut i32, end: &mut i32) -> i32 {
        match command {
            0 => {
                *startup = DONE;
                // Synth drivers and codecs share the raw ring. Flush either tail.
                *end = 0;
                -1
            }
            1 if status == STREAM_PLAY => STREAM_PAUSE,
            2 if status == STREAM_PAUSE => STREAM_PLAY,
            _ => status,
        }
    }

    pub(super) fn next(f: &mut Fill, end: &mut i32, painted: i32, result: i32,
        submit: impl FnOnce(&Fill, &mut i32, i32, f32)) -> i32 {
        let volume = if f.codec == MID { f.midi } else { f.music };
        if f.requested == 0 {
            if volume <= 0.0 { *end = 0; return FILLED; }
            if f.status != STREAM_PLAY { return FILLED; }
            if f.rate <= 0 || f.speed <= 0 || !matches!(f.width, 1 | 2) || !matches!(f.channels, 1 | 2) {
                return BAD_FORMAT;
            }
            *end = (*end).max(painted);
        } else if f.requested == REWIND {
            if result != 0 { return SEEK_ERROR; }
            f.rewound = 1;
        } else if result < 0 {
            return READ_ERROR;
        } else if result == 0 {
            if f.looping == 0 { return FINISH; }
            if f.rewound != 0 { return REPEAT_EOF; }
            f.requested = REWIND;
            return REWIND;
        } else {
            let before = *end;
            let frames = result.min(f.requested) / (f.width * f.channels);
            submit(f, end, frames, volume);
            f.rewound = 0;
            if *end == before { return FILLED; }
        }
        // 8192 * 384000 overflows i32. Limit the request to complete frames.
        let room = MAX_RAW_SAMPLES as i64 - (*end as i64 - painted as i64);
        if room <= 0 { return FILLED; }
        let frames = room * f.rate as i64 / f.speed as i64;
        let stride = (f.width * f.channels) as i64;
        f.requested = (frames.min(READ_BYTES as i64 / stride) * stride) as i32;
        f.requested
    }
}
