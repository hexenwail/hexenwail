// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[link(name = "nosound", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
const ARM: &str = "nosound";
const HOST: &str = concat!(env!("OUT_DIR"), "/host-listen/listen.so");
const RECORDS: &str = include_str!("fixtures/nosound.txt");
include!("replay.rs");
