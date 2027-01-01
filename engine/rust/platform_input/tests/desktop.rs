// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
mod replay;
use replay::engine::cvar;

#[link(name = "input_desktop", kind = "static")]
extern "C" {}

#[test]
fn replay_desktop() {
    replay::check(include_str!("fixtures/desktop.txt"), false);
}
