// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld's operator console commands, from
// engine/hexenworld/server/sv_ccmds.c (#1171, Phase 7 of #294): setmaster,
// quit, logfile, fraglogfile, god, noclip, give, map, kick, smite, status,
// say, heartbeat, serverinfo, localinfo, user, gamedir, sv_gamedir,
// floodprot, floodprotmsg, restart (#1149) and SV_InitOperatorCommands,
// which registers them.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// hwsv only.  sv_ccmds.c keeps the storage: the cheats flag and the flood
// protection settings, which sv_ucmd_hw.rs reads too. The isolated harness
// records each call into another subsystem.
// Layouts, globals and constants come from engine/rust/sv_ccmds_hw_target.c.
// The C is frozen in engine/rust/sv_ccmds_hw/tests/original.c; the
// release tests replay the recorded command results and status lines.
//
// REACHABILITY
//
//   These run from hwsv's stdin, from the command buffer (server cfgs and
//   QuakeC's localcmd), and from a remote `rcon` packet that carries the
//   rcon_password.  A connected client cannot reach them: its string
//   commands go to sv_ucmd_hw.rs's table, which answers anything else with
//   "Bad user command".
//
// C SEMANTICS KEPT
//
//   * host_client, sv_player and every sv_globals pointer are the C
//     globals, re-read after every engine call, as the C re-reads them.
//   * god, noclip, give and user go through SV_SetPlayer, which leaves
//     host_client and sv_player pointing at the named player.
//   * setmaster clears the master list first, and a bad address or "none"
//     stops it with the masters before that one still set and the
//     heartbeat clock untouched.
//   * #1179 (fixed in both the port and its oracle): setmaster takes at
//     most MAX_MASTERS (8) addresses.  At a ninth it warns, keeps the eight
//     and resets the heartbeat clock; the C went on writing master_adr[8],
//     [9], ... past the array.  "none" there still means nomaster mode, as
//     it always did, and eight or fewer arguments behave as before.
//
// FIXED IN BOTH THE PORT AND ITS ORACLE (#1180)
//
//   * kick drops the client and stops there, as QuakeWorld's SV_Kick_f and
//     Ironwail's Host_Kick_f do.  The C then ran ClientKill with `self` set
//     to sv_player: whichever client the server read a packet from last, so
//     a bystander took the suicide and its -2 frags, and before the first
//     client packet sv_player was NULL.  It is not moved to the kicked
//     player: SV_DropClient has run ClientDisconnect on that edict already
//     (gibbed, dead frame, puzzle piece dropped), and ClientKill's
//     respawn() would stand the body back up after its client had gone.
//   * serverinfo on a cvar name sets it with Cvar_SetQuick, so a read-only
//     or locked cvar keeps its value, `integer` follows, and the callback
//     runs; the serverinfo key gets the value the cvar ended up with, so
//     the two never disagree.  The C freed and replaced the string, set
//     `value` alone and checked no flag.
//   * say strips the last character of quoted text only when it is the
//     closing quote.  The C stripped it blindly, so `say "abc` lost the
//     `c`, and so did text that q_strlcat had cut at 1023 bytes.
//   * floodprot with no arguments and protection off says "No floodprots
//     enabled." and stops; the C printed the usage after it.
//   * status's siege time left is the seconds left as minutes:seconds,
//     "%i:%02i", 0:00 once the limit has passed.  The C took the seconds
//     left from the limit in minutes, so its seconds column had nothing to
//     do with the time.
//
// ADDED IN BOTH THE PORT AND ITS ORACLE (#1149)
//
//   * restart, a no-op that takes any arguments and prints nothing.  With
//     deathmatch 0 and coop 0, the HexenWorld and siege progs' respawn()
//     runs localcmd ("restart restore\n"), a Hexen II command Raven's hwsv
//     never had, so every respawn attempt printed `Unknown command
//     "restart"`.  The dead player stays dead, as on every stock server;
//     reloading the map would be a gameplay change.  Hexen II's own restart
//     (host_cmd.c) and the HexenWorld client are not this file.
//
// INHERITED C BUGS (#61: kept, a decision for the maintainer, #1180)
//
//   * give's s, n, r and c (Quake's ammo) do nothing, as in Hexen II's own
//     Host_Give_f.  Making them give mana, or refuse, is a design choice.
//
// THE FLOATS
//
//   * Float to int conversions (status's CPU, response time, limits, frags,
//     rates, the siege clock and losses; god's flags; give's items) go
//     through cvt_c and cvt_c_f64, the x86 cvttss2si / cvttsd2si result: NaN and
//     anything past the int range is INT_MIN.  The harness feeds each NaN,
//     both infinities, 3e9, -3e9 and 2^31.
//   * The comparisons and truth tests are the C source's in IEEE.  The
//     engine compiles the C with -O2 -ffast-math, under which GCC drops the
//     unordered check from float comparisons, so a NaN may compare true:
//     noclip's `movetype != MOVETYPE_NOCLIP' (a NaN movetype turns noclip
//     OFF in the shipped C) and status's `if (cpu)' come out the other way.
//     The port takes the IEEE reading, as sv_ucmd_hw and sv_send_hw do.
//   * -ffast-math also changes two finite results, both in status:
//       - `(int) floor (x)' is lowered to cvttsd2si and a compare that, for
//         an x below the int range, steps INT_MIN down to INT_MAX.  So the
//         losses print INT_MAX where the IEEE C and the port print INT_MIN,
//         and the siege time left a clock of INT_MAX seconds where theirs
//         is 0:00 (the conversion is undefined in C).
//       - `(float) packets / STATFRAMES' becomes `* 0.01f', and
//         `1000 * active / STATFRAMES' becomes `active * 10'.  The printed
//         packets per frame differ from 6553606 packets up (65536.06 against
//         65536.05).  A live server counts a few hundred.
//     The generator compares fast-math C with IEEE C. A case may differ
//     only for NaN, or if the harness's own IEEE arithmetic shows one of those two
//     rewrites changes its inputs' result and the difference is confined to
//     those status lines.  Over the default 6,000 seeds the -ffast-math C
//     differs in 68 of the 1,999 cases that drew a NaN, in 92 of the 117
//     without one where status floors past the int range or divides by the
//     reciprocal (only in those lines), and in none of the other 3,884.
//   * Undefined in the C, and the port gives what GCC on x86 gives: the
//     float conversions above.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void, CStr};
use core::ptr;

use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::player_commands::cheats::{self, Give};
use crate::vm_callback::{execute, VmResult};

/// sv_ccmds_hw_target.c's `sv_ccmds_hw_facts_t`, field for field.
#[repr(C)]
struct TargetFacts {
    clients: *mut u8,
    host_client: *mut *mut u8,
    sv_player: *mut *mut u8,
    edicts: *const *mut u8,
    master_adr: *mut u8,
    last_heartbeat: *mut c_double,
    logfile: *mut *mut c_void,
    fraglogfile: *mut *mut c_void,
    allow_cheats: *mut c_int,
    latched_active: *const c_double,
    latched_idle: *const c_double,
    latched_packets: *const c_int,
    local_adr: *const u8,
    dm_mode: *const c_int,
    time: *const c_double,
    name: *const c_char,
    state: *const c_int,
    redirected: *const c_int,
    info: *mut c_char,
    localinfo: *mut c_char,
    fp_messages: *mut c_int,
    fp_persecond: *mut c_int,
    fp_secondsdead: *mut c_int,
    fp_msg: *mut c_char,
    g_time: *const *mut c_float,
    g_self: *const *mut c_int,
    g_smite_player: *const *mut c_int,
    g_def_losses: *const *mut c_float,
    g_att_losses: *const *mut c_float,
    client_size: usize,
    state_off: usize,
    userid: usize,
    cl_name: usize,
    edict: usize,
    spectator: usize,
    playerclass: usize,
    siege_team: usize,
    userinfo: usize,
    remote_address: usize,
    frame_rate: usize,
    drop_count: usize,
    incoming_sequence: usize,
    old_health: usize,
    old_flags2: usize,
    v_flags: usize,
    v_movetype: usize,
    v_items: usize,
    v_health: usize,
    v_frags: usize,
    cvar_string: usize,
    max_clients: c_int,
    max_masters: c_int,
    port_master: c_int,
    a2a_ping: c_int,
    max_qpath: c_int,
    max_ospath: c_int,
    max_serverinfo: c_int,
    max_localinfo: c_int,
    fs_userdir: c_int,
    cs_zombie: c_int,
    cs_connected: c_int,
    cs_spawned: c_int,
    ss_active: c_int,
    rd_none: c_int,
    dm_siege: c_int,
    print_high: c_int,
    print_chat: c_int,
    fl_godmode: c_int,
    movetype_noclip: c_int,
    movetype_walk: c_int,
    it_shotgun: c_int,
    class_paladin: c_int,
    class_cleric: c_int,
    class_necromancer: c_int,
    class_theif: c_int,
    class_demon: c_int,
    class_dwarf: c_int,
    st_defender: c_int,
    st_attacker: c_int,
}

/// netadr_t: ip[4], port, pad; pinned by sv_ccmds_hw_target.c.
const NETADR_SIZE: usize = 8;
const NETADR_PORT: usize = 4;
/// At least MAX_QPATH and MAX_OSPATH, pinned by sv_ccmds_hw_target.c.
const QPATH_BUF: usize = 256;
const OSPATH_BUF: usize = 4096;
/// SV_ConSay_f's text[1024].
const SAY_SIZE: usize = 1024;
/// sizeof (fp_msg), pinned by sv_ccmds_hw_target.c.
const FP_MSG_SIZE: usize = 255;
/// STATFRAMES, pinned by sv_ccmds_hw_target.c.
const STATFRAMES: c_int = 100;
use crate::print_flags::PRINT_NORMAL;

#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Args, Cmd_Argv};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_AddCommand(name: *const c_char, function: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> c_int;
    fn Cmd_Args() -> *const c_char;
    fn Cmd_Argv(arg: c_int) -> *const c_char;
}
#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_FindVar, Cvar_SetQuick, Cvar_VariableValue};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_FindVar(name: *const c_char) -> *mut crate::cvar::CvarC;
    fn Cvar_SetQuick(var: *mut crate::cvar::CvarC, value: *const c_char);
    fn Cvar_VariableValue(name: *const c_char) -> c_float;
}
#[cfg(feature = "info_str")]
use crate::info_str::{Info_Print, Info_SetValueForKey, Info_SetValueForStarKey, Info_ValueForKey};
#[cfg(not(feature = "info_str"))]
extern "C" {
    fn Info_Print(s: *const c_char);
    fn Info_SetValueForKey(s: *mut c_char, key: *const c_char, value: *const c_char, maxsize: usize);
    fn Info_SetValueForStarKey(s: *mut c_char, key: *const c_char, value: *const c_char, maxsize: usize);
    fn Info_ValueForKey(s: *const c_char, key: *const c_char) -> *const c_char;
}
#[cfg(all(feature = "net_udp_hw", any(unix, windows)))]
use crate::net_udp_hw::{
    HWNET_SendPacket as NET_SendPacket,
    HWNET_AdrToString as NET_AdrToString,
    HWNET_StringToAdr as NET_StringToAdr,
    HWNET_BaseAdrToString as NET_BaseAdrToString,
};
#[cfg(not(all(feature = "net_udp_hw", any(unix, windows))))]
extern "C" {
    fn NET_SendPacket(length: c_int, data: *mut c_void, to: *const crate::NetAdrC);
    fn NET_AdrToString(a: *const crate::NetAdrC) -> *const c_char;
    fn NET_StringToAdr(s: *const c_char, a: *mut crate::NetAdrC) -> c_int;
    fn NET_BaseAdrToString(a: *const crate::NetAdrC) -> *const c_char;
}
#[cfg(feature = "quakefs")]
use crate::quakefs::{FS_FileExists, FS_Gamedir, FS_GetGamedir, FS_MakePath, FS_MakePath_BUF};
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_FileExists(filename: *const c_char, path_id: *mut c_uint) -> c_int;
    fn FS_Gamedir(dir: *const c_char);
    fn FS_GetGamedir() -> *const c_char;
    fn FS_MakePath(base: c_int, error: *mut c_int, path: *const c_char) -> *mut c_char;
    fn FS_MakePath_BUF(base: c_int, error: *mut c_int, buf: *mut c_char, siz: usize, path: *const c_char) -> *mut c_char;
}
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}
#[cfg(feature = "sv_main_hw")]
use crate::sv_main_hw::{SV_CalcPing, SV_FinalMessage, SV_Shutdown};
#[cfg(not(feature = "sv_main_hw"))]
extern "C" {
    fn SV_CalcPing(cl: *mut u8) -> c_int;
    fn SV_FinalMessage(message: *const c_char);
    fn SV_Shutdown();
}
#[cfg(feature = "sv_spawn_hw")]
use crate::sv_spawn_hw::SV_GetLevelname;
#[cfg(not(feature = "sv_spawn_hw"))]
extern "C" {
    fn SV_GetLevelname() -> *const c_char;
}

crate::vm_import!(feature = "sv_main_hw", sv_main_hw::drop_client,
    SV_DropClient, SV_TryDropClient, (drop: *mut u8));
crate::vm_import!(feature = "sv_send_hw", sv_send_hw::send_messages_to_all,
    SV_SendMessagesToAll, SV_TrySendMessagesToAll, ());
crate::vm_import!(feature = "sv_spawn_hw", sv_spawn_hw::spawn_server,
    SV_SpawnServer, SV_TrySpawnServer, (server: *const c_char, startspot: *const c_char));

extern "C" {
    static SvCcmdsHw_TargetFacts: TargetFacts;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn SV_ClientPrintf(cl: *mut u8, level: c_int, fmt: *const c_char, ...);
    fn SV_BroadcastPrintf(level: c_int, fmt: *const c_char, ...);
    fn SV_BroadcastCommand(fmt: *const c_char, ...);
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
    fn COM_CheckParm(parm: *const c_char) -> c_int;
    fn Sys_Quit() -> !;
    fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
    fn fclose(stream: *mut c_void) -> c_int;
    fn fflush(stream: *mut c_void) -> c_int;
    fn atoi(s: *const c_char) -> c_int;
    fn strlen(s: *const c_char) -> usize;
}

#[inline(always)]
fn facts() -> &'static TargetFacts {
    // SAFETY: the C target supplies a const table with this exact layout.
    // Only the addresses are immutable, not the objects they point at.
    unsafe { &SvCcmdsHw_TargetFacts }
}

#[path = "sv_command_fields_hw.rs"]
mod fields;
use fields::{at, client, edict_of, edict_to_prog, host, int_of, player};

fn floor_int(value: c_double) -> c_int {
    // SAFETY: libm floor accepts every double, including NaNs and infinities.
    cvt_c_f64(crate::libm_math::floor(value))
}

mod rules {
    #![forbid(unsafe_code)]

    use super::{cvt_c, floor_int, CStr, TargetFacts, NETADR_SIZE, STATFRAMES};

    pub(super) enum Master {
        None,
        Overflow,
        Slot(usize),
    }

    pub(super) fn master(i: i32, max: i32, arg: &[u8]) -> Master {
        // #1179: even beyond the last slot, "none" leaves the clock alone.
        let none = arg == b"none";
        if i > max && !none {
            Master::Overflow
        } else if none {
            Master::None
        } else {
            Master::Slot((i - 1) as usize * NETADR_SIZE)
        }
    }

    pub(super) fn directory(dir: &[u8]) -> bool {
        let mut dot = false;
        for &byte in dir {
            if matches!(byte, b'/' | b'\\' | b':') || (dot && byte == b'.') {
                return false;
            }
            dot = byte == b'.';
        }
        true
    }

    pub(super) fn flood_error(arg1: i32, arg2: i32, arg3: i32) -> Option<&'static CStr> {
        if arg1 <= 0 || arg2 <= 0 || arg3 <= 0 {
            Some(c"All values must be positive numbers\n")
        } else if arg1 > 10 {
            Some(c"Can only track up to 10 messages.\n")
        } else {
            None
        }
    }

    pub(super) fn load(active: f64, idle: f64, packets: i32) -> (i32, i32, f64) {
        let mut cpu = (active + idle) as f32;
        if cpu != 0.0 {
            cpu = (100.0 * active / cpu as f64) as f32;
        }
        let avg = (1000.0 * active / STATFRAMES as f64) as f32;
        let pak = packets as f32 / STATFRAMES as f32;
        (cvt_c(cpu), cvt_c(avg), pak as f64)
    }

    pub(super) fn clock(limit: f32, time: f64) -> (i32, i32) {
        // #1180: the seconds left as a clock, none past the limit.
        let left = floor_int((limit * 60.0) as f64 - time).max(0);
        (left / 60, left % 60)
    }

    pub(super) fn drop_rate(drops: i32, sequence: i32) -> f64 {
        100.0 * drops as f64 / sequence as f64
    }

    pub(super) fn class_label(class: i32, f: &TargetFacts) -> &'static CStr {
        if class == f.class_paladin {
            c"P"
        } else if class == f.class_cleric {
            c"C"
        } else if class == f.class_necromancer {
            c"N"
        } else if class == f.class_theif {
            c"A"
        } else if class == f.class_demon {
            c"S"
        } else if class == f.class_dwarf {
            c"D"
        } else {
            c"?"
        }
    }

    pub(super) fn team_label(team: i32, f: &TargetFacts) -> &'static CStr {
        if team == f.st_defender {
            c"D"
        } else if team == f.st_attacker {
            c"A"
        } else {
            c"?"
        }
    }

    pub(super) fn badges(flags2: i32) -> (&'static CStr, &'static CStr) {
        let defender = if flags2 & 65536 != 0 { c"D" } else { c"-" };
        let key = if flags2 & 524288 != 0 { c"K" } else { c"-" };
        (defender, key)
    }
}

/// # Safety
/// Call on the server thread with a format containing no conversions.
#[inline(always)]
unsafe fn con(fmt: &CStr) {
    // SAFETY: the supplied C string needs no variadic arguments.
    unsafe { CON_Printf(PRINT_NORMAL, fmt.as_ptr()) };
}

/// # Safety
/// The server owns the mode and current QC global bindings.
#[inline(always)]
unsafe fn progs_have_siege() -> bool {
    let f = facts();
    // SAFETY: both addresses are permanent; test, don't dereference, the binding.
    unsafe { *f.dm_mode == f.dm_siege && !(*f.g_def_losses).is_null() }
}

/// # Safety
/// Called during a server command with the cheat flag and console live.
unsafe fn no_cheats() -> bool {
    // SAFETY: sv_ccmds.c owns this flag throughout command dispatch.
    if unsafe { *facts().allow_cheats } == 0 {
        // SAFETY: plain literal on the server console.
        unsafe { con(c"You must run the server with -cheats to enable this command.\n") };
        return true;
    }
    false
}

/// SV_SetMaster_f: make a master server current.
///
/// # Safety
/// The server thread owns the master array and heartbeat, with command
/// arguments and networking live for this dispatch.
unsafe extern "C" fn setmaster_f() {
    let f = facts();
    // SAFETY: target pins the master count and 8-byte netadr_t stride.
    unsafe { ptr::write_bytes(f.master_adr, 0, f.max_masters as usize * NETADR_SIZE) };

    let mut i = 1;
    // SAFETY: the current command supplies argc and terminated argument strings.
    while i < unsafe { Cmd_Argc() } {
        // SAFETY: in range; the borrow ends before the next engine call.
        let arg = unsafe { CStr::from_ptr(Cmd_Argv(i)) };
        let adr = match rules::master(i, f.max_masters, arg.to_bytes()) {
            rules::Master::Overflow => {
                // SAFETY: both arguments match the two int conversions.
                unsafe {
                    CON_Printf(PRINT_NORMAL,
                        c"Only %d master servers; ignoring the other %d.\n".as_ptr(),
                        f.max_masters, Cmd_Argc() - i);
                }
                break;
            }
            rules::Master::None => {
                // SAFETY: plain console literal.
                unsafe { con(c"Setting nomaster mode.\n") };
                return;
            }
            rules::Master::Slot(offset) => f.master_adr.wrapping_add(offset),
        };
        // SAFETY: the slot is in bounds, aligned and writable; argv is terminated.
        if unsafe { NET_StringToAdr(Cmd_Argv(i), adr.cast()) } == 0 {
            // SAFETY: plain console literal.
            unsafe { con(c"Setting nomaster mode.\n") };
            return;
        }
        // SAFETY: the target asserts a u16 port at byte four of the live slot.
        let port = unsafe { &mut *at::<u16>(adr, NETADR_PORT) };
        if *port == 0 {
            *port = (f.port_master as u16).to_be();
        }

        // SAFETY: release the port borrow before formatting the initialized
        // address. Consume the returned C string before any further lookup.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"Master server at %s\n".as_ptr(), NET_AdrToString(adr.cast()));
            con(c"Sending a ping.\n");
        }
        let mut data = [f.a2a_ping as c_char, 0];
        // SAFETY: synchronous send from two local bytes to the live master slot.
        unsafe { NET_SendPacket(2, data.as_mut_ptr().cast(), adr.cast()) };
        i += 1;
    }

    // SAFETY: the server owns the heartbeat clock.
    unsafe { *f.last_heartbeat = -99999.0 };
}

/// SV_Quit_f.
///
/// # Safety
/// Called by the server command dispatcher with shutdown permitted.
unsafe extern "C" fn quit_f() {
    // SAFETY: clients and console are still live for the final notices.
    unsafe {
        SV_FinalMessage(c"server shutdown\n".as_ptr());
        con(c"Shutting down.\n");
    }
    // SAFETY: the server thread owns teardown; Sys_Quit never returns.
    unsafe {
        SV_Shutdown();
        Sys_Quit();
    }
}

/// SV_Logfile_f.
///
/// # Safety
/// The server thread owns the log slot (null or open FILE) and filesystem.
unsafe extern "C" fn logfile_f() {
    let f = facts();
    // SAFETY: the slot is live even with logging disabled.
    if unsafe { !(*f.logfile).is_null() } {
        // SAFETY: printing can use the file but cannot close it. Close once
        // and clear its owner before returning to the dispatcher.
        unsafe {
            con(c"File logging off.\n");
            fclose(*f.logfile);
            *f.logfile = ptr::null_mut();
        }
        return;
    }

    // SAFETY: the userdir path stays terminated through the print and open.
    unsafe {
        let name = FS_MakePath(f.fs_userdir, ptr::null_mut(), c"hwsv.log".as_ptr());
        CON_Printf(PRINT_NORMAL, c"Logging text to %s.\n".as_ptr(), name);
        *f.logfile = Sys_fopen(name, c"w".as_ptr());
    }
    // SAFETY: Sys_fopen wrote either null or a fresh stream into our slot.
    if unsafe { (*f.logfile).is_null() } {
        // SAFETY: plain console literal.
        unsafe { con(c"Failed opening hwsv.log\n") };
    } else {
        // SAFETY: the stream just opened successfully.
        unsafe { fflush(*f.logfile) };
    }
}

/// SV_Fraglogfile_f.
///
/// # Safety
/// The server thread owns the frag log slot (null or open FILE) and filesystem.
unsafe extern "C" fn fraglogfile_f() {
    let f = facts();
    let mut name: [c_char; OSPATH_BUF] = [0; OSPATH_BUF];

    // SAFETY: the slot is live even with logging disabled.
    if unsafe { !(*f.fraglogfile).is_null() } {
        // SAFETY: the console does not close the file. Clear after close.
        unsafe {
            con(c"Frag file logging off.\n");
            fclose(*f.fraglogfile);
            *f.fraglogfile = ptr::null_mut();
        }
        return;
    }

    let mut i: c_int = 0;
    let mut tail = [0; 16];
    while i < 1000 {
        // SAFETY: the int fits the tail format; the target pins MAX_OSPATH
        // within name. The resulting strings are local and NUL terminated.
        unsafe {
            q_snprintf(tail.as_mut_ptr(), tail.len(), c"frag_%i.log".as_ptr(), i);
            FS_MakePath_BUF(f.fs_userdir, ptr::null_mut(), name.as_mut_ptr(), f.max_ospath as usize, tail.as_ptr());
            *f.fraglogfile = Sys_fopen(name.as_ptr(), c"r".as_ptr());
        }
        // SAFETY: the read probe has populated the server's slot.
        if unsafe { (*f.fraglogfile).is_null() } {
            // SAFETY: same local path, no read stream to close.
            unsafe { *f.fraglogfile = Sys_fopen(name.as_ptr(), c"w".as_ptr()) };
            // SAFETY: check the write result before using the stream.
            if unsafe { (*f.fraglogfile).is_null() } {
                i = 1000;
            }
            break;
        }
        // SAFETY: non-null read stream; the next iteration replaces the slot.
        unsafe { fclose(*f.fraglogfile) };
        i += 1;
    }
    if i == 1000 {
        // SAFETY: no live stream remains; the console doesn't use the frag log.
        unsafe {
            con(c"Can't open any logfiles.\n");
            *f.fraglogfile = ptr::null_mut();
        }
        return;
    }

    // SAFETY: name is terminated and the successful write stream is open.
    unsafe {
        CON_Printf(PRINT_NORMAL, c"Logging frags to %s.\n".as_ptr(), name.as_ptr());
        fflush(*f.fraglogfile);
    }
}

/// # Safety
/// The server thread must own the initialized client slots during lookup.
unsafe fn find_user(uid: c_int, spawned: bool) -> Option<*mut u8> {
    let f = facts();
    for i in 0..f.max_clients {
        let cl = client(i);
        // SAFETY: i selects one complete slot with target-provided int fields.
        let state = unsafe { int_of(cl, f.state_off) };
        let eligible = if spawned { state == f.cs_spawned } else { state != 0 };
        // SAFETY: read userid only for a populated slot, before any callback.
        if eligible && unsafe { int_of(cl, f.userid) } == uid {
            return Some(cl);
        }
    }
    None
}

/// SV_SetPlayer: host_client and sv_player to the player with userid
/// Cmd_Argv(1).
///
/// # Safety
/// Run during server dispatch with live client edicts and writable selection.
unsafe fn set_player() -> bool {
    let f = facts();
    // SAFETY: Cmd_Argv returns a C string even for a missing argument.
    let idnum = unsafe { atoi(Cmd_Argv(1)) };
    // SAFETY: the server owns the slot array throughout lookup.
    if let Some(cl) = unsafe { find_user(idnum, false) } {
        // SAFETY: publish the selected slot and its current edict together.
        unsafe {
            *f.host_client = cl;
            *f.sv_player = edict_of(host());
        }
        return true;
    }
    // SAFETY: one int for %i.
    unsafe { CON_Printf(PRINT_NORMAL, c"Userid %i is not on the server\n".as_ptr(), idnum) };
    false
}

/// SV_God_f.
///
/// # Safety
/// The server thread owns command arguments, client slots and their edicts.
unsafe extern "C" fn god_f() {
    let f = facts();
    // SAFETY: dispatch permits selection; cheats must be checked first.
    if unsafe { no_cheats() || !set_player() } {
        return;
    }

    // SAFETY: the selected edict owns this float; the borrow ends before printing.
    let flags = unsafe { &mut *at::<c_float>(player(), f.v_flags) };
    let on = cheats::toggle_flag(flags, f.fl_godmode, cvt_c);
    let msg = if on { c"godmode ON\n" } else { c"godmode OFF\n" };
    // SAFETY: the selected client is live, and neither message takes arguments.
    unsafe { SV_ClientPrintf(host(), f.print_high, msg.as_ptr()) };
}

/// SV_Noclip_f.
///
/// # Safety
/// The server thread owns command arguments, client slots and their edicts.
unsafe extern "C" fn noclip_f() {
    let f = facts();
    // SAFETY: dispatch permits selection; cheats must be checked first.
    if unsafe { no_cheats() || !set_player() } {
        return;
    }

    // SAFETY: only this non-reentrant calculation borrows the selected field.
    let movetype = unsafe { &mut *at::<c_float>(player(), f.v_movetype) };
    let on = cheats::noclip(movetype, f.movetype_noclip as f32, f.movetype_walk as f32);
    let msg = if on { c"noclip ON\n" } else { c"noclip OFF\n" };
    // SAFETY: the selected client is live, with a plain format string.
    unsafe { SV_ClientPrintf(host(), f.print_high, msg.as_ptr()) };
}

/// SV_Give_f.
///
/// # Safety
/// The server thread owns command arguments, client slots and their edicts.
unsafe extern "C" fn give_f() {
    let f = facts();
    // SAFETY: dispatch permits selection; cheats must be checked first.
    if unsafe { no_cheats() || !set_player() } {
        return;
    }

    // SAFETY: Cmd_Argv supplies terminated strings, including "" if missing.
    let (key, v) = unsafe { (*Cmd_Argv(2) as u8, atoi(Cmd_Argv(3))) };
    match cheats::give(key, f.it_shotgun) {
        Give::Item(mask) => {
            // SAFETY: exclusive float field of the selected live edict.
            let items = unsafe { &mut *at::<c_float>(player(), f.v_items) };
            *items = (cvt_c(*items) | mask) as c_float;
        }
        Give::Health => {
            // SAFETY: selected edict has writable health at the target offset.
            unsafe { *at::<c_float>(player(), f.v_health) = v as c_float };
        }
        Give::Ignore => {}
    }
}

/// SV_Map_f: map <levelname> [startspot].
///
/// # Safety
/// Requires map's command context and the legacy VM error boundary.
unsafe extern "C" fn map_f() {
    // SAFETY: the registered callback runs inside server command dispatch.
    if unsafe { map() }.is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

/// # Safety
/// The server thread owns command arguments, filesystem, clients and VM;
/// map changes and their synchronous callbacks are permitted.
unsafe fn map() -> VmResult<()> {
    let f = facts();
    let mut level: [c_char; QPATH_BUF] = [0; QPATH_BUF];
    let mut expanded: [c_char; QPATH_BUF] = [0; QPATH_BUF];
    let mut startspot_buf: [c_char; QPATH_BUF] = [0; QPATH_BUF];
    let qpath = f.max_qpath as usize;

    // SAFETY: command arguments are live during dispatch.
    if unsafe { Cmd_Argc() } < 2 {
        // SAFETY: plain literal; re-read the current server state after printing.
        unsafe { con(c"map <levelname> : continue game on a new level\n") };
        // SAFETY: the target supplies the live server state.
        if unsafe { *f.state } == f.ss_active {
            // SAFETY: active map supplies two terminated strings for %s.
            unsafe { CON_Printf(PRINT_NORMAL, c"Current level: %s [ %s ]\n".as_ptr(), SV_GetLevelname(), f.name) };
        }
        return Ok(());
    }

    // SAFETY: MAX_QPATH fits both local buffers, argv strings are terminated.
    unsafe { q_strlcpy(level.as_mut_ptr(), Cmd_Argv(1), qpath) };
    // SAFETY: re-read argc after copying the level.
    let startspot = if unsafe { Cmd_Argc() } == 2 {
        ptr::null()
    } else {
        // SAFETY: the optional argument is present and fits via bounded copy.
        unsafe { q_strlcpy(startspot_buf.as_mut_ptr(), Cmd_Argv(2), qpath) };
        startspot_buf.as_ptr()
    };

    // SAFETY: local non-overlapping paths, bounded by MAX_QPATH.
    unsafe { q_snprintf(expanded.as_mut_ptr(), qpath, c"maps/%s.bsp".as_ptr(), level.as_ptr()) };
    // SAFETY: expanded is terminated; path_id is optional.
    if unsafe { FS_FileExists(expanded.as_ptr(), ptr::null_mut()) } == 0 {
        // SAFETY: the local path remains live for this %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"Can't find %s\n".as_ptr(), expanded.as_ptr()) };
        return Ok(());
    }

    // SAFETY: server owns the client queues. Flush before replacing the map.
    unsafe {
        SV_BroadcastCommand(c"changing\n".as_ptr());
        send_messages_to_all()?;
    }
    // SAFETY: local paths survive reentry, startspot may be null. No client
    // or VM reference spans the map load or the reconnect broadcast.
    unsafe { spawn_server(level.as_ptr(), startspot)? };
    // SAFETY: successful spawn has installed the new server.
    unsafe { SV_BroadcastCommand(c"reconnect\n".as_ptr()) };
    Ok(())
}

/// SV_Kick_f: kick a user off of the server.
///
/// # Safety
/// Requires kick's command context and the legacy VM error boundary.
unsafe extern "C" fn kick_f() {
    // SAFETY: the registered callback runs inside server command dispatch.
    if unsafe { kick() }.is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

/// # Safety
/// The server thread owns the command, clients and VM and may drop a client.
unsafe fn kick() -> VmResult<()> {
    let f = facts();
    // SAFETY: even a missing argument is a terminated string.
    let uid = unsafe { atoi(Cmd_Argv(1)) };
    // SAFETY: the initialized client array is stable during dispatch.
    if let Some(cl) = unsafe { find_user(uid, false) } {
        // SAFETY: populated slot with terminated name. Print directly too:
        // the dropped client won't receive the broadcast.
        unsafe {
            SV_BroadcastPrintf(f.print_high, c"%s was kicked\n".as_ptr(), at::<c_char>(cl, f.cl_name));
            SV_ClientPrintf(cl, f.print_high, c"You were kicked from the game\n".as_ptr());
        }
        // SAFETY: the slot is live through drop; do not access it afterwards
        // or run ClientKill on the unrelated sv_player (#1180).
        unsafe { drop_client(cl)? };
        return Ok(());
    }
    // SAFETY: one int for %i.
    unsafe { CON_Printf(PRINT_NORMAL, c"Couldn't find user number %i\n".as_ptr(), uid) };
    Ok(())
}

/// SV_Smite_f.
///
/// # Safety
/// Requires smite's command context and the legacy VM error boundary.
unsafe extern "C" fn smite_f() {
    // SAFETY: the registered callback runs inside server command dispatch.
    if unsafe { smite() }.is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

/// # Safety
/// The server thread owns command arguments and spawned edicts. Progs with
/// SmitePlayer must provide live self and time bindings for VM execution.
unsafe fn smite() -> VmResult<()> {
    let f = facts();
    // SAFETY: the global slot exists even with pre-v0.15 progs.
    if unsafe { (*f.g_smite_player).is_null() } {
        return Ok(());
    }

    // SAFETY: Cmd_Argv returns a terminated string even if the id is missing.
    let uid = unsafe { atoi(Cmd_Argv(1)) };
    // SAFETY: only spawned clients have usable QC state.
    if let Some(cl) = unsafe { find_user(uid, true) } {
        let name = at::<c_char>(cl, f.cl_name);
        // SAFETY: the target asserts the old_v health offset on this live slot.
        if unsafe { *at::<c_float>(cl, f.old_health) } <= 0.0 {
            // SAFETY: client name is a terminated string for %s.
            unsafe { CON_Printf(PRINT_NORMAL, c"%s is already dead!\n".as_ptr(), name) };
            return Ok(());
        }
        // SAFETY: the same client name is live for the broadcast.
        unsafe { SV_BroadcastPrintf(f.print_high, c"%s was Smitten by GOD!\n".as_ptr(), name) };

        // SAFETY: resolve the live QC globals after printing. The spawned
        // client's edict belongs to this VM. Keep only scalar values across QC.
        let old_self = unsafe {
            let old_self = **f.g_self;
            **f.g_time = *f.time as c_float;
            **f.g_self = edict_to_prog(edict_of(cl));
            old_self
        };
        // SAFETY: SmitePlayer is bound and the current self and time are set.
        unsafe { execute(**f.g_smite_player, c"SmitePlayer".as_ptr())? };
        // SAFETY: only on success, resolve the current binding again.
        unsafe { **f.g_self = old_self };
        return Ok(());
    }
    // SAFETY: one int for %i.
    unsafe { CON_Printf(PRINT_NORMAL, c"Couldn't find user number %i\n".as_ptr(), uid) };
    Ok(())
}

/// Print `16 - strlen(s)` spaces (none when s is longer).
///
/// # Safety
/// On the server thread, supply a terminated address or client name.
unsafe fn pad16(s: *const c_char) {
    // SAFETY: finish reading the string before any print can re-enter.
    let l = 16usize.wrapping_sub(unsafe { strlen(s) }) as c_int;
    for _ in 0..l {
        // SAFETY: plain console literal.
        unsafe { con(c" ") };
    }
}

/// SV_Status_f.
///
/// # Safety
/// Server-thread dispatch requires live statistics, client slots with edicts
/// for all nonfree clients, and the current map's paired siege bindings.
unsafe extern "C" fn status_f() {
    let f = facts();
    // SAFETY: these are the target's latched counters, sampled before printing.
    let (cpu, avg, pak) = unsafe { rules::load(*f.latched_active, *f.latched_idle, *f.latched_packets) };
    // SAFETY: consume the local address string immediately. Remaining
    // formats receive promoted ints and a double, not a float.
    unsafe {
        CON_Printf(PRINT_NORMAL, c"net address      : %s\n".as_ptr(), NET_AdrToString(f.local_adr.cast()));
        CON_Printf(PRINT_NORMAL, c"cpu utilization  : %3i%%\n".as_ptr(), cpu);
        CON_Printf(PRINT_NORMAL, c"avg response time: %i ms\n".as_ptr(), avg);
        CON_Printf(PRINT_NORMAL, c"packets/frame    : %5.2f\n".as_ptr(), pak);
    }
    // SAFETY: query live cvars using static names, holding no cvar borrow.
    let (t_limit, f_limit) = unsafe {
        (Cvar_VariableValue(c"timelimit".as_ptr()), Cvar_VariableValue(c"fraglimit".as_ptr()))
    };
    // SAFETY: the server owns the current QC bindings.
    if unsafe { progs_have_siege() } {
        // SAFETY: the server clock is a live double.
        let (minutes, seconds) = rules::clock(t_limit, unsafe { *f.time });
        // SAFETY: integer clock fields; read each bound loss counter anew
        // after preceding prints, passing two ints to each loss format.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"timeleft         : %i:".as_ptr(), minutes);
            CON_Printf(PRINT_NORMAL, c"%02i\n".as_ptr(), seconds);
            CON_Printf(PRINT_NORMAL, c"deflosses        : %3i/%3i\n".as_ptr(),
                       floor_int(**f.g_def_losses as c_double), floor_int(f_limit as c_double));
            CON_Printf(PRINT_NORMAL, c"attlosses        : %3i/%3i\n".as_ptr(),
                       floor_int(**f.g_att_losses as c_double), floor_int((f_limit * 2.0) as c_double));
        }
    } else {
        // SAFETY: live double clock and two converted limits for %i.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"time             : %5.2f\n".as_ptr(), *f.time);
            CON_Printf(PRINT_NORMAL, c"timelimit        : %i\n".as_ptr(), cvt_c(t_limit));
            CON_Printf(PRINT_NORMAL, c"fraglimit        : %i\n".as_ptr(), cvt_c(f_limit));
        }
    }

    // SAFETY: the redirect mode is server-owned. Choose one layout per command.
    let remote = unsafe { *f.redirected } != f.rd_none;
    if remote {
        // SAFETY: plain literals for 40-column terminals.
        unsafe {
            con(c"name               userid frags\n");
            con(c"  address          rate ping drop\n");
            con(c"  ---------------- ---- ---- -----\n");
        }
    } else {
        // SAFETY: plain console literals.
        unsafe {
            con(c"frags userid address         name            rate ping drop  siege\n");
            con(c"----- ------ --------------- --------------- ---- ---- ----- -----\n");
        }
    }
    for i in 0..f.max_clients {
        let cl = client(i);
        // SAFETY: i selects a complete slot, including its state field.
        if unsafe { int_of(cl, f.state_off) } == 0 {
            continue;
        }
        // SAFETY: nonfree slots have a current edict, name, and address.
        // No borrow of any client or network string spans a print.
        unsafe { status_identity(cl, remote) };
        // SAFETY: re-read the live state after printing the identity.
        let state = unsafe { int_of(cl, f.state_off) };
        if state == f.cs_connected {
            // SAFETY: plain console literal.
            unsafe { con(c"CONNECTING\n") };
            continue;
        }
        if state == f.cs_zombie {
            // SAFETY: plain console literal.
            unsafe { con(c"ZOMBIE\n") };
            continue;
        }
        // SAFETY: read frame rate before CalcPing, netchan counters after it.
        let rate = cvt_c(1000.0 * unsafe { *at::<c_float>(cl, f.frame_rate) });
        // SAFETY: ping operates on a live client slot.
        let ping = unsafe { SV_CalcPing(cl) };
        // SAFETY: both int fields belong to the same live netchan.
        let drop = unsafe { rules::drop_rate(int_of(cl, f.drop_count), int_of(cl, f.incoming_sequence)) };
        let fmt = if remote { c"%4i %4i %5.2f\n" } else { c"%4i %4i %5.2f" };
        // SAFETY: both layouts expect two ints and a double.
        unsafe { CON_Printf(PRINT_NORMAL, fmt.as_ptr(), rate, ping, drop) };
        if !remote {
            // SAFETY: the slot remains live through the local siege columns.
            unsafe { status_siege(cl) };
        }
    }
    // SAFETY: plain console literal.
    unsafe { con(c"\n") };
}

/// # Safety
/// Supply a nonfree server client with live edict, address and terminated name.
unsafe fn status_identity(cl: *mut u8, remote: bool) {
    let f = facts();
    let name = at::<c_char>(cl, f.cl_name);
    let address = cl.wrapping_add(f.remote_address);
    if remote {
        // SAFETY: bounded name; resolve edict after printing and pass two ints.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%-16.16s  ".as_ptr(), name);
            CON_Printf(PRINT_NORMAL, c"%6i %5i".as_ptr(), int_of(cl, f.userid),
                       cvt_c(*at::<c_float>(edict_of(cl), f.v_frags)));
        }
        // SAFETY: the spectator field is a live int; both suffixes are plain.
        let spectator = unsafe { int_of(cl, f.spectator) } != 0;
        // SAFETY: format the client's address directly from its target offset.
        unsafe {
            con(if spectator { c" (s)\n" } else { c"\n" });
            let s = NET_BaseAdrToString(address.cast());
            CON_Printf(PRINT_NORMAL, c"  %-16.16s".as_ptr(), s);
        }
    } else {
        // SAFETY: live edict and client provide frags and id as two ints.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%5i %6i ".as_ptr(), cvt_c(*at::<c_float>(edict_of(cl), f.v_frags)),
                       int_of(cl, f.userid));
        }
        // SAFETY: address and name storage remain terminated through padding.
        unsafe {
            let s = NET_BaseAdrToString(address.cast());
            CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), s);
            pad16(s);
            CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), name);
            pad16(name);
        }
    }
}

/// # Safety
/// Supply a live playing or spectating client during server command dispatch.
unsafe fn status_siege(cl: *mut u8) {
    let f = facts();
    // SAFETY: this slot has the target's spectator int.
    if unsafe { int_of(cl, f.spectator) } != 0 {
        // SAFETY: plain console literal.
        unsafe { con(c" (s)\n") };
        return;
    }
    // SAFETY: each label is a plain literal. Read class, team and QC flags
    // from the current slot after each preceding print, not a copied client.
    unsafe {
        con(c" ");
        con(rules::class_label(int_of(cl, f.playerclass), f));
        con(rules::team_label(int_of(cl, f.siege_team), f));
    }
    // SAFETY: old_v.flags2 is a float in the same live slot.
    let flags2 = cvt_c(unsafe { *at::<c_float>(cl, f.old_flags2) });
    let (defender, key) = rules::badges(flags2);
    // SAFETY: badges are plain single-character literals.
    unsafe {
        con(defender);
        con(key);
        con(c"\n");
    }
}

/// SV_ConSay_f.
///
/// # Safety
/// The server thread owns command text, siege bindings and client queues.
unsafe extern "C" fn consay_f() {
    let f = facts();
    let mut text: [c_char; SAY_SIZE] = [0; SAY_SIZE];

    // SAFETY: the command frame is live.
    if unsafe { Cmd_Argc() } < 2 {
        return;
    }

    // SAFETY: use the current map's siege bindings.
    let prefix = if unsafe { progs_have_siege() } { c"GOD SAYS: " } else { c"ServerAdmin: " };
    // SAFETY: prefix and terminated command tail do not alias the local,
    // nonempty text buffer. Finish the append before any client callback.
    unsafe {
        q_strlcpy(text.as_mut_ptr(), prefix.as_ptr(), SAY_SIZE);
        let (tail, quoted) = crate::chat_tail::open(Cmd_Args());
        crate::chat_tail::append(&mut text, tail, quoted);
    }

    for j in 0..f.max_clients {
        let cl = client(j);
        // SAFETY: j selects a complete slot with a state int.
        if unsafe { int_of(cl, f.state_off) } != f.cs_spawned {
            continue;
        }
        // SAFETY: the client is spawned and the local string is terminated.
        unsafe { SV_ClientPrintf(cl, f.print_chat, c"%s\n".as_ptr(), text.as_ptr()) };
    }
}

/// SV_Heartbeat_f.
///
/// # Safety
/// The server thread must own the heartbeat clock.
unsafe extern "C" fn heartbeat_f() {
    let f = facts();
    // SAFETY: permanent server clock, exclusively written during this command.
    unsafe { *f.last_heartbeat = -9999.0 };
}

/// The checks serverinfo and localinfo share: true to go on and set.
///
/// # Safety
/// During server dispatch supply a live info string and plain console literals.
unsafe fn info_args(title: &CStr, info: *const c_char, usage: &CStr) -> bool {
    // SAFETY: the command frame remains live until dispatch returns.
    let argc = unsafe { Cmd_Argc() };
    if argc == 1 {
        // SAFETY: plain title and terminated server-owned info string.
        unsafe {
            con(title);
            Info_Print(info);
        }
        return false;
    }

    if argc != 3 {
        // SAFETY: usage is a plain literal.
        unsafe { con(usage) };
        return false;
    }

    // SAFETY: even an empty key has its terminating byte.
    if unsafe { *Cmd_Argv(1) } == b'*' as c_char {
        // SAFETY: plain console literal.
        unsafe { con(c"Star variables cannot be changed.\n") };
        return false;
    }
    true
}

/// SV_Serverinfo_f: examine or change the serverinfo string.
///
/// # Safety
/// The server thread owns info, command text and cvars; cvar callbacks
/// may change the value but must preserve the registered cvar's storage.
unsafe extern "C" fn serverinfo_f() {
    let f = facts();
    // SAFETY: server info is terminated and both messages are plain literals.
    let set = unsafe { info_args(c"Server info settings:\n", f.info, c"usage: serverinfo [ <key> <value> ]\n") };
    if !set {
        return;
    }

    // SAFETY: the checked command has a terminated key and value.
    let var = unsafe { Cvar_FindVar(Cmd_Argv(1)) };
    let value = if var.is_null() {
        // SAFETY: argument two is present.
        unsafe { Cmd_Argv(2) }
    } else {
        // SAFETY: registered cvar. Resolve its string *after* SetQuick's
        // locks and callback, not through a borrow of its old value (#1180).
        unsafe {
            Cvar_SetQuick(var, Cmd_Argv(2));
            *at::<*const c_char>(var.cast(), f.cvar_string)
        }
    };
    // SAFETY: both strings are live; the target pins the writable info
    // capacity. Broadcast its terminated contents only after the update.
    unsafe {
        Info_SetValueForKey(f.info, Cmd_Argv(1), value, f.max_serverinfo as usize);
        SV_BroadcastCommand(c"fullserverinfo \"%s\"\n".as_ptr(), f.info);
    }
}

/// SV_Localinfo_f: examine or change the localinfo string.
///
/// # Safety
/// The server thread owns the initialized local info and command arguments.
unsafe extern "C" fn localinfo_f() {
    let f = facts();
    // SAFETY: the local info string is terminated, both messages are plain.
    let set = unsafe { info_args(c"Local info settings:\n", f.localinfo, c"usage: localinfo [ <key> <value> ]\n") };
    if !set {
        return;
    }
    // SAFETY: two present arguments, with target-pinned local capacity.
    unsafe { Info_SetValueForKey(f.localinfo, Cmd_Argv(1), Cmd_Argv(2), f.max_localinfo as usize) };
}

/// SV_User_f: examine a user's info string.
///
/// # Safety
/// Called by the server dispatcher with live clients and writable selection.
unsafe extern "C" fn user_f() {
    let f = facts();
    // SAFETY: command frame is live.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: plain console literal.
        unsafe { con(c"Usage: info <userid>\n") };
        return;
    }

    // SAFETY: server owns the command, client slots and selected edict.
    if !unsafe { set_player() } {
        return;
    }

    // SAFETY: successful selection supplies a terminated userinfo field.
    unsafe { Info_Print(host().wrapping_add(f.userinfo).cast()) };
}

/// SV_Gamedir: sets the fake *gamedir to a different directory.
///
/// # Safety
/// The server thread owns the initialized server info and command arguments.
unsafe extern "C" fn sv_gamedir() {
    let f = facts();
    // SAFETY: command frame is live.
    let argc = unsafe { Cmd_Argc() };
    if argc == 1 {
        // SAFETY: consume the value from the terminated info immediately.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"Current *gamedir: %s\n".as_ptr(), Info_ValueForKey(f.info, c"*gamedir".as_ptr()));
        }
        return;
    }

    if argc != 2 {
        // SAFETY: plain console literal.
        unsafe { con(c"Usage: sv_gamedir <newgamedir>\n") };
        return;
    }

    // SAFETY: argument one is a present, terminated command string.
    let dir = unsafe { Cmd_Argv(1) };
    // SAFETY: borrow the string only for validation, before any callback.
    if !rules::directory(unsafe { CStr::from_ptr(dir) }.to_bytes()) {
        // SAFETY: plain console literal.
        unsafe { con(c"gamedir should be a single directory name, not a path\n") };
        return;
    }

    // SAFETY: dir is still live and separate from the target-sized info.
    unsafe { Info_SetValueForStarKey(f.info, c"*gamedir".as_ptr(), dir, f.max_serverinfo as usize) };
}

/// SV_Floodprot_f.
///
/// # Safety
/// The server thread owns the command arguments and flood settings.
unsafe extern "C" fn floodprot_f() {
    let f = facts();
    // SAFETY: command frame is live.
    let argc = unsafe { Cmd_Argc() };
    if argc == 1 {
        // SAFETY: the three server-owned settings have C int storage.
        if unsafe { *f.fp_messages } != 0 {
            // SAFETY: three live ints for the three %d conversions.
            unsafe {
                CON_Printf(PRINT_NORMAL,
                           c"Current floodprot settings: \nAfter %d msgs per %d seconds, silence for %d seconds\n".as_ptr(),
                           *f.fp_messages, *f.fp_persecond, *f.fp_secondsdead);
            }
            return;
        }
        // SAFETY: plain literal. Do not print the usage as well (#1180).
        unsafe { con(c"No floodprots enabled.\n") };
        return;
    }

    if argc != 4 {
        // SAFETY: plain console literals.
        unsafe {
            con(c"Usage: floodprot <# of messages> <per # of seconds> <seconds to silence>\n");
            con(c"Use floodprotmsg to set a custom message to say to the flooder.\n");
        }
        return;
    }

    // SAFETY: three terminated arguments. Keep the target's atoi semantics.
    let (arg1, arg2, arg3) = unsafe { (atoi(Cmd_Argv(1)), atoi(Cmd_Argv(2)), atoi(Cmd_Argv(3))) };
    if let Some(error) = rules::flood_error(arg1, arg2, arg3) {
        // SAFETY: both error messages are plain literals.
        unsafe { con(error) };
        return;
    }

    // SAFETY: writable C settings; commit only after all three validate.
    unsafe {
        *f.fp_messages = arg1;
        *f.fp_persecond = arg2;
        *f.fp_secondsdead = arg3;
    }
}

/// SV_Floodprotmsg_f.
///
/// # Safety
/// The server thread owns the command and the terminated flood message.
unsafe extern "C" fn floodprotmsg_f() {
    let f = facts();
    // SAFETY: command frame is live.
    let argc = unsafe { Cmd_Argc() };
    if argc == 1 {
        // SAFETY: server message is a terminated string for %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"Current msg: %s\n".as_ptr(), f.fp_msg) };
        return;
    } else if argc != 2 {
        // SAFETY: plain console literal.
        unsafe { con(c"Usage: floodprotmsg \"<message>\"\n") };
        return;
    }
    // SAFETY: present string argument and target-asserted 255-byte buffer.
    unsafe { q_snprintf(f.fp_msg, FP_MSG_SIZE, c"%s".as_ptr(), Cmd_Argv(1)) };
}

/// SV_Gamedir_f: sets the gamedir and path to a different directory.
///
/// # Safety
/// Server-thread dispatch with initialized filesystem and command arguments.
unsafe extern "C" fn gamedir_f() {
    // SAFETY: command frame is live.
    let argc = unsafe { Cmd_Argc() };
    if argc == 1 {
        // SAFETY: consume the filesystem's current directory string immediately.
        unsafe { CON_Printf(PRINT_NORMAL, c"Current gamedir: %s\n".as_ptr(), FS_GetGamedir()) };
        return;
    }

    if argc != 2 {
        // SAFETY: plain console literal.
        unsafe { con(c"Usage: gamedir <newdir>\n") };
        return;
    }

    // SAFETY: present, terminated argument for the filesystem update.
    unsafe { FS_Gamedir(Cmd_Argv(1)) }; // also sets *gamedir
}

/// SV_Restart_f (#1149): the progs' single-player respawn asks for it; stock
/// HexenWorld servers have nothing to give, so this does nothing, quietly.
extern "C" fn restart_f() {}

// The harness command dispatcher receives the same registered pointers as
// the live engine. Only commands capable of entering QC need checked bodies.
///
/// # Safety
/// Pass an operator callback registered below, on the server thread with
/// its command frame, client slots, filesystem, networking and VM live.
#[cfg(feature = "vm_callbacks")]
#[no_mangle]
pub unsafe extern "C" fn SV_TryOperatorCommand(command: unsafe extern "C" fn()) -> c_int {
    let result = if core::ptr::fn_addr_eq(command, map_f as unsafe extern "C" fn()) {
        // SAFETY: this is the map callback's dispatch context.
        unsafe { map() }
    } else if core::ptr::fn_addr_eq(command, kick_f as unsafe extern "C" fn()) {
        // SAFETY: this is the kick callback's dispatch context.
        unsafe { kick() }
    } else if core::ptr::fn_addr_eq(command, smite_f as unsafe extern "C" fn()) {
        // SAFETY: this is the smite callback's dispatch context.
        unsafe { smite() }
    } else {
        // SAFETY: the dispatcher guarantees the registered callback's context.
        unsafe { command() };
        Ok(())
    };
    result.is_err() as c_int
}

/// SV_InitOperatorCommands.
///
/// # Safety
/// Run at server startup with initialized argv, command registry and info.
/// Dispatch registered callbacks only on the owning server thread, with
/// a live command frame and the subsystems required by each command.
#[no_mangle]
pub unsafe extern "C" fn SV_InitOperatorCommands() {
    let f = facts();

    // SAFETY: the startup argument vector is live and the name is static.
    if unsafe { COM_CheckParm(c"-cheats".as_ptr()) } != 0 {
        // SAFETY: server owns the flag and target-sized info during startup.
        unsafe {
            *f.allow_cheats = 1;
            Info_SetValueForStarKey(f.info, c"*cheats".as_ptr(), c"ON".as_ptr(), f.max_serverinfo as usize);
        }
    }

    // SAFETY: static names and C ABI callbacks outlive the registry. The
    // dispatch contract above applies to every entry, in original C order.
    unsafe {
        Cmd_AddCommand(c"logfile".as_ptr(), Some(logfile_f));
        Cmd_AddCommand(c"fraglogfile".as_ptr(), Some(fraglogfile_f));
        Cmd_AddCommand(c"kick".as_ptr(), Some(kick_f));
        Cmd_AddCommand(c"status".as_ptr(), Some(status_f));
        Cmd_AddCommand(c"smite".as_ptr(), Some(smite_f));
        Cmd_AddCommand(c"map".as_ptr(), Some(map_f));
        Cmd_AddCommand(c"setmaster".as_ptr(), Some(setmaster_f));
        Cmd_AddCommand(c"say".as_ptr(), Some(consay_f));
        Cmd_AddCommand(c"heartbeat".as_ptr(), Some(heartbeat_f));
        Cmd_AddCommand(c"quit".as_ptr(), Some(quit_f));
        Cmd_AddCommand(c"god".as_ptr(), Some(god_f));
        Cmd_AddCommand(c"give".as_ptr(), Some(give_f));
        Cmd_AddCommand(c"noclip".as_ptr(), Some(noclip_f));
        Cmd_AddCommand(c"serverinfo".as_ptr(), Some(serverinfo_f));
        Cmd_AddCommand(c"localinfo".as_ptr(), Some(localinfo_f));
        Cmd_AddCommand(c"user".as_ptr(), Some(user_f));
        Cmd_AddCommand(c"gamedir".as_ptr(), Some(gamedir_f));
        Cmd_AddCommand(c"sv_gamedir".as_ptr(), Some(sv_gamedir));
        Cmd_AddCommand(c"floodprot".as_ptr(), Some(floodprot_f));
        Cmd_AddCommand(c"floodprotmsg".as_ptr(), Some(floodprotmsg_f));
        Cmd_AddCommand(c"restart".as_ptr(), Some(restart_f));
    }
}

/// The layout check the harness makes against sv_ccmds_hw_target.c.
#[no_mangle]
pub extern "C" fn SvCcmdsHw_RustFactsSize() -> usize {
    core::mem::size_of::<TargetFacts>()
}
