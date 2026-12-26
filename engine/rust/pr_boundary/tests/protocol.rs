// Copyright (C) 2026 Hexenwail contributors.
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Boundary experiment, not a dispatcher. C presents just two blocks: yield a
// builtin (or reject a null call), then return a word. Only indices and values
// survive a yield. C owns the loaded image, stack and the final error transfer.
#![no_std]

#[repr(C)]
pub struct Action {
    tag: i32,
    value: i32,
}

const DONE: i32 = 0;
const BUILTIN: i32 = 1;
const RUN_ERROR: i32 = 2;

#[repr(C)]
pub struct Invocation {
    pc: i32,
    exit_depth: i32,
}

extern "C" {
    fn frame(delta: i32);
    fn Phys_TryRunThink(entity: *mut u8, alive: *mut i32) -> i32;
    fn bad_depth() -> !;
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

// `operand` is one aligned VM word from the *current* image. It may have a
// different backing allocation on the next poll; neither pointer escapes.
#[no_mangle]
pub unsafe extern "C" fn poll_vm(
    invocation: &mut Invocation,
    depth: i32,
    returning: bool,
    operand: *const i32,
) -> Action {
    let _frame = Frame::enter();
    if depth != invocation.exit_depth + 1 {
        bad_depth();
    }
    let value = operand.read();
    let tag = if returning {
        DONE
    } else if value == 0 {
        RUN_ERROR
    } else {
        invocation.pc += 1;
        BUILTIN
    };
    Action { tag, value }
}
