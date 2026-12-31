// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

const FROZEN_HW: bool = false;
const JS_RELEASE: bool = false;
#[path = "hcc/mod.rs"]
mod compiler;
use compiler::main;
