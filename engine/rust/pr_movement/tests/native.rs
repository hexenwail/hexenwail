// SPDX-License-Identifier: GPL-2.0-or-later
#![no_std]

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/c_cast.rs"]
mod c_cast;
#[path = "../../src/pr_movement.rs"]
mod pr_movement;

// HW stuffcmd uses VM_WriteText. Compile the production MSG writers and
// observe the two reservations at the C sizebuf boundary.
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/cvar.rs"]
pub mod cvar;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/orientation.rs"]
mod orientation;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/sv_center.rs"]
mod sv_center;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/pr_builtins.rs"]
mod pr_builtins;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/sizebuf.rs"]
mod sizebuf;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/msg_io.rs"]
#[expect(dead_code, reason = "the movement replay only sends stufftext")]
pub mod msg_io;
