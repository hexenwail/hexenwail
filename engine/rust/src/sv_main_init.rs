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
        if isDedicated == 0 {
            return;
        }
    }
    loop {
        let line = Sys_ConsoleInput();
        if line.is_null() {
            return;
        }
        Cbuf_AddText(line);
        Cbuf_AddText(c"\n".as_ptr());
    }
}

// -dedicated and -listen take an optional count. A missing count, another
// switch or a value below two all select the eight-player default.
#[cfg(feature = "engine_storage")]
unsafe fn multiplayer_clients(index: c_int) -> c_int {
    if index != 0 && index < (*host_parms).argc - 1 {
        let count = atoi(*(*host_parms).argv.add(index as usize + 1));
        if count >= 2 {
            return count;
        }
    }
    8
}

/// Client slots are allocated below the level hunk mark and survive map changes.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn Host_FindMaxClients() {
    use crate::server_client_h2::{svs, ServerClient, MAX_CLIENTS};
    let dedicated = COM_CheckParm(c"-dedicated".as_ptr());
    #[cfg(feature = "h2ded_target")]
    let count = multiplayer_clients(dedicated);
    #[cfg(not(feature = "h2ded_target"))]
    let count = {
        crate::client_static::cls.state = if dedicated != 0 { 0 } else { 1 }; // dedicated / disconnected
        let listen = COM_CheckParm(c"-listen".as_ptr());
        match (dedicated, listen) {
            (0, 0) => 1,
            (index, 0) | (0, index) => multiplayer_clients(index),
            _ => Sys_Error(c"Only one of -dedicated or -listen can be specified".as_ptr()),
        }
    };
    svs.maxclients = count.min(MAX_CLIENTS as c_int);
    svs.maxclientslimit = svs.maxclients.max(4);
    let bytes = svs.maxclientslimit as usize * core::mem::size_of::<ServerClient>();
    svs.clients = crate::zone::Hunk_AllocName(bytes as c_int, c"clients".as_ptr()).cast();

    #[cfg(feature = "h2ded_target")]
    crate::cvar::Cvar_Set(c"deathmatch".as_ptr(), c"1".as_ptr());
    #[cfg(not(feature = "h2ded_target"))]
    crate::cvar::Cvar_SetQuick(
        &raw mut settings::deathmatch,
        if svs.maxclients > 1 { c"1" } else { c"0" }.as_ptr(),
    );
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
unsafe extern "C" fn max_edicts_f(_var: *mut CvarC) {
    if sv.active != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"max_edicts will not take effect until the next map load.\n".as_ptr(),
        );
    }
}

/// `SV_Protocol_f`: `sv_protocol` prints the protocol and its name;
/// `sv_protocol N` sets it, for the next map, when SV_ProtocolName knows N.
unsafe extern "C" fn sv_protocol_f() {
    let normal = PRINT_NORMAL;
    let protocol = &raw mut sv_protocol;

    match Cmd_Argc() {
        1 => {
            CON_Printf(
                normal,
                c"\"sv_protocol\" is \"%i\" (%s)\n".as_ptr(),
                *protocol,
                SV_ProtocolName(*protocol),
            );
        }
        2 => {
            let i = atoi(Cmd_Argv(1));
            if SV_ProtocolName(i).is_null() {
                CON_Printf(
                    normal,
                    c"sv_protocol must be %i, %i, %i, %i or %i\n".as_ptr(),
                    PROTOCOL_RAVEN_111,
                    PROTOCOL_RAVEN_112,
                    PROTOCOL_UQE_113,
                    PROTOCOL_UH2_114,
                    PROTOCOL_HEXENWAIL_1,
                );
                return;
            }
            // The signon buffers were already built with a fixed angle
            // width. Never change that width under connected clients.
            if is_js19(i) != is_js19(*protocol) && sv.active != 0 {
                CON_Printf(normal, c"Stop the server before changing the protocol 19 dialect.\n".as_ptr());
                return;
            }
            *protocol = i;
            sv_protocol_userset = TRUE;
            CON_Printf(normal, c"sv_protocol set to %i (%s)\n".as_ptr(), i, SV_ProtocolName(i));
            if sv.active != 0 {
                CON_Printf(
                    normal,
                    c"changes will not take effect until the next map load.\n".as_ptr(),
                );
            }
        }
        _ => {
            CON_Printf(PRINT_SAFE, c"usage: sv_protocol <protocol>\n".as_ptr());
        }
    }
}

/// Write only the name and its NUL; the remaining bytes must stay untouched.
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
#[no_mangle]
pub unsafe extern "C" fn SV_Init() {
    #[cfg(feature = "engine_storage")]
    {
        use crate::server_client_h2::{Server, ServerClient, ServerStatic};
        use core::mem::{offset_of, size_of};
        extern "C" {
            static SvMain_ServerLayout: [usize; 5];
        }
        if SvMain_ServerLayout != [
            size_of::<Server>(), size_of::<ServerStatic>(), size_of::<ServerClient>(),
            offset_of!(Server, map.datagram), offset_of!(Server, map.signon),
        ] {
            Sys_Error(c"Hexen II server storage layout mismatch".as_ptr());
        }
    }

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
    // CVAR_ROM: Cvar_SetValueROM is the only way to stamp the real value.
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

    SV_UserInit();

    Cmd_AddCommand(c"sv_edicts".as_ptr(), Some(sv_edicts_f));
    Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));

    for i in 0..map::MAX_MODELS {
        write_localmodel(&mut localmodels[i], i);
    }

    // initialize King of Hill to world
    crate::sv_settings_h2::sv_kingofhill = 0;

    let protocol = &raw mut sv_protocol;
    let i = COM_CheckParm(c"-protocol".as_ptr());
    if i != 0 && i < (*host_parms).argc.wrapping_sub(1) {
        *protocol = atoi(*(*host_parms).argv.add(i as usize + 1));
        sv_protocol_userset = TRUE;
    }
    let p = SV_ProtocolName(*protocol);
    if p.is_null() {
        // Fatal at startup, unlike the console verb: coming up on another
        // wire format would hand every client the wrong answer.
        Sys_Error(
            c"Bad protocol version request %i. Accepted values: %i, %i, %i, %i, %i.".as_ptr(),
            *protocol,
            PROTOCOL_RAVEN_111,
            PROTOCOL_RAVEN_112,
            PROTOCOL_UQE_113,
            PROTOCOL_UH2_114,
            PROTOCOL_HEXENWAIL_1,
        );
    }
    // The standalone replay exercises h2ded; -dedicated on a graphical
    // build still has the client's console.
    if cfg!(all(feature = "engine_storage", not(feature = "h2ded_target"))) {
        CON_Printf(
            PRINT_DIAG_SYS,
            c"Server protocol: %i (%s)\n".as_ptr(),
            *protocol,
            p,
        );
    } else {
        CON_Printf(
            PRINT_TERMONLY,
            c"Server using protocol %i (%s)\n".as_ptr(),
            *protocol,
            p,
        );
    }
}

/// `pr_functions[func].s_name`.
#[inline(always)]
unsafe fn function_name(func: c_int) -> c_int {
    (*pr_functions.offset(func as isize)).name
}

/// `SV_Edicts`: write `name`, in the user directory, as a table of every
/// edict past the world: number, nextthink, classname, model, and the names
/// of its think, touch and use functions.
#[no_mangle]
pub unsafe extern "C" fn SV_Edicts(name: *const c_char) {
    let fh = Sys_fopen(FS_MakePath(MAKEPATH_USERDIR, core::ptr::null_mut(), name), c"w".as_ptr());
    if fh.is_null() {
        CON_Printf(PRINT_NORMAL, c"Could not open %s\n".as_ptr(), name);
        return;
    }

    fprintf(fh, c"Number of Edicts: %d\n".as_ptr(), sv.map.num_edicts);
    fprintf(fh, c"Server Time: %f\n".as_ptr(), sv.time);
    fprintf(fh, c"\n".as_ptr());
    fprintf(fh, c"Num.     Time Class Name                     Model                          Think                                    Touch                                    Use\n".as_ptr());
    fprintf(fh, c"---- -------- ------------------------------ ------------------------------ ---------------------------------------- ---------------------------------------- ----------------------------------------\n".as_ptr());

    let mut i: c_int = 1;
    while i < sv.map.num_edicts {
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
        i += 1;
    }
    fclose(fh);
}

/// `Sv_Edicts_f`: `sv_edicts [file]`, edicts.txt by default; only with a
/// map up.
unsafe extern "C" fn sv_edicts_f() {
    if sv.active == 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"This command can only be executed on a server running a map\n".as_ptr(),
        );
        return;
    }

    let name = if Cmd_Argc() < 2 {
        c"edicts.txt".as_ptr()
    } else {
        Cmd_Argv(1)
    };

    SV_Edicts(name);
}
