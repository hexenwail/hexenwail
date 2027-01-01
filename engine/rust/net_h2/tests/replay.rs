// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II's Unix transport, using the same modules as the engine archive.
#![allow(dead_code, non_snake_case)]
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[path = "../../src/edict_h2.rs"]
mod edict_h2;
#[path = "../../src/server_client_h2.rs"]
mod server_client_h2;
#[cfg(not(feature = "h2ded_target"))]
#[path = "../../src/client_static.rs"]
mod client_static;
#[cfg(not(feature = "h2ded_target"))]
#[path = "../../src/fs_handle.rs"]
mod quakefs;
#[path = "../../src/cvar.rs"]
mod cvar;
#[path = "../../src/net_bsd_h2.rs"]
mod net_bsd_h2;
#[path = "../../src/net_ipv4.rs"]
mod net_ipv4;
#[path = "../../src/net_loop_h2.rs"]
mod net_loop_h2;
#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src/net_udp_h2.rs"]
mod net_udp_h2;
#[path = "../../src/net_udp_socket.rs"]
mod net_udp_socket;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;

use net_loop_h2::QSockAddr;
use std::ffi::{c_char, c_int, CStr, CString};
use std::net::{Ipv4Addr, SocketAddrV4};

extern "C" {
    fn observe(name: *const c_char) -> *const c_char;
    fn wire_matches(addr: *const QSockAddr, octets: *const u8, port: u16) -> c_int;
}

// The original scenarios each start with fresh engine globals (notably the
// local prefix in the pre-init UDP case). Exec rather than fork inside libtest.
fn check(name: &str, frozen: &str, records: usize) {
    assert_eq!(frozen.lines().count(), records, "{name} fixture");
    if std::env::var_os("H2_TRANSPORT_CHILD").is_none() {
        let output = std::process::Command::new(std::env::current_exe().unwrap())
            .args(["--exact", name])
            .env("H2_TRANSPORT_CHILD", "1")
            .output()
            .unwrap();
        let stdout = String::from_utf8_lossy(&output.stdout);
        assert!(
            output.status.success() && stdout.contains(&format!("test {name} ... ok")),
            "{name}: {}\n{stdout}\n{}",
            output.status,
            String::from_utf8_lossy(&output.stderr)
        );
        return;
    }
    let scenario = CString::new(name).unwrap();
    let actual = unsafe { CStr::from_ptr(observe(scenario.as_ptr())) };
    assert_eq!(actual.to_str().unwrap(), frozen);
}

#[cfg(feature = "h2ded_target")]
#[test]
fn dedicated() {
    check("dedicated", include_str!("fixtures/dedicated.txt"), 31);
}

#[cfg(not(feature = "h2ded_target"))]
#[test]
fn tables() {
    check("tables", include_str!("fixtures/tables.txt"), 46);
}

#[cfg(not(feature = "h2ded_target"))]
#[test]
fn loopback() {
    check("loopback", include_str!("fixtures/loopback.txt"), 13);
}

#[cfg(not(feature = "h2ded_target"))]
#[test]
fn udp() {
    check("udp", include_str!("fixtures/udp.txt"), 28);
}

#[cfg(not(feature = "h2ded_target"))]
#[test]
fn init() {
    check("init", include_str!("fixtures/init.txt"), 5);
}

#[test]
fn ipv4_wire_contract() {
    use net_udp_h2 as udp;
    // Never cast byte-aligned qsockaddr storage to a sockaddr_in reference.
    #[repr(C, align(4))]
    struct Guarded(u8, QSockAddr, u8);
    let set_port = unsafe { net_bsd_h2::net_landrivers[0].set_socket_port.unwrap() };
    for port in 0..=u16::MAX {
        let [a, b] = port.to_be_bytes();
        let ip = Ipv4Addr::new(a, b, !a, !b);
        let text = CString::new(SocketAddrV4::new(ip, port).to_string()).unwrap();
        let mut buf = Guarded(0xcc, QSockAddr { storage: [0xa5; 16] }, 0xdd);
        unsafe {
            assert_eq!(udp::string_to_addr(text.as_ptr(), &mut buf.1), 0);
            assert_eq!(wire_matches(&buf.1, ip.octets().as_ptr(), port), 1);
            assert_eq!(udp::get_socket_port(&mut buf.1), i32::from(port));
            assert_eq!(CStr::from_ptr(udp::addr_to_string(&mut buf.1)), text.as_c_str());
            let mut other = buf.1;
            other.storage[15] ^= 1;
            assert_eq!(udp::addr_compare(&mut buf.1, &mut other), 0);
            assert_eq!(set_port(&mut buf.1, i32::from(!port)), 0);
            assert_eq!(wire_matches(&buf.1, ip.octets().as_ptr(), !port), 1);
            assert_eq!(udp::addr_compare(&mut buf.1, &mut other), 1);
        }
        assert_eq!((buf.0, buf.2), (0xcc, 0xdd));
    }
}

#[cfg(not(feature = "h2ded_target"))]
#[test]
fn loopback_queue() {
    use net_loop_h2::*;
    use sizebuf::SizeBufC;
    extern "C" {
        static mut net_message: SizeBufC;
    }
    // No other test uses the parent's loopback state. The ABI scenarios run
    // in their own processes. A reliable frame followed by an unreliable one
    // checks alignment, FIFO compaction, acknowledgement and empty reads.
    unsafe {
        let mut client: QSocket = std::mem::zeroed();
        let mut server: QSocket = std::mem::zeroed();
        client.driverdata = &raw mut server;
        server.driverdata = &raw mut client;
        client.can_send = 1;
        let mut output = [0; 32768];
        net_message.data = output.as_mut_ptr();
        net_message.maxsize = output.len() as i32;
        let mut payload = [0; 32768];
        for (i, b) in payload.iter_mut().enumerate() {
            *b = (i ^ (i >> 8)) as u8;
        }
        let mut data: SizeBufC = std::mem::zeroed();
        data.data = payload.as_mut_ptr();
        data.maxsize = payload.len() as i32;
        for n in [0usize, 1, 2, 3, 4, 255, 256, 257, 4095, 32756] {
            data.cursize = n as i32;
            assert_eq!(Loop_SendMessage(&raw mut client, &mut data), 1);
            assert_eq!(Loop_CanSendMessage(&raw mut client), 0);
            assert_eq!(Loop_CanSendUnreliableMessage(&raw mut client), 1);
            data.cursize = 3;
            assert_eq!(Loop_SendUnreliableMessage(&raw mut client, &mut data), 1);
            let split = 4 + n.next_multiple_of(4);
            assert_eq!(server.receive_message_length as usize, split + 8);
            assert_eq!(server.receive_message[0], 1);
            assert_eq!(&server.receive_message[1..3], &(n as u16).to_le_bytes());
            assert_eq!(&server.receive_message[4..4 + n], &payload[..n]);
            assert_eq!(&server.receive_message[split..split + 3], &[2, 3, 0]);
            if split + 8 == output.len() {
                assert_eq!(Loop_SendUnreliableMessage(&raw mut client, &mut data), 0);
            }
            for (kind, len) in [(1, n), (2, 3)] {
                assert_eq!(Loop_GetMessage(&raw mut server), kind);
                assert_eq!({ net_message.cursize }, len as i32);
                assert_eq!(&output[..len], &payload[..len]);
                assert_eq!(Loop_CanSendMessage(&raw mut client), 1);
            }
            assert_eq!(Loop_GetMessage(&raw mut server), 0);
        }

        // Leave eight bytes free. Five payload bytes plus three header
        // fields appear to fit but would overwrite the adjacent address
        // after skipping the alignment byte. Four must still fit exactly.
        let split = NET_MAXMESSAGE - 8;
        data.cursize = (split - 4) as i32;
        assert_eq!(Loop_SendMessage(&raw mut client, &mut data), 1);
        server.receive_message[split..].fill(0xa5);
        server.addr.storage.fill(0xcc);
        data.cursize = 5;
        assert_eq!(Loop_SendUnreliableMessage(&raw mut client, &mut data), 0);
        assert_eq!(server.receive_message_length as usize, split);
        assert_eq!(&server.receive_message[split..], &[0xa5; 8]);
        assert_eq!(server.addr.storage, [0xcc; 16]);
        assert_eq!(Loop_CanSendMessage(&raw mut client), 0);
        data.cursize = 4;
        assert_eq!(Loop_SendUnreliableMessage(&raw mut client, &mut data), 1);
        assert_eq!(server.receive_message_length as usize, NET_MAXMESSAGE);
        assert_eq!(&server.receive_message[split..split + 4], &[2, 4, 0, 0xa5]);
        assert_eq!(&server.receive_message[split + 4..], &payload[..4]);
        assert_eq!(server.addr.storage, [0xcc; 16]);
        assert_eq!(Loop_CanSendMessage(&raw mut client), 0);
        assert_eq!(Loop_GetMessage(&raw mut server), 1);
        assert_eq!({ net_message.cursize } as usize, split - 4);
        assert_eq!(&output[..split - 4], &payload[..split - 4]);
        assert_eq!(Loop_CanSendMessage(&raw mut client), 1);
        assert_eq!(Loop_GetMessage(&raw mut server), 2);
        assert_eq!({ net_message.cursize }, 4);
        assert_eq!(&output[..4], &payload[..4]);
        assert_eq!(Loop_GetMessage(&raw mut server), 0);
        net_message = std::mem::zeroed();
    }
}
