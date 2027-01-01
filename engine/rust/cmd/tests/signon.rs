// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The H2 arms use the engine layouts and the production signon handler.
#[path = "../../src/server_client_h2.rs"]
pub mod server_client_h2;
#[path = "../../src/edict_h2.rs"]
pub mod edict_h2;
#[path = "../../src/net_loop_h2.rs"]
pub mod net_loop_h2;
#[path = "../../src/pr_records.rs"]
pub mod pr_records;
#[path = "../../src/c_cast.rs"]
pub mod c_cast;
#[path = "../../src/ping.rs"]
mod ping;
#[path = "../../src/quakestore.rs"]
pub mod quakestore;
#[path = "../../src/sv_localmodels.rs"]
mod sv_localmodels;
#[path = "../../src/sv_stats.rs"]
mod sv_stats;
#[path = "../../src/sv_signon.rs"]
mod sv_signon;
#[path = "../../src/host_spawn.rs"]
pub mod host_spawn;
#[path = "../../src/cl_colors.rs"]
mod cl_colors;
#[path = "../../src/host_reentry.rs"]
pub mod host_reentry;
#[path = "../../src/host_restart.rs"]
pub mod host_restart;

#[test]
fn player_colors() {
    // Console and signon retain the full signed shift; HW and skins do not.
    for (packed, raw) in [(0x12a, 18), (-214, -14)] {
        assert_eq!(cl_colors::raw_components(packed), (raw, 10));
        assert_eq!(cl_colors::color_components(packed), (2, 10));
    }
    // Mask before clamping; a missing pants color follows the shirt.
    assert_eq!(cl_colors::from_command(0x12, Some(-1)), 0x2d);
    assert_eq!(cl_colors::from_command(14, None), 0xdd);
    assert_eq!(cl_colors::from_command(-13, Some(16)), 0x30);
    assert_eq!(cl_colors::team(0x2d), 14.0);
    assert_eq!(cl_colors::team(-1), 16.0);
}

#[test]
fn h2_ping_report() {
    let mut times = [0.0; 16];
    assert_eq!(ping::h2(&times), 0);
    // Count even the unfilled slots and truncate negative values toward zero.
    times[0] = -0.25;
    times[15] = 0.0625;
    assert_eq!(ping::h2(&times), -11);
    // The half second disappears in a left-to-right f32 sum but not in f64.
    times[..3].copy_from_slice(&[16_777_216.0, 0.5, -16_777_216.0]);
    assert_eq!(ping::h2(&times), 3);
    times[0] = f32::INFINITY;
    assert_eq!(ping::h2(&times), i32::MAX);
    times[0] = f32::NAN;
    assert_eq!(ping::h2(&times), 0);
}

#[test]
fn js_signon() {
    extern "C" { fn run_js_signon(); }
    isolated("js_signon", || unsafe { run_js_signon() });
}
