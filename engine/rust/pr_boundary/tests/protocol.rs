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

#[repr(C)]
struct Entities {
    this: i32,
    other: i32,
}

extern "C" {
    fn frame(delta: i32);
    fn drive(function: i32) -> Action;
    fn replace_entities(next: Entities) -> Entities;
    fn bad_depth() -> !;
}

// The C host checks the live count *before* any possible jump. The server
// and movement guards must survive their nested FFI calls, unlike the poll.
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
pub unsafe extern "C" fn server() -> Action {
    let _frame = Frame::enter();
    drive(1)
}

#[no_mangle]
pub unsafe extern "C" fn movement(touch: i32) -> Action {
    let _frame = Frame::enter();
    let saved = replace_entities(Entities { this: 31, other: 32 });
    let action = drive(touch);
    if action.tag == DONE {
        replace_entities(saved);
    }
    action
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
