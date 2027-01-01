// SPDX-License-Identifier: GPL-3.0-or-later
// Compile the same modules as the two net_win_h2 engine archives.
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
pub mod cvar;
#[path = "../../src/net_bsd_h2.rs"]
pub mod net_bsd_h2;
#[path = "../../src/net_ipv4.rs"]
mod net_ipv4;
#[path = "../../src/net_loop_h2.rs"]
pub mod net_loop_h2;
#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src/net_udp_h2.rs"]
pub mod net_udp_h2;
#[path = "../../src/net_udp_socket.rs"]
mod net_udp_socket;
#[path = "../../src/net_win_h2.rs"]
pub mod net_win_h2;
#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;

use net_loop_h2::QSockAddr;
use std::{
    env,
    ffi::{c_char, CStr, CString},
    process::{self, Command},
};

extern "C" {
    fn run_scenario(name: *const c_char);
}

// Minimum trace lengths without the legacy blocking hooks. Each installed
// hook adds 14 events (three time samples, a dispatch and a cancellation).
const CASES: [(&str, i32, usize, usize); 11] = [
    ("tables", 0, 3, 0),
    ("packets", 0, 90, 1),
    ("options", 0, 63, 3),
    ("lookup", 0, 87, 3),
    ("startup", 0, 8, 0),
    ("failures", 0, 82, 5),
    ("bad-ip", 71, 9, 1),
    ("bad-local", 71, 11, 1),
    ("bind-fatal", 71, 20, 1),
    ("listen-fatal", 71, 20, 1),
    ("broadcast-fatal", 71, 18, 1),
];

#[test]
fn winsock_traces() {
    // Globals, the sticky initialization failure and noreturn Sys_Error all
    // require a fresh address space. Exit directly to keep libtest's footer
    // out of the C stdout stream. A crash is never an expected fatal exit.
    const CHILD: &str = "H2_WINSOCK_SCENARIO";
    if let Ok(name) = env::var(CHILD) {
        let name = CString::new(name).unwrap();
        println!("BEGIN TRACE");
        unsafe { run_scenario(name.as_ptr()) };
        process::exit(0);
    }
    let exe = env::current_exe().unwrap();
    let variant = if cfg!(feature = "h2ded_target") { "h2ded" } else { "client" };
    let api = if cfg!(feature = "winsock2") { "winsock2" } else { "legacy" };
    let prefix = format!("{variant} {api} ");
    let mut records = include_str!("fixtures/net_win_h2.txt")
        .split("@@ ")
        .filter_map(|record| record.strip_prefix(&prefix));
    for (name, status, floor, lookups) in CASES {
        let (header, trace) = records.next().expect("missing scenario").split_once('\n').unwrap();
        assert_eq!(header, format!("{name} {status}"));
        let hooks = if api == "legacy" { lookups } else { 0 };
        assert!(trace.lines().count() >= floor + 14 * hooks, "short {name} trace");
        for event in ["install", "dispatch 1", "cancel", "unhook"] {
            assert_eq!(trace.lines().filter(|line| *line == event).count(), hooks, "{name}: {event}");
        }
        let result = Command::new(&exe)
            .args(["--exact", "winsock_traces", "--nocapture"])
            .env(CHILD, name)
            .output().unwrap();
        assert_eq!(result.status.code(), Some(status), "{prefix}{name}: {}", String::from_utf8_lossy(&result.stderr));
        let output = std::str::from_utf8(&result.stdout).unwrap();
        assert_eq!(output.split_once("BEGIN TRACE\n").unwrap().1, trace, "{prefix}{name}");
    }
    assert!(records.next().is_none(), "unexpected {prefix}record");
}

#[test]
fn address_bytes_and_port_order() {
    // The engine hands out byte-aligned addresses. Vary the offset relative
    // to a 4-byte boundary, keeping poison both outside and in sin_zero.
    #[repr(align(4))]
    struct Guard([u8; 24]);
    for offset in 1..=4 {
        let mut guard = Guard([0xa5; 24]);
        let addr = guard.0.as_mut_ptr().wrapping_add(offset).cast::<QSockAddr>();
        let mut expected = guard.0;
        expected[offset..offset + 8].copy_from_slice(&[2, 0, 0xff, 0xff, 192, 0, 2, 9]);
        let input = c"192.0.2.9:65535";
        unsafe {
            assert_eq!(net_udp_h2::string_to_addr(input.as_ptr(), addr), 0);
            assert_eq!(CStr::from_ptr(net_udp_h2::addr_to_string(addr)), input);
            assert_eq!(guard.0, expected);
            for port in 0..=u16::MAX {
                let wide = i32::from(port) + if port % 2 == 0 { 65536 } else { -65536 };
                assert_eq!(net_udp_h2::set_socket_port(addr, wide), 0);
                expected[offset + 2..offset + 4].copy_from_slice(&port.to_be_bytes());
                assert_eq!(net_udp_h2::get_socket_port(addr), i32::from(port));
                assert_eq!(guard.0, expected);
            }
            let mut peer = *addr;
            for i in 0..16 {
                peer.storage[i] ^= 1;
                let original = peer.storage;
                let comparison = match i {
                    0..=1 | 4..=7 => -1,
                    2..=3 => 1,
                    _ => 0,
                };
                assert_eq!(net_udp_h2::addr_compare(addr, &mut peer), comparison);
                assert_eq!(peer.storage, original);
                assert_eq!(guard.0, expected);
                peer.storage[i] ^= 1;
            }
        }
    }
}
