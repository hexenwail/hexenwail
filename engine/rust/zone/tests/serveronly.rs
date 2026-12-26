// SPDX-License-Identifier: GPL-2.0-or-later
#[link(name = "zone_serveronly", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
const CLIENT: bool = false;
const FIXTURE: &str = include_str!("fixtures/serveronly.txt");
mod replay;
