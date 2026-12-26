// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[link(name = "h2ded", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
const ARM: &str = "h2ded";
const HOST: &str = concat!(env!("OUT_DIR"), "/host-h2ded/h2ded.so");
const RECORDS: &str = include_str!("fixtures/h2ded.txt");
include!("replay.rs");
