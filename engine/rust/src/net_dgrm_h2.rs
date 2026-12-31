// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II datagram data path from engine/hexen2/net_dgrm.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The data and control paths share packet storage on the engine thread.
// Never hold a Rust borrow of shared storage across a driver callback.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::server_client_h2::{is_js19, sv_protocol};
use crate::net_bsd_h2::NetLandriver;
use crate::net_loop_h2::{QSockAddr, QSocket, MAX_DATAGRAM, MAX_DATAGRAM_OLD, NET_MAXMESSAGE};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int, CStr};
use core::mem::{offset_of, size_of};

#[cfg(feature = "net_dgrm_control")]
#[path = "net_dgrm_control.rs"]
pub(crate) mod control;

const HEADER: usize = 8;
const LENGTH_MASK: u32 = 0xffff;
const DATA: u32 = 0x0001_0000;
const ACK: u32 = 0x0002_0000;
const EOM: u32 = 0x0008_0000;
const UNRELIABLE: u32 = 0x0010_0000;
const CTL: u32 = 0x8000_0000;
use crate::print_flags::PRINT_DEVEL;

// h2_dgram_state_t: only the prefix up to packets_sent goes on the wire.
#[repr(C)]
struct DatagramState {
    length: u32,
    sequence: u32,
    data: [u8; MAX_DATAGRAM],
    packets_sent: u32,
    packets_resent: u32,
    packets_received: u32,
    duplicates: u32,
    short_packets: u32,
    dropped: u32,
}

// The driver may cast the result to sockaddr_in, not just qsockaddr.
#[repr(align(4))]
struct ReadAddr(QSockAddr);

const _: () = {
    assert!(offset_of!(DatagramState, packets_sent) == HEADER + MAX_DATAGRAM);
    assert!(size_of::<DatagramState>() == HEADER + MAX_DATAGRAM + 24);
    assert!(offset_of!(QSocket, receive_sequence) - offset_of!(QSocket, send_message) == NET_MAXMESSAGE);
    assert!(offset_of!(QSocket, addr) - offset_of!(QSocket, receive_message) == NET_MAXMESSAGE);
    #[cfg(all(windows, target_pointer_width = "64"))]
    {
        assert!(offset_of!(QSocket, socket) == 56);
        assert!(offset_of!(QSocket, ack_sequence) == 72);
    }
};

#[cfg(feature = "sizebuf")]
use crate::sizebuf::{SZ_Clear, SZ_Write};
#[cfg(not(feature = "sizebuf"))]
extern "C" {
    fn SZ_Clear(buf: *mut SizeBufC);
    fn SZ_Write(buf: *mut SizeBufC, data: *const core::ffi::c_void, len: c_int);
}

#[no_mangle]
static mut h2_dgram: DatagramState = DatagramState {
    length: 0, sequence: 0, data: [0; MAX_DATAGRAM],
    packets_sent: 0, packets_resent: 0, packets_received: 0,
    duplicates: 0, short_packets: 0, dropped: 0,
};

#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
use crate::net_bsd_h2::net_landrivers;
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    static mut net_landrivers: NetLandriver;
}

/// # Safety
/// `index` must select a live LAN driver in the target's table.
unsafe fn driver(index: c_int) -> *mut NetLandriver {
    // SAFETY: C declares the first entry here, but the owner provides the table.
    unsafe { (&raw mut net_landrivers).cast::<NetLandriver>().add(index as usize) }
}

/// # Safety
/// The engine thread owns the active socket and initialized LAN driver.
/// `len` bytes are ready in the shared packet, and `to` is a live aligned address.
unsafe fn write_packet(sock: *mut QSocket, len: c_int, to: *mut QSockAddr) -> c_int {
    // SAFETY: snapshot the live socket's dispatch fields, not a table borrow.
    let (write, id) = unsafe { ((*driver((*sock).landriver)).write.unwrap(), (*sock).socket) };
    // SAFETY: the driver consumes the indicated prefix and destination synchronously.
    unsafe { write(id, (&raw mut h2_dgram).cast(), len, to) }
}

/// # Safety
/// Both addresses must remain readable through the engine's diagnostic calls.
unsafe fn report_addresses(expected: *const QSockAddr, received: *const QSockAddr) {
    for (label, addr) in [(c"Expected: %s\n", expected), (c"Received: %s\n", received)] {
        // SAFETY: the socket and aligned read address each contain 16 initialized bytes.
        let text = wire::hex(unsafe { &*addr });
        // SAFETY: both formats take a single NUL-terminated string, consumed now.
        unsafe { CON_Printf(0, label.as_ptr(), text.as_ptr()) };
    }
}

extern "C" {
    static h2_dgram_debug: c_int;
    static mut net_time: f64;
    static mut net_message: SizeBufC;
    #[cfg(not(feature = "h2ded_target"))]
    static mut cl_protocol: c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

enum Send { First, Next, Resend }

#[forbid(unsafe_code)]
mod wire {
    use super::*;

    pub(super) fn hex(addr: &QSockAddr) -> [u8; 33] {
        const HEX: &[u8; 16] = b"0123456789abcdef";
        let mut text = [0; 33];
        for (i, &byte) in addr.storage.iter().enumerate() {
            text[i * 2] = HEX[(byte >> 4) as usize];
            text[i * 2 + 1] = HEX[(byte & 15) as usize];
        }
        text
    }

    pub(super) fn encode(packet: &mut DatagramState, flags: u32, seq: u32, bytes: &[u8]) -> c_int {
        let total = HEADER + bytes.len();
        packet.length = (flags | total as u32).to_be();
        packet.sequence = seq.to_be();
        packet.data[..bytes.len()].copy_from_slice(bytes);
        total as c_int
    }

    // The sequence and pending flags advance even when Write fails.
    pub(super) fn fragment(packet: &mut DatagramState, sock: &mut QSocket, kind: &Send, width: usize) -> c_int {
        let remaining = sock.send_message_length as usize;
        let len = remaining.min(width);
        let flags = if len == remaining { DATA | EOM } else { DATA };
        let mut seq = sock.send_sequence;
        if matches!(kind, Send::Resend) {
            seq = seq.wrapping_sub(1);
        } else {
            sock.send_sequence = seq.wrapping_add(1);
        }
        let total = encode(packet, flags, seq, &sock.send_message[..len]);
        if matches!(kind, Send::First) {
            sock.can_send = 0;
        } else {
            sock.send_next = 0;
        }
        total
    }

    pub(super) fn acknowledge(sock: &mut QSocket, seq: u32, width: usize) -> Result<(), &'static CStr> {
        if seq != sock.send_sequence.wrapping_sub(1) {
            return Err(c"Stale ACK received\n");
        }
        if seq != sock.ack_sequence {
            return Err(c"Duplicate ACK received\n");
        }
        sock.ack_sequence = seq.wrapping_add(1);
        let remaining = (sock.send_message_length as usize).saturating_sub(width);
        sock.send_message_length = remaining as c_int;
        if remaining != 0 {
            sock.send_message.copy_within(width..width + remaining, 0);
            sock.send_next = 1;
        } else {
            sock.can_send = 1;
        }
        Ok(())
    }

    pub(super) enum Packet {
        Unreliable(u32, usize),
        Ack(u32),
        Data { seq: u32, len: usize, end: bool },
        Ignore,
    }

    pub(super) fn decode(packet: &mut DatagramState, n: c_int) -> Packet {
        if n < HEADER as c_int {
            packet.short_packets = packet.short_packets.wrapping_add(1);
            return Packet::Ignore;
        }
        let flags = u32::from_be(packet.length);
        if flags & CTL != 0 {
            return Packet::Ignore;
        }
        // Never consume stale scratch bytes. Extra trailing bytes are ignored.
        let total = (flags & LENGTH_MASK) as usize;
        if total < HEADER || total > n as usize || total > HEADER + MAX_DATAGRAM {
            packet.short_packets = packet.short_packets.wrapping_add(1);
            return Packet::Ignore;
        }
        let len = total - HEADER;
        let seq = u32::from_be(packet.sequence);
        packet.packets_received = packet.packets_received.wrapping_add(1);
        if flags & UNRELIABLE != 0 {
            Packet::Unreliable(seq, len)
        } else if flags & ACK != 0 {
            Packet::Ack(seq)
        } else if flags & DATA != 0 {
            Packet::Data { seq, len, end: flags & EOM != 0 }
        } else {
            Packet::Ignore
        }
    }

    pub(super) fn fits(sock: &QSocket, seq: u32, len: usize) -> bool {
        seq != sock.receive_sequence || sock.receive_message_length as usize <= NET_MAXMESSAGE - len
    }

    pub(super) fn append(sock: &mut QSocket, packet: &DatagramState, len: usize) {
        let used = sock.receive_message_length as usize;
        sock.receive_message[used..used + len].copy_from_slice(&packet.data[..len]);
        sock.receive_message_length += len as c_int;
    }
}

/// # Safety
/// Call on the engine thread with live protocol globals and the current socket.
unsafe fn fragment_size(_sock: *const QSocket) -> usize {
    // A listen server's peer need not speak the local client's protocol.
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: the engine owns both protocol settings and the local connection.
    let protocol = unsafe {
        if _sock.cast_mut().cast() == crate::client_static::cls.netcon { cl_protocol } else { sv_protocol }
    };
    #[cfg(feature = "h2ded_target")]
    // SAFETY: the dedicated server owns the protocol setting.
    let protocol = unsafe { sv_protocol };
    // SAFETY: is_js19 also reads the live server's compatibility flag.
    if unsafe { is_js19(protocol) } { MAX_DATAGRAM_OLD } else { MAX_DATAGRAM }
}

/// # Safety
/// The engine's debug flag and fatal error handler must be available.
unsafe fn valid_length(len: c_int, max: usize, name: &CStr) -> bool {
    // SAFETY: immutable target build flag.
    if unsafe { h2_dgram_debug } != 0 {
        if len == 0 {
            // SAFETY: the format takes one live C string.
            unsafe { Sys_Error(c"%s: zero length message".as_ptr(), name.as_ptr()) };
        }
        if len > max as c_int {
            // SAFETY: arguments match the string and unsigned length specifiers.
            unsafe { Sys_Error(c"%s: message too big: %u".as_ptr(), name.as_ptr(), len as u32) };
        }
    }
    // Even without DEBUG_BUILD, never copy beyond the fixed backing store.
    (len as usize) <= max
}

/// # Safety
/// As for `Datagram_CanSendMessage`, with a queued reliable message.
unsafe fn send_fragment(sock: *mut QSocket, kind: Send) -> c_int {
    // SAFETY: socket and scratch are distinct and exclusive until the write.
    let width = unsafe { fragment_size(sock) };
    // SAFETY: both are initialized; the borrows end before driver dispatch.
    let total = wire::fragment(unsafe { &mut *(&raw mut h2_dgram) }, unsafe { &mut *sock }, &kind, width);
    // SAFETY: the encoder produced exactly `total` bytes for this peer.
    if unsafe { write_packet(sock, total, &raw mut (*sock).addr) } == -1 {
        return -1;
    }
    // SAFETY: the active socket survives Write; sample the clock after it returns.
    unsafe { (*sock).last_send_time = net_time };
    // SAFETY: only this engine thread updates the shared counters.
    let packet = unsafe { &mut *(&raw mut h2_dgram) };
    if matches!(kind, Send::Resend) {
        packet.packets_resent = packet.packets_resent.wrapping_add(1);
    } else {
        packet.packets_sent = packet.packets_sent.wrapping_add(1);
    }
    1
}

/// # Safety
/// Uphold `Datagram_CanSendMessage`'s socket contract. `data` is a live
/// descriptor with `cursize` readable bytes disjoint from the send queue.
#[no_mangle]
pub unsafe extern "C" fn Datagram_SendMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    // SAFETY: live descriptor, debug flag and engine error handler.
    let len = unsafe { (*data).cursize };
    // SAFETY: the engine owns diagnostics; validate before touching data bytes.
    if !unsafe { valid_length(len, NET_MAXMESSAGE, c"Datagram_SendMessage") } {
        return -1;
    }
    // SAFETY: initialized socket and immutable build flag.
    if unsafe { h2_dgram_debug != 0 && (*sock).can_send == 0 } {
        // SAFETY: constant diagnostic with no format arguments.
        unsafe { Sys_Error(c"Datagram_SendMessage: called with canSend == false".as_ptr()) };
    }
    if len != 0 {
        // SAFETY: the validated source is readable and disjoint from the socket queue.
        let bytes = unsafe { core::slice::from_raw_parts((*data).data, len as usize) };
        // SAFETY: exclusive fixed storage, and len fits NET_MAXMESSAGE.
        let queue = unsafe { &mut (*sock).send_message };
        queue[..bytes.len()].copy_from_slice(bytes);
    }
    // SAFETY: the queue now holds the initialized prefix; no borrow reaches Write.
    unsafe { (*sock).send_message_length = len };
    // SAFETY: the active socket is ready to transmit the new queue.
    unsafe { send_fragment(sock, Send::First) }
}

/// # Safety
/// Call on the engine thread with exclusive use of the initialized socket,
/// bounded send queue, shared packet and protocol state. The selected LAN
/// driver must consume packets synchronously and keep the socket live.
#[no_mangle]
pub unsafe extern "C" fn Datagram_CanSendMessage(sock: *mut QSocket) -> c_int {
    // SAFETY: inspect the active socket before and after possible driver reentry.
    if unsafe { (*sock).send_next } != 0 {
        // SAFETY: a pending continuation names a live, bounded send queue.
        unsafe { send_fragment(sock, Send::Next) };
    }
    // SAFETY: reload after Write.
    unsafe { (*sock).can_send }
}

#[no_mangle]
pub extern "C" fn Datagram_CanSendUnreliableMessage(_sock: *mut QSocket) -> c_int {
    1
}

/// # Safety
/// As for `Datagram_SendMessage`; the source must not overlap shared packet storage.
#[no_mangle]
pub unsafe extern "C" fn Datagram_SendUnreliableMessage(
    sock: *mut QSocket, data: *mut SizeBufC,
) -> c_int {
    // SAFETY: read the live descriptor, not its payload, before validating length.
    let len = unsafe { (*data).cursize };
    // SAFETY: diagnostics are available on the engine thread.
    if !unsafe { valid_length(len, MAX_DATAGRAM, c"Datagram_SendUnreliableMessage") } {
        return -1;
    }
    // SAFETY: nonempty input covers the validated extent, disjoint from scratch.
    let bytes = if len == 0 { &[][..] } else {
        unsafe { core::slice::from_raw_parts((*data).data, len as usize) }
    };
    // SAFETY: advance the exclusive socket's sequence even on failed writes.
    let seq = unsafe {
        let seq = (*sock).unreliable_send_sequence;
        (*sock).unreliable_send_sequence = seq.wrapping_add(1);
        seq
    };
    // SAFETY: the engine owns scratch up to the synchronous write.
    let total = wire::encode(unsafe { &mut *(&raw mut h2_dgram) }, UNRELIABLE, seq, bytes);
    // SAFETY: send only the encoded prefix to the socket's live address.
    if unsafe { write_packet(sock, total, &raw mut (*sock).addr) } == -1 {
        return -1;
    }
    // SAFETY: exclusive engine counter; sample it after the driver returns.
    unsafe { h2_dgram.packets_sent = h2_dgram.packets_sent.wrapping_add(1) };
    1
}

/// # Safety
/// As for `Datagram_CanSendMessage`. The socket's receive queue must be
/// initialized and the engine must own an independent NET_MAXMESSAGE
/// sizebuf. LAN callbacks must honor the read extent and address ABI.
#[no_mangle]
pub unsafe extern "C" fn Datagram_GetMessage(sock: *mut QSocket) -> c_int {
    use wire::Packet;
    // SAFETY: live clock and socket; timeout is tested before any reads.
    if unsafe { (*sock).can_send == 0 && net_time - (*sock).last_send_time > 1.0 } {
        // SAFETY: a busy socket holds the last reliable fragment.
        unsafe { send_fragment(sock, Send::Resend) };
    }

    let mut from = ReadAddr(QSockAddr::zeroed());
    let result = loop {
        // SAFETY: read only into the wire prefix and aligned source address.
        let n = unsafe {
            let read = (*driver((*sock).landriver)).read.unwrap();
            read((*sock).socket, (&raw mut h2_dgram).cast(),
                 (HEADER + MAX_DATAGRAM) as c_int, &raw mut from.0)
        };
        if n == 0 { break 0; }
        if n == -1 {
            // SAFETY: literal diagnostic with no format arguments.
            unsafe { CON_Printf(0, c"Read error\n".as_ptr()) };
            return -1;
        }
        // SAFETY: reselect the driver after Read. Both addresses are live and aligned.
        let compare = unsafe { (*driver((*sock).landriver)).addr_compare.unwrap() };
        // SAFETY: the driver only compares the two addresses during this call.
        if unsafe { compare(&raw mut from.0, &raw mut (*sock).addr) } != 0 {
            // SAFETY: fixed format and addresses that survive the diagnostics.
            unsafe {
                CON_Printf(0, c"Forged packet received\n".as_ptr());
                report_addresses(&raw const (*sock).addr, &raw const from.0);
            }
            continue;
        }
        // SAFETY: Read has returned ownership of scratch. Only scalars escape decode.
        let packet = wire::decode(unsafe { &mut *(&raw mut h2_dgram) }, n);
        let (seq, len, end) = match packet {
            Packet::Ignore => continue,
            Packet::Ack(seq) => {
                // SAFETY: re-evaluate compatibility for this live socket on each ACK.
                let width = unsafe { fragment_size(sock) };
                // SAFETY: only the engine thread accesses the bounded queue.
                if let Err(log) = wire::acknowledge(unsafe { &mut *sock }, seq, width) {
                    // SAFETY: both diagnostics are static strings without specifiers.
                    unsafe { CON_Printf(PRINT_DEVEL, log.as_ptr()) };
                }
                continue;
            }
            Packet::Unreliable(seq, len) => {
                // SAFETY: the socket remains live after address comparison.
                let next = unsafe { (*sock).unreliable_receive_sequence };
                if seq < next {
                    // SAFETY: fixed diagnostic with no format arguments.
                    unsafe { CON_Printf(PRINT_DEVEL, c"Got a stale datagram\n".as_ptr()) };
                    break 0;
                }
                if seq != next {
                    let count = seq - next;
                    // SAFETY: update the engine counter before logging the unsigned gap.
                    unsafe {
                        h2_dgram.dropped = h2_dgram.dropped.wrapping_add(count);
                        CON_Printf(PRINT_DEVEL, c"Dropped %u datagram(s)\n".as_ptr(), count);
                    }
                }
                // SAFETY: scratch holds the checked payload; net_message is independent.
                unsafe {
                    (*sock).unreliable_receive_sequence = seq.wrapping_add(1);
                    SZ_Clear(&raw mut net_message);
                    SZ_Write(&raw mut net_message, (&raw const h2_dgram.data).cast(), len as c_int);
                }
                break 2;
            }
            Packet::Data { seq, len, end } => (seq, len, end),
        };

        // SAFETY: read the current assembly cursor before acknowledging.
        if !wire::fits(unsafe { &*sock }, seq, len) { return -1; }
        // SAFETY: ACK even duplicates and future fragments to the address Read
        // supplied. The sequence stays in scratch and ACKs don't count as sends.
        unsafe {
            h2_dgram.length = (HEADER as u32 | ACK).to_be();
            write_packet(sock, HEADER as c_int, &raw mut from.0);
        }
        // SAFETY: reload the socket after the driver's synchronous Write.
        if seq != unsafe { (*sock).receive_sequence } {
            // SAFETY: the shared packet counter is engine-thread exclusive.
            unsafe { h2_dgram.duplicates = h2_dgram.duplicates.wrapping_add(1) };
            continue;
        }
        // SAFETY: recheck the cursor in case Write serviced another packet.
        if !wire::fits(unsafe { &*sock }, seq, len) { return -1; }
        // SAFETY: this is the expected fragment for the active socket.
        unsafe { (*sock).receive_sequence = seq.wrapping_add(1) };
        if end {
            // SAFETY: both checked prefixes fit in the separate engine message;
            // preserve the two writes and clear the assembly cursor only afterwards.
            unsafe {
                SZ_Clear(&raw mut net_message);
                SZ_Write(&raw mut net_message, (&raw const (*sock).receive_message).cast(),
                         (*sock).receive_message_length);
                SZ_Write(&raw mut net_message, (&raw const h2_dgram.data).cast(), len as c_int);
                (*sock).receive_message_length = 0;
            }
            break 1;
        }
        // SAFETY: checked, disjoint assembly and scratch extents; no callback.
        wire::append(unsafe { &mut *sock }, unsafe { &*(&raw const h2_dgram) }, len);
    };

    // SAFETY: like CanSendMessage, continue the bounded queue after draining reads.
    if unsafe { (*sock).send_next } != 0 {
        // SAFETY: the socket survives the preceding callbacks.
        unsafe { send_fragment(sock, Send::Next) };
    }
    result
}
