// SPDX-License-Identifier: GPL-2.0-or-later
// Test-only std host; the engine compiles this module in its no_std archive.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;
