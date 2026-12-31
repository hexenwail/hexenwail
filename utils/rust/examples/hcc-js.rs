// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
//! Byte compatibility with the four jsHexen2-hcc 1.0.7 release builds only.
#![forbid(unsafe_code)]

const FROZEN_HW: bool = false;
const JS_RELEASE: bool = true;
#[path = "../src/bin/hcc/mod.rs"]
mod compiler;
use compiler::main;
