// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Separate process: the two real adapters export the same symbols.
extern crate cl_demo_rs as _;
#[link(name = "demo_web", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
mod replay;
