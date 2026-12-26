// SPDX-License-Identifier: GPL-3.0-or-later
// Transport scenarios from the net_udp_hw loopback gate.
// Copyright (C) 2026 Hexenwail contributors.
#![allow(dead_code, non_snake_case)]
#[path = "../../src/huffman.rs"]
mod huffman;
#[cfg(not(feature = "c-oracle"))]
#[path = "../../src/net_ipv4.rs"]
mod net_ipv4;
#[cfg(not(feature = "c-oracle"))]
#[path = "../../src/net_udp_hw.rs"]
mod net_udp_hw;
#[cfg(not(feature = "c-oracle"))]
#[path = "../../src/net_udp_socket.rs"]
mod net_udp_socket;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;

use huffman::{HuffDecode, HuffEncode, HuffInit};
#[cfg(not(feature = "c-oracle"))]
use net_udp_hw::{
    HWNET_AdrToString as NET_AdrToString, HWNET_BaseAdrToString as NET_BaseAdrToString,
    HWNET_CheckReadTimeout as NET_CheckReadTimeout, HWNET_CompareAdr as NET_CompareAdr,
    HWNET_CompareBaseAdr as NET_CompareBaseAdr, HWNET_GetPacket as NET_GetPacket,
    HWNET_Init as NET_Init, HWNET_SendPacket as NET_SendPacket, HWNET_Shutdown as NET_Shutdown,
    HWNET_StringToAdr as NET_StringToAdr, NetAdrC as Address,
};
#[cfg(feature = "c-oracle")]
use std::ffi::{c_int, c_long, c_void};
use std::io::Write;
use std::{
    ffi::{c_char, CStr, CString},
    net::{Ipv4Addr, UdpSocket},
    time::Duration,
};
#[cfg(feature = "c-oracle")]
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
struct Address {
    ip: [u8; 4],
    port: u16,
    pad: u16,
}
const LIMIT: usize = 7500 + 9;
extern "C" {
    static mut net_local_adr: Address;
    static mut net_from: Address;
    static mut net_loopback_adr: Address;
    static mut net_message: sizebuf::SizeBufC;
}
#[cfg(feature = "c-oracle")]
extern "C" {
    fn NET_Init(port: c_int);
    fn NET_Shutdown();
    fn NET_GetPacket() -> c_int;
    fn NET_SendPacket(n: c_int, data: *mut c_void, to: *const Address);
    fn NET_CheckReadTimeout(sec: c_long, usec: c_long) -> c_int;
    fn NET_CompareAdr(a: *const Address, b: *const Address) -> c_int;
    fn NET_CompareBaseAdr(a: *const Address, b: *const Address) -> c_int;
    fn NET_AdrToString(a: *const Address) -> *const c_char;
    fn NET_BaseAdrToString(a: *const Address) -> *const c_char;
    fn NET_StringToAdr(s: *const c_char, out: *mut Address) -> c_int;
}

#[no_mangle]
unsafe extern "C" fn Observe(flags: u32, line: *const c_char) {
    let mut text = CStr::from_ptr(line).to_str().unwrap().to_owned();
    if let Some((prefix, port)) = text.rsplit_once(':') {
        if let Ok(value) = port.trim_end().parse::<u16>() {
            assert_ne!(value, 0);
            text = format!("{prefix}:<port>{}", &port[port.trim_end().len()..]);
        }
    }
    println!("log {flags} {text:?}");
}

fn address(ip: [u8; 4], port: u16) -> Address {
    Address {
        ip,
        port: port.to_be(),
        pad: 0,
    }
}
unsafe fn addresses() {
    let a = address([127, 0, 0, 1], 26000);
    for b in [
        a,
        Address { pad: 1, ..a },
        address(a.ip, 26001),
        address([127, 0, 0, 2], 26000),
    ] {
        println!(
            "identity {} {}",
            NET_CompareAdr(&a, &b),
            NET_CompareBaseAdr(&a, &b)
        );
    }
    for name in [
        "127.0.0.1:26000",
        "127.0.0.1",
        "255.255.255.255:1",
        "255.255.255.255:65535",
        "127.254.253.252:1:32769",
        "1.2.3.4:65536",
        "0.0.0.0:0",
        "1.2.3.4:0",
        "not.a.real.host.invalid:26000",
        "a:b:c",
    ] {
        let mut out = Address {
            ip: [127; 4],
            port: 0x7f7f,
            pad: 0x7f7f,
        };
        let s = CString::new(name).unwrap();
        let ok = NET_StringToAdr(s.as_ptr(), &mut out);
        print!("parse {name} {ok} {:?} {}", out.ip, u16::from_be(out.port));
        if ok != 0 {
            let full = NET_AdrToString(&out);
            let base = NET_BaseAdrToString(&out);
            print!(" {:?} {:?}", CStr::from_ptr(base), CStr::from_ptr(full));
        }
        println!();
        state();
    }
    for i in 0..=255u8 {
        let host = Ipv4Addr::new(127, i, 255 - i, i);
        let port = u16::from(i) * 257;
        let s = CString::new(format!("{host}:{port}")).unwrap();
        let mut out = address([0; 4], 0);
        assert_eq!(NET_StringToAdr(s.as_ptr(), &mut out), 1);
        assert_eq!(out, address(host.octets(), port));
        assert_eq!(CStr::from_ptr(NET_AdrToString(&out)), s.as_c_str());
    }
}

unsafe fn state() {
    for a in [net_local_adr, net_loopback_adr, net_from] {
        print!("{}:{} ", Ipv4Addr::from(a.ip), u8::from(a.port != 0));
    }
    println!(
        "message {} {} {}",
        { net_message.cursize },
        { net_message.maxsize },
        !net_message.data.is_null()
    );
}
fn encode(data: &[u8]) -> Vec<u8> {
    let mut encoded = vec![0; data.len() * 2 + 16];
    let mut n = 0;
    unsafe {
        HuffEncode(
            data.as_ptr(),
            encoded.as_mut_ptr(),
            data.len() as i32,
            &mut n,
        )
    }
    encoded.truncate(n as usize);
    encoded
}
unsafe fn send(peer: &UdpSocket, data: &[u8]) {
    assert_eq!(
        peer.send_to(
            data,
            (Ipv4Addr::LOCALHOST, u16::from_be(net_local_adr.port))
        )
        .unwrap(),
        data.len()
    );
}
unsafe fn receive(peer: &UdpSocket, want: &[u8]) {
    assert_eq!(NET_GetPacket(), want.len() as i32);
    assert_eq!({ net_message.cursize }, want.len() as i32);
    let bytes = std::slice::from_raw_parts(net_message.data, want.len());
    assert_eq!(bytes, want);
    assert_eq!({ net_from.ip }, [127, 0, 0, 1]);
    assert_eq!(
        u16::from_be(net_from.port),
        peer.local_addr().unwrap().port()
    );
    print!("payload ");
    for b in bytes {
        print!("{b:02x}");
    }
    println!();
    state();
}
unsafe fn outgoing(peer: &UdpSocket, mut bytes: Vec<u8>) -> Vec<u8> {
    let to = address([127, 0, 0, 1], peer.local_addr().unwrap().port());
    assert_eq!(NET_CompareAdr(&raw const net_from, &to), 1);
    NET_SendPacket(bytes.len() as i32, bytes.as_mut_ptr().cast(), &to);
    let mut wire = vec![0; 8192];
    let (n, from) = peer.recv_from(&mut wire).unwrap();
    assert_eq!(from.port(), u16::from_be(net_local_adr.port));
    wire.truncate(n);
    wire
}
unsafe fn scenario(case: &str) {
    HuffInit();
    if case == "addresses" {
        return addresses();
    }
    let peer = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
    peer.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
    NET_Init(-1);
    assert_ne!({ net_local_adr.port }, 0);
    assert_eq!({ net_loopback_adr }, address([127, 0, 0, 1], 0));
    state();
    match case {
        "roundtrip" => {
            assert_eq!(NET_CheckReadTimeout(0, 0), 0);
            let hello = b"hello from the other end of the socket\n";
            send(&peer, &encode(hello));
            receive(&peer, hello);
            let reply = b"and back again\n";
            let wire = outgoing(&peer, reply.to_vec());
            let mut plain = [0; 8192];
            let mut n = 0;
            HuffDecode(
                wire.as_ptr(),
                plain.as_mut_ptr(),
                wire.len() as i32,
                &mut n,
                plain.len() as i32,
            );
            assert_eq!(&plain[..n as usize], reply);
            println!("reply {:?}", &plain[..n as usize]);
            let wire = [0, 0xbb, 0x24, 0x49, 0x92, 0x24, 0x49];
            let mut golden = vec![0; 15];
            golden[0] = 1;
            send(&peer, &wire);
            receive(&peer, &golden);
            assert_eq!(outgoing(&peer, golden), wire);
            assert_eq!(NET_CheckReadTimeout(0, 0), 0);
        }
        "failures" => {
            let mut out = address([0; 4], 0);
            assert_eq!(
                NET_StringToAdr(c"not.a.real.host.invalid".as_ptr(), &mut out),
                0
            );
            let mut ping = *b"ping";
            NET_SendPacket(4, ping.as_mut_ptr().cast(), &address([127, 0, 0, 1], 1));
            assert_eq!(NET_GetPacket(), 0);
        }
        "sizes" => {
            for (i, n) in [1, 2, 512, 4000].into_iter().enumerate() {
                let data = vec![0xa0 + i as u8; n];
                let encoded = encode(&data);
                println!("size {n} encoded {}", encoded.len());
                send(&peer, &encoded);
                receive(&peer, &data);
            }
        }
        "limit" => {
            let bytes = [0x5a; LIMIT];
            send(&peer, &bytes);
            assert_eq!(NET_GetPacket(), 0);
            state();
            send(&peer, &bytes[..LIMIT - 1]);
            println!("below {}", NET_GetPacket());
        }
        "timeout" => {
            assert_eq!(NET_CheckReadTimeout(0, 50000), 0);
            send(&peer, &encode(b"t"));
            assert_eq!(NET_CheckReadTimeout(0, 200000), 1);
            receive(&peer, b"t");
            assert_eq!(NET_CheckReadTimeout(0, 50000), 0);
        }
        "lifecycle" => {
            let port = u16::from_be(net_local_adr.port);
            NET_Shutdown();
            state();
            NET_Init(port.into());
            assert_eq!(u16::from_be(net_local_adr.port), port);
            state();
            let data = b"after re-init";
            send(&peer, &encode(data));
            assert_eq!(NET_CheckReadTimeout(1, 0), 1);
            receive(&peer, data);
            let sender = net_from;
            assert_eq!(NET_GetPacket(), 0);
            assert_eq!({ net_from }, sender);
            assert_eq!({ net_message.cursize }, data.len() as i32);
        }
        _ => unreachable!(),
    }
    state();
    NET_Shutdown();
    state();
}
fn main() {
    if let Ok(case) = std::env::var("HW_UDP_CASE") {
        println!("case {case}");
        unsafe { scenario(&case) };
        return;
    }
    let mut capture = Vec::new();
    for case in [
        "addresses",
        "roundtrip",
        "failures",
        "sizes",
        "limit",
        "timeout",
        "lifecycle",
    ] {
        let child = std::process::Command::new(std::env::current_exe().unwrap())
            .env("HW_UDP_CASE", case)
            .output()
            .unwrap();
        assert!(
            child.status.success(),
            "{case}: {} {}",
            child.status,
            String::from_utf8_lossy(&child.stderr)
        );
        assert!(child
            .stdout
            .starts_with(format!("case {case}\n").as_bytes()));
        capture.write_all(&child.stdout).unwrap();
    }
    assert!(capture.len() > 10000);
    #[cfg(feature = "c-oracle")]
    std::fs::write(std::env::var_os("HW_UDP_RECORD").unwrap(), capture).unwrap();
    #[cfg(not(feature = "c-oracle"))]
    {
        let text = std::str::from_utf8(&capture).unwrap();
        let oracle = include_str!("fixtures/net_udp_hw.txt");
        assert_eq!(text.lines().count(), oracle.lines().count());
        for (i, (got, want)) in text.lines().zip(oracle.lines()).enumerate() {
            assert_eq!(got, want, "line {}", i + 1);
        }
        println!(
            "HW UDP: seven isolated scenarios, {} trace bytes match",
            capture.len()
        );
    }
}
