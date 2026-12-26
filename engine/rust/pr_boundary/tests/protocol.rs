// Copyright (C) 2026 Hexenwail contributors.
// SPDX-License-Identifier: GPL-2.0-or-later
#![no_std]

extern "C" {
    fn frame(delta: i32);
    fn Phys_TryRunThink(entity: *mut u8, alive: *mut i32) -> i32;
}

// The server guard survives nested FFI. The C driver also checks the
// real world-link cursor before it can transfer to the host.
struct Frame;
impl Frame {
    fn enter() -> Self {
        unsafe { frame(1) };
        Self
    }
}
impl Drop for Frame {
    fn drop(&mut self) {
        unsafe { frame(-1) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn server(entity: *mut u8, alive: *mut i32) -> i32 {
    let _frame = Frame::enter();
    Phys_TryRunThink(entity, alive)
}
