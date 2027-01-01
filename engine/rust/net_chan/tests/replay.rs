// SPDX-License-Identifier: GPL-3.0-or-later
// Based on the original net_chan framing and ACK scenarios.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![allow(dead_code, non_snake_case)]
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[path = "../../src/net_chan.rs"]
mod channel;
#[path = "../../src/packet_error.rs"]
mod packet_error;
#[path = "../../src/cvar.rs"]
mod cvar;
#[path = "../../src/msg_io.rs"]
mod msg_io;
#[path = "../../tests/hw_replay.rs"]
mod replay;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;
#[cfg(not(feature = "c-oracle"))]
use channel::imp::{
    HWNetchan_CanPacket as packet, HWNetchan_CanReliable as reliable, HWNetchan_Init as init,
    HWNetchan_OutOfBand as oob, HWNetchan_Process as process, HWNetchan_Setup as setup,
    HWNetchan_Transmit as send,
};
use channel::imp::{NetAdrC as Addr, NetChanC as Chan};
use sizebuf::{SZ_Init, SZ_Write, SizeBufC};
use std::{
    cell::RefCell,
    ffi::{c_char, CStr},
};
#[cfg(feature = "c-oracle")]
extern "C" {
    #[link_name = "Netchan_Init"]
    fn init();
    #[link_name = "Netchan_Setup"]
    fn setup(c: *mut Chan, a: *const Addr);
    #[link_name = "Netchan_Transmit"]
    fn send(c: *mut Chan, n: i32, data: *mut u8) -> i32;
    #[link_name = "Netchan_Process"]
    fn process(c: *mut Chan) -> i32;
    #[link_name = "Netchan_CanPacket"]
    fn packet(c: *const Chan) -> i32;
    #[link_name = "Netchan_CanReliable"]
    fn reliable(c: *const Chan) -> i32;
    #[link_name = "Netchan_OutOfBand"]
    fn oob(a: *const Addr, n: i32, data: *mut u8);
}
extern "C" {
    static mut realtime: f64;
    static mut net_message: SizeBufC;
    static mut net_from: Addr;
    #[cfg(feature = "c-oracle")]
    static mut net_drop: i32;
}
#[cfg(not(feature = "c-oracle"))]
use channel::imp::NET_DROP as net_drop;
thread_local! {
    static DROPS: std::cell::Cell<u32> = const { std::cell::Cell::new(0) };
    static SWEEP: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
    static WIRE: RefCell<Option<Vec<u8>>> = const { RefCell::new(None) };
    static BURST: RefCell<Option<Vec<Vec<u8>>>> = const { RefCell::new(None) };
}
#[no_mangle]
unsafe extern "C" fn Host_PacketError(kind: i32, text: *const c_char) -> i32 {
    if kind != 1 || CStr::from_ptr(text) != c"HexenWorld: too many commands queued for the server (outgoing message overflow)" {
        return 2;
    }
    DROPS.with(|n| n.set(n.get() + 1));
    3
}
#[no_mangle]
unsafe extern "C" fn Observe(flags: u32, text: *const c_char) {
    println!("log {flags} {:?}", CStr::from_ptr(text));
}
#[no_mangle]
unsafe extern "C" fn Cvar_RegisterVariable(v: *mut cvar::CvarC) {
    println!(
        "register {:?}={:?}",
        CStr::from_ptr((*v).name),
        CStr::from_ptr((*v).string)
    );
}
#[no_mangle]
unsafe extern "C" fn ObservePacket(n: i32, data: *const u8, to: *const Addr) {
    assert!((4..=7508).contains(&n));
    let bytes = std::slice::from_raw_parts(data, n as usize);
    if BURST.with(|b| b.borrow_mut().as_mut().map(|packets| packets.push(bytes.to_vec()))).is_some() {
        return;
    }
    if !SWEEP.with(|s| s.get()) {
        println!("wire {:?}:{} {}", (*to).ip, (*to).port, hex(bytes));
    }
    assert!(
        WIRE.with(|w| w.replace(Some(bytes.to_vec()))).is_none(),
        "duplicate send"
    );
}
fn hex(bytes: &[u8]) -> String {
    use std::fmt::Write;
    let mut result = String::with_capacity(bytes.len() * 2);
    for b in bytes {
        write!(result, "{b:02x}").unwrap();
    }
    result
}
fn wire() -> Vec<u8> {
    WIRE.with(|w| w.take()).expect("missing send")
}
unsafe fn state(c: &Chan) {
    assert_eq!(c.message.data.cast_const(), c.message_buf.as_ptr());
    println!(
        "channel {} {} {} {} {} {} {:?}:{} {} {} drop {}",
        c.fatal_error,
        c.last_received.to_bits(),
        c.frame_latency.to_bits(),
        c.frame_rate.to_bits(),
        c.drop_count,
        c.good_count,
        c.remote_address.ip,
        c.remote_address.port,
        c.cleartime.to_bits(),
        c.rate.to_bits(),
        { net_drop }
    );
    println!(
        "sequence {} {} {} {} {} {} {}",
        c.incoming_sequence,
        c.incoming_acknowledged,
        c.incoming_reliable_acknowledged,
        c.incoming_reliable_sequence,
        c.outgoing_sequence,
        c.reliable_sequence,
        c.last_reliable_sequence
    );
    println!(
        "queue {} {} {} {}:{} {}:{}",
        c.message.maxsize,
        c.message.allowoverflow,
        c.message.overflowed,
        c.message.cursize,
        hex(&c.message_buf[..c.message.cursize as usize]),
        c.reliable_length,
        hex(&c.reliable_buf[..c.reliable_length as usize])
    );
    println!(
        "ring {:?} {:?}",
        c.outgoing_size,
        c.outgoing_time.map(f64::to_bits)
    );
    println!("allowed {} {}", packet(c), reliable(c));
}
unsafe fn enqueue(c: &mut Chan, data: &[u8]) {
    SZ_Write(&mut c.message, data.as_ptr().cast(), data.len() as i32);
}
unsafe fn tx(c: &mut Chan, payload: &[u8], fits: bool) -> Vec<u8> {
    let before = c.outgoing_sequence;
    let result = send(c, payload.len() as i32, payload.as_ptr().cast_mut());
    assert_eq!(result, fits as i32);
    assert_eq!(c.outgoing_sequence, before + 1);
    if !SWEEP.with(|s| s.get()) {
        state(c);
    }
    wire()
}
unsafe fn rx(c: &mut Chan, bytes: &[u8]) -> i32 {
    let mut buf = [0; 8192];
    net_from = c.remote_address;
    SZ_Init(&raw mut net_message, buf.as_mut_ptr(), buf.len() as i32);
    SZ_Write(
        &raw mut net_message,
        bytes.as_ptr().cast(),
        bytes.len() as i32,
    );
    let ok = process(c);
    if !SWEEP.with(|s| s.get()) {
        println!("read {} {} {}", ok, { msg_io::msg_readcount }, {
            msg_io::msg_badread
        });
        state(c);
    }
    ok
}
const CASES: [&str; 8] = [
    "setup",
    "out-of-band",
    "framing",
    "reorder",
    "overflow",
    "rate",
    "crowded",
    "truncated",
];
unsafe fn scenario(name: &str) {
    let id = 1 + CASES.iter().position(|&s| s == name).unwrap() as u8;
    let addr = Addr {
        ip: [10, 0, 0, id],
        port: 25999 + id as u16,
        pad: 0,
    };
    realtime = 100.;
    // Do not move these objects after Setup: each embeds its own sizebuf storage.
    let mut local: Chan = std::mem::zeroed();
    let mut remote: Chan = std::mem::zeroed();
    let (c, p) = (&mut local, &mut remote);
    if name == "setup" {
        init();
    }
    setup(c, &addr);
    setup(p, &addr);
    p.outgoing_sequence = 1;
    match name {
        "setup" => {
            state(c);
            for d in [-0.001, 0., 0.001] {
                c.cleartime = realtime + 200. * c.rate + d;
                assert_eq!(packet(c), (d < 0.) as i32);
                state(c);
            }
            #[cfg(not(feature = "c-oracle"))]
            {
                use channel::imp::HWCL_RequestSignon;
                SWEEP.with(|s| s.set(true));
                // Fresh acceptance discards stale state and sends immediately.
                c.outgoing_sequence = 42;
                c.good_count = 42;
                enqueue(c, b"stale");
                HWCL_RequestSignon(c, &addr);
                assert_eq!(c.good_count, 0);
                assert_eq!(wire(), b"\0\0\0\x80\0\0\0\0\x04new\0");

                // Reconnect while the first command is still awaiting ACK.
                enqueue(c, b"\x04kill\0");
                msg_io::queue_hw_signon(&raw mut c.message);
                assert!(WIRE.with(|w| w.borrow().is_none()));
                assert_eq!(c.outgoing_sequence, 1);
                assert_eq!(c.reliable_length, 5);
                assert_eq!(&c.reliable_buf[..5], b"\x04new\0");
                assert_eq!(rx(c, b"\x01\0\0\0\0\0\0\x80"), 1);
                assert_eq!(tx(c, b"", true), b"\x01\0\0\x80\x01\0\0\0\x04kill\0\x04new\0");
                assert_eq!(c.good_count, 1);
                assert_eq!(rx(c, b"\x01\0\0\0\0\0\0\x80"), 0);
                assert_eq!(c.good_count, 1);
                msg_io::queue_hw_signon(&raw mut c.message);
                assert_eq!(rx(c, b"\x02\0\0\0\x01\0\0\0"), 1);
                assert_eq!(c.good_count, 2);
            }
        }
        "out-of-band" => {
            let mut data = *b"hello\0\x01\x02";
            oob(&addr, 8, data.as_mut_ptr());
            assert_eq!(wire(), b"\xff\xff\xff\xffhello\0\x01\x02");
        }
        "framing" => {
            c.outgoing_sequence = 255;
            p.incoming_sequence = 254;
            let first = tx(c, b"first", true);
            assert_eq!(first, b"\xff\0\0\0\0\0\0\0first");
            assert_eq!(rx(p, &first), 1);
            enqueue(c, b"reliable!");
            let data = tx(c, b"", true);
            assert_eq!(data, b"\0\x01\0\x80\0\0\0\0reliable!");
            assert_eq!(rx(p, &data), 1);
            assert_eq!((p.incoming_reliable_sequence, c.reliable_length), (1, 9));
            let ack = tx(p, b"", true);
            assert_eq!(ack, [1, 0, 0, 0, 0, 1, 0, 128]);
            assert_eq!(rx(c, &ack), 1);
            assert_eq!(
                (
                    c.incoming_acknowledged,
                    c.incoming_reliable_acknowledged,
                    c.reliable_length
                ),
                (256, 1, 0)
            );
            enqueue(c, b"second");
            let next = tx(c, b"unreliable too", true);
            assert_eq!(next, b"\x01\x01\0\x80\x01\0\0\0secondunreliable too");
            assert_eq!(rx(p, &next), 1);
            assert_eq!(
                (p.incoming_sequence, p.incoming_reliable_sequence),
                (257, 0)
            );
        }
        "reorder" => {
            let packets: [_; 4] = std::array::from_fn(|_| tx(c, b"", true));
            for i in [0, 1, 3, 1] {
                let old = c.incoming_sequence;
                assert_eq!(rx(c, &packets[i]), (i as i32 > old) as i32);
            }
            assert_eq!(rx(c, &[6, 0, 0, 0, 3, 0, 0, 0]), 1);
            assert_eq!((c.drop_count, net_drop), (2, 2));
            #[cfg(not(feature = "c-oracle"))]
            {
                use channel::imp::HWCL_ProcessPacket;
                let mut data = [7, 0, 0, 128, 0, 0, 0, 0, 42];
                SZ_Init(&raw mut net_message, data.as_mut_ptr(), data.len() as i32);
                net_message.cursize = data.len() as i32;
                net_from = addr;
                net_from.port += 1;
                msg_io::msg_readcount = 3;
                let server = net_from;
                assert_eq!(HWCL_ProcessPacket(c, &server), 0);
                assert_eq!({ msg_io::msg_readcount }, 3);
                assert_eq!(c.incoming_sequence, 6);
                net_from = addr;
                assert_eq!(HWCL_ProcessPacket(std::ptr::null_mut(), &addr), 0);
                assert_eq!(HWCL_ProcessPacket(c, &server), 2);
                assert_eq!(msg_io::MSG_ReadByte(), 42);
                assert_eq!(HWCL_ProcessPacket(c, &server), 0); // duplicate reliable
                assert_eq!(c.incoming_reliable_sequence, 1);
                data[0] = 8;
                data[3] = 0;
                data[7] = 128; // an ACK alone is not a reliable payload
                assert_eq!(HWCL_ProcessPacket(c, &server), 1);
                assert_eq!(c.incoming_reliable_sequence, 1);
                data[0] = 9;
                data[3] = 128;
                assert_eq!(HWCL_ProcessPacket(c, &server), 2);
                assert_eq!(c.incoming_reliable_sequence, 0);

                // A live channel's peer does not authorize a reply on behalf
                // of a different handshake endpoint.
                data[..4].fill(255);
                data[4] = b'j';
                msg_io::msg_readcount = 3;
                assert_eq!(HWCL_ProcessPacket(c, &server), 0);
                assert_eq!({ msg_io::msg_readcount }, 3);
                net_from = server;
                for len in 0..4 {
                    net_message.cursize = len;
                    assert_eq!(HWCL_ProcessPacket(std::ptr::null_mut(), &server), 0);
                    assert_eq!({ msg_io::msg_readcount }, 3);
                }
                net_message.cursize = 4;
                assert_eq!(HWCL_ProcessPacket(std::ptr::null_mut(), &server), 3);
                assert_eq!({ msg_io::msg_readcount }, 0);
                net_message.cursize = 5;
                assert_eq!(HWCL_ProcessPacket(c, &server), 3);
                assert_eq!(msg_io::MSG_ReadLong(), -1);
                assert_eq!(msg_io::MSG_ReadByte(), b'j' as i32);
                assert_eq!(c.incoming_sequence, 9);
            }
        }
        "overflow" => {
            for n in 0..2 {
                enqueue(c, &[b'x'; 7000]);
                assert_eq!(c.message.overflowed, n);
            }
            assert_eq!(send(c, 0, b"".as_ptr().cast_mut()), 0);
            assert!(WIRE.with(|w| w.take()).is_none());
            assert_eq!(c.fatal_error, 1);
            state(c);
            #[cfg(not(feature = "c-oracle"))]
            {
                use channel::imp::{HWCL_SendDrop, HWCL_TryChannelFrame};
                SWEEP.with(|s| s.set(true));
                assert_eq!(HWCL_TryChannelFrame(c, 1), 3);
                assert_eq!((c.message.overflowed, c.message.cursize, c.fatal_error), (0, 0, 0));
                assert_eq!(HWCL_TryChannelFrame(c, 1), 0);
                assert_eq!(DROPS.with(|n| n.get()), 1);
                BURST.with(|b| b.replace(Some(Vec::new())));
                HWCL_SendDrop(c);
                let packets = BURST.with(|b| b.take().unwrap());
                assert_eq!(packets.len(), 3);
                assert!(packets.iter().all(|packet| &packet[8..] == b"\x04drop\0"));
            }
        }
        "rate" => {
            for _ in 0..4 {
                tx(c, b"", true);
                realtime += 0.001;
            }
            realtime += 1000.;
            state(c);
            #[cfg(not(feature = "c-oracle"))]
            {
                use channel::imp::HWCL_TryChannelFrame;
                SWEEP.with(|s| s.set(true));
                enqueue(c, b"\x04new\0");
                c.cleartime = realtime + 100.;
                assert_eq!(HWCL_TryChannelFrame(c, 0), 0);
                c.cleartime = realtime;
                assert_eq!(HWCL_TryChannelFrame(c, 1), 0);
                assert!(WIRE.with(|w| w.borrow().is_none()));
                assert_eq!(HWCL_TryChannelFrame(c, 0), 0);
                assert_eq!(&wire()[8..], b"\x04new\0");
            }
        }
        "crowded" => {
            rx(p, &tx(c, b"", true));
            enqueue(c, &[b'r'; 7492]);
            let full = tx(c, b"a move that cannot fit", false);
            assert_eq!(full.len(), 7500);
            assert_eq!(rx(p, &full), 1);
            tx(c, b"", true);
            for payload in [&b"123456789"[..], b"12345678"] {
                c.incoming_acknowledged = c.last_reliable_sequence + 1;
                let sent = tx(c, payload, payload.len() == 8);
                assert_eq!(sent.len(), if payload.len() == 8 { 7508 } else { 7500 });
            }
            assert_eq!(rx(c, &tx(p, b"", true)), 1);
            assert_eq!(c.reliable_length, 0);
            assert_eq!(rx(p, &tx(c, b"a move that fits", true)), 1);
            // Sweep both sides of the payload boundary independently of the trace.
            SWEEP.with(|s| s.set(true));
            for spare in 0..=32 {
                for n in [spare, spare + 1] {
                    setup(c, &addr);
                    enqueue(c, &[b'r'; 7500][..7500 - spare]);
                    let sent = tx(c, &[0; 33][..n], n == spare);
                    assert_eq!(sent.len(), 7508 - spare + if n == spare { n } else { 0 });
                }
            }
            #[cfg(not(feature = "c-oracle"))]
            for queued in [0, 7494, 7495] {
                setup(c, &addr);
                if queued != 0 {
                    enqueue(c, &[b'r'; 7500][..queued]);
                }
                BURST.with(|b| b.replace(Some(Vec::new())));
                channel::imp::HWCL_SendDrop(c);
                let packets = BURST.with(|b| b.take().unwrap());
                assert_eq!(packets.len(), 3);
                for (seq, bytes) in packets.iter().enumerate() {
                    let reliable = seq == 0 && queued != 0;
                    let mut expected = vec![seq as u8, 0, 0, if reliable { 128 } else { 0 }, 0, 0, 0, 0];
                    if reliable {
                        expected.resize(8 + queued, b'r');
                    }
                    if !reliable || queued <= 7494 {
                        expected.extend_from_slice(b"\x04drop\0");
                    }
                    assert_eq!(*bytes, expected);
                }
            }
        }
        "truncated" => {
            for n in 0..8 {
                setup(c, &addr);
                rx(c, &[1, 0, 0, 0, 0, 0, 0, 0][..n]);
                assert_eq!({ msg_io::msg_badread }, 1);
            }
        }
        _ => unreachable!(),
    }
}
fn main() {
    if let Ok(name) = std::env::var("HW_NETWORK_CASE") {
        println!("case {name}");
        unsafe { scenario(&name) };
        return;
    }
    let output = replay::capture(&CASES);
    assert!(output.len() > 12000);
    #[cfg(feature = "c-oracle")]
    std::fs::write(std::env::var_os("HW_CHANNEL_RECORD").unwrap(), output).unwrap();
    #[cfg(not(feature = "c-oracle"))]
    {
        replay::compare(&output, include_str!("fixtures/net_chan.txt"));
        println!(
            "HW channel: eight isolated scenarios, {} trace bytes match",
            output.len()
        );
    }
}
