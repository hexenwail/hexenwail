// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Use the production MSG readers and the same test-only net_message as msg_io.
pub use msg_io_rs::{msg_io, net_message, sizebuf};

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/brush_types.rs"]
mod brush_types;
#[path = "../../src/cl_clock.rs"]
mod cl_clock;
#[path = "../../src/cl_colors.rs"]
mod cl_colors;
#[path = "../../src/cl_entities_hw.rs"]
pub mod cl_entities_hw;
#[path = "../../src/cl_parse_h2.rs"]
mod cl_parse_h2;
#[path = "../../src/packet_error.rs"]
mod packet_error;
