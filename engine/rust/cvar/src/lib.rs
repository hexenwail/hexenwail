// SPDX-License-Identifier: GPL-2.0-or-later
// Test-only: use the engine's own cvar and bounded string copy unchanged.
// The engine callbacks and zone observations live in tests/replay.rs.

#[path = "../../src/cvar.rs"]
pub mod cvar;
#[path = "../../src/strlcpy.rs"]
pub mod strlcpy;
