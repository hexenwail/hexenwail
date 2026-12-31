// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/cmd.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
//
// The command layer: the registry every part of the engine adds to, the
// tokenizer every console line and every script line goes through, the command
// buffer the host drains a frame at a time, and the alias table.  Four
// properties of the C original shape the port.
//
// 1. Two ownership regimes, not one.  Command nodes are **hunk**-allocated and
//    never freed (Hunk_AllocName (..., "commands")), and Cmd_AddCommand refuses
//    once host_initialized because a hunk allocation then would be stomped; the
//    caller's name pointer and C handler are stored as given.  Alias nodes and
//    their values are **zone**-allocated (Z_Malloc / Z_Strdup) and freed on
//    reuse and removal, so the alias table is entirely the port's.
//
// 2. The tokenizer hands out owned tokens and one borrowed pointer.  Each
//    cmd_argv entry is Z_Strdup'd and freed on the next call, while cmd_args
//    points **into the caller's text** -- in the engine that is Cbuf_Execute's
//    stack buffer, so it is only meaningful while the caller's frame lives.
//    That is a caller contract in the C, and the port reproduces it rather than
//    "fixing" it.
//
// 3. The command buffer sits on two other ports.  cmd_text is a sizebuf whose
//    storage SZ_Init takes from the hunk, so Cbuf_* reaches through sizebuf.rs
//    into zone.rs; cfg_enginedefaults registers into cvar.rs; and
//    Cmd_CheckCommand walks the cvar list directly, which is why this module
//    uses cvar.rs's CvarC rather than only cvar functions.  com_argc/com_argv
//    are macros over host_parms, so QuakeParmsC comes from host_args.rs.
//
// 4. The target differences are presence, not constants.  The client-only list
//    surface and the four registrations at the end of Cmd_Init exist only when
//    SERVERONLY is absent, and the #if defined(H2W) dispatch arm exists only in
//    hwsv. Registering commands/cmdlist/cvarlist/aliaslist in
//    h2ded or hwsv would give those targets commands the C does not have, which
//    Cmd_Exists makes observable, and hwsv's NULL-handler diagnostic is
//    reproduced only where that arm is compiled.
//
//    Two arms of the C are deliberately NOT reproduced:
//
//      * Cmd_ForwardToServer() sits under H2W && !SERVERONLY, a configuration
//        no target in this tree builds (hexenwail is GLQUAKE + H2W_INTEGRATED,
//        never H2W), so referencing it would be an undefined symbol in the
//        targets the archive is linked into -- the #233 rule.  Like info_str's
//        never-compiled client variant, it is documented rather than ported.
//      * In the non-H2W builds the C calls cmd->function() unconditionally, so
//        a NULL handler is a call through NULL.  No command in this tree
//        registers a NULL handler (the only reason the H2W arm exists is that
//        an H2W client does), so both that path and hwsv's diagnostic are
//        unreachable today.  The port still makes the branch explicit: call the
//        handler when there is one, print hwsv's diagnostic only for that
//        archive, and abort with a diagnostic otherwise rather than
//        silently continuing where the C would fault.
//
// The cfg_enginedefaults cvar and the built-in startup script are ordinary
// engine data: the first is registered through Cvar_RegisterVariable exactly as
// the C does, and the second is used only by clients without hexen.rc.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;
use crate::sizebuf::SizeBufC;
use crate::vm_callback::VmResult;
use crate::host_args::QuakeParmsC;
use core::ffi::{c_char, c_int, c_void, CStr};

/// `MAX_ALIAS_NAME` from cmd.c.
const MAX_ALIAS_NAME: usize = 32;

/// `MAX_ARGS` from cmd.c -- the tokenizer drops tokens beyond this.
const MAX_ARGS: usize = 80;

/// Room for the OS path FS_SharedConfigPath writes.  The C's MAX_OSPATH is
/// PATH_MAX, 4096 on Linux; the size travels with the buffer, so a larger
/// one is always safe.
const CFG_OSPATH: usize = 4096;

/// `MAX_MATCHES` from cmd.h -- what ListCommands/ListCvars/ListAlias cap at.
const MAX_MATCHES: c_int = 128;

/// `sizeof(line)` in Cbuf_Execute, and `sizeof(cmd)` in Cmd_Alias_f.
const LINE_LEN: usize = 1024;

/// `cmd_source_t` from cmd.h: a two-value enum, so an int across the ABI.
const SRC_CLIENT: c_int = 0;
pub(crate) const SRC_COMMAND: c_int = 1;

/// `_PRINT_NORMAL` / `_PRINT_TERMONLY` from printsys.h -- the first argument
/// the C's Con_Printf and Sys_Printf macros pass to CON_Printf.
use crate::print_flags::{PRINT_NONOTIFY, PRINT_NORMAL, PRINT_SAFE, PRINT_TERMONLY};
const PRINT_SAFE_NONOTIFY: u32 = PRINT_SAFE | PRINT_NONOTIFY;

use crate::fs_bases::MAKEPATH_USERDIR;

/// `Z_MAINZONE` from zone.h -- the zone the C puts alias nodes, alias values,
/// tokens and the command buffer's temporary copy in.
const Z_MAINZONE: c_int = 1;

//============================================================================
// the structures the command layer shares with C
//============================================================================

/// `xcommand_t` from cmd.h.  `None` is the C's NULL.
pub type XCommand = Option<unsafe extern "C" fn()>;

/// `cmd_function_t` from cmd.c -- a hunk-allocated registry node.  `name` is
/// the caller's pointer, not a copy.
#[repr(C)]
pub struct CmdFunctionC {
    pub next: *mut CmdFunctionC,
    pub name: *const c_char,
    pub function: XCommand,
}

/// `cmdalias_t` from cmd.c -- a zone-allocated node whose `value` is owned by
/// the module.
#[repr(C)]
pub struct CmdAliasC {
    pub next: *mut CmdAliasC,
    pub name: [c_char; MAX_ALIAS_NAME],
    pub value: *mut c_char,
}

const PTR_SIZE: usize = core::mem::size_of::<*mut c_void>();
const PTR_ALIGN: usize = core::mem::align_of::<*mut c_void>();

const fn align_up(x: usize, align: usize) -> usize {
    (x + align - 1) & !(align - 1)
}

// Derived from the pointer width rather than written down, because the same
// archive is built for wasm32 where a pointer is four bytes; the ABI gate runs
// this check under node for exactly that reason.
const _: () = {
    assert!(core::mem::offset_of!(CmdFunctionC, next) == 0);
    assert!(core::mem::offset_of!(CmdFunctionC, name) == PTR_SIZE);
    assert!(core::mem::offset_of!(CmdFunctionC, function) == 2 * PTR_SIZE);
    assert!(core::mem::size_of::<CmdFunctionC>() == 3 * PTR_SIZE);

    assert!(core::mem::offset_of!(CmdAliasC, next) == 0);
    assert!(core::mem::offset_of!(CmdAliasC, name) == PTR_SIZE);
    assert!(core::mem::offset_of!(CmdAliasC, value) == align_up(PTR_SIZE + MAX_ALIAS_NAME, PTR_ALIGN));
    assert!(core::mem::size_of::<CmdAliasC>()
        == align_up(PTR_SIZE + MAX_ALIAS_NAME, PTR_ALIGN) + PTR_SIZE);
};

// The layout accessors let the C differential harness and
// engine/rust/tests/abi_layout.c check these against the real structs without
// restating Rust's offsets in C.
#[no_mangle]
pub extern "C" fn CmdFunctionC_sizeof() -> usize {
    core::mem::size_of::<CmdFunctionC>()
}

#[no_mangle]
pub extern "C" fn CmdFunctionC_alignof() -> usize {
    core::mem::align_of::<CmdFunctionC>()
}

#[no_mangle]
pub extern "C" fn CmdFunctionC_offsetof_next() -> usize {
    core::mem::offset_of!(CmdFunctionC, next)
}

#[no_mangle]
pub extern "C" fn CmdFunctionC_offsetof_name() -> usize {
    core::mem::offset_of!(CmdFunctionC, name)
}

#[no_mangle]
pub extern "C" fn CmdFunctionC_offsetof_function() -> usize {
    core::mem::offset_of!(CmdFunctionC, function)
}

#[no_mangle]
pub extern "C" fn CmdAliasC_sizeof() -> usize {
    core::mem::size_of::<CmdAliasC>()
}

#[no_mangle]
pub extern "C" fn CmdAliasC_alignof() -> usize {
    core::mem::align_of::<CmdAliasC>()
}

#[no_mangle]
pub extern "C" fn CmdAliasC_offsetof_next() -> usize {
    core::mem::offset_of!(CmdAliasC, next)
}

#[no_mangle]
pub extern "C" fn CmdAliasC_offsetof_name() -> usize {
    core::mem::offset_of!(CmdAliasC, name)
}

#[no_mangle]
pub extern "C" fn CmdAliasC_offsetof_value() -> usize {
    core::mem::offset_of!(CmdAliasC, value)
}

#[no_mangle]
pub extern "C" fn Cmd_MAX_ARGS() -> c_int {
    MAX_ARGS as c_int
}

#[no_mangle]
pub extern "C" fn Cmd_MAX_ALIAS_NAME() -> c_int {
    MAX_ALIAS_NAME as c_int
}

//============================================================================
// what the port calls
//============================================================================

#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_Command, Cvar_FindVarAfter, Cvar_Init, Cvar_RegisterVariable, Cvar_VariableString};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_Command() -> c_int;
    fn Cvar_FindVarAfter(prev_name: *const c_char, with_flags: u32) -> *mut CvarC;
    fn Cvar_Init();
    fn Cvar_RegisterVariable(variable: *mut CvarC);
    fn Cvar_VariableString(var_name: *const c_char) -> *const c_char;
}
#[cfg(feature = "quakefs")]
use crate::quakefs::{FS_FileExists, FS_LoadHunkFile, FS_LoadHunkFileFromOSPath, FS_MakePath};
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_FileExists(filename: *const c_char, path_id: *mut u32) -> c_int;
    fn FS_LoadHunkFile(path: *const c_char, path_id: *mut u32) -> *mut u8;
    fn FS_LoadHunkFileFromOSPath(ospath: *const c_char) -> *mut u8;
    fn FS_MakePath(base: c_int, error: *mut c_int, path: *const c_char) -> *mut c_char;
}
#[cfg(feature = "sizebuf")]
use crate::sizebuf::{SZ_Clear, SZ_Init, SZ_Write};
#[cfg(not(feature = "sizebuf"))]
extern "C" {
    fn SZ_Clear(buf: *mut SizeBufC);
    fn SZ_Init(buf: *mut SizeBufC, data: *mut u8, length: c_int);
    fn SZ_Write(buf: *mut SizeBufC, data: *const c_void, length: c_int);
}
#[cfg(feature = "strlcat")]
use crate::strlcat::q_strlcat;
#[cfg(not(feature = "strlcat"))]
extern "C" {
    fn q_strlcat(dst: *mut c_char, src: *const c_char, siz: usize) -> usize;
}
use crate::zone::{Hunk_AllocName, Hunk_FreeToLowMark, Hunk_LowMark, Z_Free, Z_Malloc, Z_Strdup};

extern "C" {
    #[cfg(feature = "vm_callbacks")]
    fn Cmd_TryInvoke(command: unsafe extern "C" fn()) -> c_int;

    // The token parser and its static buffer (common.c).
    fn COM_Parse(data: *const c_char) -> *const c_char;
    static mut com_token: [c_char; 1024];
    #[cfg(not(all(feature = "quakefs", feature = "engine_storage")))]
    fn FS_SharedConfigPath(name: *const c_char, for_write: c_int, buf: *mut c_char, size: usize) -> c_int;

    /// `host_parms` from engine/hexen2/host.h.  com_argc/com_argv are macros
    /// over its argc/argv (common.h:92-93), so there is no symbol to bind.
    static mut host_parms: *mut QuakeParmsC;

    /// `host_initialized` from engine/hexen2/host.h: Cmd_AddCommand refuses
    /// once it is set, because a hunk allocation then would be stomped.
    static mut host_initialized: c_int;

    /// The real function behind the `Con_Printf(fmt, ...)` macro.  Variadic,
    /// and Rust performs no C default argument promotions: integer arguments
    /// are passed already widened to c_int.
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;

    fn q_strcasecmp(s1: *const c_char, s2: *const c_char) -> c_int;
    fn q_strncasecmp(s1: *const c_char, s2: *const c_char, n: usize) -> c_int;

    fn strcmp(s1: *const c_char, s2: *const c_char) -> c_int;
    fn strlen(s: *const c_char) -> usize;
    fn strcpy(dst: *mut c_char, src: *const c_char) -> *mut c_char;
    fn strstr(haystack: *const c_char, needle: *const c_char) -> *mut c_char;
    // On Windows, Sys_fopen converts the UTF-8 path for the wide CRT (#647).
    #[cfg_attr(windows, link_name = "Sys_fopen")]
    fn fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
    fn fprintf(stream: *mut c_void, format: *const c_char, ...) -> c_int;
    fn fclose(stream: *mut c_void) -> c_int;
}

//============================================================================
// state
//============================================================================

/// `static sizebuf_t cmd_text` -- the command buffer.
static mut CMD_TEXT: SizeBufC = SizeBufC {
    allowoverflow: 0,
    overflowed: 0,
    data: core::ptr::null_mut(),
    maxsize: 0,
    cursize: 0,
    name: core::ptr::null(),
};

/// `cmd_source_t cmd_source` -- exported, written by Cmd_ExecuteString and
/// read by the C that dispatches commands.
#[no_mangle]
pub static mut cmd_source: c_int = SRC_CLIENT;

/// `static cmdalias_t *cmd_alias`.
static mut CMD_ALIAS: *mut CmdAliasC = core::ptr::null_mut();

/// `static cmd_function_t *cmd_functions`.
static mut CMD_FUNCTIONS: *mut CmdFunctionC = core::ptr::null_mut();

/// `static int cmd_argc`.
static mut CMD_ARGC: c_int = 0;

/// `static char *cmd_argv[MAX_ARGS]`.
static mut CMD_ARGV: [*mut c_char; MAX_ARGS] = [core::ptr::null_mut(); MAX_ARGS];

/// `static char cmd_null_string[] = ""`.
static mut CMD_NULL_STRING: [c_char; 1] = [0];

/// `static const char *cmd_args` -- points into the caller's text.
static mut CMD_ARGS: *const c_char = core::ptr::null();

/// `static qboolean cmd_wait`.
static mut CMD_WAIT: c_int = 0;

/// `static cvar_t cfg_enginedefaults = {"cfg_enginedefaults", "1", CVAR_NONE}`.
/// Registered through the Rust cvar port in Cmd_Init, exactly as the C does.
static mut CFG_ENGINEDEFAULTS: CvarC = CvarC {
    name: c"cfg_enginedefaults".as_ptr(),
    string: c"1".as_ptr() as *mut c_char,
    flags: 0,
    value: 0.0,
    integer: 0,
    callback: None,
    next: core::ptr::null_mut(),
    default_string: core::ptr::null_mut(),
};

/// `cmd_engine_defaults[]` -- injected right after default.cfg.
static CMD_ENGINE_DEFAULTS: &[u8] =
    b"alias zoom_in \"togglezoom\"\nalias zoom_out \"togglezoom\"\n\0";

/// `cmd_engine_music_defaults[]` -- Music Type "ALL CODECS", injected after
/// Raven's own default.cfg on clients with sound. CD ONLY can use physical
/// drives on Linux and BSD; elsewhere it uses track files. #786.
static CMD_ENGINE_MUSIC_DEFAULTS: &[u8] = b"bgmtype midi\nbgm_extmusic 1\n\0";

/// `cmd_engine_view_defaults[]` -- the "Full" HUD over Raven's "viewsize
/// 100", injected only on clients after Raven's own default.cfg. At 100 the view ends above a
/// strip of backtile that the HUD Layout row calls "Full"; Ironwail's own
/// default.cfg makes the same change.  #1252.
static CMD_ENGINE_VIEW_DEFAULTS: &[u8] = b"viewsize 110\ndefaultcontrols retail\n\0";

/// `cmd_config_music_pre[]` / `cmd_config_music_post[]` -- around config.cfg,
/// on clients with sound: bgm_cfgversion reads 0 unless
/// the file sets it, and bgm_cfgmigrate moves an older file's
/// "bgmtype cd" to ALL CODECS once.  #819.
static CMD_CONFIG_MUSIC_PRE: &[u8] = b"bgm_cfgversion 0\n\0";
static CMD_CONFIG_MUSIC_POST: &[u8] = b"bgm_cfgmigrate\n\0";

/// `cmd_retail_defaultcfg[]` -- Raven's default.cfg bodies as (length, FNV-1a
/// 32 of the exact bytes): v1.11 data1/pak0.pak (also the Nov. 1997 demo's),
/// portals/pak3.pak, and the Aug. 1997 demo's data1/pak0.pak (#790).
static CMD_RETAIL_DEFAULTCFG: [(usize, u32); 3] = [
    (2793, 0x203a_21dd),
    (3164, 0xf647_24a0),
    (2646, 0x552c_3693),
];

/// Retail startup commands for PAK-only installs without a loose hexen.rc.
static CMD_BUILTIN_HEXENRC: &[u8] = b"developer 0\nexec default.cfg\nexec config.cfg\nexec autoexec.cfg\nmenu_main\nstuffcmds\n\0";

/// `static qboolean done` in Cmd_StuffCmds_f.
static mut STUFFCMDS_DONE: c_int = 0;

/// `static const char *legacy_cmds[]` in Cmd_ExecuteString -- removed legacy
/// commands that an old config may still name, silently ignored.
static LEGACY_CMDS: [&[u8]; 13] = [
    b"gl_ztrick\0",
    b"gl_max_size\0",
    b"sys_delay\0",
    b"r_transwater\0",
    b"_windowed_mouse\0",
    b"vid_stretch_by_2\0",
    b"vid_config_y\0",
    b"vid_config_x\0",
    b"_vid_default_mode_win\0",
    b"_vid_default_mode\0",
    b"_vid_wait_override\0",
    b"vid_nopageflip\0",
    b"sys_quake2\0",
];

//============================================================================
// the command buffer
//============================================================================

/// `Cbuf_Init`
///
/// # Safety
/// Initialize once on the engine thread with a live low hunk.
#[no_mangle]
pub unsafe extern "C" fn Cbuf_Init() {
    // SAFETY: SZ_Init allocates from the hunk for a null data pointer.
    // A config can include archived switches from multiple mods (#904).
    unsafe { SZ_Init(&raw mut CMD_TEXT, core::ptr::null_mut(), 64 * 1024) };
}

/// `Cbuf_Clear`
///
/// # Safety
/// Engine thread only, after Cbuf_Init.
#[no_mangle]
pub unsafe extern "C" fn Cbuf_Clear() {
    // SAFETY: The engine thread owns the initialized queue.
    unsafe { SZ_Clear(&raw mut CMD_TEXT) };
}

/// `Cbuf_AddText`
///
/// # Safety
/// Engine thread only, after Cbuf_Init. `text` must be a readable C string
/// separate from the queue's writable storage.
#[no_mangle]
pub unsafe extern "C" fn Cbuf_AddText(text: *const c_char) {
    let text_buf = &raw mut CMD_TEXT;
    // SAFETY: The caller supplies a terminated string. The initialized
    // queue owns maxsize bytes and cursize is within that allocation.
    let len = unsafe { strlen(text) };
    let remaining = unsafe { (*text_buf).maxsize - (*text_buf).cursize };
    if len >= remaining as usize {
        // SAFETY: The single %s receives a static C string.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s: overflow\n".as_ptr(), c"Cbuf_AddText".as_ptr()) };
        return;
    }
    // SAFETY: The disjoint input fits, including the reserved final byte.
    unsafe { SZ_Write(text_buf, text.cast(), len as c_int) };
}

/// `Cbuf_InsertText` -- prepends, so the inserted text runs first.
///
/// # Safety
/// As for Cbuf_AddText, with the main zone initialized.
#[no_mangle]
pub unsafe extern "C" fn Cbuf_InsertText(text: *const c_char) {
    let text_buf = &raw mut CMD_TEXT;
    // SAFETY: The engine thread owns the queue and its initialized prefix.
    let templen = unsafe { (*text_buf).cursize };
    let mut temp = core::ptr::null_mut();
    if templen != 0 {
        // SAFETY: The fresh zone block is disjoint and exactly large enough
        // for the prefix. Save it before clearing the queue.
        unsafe {
            temp = Z_Malloc(templen, Z_MAINZONE);
            core::ptr::copy_nonoverlapping((*text_buf).data, temp.cast(), templen as usize);
            SZ_Clear(text_buf);
        }
    }

    // SAFETY: The input is independent of the queue. SZ_Write enforces
    // capacity, including when restoring the original tail.
    unsafe {
        Cbuf_AddText(text);
        SZ_Write(text_buf, c"\n".as_ptr().cast(), 1);
    }

    if templen != 0 {
        // SAFETY: The saved prefix remains live until SZ_Write copies it.
        unsafe {
            SZ_Write(text_buf, temp, templen);
            Z_Free(temp);
        }
    }
}

mod command_line {
    #![forbid(unsafe_code)]
    use super::{c_char, CMD_RETAIL_DEFAULTCFG, LINE_LEN};

    pub(super) fn retail_default(bytes: &[u8]) -> bool {
        let mut h: u32 = 2_166_136_261;
        for &b in bytes {
            h ^= u32::from(b);
            h = h.wrapping_mul(16_777_619);
        }
        CMD_RETAIL_DEFAULTCFG.iter().any(|&(len, fnv)| len == bytes.len() && fnv == h)
    }

    // Preserve the host's plain-char signedness, just like COM_Parse.
    pub(super) fn space(ch: c_char) -> bool {
        ch != 0 && ch <= b' ' as c_char && ch != b'\n' as c_char
    }

    // A switch ends a command, but -1 and -.5 are arguments. Each input
    // contributes at most its length plus one byte: a '+' is replaced by
    // a separator and the command's newline. Reserve one final NUL.
    pub(super) fn stuff<'a>(args: impl Iterator<Item = &'a [u8]>, out: &mut [u8]) -> bool {
        let mut active = false;
        let mut len = 0;
        for arg in args {
            let command = arg.strip_prefix(b"+");
            let switch = arg.starts_with(b"-")
                && !matches!(arg, [_, b'0'..=b'9', ..] | [_, b'.', b'0'..=b'9', ..]);
            if command.is_some() || switch {
                if active {
                    out[len] = b'\n';
                    len += 1;
                }
                active = command.is_some();
            }
            if !active {
                continue;
            }
            if len != 0 || command.is_none() {
                out[len] = b' ';
                len += 1;
            }
            let word = command.unwrap_or(arg);
            out[len..len + word.len()].copy_from_slice(word);
            len += word.len();
        }
        if active {
            out[len] = b'\n';
            len += 1;
        }
        out[len] = 0;
        len != 0
    }

    // Consume the entire command even when only its prefix fits in line.
    // Quotes protect semicolons but never a physical line break.
    pub(super) fn take(text: &mut [u8], line: &mut [u8; LINE_LEN]) -> usize {
        let mut quoted = false;
        let end = text.iter().position(|&ch| {
            if ch == b'"' {
                quoted = !quoted;
            }
            ch == b'\n' || (ch == b';' && !quoted)
        }).unwrap_or(text.len());
        let copied = end.min(LINE_LEN - 1);
        line[..copied].copy_from_slice(&text[..copied]);
        line[copied] = 0;
        let consumed = (end + 1).min(text.len());
        text.copy_within(consumed.., 0);
        text.len() - consumed
    }
}

/// # Safety
/// Run on the engine thread. A nonempty CMD_TEXT owns cursize initialized
/// bytes. Dispatch can prepend commands or recursively drain the queue, so
/// release the borrow and commit the remaining length before every call.
pub(crate) unsafe fn execute_buffer() -> VmResult<()> {
    let mut line = [0u8; LINE_LEN];
    loop {
        // SAFETY: The engine thread owns the queue between dispatches.
        let buf = unsafe { &mut *(&raw mut CMD_TEXT) };
        if buf.cursize == 0 {
            break;
        }
        // SAFETY: The nonempty initialized prefix is exclusively ours
        // until take returns. Neither borrow survives dispatch.
        let text = unsafe { core::slice::from_raw_parts_mut(buf.data, buf.cursize as usize) };
        buf.cursize = command_line::take(text, &mut line) as c_int;
        // SAFETY: take terminated the local copy, which lives through
        // recursive execution. Propagate cancellation before touching wait.
        unsafe { execute_string(line.as_ptr().cast(), SRC_COMMAND) }?;

        // SAFETY: Only the engine thread accesses this one-shot flag.
        if unsafe { CMD_WAIT } != 0 {
            unsafe { CMD_WAIT = 0 };
            break;
        }
    }
    Ok(())
}

crate::vm_export!(Cbuf_Execute, Cbuf_TryExecute, execute_buffer());

//============================================================================
// script commands
//============================================================================

/// `Cmd_StuffCmds_f` -- turns `+cmd args` command-line parameters into buffer
/// text, once.
///
/// # Safety
/// Engine thread only, with queue and zone initialized. Host argv has argc
/// slots holding nulls or stable C strings whose combined size fits the zone.
#[no_mangle]
#[allow(non_snake_case)]
pub unsafe extern "C" fn Cmd_StuffCmds_f() {
    // SAFETY: Claim this one-shot command before any allocator or queue call.
    if unsafe { STUFFCMDS_DONE } != 0 {
        return;
    }
    unsafe { STUFFCMDS_DONE = 1 };

    // SAFETY: Read only the live host argument table. NEXTSTEP may leave
    // null slots in place of -NXHost; omit them from both passes.
    let (argc, argv) = unsafe { ((*host_parms).argc, (*host_parms).argv) };
    let args = (1..argc).filter_map(|i| {
        // SAFETY: The range excludes argc and each present slot is terminated.
        let arg = unsafe { *argv.add(i as usize) };
        if arg.is_null() { None } else { Some(unsafe { CStr::from_ptr(arg) }.to_bytes()) }
    });
    let size: usize = args.clone().map(|arg| arg.len() + 1).sum();
    if size == 0 {
        return;
    }
    // SAFETY: The host arguments fit a zone request. Z_Malloc returns
    // exactly this many initialized bytes, independent of host argv.
    let text = unsafe { Z_Malloc((size + 1) as c_int, Z_MAINZONE) };
    let out = unsafe { core::slice::from_raw_parts_mut(text.cast(), size + 1) };
    if command_line::stuff(args, out) {
        // SAFETY: The local zone string is terminated and insertion copies it.
        unsafe { Cbuf_InsertText(text.cast()) };
    }
    // SAFETY: No borrow of the temporary allocation remains.
    unsafe { Z_Free(text) };
}

/// Look up hexen.rc on every gamedir change so a mod's own script wins.
///
/// # Safety
/// Engine thread only, with the filesystem and console initialized.
#[no_mangle]
pub unsafe extern "C" fn Cmd_StartupScript() -> *const c_char {
    // SAFETY: The static name has no path-id output; the diagnostic has
    // no format arguments and both possible results have static lifetime.
    if crate::CLIENT
        && unsafe { FS_FileExists(c"hexen.rc".as_ptr(), core::ptr::null_mut()) } == 0
    {
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"Could not load hexen.rc. Using the built-in startup script.\n".as_ptr(),
            );
        }
        return CMD_BUILTIN_HEXENRC.as_ptr().cast::<c_char>();
    }
    c"exec hexen.rc\n".as_ptr()
}

/// `Cmd_Exec_f`
///
/// # Safety
/// Engine-thread command callback with live tokens, filesystem and queue.
/// No persistent low-hunk allocations may intervene during the script load.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_Exec_f() {
    // SAFETY: Current tokens are live; this usage string has no conversions.
    if unsafe { Cmd_Argc() } != 2 {
        unsafe { CON_Printf(PRINT_NORMAL, c"exec <filename> : execute a script file\n".as_ptr()) };
        return;
    }

    // SAFETY: The script is temporary low-hunk data. The loader and both
    // redirect variants accept the live filename and local path storage.
    let mark = unsafe { Hunk_LowMark() };
    let mut cfgpath = [0 as c_char; CFG_OSPATH];
    #[cfg(all(feature = "quakefs", feature = "engine_storage"))]
    let shared = unsafe { crate::cfgshare::shared_config_path(Cmd_Argv(1), false, &mut cfgpath) };
    #[cfg(not(all(feature = "quakefs", feature = "engine_storage")))]
    let shared = unsafe { FS_SharedConfigPath(Cmd_Argv(1), 0, cfgpath.as_mut_ptr(), cfgpath.len()) } != 0;
    // SAFETY: On success the redirect produced a terminated OS path;
    // otherwise use the original token and omit the optional path-id.
    let f = if shared {
        unsafe { FS_LoadHunkFileFromOSPath(cfgpath.as_ptr()) }
    } else {
        unsafe { FS_LoadHunkFile(Cmd_Argv(1), core::ptr::null_mut()) }
    }
    .cast::<c_char>();
    if f.is_null() {
        // SAFETY: %s reads the current filename token.
        unsafe { CON_Printf(PRINT_NORMAL, c"Could not load script: %s\n".as_ptr(), Cmd_Argv(1)) };
        return;
    }
    // SAFETY: %s reads the current filename token.
    unsafe { CON_Printf(PRINT_SAFE_NONOTIFY, c"Executing %s\n".as_ptr(), Cmd_Argv(1)) };

    // Inserts in reverse, defaults first: Cbuf_InsertText prepends, so the file
    // body ends up ahead of the engine defaults (zoom, then music, then view),
    // which end up ahead of the rest of the buffer.  Order is default.cfg ->
    // engine defaults -> config.cfg.
    // SAFETY: Compare the current token against static C strings on the
    // engine thread. Only a boolean escapes each read of the live cvar.
    let defaults_for = |name: &CStr| unsafe {
        CFG_ENGINEDEFAULTS.integer != 0 && q_strcasecmp(Cmd_Argv(1), name.as_ptr()) == 0
    };
    let mut custom_defaults = false;
    if defaults_for(c"default.cfg") {
        // SAFETY: The loader appends a NUL. Finish borrowing the file
        // before any insertion, which copies its input into the queue.
        let retail = command_line::retail_default(unsafe { CStr::from_ptr(f) }.to_bytes());
        // SAFETY: All defaults below are terminated static scripts.
        if crate::CLIENT {
            if retail {
                unsafe { Cbuf_InsertText(CMD_ENGINE_VIEW_DEFAULTS.as_ptr().cast()) };
            } else {
                custom_defaults = true;
                unsafe { Cbuf_InsertText(c"defaultcontrols inherited\n".as_ptr()) };
            }
        }
        if crate::MUSIC && retail {
            unsafe { Cbuf_InsertText(CMD_ENGINE_MUSIC_DEFAULTS.as_ptr().cast()) };
        }
        unsafe { Cbuf_InsertText(CMD_ENGINE_DEFAULTS.as_ptr().cast()) };
    }
    // SAFETY: The control scripts are static and terminated.
    if crate::CLIENT && defaults_for(c"autoexec.cfg") {
        unsafe { Cbuf_InsertText(c"defaultcontrols autoexec\n".as_ptr()) };
    }
    if crate::CLIENT && defaults_for(c"config.cfg") {
        unsafe { Cbuf_InsertText(c"defaultcontrols config\n".as_ptr()) };
    }
    let migrate = crate::MUSIC && defaults_for(c"config.cfg");
    // SAFETY: Insert in reverse order. The file remains live until all
    // copies finish; only static strings surround it.
    if migrate {
        unsafe { Cbuf_InsertText(CMD_CONFIG_MUSIC_POST.as_ptr().cast()) };
    }
    unsafe { Cbuf_InsertText(f) };
    if migrate {
        unsafe { Cbuf_InsertText(CMD_CONFIG_MUSIC_PRE.as_ptr().cast()) };
    } else if custom_defaults {
        // Seed mod controls before the script, including nested execs and aliases.
        unsafe { Cbuf_InsertText(c"defaultcontrols prepare\n".as_ptr()) };
    }
    // SAFETY: Only the copied queue text survives this hunk rollback.
    unsafe { Hunk_FreeToLowMark(mark) };
}

/// `Cmd_Echo_f`
///
/// # Safety
/// Engine-thread callback with live command tokens and console.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_Echo_f() {
    let mut i: c_int = 1;
    // SAFETY: Recheck the current argument count after each print. Each
    // %s reads one live token and the final newline has no conversions.
    while i < unsafe { Cmd_Argc() } {
        unsafe { CON_Printf(PRINT_NORMAL, c"%s ".as_ptr(), Cmd_Argv(i)) };
        i += 1;
    }
    unsafe { CON_Printf(PRINT_NORMAL, c"\n".as_ptr()) };
}

/// # Safety
/// Engine thread only. Hunk nodes and registered names must remain live
/// throughout traversal. Yield only copies, never borrows across callbacks.
unsafe fn commands() -> impl Iterator<Item = (*const c_char, XCommand)> {
    // SAFETY: The registry is initialized and extended on this thread.
    let mut cmd = unsafe { CMD_FUNCTIONS };
    core::iter::from_fn(move || {
        // SAFETY: A non-null link identifies a live hunk node.
        let node = unsafe { cmd.as_ref() }?;
        cmd = node.next;
        Some((node.name, node.function))
    })
}

/// # Safety
/// Engine thread only. Do not remove or redefine aliases during traversal
/// or retain the returned pointers after the nodes or values are freed.
unsafe fn aliases() -> impl Iterator<Item = (*const c_char, *mut c_char)> {
    // SAFETY: Only the engine thread writes the list head.
    let mut alias = unsafe { CMD_ALIAS };
    core::iter::from_fn(move || {
        // SAFETY: Non-null links designate live zone nodes during the walk.
        let node = unsafe { alias.as_ref() }?;
        alias = node.next;
        Some((node.name.as_ptr(), node.value))
    })
}

/// # Safety
/// Engine thread only, with the cvar list stable throughout traversal.
/// String pointers expire on replacement.
unsafe fn cvars() -> impl Iterator<Item = (*const c_char, *mut c_char)> {
    // SAFETY: The empty name starts iteration at the head.
    let mut var = unsafe { Cvar_FindVarAfter(c"".as_ptr(), 0) };
    core::iter::from_fn(move || {
        // SAFETY: The engine maintains live nodes with terminated strings.
        let node = unsafe { var.as_ref() }?;
        var = node.next;
        Some((node.name, node.string))
    })
}

/// Return the link to the exact-case alias or the null tail link.
///
/// # Safety
/// Engine thread only. `name` is a C string. Do not retain the link across
/// list mutation or use it after its containing node is freed.
unsafe fn alias_link(name: *const c_char) -> *mut *mut CmdAliasC {
    let mut link = &raw mut CMD_ALIAS;
    loop {
        // SAFETY: Each link belongs to the head or a still-linked zone node.
        let node = unsafe { *link };
        if node.is_null() || unsafe { strcmp(name, (*node).name.as_ptr()) } == 0 {
            return link;
        }
        // SAFETY: The node is non-null and remains linked.
        link = unsafe { &raw mut (*node).next };
    }
}

/// `Cmd_Alias_f`
///
/// # Safety
/// Engine-thread callback with live tokens and main zone. Console prints
/// and zone operations must not mutate the alias list or retokenize.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_Alias_f() {
    let mut cmd = [0 as c_char; LINE_LEN];
    // SAFETY: The callback owns the current tokens. Aliases stay linked
    // during listing; both %s arguments are terminated zone strings.
    if unsafe { Cmd_Argc() } == 1 {
        unsafe { CON_Printf(PRINT_NORMAL, c"Current alias commands:\n".as_ptr()) };
        for (name, value) in unsafe { aliases() } {
            unsafe { CON_Printf(PRINT_NORMAL, c"%s : %s\n".as_ptr(), name, value) };
        }
        return;
    }

    // SAFETY: The first argument is a live terminated zone token.
    let s = unsafe { Cmd_Argv(1) };
    if unsafe { Cmd_Argc() } == 2 {
        // SAFETY: Exact lookup yields a live alias or null. Print its
        // value only while linked and before any mutation.
        let a = unsafe { *alias_link(s) };
        if a.is_null() {
            unsafe { CON_Printf(PRINT_NORMAL, c"No alias named %s\n".as_ptr(), s) };
        } else {
            unsafe { CON_Printf(PRINT_NORMAL, c"%s : %s\n".as_ptr(), s, (*a).value) };
        }
        return;
    }

    // SAFETY: The token remains live and the diagnostic has no conversions.
    if unsafe { strlen(s) } >= MAX_ALIAS_NAME {
        unsafe { CON_Printf(PRINT_NORMAL, c"Alias name is too long\n".as_ptr()) };
        return;
    }

    // SAFETY: No intervening operation modifies the alias list. Reuse
    // the matching node, or prepend a new suitably aligned zone block.
    let mut a = unsafe { *alias_link(s) };
    if a.is_null() {
        unsafe {
            a = Z_Malloc(core::mem::size_of::<CmdAliasC>() as c_int, Z_MAINZONE).cast();
            (*a).next = CMD_ALIAS;
            CMD_ALIAS = a;
        }
    } else {
        // SAFETY: Each existing alias owns its separate duplicated value.
        unsafe { Z_Free((*a).value.cast()) };
    }
    // SAFETY: The length check reserved space for the terminating NUL.
    unsafe { strcpy((*a).name.as_mut_ptr(), s) };

    // copy the rest of the command line
    let cmdp = cmd.as_mut_ptr();
    // SAFETY: Use only current tokens and static separators. The local
    // array starts zeroed and q_strlcat maintains its terminator.
    let c = unsafe { Cmd_Argc() };
    let mut i: c_int = 2;
    while i < c {
        unsafe { q_strlcat(cmdp, Cmd_Argv(i), LINE_LEN) };
        if i != c - 1 {
            unsafe { q_strlcat(cmdp, c" ".as_ptr(), LINE_LEN) };
        }
        i += 1;
    }
    if unsafe { q_strlcat(cmdp, c"\n".as_ptr(), LINE_LEN) } >= LINE_LEN {
        // SAFETY: No conversions; replace the overlong value by a newline.
        unsafe { CON_Printf(PRINT_NORMAL, c"alias value too long!\n".as_ptr()) };
        cmd[0] = b'\n' as c_char;
        cmd[1] = 0;
    }

    // SAFETY: Transfer a fresh zone copy to the still-linked node.
    unsafe { (*a).value = Z_Strdup(cmd.as_ptr()) };
}

/// # Safety
/// On the engine thread `link` must point to a non-null alias link. Its
/// node and value are individually owned zone allocations with no readers.
unsafe fn remove_alias(link: *mut *mut CmdAliasC) {
    // SAFETY: Unlink before freeing either allocation.
    let node = unsafe { *link };
    unsafe { *link = (*node).next };
    // SAFETY: Neither allocation is reachable from the registry now.
    unsafe {
        Z_Free((*node).value.cast());
        Z_Free(node.cast());
    }
}

/// `Cmd_Unalias_f`
///
/// # Safety
/// Engine-thread callback with live tokens and no outstanding alias readers.
#[no_mangle]
#[allow(non_snake_case)]
pub unsafe extern "C" fn Cmd_Unalias_f() {
    // SAFETY: The callback has current tokens and a live console.
    if unsafe { Cmd_Argc() } != 2 {
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"unalias <name> : delete alias\nunaliasall : delete all aliases\n".as_ptr(),
            );
        }
        return;
    }

    // SAFETY: The live argument is distinct from alias storage. Consume
    // the link immediately, and remove only a non-null match.
    let name = unsafe { Cmd_Argv(1) };
    let link = unsafe { alias_link(name) };
    if unsafe { *link }.is_null() {
        unsafe { CON_Printf(PRINT_NORMAL, c"No alias named %s\n".as_ptr(), name) };
    } else {
        unsafe { remove_alias(link) };
    }
}

/// `Cmd_Unaliasall_f`
///
/// # Safety
/// Engine thread only, with the zone live and no outstanding alias readers.
#[no_mangle]
#[allow(non_snake_case)]
pub unsafe extern "C" fn Cmd_Unaliasall_f() {
    // SAFETY: The head is a live link and removal advances it each time.
    while !unsafe { CMD_ALIAS }.is_null() {
        unsafe { remove_alias(&raw mut CMD_ALIAS) };
    }
}

//============================================================================
// command execution
//============================================================================

/// `Cmd_Argc`
///
/// # Safety
/// Read the engine thread's current token state only on that thread.
#[no_mangle]
pub unsafe extern "C" fn Cmd_Argc() -> c_int {
    // SAFETY: No concurrent tokenizer.
    unsafe { CMD_ARGC }
}

/// `Cmd_Argv`
///
/// # Safety
/// Engine thread only. Do not retain a returned token past retokenization.
#[no_mangle]
pub unsafe extern "C" fn Cmd_Argv(arg: c_int) -> *const c_char {
    // SAFETY: The tokenizer owns exactly the first CMD_ARGC entries.
    if arg < 0 || arg >= unsafe { CMD_ARGC } {
        return (&raw const CMD_NULL_STRING).cast::<c_char>();
    }
    unsafe { CMD_ARGV[arg as usize] }
}

/// `Cmd_Args` -- argv(1)..argv(argc-1) as one string; a pointer into the
/// caller's text, not a copy.
///
/// # Safety
/// Engine thread only. Use the result only while the tokenizer's caller
/// still owns the input and no subsequent command has replaced it.
#[no_mangle]
pub unsafe extern "C" fn Cmd_Args() -> *const c_char {
    // SAFETY: Copy the engine-thread pointer without borrowing the text.
    let args = unsafe { CMD_ARGS };
    if args.is_null() {
        return (&raw const CMD_NULL_STRING).cast::<c_char>();
    }
    args
}

/// `Cmd_TokenizeString`
///
/// # Safety
/// Engine thread only, with the zone initialized and prior tokens unused.
/// `text` must be a C string independent of those tokens, live through all
/// Cmd_Args uses. The parser and allocator must not recursively tokenize.
#[no_mangle]
pub unsafe extern "C" fn Cmd_TokenizeString(text: *const c_char) {
    // SAFETY: Only initialized slots own a Z_Strdup allocation. No caller
    // retains the old tokens, and no token array borrow crosses Z_Free.
    for i in 0..unsafe { CMD_ARGC } {
        unsafe { Z_Free(CMD_ARGV[i as usize].cast()) };
    }
    unsafe {
        CMD_ARGC = 0;
        CMD_ARGS = core::ptr::null();
    }

    let mut t = text;
    loop {
        // SAFETY: t starts at text or a COM_Parse suffix. Advance only
        // over non-NUL whitespace, so the next byte is still in bounds.
        while command_line::space(unsafe { *t }) {
            t = unsafe { t.add(1) };
        }
        if matches!(unsafe { *t } as u8, 0 | b'\n') {
            return;
        }
        // SAFETY: Publish the borrowed suffix before parsing argument one,
        // including when COM_Parse finds only a comment.
        if unsafe { CMD_ARGC } == 1 {
            unsafe { CMD_ARGS = t };
        }
        // SAFETY: COM_Parse receives a stable C string and returns null or
        // a suffix of that string, writing a terminated com_token.
        t = unsafe { COM_Parse(t) };
        if t.is_null() {
            return;
        }

        // SAFETY: Duplicate the parser's scratch string before the next
        // parse and publish the new slot only within the token array.
        if unsafe { CMD_ARGC } < MAX_ARGS as c_int {
            unsafe {
                CMD_ARGV[CMD_ARGC as usize] = Z_Strdup((&raw const com_token).cast());
                CMD_ARGC += 1;
            }
        }
    }
}

/// `Cmd_AddCommand` -- links the caller's node into the registry.  Refused
/// after host_initialized, for a name that is already a cvar, and for a name
/// that is already a command.
///
/// # Safety
/// Engine thread only, during startup. The terminated name and any handler
/// must remain valid for the registry's lifetime. Handlers must obey the
/// engine callback ABI and return through its checked boundary when enabled.
#[no_mangle]
pub unsafe extern "C" fn Cmd_AddCommand(cmd_name: *const c_char, function: XCommand) {
    // SAFETY: Startup is serialized; hunk allocations after init are fatal.
    if unsafe { host_initialized } != 0 {
        unsafe { Sys_Error(c"Cmd_AddCommand after host_initialized".as_ptr()) };
    }

    // SAFETY: Lookup receives a stable name and returns a C string even
    // on a miss. Both diagnostic arguments are terminated names.
    if unsafe { *Cvar_VariableString(cmd_name) } != 0 {
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: %s already defined as a var\n".as_ptr(),
                c"Cmd_AddCommand".as_ptr(),
                cmd_name,
            );
        }
        return;
    }

    // SAFETY: Exact-case lookup and the diagnostic use the same live name.
    if unsafe { Cmd_Exists(cmd_name) } != 0 {
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: %s already defined\n".as_ptr(),
                c"Cmd_AddCommand".as_ptr(),
                cmd_name,
            );
        }
        return;
    }

    // SAFETY: The low hunk is live and provides aligned permanent storage.
    let cmd = unsafe {
        Hunk_AllocName(core::mem::size_of::<CmdFunctionC>() as c_int, c"commands".as_ptr())
    }.cast::<CmdFunctionC>();
    // SAFETY: Initialize before publishing the new head on the engine thread.
    unsafe {
        (*cmd).name = cmd_name;
        (*cmd).function = function;
        (*cmd).next = CMD_FUNCTIONS;
        CMD_FUNCTIONS = cmd;
    }
}

/// `Cmd_Exists`
///
/// # Safety
/// Engine thread only. `cmd_name` must point to a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Cmd_Exists(cmd_name: *const c_char) -> c_int {
    // SAFETY: The permanent list and both names are live during comparison.
    let mut entries = unsafe { commands() };
    entries.any(|(name, _)| unsafe { strcmp(cmd_name, name) == 0 }) as c_int
}

/// `Cmd_AliasExists`
///
/// # Safety
/// Engine thread only. `alias_name` must point to a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Cmd_AliasExists(alias_name: *const c_char) -> c_int {
    // SAFETY: Comparison cannot mutate the list or invalidate the names.
    let mut entries = unsafe { aliases() };
    entries.any(|(name, _)| unsafe { q_strcasecmp(alias_name, name) == 0 }) as c_int
}

/// `Cmd_CheckCommand` -- is this a command, a cvar or an alias?  The cvar half
/// walks the list directly, which is why this module carries the cvar_t layout.
///
/// # Safety
/// Engine thread only. `partial` must be null or a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Cmd_CheckCommand(partial: *const c_char) -> c_int {
    // SAFETY: Check for null before reading the first byte.
    if partial.is_null() || unsafe { *partial } == 0 {
        return 0;
    }

    // SAFETY: These exact-case lookups do not mutate any registry; all
    // compared names stay live. Preserve command, cvar, alias precedence.
    if unsafe { Cmd_Exists(partial) } != 0 {
        return 1;
    }
    if unsafe { cvars() }.any(|(name, _)| unsafe { strcmp(partial, name) == 0 }) {
        return 1;
    }
    (!unsafe { *alias_link(partial) }.is_null()) as c_int
}

/// `Cmd_ExecuteString` -- functions, then aliases, then cvars, then the
/// silently ignored legacy names, then the diagnostic.
///
/// # Safety
/// As for Cmd_TokenizeString. Keep the input alive through dispatch. The
/// engine callback may replace tokens, aliases and queue contents recursively.
pub(crate) unsafe fn execute_string(text: *const c_char, src: c_int) -> VmResult<()> {
    // SAFETY: Install the source and new tokens on the engine thread.
    unsafe {
        cmd_source = src;
        Cmd_TokenizeString(text);
    }

    // SAFETY: Tokenization just published the current argument count.
    if unsafe { Cmd_Argc() } == 0 {
        return Ok(()); // no tokens
    }

    // SAFETY: The first token is live until dispatch. Only copied pointers
    // cross the lookup, never references into the registry or argument array.
    let token = unsafe { CMD_ARGV[0] };
    for (name, function) in unsafe { commands() } {
        if unsafe { q_strcasecmp(token, name) } == 0 {
            match function {
                Some(f) => {
                    // SAFETY: The registered handler is live and has the
                    // command ABI. Propagate failure before any further work.
                    #[cfg(feature = "vm_callbacks")]
                    crate::vm_callback::status(unsafe { Cmd_TryInvoke(f) })?;
                    #[cfg(not(feature = "vm_callbacks"))]
                    unsafe { f() };
                }
                None => {
                    // The C's H2W arm: an H2W client registers commands with a
                    // NULL handler so they forward to the server, and hwsv -
                    // the only H2W target here - reports it instead.  No
                    // command in this tree registers a NULL handler, and the
                    // non-H2W C has no check at all, calling through NULL; the
                    // port refuses loudly rather than continuing.
                    // SAFETY: The registered name is a permanent C string.
                    if crate::HWSV {
                        unsafe {
                            CON_Printf(
                                PRINT_TERMONLY,
                                c"FIXME: command %s has NULL handler function\n".as_ptr(),
                                name,
                            );
                        }
                    } else {
                        unsafe { Sys_Error(c"%s: NULL handler for %s".as_ptr(), c"Cmd_ExecuteString".as_ptr(), name) };
                    }
                }
            }
            return Ok(());
        }
    }

    // SAFETY: The list is stable during matching. Insertion copies the
    // alias value and does not execute it or retokenize.
    for (name, value) in unsafe { aliases() } {
        if unsafe { q_strcasecmp(token, name) } == 0 {
            unsafe { Cbuf_InsertText(value) };
            return Ok(());
        }
    }

    // SAFETY: No registry borrow survives a possible cvar callback. On
    // a miss read the current token again rather than retaining the old one.
    if unsafe { Cvar_Command() } == 0 {
        // silently ignore removed legacy commands (from old configs)
        for legacy in LEGACY_CMDS.iter() {
            let lc = legacy.as_ptr().cast::<c_char>();
            // SAFETY: Both current token and table entries are C strings.
            if unsafe { q_strcasecmp(Cmd_Argv(0), lc) } == 0 {
                return Ok(());
            }
        }
        // SAFETY: %s receives the current live command name.
        unsafe { CON_Printf(PRINT_NORMAL, c"Unknown command \"%s\"\n".as_ptr(), Cmd_Argv(0)) };
    }
    Ok(())
}

crate::vm_export!(Cmd_ExecuteString, Cmd_TryExecuteString, execute_string(text: *const c_char, src: c_int));

/// `Cmd_CheckParm`
///
/// # Safety
/// Engine thread only. `parm` must be a C string; null is a fatal error.
#[no_mangle]
pub unsafe extern "C" fn Cmd_CheckParm(parm: *const c_char) -> c_int {
    if parm.is_null() {
        // SAFETY: The diagnostic has one static %s argument.
        unsafe { Sys_Error(c"%s: null input\n".as_ptr(), c"Cmd_CheckParm".as_ptr()) };
    }

    // SAFETY: Comparison cannot reenter; tokens remain live for the scan.
    for i in 1..unsafe { Cmd_Argc() } {
        if unsafe { q_strcasecmp(parm, Cmd_Argv(i)) } == 0 {
            return i;
        }
    }

    0
}

//============================================================================
// the client-only listing surface
//============================================================================

/// # Safety
/// Engine thread only. The iterator yields live C names; `prefix` is null
/// or a stable C string. For collection, `pos` is nonnegative and `buf`
/// has MAX_MATCHES writable slots disjoint from the names and prefix.
unsafe fn list_names(
    names: impl Iterator<Item = *const c_char>,
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: Only non-null prefixes are measured.
    let prelen = if prefix.is_null() { 0 } else { unsafe { strlen(prefix) } };
    let mut count = 0;
    for name in names {
        // SAFETY: A positive length implies a live prefix; comparison
        // stops at either terminator.
        if prelen != 0 && unsafe { q_strncasecmp(prefix, name, prelen) } != 0 {
            continue;
        }
        // An empty prefix always prints, even with an output array.
        if prelen == 0 || buf.is_null() {
            // SAFETY: %s consumes a live name without retaining it.
            unsafe { CON_Printf(PRINT_NORMAL, c" %s\n".as_ptr(), name) };
        } else if pos + count < MAX_MATCHES {
            // SAFETY: The checked index is within the caller's array.
            unsafe { *buf.add((pos + count) as usize) = name };
            count += 1;
        } else {
            break;
        }
    }
    count
}

/// `ListCommands` -- compiled only where the target has the client-only list
/// surface; unreachable elsewhere, exactly as the C's symbols are.
///
/// # Safety
/// Engine thread only. Supply a null or terminated prefix, nonnegative pos
/// and a null or writable MAX_MATCHES pointer array separate from the names.
#[no_mangle]
pub unsafe extern "C" fn ListCommands(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: Hunk names are permanent. Forward the caller's array bounds.
    let entries = unsafe { commands() };
    unsafe { list_names(entries.map(|(name, _)| name), prefix, buf, pos) }
}

/// `Cmd_List_f`
///
/// # Safety
/// Engine-thread command callback; the filter must stay live during output.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_List_f() {
    // SAFETY: A missing token resolves to the empty prefix. Null output
    // requests printing rather than collection.
    let prefix = unsafe { Cmd_Argv(1) };
    unsafe { ListCommands(prefix, core::ptr::null_mut(), 0) };
}

/// `ListCvars`
///
/// # Safety
/// As for ListCommands. Cvars must remain registered while walking or
/// using the returned pointers.
#[no_mangle]
pub unsafe extern "C" fn ListCvars(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: The caller keeps the list live and supplies the output bounds.
    let entries = unsafe { cvars() };
    unsafe { list_names(entries.map(|(name, _)| name), prefix, buf, pos) }
}

/// `Cmd_ListCvar_f`
///
/// # Safety
/// Engine-thread callback. Printing must not invalidate the filter or cvars.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_ListCvar_f() {
    // SAFETY: The callback has current tokens.
    if unsafe { Cmd_Argc() } > 1 {
        let filter = unsafe { Cmd_Argv(1) };
        let mut count: c_int = 0;
        // SAFETY: Filter, names and values stay terminated throughout
        // the walk. Each print consumes the two strings immediately.
        for (name, value) in unsafe { cvars() } {
            if !unsafe { strstr(name, filter) }.is_null() {
                unsafe { CON_Printf(PRINT_NORMAL, c" %s : %s\n".as_ptr(), name, value) };
                count += 1;
            }
        }
        // SAFETY: %d receives c_int and %s the live filter token.
        unsafe { CON_Printf(PRINT_NORMAL, c"%d cvar(s) matching \"%s\"\n".as_ptr(), count, filter) };
    } else {
        // SAFETY: A null prefix and output list all cvars to the console.
        unsafe { ListCvars(core::ptr::null(), core::ptr::null_mut(), 0) };
    }
}

/// `ListAlias`
///
/// # Safety
/// As for ListCommands. Aliases must remain linked while walking or
/// using the returned pointers.
#[no_mangle]
pub unsafe extern "C" fn ListAlias(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: The caller keeps the list live and supplies the output bounds.
    let entries = unsafe { aliases() };
    unsafe { list_names(entries.map(|(name, _)| name), prefix, buf, pos) }
}

/// `Cmd_ListAlias_f`
///
/// # Safety
/// Engine-thread callback. Printing must not invalidate aliases or tokens.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_ListAlias_f() {
    // SAFETY: A missing token resolves to the empty prefix. Null output
    // requests printing rather than collection.
    let prefix = unsafe { Cmd_Argv(1) };
    unsafe { ListAlias(prefix, core::ptr::null_mut(), 0) };
}

/// `Cmd_WriteCommands_f` -- dumps the three lists to commands.txt.
///
/// # Safety
/// Engine-thread callback with the filesystem and registries initialized.
/// Keep entries live throughout the synchronous write.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_WriteCommands_f() {
    // SAFETY: Consume the filesystem's scratch path immediately, before
    // another path lookup, using a terminated static mode.
    let fh = unsafe {
        fopen(
            FS_MakePath(MAKEPATH_USERDIR, core::ptr::null_mut(), c"commands.txt".as_ptr()),
            c"w".as_ptr(),
        )
    };
    if fh.is_null() {
        return;
    }

    // SAFETY: A successful open owns the stream until fclose. Each %s
    // corresponds to one live registry string; stdio retains no pointers.
    unsafe { fprintf(fh, c"\n\nConsole Commands:\n".as_ptr()) };
    for (name, _) in unsafe { commands() } {
        unsafe { fprintf(fh, c"   %s\n".as_ptr(), name) };
    }

    // SAFETY: The zone owns both the alias name and its terminated value.
    unsafe { fprintf(fh, c"\n\nAlias Commands:\n".as_ptr()) };
    for (name, value) in unsafe { aliases() } {
        unsafe { fprintf(fh, c"   %s :\n\t%s\n".as_ptr(), name, value) };
    }

    // SAFETY: The cvar list remains registered while writing its names.
    unsafe { fprintf(fh, c"\n\nConsole Variables:\n".as_ptr()) };
    for (name, _) in unsafe { cvars() } {
        unsafe { fprintf(fh, c"   %s\n".as_ptr(), name) };
    }

    // SAFETY: This is the only close of the successfully opened stream.
    unsafe { fclose(fh) };
}

//============================================================================
// apropos / find, and the initialisation
//============================================================================

/// `Cmd_Apropos_f` -- one search across commands, aliases and cvars.
///
/// # Safety
/// Engine-thread callback. Printing must not mutate the registries or tokens.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_Apropos_f() {
    // SAFETY: Cmd_Argv supplies a terminated token or the empty string.
    let substr = unsafe { Cmd_Argv(1) };
    let mut count: c_int = 0;

    // SAFETY: A missing filter is empty; %s receives the live command name.
    if unsafe { *substr } == 0 {
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s <substring> : search commands, aliases and cvars\n".as_ptr(),
                Cmd_Argv(0),
            );
        }
        return;
    }

    // SAFETY: Both strstr inputs and the %s argument are live C strings.
    for (name, _) in unsafe { commands() } {
        if !unsafe { strstr(name, substr) }.is_null() {
            unsafe { CON_Printf(PRINT_NORMAL, c"  command %s\n".as_ptr(), name) };
            count += 1;
        }
    }

    // SAFETY: Alias names remain linked during comparison and output.
    for (name, _) in unsafe { aliases() } {
        if !unsafe { strstr(name, substr) }.is_null() {
            unsafe { CON_Printf(PRINT_NORMAL, c"  alias   %s\n".as_ptr(), name) };
            count += 1;
        }
    }

    // SAFETY: Cvar names and values stay live for comparison and printing.
    for (name, value) in unsafe { cvars() } {
        if !unsafe { strstr(name, substr) }.is_null() {
            unsafe { CON_Printf(PRINT_NORMAL, c"  cvar    %s \"%s\"\n".as_ptr(), name, value) };
            count += 1;
        }
    }

    // SAFETY: %d receives c_int and %s the original filter token.
    unsafe { CON_Printf(PRINT_NORMAL, c"%d match(es) for \"%s\"\n".as_ptr(), count, substr) };
}

/// `Cmd_Init` -- registers the console commands and the engine-defaults cvar.
///
/// # Safety
/// Run on the engine thread once during registration, before host initialization,
/// with the hunk, zone and command buffer ready.
#[no_mangle]
pub unsafe extern "C" fn Cmd_Init() {
    // SAFETY: All built-ins have static names and permanent C handlers.
    unsafe {
        Cmd_AddCommand(c"stuffcmds".as_ptr(), Some(Cmd_StuffCmds_f));
        Cmd_AddCommand(c"exec".as_ptr(), Some(Cmd_Exec_f));
        Cmd_AddCommand(c"echo".as_ptr(), Some(Cmd_Echo_f));
        Cmd_AddCommand(c"alias".as_ptr(), Some(Cmd_Alias_f));
        Cmd_AddCommand(c"unalias".as_ptr(), Some(Cmd_Unalias_f));
        Cmd_AddCommand(c"unaliasall".as_ptr(), Some(Cmd_Unaliasall_f));
        Cmd_AddCommand(c"wait".as_ptr(), Some(Cmd_Wait_f));
    }

    // The client-only four.  Registering them in h2ded or hwsv would give
    // those targets commands the C does not have, which Cmd_Exists makes
    // observable.
    if crate::CLIENT {
        // SAFETY: These static handlers require the client listing surface.
        unsafe {
            Cmd_AddCommand(c"commands".as_ptr(), Some(Cmd_WriteCommands_f));
            Cmd_AddCommand(c"cmdlist".as_ptr(), Some(Cmd_List_f));
            Cmd_AddCommand(c"cvarlist".as_ptr(), Some(Cmd_ListCvar_f));
            Cmd_AddCommand(c"aliaslist".as_ptr(), Some(Cmd_ListAlias_f));
        }
    }

    // Registered outside the SERVERONLY guard above: these need only the
    // command/cvar lists, which h2ded has.
    // SAFETY: Both static names use the same permanent callback.
    unsafe {
        Cmd_AddCommand(c"apropos".as_ptr(), Some(Cmd_Apropos_f));
        Cmd_AddCommand(c"find".as_ptr(), Some(Cmd_Apropos_f));
    }

    // SAFETY: The cvar is permanent and registered once, before Cvar_Init.
    unsafe {
        Cvar_RegisterVariable(&raw mut CFG_ENGINEDEFAULTS);
        Cvar_Init();
    }
}

/// `Cmd_Wait_f`
///
/// # Safety
/// Run only on the engine thread that drains the queue.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Cmd_Wait_f() {
    // SAFETY: The drain loop is the sole reader and clears this flag.
    unsafe { CMD_WAIT = 1 };
}
