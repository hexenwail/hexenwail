// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{run, Outcome, Statement};
use core::slice;

#[repr(C)]
pub struct Function {
    pub(crate) first: i32,
    pub(crate) start: i32,
    pub(crate) locals: i32,
    pub(crate) profile: i32,
    pub(crate) name: i32,
    pub(crate) file: i32,
    pub(crate) num_params: i32,
    pub(crate) widths: [u8; 8],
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
    base: i32,
    // Only a trace stop is between profile checkpoints. charge is the
    // number executed so far; steps remains the last CALL/RETURN charge.
    #[cfg(feature = "pr_exec_live")]
    phase: i32,
    #[cfg(feature = "pr_exec_live")]
    target: i32,
    #[cfg(feature = "pr_exec_live")]
    charge: i32,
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
    #[cfg(not(feature = "pr_exec_live"))]
    quake: i32,
    #[cfg(feature = "pr_exec_live")]
    quake_first: i32,
    #[cfg(feature = "pr_exec_live")]
    hooks: i32,
    #[cfg(feature = "pr_exec_live")]
    num_fields: usize,
    edicts: *mut super::entities::Edicts,
    leaves: *const Option<unsafe extern "C" fn(*mut f32)>,
}

impl Image {
    // In a linked image a CALL or RETURN can switch conventions without
    // yielding. Classify the caller, not the callee or the image at entry.
    #[inline(always)]
    fn in_quake(&self) -> bool {
        #[cfg(feature = "pr_exec_live")]
        {
            self.current >= unsafe { self.functions.add(self.quake_first as usize) }
        }
        #[cfg(not(feature = "pr_exec_live"))]
        {
            self.quake != 0
        }
    }

    #[inline(always)]
    pub(super) fn entity(&mut self, g: &mut [f32], st: &Statement) -> Result<(), i32> {
        // The current function belongs to the active image, even when its
        // caller belongs to a suspended image on the same stack.
        let function = unsafe { self.current.offset_from(self.functions) } as i32;
        let ed = unsafe { self.edicts.as_mut() }.ok_or(2)?;
        super::entities::execute(
            g,
            st,
            ed,
            function,
            self.in_quake(),
            #[cfg(feature = "pr_exec_live")]
            self.num_fields,
        )
    }
}

pub(crate) const OFS_PARM0: usize = 4;
const OFS_RETURN: usize = 1;
pub(super) const BUILTIN: i32 = 6;
const BAD_ENTRY: i32 = 7;
const BUILTIN_ENTRY: i32 = 8;
const BAD_CALL: i32 = 9;
const BAD_BUILTIN: i32 = 10;
const STACK_FULL: i32 = 11;
const LOCALS_FULL: i32 = 12;
pub(super) const TRACE: i32 = 13;
pub(super) const CALL_HOOK: i32 = 14;

// Scalar and vector frames are common. Avoid an out-of-line memcpy for
// these short transfers between the disjoint locals stack and globals.
#[inline(always)]
unsafe fn copy_locals(dst: *mut f32, src: *const f32, words: usize) {
    unsafe {
        match words {
            1 => *dst = *src,
            2 => dst.copy_from_nonoverlapping(src, 2),
            3 => dst.copy_from_nonoverlapping(src, 3),
            _ => dst.copy_from_nonoverlapping(src, words),
        }
    }
}

// Frame indices, widths and ranges were validated at load time. Function
// numbers in writable globals are different: check them at every call.
pub(super) enum Call {
    Enter(i32),
    Leaf(unsafe extern "C" fn(*mut f32)),
}

impl Image {
    #[inline(always)]
    fn enter(&mut self, g: &mut [f32], function: *mut Function) -> Result<i32, i32> {
        unsafe {
            (*self.storage)
                .stack
                .add(self.depth as usize)
                .write(Caller {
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
                copy_locals(
                    (*self.storage).locals.add(self.used as usize),
                    g.as_ptr().add(dest),
                    f.locals as usize,
                );
            }
            self.used += f.locals;
        }
        // HCC marks variadic functions with -1: no fixed parameters to copy.
        for i in 0..f.num_params {
            let i = i as usize;
            let width = f.widths[i] as usize;
            // The loader validates the packed span and fixed argument
            // block. Copy in word order: source and destination can alias.
            unsafe {
                let words = g.as_mut_ptr();
                let src = words.add(OFS_PARM0 + 3 * i);
                let dst = words.add(dest);
                if width != 0 {
                    *dst = *src;
                    if width >= 2 {
                        *dst.add(1) = *src.add(1);
                        if width == 3 {
                            *dst.add(2) = *src.add(2);
                        }
                    }
                }
            }
            dest += width;
        }
        self.current = function;
        Ok(f.first)
    }

    #[inline(always)]
    pub(super) fn leave(&mut self, g: &mut [f32], source: usize) -> i32 {
        unsafe { copy_triple(g.as_mut_ptr(), OFS_RETURN, source) };
        let f = unsafe { &*self.current };
        if f.locals != 0 {
            self.used -= f.locals;
            unsafe {
                copy_locals(
                    g.as_mut_ptr().add(f.start as usize),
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

    #[inline(always)]
    pub(super) fn checkpoint(&mut self, invocation: &mut Invocation, pc: i32, steps: i32) {
        self.statement = pc;
        unsafe {
            let f = &mut *self.current;
            f.profile = f.profile.wrapping_add(steps - invocation.steps);
        }
        invocation.steps = steps;
    }

    #[inline(always)]
    pub(super) fn call(&mut self, g: &mut [f32], st: &Statement) -> Result<Call, (i32, i32)> {
        self.argc = i32::from(st.op - 51);
        if self.argc != 0 && !self.in_quake() {
            let words = g.as_mut_ptr();
            unsafe {
                if self.argc >= 2 {
                    copy_triple(words, OFS_PARM0 + 3, st.c as usize);
                }
                copy_triple(words, OFS_PARM0, st.b as usize);
            }
        }
        let n = unsafe { *g.get_unchecked(st.a as usize) }.to_bits() as i32;
        if n <= 0 || n >= self.num_functions {
            return Err((BAD_CALL, n));
        }
        #[cfg(feature = "pr_exec_live")]
        if self.hooks != 0 {
            return Err((CALL_HOOK, n));
        }
        self.resolve(g, n)
    }

    #[inline(always)]
    fn resolve(&mut self, g: &mut [f32], n: i32) -> Result<Call, (i32, i32)> {
        let f = unsafe { self.functions.add(n as usize) };
        let first = unsafe { (*f).first };
        if first < 0 {
            let id = first.wrapping_neg();
            if id <= 0 || id >= self.num_builtins {
                return Err((BAD_BUILTIN, id));
            }
            if !self.leaves.is_null() {
                if let Some(leaf) = unsafe { *self.leaves.add(id as usize) } {
                    return Ok(Call::Leaf(leaf));
                }
            }
            return Err((BUILTIN, id));
        }
        self.enter(g, f)
            .map(Call::Enter)
            .map_err(|status| (status, n))
    }
}

impl Invocation {
    // Fold tracing into the dispatch budget, including all fused operations.
    // After PrintStatement permit just the printed instruction, then yield
    // again before the next. A builtin can change pr_trace between polls.
    #[inline(always)]
    pub(super) fn budget(&mut self) -> (i32, i32) {
        #[cfg(feature = "pr_exec_live")]
        {
            if self.phase == TRACE {
                self.phase = 0;
                return (self.charge, self.charge + 1);
            }
            if unsafe { pr_trace } != 0 {
                return (self.steps, self.steps);
            }
        }
        (self.steps, super::STEP_LIMIT)
    }

    #[cfg(feature = "pr_exec_live")]
    pub(super) fn trace(&mut self, pc: i32, steps: i32) {
        self.phase = TRACE;
        self.pc = pc;
        self.charge = steps;
    }

    #[inline(always)]
    pub(super) fn finished(&self, image: &Image) -> bool {
        image.depth == self.base
    }
}

// CALL and RETURN have validated three-word spans. Copy forward, not
// memmove: a later lane can read a word just written by an earlier one.
#[inline(always)]
unsafe fn copy_triple(words: *mut f32, dst: usize, src: usize) {
    for i in 0..3 {
        unsafe { *words.add(dst + i) = *words.add(src + i) };
    }
}

/// Resolve a CALL whose arguments are already in place. Returning zero
/// leaves the instruction untouched for VM_Poll (QC or diagnostic).
///
/// # Safety
/// Functions must contain `count` records. Counts are nonnegative.
/// The driver must bypass this shortcut during trace or call hooks, check
/// the step budget, and publish the call before reentry.
#[no_mangle]
pub unsafe extern "C" fn VM_PollBuiltin(
    n: i32,
    functions: *const Function,
    count: i32,
    builtins: i32,
) -> i32 {
    if n.wrapping_sub(1) as u32 >= (count as u32).saturating_sub(1) {
        return 0;
    }
    let id = unsafe { (*functions.add(n as usize)).first.wrapping_neg() };
    if id.wrapping_sub(1) as u32 >= (builtins as u32).saturating_sub(1) {
        return 0;
    }
    id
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
#[cfg_attr(not(feature = "pr_exec_live"), export_name = "VM_Poll")]
#[cfg_attr(feature = "pr_exec_live", inline(always))]
pub unsafe extern "C" fn poll_image(image: &mut Image, inv: &mut Invocation, entry: i32) -> Outcome {
    let words = image.num_globals as usize + unsafe { (*image.storage).tail_slack as usize };
    let g = unsafe { slice::from_raw_parts_mut(image.words, words) };
    let code = unsafe { slice::from_raw_parts(image.code, image.num_statements as usize) };
    unsafe { poll(image, g, code, image.v6 != 0, inv, entry) }
}

// Address stable C stack counters via the host, not a cached loaded image.
#[repr(C)]
pub struct Host {
    storage: Storage,
    depth: *mut i32,
    used: *mut i32,
}

extern "C" {
    static mut pr_globals: *mut f32;
    static mut pr_statements: *const Statement;
    static mut pr_functions: *mut Function;
    static mut pr_xfunction: *mut Function;
    static mut pr_xstatement: i32;
    static mut pr_argc: i32;
    static mut pr_numbuiltins: i32;
    static mut is_progs_v6: i32;
    #[cfg(feature = "pr_exec_live")]
    static mut pr_trace: i32;
}

// dprograms_t: all offsets are bytes from the beginning of the image.
#[repr(C)]
pub struct Program {
    pub(crate) version: i32,
    pub(crate) crc: i32,
    pub(crate) statement_offset: i32,
    pub(crate) statements: i32,
    pub(crate) globaldef_offset: i32,
    pub(crate) globaldefs: i32,
    pub(crate) fielddef_offset: i32,
    pub(crate) fielddefs: i32,
    pub(crate) function_offset: i32,
    pub(crate) functions: i32,
    pub(crate) string_offset: i32,
    pub(crate) strings: i32,
    pub(crate) global_offset: i32,
    pub(crate) globals: i32,
    pub(crate) entity_fields: i32,
}

#[repr(C)]
pub struct Action {
    status: i32,
    detail: i32,
}

/// # Safety
/// The driver supplies exclusive access to the validated active image
/// (including its actual globals tail), the 64-frame and 2048-word stacks,
/// and their counters. Restore the image before resuming each invocation.
/// The driver resets tracing before entry. Live `quake_first` is the first
/// Quake function index, or the function count if none. `edicts` describes
/// a separate arena of whole edicts with initialized variable fields and
/// valid target offsets, or an empty arena with absent client bindings.
/// String lookup and RNG helpers must return normally, never reenter, and
/// not alias mutable VM words. Leaf bindings must obey VM_Poll's contract.
#[no_mangle]
pub unsafe extern "C" fn VM_PollNative(
    host: &Host,
    inv: &mut Invocation,
    entry: i32,
    program: &Program,
    #[cfg(not(feature = "pr_exec_live"))]
    quake: i32,
    #[cfg(feature = "pr_exec_live")] quake_first: i32,
    leaves: *const Option<unsafe extern "C" fn(*mut f32)>,
    #[cfg(feature = "pr_exec_live")] edicts: *mut super::entities::Edicts,
    #[cfg(feature = "pr_exec_live")] hooks: i32,
) -> Action {
    let mut vm = Native {
        host,
        program,
        #[cfg(not(feature = "pr_exec_live"))]
        quake,
        #[cfg(feature = "pr_exec_live")]
        quake_first,
        #[cfg(feature = "pr_exec_live")]
        edicts,
        #[cfg(feature = "pr_exec_live")]
        hooks,
    };
    let dispatch = |vm: &mut Native<'_>, inv: &mut Invocation| unsafe {
        let words = program.globals as usize + host.storage.tail_slack as usize;
        let g = slice::from_raw_parts_mut(pr_globals, words);
        let code = slice::from_raw_parts(pr_statements, program.statements as usize);
        poll(vm, g, code, is_progs_v6 != 0, inv, entry)
    };
    let out = if leaves.is_null() {
        dispatch(&mut vm, inv)
    } else {
        // Keep the context local across audited leaves.
        vm.with_frame(|image| {
            image.leaves = leaves;
            unsafe { poll_image(image, inv, entry) }
        })
    };
    // Normal checkpoints publish the statement themselves. A fault in
    // the middle of a block needs the actual failing instruction instead.
    match out.status {
        0 | BUILTIN | TRACE | super::BAD_STRING => {}
        #[cfg(feature = "pr_exec_live")]
        CALL_HOOK => inv.phase = CALL_HOOK,
        _ => unsafe { pr_xstatement = out.pc },
    }
    Action {
        status: out.status,
        detail: out.detail,
    }
}

// Import and publish only the context fields used at this frame boundary.
// In particular a native CALL does not need the caller or locals stacks.
pub(super) trait Context {
    fn with_frame<T>(&mut self, op: impl FnOnce(&mut Image) -> T) -> T;
}

impl Context for Image {
    #[inline(always)]
    fn with_frame<T>(&mut self, op: impl FnOnce(&mut Image) -> T) -> T {
        op(self)
    }
}

struct Native<'a> {
    host: &'a Host,
    program: &'a Program,
    #[cfg(not(feature = "pr_exec_live"))]
    quake: i32,
    #[cfg(feature = "pr_exec_live")]
    quake_first: i32,
    #[cfg(feature = "pr_exec_live")]
    edicts: *mut super::entities::Edicts,
    #[cfg(feature = "pr_exec_live")]
    hooks: i32,
}

impl Context for Native<'_> {
    #[inline(always)]
    fn with_frame<T>(&mut self, op: impl FnOnce(&mut Image) -> T) -> T {
        let host = self.host;
        let program = self.program;
        unsafe {
            let mut image = Image {
                words: pr_globals,
                code: pr_statements,
                functions: pr_functions,
                storage: &host.storage,
                current: pr_xfunction,
                statement: pr_xstatement,
                argc: pr_argc,
                depth: *host.depth,
                used: *host.used,
                num_globals: program.globals,
                num_statements: program.statements,
                num_functions: program.functions,
                num_builtins: pr_numbuiltins,
                v6: is_progs_v6,
                #[cfg(not(feature = "pr_exec_live"))]
                quake: self.quake,
                #[cfg(not(feature = "pr_exec_live"))]
                edicts: core::ptr::null_mut(),
                #[cfg(feature = "pr_exec_live")]
                quake_first: self.quake_first,
                #[cfg(feature = "pr_exec_live")]
                hooks: self.hooks,
                #[cfg(feature = "pr_exec_live")]
                num_fields: program.entity_fields as usize,
                #[cfg(feature = "pr_exec_live")]
                edicts: self.edicts,
                leaves: core::ptr::null(),
            };
            let out = op(&mut image);
            pr_xfunction = image.current;
            pr_xstatement = image.statement;
            pr_argc = image.argc;
            *host.depth = image.depth;
            *host.used = image.used;
            out
        }
    }
}

#[inline(always)]
unsafe fn poll(
    ctx: &mut impl Context,
    g: &mut [f32],
    code: &[Statement],
    v6: bool,
    inv: &mut Invocation,
    entry: i32,
) -> Outcome {
    if inv.steps == 0 {
        if let Err(out) = ctx.with_frame(|image| start(image, g, code, inv, entry)) {
            return out;
        }
    }
    #[cfg(feature = "pr_exec_live")]
    if inv.phase == CALL_HOOK {
        // The CALL checkpoint, arguments and hook have already run. C sets
        // target to zero for a consumed fixture, otherwise to the (possibly
        // redirected) callee. Do not reread a potentially aliased operand.
        inv.phase = 0;
        let n = inv.target;
        if n != 0 {
            let result = ctx.with_frame(|image| {
                if n < 0 || n >= image.num_functions {
                    return Err((BAD_CALL, n));
                }
                image.resolve(g, n)
            });
            match result {
                Ok(Call::Enter(next)) => inv.pc = next,
                Ok(Call::Leaf(leaf)) => unsafe { leaf(g.as_mut_ptr()) },
                Err((status, detail)) => {
                    return Outcome {
                        pc: inv.pc - 1,
                        steps: inv.steps,
                        status,
                        detail,
                    }
                }
            }
        }
    }
    unsafe { run(g, code, v6, inv, Some(ctx)) }
}

#[inline(always)]
fn start(
    image: &mut Image,
    g: &mut [f32],
    code: &[Statement],
    inv: &mut Invocation,
    entry: i32,
) -> Result<(), Outcome> {
    let fail = |status, detail| Outcome {
        pc: image.statement,
        steps: 0,
        status,
        detail,
    };
    if entry <= 0 || entry >= image.num_functions {
        return Err(fail(BAD_ENTRY, entry));
    }
    let f = unsafe { image.functions.add(entry as usize) };
    let first = unsafe { (*f).first };
    if first < 0 {
        return Err(fail(BUILTIN_ENTRY, first.wrapping_neg()));
    }
    inv.base = image.depth;
    inv.pc = image.enter(g, f).map_err(|status| Outcome {
        pc: image.statement,
        steps: 0,
        status,
        detail: entry,
    })?;
    // A wrapper can yield at its very first instruction. Handle the
    // call with the just-entered context before initializing dispatch.
    let pc = inv.pc;
    let st = &code[pc as usize];
    if (51..=59).contains(&st.op) {
        #[cfg(feature = "pr_exec_coverage")]
        unsafe {
            super::VM_Observed(st.op)
        };
        image.checkpoint(inv, pc, 1);
        inv.pc = pc + 1;
        match image.call(g, st) {
            Ok(Call::Enter(next)) => inv.pc = next,
            Ok(Call::Leaf(leaf)) => unsafe { leaf(g.as_mut_ptr()) },
            Err((status, detail)) => {
                return Err(Outcome {
                    pc,
                    steps: 1,
                    status,
                    detail,
                })
            }
        }
    }
    Ok(())
}
