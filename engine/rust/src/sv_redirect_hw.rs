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

use crate::hw_client_state::CS_FREE;
use crate::hw_server_state::SS_DEAD;
use crate::hw_protocol::A2C_PRINT;
use crate::hw_redirect::{RD_CLIENT, RD_NONE, RD_PACKET};
use crate::hw_print_levels::PRINT_HIGH;
use crate::print_flags::{PRINT_DEVEL as DEVEL, PRINT_TERMONLY as TERM_ONLY};
use crate::svc_ops::{SVC_PRINT, SVC_STUFFTEXT};
const PACKET_HEADER: [u8; 5] = [0xff, 0xff, 0xff, 0xff, A2C_PRINT as u8];
const CAPACITY: usize = 8000;

struct Output {
    bytes: [u8; CAPACITY],
    used: usize,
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

mod routing {
    #![forbid(unsafe_code)]

    use super::*;

    impl Output {
        pub(super) fn clear(&mut self) {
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

        pub(super) fn next<'a>(
            &mut self, mode: &mut c_int, out: &mut Output, message: impl FnOnce() -> &'a [u8],
        ) -> Action {
            use Action::*;
            match self.action {
                Start => match self.source {
                    Source::Console if self.suppressed() && self.full_log == 0 => Done,
                    Source::Client if self.level < self.threshold => Done,
                    Source::Command if self.state == SS_DEAD => Done,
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
                Lookup if self.level < self.threshold || self.state == CS_FREE => self.next_client(),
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
}

// Also included at crate scope by the replay host, which initializes Print.
#[deny(unsafe_op_in_unsafe_fn)]
mod ffi {
    use super::*;

    static mut OUTPUT: Output = Output { bytes: [0; CAPACITY], used: 0 };
    #[no_mangle]
    pub static mut sv_redirected: c_int = RD_NONE;

    /// # Safety
    /// Only the server thread may start a redirect, between driver actions
    /// and with no outstanding reader of the accumulated text.
    #[no_mangle]
    pub unsafe extern "C" fn SV_BeginRedirect(mode: c_int) {
        // SAFETY: both globals are exclusively owned by this synchronous driver.
        unsafe { sv_redirected = mode };
        // SAFETY: no text reader or callback can intervene during clear.
        unsafe { (*(&raw mut OUTPUT)).clear() };
    }

    /// # Safety
    /// On the server thread supply a unique initialized C print_call_t with
    /// valid tags. After Format, msg must be a separate, stable C string.
    /// Consume returned text before the next action or redirect mutation.
    #[no_mangle]
    pub unsafe extern "C" fn SvRedirectHw_Next(print: *mut Print, msg: *const c_char) -> Action {
        // SAFETY: the C driver owns a distinct call record per recursive print.
        let p = unsafe { &mut *print };
        // Only redirected prints scan the result (truncation, %c NUL).
        // SAFETY: routing requests msg only after Format, never for End.
        let message = || unsafe { CStr::from_ptr(msg) }.to_bytes();
        // SAFETY: no driver action runs until return. Only this step borrows
        // the two globals and the formatter never aliases either one.
        let (mode, out) = unsafe { (&mut *(&raw mut sv_redirected), &mut *(&raw mut OUTPUT)) };
        p.action = p.next(mode, out, message);
        if matches!(p.action, Action::Text) && matches!(p.source, Source::Console | Source::End) {
            // SAFETY: OUTPUT is static and clear/append leave a trailing NUL.
            p.text = unsafe { (&raw const OUTPUT.bytes).cast() };
        }
        p.action
    }

    /// # Safety
    /// On the server thread supply CAPACITY + 5 writable bytes separate
    /// from OUTPUT. NET_SendPacket can re-enter printing after this snapshot.
    #[no_mangle]
    pub unsafe extern "C" fn SvRedirectHw_Packet(packet: *mut u8) -> c_int {
        // SAFETY: no callback or other writer during the snapshot.
        let out = unsafe { &*(&raw const OUTPUT) };
        let size = out.used + 1;
        // SAFETY: the initialized prefix includes its NUL and fits CAPACITY;
        // both disjoint copies fit the caller's packet including the header.
        unsafe {
            ptr::copy_nonoverlapping(PACKET_HEADER.as_ptr(), packet, PACKET_HEADER.len());
            ptr::copy_nonoverlapping(out.bytes.as_ptr(), packet.add(PACKET_HEADER.len()), size);
        }
        (PACKET_HEADER.len() + size) as c_int
    }
}

pub use ffi::{sv_redirected, SV_BeginRedirect, SvRedirectHw_Next, SvRedirectHw_Packet};
