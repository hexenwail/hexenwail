// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/rust/pr_client/tests/original.c and engine/rust/pr_client/tests/builtins_original.c.
// Copyright (C) 2025  Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

//! Client image admission, HUD lifecycle and Ironwail/DP builtin semantics.
//! Every operation that may enter QC, fail nonlocally or touch the renderer
//! is an action for C, never a callback through a live Rust frame.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;
use crate::pr_exec::{Function, Program};
use core::ffi::{c_char, CStr};
use core::{mem, ptr, slice};

extern "C" {
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

// Do not form a Program reference until the whole container is admitted.
// A malformed optional download is a diagnostic, never a host abort.
/// # Safety
/// `raw` is the writable, hunk-aligned file of `len` bytes. The remaining
/// inputs are C's reserved word count and native edict/variable sizes.
unsafe fn check_header(
    raw: *mut u8, len: core::ffi::c_long, reserved: i32, edict: i32, vars: i32,
    size: &mut i32, reason: &mut [c_char; 192],
) -> *const c_char {
    extern "C" { fn PR_CheckProgsExtents(raw: *const u8, len: core::ffi::c_long) -> *const c_char; }
    // SAFETY: the extent checker accepts arbitrary file contents, including
    // a truncated header; failure returns a host diagnostic, not a VM abort.
    let bad = unsafe { PR_CheckProgsExtents(raw, len) };
    if !bad.is_null() {
        // SAFETY: the diagnostic is valid until the next validation call.
        return unsafe { ignored(reason, bad) };
    }
    // SAFETY: a complete aligned header is now present and writable. Decode
    // it before taking the short-lived shared view used for admission.
    unsafe { crate::pr_image::VM_DecodeHeader(raw.cast()) };
    // SAFETY: the hunk remains owned by this loader, with a decoded header.
    let p = unsafe { &*raw.cast::<Program>() };
    let out = reason.as_mut_ptr();
    match rules::stride(p, reserved, edict, vars) {
        Ok(bytes) => {
            *size = bytes;
            return ptr::null();
        }
        // SAFETY: each format takes the indicated C int(s) and writes only
        // to the distinct bounded reason buffer. Formatting cannot enter QC.
        Err(rules::HeaderError::Version) => unsafe {
            q_snprintf(out, reason.len(), c"csprogs.dat has unsupported version %d".as_ptr(), p.version);
        },
        Err(rules::HeaderError::Fields) => unsafe {
            q_snprintf(out, reason.len(), c"csprogs.dat has bad entityfields (%d)".as_ptr(), p.entity_fields);
        },
        Err(rules::HeaderError::Globals) => unsafe {
            q_snprintf(out, reason.len(), c"csprogs.dat declares %d globals, the reserved block needs %d".as_ptr(),
                p.globals, reserved);
        },
    }
    out
}

/// # Safety
/// `bad` is a live C diagnostic separate from the output buffer.
unsafe fn ignored(reason: &mut [c_char; 192], bad: *const c_char) -> *const c_char {
    // SAFETY: one %s consumes the diagnostic, bounded by the local array.
    unsafe { q_snprintf(reason.as_mut_ptr(), reason.len(), c"ignoring csprogs.dat: %s".as_ptr(), bad) };
    reason.as_ptr()
}

const INIT: usize = 0;
const SHUTDOWN: usize = 1;
const HUD: usize = 2;
const SCORES: usize = 3;
const ABORT: usize = 4;
const NAMES: [&CStr; 4] = [c"CSQC_Init", c"CSQC_Shutdown", c"CSQC_DrawHud", c"CSQC_DrawScores"];
// pr_vmstate_t for the H2 listen host. The globals map is opaque here:
// Native builtins must remain C entry points: a renderer or string lookup
// can abort directly to the interpreter. Install those function addresses
// at compile time, with every unassigned slot bound to the error sink.
type Builtin = unsafe extern "C" fn();
#[no_mangle]
static csqc_builtins: [Builtin; 400] = {
    extern "C" { fn CSQC_Builtin_0(); }
    let mut table = [CSQC_Builtin_0 as Builtin; 400];
    macro_rules! bind {
        ($($id:literal),+) => { $( {
            extern "C" {
                #[link_name = concat!("CSQC_Builtin_", stringify!($id))]
                fn entry();
            }
            table[$id] = entry;
        } )+ };
    }
    bind!(1, 26, 27, 45, 46, 99, 114, 115, 116, 316, 317, 318, 320, 321,
          322, 323, 324, 325, 326, 327, 328, 330, 331, 332, 348);
    table
};

// preserve all 53 pointers on a server switch and clear them for the HUD.
#[repr(C)]
struct VmState {
    program: *mut Program,
    functions: *mut Function,
    statements: *mut crate::pr_exec::Statement,
    globals: *mut i32,
    server: [*mut u8; 53],
    edict_size: i32,
    v6: i32,
    crc: u16,
    strings: *mut u8,
    string_size: i32,
    known: *mut *const c_char,
    capacity: i32,
    count: i32,
    field_defs: *mut crate::pr_image::Definition,
    global_defs: *mut crate::pr_image::Definition,
    builtins: *const u8,
    builtin_count: i32,
    function: *mut Function,
    statement: i32,
    argc: i32,
    trace: i32,
}

const _: () = {
    let wide = mem::size_of::<usize>() == 8;
    assert!(mem::size_of::<VmState>() == if wide { 560 } else { 292 });
    assert!(mem::offset_of!(VmState, known) == if wide { 488 } else { 248 });
    assert!(mem::offset_of!(VmState, function) == if wide { 536 } else { 276 });
};

// SAFETY: VmState contains only integers, raw pointers and arrays of them.
// In particular its builtin table is a raw address, not a function pointer.
const EMPTY: VmState = unsafe { mem::zeroed() };

#[no_mangle]
static mut csqc_state: VmState = EMPTY;
#[no_mangle]
static mut sv_saved: VmState = EMPTY;
#[no_mangle]
static mut in_csqc: i32 = 0;

extern "C" {
    fn PR_SaveVMState(state: *mut VmState);
    fn PR_RestoreVMState(state: *const VmState);
    static mut sv_globals: [*mut u8; 53];
    static mut pr_xfunction: *mut Function;
    static mut pr_xstatement: i32;
    static mut pr_argc: i32;
    static mut pr_trace: i32;
}

/// # Safety
/// Only the serialized VM host may switch. On first entry the server
/// bindings and the admitted client image must be live. Save and restore
/// copy the native snapshot synchronously without entering either VM.
#[no_mangle]
pub unsafe extern "C" fn CSQC_SwitchToCSQC() {
    // SAFETY: the host serializes access to the switch flag.
    if unsafe { in_csqc } != 0 { return; }
    // SAFETY: the two native-layout snapshots are distinct; neither is
    // borrowed while C copies the live globals and installs the client.
    unsafe {
        PR_SaveVMState(&raw mut sv_saved);
        PR_RestoreVMState(&raw const csqc_state);
    }
    // SAFETY: the listen host checks the 53-pointer layout. Clear server
    // bindings and execution state before exposing the client as current.
    unsafe {
        sv_globals = [ptr::null_mut(); 53];
        pr_xfunction = ptr::null_mut();
        pr_xstatement = 0;
        pr_argc = 0;
        pr_trace = 0;
        in_csqc = 1;
    }
}

/// # Safety
/// The VM thread must retain the saved server image and current client
/// bindings until both synchronous snapshot transfers have finished.
#[no_mangle]
pub unsafe extern "C" fn CSQC_SwitchToServer() {
    // SAFETY: only the serialized VM host changes the switch flag.
    if unsafe { in_csqc } == 0 { return; }
    // SAFETY: save the live (possibly grown) string table before restoring
    // the distinct server snapshot, including on the cancellation path.
    unsafe {
        PR_SaveVMState(&raw mut csqc_state);
        PR_RestoreVMState(&raw const sv_saved);
        in_csqc = 0;
    }
}


#[no_mangle]
static mut csqc_active: i32 = 0;
#[no_mangle]
static mut csqc_entries: [i32; 4] = [0; 4];

// The globals tail belongs to the padded copy, not the next file lump.
/// # Safety
/// `image` has passed the extent and header checks. `globals` is a new
/// zeroed hunk of at least the declared words plus `slack`. The VM thread
/// keeps both hunks live through shutdown if the snapshot is published.
unsafe fn bind_image(
    image: *mut Program, globals: *mut i32, slack: i32, edict_size: i32, crc: u16,
    reason: &mut [c_char; 192],
) -> *const c_char {
    use crate::pr_image::{Definition, VM_DecodeTables};
    use crate::pr_exec::Statement;
    extern "C" {
        fn PR_ValidateDefs(global: *const Definition, ng: i32, field: *const Definition,
            nf: i32, globals: i32, fields: i32) -> *const c_char;
        fn PR_ValidateBytecode(code: *const Statement, count: i32, functions: *const Function,
            n: i32, globals: i32, v6: i32, slack: i32, copy: *mut i32) -> *const c_char;
    }
    let base = image.cast::<u8>();
    // SAFETY: read the admitted header by value before in-place decoding.
    let p = unsafe { image.read() };
    // SAFETY: extents bound the aligned global lump; the target is a
    // separate allocation. Leave the extra zero words untouched.
    unsafe {
        ptr::copy_nonoverlapping(base.add(p.global_offset as usize).cast(), globals, p.globals as usize);
    }
    if p.version == 6 { return c"csprogs.dat is v6 format (unsupported, use v7)".as_ptr(); }
    // SAFETY: the checked file lumps and separate globals are writable.
    unsafe { VM_DecodeTables(image, globals) };
    // SAFETY: the checked offsets are byte offsets in this same hunk.
    let (functions, strings, global_defs, field_defs, statements) = unsafe {
        (base.add(p.function_offset as usize).cast::<Function>(),
         base.add(p.string_offset as usize),
         base.add(p.globaldef_offset as usize).cast::<Definition>(),
         base.add(p.fielddef_offset as usize).cast::<Definition>(),
         base.add(p.statement_offset as usize).cast::<Statement>())
    };
    // SAFETY: each decoded table is paired with its checked record count.
    let bad = unsafe {
        PR_ValidateDefs(global_defs, p.globaldefs, field_defs, p.fielddefs, p.globals, p.entity_fields)
    };
    if !bad.is_null() {
        // SAFETY: consume the returned C string before another validation.
        return unsafe { ignored(reason, bad) };
    }
    // SAFETY: v7 code and functions have validated extents; the extra
    // globals already exist, so no copy request is needed.
    let bad = unsafe {
        PR_ValidateBytecode(statements, p.statements, functions, p.functions,
            p.globals, 0, slack, ptr::null_mut())
    };
    if !bad.is_null() {
        // SAFETY: consume the validator's current C string.
        return unsafe { ignored(reason, bad) };
    }
    // SAFETY: both extents were checked. Borrow the byte pool only for
    // entry resolution and read function records by value, skipping zero.
    let pool = unsafe { slice::from_raw_parts(strings, p.strings as usize) };
    let records = (1..p.functions).map(|i| {
        // SAFETY: the iterator is bounded by this table's record count.
        (i, unsafe { functions.add(i as usize).read_unaligned() })
    });
    let entries = rules::entries(pool, records);
    if entries[HUD] == 0 { return c"csprogs.dat has no CSQC_DrawHud, ignoring".as_ptr(); }
    // Publish the snapshot only after all tables and the mandatory HUD pass.
    let state = VmState {
        program: image, functions, strings, string_size: p.strings,
        globals, edict_size, crc,
        global_defs, field_defs, statements,
        builtins: csqc_builtins.as_ptr().cast(), builtin_count: csqc_builtins.len() as i32,
        ..EMPTY
    };
    // SAFETY: the VM thread publishes only a complete, admitted snapshot.
    unsafe {
        csqc_state = state;
        csqc_entries = entries;
        csqc_active = 1;
    }
    ptr::null()
}

// The optional file is probed silently. Only a host callback failure is
// propagated; a rejected image must leave the built-in HUD available.
/// # Safety
/// Called by the VM thread after client shutdown with native sizes and
/// tail slack. The checked host callbacks return cancellation as a status;
/// on success file and allocation outputs remain live until image release.
#[no_mangle]
pub unsafe extern "C" fn VM_TryLoadCSQC(
    disabled: f32, reserved: i32, edict: i32, vars: i32, slack: i32,
) -> i32 {
    extern "C" {
        static mut fs_filesize: core::ffi::c_long;
        fn Host_TryCSQCFile(name: *const c_char, data: *mut *mut u8, found: *mut i32) -> i32;
        fn Host_TryPacketAlloc(bytes: i32, name: *const c_char, out: *mut *mut u8) -> i32;
        fn Host_TryPacketPrint(text: *const c_char) -> i32;
        fn Host_TryPacketDebug(text: *const c_char) -> i32;
        fn CRC_Block(data: *mut u8, len: i32) -> u16;
    }
    if disabled != 0.0 {
        // SAFETY: the checked debug callback consumes a static C string.
        return unsafe { Host_TryPacketDebug(c"CSQC disabled by cl_nocsqc\n".as_ptr()) };
    }
    let mut raw = ptr::null_mut();
    let mut found = 0;
    // SAFETY: the checked file callback writes only these stack outputs.
    let status = unsafe { Host_TryCSQCFile(c"csprogs.dat".as_ptr(), &mut raw, &mut found) };
    if status != 0 || found == 0 { return status; }
    if raw.is_null() {
        // SAFETY: the checked debug callback consumes a static C string.
        return unsafe { Host_TryPacketDebug(c"CSQC: failed to load csprogs.dat\n".as_ptr()) };
    }
    let mut reason = [0; 192];
    let mut stride = 0;
    // SAFETY: sample the matching file length before any further host call.
    let len = unsafe { fs_filesize };
    // SAFETY: the successful load returned this exclusive hunk and length.
    let mut bad = unsafe { check_header(raw, len, reserved, edict, vars, &mut stride, &mut reason) };
    let image = raw.cast::<Program>();
    if bad.is_null() {
        // SAFETY: the admitted file remains live. Read only scalar metadata
        // before the fallible allocation; no image borrow spans that call.
        let crc = unsafe { CRC_Block(raw, len as i32) };
        // SAFETY: the decoded, admitted header supplies the global count.
        let bytes = (unsafe { (*image).globals } + slack) * 4;
        let mut globals = ptr::null_mut();
        // SAFETY: checked allocation fills the local pointer on success.
        let status = unsafe { Host_TryPacketAlloc(bytes, c"csqcglob".as_ptr(), &mut globals) };
        if status != 0 { return status; }
        // SAFETY: success supplies a separate zeroed hunk including `slack`.
        bad = unsafe { bind_image(image, globals.cast(), slack, stride, crc, &mut reason) };
    }
    let mut text = [0; 208];
    if bad.is_null() {
        // SAFETY: the image is installed and its count matches the %d.
        unsafe {
            q_snprintf(text.as_mut_ptr(), text.len(), c"CSQC: loaded csprogs.dat (%d functions)\n".as_ptr(),
                (*image).functions);
        }
    } else {
        // SAFETY: `bad` is static or in the distinct live reason array.
        unsafe { q_snprintf(text.as_mut_ptr(), text.len(), c"CSQC: %s\n".as_ptr(), bad) };
    }
    // SAFETY: the checked print consumes the terminated stack buffer now.
    unsafe { Host_TryPacketPrint(text.as_ptr()) }
}

// Resolve before switching images. No Rust frame is present while the host
// allocates an engine string or calls QC: either operation may abort.
/// # Safety
/// `event` is a C csqc_event. The VM thread owns both snapshots and must
/// pair the entry with a finish, or a fresh abort after a nonlocal exit.
#[no_mangle]
pub unsafe extern "C" fn VM_CSQCEnter(event: i32, name: &mut *const c_char) -> i32 {
    let event = event as usize;
    // SAFETY: the VM thread serializes publication and event dispatch.
    if unsafe { csqc_active } == 0 || event == ABORT { return 0; }
    // SAFETY: non-abort events select the four admitted entry slots.
    let function = unsafe { csqc_entries[event] };
    if function != 0 {
        *name = NAMES[event].as_ptr();
        // SAFETY: dispatch found an active image and a live server snapshot.
        unsafe { CSQC_SwitchToCSQC() };
    }
    function
}

extern "C" {
    fn CSQC_ReleaseImage();
    fn PR_AbortExecution();
}

// An interrupted call never returns here. The host sends a fresh ABORT
// instead, which must restore the live string table before releasing it.
/// # Safety
/// Finish the matching VM-thread entry, or report ABORT from C recovery.
/// Server and client bindings (including the current string allocation)
/// must remain live until the snapshots have been switched back.
#[no_mangle]
pub unsafe extern "C" fn VM_CSQCFinish(event: i32, function: i32) {
    let event = event as usize;
    let abort = event == ABORT;
    // SAFETY: capture the interrupted VM before restoring any bindings.
    let in_client = unsafe { in_csqc };
    if function != 0 || (abort && in_client != 0) {
        // SAFETY: first recover the client's latest string table.
        unsafe { CSQC_SwitchToServer() };
    }
    if abort {
        // SAFETY: C recovery has left QC; reset only the execution state.
        unsafe { PR_AbortExecution() };
    }
    // SAFETY: re-read the active flag after the recovery call.
    if unsafe { csqc_active } != 0 && (event == SHUTDOWN || (abort && in_client != 0)) {
        // SAFETY: the client is no longer installed. C frees its current
        // known-string allocation; no Rust reference to it is live.
        unsafe { CSQC_ReleaseImage() };
        // SAFETY: discard the now-stale pointers before the next dispatch.
        unsafe {
            csqc_state = EMPTY;
            csqc_entries = [0; 4];
            csqc_active = 0;
        }
    }
}

#[no_mangle]
pub extern "C" fn VM_CSQCArgs(
    event: i32, p: &mut [f32; 7], width: i32, height: i32, engine: i32, version: f32,
) -> i32 {
    rules::args(event, p, width, height, engine, version)
}

// Corresponds to the private host-action ABI in cl_builtin_boundary.inc. The two string
// slots and picture dimensions are supplied only when explicitly requested.
#[repr(C)]
pub struct Command {
    text: *const c_char,
    second: *const c_char,
    word: i32,
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    src: [i32; 4],
    value: f32,
}

#[repr(i32)]
pub enum Action {
    Done, Fetch, FetchSecond, Print, SetString, Cvar, LocalCmd, Extension, RecordExtension,
    Cache, Pic, AlphaPic, SubPic, Character, Text, Fill, Clip, ResetClip, Player, Unimplemented,
}

// PR_SetEngineString retains pointers, not copies. Different builtins and
// different player properties must keep distinct buffers between invocations.
/// # Safety
/// Only the VM thread may overwrite this builtin's retained output.
unsafe fn number(value: f32) -> *const c_char {
    static mut BUF: [c_char; 64] = [0; 64];
    let dst = (&raw mut BUF).cast::<c_char>();
    let integer = cvt_c(value);
    if value == integer as f32 {
        // SAFETY: a C int matches %d and the static buffer has 64 bytes.
        unsafe { q_snprintf(dst, 64, c"%d".as_ptr(), integer) };
    } else {
        // SAFETY: promote the float to the double expected by %g.
        unsafe { q_snprintf(dst, 64, c"%g".as_ptr(), value as f64) };
    }
    dst
}

/// # Safety
/// Only the VM thread may overwrite this builtin's retained output.
unsafe fn vector(v: &[f32; 24]) -> *const c_char {
    static mut BUF: [c_char; 128] = [0; 128];
    let dst = (&raw mut BUF).cast::<c_char>();
    // SAFETY: the three doubles match the format; the static output is
    // separate from the VM argument block and bounded to its capacity.
    unsafe { q_snprintf(dst, 128, c"'%5.1f %5.1f %5.1f'".as_ptr(), v[0] as f64, v[1] as f64, v[2] as f64) };
    dst
}

/// # Safety
/// `s` is a readable C string. Only the VM thread may use the output.
unsafe fn substring(s: *const c_char, start: i32, length: i32) -> *const c_char {
    static mut BUF: [c_char; 1024] = [0; 1024];
    let dst = (&raw mut BUF).cast::<c_char>();
    // SAFETY: finish scanning before writing; `s` can itself be BUF.
    let size = unsafe { CStr::from_ptr(s) }.to_bytes().len();
    let (start, count) = rules::substring(size, start, length);
    // SAFETY: the range fits the source, with room for a trailing NUL
    // in BUF. ptr::copy permits overlap with the retained prior output.
    unsafe {
        ptr::copy(s.add(start), dst, count);
        *dst.add(count) = 0;
    }
    dst
}

/// # Safety
/// `key` is a readable C string; `name` is the host-owned player string.
/// The VM thread may reuse a property buffer on the next matching query.
#[no_mangle]
pub unsafe extern "C" fn VM_CSQCPlayer(
    key: *const c_char, name: *const c_char, frags: i32, colors: i32, class: f32,
) -> *const c_char {
    static mut FRAGS: [c_char; 16] = [0; 16];
    static mut COLORS: [c_char; 16] = [0; 16];
    static mut CLASS: [c_char; 16] = [0; 16];
    // SAFETY: inspect the fetched player key before formatting the result.
    match unsafe { CStr::from_ptr(key) }.to_bytes() {
        b"name" => name,
        b"frags" => {
            let dst = (&raw mut FRAGS).cast::<c_char>();
            // SAFETY: %d accepts the C int; only the frags buffer is written.
            unsafe { q_snprintf(dst, 16, c"%d".as_ptr(), frags); }
            dst
        }
        b"colors" => {
            let dst = (&raw mut COLORS).cast::<c_char>();
            // SAFETY: %d accepts the C int; only the colors buffer is written.
            unsafe { q_snprintf(dst, 16, c"%d".as_ptr(), colors); }
            dst
        }
        b"playerclass" => {
            let dst = (&raw mut CLASS).cast::<c_char>();
            // SAFETY: %g accepts a double; only the class buffer is written.
            unsafe { q_snprintf(dst, 16, c"%g".as_ptr(), class as f64) };
            dst
        }
        _ => c"".as_ptr(),
    }
}

// One poll per host action. C rebinds the parameter and return blocks on
// each poll; no access to client, renderer or VM globals by layout here.
/// # Safety
/// The VM thread provides a valid poll step, at most eight arguments,
/// and disjoint argument, return and command blocks. Requested strings
/// are live C strings and stat queries supply `stat_count` readable ints.
/// No host action may run until this poll returns.
#[no_mangle]
pub unsafe extern "C" fn VM_CSQCBuiltin(
    id: i32, step: i32, args: &[f32; 24], result: &mut [f32; 3], argc: i32,
    height: i32, stats: *const i32, stat_count: i32, clients: i32, extensions: f32,
    cmd: &mut Command,
) -> Action {
    match id {
        26 => {
            // SAFETY: this poll owns the numeric output buffer.
            cmd.text = unsafe { number(args[0]) };
        }
        27 => {
            // SAFETY: this poll owns the vector output buffer.
            cmd.text = unsafe { vector(args) };
        }
        114 | 327 if step != 0 => {
            // SAFETY: C completed the preceding Fetch action.
            let bytes = unsafe { CStr::from_ptr(cmd.text) }.to_bytes().len();
            result[0] = rules::text_width(id, bytes);
            return Action::Done;
        }
        115 if step > 1 => {
            // SAFETY: both fetch actions completed, in argument order.
            cmd.text = unsafe { concat(cmd.text, cmd.second) };
        }
        116 if step != 0 => {
            // SAFETY: C fetched the source string; the output is VM-local.
            cmd.text = unsafe { substring(cmd.text, cvt_c(args[3]), cvt_c(args[6])) };
        }
        330 | 331 => {
            // SAFETY: C supplies the stat array and its extent for this poll.
            let stats = unsafe { slice::from_raw_parts(stats, stat_count as usize) };
            result[0] = rules::stat(id, stats, cvt_c(args[0]));
            return Action::Done;
        }
        _ => return rules::dispatch(id, step, args, result, argc, height, clients, extensions, cmd),
    }
    Action::SetString
}

/// # Safety
/// Both inputs are live C strings. Only the VM thread accesses the
/// retained result buffer, which may itself be either input.
unsafe fn concat(first: *const c_char, second: *const c_char) -> *const c_char {
    static mut BUF: [c_char; 1024] = [0; 1024];
    let dst = (&raw mut BUF).cast::<c_char>();
    // SAFETY: inspect the inputs before any writes to the retained slot.
    let a = unsafe { CStr::from_ptr(first) }.to_bytes().len().min(1023);
    // SAFETY: the second Fetch produced another terminated string.
    let b = unsafe { CStr::from_ptr(second) }.to_bytes().len().min(1023 - a);
    // SAFETY: both ranges fit BUF. Move the suffix first in case it is the
    // old result. Unlike snprintf, copy allows either source to overlap.
    unsafe {
        ptr::copy(second, dst.add(a), b);
        ptr::copy(first, dst, a);
        *dst.add(a + b) = 0;
    }
    dst
}

mod rules {
    #![forbid(unsafe_code)]

    use super::{cvt_c, mem, Action, Command, Function, Program, HUD, INIT, NAMES, SCORES};

    pub(super) enum HeaderError { Version, Fields, Globals }

    pub(super) fn stride(p: &Program, reserved: i32, edict: i32, vars: i32) -> Result<i32, HeaderError> {
        // V6 reaches its unsupported-format diagnostic only after globals setup.
        // FTE v7 shares our version number, not our table layout.
        if !matches!(p.version, 6 | 7) {
            return Err(HeaderError::Version);
        }
        if p.entity_fields < 0 || p.entity_fields > (i32::MAX - edict) / 4 {
            return Err(HeaderError::Fields);
        }
        if p.globals < reserved {
            return Err(HeaderError::Globals);
        }
        let bytes = p.entity_fields * 4 + edict - vars;
        let mask = mem::size_of::<usize>() as i32 - 1;
        Ok((bytes + mask) & !mask)
    }

    pub(super) fn entries(pool: &[u8], records: impl Iterator<Item = (i32, Function)>) -> [i32; 4] {
        let mut entries = [0; 4];
        for (i, f) in records {
            if f.first < 0 {
                continue;
            }
            if let Some(name) = pool.get(f.name as usize..) {
                for (slot, target) in entries.iter_mut().zip(NAMES) {
                    if name.starts_with(target.to_bytes_with_nul()) {
                        *slot = i; // last eligible definition wins
                        break;
                    }
                }
            }
        }
        entries
    }

    pub(super) fn args(
        event: i32, p: &mut [f32; 7], width: i32, height: i32, engine: i32, version: f32,
    ) -> i32 {
        match event as usize {
            INIT => {
                p[0] = 0.0;
                p[3] = f32::from_bits(engine as u32);
                p[6] = version;
                3
            }
            HUD | SCORES => {
                p[0] = width as f32;
                p[1] = height as f32;
                p[2] = 0.0;
                p[3] = (event as usize == SCORES) as u8 as f32;
                2
            }
            _ => 0,
        }
    }

    pub(super) fn substring(size: usize, start: i32, length: i32) -> (usize, usize) {
        let start = (start.max(0) as usize).min(size);
        // Negative lengths request the rest.
        let count = (length as usize).min(size - start).min(1023);
        (start, count)
    }

    pub(super) fn text_width(id: i32, bytes: usize) -> f32 {
        (if id == 327 { bytes.wrapping_mul(8) } else { bytes }) as f32
    }

    pub(super) fn stat(id: i32, stats: &[i32], index: i32) -> f32 {
        let v = stats.get(index as usize).copied().unwrap_or(0);
        if id == 330 { v as f32 } else { f32::from_bits(v as u32) }
    }

    pub(super) fn dispatch(
        id: i32, step: i32, args: &[f32; 24], result: &mut [f32; 3], argc: i32,
        height: i32, clients: i32, extensions: f32, cmd: &mut Command,
    ) -> Action {
        use Action::*;
        let word = |index: usize| args[3 * index].to_bits() as i32;
        match id {
            1 => {
                if step < argc {
                    cmd.word = word(step as usize);
                    return Print;
                }
            }
            332 => {
                cmd.text = c"".as_ptr();
                return SetString;
            }
            45 | 46 | 99 => {
                cmd.word = word(0);
                // #99 records queries when enabled but advertises no extensions.
                cmd.value = 0.0;
                return match id {
                    45 => Cvar,
                    46 => LocalCmd,
                    99 if extensions != 0.0 => RecordExtension,
                    _ => Extension,
                };
            }
            114..=116 | 327 | 348 if step == 0 => {
                cmd.word = word((id == 348) as usize);
                return Fetch;
            }
            115 => {
                cmd.word = word(1);
                return FetchSecond;
            }
            348 => {
                cmd.word = cvt_c(args[0]);
                if (0..clients).contains(&cmd.word) {
                    return Player;
                }
                cmd.text = c"".as_ptr();
                return SetString;
            }
            316..=318 | 322 | 328 => {
                if step == 0 {
                    cmd.word = word(match id { 322 => 1, 328 => 2, _ => 0 });
                    return Cache;
                }
                match id {
                    316 => result[0] = cmd.word as f32,
                    317 => result[0] = args[0],
                    318 => *result = [cmd.w as f32, cmd.h as f32, 0.0],
                    _ if cmd.word == 0 => return Done,
                    _ => {
                        cmd.x = cvt_c(args[0]);
                        cmd.y = cvt_c(args[1]);
                        if id == 322 {
                            if args[12] >= 1.0 {
                                return Pic;
                            }
                            cmd.value = args[12].clamp(0.0, 1.0);
                            return AlphaPic;
                        }
                        let (w, h) = (cmd.w as f32, cmd.h as f32);
                        cmd.src = [cvt_c(args[9] * w), cvt_c(args[10] * h),
                                   cvt_c(args[12] * w), cvt_c(args[13] * h)];
                        return SubPic;
                    }
                }
            }
            320 | 321 | 326 => {
                cmd.x = cvt_c(args[0]);
                cmd.y = cvt_c(args[1]);
                cmd.value = 1.0;
                cmd.word = if id == 320 { cvt_c(args[3]) } else { word(1) };
                return if id == 320 { Character } else { Text };
            }
            323 => {
                cmd.x = cvt_c(args[0]);
                cmd.y = cvt_c(args[1]);
                cmd.w = cvt_c(args[3]);
                cmd.h = cvt_c(args[4]);
                cmd.word = if args[6] > 0.5 { 251 } else if args[7] > 0.5 { 184 }
                           else if args[8] > 0.5 { 208 } else { 0 };
                return Fill;
            }
            324 => {
                cmd.x = cvt_c(args[0]);
                cmd.y = cvt_c(height as f32 - args[3] - args[9]);
                cmd.w = cvt_c(args[6]);
                cmd.h = cvt_c(args[9]);
                cmd.value = 0.0;
                return Clip;
            }
            325 => return ResetClip,
            _ => return Unimplemented,
        }
        Done
    }
}
