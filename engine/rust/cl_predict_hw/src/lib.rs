// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Include in the same module so tests can inspect private fields and the FFI
// cursor without adding test accessors to the shipping static library.
include!("../../src/cl_predict_hw.rs");

#[path = "../../src/msg_io.rs"]
mod msg_io;
#[path = "../../src/physent.rs"]
mod physent;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;

#[cfg(test)]
#[path = "../tests/replay.rs"]
mod replay;
