// SPDX-License-Identifier: GPL-2.0-or-later
#![no_std]

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/c_cast.rs"]
mod c_cast;
#[path = "../../src/pr_movement.rs"]
mod pr_movement;

// HW stuffcmd uses VM_WriteText. Keep the actual production helper, routing
// its byte and string writes to the same ordered host observers as the C.
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/cvar.rs"]
pub mod cvar;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/orientation.rs"]
mod orientation;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/sv_center.rs"]
mod sv_center;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/pr_builtins.rs"]
mod pr_builtins;
#[cfg(feature = "world_trace_hw")]
#[path = "../../src/sizebuf.rs"]
mod sizebuf;
#[cfg(feature = "world_trace_hw")]
mod msg_io {
    use crate::sizebuf::SizeBufC;
    use core::ffi::c_char;
    extern "C" {
        pub fn MSG_WriteByte(buf: *mut SizeBufC, value: i32);
        pub fn MSG_WriteChar(buf: *mut SizeBufC, value: i32);
        pub fn MSG_WriteCoord(buf: *mut SizeBufC, value: f32);
        pub fn MSG_WriteShort(buf: *mut SizeBufC, value: i32);
        pub fn MSG_WriteString(buf: *mut SizeBufC, value: *const c_char);
    }
}
