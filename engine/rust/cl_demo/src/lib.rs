// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Compile the shipping state machine here so the properties can exercise
// private continuations without exporting test hooks from the engine.
include!("../../src/cl_demo.rs");

#[path = "../../src/client_static.rs"]
pub mod client_static;
#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;
#[path = "../../src/msg_io.rs"]
pub mod msg_io;
#[path = "../../src/strlcpy.rs"]
pub mod strlcpy;
#[path = "../../src/strlcat.rs"]
pub mod strlcat;
#[path = "../../src/fs_bases.rs"]
pub mod fs_bases;
#[path = "../../src/quakefs.rs"]
pub mod quakefs;
#[path = "../../src/quakestore.rs"]
pub mod quakestore;
const CLIENT: bool = true;
#[path = "../../src/zone.rs"]
pub mod zone;
#[path = "../../src/cvar.rs"]
pub mod cvar;
#[path = "../../hashindex/src/ffi.rs"]
pub mod hashindex;

// As in the archive without pr_exec_live, filesystem callbacks are direct.
mod vm_callback {
    pub unsafe fn invoke(callback: unsafe extern "C" fn()) -> Result<(), core::convert::Infallible> {
        callback();
        Ok(())
    }
}

#[cfg(test)]
#[link(name = "demo_gl", kind = "static")]
extern "C" {}
#[cfg(test)]
#[path = "../tests/replay.rs"]
mod replay;
#[cfg(test)]
#[path = "../tests/properties.rs"]
mod properties;
