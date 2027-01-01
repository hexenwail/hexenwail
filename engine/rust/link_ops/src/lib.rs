// SPDX-License-Identifier: GPL-2.0-or-later
//
// Test-only std host for the engine's unmodified intrusive list operations.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/link_ops.rs"]
pub mod link_ops;
