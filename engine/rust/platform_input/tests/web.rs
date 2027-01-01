// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
mod replay;
use replay::engine::cvar;

#[link(name = "input_web", kind = "static")]
extern "C" {}

#[test]
fn replay_web() {
    replay::check(include_str!("fixtures/web.txt"), true);
}
