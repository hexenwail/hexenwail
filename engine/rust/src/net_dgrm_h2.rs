// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II datagram data path from engine/hexen2/net_dgrm.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The data and control paths share packet storage on the engine thread.
// Never hold a Rust borrow of shared storage across a driver callback.

use crate::net_bsd_h2::NetLandriver;
use crate::net_loop_h2::{QSockAddr, QSocket};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int};
use core::mem::{offset_of, size_of};
use core::ptr;

#[cfg(feature = "net_dgrm_control")]
#[path = "net_dgrm_control.rs"]
pub(crate) mod control;

const HEADER: usize = 8;
pub(crate) const MAX_DATAGRAM: usize = 4096;
pub(crate) const MAX_MESSAGE: usize = 32768;
const LENGTH_MASK: u32 = 0xffff;
const DATA: u32 = 0x0001_0000;
const ACK: u32 = 0x0002_0000;
const EOM: u32 = 0x0008_0000;
const UNRELIABLE: u32 = 0x0010_0000;
const CTL: u32 = 0x8000_0000;
const PRINT_DEVEL: u32 = 2;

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
    assert!(offset_of!(QSocket, receive_sequence) - offset_of!(QSocket, send_message) == MAX_MESSAGE);
    assert!(offset_of!(QSocket, addr) - offset_of!(QSocket, receive_message) == MAX_MESSAGE);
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
static mut h2_dgram: DatagramState = unsafe { core::mem::zeroed() };

#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
use crate::net_bsd_h2::net_landrivers;
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    static mut net_landrivers: NetLandriver;
}

unsafe fn driver(index: c_int) -> *mut NetLandriver {
    (&raw mut net_landrivers).cast::<NetLandriver>().add(index as usize)
}

unsafe fn write_packet(sock: *mut QSocket, len: c_int, to: *mut QSockAddr) -> c_int {
    let write = (*driver((*sock).landriver)).write.unwrap();
    write((*sock).socket, (&raw mut h2_dgram).cast(), len, to)
}

unsafe fn report_addresses(expected: *const QSockAddr, received: *const QSockAddr) {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut text = [0u8; 33];
    for (label, addr) in [(c"Expected: %s\n", expected), (c"Received: %s\n", received)] {
        for (i, byte) in (*addr).storage.into_iter().enumerate() {
            text[i * 2] = HEX[(byte >> 4) as usize];
            text[i * 2 + 1] = HEX[(byte & 15) as usize];
        }
        CON_Printf(0, label.as_ptr(), text.as_ptr());
    }
}

extern "C" {
    static h2_dgram_debug: c_int;
    static mut net_time: f64;
    static mut net_message: SizeBufC;
    static mut sv_protocol: c_int;
    #[cfg(not(feature = "h2ded_target"))]
    static mut cl_protocol: c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

// jsHexen2 accepts only 1024 bytes, even for reliable signon fragments.
// Re-evaluate for this socket on each send and ACK: a listen server's peer
// need not speak the same protocol as the local client's cls.netcon.
unsafe fn fragment_size(_sock: *const QSocket) -> usize {
    #[cfg(not(feature = "h2ded_target"))]
    let protocol = if _sock.cast_mut().cast() == crate::client_static::cls.netcon {
        cl_protocol
    } else {
        sv_protocol
    };
    #[cfg(feature = "h2ded_target")]
    let protocol = sv_protocol;
    if protocol == 19 && crate::server_client_h2::svs.js_protocol19 != 0 { 1024 } else { MAX_DATAGRAM }
}

unsafe fn valid_length(len: c_int, max: usize, name: *const c_char) -> bool {
    if h2_dgram_debug != 0 {
        if len == 0 {
            Sys_Error(c"%s: zero length message".as_ptr(), name);
        }
        if len > max as c_int {
            Sys_Error(c"%s: message too big: %u".as_ptr(), name, len as u32);
        }
    }
    // Even without DEBUG_BUILD, never copy beyond the fixed backing store.
    (len as usize) <= max
}

unsafe fn packet(flags: u32, sequence: u32, src: *const u8, len: usize) -> c_int {
    let total = HEADER + len;
    h2_dgram.length = (flags | total as u32).to_be();
    h2_dgram.sequence = sequence.to_be();
    if len != 0 {
        ptr::copy_nonoverlapping(src, (&raw mut h2_dgram.data).cast(), len);
    }
    total as c_int
}

enum Send { First, Next, Resend }

unsafe fn send_fragment(sock: *mut QSocket, kind: Send) -> c_int {
    let remaining = (*sock).send_message_length as usize;
    let len = remaining.min(fragment_size(sock));
    let flags = if len == remaining { DATA | EOM } else { DATA };
    let mut seq = (*sock).send_sequence;
    if matches!(kind, Send::Resend) {
        seq = seq.wrapping_sub(1);
    } else {
        (*sock).send_sequence = seq.wrapping_add(1);
    }
    let total = packet(flags, seq, (&raw const (*sock).send_message).cast(), len);
    // The sequence and pending flags advance even when Write fails.
    if matches!(kind, Send::First) {
        (*sock).can_send = 0;
    } else {
        (*sock).send_next = 0;
    }
    if write_packet(sock, total, &raw mut (*sock).addr) == -1 {
        return -1;
    }
    (*sock).last_send_time = net_time;
    if matches!(kind, Send::Resend) {
        h2_dgram.packets_resent = h2_dgram.packets_resent.wrapping_add(1);
    } else {
        h2_dgram.packets_sent = h2_dgram.packets_sent.wrapping_add(1);
    }
    1
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_SendMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    let len = (*data).cursize;
    if !valid_length(len, MAX_MESSAGE, c"Datagram_SendMessage".as_ptr()) {
        return -1;
    }
    if h2_dgram_debug != 0 && (*sock).can_send == 0 {
        Sys_Error(c"Datagram_SendMessage: called with canSend == false".as_ptr());
    }
    if len != 0 {
        ptr::copy_nonoverlapping((*data).data, (&raw mut (*sock).send_message).cast(), len as usize);
    }
    (*sock).send_message_length = len;
    send_fragment(sock, Send::First)
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_CanSendMessage(sock: *mut QSocket) -> c_int {
    if (*sock).send_next != 0 {
        send_fragment(sock, Send::Next);
    }
    (*sock).can_send
}

#[no_mangle]
pub extern "C" fn Datagram_CanSendUnreliableMessage(_sock: *mut QSocket) -> c_int {
    1
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_SendUnreliableMessage(
    sock: *mut QSocket, data: *mut SizeBufC,
) -> c_int {
    let len = (*data).cursize;
    if !valid_length(len, MAX_DATAGRAM, c"Datagram_SendUnreliableMessage".as_ptr()) {
        return -1;
    }
    let seq = (*sock).unreliable_send_sequence;
    (*sock).unreliable_send_sequence = seq.wrapping_add(1);
    let total = packet(UNRELIABLE, seq, (*data).data, len as usize);
    if write_packet(sock, total, &raw mut (*sock).addr) == -1 {
        return -1;
    }
    h2_dgram.packets_sent = h2_dgram.packets_sent.wrapping_add(1);
    1
}

unsafe fn acknowledge(sock: *mut QSocket, seq: u32) {
    if seq != (*sock).send_sequence.wrapping_sub(1) {
        CON_Printf(PRINT_DEVEL, c"Stale ACK received\n".as_ptr());
        return;
    }
    if seq != (*sock).ack_sequence {
        CON_Printf(PRINT_DEVEL, c"Duplicate ACK received\n".as_ptr());
        return;
    }
    (*sock).ack_sequence = seq.wrapping_add(1);
    let width = fragment_size(sock);
    let remaining = ((*sock).send_message_length as usize).saturating_sub(width);
    (*sock).send_message_length = remaining as c_int;
    if remaining != 0 {
        let buf = (&raw mut (*sock).send_message).cast::<u8>();
        ptr::copy(buf.add(width), buf, remaining);
        (*sock).send_next = 1;
    } else {
        (*sock).can_send = 1;
    }
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_GetMessage(sock: *mut QSocket) -> c_int {
    if (*sock).can_send == 0 && net_time - (*sock).last_send_time > 1.0 {
        send_fragment(sock, Send::Resend);
    }

    let mut from = ReadAddr(QSockAddr::zeroed());
    let result = loop {
        let read = (*driver((*sock).landriver)).read.unwrap();
        let n = read((*sock).socket, (&raw mut h2_dgram).cast(),
                     (HEADER + MAX_DATAGRAM) as c_int, &raw mut from.0);
        if n == 0 {
            break 0;
        }
        if n == -1 {
            CON_Printf(0, c"Read error\n".as_ptr());
            return -1;
        }
        let compare = (*driver((*sock).landriver)).addr_compare.unwrap();
        if compare(&raw mut from.0, &raw mut (*sock).addr) != 0 {
            CON_Printf(0, c"Forged packet received\n".as_ptr());
            report_addresses(&raw const (*sock).addr, &from.0);
            continue;
        }
        if n < HEADER as c_int {
            h2_dgram.short_packets = h2_dgram.short_packets.wrapping_add(1);
            continue;
        }
        let flags = u32::from_be(h2_dgram.length);
        if flags & CTL != 0 {
            continue;
        }
        // Never consume stale scratch bytes or let a bogus wire length
        // underflow the payload size. Extra trailing bytes are ignored.
        let total = (flags & LENGTH_MASK) as usize;
        if total < HEADER || total > n as usize || total > HEADER + MAX_DATAGRAM {
            h2_dgram.short_packets = h2_dgram.short_packets.wrapping_add(1);
            continue;
        }
        let len = total - HEADER;
        let seq = u32::from_be(h2_dgram.sequence);
        h2_dgram.packets_received = h2_dgram.packets_received.wrapping_add(1);
        let payload = (&raw const h2_dgram.data).cast::<u8>();
        if flags & UNRELIABLE != 0 {
            let next = (*sock).unreliable_receive_sequence;
            if seq < next {
                CON_Printf(PRINT_DEVEL, c"Got a stale datagram\n".as_ptr());
                break 0;
            }
            if seq != next {
                let count = seq - next;
                h2_dgram.dropped = h2_dgram.dropped.wrapping_add(count);
                CON_Printf(PRINT_DEVEL, c"Dropped %u datagram(s)\n".as_ptr(), count);
            }
            (*sock).unreliable_receive_sequence = seq.wrapping_add(1);
            SZ_Clear(&raw mut net_message);
            SZ_Write(&raw mut net_message, payload.cast(), len as c_int);
            break 2;
        }
        if flags & ACK != 0 {
            acknowledge(sock, seq);
            continue;
        }
        if flags & DATA == 0 {
            continue;
        }

        let used = (*sock).receive_message_length;
        if seq == (*sock).receive_sequence && used as usize > MAX_MESSAGE - len {
            return -1;
        }
        // ACK even a duplicate or future fragment; do not count ACK writes
        // as sends. The sequence and payload are already in the packet.
        h2_dgram.length = (HEADER as u32 | ACK).to_be();
        write_packet(sock, HEADER as c_int, &raw mut from.0);
        if seq != (*sock).receive_sequence {
            h2_dgram.duplicates = h2_dgram.duplicates.wrapping_add(1);
            continue;
        }
        (*sock).receive_sequence = seq.wrapping_add(1);
        let buf = (&raw mut (*sock).receive_message).cast::<u8>();
        if flags & EOM != 0 {
            SZ_Clear(&raw mut net_message);
            SZ_Write(&raw mut net_message, buf.cast(), used);
            SZ_Write(&raw mut net_message, payload.cast(), len as c_int);
            (*sock).receive_message_length = 0;
            break 1;
        }
        ptr::copy_nonoverlapping(payload, buf.add(used as usize), len);
        (*sock).receive_message_length += len as c_int;
    };

    if (*sock).send_next != 0 {
        send_fragment(sock, Send::Next);
    }
    result
}
