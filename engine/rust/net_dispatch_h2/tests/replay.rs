// SPDX-License-Identifier: GPL-2.0-or-later
#![allow(dead_code, non_snake_case)]
include!("trace.rs");

#[test]
fn dispatch_trace() {
    #[cfg(not(feature = "h2ded_target"))]
    trace("dispatch_trace", include_str!("fixtures/client.txt"), &[
        ("", 305), ("search ", 55), ("connect ", 19), ("cache=", 9), ("accept ", 7),
        ("limit ", 13), ("can ", 38), ("get ", 31), ("send ", 31), ("unreliable ", 23),
        ("at timeout ", 2), ("past timeout ", 2), ("close ", 3), ("broadcast ", 7), ("print ", 38),
    ]);
    #[cfg(feature = "h2ded_target")]
    trace("dispatch_trace", include_str!("fixtures/h2ded.txt"), &[
        ("", 114), ("accept ", 2), ("limit ", 7), ("can ", 27), ("get ", 18),
        ("send ", 18), ("unreliable ", 12), ("at timeout ", 1), ("past timeout ", 1),
        ("close ", 2), ("broadcast ", 6), ("print ", 9),
    ]);
}

#[test]
fn broadcast_recipients() {
    extern "C" {
        fn setup_broadcast(n: i32, active: u32, connected: u32, local: u32) -> *mut sizebuf::SizeBufC;
        fn client_cursor() -> i32;
        static mut recipients: u32;
        static mut messagesSent: i32;
    }
    // Every active subset at every client count. Missing connections must
    // suppress delivery, but loopback only suppresses wire accounting.
    for n in 0..=16 {
        for active in 0..(1u32 << n) {
            for connected in [0xffff, 0xa55a] {
                let local = if cfg!(feature = "h2ded_target") { 0 } else { active.rotate_right(1) };
                let expected = active & connected;
                unsafe {
                    let buf = setup_broadcast(n, active, connected, local);
                    assert_eq!(net_dispatch_h2::NET_SendToAll(buf, 30.0), 0);
                    assert_eq!({ recipients }, expected);
                    assert_eq!({ messagesSent } - 9, (expected & !local).count_ones() as i32);
                    assert_eq!(client_cursor(), n);
                }
            }
        }
    }
}
