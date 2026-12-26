// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld server print routing and framing, from hexenworld/server/sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// One synchronous redirect belongs to the single server thread. C owns each
// call's formatting buffer, the packet snapshot and the live client buffers.
// Only the mode (also read by sv_ccmds_hw) and accumulated text persist here.
// No borrow or Rust frame survives a send, engine error or recursive print.

use core::ffi::{c_char, c_int, c_uint, CStr};
use core::ptr;

const RD_NONE: c_int = 0;
const RD_CLIENT: c_int = 1;
const RD_PACKET: c_int = 2;
const TERM_ONLY: c_uint = 1;
const DEVEL: c_uint = 2;
const PRINT_HIGH: c_int = 2;
const SVC_PRINT: c_int = 8;
const SVC_STUFFTEXT: c_int = 9;
const PACKET_HEADER: [u8; 5] = [0xff, 0xff, 0xff, 0xff, b'n']; // A2C_PRINT
const CAPACITY: usize = 8000;

struct Output {
    bytes: [u8; CAPACITY],
    used: usize,
}

impl Output {
    fn clear(&mut self) {
        self.used = 0;
        self.bytes[0] = 0;
    }

    fn append(&mut self, msg: &[u8]) {
        let end = self.used + msg.len().min(CAPACITY - 1 - self.used);
        self.bytes[self.used..end].copy_from_slice(&msg[..end - self.used]);
        self.bytes[end] = 0;
        self.used = end;
    }
}

static mut OUTPUT: Output = Output { bytes: [0; CAPACITY], used: 0 };
#[no_mangle]
pub static mut sv_redirected: c_int = RD_NONE;

#[no_mangle]
pub unsafe extern "C" fn SV_BeginRedirect(mode: c_int) {
    sv_redirected = mode;
    (*(&raw mut OUTPUT)).clear();
}

// Shared only with the C varargs and action driver in sv_send.c.
#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum Source {
    Console,
    Client,
    Broadcast,
    Command,
    End,
}

#[repr(i32)]
#[derive(Clone, Copy)]
pub enum Action {
    Start,
    Format,
    Echo,
    BroadcastEcho,
    Log,
    Lookup,
    Opcode,
    Level,
    Text,
    Packet,
    Done,
}

#[repr(C)]
pub struct Print {
    source: Source,
    action: Action,
    flags: c_uint,
    level: c_int,
    developer: c_int,
    full_log: c_int,
    state: c_int,
    threshold: c_int,
    count: c_int,
    index: c_int,
    byte: c_int,
    text: *const c_char,
}

impl Print {
    fn suppressed(&self) -> bool {
        self.flags & DEVEL != 0 && self.developer == 0
    }

    fn opcode(&mut self) -> Action {
        self.byte = if self.source == Source::Command { SVC_STUFFTEXT } else { SVC_PRINT };
        Action::Opcode
    }

    fn next_client(&mut self) -> Action {
        self.index += 1;
        if self.index < self.count { Action::Lookup } else { Action::Done }
    }

    fn flush(&mut self, mode: &mut c_int, out: &mut Output, msg: &[u8]) -> Action {
        match *mode {
            RD_PACKET => Action::Packet,
            RD_CLIENT => {
                self.level = PRINT_HIGH;
                self.opcode()
            }
            _ => self.flushed(mode, out, msg),
        }
    }

    fn flushed(&self, mode: &mut c_int, out: &mut Output, msg: &[u8]) -> Action {
        // The send can re-enter CON_Printf. Clear only *after* it completes,
        // then append the entire print that would not fit, never a suffix.
        out.clear();
        if self.source == Source::End {
            *mode = RD_NONE;
        } else {
            out.append(msg);
        }
        Action::Done
    }

    fn next<'a>(&mut self, mode: &mut c_int, out: &mut Output, message: impl FnOnce() -> &'a [u8]) -> Action {
        use Action::*;
        match self.action {
            Start => match self.source {
                Source::Console if self.suppressed() && self.full_log == 0 => Done,
                Source::Client if self.level < self.threshold => Done,
                Source::Command if self.state == 0 => Done,
                Source::End => self.flush(mode, out, &[]),
                _ => Format,
            },
            Format => match self.source {
                Source::Client | Source::Command => self.opcode(),
                Source::Broadcast => BroadcastEcho,
                _ if self.suppressed() => Log,
                _ if self.flags & TERM_ONLY != 0 || *mode == RD_NONE => Echo,
                _ => {
                    let msg = message();
                    if out.used + msg.len() >= CAPACITY {
                        return self.flush(mode, out, msg);
                    }
                    out.append(msg);
                    Done
                }
            },
            BroadcastEcho => self.next_client(),
            Echo => Log,
            Lookup if self.level < self.threshold || self.state == 0 => self.next_client(),
            Lookup => self.opcode(),
            // Keep the three independent sizebuf reservations: a recoverable
            // overflow may discard the opcode or both bytes before the text.
            Opcode if self.source != Source::Command => {
                self.byte = self.level;
                Level
            }
            Opcode | Level => Text,
            Text if self.source == Source::Broadcast => self.next_client(),
            Text | Packet if self.source == Source::End => self.flushed(mode, out, &[]),
            Text | Packet if self.source == Source::Console => self.flushed(mode, out, message()),
            _ => Done,
        }
    }
}

/// `msg` is C's formatted string after Format, distinct from OUTPUT even
/// when the pending action writes the accumulated text to a client.
#[no_mangle]
pub unsafe extern "C" fn SvRedirectHw_Next(print: *mut Print, msg: *const c_char) -> Action {
    let p = &mut *print;
    // Only a redirected console print needs to scan the formatted string.
    // The formatter's return value need not be its length (truncation, %c NUL).
    let message = || CStr::from_ptr(msg).to_bytes();
    p.action = p.next(&mut *(&raw mut sv_redirected), &mut *(&raw mut OUTPUT), message);
    if matches!(p.action, Action::Text) && matches!(p.source, Source::Console | Source::End) {
        p.text = (&raw const OUTPUT.bytes).cast();
    }
    p.action
}

/// The caller supplies CAPACITY + 5 writable bytes. Keep the packet separate
/// from OUTPUT: NET_SendPacket may print an error during this very redirect.
#[no_mangle]
pub unsafe extern "C" fn SvRedirectHw_Packet(packet: *mut u8) -> c_int {
    let out = &*(&raw const OUTPUT);
    let size = out.used + 1;
    ptr::copy_nonoverlapping(PACKET_HEADER.as_ptr(), packet, PACKET_HEADER.len());
    ptr::copy_nonoverlapping(out.bytes.as_ptr(), packet.add(PACKET_HEADER.len()), size);
    (PACKET_HEADER.len() + size) as c_int
}
