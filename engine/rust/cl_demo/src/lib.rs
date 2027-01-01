// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Compile the shipping state machine here so the properties can exercise
// private continuations without exporting test hooks from the engine.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
include!("../../src/cl_demo.rs");

#[no_mangle]
pub unsafe extern "C" fn replay_advance() -> Outcome {
    outcome(advance_time().map(|()| 0))
}

// Model an older reader missing a field: the stream is valid but the
// decoded image contains one byte more than the live layout consumes.
#[no_mangle]
pub unsafe extern "C" fn extend_keyframe() {
    let key = &mut HISTORY.keys[0];
    assert!(key.packed.append(1, &[]));
    key.raw_size += 1;
}

#[path = "../../src/client_static.rs"]
pub mod client_static;
#[path = "../../src/packet_error.rs"]
mod packet_error;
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
#[cfg(not(windows))]
#[path = "../../src/fs_unix.rs"]
mod fs_unix;
#[path = "../../src/lookup_batch.rs"]
mod lookup_batch;
#[path = "../../src/quakefs.rs"]
pub mod streams;
// Rust-to-Rust calls are not intercepted by ld --wrap. Select the same
// fixture at the open/path boundary; reads, seeks and closes stay real.
mod quakefs {
    pub(crate) use super::streams::{FSHandleC, gameflags, GAME_PORTALS, FS_fread, FS_fclose,
                            FS_fseek, FS_fgetc};
    use std::ffi::{c_char, c_long};
    // A committed key records its resume offset exactly once, including
    // when the index thins. Count it without instrumenting production.
    #[allow(non_snake_case)]
    pub unsafe fn FS_ftell(file: *mut FSHandleC) -> c_long {
        extern "C" { fn captured(); }
        captured();
        super::streams::FS_ftell(file)
    }
    extern "C" {
        #[link_name = "__wrap_FS_OpenFileHandle"]
        pub fn FS_OpenFileHandle(name: *const c_char, handle: *mut FSHandleC, id: *mut u32) -> c_long;
        #[link_name = "__wrap_FS_MakePath_BUF"]
        pub fn FS_MakePath_BUF(base: i32, error: *mut i32, dst: *mut c_char, cap: usize,
                               name: *const c_char) -> *mut c_char;
    }
}
#[path = "../../src/quakestore.rs"]
pub mod quakestore;
const CLIENT: bool = true;
const HWSV: bool = false;
const H2W_INTEGRATED: bool = true;
#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src/zone.rs"]
pub mod zone;
#[path = "../../src/cvar.rs"]
pub mod cvar;
#[path = "../../hashindex/src/ffi.rs"]
pub mod hashindex;

// Map and disconnect can replace command tokens and client state. Route
// the engine's command API to the same event source as the C oracle.
mod cmd {
    use super::vm_callback::VmResult;
    use std::ffi::{c_char, c_int};
    pub const SRC_COMMAND: c_int = 1;
    extern "C" {
        pub static mut cmd_source: c_int;
        pub fn Cmd_Argc() -> c_int;
        pub fn Cmd_Argv(n: c_int) -> *const c_char;
        pub fn Cbuf_InsertText(text: *const c_char);
        fn Cmd_ExecuteString(text: *const c_char, source: c_int);
    }
    pub unsafe fn execute_string(text: *const c_char, source: c_int) -> VmResult<()> {
        Cmd_ExecuteString(text, source);
        Ok(())
    }
}

mod vm_callback {
    pub struct Cancelled;
    pub type VmResult<T> = Result<T, Cancelled>;
    pub unsafe fn invoke(callback: unsafe extern "C" fn()) -> VmResult<()> {
        extern "C" { fn Cmd_TryInvoke(callback: unsafe extern "C" fn()) -> i32; }
        if Cmd_TryInvoke(callback) == 0 { Ok(()) } else { Err(Cancelled) }
    }
}

#[cfg(test)]
#[link(name = "demo_gl", kind = "static", modifiers = "+whole-archive")]
extern "C" {}
#[cfg(test)]
#[path = "../tests/replay.rs"]
mod replay;
#[cfg(test)]
#[path = "../tests/properties.rs"]
mod properties;
