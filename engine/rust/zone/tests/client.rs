// SPDX-License-Identifier: GPL-2.0-or-later
#[link(name = "zone_client", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
const CLIENT: bool = true;
const FIXTURE: &str = include_str!("fixtures/client.txt");
mod replay;
