// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the server's init and console commands of
// engine/hexen2/sv_main.c: SV_Init, the sv_protocol verb (SV_Protocol_f), the
// max_edicts callback (Max_Edicts_f), SV_Edicts and the sv_edicts verb
// (Sv_Edicts_f).  #469 slice F, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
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
// slice I2) and none of the rest.  The
// constants, layouts and globals come through engine/rust/sv_main_target.c,
// which also hands over every cvar by address: the cvars stay C objects
// (most are defined in sv_phys.c, sv_user.c, pr_cmds.c and sv_move.c, the rest
// in sv_main.c), and Cvar_RegisterVariable links the C's own nodes, as before.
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
//     port aborts before writing a name that would not fit.
//   * pr_functions[e->v.think] (touch, use) with an index outside the progs'
//     functions reads out of bounds in the C.  The engine's progs loader and
//     QuakeC only store valid function numbers there; the port indexes the
//     same way and reads the same byte.

use crate::server_client_h2::{is_js19, sv, sv_protocol, sv_protocol_userset};
use core::ffi::{c_char, c_int, c_uint, c_void};

use crate::cvar::CvarC;

/// sv_main_target.h's `sv_main_init_facts_t`.
#[repr(C)]
pub struct SvMainInitFacts {
    pub print_normal: c_int,
    pub print_safe: c_int,
    pub print_termonly: c_int,
    pub print_diag_sys: c_int,
    pub protocol_raven_111: c_int,
    pub protocol_raven_112: c_int,
    pub protocol_uqe_113: c_int,
    pub protocol_uh2_114: c_int,
    pub protocol_hexenwail_1: c_int,
    pub max_models: c_int,
    pub hw_version_num: c_int,
    pub fs_userdir: c_int,
    pub localmodel_size: usize,
    pub edict_v: usize,
    pub v_nextthink: usize,
    pub v_classname: usize,
    pub v_model: usize,
    pub v_think: usize,
    pub v_touch: usize,
    pub v_use: usize,
    pub function_size: usize,
    pub function_s_name: usize,
    pub sv_maxvelocity: *mut CvarC,
    pub sv_gravity: *mut CvarC,
    pub sv_friction: *mut CvarC,
    pub sv_edgefriction: *mut CvarC,
    pub sv_stopspeed: *mut CvarC,
    pub sv_maxspeed: *mut CvarC,
    pub sv_accelerate: *mut CvarC,
    pub sv_altnoclip: *mut CvarC,
    pub sv_idealpitchscale: *mut CvarC,
    pub sv_idealrollscale: *mut CvarC,
    pub sv_aim: *mut CvarC,
    pub sv_nostep: *mut CvarC,
    pub sv_walkpitch: *mut CvarC,
    pub sv_gameplayfix_elevators: *mut CvarC,
    pub sv_freezenonclients: *mut CvarC,
    pub max_edicts: *mut CvarC,
    pub sv_maxdatagram: *mut CvarC,
    pub sv_cheats: *mut CvarC,
    pub sv_gameplayfix_random: *mut CvarC,
    pub pr_checkextension: *mut CvarC,
    pub hexenwail_version: *mut CvarC,
    pub sv_flypitch: *mut CvarC,
    pub sv_debugmovestep: *mut CvarC,
    pub sv_sound_distance: *mut CvarC,
    pub sv_update_player: *mut CvarC,
    pub sv_update_monsters: *mut CvarC,
    pub sv_update_missiles: *mut CvarC,
    pub sv_update_misc: *mut CvarC,
    pub sv_netsort: *mut CvarC,
    pub sv_ce_scale: *mut CvarC,
    pub sv_ce_max_size: *mut CvarC,
    pub server_size: usize,
    pub server_static_size: usize,
    pub client_size: usize,
    pub server_datagram: usize,
    pub server_signon: usize,
}

// Layout accessors, for engine/rust/tests/abi_layout.c and the harness.
macro_rules! accessor {
    ($name:ident, $e:expr) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            $e
        }
    };
}
accessor!(SvMainInitFacts_sizeof, core::mem::size_of::<SvMainInitFacts>());
accessor!(
    SvMainInitFacts_offsetof_fs_userdir,
    core::mem::offset_of!(SvMainInitFacts, fs_userdir)
);
accessor!(
    SvMainInitFacts_offsetof_localmodel_size,
    core::mem::offset_of!(SvMainInitFacts, localmodel_size)
);
accessor!(
    SvMainInitFacts_offsetof_function_s_name,
    core::mem::offset_of!(SvMainInitFacts, function_s_name)
);
accessor!(
    SvMainInitFacts_offsetof_sv_maxvelocity,
    core::mem::offset_of!(SvMainInitFacts, sv_maxvelocity)
);
accessor!(
    SvMainInitFacts_offsetof_sv_ce_max_size,
    core::mem::offset_of!(SvMainInitFacts, sv_ce_max_size)
);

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
    static SvMainInit_TargetFacts: SvMainInitFacts;
    fn SvMainInit_Argc() -> c_int;
    fn SvMainInit_Argv() -> *const *const c_char;
    fn SvMainSpawn_LocalModels() -> *mut c_char;
    fn SvMainSpawn_Functions() -> *mut u8;
    fn SvMain_NumEdicts() -> c_int;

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

    fn abort() -> !;
}

#[inline(always)]
unsafe fn facts() -> &'static SvMainInitFacts {
    &*(&raw const SvMainInit_TargetFacts)
}

/// `Max_Edicts_f`: the max_edicts callback.  sv.edicts is sized at map load,
/// so a change made with a map up waits for the next one, and says so.
unsafe extern "C" fn max_edicts_f(_var: *mut CvarC) {
    if sv.active != 0 {
        CON_Printf(
            facts().print_normal as c_uint,
            c"max_edicts will not take effect until the next map load.\n".as_ptr(),
        );
    }
}

/// `SV_Protocol_f`: `sv_protocol` prints the protocol and its name;
/// `sv_protocol N` sets it, for the next map, when SV_ProtocolName knows N.
unsafe extern "C" fn sv_protocol_f() {
    let f = facts();
    let normal = f.print_normal as c_uint;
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
                    f.protocol_raven_111,
                    f.protocol_raven_112,
                    f.protocol_uqe_113,
                    f.protocol_uh2_114,
                    f.protocol_hexenwail_1,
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
            CON_Printf(f.print_safe as c_uint, c"usage: sv_protocol <protocol>\n".as_ptr());
        }
    }
}

/// Writes `"*<i>"` and its NUL to `dst`, as `sprintf (dst, "*%i", i)` with
/// 0 <= i; aborts where the name would not fit in `size` bytes (see the
/// header: the C would overrun localmodels[i]).
unsafe fn write_localmodel(dst: *mut c_char, size: usize, i: c_int) {
    let mut digits = [0u8; 10];
    let mut n = i as u32;
    let mut len = 0;
    loop {
        digits[len] = b'0' + (n % 10) as u8;
        len += 1;
        n /= 10;
        if n == 0 {
            break;
        }
    }
    if len + 2 > size {
        abort();
    }
    *dst = b'*' as c_char;
    for k in 0..len {
        *dst.add(1 + k) = digits[len - 1 - k] as c_char;
    }
    *dst.add(1 + len) = 0;
}

/// `SV_Init`: register the server cvars and verbs, name the inline models,
/// and settle the protocol from -protocol or the default.
#[no_mangle]
pub unsafe extern "C" fn SV_Init() {
    let f = facts();
    #[cfg(feature = "engine_storage")]
    {
        use crate::server_client_h2::{map, Server, ServerClient, ServerStatic};
        use core::mem::{offset_of, size_of};
        if f.server_size != size_of::<Server>()
            || f.server_static_size != size_of::<ServerStatic>()
            || f.client_size != size_of::<ServerClient>()
            || f.server_datagram != offset_of!(Server, map.datagram)
            || f.server_signon != offset_of!(Server, map.signon)
            || f.max_models as usize != map::MAX_MODELS
            || f.localmodel_size != 8
        {
            Sys_Error(c"Hexen II server storage layout mismatch".as_ptr());
        }
    }

    Cvar_RegisterVariable(f.sv_maxvelocity);
    Cvar_RegisterVariable(f.sv_gravity);
    Cvar_RegisterVariable(f.sv_friction);
    Cvar_SetCallback(f.sv_gravity, Some(Host_Callback_Notify));
    Cvar_SetCallback(f.sv_friction, Some(Host_Callback_Notify));
    Cvar_RegisterVariable(f.sv_edgefriction);
    Cvar_RegisterVariable(f.sv_stopspeed);
    Cvar_RegisterVariable(f.sv_maxspeed);
    Cvar_SetCallback(f.sv_maxspeed, Some(Host_Callback_Notify));
    Cvar_RegisterVariable(f.sv_accelerate);
    Cvar_RegisterVariable(f.sv_altnoclip);
    Cvar_RegisterVariable(f.sv_idealpitchscale);
    Cvar_RegisterVariable(f.sv_idealrollscale);
    Cvar_RegisterVariable(f.sv_aim);
    Cvar_RegisterVariable(f.sv_nostep);
    Cvar_RegisterVariable(f.sv_walkpitch);
    Cvar_RegisterVariable(f.sv_gameplayfix_elevators);
    Cvar_RegisterVariable(f.sv_freezenonclients);
    Cvar_RegisterVariable(f.max_edicts);
    Cvar_RegisterVariable(f.sv_maxdatagram);
    Cvar_SetCallback(f.max_edicts, Some(max_edicts_f));
    Cvar_RegisterVariable(f.sv_cheats);
    Cvar_RegisterVariable(f.sv_gameplayfix_random);
    Cvar_RegisterVariable(f.pr_checkextension);
    Cvar_RegisterVariable(f.hexenwail_version);
    // CVAR_ROM: Cvar_SetValueROM is the only way to stamp the real value.
    Cvar_SetValueROM(c"hexenwail".as_ptr(), f.hw_version_num as f32);
    Cvar_RegisterVariable(f.sv_flypitch);
    Cvar_RegisterVariable(f.sv_debugmovestep);
    Cvar_SetCallback(f.sv_debugmovestep, Some(SV_DebugMoveStep_Changed));
    Cvar_RegisterVariable(f.sv_sound_distance);
    Cvar_RegisterVariable(f.sv_update_player);
    Cvar_RegisterVariable(f.sv_update_monsters);
    Cvar_RegisterVariable(f.sv_update_missiles);
    Cvar_RegisterVariable(f.sv_update_misc);
    Cvar_RegisterVariable(f.sv_netsort);
    Cvar_RegisterVariable(f.sv_ce_scale);
    Cvar_RegisterVariable(f.sv_ce_max_size);

    SV_UserInit();

    Cmd_AddCommand(c"sv_edicts".as_ptr(), Some(sv_edicts_f));
    Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));

    let localmodels = SvMainSpawn_LocalModels();
    let mut i: c_int = 0;
    while i < f.max_models {
        write_localmodel(
            localmodels.add(i as usize * f.localmodel_size),
            f.localmodel_size,
            i,
        );
        i += 1;
    }

    // initialize King of Hill to world
    crate::sv_settings_h2::sv_kingofhill = 0;

    let protocol = &raw mut sv_protocol;
    let i = COM_CheckParm(c"-protocol".as_ptr());
    if i != 0 && i < SvMainInit_Argc().wrapping_sub(1) {
        *protocol = atoi(*SvMainInit_Argv().add(i as usize + 1));
        sv_protocol_userset = TRUE;
    }
    let p = SV_ProtocolName(*protocol);
    if p.is_null() {
        // Fatal at startup, unlike the console verb: coming up on another
        // wire format would hand every client the wrong answer.
        Sys_Error(
            c"Bad protocol version request %i. Accepted values: %i, %i, %i, %i, %i.".as_ptr(),
            *protocol,
            f.protocol_raven_111,
            f.protocol_raven_112,
            f.protocol_uqe_113,
            f.protocol_uh2_114,
            f.protocol_hexenwail_1,
        );
    }
    if f.print_diag_sys != 0 {
        CON_Printf(
            f.print_diag_sys as c_uint,
            c"Server protocol: %i (%s)\n".as_ptr(),
            *protocol,
            p,
        );
    } else {
        CON_Printf(
            f.print_termonly as c_uint,
            c"Server using protocol %i (%s)\n".as_ptr(),
            *protocol,
            p,
        );
    }
}

/// `pr_functions[func].s_name`.
#[inline(always)]
unsafe fn function_name(f: &SvMainInitFacts, func: c_int) -> c_int {
    let functions = SvMainSpawn_Functions();
    *(functions
        .offset(func as isize * f.function_size as isize)
        .add(f.function_s_name) as *const c_int)
}

/// `SV_Edicts`: write `name`, in the user directory, as a table of every
/// edict past the world: number, nextthink, classname, model, and the names
/// of its think, touch and use functions.
#[no_mangle]
pub unsafe extern "C" fn SV_Edicts(name: *const c_char) {
    let f = facts();

    let fh = Sys_fopen(FS_MakePath(f.fs_userdir, core::ptr::null_mut(), name), c"w".as_ptr());
    if fh.is_null() {
        CON_Printf(f.print_normal as c_uint, c"Could not open %s\n".as_ptr(), name);
        return;
    }

    fprintf(fh, c"Number of Edicts: %d\n".as_ptr(), SvMain_NumEdicts());
    fprintf(fh, c"Server Time: %f\n".as_ptr(), sv.time);
    fprintf(fh, c"\n".as_ptr());
    fprintf(fh, c"Num.     Time Class Name                     Model                          Think                                    Touch                                    Use\n".as_ptr());
    fprintf(fh, c"---- -------- ------------------------------ ------------------------------ ---------------------------------------- ---------------------------------------- ----------------------------------------\n".as_ptr());

    let mut i: c_int = 1;
    while i < SvMain_NumEdicts() {
        let v = EDICT_NUM(i).add(f.edict_v);
        let int_at = |off: usize| *(v.add(off) as *const c_int);
        fprintf(
            fh,
            c"%3d. %8.2f %-30s %-30s %-40s %-40s %-40s\n".as_ptr(),
            i,
            *(v.add(f.v_nextthink) as *const f32) as f64,
            PR_GetString(int_at(f.v_classname)),
            PR_GetString(int_at(f.v_model)),
            PR_GetString(function_name(f, int_at(f.v_think))),
            PR_GetString(function_name(f, int_at(f.v_touch))),
            PR_GetString(function_name(f, int_at(f.v_use))),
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
            facts().print_normal as c_uint,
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
