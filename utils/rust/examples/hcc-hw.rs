// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
//! Release compiler for the frozen HW and Siege sources only (#706, #767).
//! Keep historical call clobbers out of the standalone mod compiler.
#![forbid(unsafe_code)]

const FROZEN_HW: bool = true;
const JS_RELEASE: bool = false;
#[path = "../src/bin/hcc/mod.rs"]
mod compiler;
use compiler::main;
