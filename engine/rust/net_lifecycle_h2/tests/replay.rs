// SPDX-License-Identifier: GPL-2.0-or-later
#![allow(dead_code, non_snake_case)]
#[cfg(not(feature = "h2ded_target"))]
#[path = "../../src/client_static.rs"]
mod client_static;
#[cfg(not(feature = "h2ded_target"))]
#[path = "../../src/fs_handle.rs"]
mod quakefs;
include!("../../net_dispatch_h2/tests/trace.rs");

#[test]
fn lifecycle_trace() {
    #[cfg(not(feature = "h2ded_target"))]
    trace("lifecycle_trace", include_str!("fixtures/client.txt"), &[
        ("", 480), ("allocate ", 28), ("clock ", 136), ("register ", 42), ("init ", 18),
        ("listen ", 10), ("started ", 5), ("command ", 17), ("state ", 17), ("queue ", 4),
        ("set ", 4), ("search ", 66), ("poll ", 35), ("row ", 10), ("print ", 38),
        ("lists ", 15), ("close ", 6), ("shutdown ", 8), ("error at driver=3: Network not available!", 1),
    ]);
    #[cfg(feature = "h2ded_target")]
    trace("lifecycle_trace", include_str!("fixtures/h2ded.txt"), &[
        ("", 118), ("allocate ", 20), ("clock ", 19), ("register ", 15), ("init ", 15),
        ("listen ", 8), ("started ", 4), ("print ", 5), ("lists ", 12), ("close ", 6),
        ("shutdown ", 8), ("error at driver=3: Network not available!", 1),
    ]);
}

#[cfg(not(feature = "h2ded_target"))]
unsafe fn port_range() {
    use std::fmt::Write;
    extern "C" {
        fn set_port(value: *const std::ffi::c_char);
        static mut net_hostport: i32;
        static mut DEFAULTnet_hostport: i32;
    }
    // Drive the registered port handler, including the two invalid endpoints
    // of the u16 domain. Rejections must leave both globals unchanged.
    let mut value = String::with_capacity(8);
    let mut expected = net_hostport;
    for port in -1..=65536 {
        value.clear();
        write!(&mut value, "{port}\0").unwrap();
        set_port(value.as_ptr().cast());
        if (1..65535).contains(&port) {
            expected = port;
        }
        assert_eq!((net_hostport, DEFAULTnet_hostport), (expected, expected));
    }
}

#[test]
fn driver_availability() {
    extern "C" {
        fn start_drivers(fail: i32, dedicated: i32, listen: i32);
        fn driver_mask() -> i32;
        static mut net_numsockets: i32;
    }
    // Every driver subset (dedicated all-failed is the fatal trace above).
    // The client-only local slot is independent of the -listen switch.
    for dedicated in i32::from(cfg!(feature = "h2ded_target"))..=1 {
        for listen in 0..=1 {
            for fail in 0..(8 - dedicated) {
                unsafe {
                    start_drivers(fail, dedicated, listen);
                    assert_eq!(driver_mask(), 7 ^ fail);
                    assert_eq!({ net_numsockets }, 5 - dedicated);
                    #[cfg(not(feature = "h2ded_target"))]
                    {
                        assert_eq!({ net_dispatch_h2::net_listening }, dedicated | listen);
                        if fail == 0 && dedicated == 0 { port_range(); }
                    }
                    net_lifecycle_h2::NET_Shutdown();
                    assert_eq!(driver_mask(), 0);
                }
            }
        }
    }
}
