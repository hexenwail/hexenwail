// SPDX-License-Identifier: GPL-2.0-or-later
// These are the same modules and feature gates as the production archive.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[cfg(all(feature = "net_dgrm_control", not(feature = "h2ded_target")))]
#[path = "../../src/cl_colors.rs"]
mod cl_colors;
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
#[path = "../../src/net_udp_socket.rs"]
mod net_udp_socket;
#[path = "../../src/net_dgrm_h2.rs"]
mod net_dgrm_h2;
#[path = "../../src/edict_h2.rs"]
mod edict_h2;
#[path = "../../src/server_client_h2.rs"]
mod server_client_h2;
#[path = "../../src/net_state_h2.rs"]
mod net_state_h2;
#[cfg(not(feature = "h2ded_target"))]
#[path = "../../src/packet_error.rs"]
mod packet_error;
#[path = "../../src/net_dispatch_h2.rs"]
mod net_dispatch_h2;
#[cfg(feature = "net_lifecycle_h2")]
#[path = "../../src/host_args.rs"]
mod host_args;
#[cfg(feature = "net_lifecycle_h2")]
#[path = "../../src/net_lifecycle_h2.rs"]
mod net_lifecycle_h2;
#[path = "../../src/net_loop_h2.rs"]
mod net_loop_h2;
#[path = "../../src/net_main_h2.rs"]
mod net_main_h2;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;

// Keep the global network state isolated from the property tests. The marker
// separates libtest's own stdout from the C callbacks; observe exits directly
// so nothing gets appended after the last console or error record.
fn trace(test: &str, expected: &str, floors: &[(&str, usize)]) {
    use std::{env, io::Write, process::Command};
    extern "C" {
        fn observe(fatal: i32) -> !;
    }
    const CHILD: &str = "H2_NET_TRACE_CHILD";
    const MARKER: &str = "\n--- net_main ---\n";
    if let Ok(arg) = env::var(CHILD) {
        print!("{MARKER}");
        std::io::stdout().flush().unwrap();
        unsafe { observe(arg.parse().unwrap()) }
    }
    let mut actual = String::new();
    for fatal in 0..=i32::from(cfg!(feature = "net_lifecycle_h2")) {
        let output = Command::new(env::current_exe().unwrap())
            .args(["--exact", test, "--nocapture"])
            .env(CHILD, fatal.to_string())
            .output().unwrap();
        assert_eq!(output.status.code(), Some(if fatal == 1 { 7 } else { 0 }),
                   "{test}: {}", String::from_utf8_lossy(&output.stderr));
        let text = std::str::from_utf8(&output.stdout).unwrap();
        actual.push_str(text.split_once(MARKER).expect("child did not execute").1);
    }
    for &(kind, count) in floors {
        assert_eq!(expected.lines().filter(|s| s.starts_with(kind)).count(), count, "{kind}");
    }
    let mut lines = actual.split_inclusive('\n');
    for (i, line) in expected.split_inclusive('\n').enumerate() {
        assert_eq!(lines.next(), Some(line), "{test} record {}", i + 1);
    }
    assert_eq!(lines.next(), None);
}
