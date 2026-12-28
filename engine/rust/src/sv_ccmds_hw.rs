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

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};
use core::ptr;

use crate::c_cast::{cvt_c, cvt_c_f64};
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
const PRINT_NORMAL: c_uint = 0;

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
    fn Cvar_FindVar(name: *const c_char) -> *mut u8;
    fn Cvar_SetQuick(var: *mut u8, value: *const c_char);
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
    fn NET_SendPacket(length: c_int, data: *mut c_void, to: *const u8);
    fn NET_AdrToString(a: *const u8) -> *const c_char;
    fn NET_StringToAdr(s: *const c_char, a: *mut u8) -> c_int;
    fn NET_BaseAdrToString(a: *const u8) -> *const c_char;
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
#[cfg(feature = "strlcat")]
use crate::strlcat::q_strlcat;
#[cfg(not(feature = "strlcat"))]
extern "C" {
    fn q_strlcat(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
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
    fn floor(x: c_double) -> c_double;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn strlen(s: *const c_char) -> usize;
    fn strstr(haystack: *const c_char, needle: *const c_char) -> *mut c_char;
    fn memset(s: *mut c_void, c: c_int, n: usize) -> *mut c_void;
}

#[inline(always)]
unsafe fn facts() -> &'static TargetFacts {
    &*ptr::addr_of!(SvCcmdsHw_TargetFacts)
}

#[path = "sv_command_fields_hw.rs"]
mod fields;
use fields::{at, client, edict_of, edict_to_prog, host, int_of, player};

#[inline(always)]
unsafe fn con(fmt: &core::ffi::CStr) {
    CON_Printf(PRINT_NORMAL, fmt.as_ptr());
}

#[inline(always)]
unsafe fn progs_have_siege() -> bool {
    let f = facts();
    *f.dm_mode == f.dm_siege && !(*f.g_def_losses).is_null()
}

unsafe fn no_cheats() -> bool {
    if *facts().allow_cheats == 0 {
        con(c"You must run the server with -cheats to enable this command.\n");
        return true;
    }
    false
}

/// SV_SetMaster_f: make a master server current.
unsafe extern "C" fn setmaster_f() {
    let f = facts();
    let mut data: [c_char; 2] = [0; 2];

    memset(f.master_adr.cast(), 0, f.max_masters as usize * NETADR_SIZE);

    let mut i: c_int = 1;
    while i < Cmd_Argc() {
        let none = strcmp(Cmd_Argv(i), c"none".as_ptr()) == 0;
        // #1179: the address past MAX_MASTERS was written past master_adr
        if i > f.max_masters && !none {
            CON_Printf(
                PRINT_NORMAL,
                c"Only %d master servers; ignoring the other %d.\n".as_ptr(),
                f.max_masters,
                Cmd_Argc() - i,
            );
            break;
        }
        if none {
            con(c"Setting nomaster mode.\n");
            return;
        }
        let adr = f.master_adr.wrapping_add((i - 1) as usize * NETADR_SIZE);
        if NET_StringToAdr(Cmd_Argv(i), adr.cast()) == 0 {
            con(c"Setting nomaster mode.\n");
            return;
        }
        if *at::<u16>(adr, NETADR_PORT) == 0 {
            *at::<u16>(adr, NETADR_PORT) = (f.port_master as u16).to_be();
        }

        CON_Printf(PRINT_NORMAL, c"Master server at %s\n".as_ptr(), NET_AdrToString(adr.cast()));

        con(c"Sending a ping.\n");

        data[0] = f.a2a_ping as c_char;
        data[1] = 0;
        NET_SendPacket(2, data.as_mut_ptr().cast(), adr.cast());
        i += 1;
    }

    *f.last_heartbeat = -99999.0;
}

/// SV_Quit_f.
unsafe extern "C" fn quit_f() {
    SV_FinalMessage(c"server shutdown\n".as_ptr());
    con(c"Shutting down.\n");
    SV_Shutdown();
    Sys_Quit();
}

/// SV_Logfile_f.
unsafe extern "C" fn logfile_f() {
    let f = facts();

    if !(*f.logfile).is_null() {
        con(c"File logging off.\n");
        fclose(*f.logfile);
        *f.logfile = ptr::null_mut();
        return;
    }

    let name = FS_MakePath(f.fs_userdir, ptr::null_mut(), c"hwsv.log".as_ptr());
    CON_Printf(PRINT_NORMAL, c"Logging text to %s.\n".as_ptr(), name);
    *f.logfile = Sys_fopen(name, c"w".as_ptr());
    if (*f.logfile).is_null() {
        con(c"Failed opening hwsv.log\n");
    } else {
        fflush(*f.logfile);
    }
}

/// SV_Fraglogfile_f.
unsafe extern "C" fn fraglogfile_f() {
    let f = facts();
    let mut name: [c_char; OSPATH_BUF] = [0; OSPATH_BUF];

    if !(*f.fraglogfile).is_null() {
        con(c"Frag file logging off.\n");
        fclose(*f.fraglogfile);
        *f.fraglogfile = ptr::null_mut();
        return;
    }

    // find an unused name
    let mut i: c_int = 0;
    let mut tail = [0; 16];
    while i < 1000 {
        q_snprintf(tail.as_mut_ptr(), tail.len(), c"frag_%i.log".as_ptr(), i);
        FS_MakePath_BUF(f.fs_userdir, ptr::null_mut(), name.as_mut_ptr(), f.max_ospath as usize, tail.as_ptr());
        *f.fraglogfile = Sys_fopen(name.as_ptr(), c"r".as_ptr());
        if (*f.fraglogfile).is_null() {
            // can't read it, so create this one
            *f.fraglogfile = Sys_fopen(name.as_ptr(), c"w".as_ptr());
            if (*f.fraglogfile).is_null() {
                i = 1000; // give error
            }
            break;
        }
        fclose(*f.fraglogfile);
        i += 1;
    }
    if i == 1000 {
        con(c"Can't open any logfiles.\n");
        *f.fraglogfile = ptr::null_mut();
        return;
    }

    CON_Printf(PRINT_NORMAL, c"Logging frags to %s.\n".as_ptr(), name.as_ptr());
    fflush(*f.fraglogfile);
}

/// SV_SetPlayer: host_client and sv_player to the player with userid
/// Cmd_Argv(1).
unsafe fn set_player() -> bool {
    let f = facts();
    let idnum = atoi(Cmd_Argv(1));

    for i in 0..f.max_clients {
        let cl = client(i);
        if int_of(cl, f.state_off) == 0 {
            continue;
        }
        if int_of(cl, f.userid) == idnum {
            *f.host_client = cl;
            *f.sv_player = edict_of(host());
            return true;
        }
    }
    CON_Printf(PRINT_NORMAL, c"Userid %i is not on the server\n".as_ptr(), idnum);
    false
}

/// SV_God_f.
unsafe extern "C" fn god_f() {
    let f = facts();
    if no_cheats() || !set_player() {
        return;
    }

    let flags = at::<c_float>(player(), f.v_flags);
    *flags = (cvt_c(*flags) ^ f.fl_godmode) as c_float;
    if cvt_c(*at::<c_float>(player(), f.v_flags)) & f.fl_godmode == 0 {
        SV_ClientPrintf(host(), f.print_high, c"godmode OFF\n".as_ptr());
    } else {
        SV_ClientPrintf(host(), f.print_high, c"godmode ON\n".as_ptr());
    }
}

/// SV_Noclip_f.
unsafe extern "C" fn noclip_f() {
    let f = facts();
    if no_cheats() || !set_player() {
        return;
    }

    let movetype = at::<c_float>(player(), f.v_movetype);
    if *movetype != f.movetype_noclip as c_float {
        *movetype = f.movetype_noclip as c_float;
        SV_ClientPrintf(host(), f.print_high, c"noclip ON\n".as_ptr());
    } else {
        *movetype = f.movetype_walk as c_float;
        SV_ClientPrintf(host(), f.print_high, c"noclip OFF\n".as_ptr());
    }
}

/// SV_Give_f.
unsafe extern "C" fn give_f() {
    let f = facts();
    if no_cheats() || !set_player() {
        return;
    }

    let t = Cmd_Argv(2);
    let v = atoi(Cmd_Argv(3));

    match *t as u8 {
        c @ b'2'..=b'9' => {
            let items = at::<c_float>(player(), f.v_items);
            *items = (cvt_c(*items) | f.it_shotgun << (c - b'2')) as c_float;
        }
        // s, n, r and c set Quake's ammo, commented out by Raven
        b'h' => *at::<c_float>(player(), f.v_health) = v as c_float,
        _ => {}
    }
}

/// SV_Map_f: map <levelname> [startspot].
unsafe extern "C" fn map_f() {
    if map().is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

unsafe fn map() -> VmResult<()> {
    let f = facts();
    let mut level: [c_char; QPATH_BUF] = [0; QPATH_BUF];
    let mut expanded: [c_char; QPATH_BUF] = [0; QPATH_BUF];
    let mut startspot_buf: [c_char; QPATH_BUF] = [0; QPATH_BUF];
    let qpath = f.max_qpath as usize;

    if Cmd_Argc() < 2 {
        con(c"map <levelname> : continue game on a new level\n");
        if *f.state == f.ss_active {
            CON_Printf(PRINT_NORMAL, c"Current level: %s [ %s ]\n".as_ptr(), SV_GetLevelname(), f.name);
        }
        return Ok(());
    }

    q_strlcpy(level.as_mut_ptr(), Cmd_Argv(1), qpath);
    let startspot = if Cmd_Argc() == 2 {
        ptr::null()
    } else {
        q_strlcpy(startspot_buf.as_mut_ptr(), Cmd_Argv(2), qpath);
        startspot_buf.as_ptr()
    };

    // check to make sure the level exists
    q_snprintf(expanded.as_mut_ptr(), qpath, c"maps/%s.bsp".as_ptr(), level.as_ptr());
    if FS_FileExists(expanded.as_ptr(), ptr::null_mut()) == 0 {
        CON_Printf(PRINT_NORMAL, c"Can't find %s\n".as_ptr(), expanded.as_ptr());
        return Ok(());
    }

    SV_BroadcastCommand(c"changing\n".as_ptr());
    send_messages_to_all()?;

    spawn_server(level.as_ptr(), startspot)?;

    SV_BroadcastCommand(c"reconnect\n".as_ptr());
    Ok(())
}

/// SV_Kick_f: kick a user off of the server.
unsafe extern "C" fn kick_f() {
    if kick().is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

unsafe fn kick() -> VmResult<()> {
    let f = facts();
    let uid = atoi(Cmd_Argv(1));

    for i in 0..f.max_clients {
        let cl = client(i);
        if int_of(cl, f.state_off) == 0 {
            continue;
        }
        if int_of(cl, f.userid) == uid {
            SV_BroadcastPrintf(f.print_high, c"%s was kicked\n".as_ptr(), at::<c_char>(cl, f.cl_name));
            // print directly, because the dropped client won't get the
            // SV_BroadcastPrintf message
            SV_ClientPrintf(cl, f.print_high, c"You were kicked from the game\n".as_ptr());
            // #1180: no ClientKill after the drop (it ran on sv_player)
            drop_client(cl)?;
            return Ok(());
        }
    }

    CON_Printf(PRINT_NORMAL, c"Couldn't find user number %i\n".as_ptr(), uid);
    Ok(())
}

/// SV_Smite_f.
unsafe extern "C" fn smite_f() {
    if smite().is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

unsafe fn smite() -> VmResult<()> {
    let f = facts();

    if (*f.g_smite_player).is_null() {
        // needs HW v0.15 progs
        return Ok(());
    }

    let uid = atoi(Cmd_Argv(1));

    for i in 0..f.max_clients {
        let cl = client(i);
        if int_of(cl, f.state_off) != f.cs_spawned {
            continue;
        }
        if int_of(cl, f.userid) == uid {
            if *at::<c_float>(cl, f.old_health) <= 0.0 {
                CON_Printf(PRINT_NORMAL, c"%s is already dead!\n".as_ptr(), at::<c_char>(cl, f.cl_name));
                return Ok(());
            }
            SV_BroadcastPrintf(f.print_high, c"%s was Smitten by GOD!\n".as_ptr(), at::<c_char>(cl, f.cl_name));

            let old_self = **f.g_self;

            **f.g_time = *f.time as c_float;
            **f.g_self = edict_to_prog(edict_of(cl));
            execute(**f.g_smite_player, c"SmitePlayer".as_ptr())?;

            **f.g_self = old_self;
            return Ok(());
        }
    }
    CON_Printf(PRINT_NORMAL, c"Couldn't find user number %i\n".as_ptr(), uid);
    Ok(())
}

/// `100.0 * drop_count / incoming_sequence`, status's drop percentage.
#[inline(always)]
unsafe fn drop_rate(cl: *mut u8) -> c_double {
    let f = facts();
    100.0 * int_of(cl, f.drop_count) as c_double / int_of(cl, f.incoming_sequence) as c_double
}

/// Print `16 - strlen(s)` spaces (none when s is longer).
unsafe fn pad16(s: *const c_char) {
    let l = 16usize.wrapping_sub(strlen(s)) as c_int;
    for _ in 0..l {
        con(c" ");
    }
}

/// SV_Status_f.
unsafe extern "C" fn status_f() {
    let f = facts();

    let mut cpu = (*f.latched_active + *f.latched_idle) as c_float;
    if cpu != 0.0 {
        cpu = (100.0 * *f.latched_active / cpu as c_double) as c_float;
    }
    let avg = (1000.0 * *f.latched_active / STATFRAMES as c_double) as c_float;
    let pak = *f.latched_packets as c_float / STATFRAMES as c_float;

    CON_Printf(PRINT_NORMAL, c"net address      : %s\n".as_ptr(), NET_AdrToString(f.local_adr.cast()));
    CON_Printf(PRINT_NORMAL, c"cpu utilization  : %3i%%\n".as_ptr(), cvt_c(cpu));
    CON_Printf(PRINT_NORMAL, c"avg response time: %i ms\n".as_ptr(), cvt_c(avg));
    CON_Printf(PRINT_NORMAL, c"packets/frame    : %5.2f\n".as_ptr(), pak as c_double);
    let t_limit = Cvar_VariableValue(c"timelimit".as_ptr());
    let f_limit = Cvar_VariableValue(c"fraglimit".as_ptr());
    if progs_have_siege() {
        // #1180: the seconds left as a clock, none past the limit
        let left = cvt_c_f64(floor((t_limit * 60.0) as c_double - *f.time)).max(0);
        CON_Printf(PRINT_NORMAL, c"timeleft         : %i:".as_ptr(), left / 60);
        CON_Printf(PRINT_NORMAL, c"%02i\n".as_ptr(), left % 60);
        CON_Printf(PRINT_NORMAL, c"deflosses        : %3i/%3i\n".as_ptr(),
                   cvt_c_f64(floor(**f.g_def_losses as c_double)), cvt_c_f64(floor(f_limit as c_double)));
        CON_Printf(PRINT_NORMAL, c"attlosses        : %3i/%3i\n".as_ptr(),
                   cvt_c_f64(floor(**f.g_att_losses as c_double)), cvt_c_f64(floor((f_limit * 2.0) as c_double)));
    } else {
        CON_Printf(PRINT_NORMAL, c"time             : %5.2f\n".as_ptr(), *f.time);
        CON_Printf(PRINT_NORMAL, c"timelimit        : %i\n".as_ptr(), cvt_c(t_limit));
        CON_Printf(PRINT_NORMAL, c"fraglimit        : %i\n".as_ptr(), cvt_c(f_limit));
    }

    // min fps lat drp
    if *f.redirected != f.rd_none {
        // most remote clients are 40 columns
        //           0123456789012345678901234567890123456789
        con(c"name               userid frags\n");
        con(c"  address          rate ping drop\n");
        con(c"  ---------------- ---- ---- -----\n");
        for i in 0..f.max_clients {
            let cl = client(i);
            if int_of(cl, f.state_off) == 0 {
                continue;
            }

            CON_Printf(PRINT_NORMAL, c"%-16.16s  ".as_ptr(), at::<c_char>(cl, f.cl_name));

            CON_Printf(PRINT_NORMAL, c"%6i %5i".as_ptr(), int_of(cl, f.userid),
                       cvt_c(*at::<c_float>(edict_of(cl), f.v_frags)));
            if int_of(cl, f.spectator) != 0 {
                con(c" (s)\n");
            } else {
                con(c"\n");
            }

            let s = NET_BaseAdrToString(cl.wrapping_add(f.remote_address).cast());
            CON_Printf(PRINT_NORMAL, c"  %-16.16s".as_ptr(), s);
            if int_of(cl, f.state_off) == f.cs_connected {
                con(c"CONNECTING\n");
                continue;
            }
            if int_of(cl, f.state_off) == f.cs_zombie {
                con(c"ZOMBIE\n");
                continue;
            }
            let rate = cvt_c(1000.0 * *at::<c_float>(cl, f.frame_rate));
            CON_Printf(PRINT_NORMAL, c"%4i %4i %5.2f\n".as_ptr(), rate, SV_CalcPing(cl), drop_rate(cl));
        }
    } else {
        con(c"frags userid address         name            rate ping drop  siege\n");
        con(c"----- ------ --------------- --------------- ---- ---- ----- -----\n");
        for i in 0..f.max_clients {
            let cl = client(i);
            if int_of(cl, f.state_off) == 0 {
                continue;
            }
            CON_Printf(PRINT_NORMAL, c"%5i %6i ".as_ptr(), cvt_c(*at::<c_float>(edict_of(cl), f.v_frags)),
                       int_of(cl, f.userid));

            let s = NET_BaseAdrToString(cl.wrapping_add(f.remote_address).cast());
            CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), s);
            pad16(s);

            let name = at::<c_char>(cl, f.cl_name);
            CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), name);
            pad16(name);
            if int_of(cl, f.state_off) == f.cs_connected {
                con(c"CONNECTING\n");
                continue;
            }
            if int_of(cl, f.state_off) == f.cs_zombie {
                con(c"ZOMBIE\n");
                continue;
            }
            let rate = cvt_c(1000.0 * *at::<c_float>(cl, f.frame_rate));
            CON_Printf(PRINT_NORMAL, c"%4i %4i %5.2f".as_ptr(), rate, SV_CalcPing(cl), drop_rate(cl));

            if int_of(cl, f.spectator) != 0 {
                con(c" (s)\n");
            } else {
                con(c" ");
                let class = int_of(cl, f.playerclass);
                con(if class == f.class_paladin {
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
                });
                let team = int_of(cl, f.siege_team);
                con(if team == f.st_defender {
                    c"D"
                } else if team == f.st_attacker {
                    c"A"
                } else {
                    c"?"
                });
                let flags2 = cvt_c(*at::<c_float>(cl, f.old_flags2));
                // defender of crown
                con(if flags2 & 65536 != 0 { c"D" } else { c"-" });
                // has siege key
                con(if flags2 & 524288 != 0 { c"K" } else { c"-" });
                con(c"\n");
            }
        }
    }
    con(c"\n");
}

/// SV_ConSay_f.
unsafe extern "C" fn consay_f() {
    let f = facts();
    let mut text: [c_char; SAY_SIZE] = [0; SAY_SIZE];
    let mut quoted = false;

    if Cmd_Argc() < 2 {
        return;
    }

    if progs_have_siege() {
        q_strlcpy(text.as_mut_ptr(), c"GOD SAYS: ".as_ptr(), SAY_SIZE);
    } else {
        q_strlcpy(text.as_mut_ptr(), c"ServerAdmin: ".as_ptr(), SAY_SIZE);
    }

    let mut p = Cmd_Args();

    if *p == b'"' as c_char {
        p = p.add(1);
        quoted = true;
    }

    q_strlcat(text.as_mut_ptr(), p, SAY_SIZE);
    let last = strlen(text.as_ptr()) - 1;
    // #1180: only a closing quote; the cut at 1023 bytes may have taken it
    if quoted && text[last] == b'"' as c_char {
        // remove trailing quotes
        text[last] = 0;
    }

    for j in 0..f.max_clients {
        let cl = client(j);
        if int_of(cl, f.state_off) != f.cs_spawned {
            continue;
        }
        SV_ClientPrintf(cl, f.print_chat, c"%s\n".as_ptr(), text.as_ptr());
    }
}

/// SV_Heartbeat_f.
unsafe extern "C" fn heartbeat_f() {
    *facts().last_heartbeat = -9999.0;
}

/// The checks serverinfo and localinfo share: true to go on and set.
unsafe fn info_args(title: &core::ffi::CStr, info: *const c_char, usage: &core::ffi::CStr) -> bool {
    if Cmd_Argc() == 1 {
        con(title);
        Info_Print(info);
        return false;
    }

    if Cmd_Argc() != 3 {
        con(usage);
        return false;
    }

    if *Cmd_Argv(1) == b'*' as c_char {
        con(c"Star variables cannot be changed.\n");
        return false;
    }
    true
}

/// SV_Serverinfo_f: examine or change the serverinfo string.
unsafe extern "C" fn serverinfo_f() {
    let f = facts();

    if !info_args(c"Server info settings:\n", f.info, c"usage: serverinfo [ <key> <value> ]\n") {
        return;
    }

    // if this is a cvar, change it too
    // #1180: Cvar_SetQuick honours CVAR_ROM and CVAR_LOCKED, sets `integer`
    // and runs the callback; the key gets whatever value the cvar kept
    let var = Cvar_FindVar(Cmd_Argv(1));
    let value = if var.is_null() {
        Cmd_Argv(2)
    } else {
        Cvar_SetQuick(var, Cmd_Argv(2));
        *at::<*const c_char>(var.cast(), f.cvar_string)
    };
    Info_SetValueForKey(f.info, Cmd_Argv(1), value, f.max_serverinfo as usize);

    SV_BroadcastCommand(c"fullserverinfo \"%s\"\n".as_ptr(), f.info);
}

/// SV_Localinfo_f: examine or change the localinfo string.
unsafe extern "C" fn localinfo_f() {
    let f = facts();

    if !info_args(c"Local info settings:\n", f.localinfo, c"usage: localinfo [ <key> <value> ]\n") {
        return;
    }
    Info_SetValueForKey(f.localinfo, Cmd_Argv(1), Cmd_Argv(2), f.max_localinfo as usize);
}

/// SV_User_f: examine a user's info string.
unsafe extern "C" fn user_f() {
    let f = facts();

    if Cmd_Argc() != 2 {
        con(c"Usage: info <userid>\n");
        return;
    }

    if !set_player() {
        return;
    }

    Info_Print(host().wrapping_add(f.userinfo).cast());
}

/// SV_Gamedir: sets the fake *gamedir to a different directory.
unsafe extern "C" fn sv_gamedir() {
    let f = facts();

    if Cmd_Argc() == 1 {
        CON_Printf(PRINT_NORMAL, c"Current *gamedir: %s\n".as_ptr(), Info_ValueForKey(f.info, c"*gamedir".as_ptr()));
        return;
    }

    if Cmd_Argc() != 2 {
        con(c"Usage: sv_gamedir <newgamedir>\n");
        return;
    }

    let dir = Cmd_Argv(1);
    if !strstr(dir, c"..".as_ptr()).is_null()
        || !strstr(dir, c"/".as_ptr()).is_null()
        || !strstr(dir, c"\\".as_ptr()).is_null()
        || !strstr(dir, c":".as_ptr()).is_null()
    {
        con(c"gamedir should be a single directory name, not a path\n");
        return;
    }

    Info_SetValueForStarKey(f.info, c"*gamedir".as_ptr(), dir, f.max_serverinfo as usize);
}

/// SV_Floodprot_f.
unsafe extern "C" fn floodprot_f() {
    let f = facts();

    if Cmd_Argc() == 1 {
        if *f.fp_messages != 0 {
            CON_Printf(PRINT_NORMAL,
                       c"Current floodprot settings: \nAfter %d msgs per %d seconds, silence for %d seconds\n".as_ptr(),
                       *f.fp_messages, *f.fp_persecond, *f.fp_secondsdead);
            return;
        }
        // #1180: not the usage as well
        con(c"No floodprots enabled.\n");
        return;
    }

    if Cmd_Argc() != 4 {
        con(c"Usage: floodprot <# of messages> <per # of seconds> <seconds to silence>\n");
        con(c"Use floodprotmsg to set a custom message to say to the flooder.\n");
        return;
    }

    let arg1 = atoi(Cmd_Argv(1));
    let arg2 = atoi(Cmd_Argv(2));
    let arg3 = atoi(Cmd_Argv(3));

    if arg1 <= 0 || arg2 <= 0 || arg3 <= 0 {
        con(c"All values must be positive numbers\n");
        return;
    }

    if arg1 > 10 {
        con(c"Can only track up to 10 messages.\n");
        return;
    }

    *f.fp_messages = arg1;
    *f.fp_persecond = arg2;
    *f.fp_secondsdead = arg3;
}

/// SV_Floodprotmsg_f.
unsafe extern "C" fn floodprotmsg_f() {
    let f = facts();

    if Cmd_Argc() == 1 {
        CON_Printf(PRINT_NORMAL, c"Current msg: %s\n".as_ptr(), f.fp_msg);
        return;
    } else if Cmd_Argc() != 2 {
        con(c"Usage: floodprotmsg \"<message>\"\n");
        return;
    }
    q_snprintf(f.fp_msg, FP_MSG_SIZE, c"%s".as_ptr(), Cmd_Argv(1));
}

/// SV_Gamedir_f: sets the gamedir and path to a different directory.
unsafe extern "C" fn gamedir_f() {
    if Cmd_Argc() == 1 {
        CON_Printf(PRINT_NORMAL, c"Current gamedir: %s\n".as_ptr(), FS_GetGamedir());
        return;
    }

    if Cmd_Argc() != 2 {
        con(c"Usage: gamedir <newdir>\n");
        return;
    }

    FS_Gamedir(Cmd_Argv(1)); // also sets *gamedir
}

/// SV_Restart_f (#1149): the progs' single-player respawn asks for it; stock
/// HexenWorld servers have nothing to give, so this does nothing, quietly.
unsafe extern "C" fn restart_f() {}

// The harness command dispatcher receives the same registered pointers as
// the live engine. Only commands capable of entering QC need checked bodies.
#[cfg(feature = "vm_callbacks")]
#[no_mangle]
pub unsafe extern "C" fn SV_TryOperatorCommand(command: unsafe extern "C" fn()) -> c_int {
    let result = if core::ptr::fn_addr_eq(command, map_f as unsafe extern "C" fn()) {
        map()
    } else if core::ptr::fn_addr_eq(command, kick_f as unsafe extern "C" fn()) {
        kick()
    } else if core::ptr::fn_addr_eq(command, smite_f as unsafe extern "C" fn()) {
        smite()
    } else {
        command();
        Ok(())
    };
    result.is_err() as c_int
}

/// SV_InitOperatorCommands.
#[no_mangle]
pub unsafe extern "C" fn SV_InitOperatorCommands() {
    let f = facts();

    if COM_CheckParm(c"-cheats".as_ptr()) != 0 {
        *f.allow_cheats = 1;
        Info_SetValueForStarKey(f.info, c"*cheats".as_ptr(), c"ON".as_ptr(), f.max_serverinfo as usize);
    }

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

/// The layout check the harness makes against sv_ccmds_hw_target.c.
#[no_mangle]
pub extern "C" fn SvCcmdsHw_RustFactsSize() -> usize {
    core::mem::size_of::<TargetFacts>()
}
