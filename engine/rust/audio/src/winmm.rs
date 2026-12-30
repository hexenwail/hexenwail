// SPDX-License-Identifier: GPL-2.0-or-later
// Windows MIDI streaming from midi_win.c, originally (C) Raven Software Corp.
// Few bits from Doom Legacy: Copyright (C) 1998-2000 by DooM Legacy Team.
// Copyright (C) 2006-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{
    midi::{self, Handle, MidiDriver},
    sequence::{decode, Sequence},
    CON_Printf,
};
use engine_rs::quakefs::{FSHandleC, FS_OpenFileHandle, FS_fclose, FS_fread};
use std::{
    ffi::{c_char, c_void},
    mem::{size_of, size_of_val, MaybeUninit},
    ptr::{null, null_mut},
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
impl Header {
    const EMPTY: Self = Self {
        data: null(),
        size: 0,
        used: 0,
        user: 0,
        flags: 0,
        next: null_mut(),
        reserved: 0,
        offset: 0,
        extra: [0; 8],
    };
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

mod queue {
    #![forbid(unsafe_code)]

    use std::mem::size_of;

    pub(super) const SLOTS: usize = 5;
    pub(super) const EVENT_BYTES: usize = size_of::<[u32; 3]>();
    const BATCH: usize = 2048 / EVENT_BYTES;

    pub(super) enum Refill {
        Submit,
        Drain,
        Stop,
    }

    pub(super) struct Queue {
        next: usize,
        prepared: u32,
    }

    impl Queue {
        pub(super) const EMPTY: Self = Self { next: 0, prepared: 0 };

        pub(super) fn prepared(&self, slot: usize) -> bool {
            self.prepared & (1 << slot) != 0
        }

        pub(super) fn busy(&self) -> bool {
            self.prepared != 0
        }

        pub(super) fn batch<'a>(&self, events: &'a [[u32; 3]]) -> &'a [[u32; 3]] {
            let remaining = &events[self.next..];
            &remaining[..remaining.len().min(BATCH)]
        }

        pub(super) fn commit(&mut self, slot: usize, count: usize) {
            self.prepared |= 1 << slot;
            self.next += count;
        }

        pub(super) fn release(&mut self, slot: usize) {
            self.prepared &= !(1 << slot);
        }

        pub(super) fn rewind(&mut self) {
            self.next = 0;
        }

        pub(super) fn refill(&mut self, count: usize, looping: impl FnOnce() -> bool) -> Refill {
            if self.exhausted(count) {
                if self.busy() {
                    return Refill::Drain;
                }
                if !looping() {
                    return Refill::Stop;
                }
                // All outstanding headers have been reclaimed.
                self.rewind();
            }
            Refill::Submit
        }

        pub(super) fn exhausted(&self, count: usize) -> bool {
            self.next == count
        }
    }

    pub(super) fn controller(msg: u32) -> (usize, u32) {
        ((msg & 15) as usize, (msg >> 16) & 127)
    }

    pub(super) fn volume_message(channel: usize, gain: u32, level: f32) -> u32 {
        let value = gain * (level * 1000.) as u32 / 1000;
        0x7b0 | channel as u32 | (value << 16)
    }
}

use queue::{Queue, Refill, EVENT_BYTES, SLOTS};

const EMPTY: u32 = 128;
// The callback can run during a WinMM call. Keep both its notifications and
// the stable header storage outside the exclusively borrowed client state.
static DONE: AtomicU32 = AtomicU32::new(0);
static VOLUME: [AtomicU32; 16] = [const { AtomicU32::new(EMPTY) }; 16];
static mut HEADERS: [Header; SLOTS] = [const { Header::EMPTY }; SLOTS];

/// # Safety
/// For MOM_DONE and MOM_POSITIONCB, WinMM must supply our submitted MIDIHDR
/// in `param`, with its immutable event storage live through this notification.
unsafe extern "system" fn notify(_: Stream, kind: u32, _: usize, param: usize, _: usize) {
    let h = param as *const Header;
    match kind {
        0x3c9 => {
            // SAFETY: MOM_DONE returns a submitted slot. Read its index before
            // publishing completion; the client can recycle it immediately.
            let slot = unsafe { (*h).user };
            DONE.fetch_or(1 << slot, Ordering::Release);
        }
        0x3ca => {
            // SAFETY: MOM_POSITIONCB supplies the current byte offset in this
            // still-queued header. Copy packed fields without taking references.
            let (offset, used, data) = unsafe { ((*h).offset as usize, (*h).used as usize, (*h).data) };
            if offset.checked_add(EVENT_BYTES).is_some_and(|end| end <= used) {
                // SAFETY: the entire event lies within the submitted byte count.
                let msg = unsafe { data.byte_add(offset).read_unaligned() }[2];
                // Only CC7 is tagged for position callbacks by sequence::decode.
                let (channel, value) = queue::controller(msg);
                VOLUME[channel].store(value, Ordering::Release);
            }
        }
        _ => (),
    }
}

// The sole client-thread owner. The event Vec is never resized or replaced
// while WinMM has a prepared header pointing into it.
struct Device {
    stream: Stream,
    song: Option<Sequence>,
    queue: Queue,
    gain: [u32; 16],
    paused: bool,
}

static mut DEVICE: Device = Device {
    stream: null_mut(),
    song: None,
    queue: Queue::EMPTY,
    gain: [100; 16],
    paused: false,
};

impl Device {
    fn check(&self, code: u32) -> bool {
        if code != 0 {
            // SAFETY: client-thread console, with one unsigned argument for %u.
            unsafe { CON_Printf(2, c"MIDI: WinMM error %u\n".as_ptr(), code) };
        }
        code == 0
    }

    fn connect(&mut self) -> bool {
        if !self.stream.is_null() {
            return true;
        }
        let mut id = u32::MAX;
        let mut stream = null_mut();
        // SAFETY: one writable device ID and output handle; notify is a static
        // CALLBACK_FUNCTION with the system ABI and no borrowed instance data.
        let code = unsafe { midiStreamOpen(&mut stream, &mut id, 1, notify, 0, 0x30000) };
        if !self.check(code) {
            return false;
        }
        self.stream = stream;
        true
    }

    fn release(&mut self, slot: usize) -> bool {
        if self.queue.prepared(slot) {
            // SAFETY: this exact static header was prepared on the live stream.
            // A failure leaves the slot and backing events owned by WinMM.
            let code = unsafe { midiOutUnprepareHeader(self.stream, &raw mut HEADERS[slot], SIZE) };
            if !self.check(code) {
                return false;
            }
            self.queue.release(slot);
        }
        true
    }

    fn stop(&mut self) {
        if self.stream.is_null() {
            return;
        }
        // SAFETY: stop and reset the open stream before reclaiming any headers.
        self.check(unsafe { midiStreamStop(self.stream) });
        // SAFETY: stop does not close the handle; reset returns outstanding buffers.
        self.check(unsafe { midiOutReset(self.stream) });
        for slot in 0..SLOTS {
            self.release(slot);
        }
        // SAFETY: close only after successful unprepares. Retain storage and
        // retry on the next open if unprepare or close fails.
        if self.queue.busy() || !self.check(unsafe { midiStreamClose(self.stream) }) {
            return;
        }
        self.stream = null_mut();
        self.song = None;
        DONE.store(0, Ordering::Release);
    }

    fn submit(&mut self, slot: usize) -> bool {
        let events = self.queue.batch(&self.song.as_ref().unwrap().events);
        let bytes = size_of_val(events) as u32;
        let header = Header {
            data: events.as_ptr(),
            size: bytes,
            used: bytes,
            user: slot,
            ..Header::EMPTY
        };
        // SAFETY: only a free slot is submitted. Write just that slot (not a
        // borrow of other WinMM-owned headers) and prepare it on the open
        // stream with a nonempty batch borrowed from the retained song.
        let (h, code) = unsafe {
            let h = &raw mut HEADERS[slot];
            h.write(header);
            (h, midiOutPrepareHeader(self.stream, h, SIZE))
        };
        if !self.check(code) {
            return false;
        }
        self.queue.commit(slot, events.len());
        // SAFETY: this header is now prepared, even if queueing it fails.
        self.check(unsafe { midiStreamOut(self.stream, h, SIZE) })
    }

    fn fill(&mut self) -> bool {
        let count = self.song.as_ref().unwrap().events.len();
        for slot in 0..SLOTS {
            if self.queue.exhausted(count) {
                break;
            }
            if !self.queue.prepared(slot) && !self.submit(slot) {
                return false;
            }
        }
        true
    }

    fn volume(&self, channel: usize, level: f32) {
        let msg = queue::volume_message(channel, self.gain[channel], level);
        // SAFETY: volume is sent only on the open stream; CC7 has no payload pointer.
        self.check(unsafe { midiOutShortMsg(self.stream, msg) });
    }

    fn set_volume(&self, level: f32) {
        for channel in 0..16 {
            self.volume(channel, level);
        }
    }

    fn advance(&mut self) -> bool {
        for (i, slot) in VOLUME.iter().enumerate() {
            let v = slot.swap(EMPTY, Ordering::Acquire);
            if v != EMPTY {
                self.gain[i] = v;
                // SAFETY: the client thread owns both MIDI volume cvars.
                self.volume(i, unsafe { midi::volume() });
            }
        }
        let done = DONE.swap(0, Ordering::Acquire);
        for slot in 0..SLOTS {
            if done & (1 << slot) == 0 {
                continue;
            }
            if !self.release(slot) {
                return false;
            }
            let count = self.song.as_ref().unwrap().events.len();
            // SAFETY: only the client thread updates the loop setting.
            match self.queue.refill(count, || unsafe { midi::bgmloop != 0 }) {
                Refill::Drain => continue,
                Refill::Stop => return false,
                Refill::Submit => {
                    if !self.submit(slot) {
                        return false;
                    }
                }
            }
        }
        // Refill the whole queue when looping, not just the last returned slot.
        self.fill()
    }

    fn resume(&mut self) {
        // SAFETY: only a connected, paused song can be resumed.
        if self.paused && self.check(unsafe { midiStreamRestart(self.stream) }) {
            self.paused = false;
        }
    }

    fn play(&mut self, song: Sequence) -> Stream {
        if !self.connect() {
            return null_mut();
        }
        // SAFETY: the stream is open and MIDIPROPTIMEDIV is two DWORDs,
        // consumed synchronously before any headers are prepared.
        let code = unsafe { midiStreamProperty(self.stream, &mut [8, song.division], 0x80000001) };
        if !self.check(code) {
            return null_mut();
        }
        self.song = Some(song);
        self.queue = Queue::EMPTY;
        self.paused = true;
        self.gain = [100; 16];
        for slot in &VOLUME {
            slot.store(EMPTY, Ordering::Relaxed);
        }
        if !self.fill() {
            self.stop();
            return null_mut();
        }
        // SAFETY: opening runs on the client thread with initialized MIDI cvars.
        let level = unsafe { midi::volume() };
        self.set_volume(level);
        if level > 0. {
            self.resume();
            if self.paused {
                self.stop();
                return null_mut();
            }
        }
        self.stream
    }
}

/// # Safety
/// Run on the client thread without reentry. `handle` is null or writable
/// storage for the caller's opaque stream handle, disjoint from DEVICE.
unsafe extern "C" fn stop(handle: Handle) {
    if !handle.is_null() {
        // SAFETY: the caller supplies a writable handle slot.
        unsafe { *handle = null_mut() };
    }
    // SAFETY: exclusive client access; notify never borrows DEVICE.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    device.stop();
}

/// # Safety
/// Called serially on the client thread for a live song with the BGM gain.
unsafe extern "C" fn set_volume(_: Handle, level: f32) {
    // SAFETY: the client owns this live stream during the callback.
    let device = unsafe { &*(&raw const DEVICE) };
    device.set_volume(level);
}

/// # Safety
/// Called serially on the client thread for an open song; `handle` must
/// satisfy `stop` in case of an error or one-shot completion.
unsafe extern "C" fn advance(handle: Handle) {
    // SAFETY: only this client callback accesses DEVICE, not notify.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    if !device.advance() {
        // SAFETY: the device borrow ended and the handle can be cleared.
        unsafe { stop(handle) };
    }
}

/// # Safety
/// Called serially on the client thread for an open song.
unsafe extern "C" fn pause(_: Handle) {
    // SAFETY: the client exclusively controls the active stream.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    // SAFETY: this live handle is not closed until stop.
    if !device.paused && device.check(unsafe { midiStreamPause(device.stream) }) {
        device.paused = true;
    }
}

/// # Safety
/// Called serially on the client thread for an open song.
unsafe extern "C" fn resume(_: Handle) {
    // SAFETY: the client exclusively controls the active stream.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    device.resume();
}

/// # Safety
/// Called serially on the client thread for an open song.
unsafe extern "C" fn rewind(_: Handle) {
    // SAFETY: only the client accesses the queue cursor, not notify.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    device.queue.rewind();
}

/// # Safety
/// `fh` is a freshly opened, exclusive VFS handle of exactly `n` bytes.
unsafe fn read(fh: &mut FSHandleC, n: usize) -> Option<Sequence> {
    if !fh.data.is_null() {
        // SAFETY: the inflated archive member stays live until FS_fclose.
        return decode(unsafe { std::slice::from_raw_parts(fh.data, n) });
    }
    let mut buf = Vec::<u8>::new();
    buf.try_reserve_exact(n).ok()?;
    // SAFETY: the exclusive handle reads at most n bytes into reserved storage.
    if unsafe { FS_fread(buf.as_mut_ptr().cast(), 1, n, fh) } != n {
        return None;
    }
    // SAFETY: the successful byte read initialized exactly n elements.
    unsafe { buf.set_len(n) };
    decode(&buf)
}

/// # Safety
/// Run on the client thread without reentry, with the VFS initialized and
/// `path` pointing to a readable NUL-terminated name for this call.
unsafe extern "C" fn open(path: *const c_char) -> Stream {
    // SAFETY: the client owns the device; notify touches only headers and atomics.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    if device.song.is_some() {
        device.stop();
        if !device.stream.is_null() {
            return null_mut();
        }
    }
    let mut fh = MaybeUninit::uninit();
    // SAFETY: valid path and writable handle output, no path ID requested.
    let n = unsafe { FS_OpenFileHandle(path, fh.as_mut_ptr(), null_mut()) };
    if n < 0 {
        return null_mut();
    }
    // SAFETY: success initialized fh, and n is its exact byte length.
    let song = unsafe { read(fh.assume_init_mut(), n as usize) };
    // SAFETY: decode owns its events; there are no further file borrows.
    unsafe { FS_fclose(fh.as_mut_ptr()) };
    let Some(song) = song else { return null_mut() };
    device.play(song)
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

/// # Safety
/// Called serially by the client with command-line, console and MIDI registry
/// initialized. The registry must not already link an unavailable DRIVER.
#[no_mangle]
unsafe extern "C" fn MIDI_Init() -> i32 {
    // SAFETY: driver availability and registration are client-thread only.
    if unsafe { DRIVER.available } != 0 {
        return 1;
    }
    // SAFETY: startup flags and arguments are initialized; keys are C literals.
    if unsafe { safemode } != 0
        || [c"-nomidi", c"-nosound", c"-s"]
            .iter()
            .any(|k| unsafe { COM_CheckParm(k.as_ptr()) } != 0)
    {
        return 0;
    }
    // SAFETY: the client exclusively owns device connection and registration.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    if !device.connect() {
        return 0;
    }
    // SAFETY: register the static descriptor once, then print its static C name.
    unsafe {
        DRIVER.available = 1;
        midi::BGM_RegisterMidiDRV((&raw mut DRIVER).cast());
        CON_Printf((3 << 8) | 4 | 8, c"MIDI: %s\n".as_ptr(), DRIVER.desc);
    }
    1
}

/// # Safety
/// Run serially on the client thread after BGM stops using the stream.
#[no_mangle]
unsafe extern "C" fn MIDI_Cleanup() {
    // SAFETY: the registry is quiescent and the client owns the device.
    unsafe { DRIVER.available = 0 };
    // SAFETY: the client has exclusive device access, even during WinMM reset.
    let device = unsafe { &mut *(&raw mut DEVICE) };
    device.stop();
}
