// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[link(name = "hwsv", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
const ARM: &str = "hwsv";
const HOST: &str = concat!(env!("OUT_DIR"), "/host-hwsv/hwsv.so");
const RECORDS: &str = include_str!("fixtures/hwsv.txt");
include!("replay.rs");
