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
#[path = "../../src/quakestore.rs"]
pub mod quakestore;
#[path = "../../src/sv_stats.rs"]
mod sv_stats;
#[path = "../../src/host_spawn.rs"]
pub mod host_spawn;
#[path = "../../src/host_reentry.rs"]
pub mod host_reentry;
#[path = "../../src/host_restart.rs"]
pub mod host_restart;
