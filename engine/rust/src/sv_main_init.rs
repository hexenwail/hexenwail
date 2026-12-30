// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the server's init and console commands of
// engine/hexen2/sv_main.c: SV_Init, the sv_protocol verb (SV_Protocol_f), the
// max_edicts callback (Max_Edicts_f), SV_Edicts and the sv_edicts verb
// (Sv_Edicts_f).  #469 slice F, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_Init registers the server's cvars and its two verbs, fills localmodels
// with the inline model names "*0".."*2047", resets the king of the hill and
// takes -protocol from the command line, refusing (Sys_Error) a protocol
// SV_ProtocolName does not know.  sv_protocol prints, or sets for the next
// map, the wire protocol; sv_edicts writes a table of the live edicts to a
// file in the user directory (SV_Edicts, which pr_edict.c also calls).  The
// C originals moved verbatim into engine/rust/sv_main/tests/sv_main_init_h2.c.
//
// Hexen II only, like the other sv_main_* slices.  HexenWorld's server has its
// own SV_Init (hexenworld/server/sv_main.c's, sv_main_hw.rs's since #469
// slice I2) and none of the rest. Register each live console node directly;
// only the live host supplies the server layout for the startup check.
//
// Max_Edicts_f, SV_Protocol_f and Sv_Edicts_f were static in the C and are
// private here: the engine reaches them only through the pointers SV_Init
// registers, and the differential harness calls them the same way.
//
// C SEMANTICS KEPT
//
//   * Every callee is the engine's own function -- Cvar_RegisterVariable,
//     Cvar_SetCallback, Cvar_SetValueROM, SV_UserInit, Cmd_AddCommand,
//     Cmd_Argc/Argv, COM_CheckParm, SV_ProtocolName, CON_Printf, Sys_Error,
//     Sys_fopen, FS_MakePath, EDICT_NUM, PR_GetString -- or the C
//     library's (atoi, fprintf, fclose), called in the C's order with the
//     C's arguments.
//     Con_Printf, Con_SafePrintf and Sys_Printf are printsys.h macros over
//     CON_Printf, so the port calls CON_Printf with their flags.
//   * SV_Edicts formats with the C library's own fprintf on the FILE *
//     Sys_fopen returned, so "%f", "%8.2f" and "%-30s" print exactly as the
//     C's did (calling a C variadic is stable Rust; only defining one is
//     not).  cvar.rs and sv_main_inv.rs write the engine's files the same way.
//     The float nextthink goes through as a double, the C's default argument
//     promotion.
//   * The C evaluates the five PR_GetString arguments of one fprintf in an
//     unspecified order (GCC: right to left); the port's is left to right.
//     PR_GetString only maps an index to a pointer, so the order is not
//     observable.
//   * EDICT_NUM is pr_edict.c's function, not arithmetic: it Host_Errors
//     past sv_max_edicts, and SV_Edicts then leaves its file open with
//     whatever stdio had flushed, as the C did.
//   * sv_protocol takes its number with atoi, so "19abc" is 19 and "abc" is 0
//     (which SV_ProtocolName refuses); argc 0 and argc 3+ print the usage.
//   * The (float) of HW_VERSION_NUM is Rust's `as f32`, the same
//     round-to-nearest conversion; the value is exact in any case.
//   * -protocol is honoured only when a word follows it (i < com_argc - 1),
//     the first occurrence wins (COM_CheckParm), and a bad value, or a bad
//     compiled-in default, stops the engine through Sys_Error.
//
// UNDEFINED BEHAVIOUR IN THE C, AND WHAT THE PORT DOES
//
//   * sprintf (localmodels[i], "*%i", i) overruns the 8-byte name for an i
//     of seven digits or more.  MAX_MODELS is 2048, so the C never does; the
//     port checks the slot capacity at compile time.
//   * pr_functions[e->v.think] (touch, use) with an index outside the progs'
//     functions reads out of bounds in the C.  The engine's progs loader and
//     QuakeC only store valid function numbers there; the port indexes the
//     same way and reads the same byte.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::server_client_h2::{localmodels, map};
use crate::server_client_h2::{PRINT_DIAG_SYS, PRINT_NORMAL, PRINT_SAFE, PRINT_TERMONLY};
use crate::server_client_h2::{
    PROTOCOL_HEXENWAIL_1, PROTOCOL_RAVEN_111, PROTOCOL_RAVEN_112, PROTOCOL_UH2_114, PROTOCOL_UQE_113,
};
use crate::server_client_h2::{is_js19, pr_functions, sv, sv_protocol, sv_protocol_userset};
use crate::sv_settings_h2 as settings;
use core::ffi::{c_char, c_int, c_uint, c_void};

#[cfg(feature = "engine_storage")]
use crate::host_rules::Host_Callback_Notify;
use crate::cvar::CvarC;

use crate::fs_bases::MAKEPATH_USERDIR;

/// Drain terminal input before the next tick. Both Hexen II platform
/// readers strip line endings, including in a graphical binary run with
/// -dedicated. Restore them so a burst of commands cannot become one.
///
/// # Safety
/// Run on the host thread with terminal input and the command buffer live.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_GetConsoleCommands() {
    use crate::cmd::Cbuf_AddText;
    #[cfg(feature = "sys_unix")]
    use crate::sys_unix::Sys_ConsoleInput;
    #[cfg(not(feature = "sys_unix"))]
    extern "C" { fn Sys_ConsoleInput() -> *const c_char; }
    #[cfg(not(feature = "h2ded_target"))]
    {
        extern "C" { static mut isDedicated: c_int; }
        // SAFETY: The host owns this mode flag throughout the tick.
        if unsafe { isDedicated } == 0 {
            return;
        }
    }
    loop {
        // SAFETY: Poll on the owning thread; consume before the next poll.
        let line = unsafe { Sys_ConsoleInput() };
        if line.is_null() {
            return;
        }
        // SAFETY: Both strings are terminated; the command buffer copies them.
        unsafe {
            Cbuf_AddText(line);
            Cbuf_AddText(c"\n".as_ptr());
        }
    }
}

/// # Safety
/// `i` must be a COM_CheckParm result for the live host argument vector.
unsafe fn option_value(i: c_int) -> Option<c_int> {
    if i == 0 {
        return None;
    }
    // SAFETY: A found switch implies initialized host parameters.
    let argc = unsafe { (*host_parms).argc };
    if i < argc.wrapping_sub(1) {
        // SAFETY: The word following the switch exists and is NUL-terminated.
        Some(unsafe { atoi(*(*host_parms).argv.add(i as usize + 1)) })
    } else {
        None
    }
}

// A missing count, another switch or a count below two selects eight players.
#[cfg(feature = "engine_storage")]
#[forbid(unsafe_code)]
fn multiplayer_clients(count: Option<c_int>) -> c_int {
    count.filter(|&n| n >= 2).unwrap_or(8)
}

/// Client slots are allocated below the level hunk mark and survive map changes.
///
/// # Safety
/// Call once during host initialization, with arguments, hunk and cvars live
/// and before publishing the client array.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn Host_FindMaxClients() {
    use crate::server_client_h2::{svs, ServerClient, MAX_CLIENTS};
    // SAFETY: Startup owns the argument vector; COM returns a switch index or zero.
    let dedicated = unsafe { COM_CheckParm(c"-dedicated".as_ptr()) };
    #[cfg(feature = "h2ded_target")]
    // SAFETY: The index is from this argument vector.
    let count = multiplayer_clients(unsafe { option_value(dedicated) });
    #[cfg(not(feature = "h2ded_target"))]
    let count = {
        // SAFETY: Only the initializing host accesses cls and the argument vector.
        let listen = unsafe {
            crate::client_static::cls.state = if dedicated != 0 { 0 } else { 1 };
            COM_CheckParm(c"-listen".as_ptr())
        };
        match (dedicated, listen) {
            (0, 0) => 1,
            // SAFETY: Both switch indices came from COM_CheckParm.
            (index, 0) | (0, index) => multiplayer_clients(unsafe { option_value(index) }),
            // SAFETY: Literal format, no arguments.
            _ => unsafe { Sys_Error(c"Only one of -dedicated or -listen can be specified".as_ptr()) },
        }
    };
    let count = count.min(MAX_CLIENTS as c_int);
    let limit = count.max(4);
    let bytes = limit as usize * core::mem::size_of::<ServerClient>();
    // SAFETY: The fixed client limit bounds the allocation, which the hunk
    // aligns for ServerClient and retains across map changes.
    unsafe {
        svs.maxclients = count;
        svs.maxclientslimit = limit;
        svs.clients = crate::zone::Hunk_AllocName(bytes as c_int, c"clients".as_ptr()).cast();
    }

    // SAFETY: The live cvar registry consumes static names and values; the
    // graphical host has its own permanent deathmatch node.
    unsafe {
        #[cfg(feature = "h2ded_target")]
        crate::cvar::Cvar_Set(c"deathmatch".as_ptr(), c"1".as_ptr());
        #[cfg(not(feature = "h2ded_target"))]
        crate::cvar::Cvar_SetQuick(
            &raw mut settings::deathmatch,
            if svs.maxclients > 1 { c"1" } else { c"0" }.as_ptr(),
        );
    }
}

const HW_VERSION_NUM: c_int = include!(concat!(env!("OUT_DIR"), "/version_num.rs"));

/// The C library's `FILE`, opaque, spelled as cmd.rs and sv_main_inv.rs
/// spell it so the crate's declarations of the same functions agree.
type CFile = c_void;

/// `qboolean`'s true.
const TRUE: c_int = 1;

#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_AddCommand(cmd_name: *const c_char, function: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> c_int;
    fn Cmd_Argv(arg: c_int) -> *const c_char;
}
#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_RegisterVariable, Cvar_SetCallback, Cvar_SetValueROM};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_RegisterVariable(variable: *mut CvarC);
    fn Cvar_SetCallback(var: *mut CvarC, func: Option<unsafe extern "C" fn(*mut CvarC)>);
    fn Cvar_SetValueROM(var_name: *const c_char, value: f32);
}
#[cfg(feature = "quakefs")]
use crate::quakefs::FS_MakePath;
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_MakePath(base: c_int, error: *mut c_int, path: *const c_char) -> *mut c_char;
}
#[cfg(feature = "sv_input_h2")]
use crate::sv_input_h2::SV_UserInit;
#[cfg(not(feature = "sv_input_h2"))]
extern "C" {
    fn SV_UserInit();
}
#[cfg(feature = "sv_main_connect")]
use crate::sv_main_connect::SV_ProtocolName;
#[cfg(not(feature = "sv_main_connect"))]
extern "C" {
    fn SV_ProtocolName(protocol: c_int) -> *const c_char;
}

extern "C" {
    static mut host_parms: *mut crate::net_loop_h2::QuakeParmsC;
    static mut sv_maxvelocity: CvarC;
    static mut sv_gravity: CvarC;
    static mut sv_friction: CvarC;
    static mut sv_edgefriction: CvarC;
    static mut sv_stopspeed: CvarC;
    static mut sv_maxspeed: CvarC;
    static mut sv_accelerate: CvarC;
    static mut sv_altnoclip: CvarC;
    static mut sv_idealpitchscale: CvarC;
    static mut sv_idealrollscale: CvarC;
    static mut sv_aim: CvarC;
    static mut sv_nostep: CvarC;
    static mut sv_walkpitch: CvarC;
    static mut sv_gameplayfix_elevators: CvarC;
    static mut sv_freezenonclients: CvarC;
    static mut sv_gameplayfix_random: CvarC;
    static mut pr_checkextension: CvarC;
    static mut sv_flypitch: CvarC;
    static mut sv_debugmovestep: CvarC;

    #[cfg(not(feature = "engine_storage"))]
    fn Host_Callback_Notify(var: *mut CvarC);
    fn SV_DebugMoveStep_Changed(var: *mut CvarC);
    fn COM_CheckParm(parm: *const c_char) -> c_int;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut CFile;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn EDICT_NUM(n: c_int) -> *mut u8;

    fn atoi(s: *const c_char) -> c_int;
    fn fprintf(stream: *mut CFile, format: *const c_char, ...) -> c_int;
    fn fclose(stream: *mut c_void) -> c_int;

}

/// `Max_Edicts_f`: the max_edicts callback.  sv.edicts is sized at map load,
/// so a change made with a map up waits for the next one, and says so.
///
/// # Safety
/// Called by the host's cvar registry with server and console state live.
unsafe extern "C" fn max_edicts_f(_var: *mut CvarC) {
    // SAFETY: The registry dispatches on the server thread.
    if unsafe { sv.active } != 0 {
        // SAFETY: Literal format without substitutions.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"max_edicts will not take effect until the next map load.\n".as_ptr(),
            );
        }
    }
}

#[forbid(unsafe_code)]
mod protocol {
    use core::ffi::c_int;

    pub(super) enum Command {
        Show,
        Set(c_int),
        Usage,
    }

    pub(super) fn command(argc: c_int, value: impl FnOnce() -> c_int) -> Command {
        match argc {
            1 => Command::Show,
            2 => Command::Set(value()),
            _ => Command::Usage,
        }
    }

    // A live map's signon buffers already commit to a fixed angle width.
    pub(super) fn incompatible(new_js: bool, current_js: bool, active: c_int) -> bool {
        new_js != current_js && active != 0
    }
}

/// `SV_Protocol_f`: `sv_protocol` prints the protocol and its name;
/// `sv_protocol N` sets it, for the next map, when SV_ProtocolName knows N.
///
/// # Safety
/// The command dispatcher owns argv and serializes protocol and map changes.
unsafe extern "C" fn sv_protocol_f() {
    use protocol::Command;
    // SAFETY: The dispatcher keeps the arguments live; argv[1] is requested
    // only with two words. Keep libc's numeric-prefix conversion.
    let command = unsafe { protocol::command(Cmd_Argc(), || atoi(Cmd_Argv(1))) };
    match command {
        Command::Show => {
            // SAFETY: The configured protocol and its static name are live
            // on the dispatch thread and match the format arguments.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL,
                    c"\"sv_protocol\" is \"%i\" (%s)\n".as_ptr(),
                    sv_protocol,
                    SV_ProtocolName(sv_protocol),
                );
            }
        }
        Command::Set(i) => {
            // SAFETY: Lookup reads the host's current dialect and returns a
            // static name or null, including for unrecognized numbers.
            if unsafe { SV_ProtocolName(i) }.is_null() {
                // SAFETY: Five promoted integer arguments for five %i fields.
                unsafe {
                    CON_Printf(
                        PRINT_NORMAL,
                        c"sv_protocol must be %i, %i, %i, %i or %i\n".as_ptr(),
                        PROTOCOL_RAVEN_111,
                        PROTOCOL_RAVEN_112,
                        PROTOCOL_UQE_113,
                        PROTOCOL_UH2_114,
                        PROTOCOL_HEXENWAIL_1,
                    );
                }
                return;
            }
            // SAFETY: Protocol and map flags are host-thread state.
            let blocked = unsafe { protocol::incompatible(is_js19(i), is_js19(sv_protocol), sv.active) };
            if blocked {
                // SAFETY: Literal format without arguments.
                unsafe { CON_Printf(PRINT_NORMAL, c"Stop the server before changing the protocol 19 dialect.\n".as_ptr()) };
                return;
            }
            // SAFETY: Publish both flags before printing the validated name.
            // No reference to host state survives console dispatch.
            unsafe {
                sv_protocol = i;
                sv_protocol_userset = TRUE;
                CON_Printf(PRINT_NORMAL, c"sv_protocol set to %i (%s)\n".as_ptr(), i, SV_ProtocolName(i));
            }
            // SAFETY: Re-read after the console call on the same thread.
            if unsafe { sv.active } != 0 {
                // SAFETY: Literal format without arguments.
                unsafe { CON_Printf(PRINT_NORMAL, c"changes will not take effect until the next map load.\n".as_ptr()) };
            }
        }
        Command::Usage => {
            // SAFETY: Literal format without arguments.
            unsafe { CON_Printf(PRINT_SAFE, c"usage: sv_protocol <protocol>\n".as_ptr()) };
        }
    }
}

/// Write only the name and its NUL; the remaining bytes must stay untouched.
#[forbid(unsafe_code)]
fn write_localmodel(dst: &mut map::LocalModel, mut n: usize) {
    const DIGITS: usize = (map::MAX_MODELS - 1).ilog10() as usize + 1;
    const _: () = assert!(DIGITS + 2 <= core::mem::size_of::<map::LocalModel>());
    let mut digits = [0u8; DIGITS];
    let mut len = 0;
    loop {
        digits[len] = b'0' + (n % 10) as u8;
        len += 1;
        n /= 10;
        if n == 0 {
            break;
        }
    }
    dst[0] = b'*' as c_char;
    for k in 0..len {
        dst[1 + k] = digits[len - 1 - k] as c_char;
    }
    dst[1 + len] = 0;
}

/// `SV_Init`: register the server cvars and verbs, name the inline models,
/// and settle the protocol from -protocol or the default.
///
/// # Safety
/// Run once on the initializing host thread. The command and cvar registries,
/// startup arguments and target-specific server storage must be live.
#[no_mangle]
pub unsafe extern "C" fn SV_Init() {
    #[cfg(feature = "engine_storage")]
    {
        use crate::server_client_h2::{Server, ServerClient, ServerStatic};
        use core::mem::{offset_of, size_of};
        extern "C" {
            static SvMain_ServerLayout: [usize; 5];
        }
        // SAFETY: The host provides a constant five-word layout descriptor.
        if unsafe { SvMain_ServerLayout } != [
            size_of::<Server>(), size_of::<ServerStatic>(), size_of::<ServerClient>(),
            offset_of!(Server, map.datagram), offset_of!(Server, map.signon),
        ] {
            // SAFETY: Literal format without arguments.
            unsafe { Sys_Error(c"Hexen II server storage layout mismatch".as_ptr()) };
        }
    }

    // SAFETY: Each node has static storage, is registered once, and remains
    // live for its callback. Pass raw addresses, never borrows, to the registry.
    unsafe {
        Cvar_RegisterVariable(&raw mut sv_maxvelocity);
        Cvar_RegisterVariable(&raw mut sv_gravity);
        Cvar_RegisterVariable(&raw mut sv_friction);
        Cvar_SetCallback(&raw mut sv_gravity, Some(Host_Callback_Notify));
        Cvar_SetCallback(&raw mut sv_friction, Some(Host_Callback_Notify));
        Cvar_RegisterVariable(&raw mut sv_edgefriction);
        Cvar_RegisterVariable(&raw mut sv_stopspeed);
        Cvar_RegisterVariable(&raw mut sv_maxspeed);
        Cvar_SetCallback(&raw mut sv_maxspeed, Some(Host_Callback_Notify));
        Cvar_RegisterVariable(&raw mut sv_accelerate);
        Cvar_RegisterVariable(&raw mut sv_altnoclip);
        Cvar_RegisterVariable(&raw mut sv_idealpitchscale);
        Cvar_RegisterVariable(&raw mut sv_idealrollscale);
        Cvar_RegisterVariable(&raw mut sv_aim);
        Cvar_RegisterVariable(&raw mut sv_nostep);
        Cvar_RegisterVariable(&raw mut sv_walkpitch);
        Cvar_RegisterVariable(&raw mut sv_gameplayfix_elevators);
        Cvar_RegisterVariable(&raw mut sv_freezenonclients);
        Cvar_RegisterVariable(&raw mut settings::max_edicts);
        Cvar_RegisterVariable(&raw mut settings::sv_maxdatagram);
        Cvar_SetCallback(&raw mut settings::max_edicts, Some(max_edicts_f));
        Cvar_RegisterVariable(&raw mut settings::sv_cheats);
        Cvar_RegisterVariable(&raw mut sv_gameplayfix_random);
        Cvar_RegisterVariable(&raw mut pr_checkextension);
        Cvar_RegisterVariable(&raw mut settings::hexenwail_version);
        // CVAR_ROM: only this setter can stamp the real version.
        Cvar_SetValueROM(c"hexenwail".as_ptr(), HW_VERSION_NUM as f32);
        Cvar_RegisterVariable(&raw mut sv_flypitch);
        Cvar_RegisterVariable(&raw mut sv_debugmovestep);
        Cvar_SetCallback(&raw mut sv_debugmovestep, Some(SV_DebugMoveStep_Changed));
        Cvar_RegisterVariable(&raw mut settings::sv_sound_distance);
        Cvar_RegisterVariable(&raw mut settings::sv_update_player);
        Cvar_RegisterVariable(&raw mut settings::sv_update_monsters);
        Cvar_RegisterVariable(&raw mut settings::sv_update_missiles);
        Cvar_RegisterVariable(&raw mut settings::sv_update_misc);
        Cvar_RegisterVariable(&raw mut settings::sv_netsort);
        Cvar_RegisterVariable(&raw mut settings::sv_ce_scale);
        Cvar_RegisterVariable(&raw mut settings::sv_ce_max_size);
    }

    // SAFETY: Input and the server verbs register on this same host thread;
    // each name and callback outlives the command registry.
    unsafe {
        SV_UserInit();
        Cmd_AddCommand(c"sv_edicts".as_ptr(), Some(sv_edicts_f));
        Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));
    }

    for i in 0..map::MAX_MODELS {
        // SAFETY: Startup owns this slot; formatting makes no host calls.
        write_localmodel(unsafe { &mut localmodels[i] }, i);
    }

    // initialize King of Hill to world
    // SAFETY: Startup owns map state and the argument vector. COM's index
    // is consumed before control leaves the startup argument parser.
    let requested = unsafe {
        crate::sv_settings_h2::sv_kingofhill = 0;
        option_value(COM_CheckParm(c"-protocol".as_ptr()))
    };
    if let Some(value) = requested {
        // SAFETY: Publish the explicit choice before querying its name.
        unsafe {
            sv_protocol = value;
            sv_protocol_userset = TRUE;
        }
    }
    // SAFETY: Read the initialized protocol and dialect on the host thread.
    let p = unsafe { SV_ProtocolName(sv_protocol) };
    if p.is_null() {
        // Fatal at startup, unlike the console verb: coming up on another
        // wire format would hand every client the wrong answer.
        // SAFETY: The six integer arguments match the fatal diagnostic.
        unsafe {
            Sys_Error(
                c"Bad protocol version request %i. Accepted values: %i, %i, %i, %i, %i.".as_ptr(),
                sv_protocol,
                PROTOCOL_RAVEN_111,
                PROTOCOL_RAVEN_112,
                PROTOCOL_UQE_113,
                PROTOCOL_UH2_114,
                PROTOCOL_HEXENWAIL_1,
            );
        }
    }
    // The standalone replay exercises h2ded; -dedicated on a graphical
    // build still has the client's console.
    let (flags, format) = if cfg!(all(feature = "engine_storage", not(feature = "h2ded_target"))) {
        (PRINT_DIAG_SYS, c"Server protocol: %i (%s)\n")
    } else {
        (PRINT_TERMONLY, c"Server using protocol %i (%s)\n")
    };
    // SAFETY: Both formats consume a protocol number and the checked static name.
    unsafe { CON_Printf(flags, format.as_ptr(), sv_protocol, p) };
}

/// `pr_functions[func].s_name`.
///
/// # Safety
/// `func` must index the loaded VM function table.
#[inline(always)]
unsafe fn function_name(func: c_int) -> c_int {
    // SAFETY: The loader and VM supply function indices into pr_functions.
    unsafe { (*pr_functions.offset(func as isize)).name }
}

/// `SV_Edicts`: write `name`, in the user directory, as a table of every
/// edict past the world: number, nextthink, classname, model, and the names
/// of its think, touch and use functions.
///
/// # Safety
/// `name` must be a live C string. Run on the host thread with the filesystem,
/// map and VM loaded and valid string/function indices in the edicts.
#[no_mangle]
pub unsafe extern "C" fn SV_Edicts(name: *const c_char) {
    // SAFETY: Consume the filesystem's temporary path immediately.
    let fh = unsafe {
        Sys_fopen(FS_MakePath(MAKEPATH_USERDIR, core::ptr::null_mut(), name), c"w".as_ptr())
    };
    if fh.is_null() {
        // SAFETY: The caller keeps the name live through the diagnostic.
        unsafe { CON_Printf(PRINT_NORMAL, c"Could not open %s\n".as_ptr(), name) };
        return;
    }

    // SAFETY: The open stream belongs to this call. Count and time have the
    // exact promoted int and double types required by the header.
    unsafe {
        fprintf(fh, c"Number of Edicts: %d\n".as_ptr(), sv.map.num_edicts);
        fprintf(fh, c"Server Time: %f\n".as_ptr(), sv.time);
        fprintf(fh, c"\n".as_ptr());
        fprintf(fh, c"Num.     Time Class Name                     Model                          Think                                    Touch                                    Use\n".as_ptr());
        fprintf(fh, c"---- -------- ------------------------------ ------------------------------ ---------------------------------------- ---------------------------------------- ----------------------------------------\n".as_ptr());
    }

    let mut i: c_int = 1;
    // SAFETY: The host retains the map throughout this command.
    while i < unsafe { sv.map.num_edicts } {
        // SAFETY: EDICT_NUM resolves the checked index using the VM stride.
        // The string lookups consume loaded indices and return live C strings;
        // nextthink is promoted to double for fprintf.
        unsafe {
            let v = &raw const (*EDICT_NUM(i).cast::<crate::edict_h2::Edict>()).v;
            fprintf(
                fh,
                c"%3d. %8.2f %-30s %-30s %-40s %-40s %-40s\n".as_ptr(),
                i,
                (*v).nextthink as f64,
                PR_GetString((*v).classname),
                PR_GetString((*v).model),
                PR_GetString(function_name((*v).think)),
                PR_GetString(function_name((*v).touch)),
                PR_GetString(function_name((*v).r#use)),
            );
        }
        i += 1;
    }
    // SAFETY: Close the owned stream once, after the final write.
    unsafe { fclose(fh) };
}

/// `Sv_Edicts_f`: `sv_edicts [file]`, edicts.txt by default; only with a
/// map up.
///
/// # Safety
/// Dispatch on the host thread with the command arguments and map state live.
unsafe extern "C" fn sv_edicts_f() {
    // SAFETY: Dispatch is serialized with map changes.
    if unsafe { sv.active } == 0 {
        // SAFETY: Literal format without arguments.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"This command can only be executed on a server running a map\n".as_ptr(),
            );
        }
        return;
    }

    // SAFETY: Read the current command's argument count.
    let name = if unsafe { Cmd_Argc() } < 2 {
        c"edicts.txt".as_ptr()
    } else {
        // SAFETY: The command has a filename argument.
        unsafe { Cmd_Argv(1) }
    };

    // SAFETY: The active map and selected string live through this command.
    unsafe { SV_Edicts(name) };
}
