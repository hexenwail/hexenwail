// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{run, Outcome, Statement};
use core::slice;

#[repr(C)]
pub struct Function {
    first: i32,
    start: i32,
    locals: i32,
    profile: i32,
    name: i32,
    file: i32,
    num_params: i32,
    widths: [u8; 8],
}

#[repr(C)]
struct Caller {
    statement: i32,
    function: *mut Function,
}

// Only these scalars survive a yield. Stack and image storage belong to the
// caller; a nested VM entry gets a new Invocation but uses the same stacks.
#[repr(C)]
#[derive(Default)]
pub struct Invocation {
    pub(super) pc: i32,
    pub(super) steps: i32,
    pub(super) switch: f32,
    pub(super) switching: i32,
    charged: i32,
    base: i32,
}

// Stable across image switches; the buffers are shared by nested calls.
#[repr(C)]
struct Storage {
    stack: *mut Caller,
    locals: *mut f32,
    tail_slack: i32,
}

#[repr(C)]
pub struct Image {
    words: *mut f32,
    code: *const Statement,
    functions: *mut Function,
    storage: *const Storage,
    current: *mut Function,
    statement: i32,
    argc: i32,
    depth: i32,
    used: i32,
    pub(super) num_globals: i32,
    num_statements: i32,
    num_functions: i32,
    num_builtins: i32,
    v6: i32,
    quake: i32,
    edicts: *mut super::entities::Edicts,
    leaves: *const Option<unsafe extern "C" fn(*mut f32)>,
}

impl Image {
    pub(super) fn entity(&mut self, g: &mut [f32], st: &Statement) -> Result<(), i32> {
        // VM_Poll has entered a function of this image. The host supplies
        // disjoint edict storage whenever entity operations are permitted.
        let function = unsafe { self.current.offset_from(self.functions) } as i32;
        let ed = unsafe { self.edicts.as_mut() }.ok_or(2)?;
        super::entities::execute(g, st, ed, function, self.quake != 0)
    }
}

const OFS_PARM0: usize = 4;
const OFS_RETURN: usize = 1;
pub(super) const BUILTIN: i32 = 6;
const BAD_ENTRY: i32 = 7;
const BUILTIN_ENTRY: i32 = 8;
const BAD_CALL: i32 = 9;
const BAD_BUILTIN: i32 = 10;
const STACK_FULL: i32 = 11;
const LOCALS_FULL: i32 = 12;

// Frame indices, widths and ranges were validated at load time. Function
// numbers in writable globals are different: check them at every call.
impl Image {
    fn enter(&mut self, g: &mut [f32], function: *mut Function) -> Result<i32, i32> {
        unsafe {
            (*self.storage).stack.add(self.depth as usize).write(Caller {
                statement: self.statement,
                function: self.current,
            });
        }
        self.depth += 1;
        if self.depth >= 64 {
            return Err(STACK_FULL);
        }
        let f = unsafe { &*function };
        if f.locals > 2048 - self.used {
            return Err(LOCALS_FULL);
        }
        let mut dest = f.start as usize;
        if f.locals != 0 {
            unsafe {
                (*self.storage)
                    .locals
                    .add(self.used as usize)
                    .copy_from_nonoverlapping(g.as_ptr().add(dest), f.locals as usize);
            }
            self.used += f.locals;
        }
        // HCC marks variadic functions with -1: no fixed parameters to copy.
        for i in 0..f.num_params {
            let i = i as usize;
            for lane in 0..f.widths[i] as usize {
                g[dest] = g[OFS_PARM0 + 3 * i + lane];
                dest += 1;
            }
        }
        self.current = function;
        Ok(f.first)
    }

    pub(super) fn leave(&mut self, g: &mut [f32], source: usize) -> i32 {
        for i in 0..3 {
            g[OFS_RETURN + i] = g[source + i];
        }
        let f = unsafe { &*self.current };
        if f.locals != 0 {
            self.used -= f.locals;
            unsafe {
                g.as_mut_ptr()
                    .add(f.start as usize)
                    .copy_from_nonoverlapping(
                        (*self.storage).locals.add(self.used as usize),
                        f.locals as usize,
                    );
            }
        }
        self.depth -= 1;
        let caller = unsafe { &*(*self.storage).stack.add(self.depth as usize) };
        self.current = caller.function;
        caller.statement + 1
    }

    pub(super) fn checkpoint(&mut self, invocation: &mut Invocation, pc: i32, steps: i32) {
        self.statement = pc;
        unsafe {
            let f = &mut *self.current;
            f.profile = f.profile.wrapping_add(steps - invocation.charged);
        }
        invocation.charged = steps;
    }

    #[inline(always)]
    pub(super) fn call(&mut self, g: &mut [f32], st: &Statement) -> Result<i32, (i32, i32)> {
        self.argc = i32::from(st.op - 51);
        if self.quake == 0 && self.argc != 0 {
            if self.argc >= 2 {
                for i in 0..3 {
                    g[OFS_PARM0 + 3 + i] = g[st.c as usize + i];
                }
            }
            for i in 0..3 {
                g[OFS_PARM0 + i] = g[st.b as usize + i];
            }
        }
        let n = g[st.a as usize].to_bits() as i32;
        if n <= 0 || n >= self.num_functions {
            return Err((BAD_CALL, n));
        }
        let f = unsafe { self.functions.add(n as usize) };
        let first = unsafe { (*f).first };
        if first < 0 {
            let id = first.wrapping_neg();
            if id <= 0 || id >= self.num_builtins {
                return Err((BAD_BUILTIN, id));
            }
            if !self.leaves.is_null() {
                if let Some(leaf) = unsafe { *self.leaves.add(id as usize) } {
                    unsafe { leaf(g.as_mut_ptr()) };
                    return Ok(self.statement + 1);
                }
            }
            return Err((BUILTIN, id));
        }
        self.enter(g, f).map_err(|status| (status, n))
    }
}

impl Invocation {
    pub(super) fn finished(&self, image: &Image) -> bool {
        image.depth == self.base
    }
}

/// Poll a loaded invocation until a builtin, a failure or the host return.
/// A zeroed invocation starts at `entry`; subsequent polls resume after CALL.
///
/// # Safety
/// Image and invocation are exclusive during the poll. All image arrays are
/// disjoint and valid for their stated sizes, including 64 caller records and
/// 2048 saved words. `words` includes `tail_slack` initialized, writable
/// words beyond `num_globals` for validated wide operands. Functions,
/// statements and resumes must be validated and the host must restore this
/// image after any nested invocation.
/// If present, edicts must describe an exclusive initialized word image
/// distinct from the other arrays with valid aligned field and global offsets.
/// Storage must point to a valid immutable descriptor for this poll.
/// A non-null leaves table has num_builtins entries for this exact binding.
/// Leaves must return normally, never reenter or switch images, and access
/// VM words only via the supplied pointer, without retaining it.
#[no_mangle]
pub unsafe extern "C" fn VM_Poll(image: &mut Image, inv: &mut Invocation, entry: i32) -> Outcome {
    let words = image.num_globals as usize + unsafe { (*image.storage).tail_slack as usize };
    let g = unsafe { slice::from_raw_parts_mut(image.words, words) };
    let code = unsafe { slice::from_raw_parts(image.code, image.num_statements as usize) };
    if inv.steps == 0 {
        let fail = |status, detail| Outcome {
            pc: image.statement,
            steps: 0,
            status,
            detail,
        };
        if entry <= 0 || entry >= image.num_functions {
            return fail(BAD_ENTRY, entry);
        }
        let f = unsafe { image.functions.add(entry as usize) };
        let first = unsafe { (*f).first };
        if first < 0 {
            return fail(BUILTIN_ENTRY, first.wrapping_neg());
        }
        inv.base = image.depth;
        inv.pc = match image.enter(g, f) {
            Ok(pc) => pc,
            Err(status) => {
                return Outcome {
                    pc: image.statement,
                    steps: 0,
                    status,
                    detail: entry,
                }
            }
        };
    }
    run(g, code, image.v6 != 0, inv, Some(image))
}
