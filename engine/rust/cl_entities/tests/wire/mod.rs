// SPDX-License-Identifier: GPL-2.0-or-later
// The C wire tests supply the active packet reader instead of the engine.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

pub(crate) mod msg_io {
    pub use crate::libc_ffi::MSG_ReadByte;
    extern "C" {
        pub static mut msg_badread: i32;
        pub static mut msg_readcount: i32;
    }
}

#[path = "../../../src/cl_effect.rs"]
pub(crate) mod cl_effect;
#[cfg(not(test))]
#[path = "../../../src/cl_packed_hw.rs"]
mod cl_packed_hw;
