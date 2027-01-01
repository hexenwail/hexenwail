// SPDX-License-Identifier: GPL-2.0-or-later
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src/strlcpy.rs"]
mod strlcpy;
#[path = "host.rs"]
mod zone;
const CLIENT: bool = false;
const FIXTURE: &str = include_str!("fixtures/serveronly.txt");
mod replay;
