// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[link(name = "parse_gl", kind = "static")]
extern "C" {}
const FIXTURE: &str = include_str!("fixtures/GLQUAKE.txt");
include!("replay.rs");
