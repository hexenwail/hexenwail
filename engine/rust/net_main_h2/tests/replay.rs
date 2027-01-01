// SPDX-License-Identifier: GPL-2.0-or-later
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[path = "../../src/edict_h2.rs"]
mod edict_h2;
#[path = "../../src/server_client_h2.rs"]
mod server_client_h2;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;
#[allow(dead_code)]
#[path = "../../src/net_loop_h2.rs"]
mod net_loop_h2;
#[path = "../../src/net_main_h2.rs"]
mod net_main_h2;

use libc_ffi::{net_activeconnections, net_time};
use net_loop_h2::PollProcedure;
use net_main_h2::*;
use std::ffi::{c_char, c_int, c_void, CStr};
use std::process::Command;
use std::sync::Mutex;

// Production and the native caller both use process-global state.
static ENGINE: Mutex<()> = Mutex::new(());
extern "C" {
    fn observe() -> *const c_char;
    fn double_free(local: c_int);
    fn reset_pool();
    fn max_clients(n: c_int);
    fn set_clock(t: f64);
}

#[cfg(feature = "h2ded_target")]
const FROZEN: &str = include_str!("fixtures/h2ded.txt");
#[cfg(not(feature = "h2ded_target"))]
const FROZEN: &str = include_str!("fixtures/client.txt");

#[test]
fn socket_and_poll_records() {
    // Run each real non-returning Sys_Error case in a fresh copy of this test.
    if let Ok(local) = std::env::var("H2_DOUBLE_FREE") {
        unsafe { double_free(local.parse().unwrap()) };
        panic!("NET_FreeQSocket returned");
    }
    let _guard = ENGINE.lock().unwrap();
    let dedicated = cfg!(feature = "h2ded_target");
    let floors = if dedicated { [12, 6, 9, 1] } else { [25, 13, 9, 2] };
    for (kind, count) in ["socket ", "status ", "poll ", "fatal "].into_iter().zip(floors) {
        assert_eq!(FROZEN.lines().filter(|s| s.starts_with(kind)).count(), count, "{kind}");
    }
    let mut actual = unsafe { CStr::from_ptr(observe()) }.to_str().unwrap().to_owned();
    for local in 0..floors[3] {
        let result = Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "socket_and_poll_records"])
            .env("H2_DOUBLE_FREE", local.to_string())
            .output()
            .unwrap();
        assert_eq!(result.status.code(), Some(77), "{result:?}");
        actual.push_str(std::str::from_utf8(&result.stderr).unwrap());
    }
    assert_eq!(actual.lines().count(), FROZEN.lines().count());
    for (i, (line, expected)) in actual.lines().zip(FROZEN.lines()).enumerate() {
        assert_eq!(line, expected, "record {}", i + 1);
    }
}

#[test]
fn live_connection_limits() {
    let _guard = ENGINE.lock().unwrap();
    unsafe {
        reset_pool();
        // Vary svs.maxclients independently of the size of the existing hunk.
        for limit in 0..=16 {
            max_clients(limit);
            for connected in 0..=17 {
                net_activeconnections = connected;
                let socket = NET_NewQSocket();
                assert_eq!(!socket.is_null(), connected < limit, "{connected}/{limit}");
                if !socket.is_null() {
                    assert_eq!((*socket).disconnected, 0);
                    NET_FreeQSocket(socket);
                    assert_eq!((*socket).disconnected, 1);
                }
            }
        }
    }
}

struct Event {
    id: usize,
    order: *mut Vec<usize>,
}

unsafe extern "C" fn record(arg: *mut c_void) {
    let event = &*arg.cast::<Event>();
    (*event.order).push(event.id);
}

#[test]
fn deadline_grid() {
    let _guard = ENGINE.lock().unwrap();
    // All 3^5 assignments of five nodes to past, present and future. Build
    // expected batches by deadline, latest insertion first within each batch.
    for code in 0..3usize.pow(5) {
        let mut order = Vec::with_capacity(5);
        let mut events: [_; 5] = std::array::from_fn(|id| Event { id, order: &raw mut order });
        let mut nodes = events.each_mut().map(|event| PollProcedure {
            next: std::ptr::null_mut(),
            next_time: 0.0,
            procedure: record,
            arg: std::ptr::from_mut(event).cast(),
        });
        let batch = |id: usize| code / 3usize.pow(id as u32) % 3;
        unsafe {
            set_clock(127.0);
            SetNetTime();
            set_clock(128.0);
            for (id, node) in nodes.iter_mut().enumerate() {
                SchedulePollProcedure(node, (batch(id) as f64 - 1.0) * 0.25);
            }
            assert_eq!({ net_time }, 127.0);
            let mut expected = Vec::with_capacity(5);
            for step in 0..=3 {
                expected.extend((0..5).rev().filter(|&id| batch(id) == step));
                let now = 127.75 + step as f64 * 0.25;
                set_clock(now);
                NET_Poll();
                assert_eq!({ net_time }, now);
                assert_eq!(order, expected, "schedule {code}, batch {step}");
            }
        }
    }
}
