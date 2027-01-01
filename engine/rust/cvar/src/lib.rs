// SPDX-License-Identifier: GPL-2.0-or-later
// Test-only: use the engine's own cvar and bounded string copy unchanged.
// The engine callbacks and zone observations live in tests/replay.rs.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/cvar.rs"]
pub mod cvar;
#[path = "../../src/pr_mod_cvars.rs"]
pub mod pr_mod_cvars;
#[path = "../../src/strlcpy.rs"]
pub mod strlcpy;
