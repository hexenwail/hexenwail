// SPDX-License-Identifier: GPL-2.0-or-later
// Windows MIDI streaming from midi_win.c, originally (C) Raven Software Corp.
// Few bits from Doom Legacy: Copyright (C) 1998-2000 by DooM Legacy Team.
// Copyright (C) 2006-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::{
    midi::{self, Handle, MidiDriver},
    sequence::{decode, Sequence},
    CON_Printf,
};
use engine_rs::quakefs::{FSHandleC, FS_OpenFileHandle, FS_fclose, FS_fread};
use std::{
    ffi::{c_char, c_void},
    mem::{size_of, MaybeUninit},
    ptr::{self, null_mut},
    sync::atomic::{AtomicU32, Ordering},
};

type Stream = *mut c_void;
#[repr(C, packed)]
struct Header {
    data: *const [u32; 3],
    size: u32,
    used: u32,
    user: usize,
    flags: u32,
    next: *mut Header,
    reserved: usize,
    offset: u32,
    extra: [usize; 8],
}
const SIZE: u32 = size_of::<Header>() as u32;
const _: () = assert!(SIZE == if size_of::<usize>() == 8 { 112 } else { 64 });
#[link(name = "winmm")]
extern "system" {
    fn midiStreamOpen(
        stream: *mut Stream,
        device: *mut u32,
        count: u32,
        callback: unsafe extern "system" fn(Stream, u32, usize, usize, usize),
        instance: usize,
        flags: u32,
    ) -> u32;
    fn midiStreamProperty(stream: Stream, data: *mut [u32; 2], mode: u32) -> u32;
    fn midiStreamOut(stream: Stream, h: *mut Header, len: u32) -> u32;
    fn midiStreamPause(stream: Stream) -> u32;
    fn midiStreamRestart(stream: Stream) -> u32;
    fn midiStreamStop(stream: Stream) -> u32;
    fn midiStreamClose(stream: Stream) -> u32;
    fn midiOutPrepareHeader(stream: Stream, h: *mut Header, len: u32) -> u32;
    fn midiOutUnprepareHeader(stream: Stream, h: *mut Header, len: u32) -> u32;
    fn midiOutReset(stream: Stream) -> u32;
    fn midiOutShortMsg(stream: Stream, msg: u32) -> u32;
}
extern "C" {
    static safemode: i32;
    fn COM_CheckParm(arg: *const c_char) -> i32;
}
const N: usize = 5;
const EMPTY: u32 = 128;
// WinMM owns prepared headers until they are returned. Its callback only
// publishes atomic notifications. All allocation, console I/O, controller
// changes, resubmission and teardown run on the client thread.
static DONE: AtomicU32 = AtomicU32::new(0);
static VOLUME: [AtomicU32; 16] = [const { AtomicU32::new(EMPTY) }; 16];
static mut HEADERS: [Header; N] = unsafe { std::mem::zeroed() };
static mut DEVICE: Stream = null_mut();
static mut SONG: Option<Sequence> = None;
static mut INDEX: usize = 0;
static mut PREPARED: u32 = 0;
static mut GAIN: [u32; 16] = [100; 16];
static mut PAUSED: bool = false;

unsafe extern "system" fn notify(_: Stream, kind: u32, _: usize, param: usize, _: usize) {
    let h = param as *const Header;
    match kind {
        0x3c9 => {
            DONE.fetch_or(1 << (*h).user, Ordering::Release);
        } // MOM_DONE
        0x3ca => {
            // MOM_POSITIONCB: CC7 only, as tagged by sequence::decode.
            let offset = (*h).offset as usize;
            if offset + 12 <= (*h).used as usize {
                let msg = (*h).data.byte_add(offset).read_unaligned()[2];
                VOLUME[(msg & 15) as usize].store((msg >> 16) & 127, Ordering::Release);
            }
        }
        _ => (),
    }
}
unsafe fn check(code: u32) -> bool {
    if code != 0 {
        CON_Printf(2, c"MIDI: WinMM error %u\n".as_ptr(), code);
    }
    code == 0
}
unsafe fn connect() -> bool {
    if !DEVICE.is_null() {
        return true;
    }
    let mut id = u32::MAX;
    let mut stream = null_mut();
    if !check(midiStreamOpen(&mut stream, &mut id, 1, notify, 0, 0x30000)) {
        return false;
    }
    DEVICE = stream;
    true
}
unsafe fn release(i: usize) -> bool {
    let bit = 1 << i;
    if PREPARED & bit != 0 {
        if !check(midiOutUnprepareHeader(DEVICE, &raw mut HEADERS[i], SIZE)) {
            return false;
        }
        PREPARED &= !bit;
    }
    true
}
unsafe extern "C" fn stop(handle: Handle) {
    if !handle.is_null() {
        *handle = null_mut()
    }
    if DEVICE.is_null() {
        return;
    }
    check(midiStreamStop(DEVICE));
    check(midiOutReset(DEVICE));
    for i in 0..N {
        release(i);
    }
    // Never release storage still owned by a failed driver. Retry on next open.
    if PREPARED != 0 || !check(midiStreamClose(DEVICE)) {
        return;
    }
    DEVICE = null_mut();
    SONG = None;
    DONE.store(0, Ordering::Release);
}
unsafe fn submit(i: usize) -> bool {
    let song = (&*(&raw const SONG)).as_ref().unwrap();
    let end = (INDEX + 2048 / 12).min(song.events.len());
    let bytes = ((end - INDEX) * 12) as u32;
    let h = &raw mut HEADERS[i];
    h.write(Header {
        data: song.events.as_ptr().add(INDEX),
        size: bytes,
        used: bytes,
        user: i,
        ..std::mem::zeroed()
    });
    if !check(midiOutPrepareHeader(DEVICE, h, SIZE)) {
        return false;
    }
    PREPARED |= 1 << i;
    INDEX = end;
    check(midiStreamOut(DEVICE, h, SIZE))
}
unsafe fn volume(i: usize, level: f32) {
    let value = GAIN[i] * (level * 1000.) as u32 / 1000;
    check(midiOutShortMsg(DEVICE, 0x7b0 | i as u32 | (value << 16)));
}
unsafe extern "C" fn set_volume(_: Handle, level: f32) {
    for i in 0..16 {
        volume(i, level)
    }
}
unsafe extern "C" fn advance(handle: Handle) {
    for (i, slot) in VOLUME.iter().enumerate() {
        let v = slot.swap(EMPTY, Ordering::Acquire);
        if v != EMPTY {
            GAIN[i] = v;
            volume(i, midi::volume());
        }
    }
    let done = DONE.swap(0, Ordering::Acquire);
    for i in 0..N {
        if done & (1 << i) == 0 {
            continue;
        }
        if !release(i) {
            stop(handle);
            return;
        }
        let count = (&*(&raw const SONG)).as_ref().unwrap().events.len();
        if INDEX == count {
            if PREPARED != 0 {
                continue;
            }
            if midi::bgmloop == 0 {
                stop(handle);
                return;
            }
            INDEX = 0;
        }
        if !submit(i) {
            stop(handle);
            return;
        }
    }
    // Refill the whole queue when looping, not just the last returned slot.
    let count = (&*(&raw const SONG)).as_ref().unwrap().events.len();
    for i in 0..N {
        if INDEX == count {
            break;
        }
        if PREPARED & (1 << i) == 0 && !submit(i) {
            stop(handle);
            return;
        }
    }
}
unsafe extern "C" fn pause(_: Handle) {
    if !PAUSED && check(midiStreamPause(DEVICE)) {
        PAUSED = true;
    }
}
unsafe extern "C" fn resume(_: Handle) {
    if PAUSED && check(midiStreamRestart(DEVICE)) {
        PAUSED = false;
    }
}
unsafe extern "C" fn rewind(_: Handle) {
    INDEX = 0;
}
unsafe fn read(fh: &mut FSHandleC, n: usize) -> Option<Sequence> {
    if !fh.data.is_null() {
        return decode(std::slice::from_raw_parts(fh.data, n));
    }
    let mut buf = Vec::<u8>::new();
    buf.try_reserve_exact(n).ok()?;
    if FS_fread(buf.as_mut_ptr().cast(), 1, n, fh) != n {
        return None;
    }
    buf.set_len(n);
    decode(&buf)
}
unsafe extern "C" fn open(path: *const c_char) -> Stream {
    if (&*(&raw const SONG)).is_some() {
        stop(null_mut());
        if !DEVICE.is_null() {
            return null_mut();
        }
    }
    let mut fh = MaybeUninit::uninit();
    let n = FS_OpenFileHandle(path, fh.as_mut_ptr(), null_mut());
    if n < 0 {
        return null_mut();
    }
    let mut fh = fh.assume_init();
    let song = read(&mut fh, n as usize);
    FS_fclose(&mut fh);
    let Some(song) = song else { return null_mut() };
    if !connect()
        || !check(midiStreamProperty(
            DEVICE,
            &mut [8, song.division],
            0x80000001,
        ))
    {
        return null_mut();
    }
    let count = song.events.len();
    SONG = Some(song);
    INDEX = 0;
    PAUSED = true;
    GAIN = [100; 16];
    for slot in &VOLUME {
        slot.store(EMPTY, Ordering::Relaxed)
    }
    for i in 0..N {
        if INDEX == count {
            break;
        }
        if !submit(i) {
            stop(null_mut());
            return null_mut();
        }
    }
    let level = midi::volume();
    set_volume(null_mut(), level);
    if level > 0. {
        resume(null_mut());
        if PAUSED {
            stop(null_mut());
            return null_mut();
        }
    }
    DEVICE
}
static mut DRIVER: MidiDriver = MidiDriver {
    available: 0,
    desc: c"midiStream for Windows".as_ptr(),
    initialize: MIDI_Init,
    shutdown: MIDI_Cleanup,
    open,
    advance,
    rewind,
    close: stop,
    pause,
    resume,
    set_volume,
    next: null_mut(),
};
#[no_mangle]
unsafe extern "C" fn MIDI_Init() -> i32 {
    if DRIVER.available != 0 {
        return 1;
    }
    if safemode != 0
        || [c"-nomidi", c"-nosound", c"-s"]
            .iter()
            .any(|k| COM_CheckParm(k.as_ptr()) != 0)
        || !connect()
    {
        return 0;
    }
    DRIVER.available = 1;
    midi::BGM_RegisterMidiDRV((&raw mut DRIVER).cast());
    CON_Printf((3 << 8) | 4 | 8, c"MIDI: %s\n".as_ptr(), DRIVER.desc);
    1
}
#[no_mangle]
unsafe extern "C" fn MIDI_Cleanup() {
    DRIVER.available = 0;
    stop(null_mut())
}
