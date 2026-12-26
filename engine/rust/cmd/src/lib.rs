// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Compile the production modules without the staticlib's panic handler.
include!(concat!(env!("OUT_DIR"), "/callbacks.rs"));

#[path = "../../src/cmd.rs"]
pub mod cmd;
#[path = "../../src/cvar.rs"]
pub mod cvar;
#[path = "../../src/host_save.rs"]
pub mod host_save;
#[path = "../../src/msg_io.rs"]
pub mod msg_io;
#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;
#[path = "../../src/strlcat.rs"]
pub mod strlcat;
#[path = "../../src/strlcpy.rs"]
pub mod strlcpy;
#[path = "../../src/zone.rs"]
pub mod zone;
