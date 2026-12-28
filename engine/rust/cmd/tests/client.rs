// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[link(name = "client", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
const ARM: &str = "client";
const CLIENT: bool = true;
const HWSV: bool = false;
const MUSIC: bool = true;
const HOST: &str = concat!(env!("OUT_DIR"), "/host-listen/listen.so");
const RECORDS: &str = include_str!("fixtures/client.txt");
include!(concat!(env!("OUT_DIR"), "/callbacks.rs"));
include!("replay.rs");
include!("signon.rs");
#[path = "../../src/host_create.rs"]
pub mod host_create;
