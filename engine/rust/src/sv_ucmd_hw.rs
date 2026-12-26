// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld's client string commands and client message execution, from
// engine/hexenworld/server/sv_user.c (#1151, Phase 7 of #294): SV_New_f,
// the model and sound lists (classic and chunked), SV_PreSpawn_f,
// SV_Spawn_f, SV_SpawnSpectator, SV_Begin_f, the downloads, say and
// say_team, pings, kill, drop, ptrack, rate, msg, setinfo, serverinfo,
// SV_ExecuteUserCommand, SV_ExecuteClientMessage and SV_UserInit.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// hwsv only.  sv_user.c keeps sv_player, its four cvars, the roll cvar
// pointers and the pmove area walk. A clc_move runs sv_user_hw.rs's replay
// directly when it is linked. Layouts, globals and constants come from
// engine/rust/sv_ucmd_hw_target.c.  The C is frozen in
// engine/rust/sv_ucmd_hw/tests/original.c; the differential harness beside
// it holds this module to it byte for byte.
//
// C SEMANTICS KEPT
//
//   * host_client and sv_player are the C globals, re-read after every
//     engine call, as the C re-reads them: QuakeC runs inside begin and
//     kill, and a string command runs inside SV_ExecuteClientMessage's loop.
//   * #964: a full sound precache has no NULL terminator.  The classic list
//     stops at MAX_SOUNDS and the chunked list at MAX_SOUNDS - 1 entries,
//     as the C does.
//   * #1161 (fixed in both the port and its oracle): prespawn rejects a
//     negative index, and download lowercases the name before the policy
//     checks and compares all seven bytes of "models/".
//
// INHERITED C BUGS (#61: kept, reported, not fixed here)
//
//   * The classic modellist loop never advances its counter, so it stops
//     only at a NULL: with a full model precache it walks off the end of
//     sv.model_precache into sv.sound_precache (whose first entry is the
//     spawn dummy, "").  The port walks the same memory.
//   * begin marks the client spawned before the spawncount check, so a
//     begin from a different level calls SV_New_f, which then returns at
//     once (the client is "spawned"), and nothing is sent.
//   * SV_ExecuteClientMessage keeps reading a dropped client's message
//     after "drop".
//
// THE FLOATS
//
//   * Float to int conversions (the four level stats, flood protection's
//     `lockedtill - realtime`, and `1.0 / rate + 0.5`) go through cvt_c and
//     cvt_c_f64, the x86 cvttss2si / cvttsd2si result: NaN and anything past the
//     int range is INT_MIN.  The harness feeds each NaN, both infinities,
//     3e9, -3e9 and 2^31.
//   * The comparisons are the C source's in IEEE.  The engine compiles the
//     C with -O2 -ffast-math, under which GCC drops the unordered check from
//     float comparisons, so a NaN may compare true.  kill's
//     `health <= 0 && deadflag != DEAD_NO', say's `realtime < lockedtill',
//     the flood window test and the siege skin test (`skin == 102') can
//     therefore come out the other way on a NaN in the shipped C.  The port
//     takes the IEEE reading, as sv_send_hw and sv_spawn_hw do.
//     run_diff_harness.sh builds a second, -ffast-math copy of the oracle
//     and counts it against the Rust, failing on any difference in a case
//     that drew no NaN.  Over the default 6,000 seeds 1 of the 3,017 cases
//     that drew a NaN differs (say_team's siege skin test; kill's health
//     and deadflag test differs the same way on other seeds), and none of
//     the 3,040 finite cases or the 3,040 with infinities and no NaN.
//   * Undefined in the C, and the port gives what GCC on x86 gives: the
//     float conversions above, the download percentage's
//     `downloadcount * 100' overflowing (wraps), and FS_OpenFile's long
//     truncated to the int downloadsize.
//
// DEPARTURE, UNDEFINED BEHAVIOUR ONLY
//
//   * nextdl with downloadsize below downloadcount (only a negative int
//     size, a file of 2 GB or more): the C passes the negative count to
//     fread as a size_t and overruns its 1024-byte stack buffer.  The port
//     aborts instead.  So does `INT_MIN / -1' in the percentage, which traps
//     (SIGFPE) in the C.

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void, CStr};
use core::ptr;

use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::msg_io::{
    msg_badread, MSG_ReadByte, MSG_ReadCoord, MSG_ReadString, MSG_ReadUsercmd, MSG_WriteByte,
    MSG_WriteFloat, MSG_WriteLong, MSG_WriteShort, MSG_WriteString, UsercmdC,
};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};
use crate::vm_callback::{execute, VmResult};

/// sv_ucmd_hw_target.c's `sv_ucmd_hw_facts_t`, field for field.
#[repr(C)]
struct TargetFacts {
    clients: *mut u8,
    host_client: *mut *mut u8,
    sv_player: *mut *mut u8,
    edicts: *const *mut u8,
    realtime: *const c_double,
    time: *const c_double,
    spawncount: *const c_int,
    info: *mut c_char,
    model_precache: *const *const c_char,
    sound_precache: *const *const c_char,
    lightstyles: *const *const c_char,
    num_signon: *const c_int,
    signon_sizes: *const c_int,
    signon_buffers: *const u8,
    signon_stride: usize,
    midi_name: *const c_char,
    cd_track: *const u8,
    num_edicts: *const c_int,
    effects: *const u8,
    effect_size: usize,
    movevars: *const c_float,
    progs: *const *const u8,
    entityfields: usize,
    g_total_secrets: *const *mut c_float,
    g_total_monsters: *const *mut c_float,
    g_found_secrets: *const *mut c_float,
    g_killed_monsters: *const *mut c_float,
    g_time: *const *mut c_float,
    g_self: *const *mut c_int,
    g_parm: *const *mut c_float,
    g_client_connect: *const *mut c_int,
    g_put_client_in_server: *const *mut c_int,
    g_client_kill: *const *mut c_int,
    g_def_losses: *const *mut c_float,
    spectator_connect: *const c_int,
    rollspeed: *mut c_void,
    rollangle: *mut c_void,
    spectalk: *mut c_void,
    allowtaunts: *mut c_void,
    spectalk_integer: *const c_int,
    allowtaunts_integer: *const c_int,
    dm_mode: *const c_int,
    allow_download: *const c_int,
    allow_skins: *const c_int,
    allow_models: *const c_int,
    allow_sounds: *const c_int,
    allow_maps: *const c_int,
    maxspeed: *const c_float,
    fp_messages: *const c_int,
    fp_persecond: *const c_int,
    fp_secondsdead: *const c_int,
    fp_msg: *const c_char,
    file_from_pak: *const c_int,
    client_size: usize,
    state: usize,
    protocol: usize,
    spectator: usize,
    sendinfo: usize,
    portals: usize,
    userinfo: usize,
    localtime: usize,
    cl_maxspeed: usize,
    entgravity: usize,
    edict: usize,
    name: usize,
    siege_team: usize,
    next_playerclass: usize,
    messagelevel: usize,
    connection_started: usize,
    send_message: usize,
    spawn_parms: usize,
    stats: usize,
    stats_size: usize,
    frames: usize,
    frame_size: usize,
    senttime: usize,
    ping_time: usize,
    download: usize,
    downloadsize: usize,
    downloadcount: usize,
    spec_track: usize,
    whensaid: usize,
    whensaidhead: usize,
    lockedtill: usize,
    delta_sequence: usize,
    message: usize,
    frame_latency: usize,
    frame_rate: usize,
    drop_count: usize,
    good_count: usize,
    rate: usize,
    incoming_sequence: usize,
    incoming_acknowledged: usize,
    outgoing_sequence: usize,
    send_all_v: usize,
    v_entvars: usize,
    v_colormap: usize,
    v_team: usize,
    v_siege_team: usize,
    v_netname: usize,
    v_next_playerclass: usize,
    v_has_portals: usize,
    v_origin: usize,
    v_view_ofs: usize,
    v_classname: usize,
    v_health: usize,
    v_deadflag: usize,
    v_skin: usize,
    v_inventory: usize,
    connected: c_int,
    spawned: c_int,
    protocol_ext: c_int,
    max_sounds: c_int,
    max_models: c_int,
    max_datagram: c_int,
    max_clients: c_int,
    max_lightstyles: c_int,
    spawn_parms_count: c_int,
    max_effects: c_int,
    update_mask: c_int,
    max_ospath: c_int,
    max_info_string: c_int,
    dm_siege: c_int,
    dead_no: c_int,
    print_high: c_int,
    print_chat: c_int,
    print_sound: c_int,
    rd_client: c_int,
    svc_serverdata: c_int,
    svc_cdtrack: c_int,
    svc_midi_name: c_int,
    svc_stufftext: c_int,
    svc_soundlist: c_int,
    svc_modellist: c_int,
    svc_lightstyle: c_int,
    svc_updatestatlong: c_int,
    svc_download: c_int,
    svc_updateping: c_int,
    stat_totalsecrets: c_int,
    stat_totalmonsters: c_int,
    stat_secrets: c_int,
    stat_monsters: c_int,
    clc_nop: c_int,
    clc_move: c_int,
    clc_stringcmd: c_int,
    clc_delta: c_int,
    clc_tmove: c_int,
    clc_inv_select: c_int,
    clc_get_effect: c_int,
}

/// client_t's name[32], pinned by sv_ucmd_hw_target.c.
const NAME_SIZE: usize = 32;
/// At least MAX_OSPATH, pinned by sv_ucmd_hw_target.c.
const OSPATH_BUF: usize = 4096;
const PRINT_NORMAL: c_uint = 0;
const PRINT_TERMONLY: c_uint = 1;

#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_Argc, Cmd_Args, Cmd_Argv, Cmd_TokenizeString};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_Argc() -> c_int;
    fn Cmd_Args() -> *const c_char;
    fn Cmd_Argv(arg: c_int) -> *const c_char;
    fn Cmd_TokenizeString(text: *const c_char);
}
#[cfg(feature = "cvar")]
use crate::cvar::Cvar_RegisterVariable;
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_RegisterVariable(variable: *mut c_void);
}
#[cfg(feature = "info_str")]
use crate::info_str::{Info_Print, Info_SetValueForKey, Info_ValueForKey};
#[cfg(not(feature = "info_str"))]
extern "C" {
    fn Info_Print(s: *const c_char);
    fn Info_SetValueForKey(s: *mut c_char, key: *const c_char, value: *const c_char, maxsize: usize);
    fn Info_ValueForKey(s: *const c_char, key: *const c_char) -> *const c_char;
}
#[cfg(feature = "quakefs")]
use crate::quakefs::FS_OpenFile;
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_OpenFile(filename: *const c_char, file: *mut *mut c_void, path_id: *mut c_uint) -> core::ffi::c_long;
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
use crate::sv_main_hw::{SV_CalcPing, SV_ExtractFromUserinfo, SV_FullClientUpdate};
#[cfg(not(feature = "sv_main_hw"))]
extern "C" {
    fn SV_CalcPing(cl: *mut u8) -> c_int;
    fn SV_ExtractFromUserinfo(cl: *mut u8);
    fn SV_FullClientUpdate(client: *mut u8, buf: *mut SizeBufC);
}
#[cfg(feature = "sv_redirect_hw")]
use crate::sv_redirect_hw::SV_BeginRedirect;
#[cfg(not(feature = "sv_redirect_hw"))]
extern "C" {
    fn SV_BeginRedirect(rd: c_int);
}
#[cfg(feature = "sv_spawn_hw")]
use crate::sv_spawn_hw::SV_GetLevelname;
#[cfg(not(feature = "sv_spawn_hw"))]
extern "C" {
    fn SV_GetLevelname() -> *const c_char;
}

crate::vm_import!(feature = "sv_main_hw", sv_main_hw::drop_client,
    SV_DropClient, SV_TryDropClient, (drop: *mut u8));
crate::vm_import!(feature = "sv_user_hw", sv_user_hw::replay_commands,
    SV_ReplayCommands, SV_TryReplayCommands, (cl: *mut u8, oldest: *const UsercmdC, oldcmd: *const UsercmdC, newcmd: *const UsercmdC));

extern "C" {
    static SvUcmdHw_TargetFacts: TargetFacts;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn SV_ClientPrintf(cl: *mut u8, level: c_int, fmt: *const c_char, ...);
    fn SV_BroadcastPrintf(level: c_int, fmt: *const c_char, ...);
    fn va(format: *const c_char, ...) -> *mut c_char;
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
    fn NUM_FOR_EDICT(e: *mut u8) -> c_int;
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn PR_SetEngineString(s: *const c_char) -> c_int;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut c_float;
    fn SV_EndRedirect();
    #[cfg(not(feature = "world_link"))]
    fn SV_LinkEdict(ent: *mut u8, touch_triggers: c_int);
    #[cfg(not(feature = "vm_callbacks"))]
    fn SV_SendEffect(sb: *mut SizeBufC, idx: c_int);
    #[cfg(feature = "vm_callbacks")]
    fn SV_TrySendEffect(sb: *mut SizeBufC, idx: c_int) -> c_int;
    fn fread(ptr: *mut c_void, size: usize, nmemb: usize, stream: *mut c_void) -> usize;
    fn fclose(stream: *mut c_void) -> c_int;
    fn atoi(s: *const c_char) -> c_int;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn strlen(s: *const c_char) -> usize;
    fn memset(s: *mut c_void, c: c_int, n: usize) -> *mut c_void;
    fn abort() -> !;
}

#[inline(always)]
unsafe fn facts() -> &'static TargetFacts {
    &*ptr::addr_of!(SvUcmdHw_TargetFacts)
}

#[path = "sv_command_fields_hw.rs"]
mod fields;
use fields::{at, client, edict_of, edict_to_prog, host, int_of, player};

#[inline(always)]
unsafe fn message(cl: *mut u8) -> *mut SizeBufC {
    at(cl, facts().message)
}

/// `atoi (Cmd_Argv (n))`
#[inline(always)]
unsafe fn arg_int(n: c_int) -> c_int {
    atoi(Cmd_Argv(n))
}

/// The client's message, written to through the live host_client.
#[inline(always)]
unsafe fn out() -> *mut SizeBufC {
    message(host())
}

/// The same-level check every signon command makes: false after the
/// "from different level" restart.
unsafe fn same_level(func: &CStr) -> bool {
    if arg_int(1) != *facts().spawncount {
        CON_Printf(PRINT_NORMAL, c"%s from different level\n".as_ptr(), func.as_ptr());
        new_f();
        return false;
    }
    true
}

/// Sends the first message from the server to a connected client.  This
/// will be sent on the initial connection and upon each server load.
unsafe fn new_f() {
    let f = facts();
    let hc = host();
    if int_of(hc, f.state) == f.spawned {
        return;
    }
    *at::<c_int>(hc, f.state) = f.connected;
    *at::<c_double>(hc, f.connection_started) = *f.realtime;
    // send the info about the new client to all connected clients
    *at::<c_int>(hc, f.sendinfo) = 1;

    let mut gamedir = Info_ValueForKey(f.info, c"*gamedir".as_ptr());
    if *gamedir == 0 {
        gamedir = c"hw".as_ptr();
    }

    // send the serverdata
    MSG_WriteByte(out(), f.svc_serverdata);
    MSG_WriteLong(out(), int_of(host(), f.protocol));
    MSG_WriteLong(out(), *f.spawncount);
    MSG_WriteString(out(), gamedir);

    let hc = host();
    let mut playernum = NUM_FOR_EDICT(edict_of(hc)) - 1;
    if int_of(host(), f.spectator) != 0 {
        playernum |= 128;
    }
    MSG_WriteByte(out(), playernum);

    // send full levelname
    let levelname = SV_GetLevelname();
    MSG_WriteString(out(), levelname);

    // send the movevars
    for i in 0..10 {
        MSG_WriteFloat(out(), *f.movevars.add(i));
    }

    // send music
    MSG_WriteByte(out(), f.svc_cdtrack);
    MSG_WriteByte(out(), *f.cd_track as c_int);

    MSG_WriteByte(out(), f.svc_midi_name);
    MSG_WriteString(out(), f.midi_name);

    // send server info string
    MSG_WriteByte(out(), f.svc_stufftext);
    let text = va(c"fullserverinfo \"%s\"\n".as_ptr(), f.info);
    MSG_WriteString(out(), text);
}

/// The chunked model or sound list of protocol 26 and later.
unsafe fn list_chunks(list: *const *const c_char, max: c_int, svc: c_int, kind: &CStr, func: &CStr) {
    let f = facts();
    if int_of(host(), f.state) != f.connected {
        CON_Printf(PRINT_NORMAL, c"%s not valid -- already spawned\n".as_ptr(), kind.as_ptr());
        return;
    }
    // handle the case of a level changing while a client was connecting
    if arg_int(1) != *f.spawncount {
        CON_Printf(PRINT_NORMAL, c"%s from different level\n".as_ptr(), func.as_ptr());
        new_f();
        return;
    }

    // unsigned in the C: a negative index is past the end too
    let mut n = arg_int(2) as c_uint;
    let last = (max - 1) as c_uint;
    if n >= last {
        CON_Printf(PRINT_NORMAL, c"%s: Invalid %s index\n".as_ptr(), func.as_ptr(), kind.as_ptr());
        new_f();
        return;
    }

    MSG_WriteByte(out(), svc);
    MSG_WriteLong(out(), n as c_int);
    let mut s = list.add(1 + n as usize);
    while n < last && !(*s).is_null() && (*out()).cursize < f.max_datagram / 2 {
        MSG_WriteString(out(), *s);
        s = s.add(1);
        n += 1;
    }

    MSG_WriteByte(out(), 0);

    // next msg
    if n < last && !(*s).is_null() {
        MSG_WriteLong(out(), n as c_int);
    } else {
        MSG_WriteLong(out(), 0);
    }
}

unsafe fn soundlist_f() {
    let f = facts();
    if int_of(host(), f.protocol) >= f.protocol_ext {
        list_chunks(f.sound_precache, f.max_sounds, f.svc_soundlist, c"soundlist", c"SV_Soundlist_f");
        return;
    }
    if int_of(host(), f.state) != f.connected {
        CON_Printf(PRINT_NORMAL, c"soundlist not valid -- already spawned\n".as_ptr());
        return;
    }
    if !same_level(c"SV_Soundlist_f") {
        return;
    }

    MSG_WriteByte(out(), f.svc_soundlist);
    // A full precache has no trailing NULL (#964).
    let mut i = 1;
    while i < f.max_sounds && !(*f.sound_precache.add(i as usize)).is_null() {
        MSG_WriteString(out(), *f.sound_precache.add(i as usize));
        i += 1;
    }
    MSG_WriteByte(out(), 0);
}

unsafe fn modellist_f() {
    let f = facts();
    if int_of(host(), f.protocol) >= f.protocol_ext {
        list_chunks(f.model_precache, f.max_models, f.svc_modellist, c"modellist", c"SV_Modellist_f");
        return;
    }
    if int_of(host(), f.state) != f.connected {
        CON_Printf(PRINT_NORMAL, c"modellist not valid -- already spawned\n".as_ptr());
        return;
    }
    if !same_level(c"SV_Modellist_f") {
        return;
    }

    MSG_WriteByte(out(), f.svc_modellist);
    // The C's `i < MAX_MODELS` never fails: i stays 1.  Only a NULL stops
    // the walk, past the array when the precache is full (see the header).
    let mut s = f.model_precache.wrapping_add(1);
    while !(*s).is_null() {
        MSG_WriteString(out(), *s);
        s = s.wrapping_add(1);
    }
    MSG_WriteByte(out(), 0);
}

unsafe fn prespawn_f() {
    let f = facts();
    if int_of(host(), f.state) != f.connected {
        CON_Printf(PRINT_NORMAL, c"prespawn not valid -- already spawned\n".as_ptr());
        return;
    }
    if !same_level(c"SV_PreSpawn_f") {
        return;
    }

    let mut buf = arg_int(2);
    // #1161: a negative index read before both signon arrays.
    if buf < 0 || buf >= *f.num_signon {
        buf = 0;
    }
    let data = f.signon_buffers.wrapping_offset(buf as isize * f.signon_stride as isize);
    let size = *f.signon_sizes.wrapping_offset(buf as isize);
    SZ_Write(out(), data.cast(), size);

    buf += 1;
    MSG_WriteByte(out(), f.svc_stufftext);
    let text = if buf == *f.num_signon {
        // all done prespawning
        va(c"cmd spawn %i\n".as_ptr(), *f.spawncount)
    } else {
        // need to prespawn more
        va(c"cmd prespawn %i %i\n".as_ptr(), *f.spawncount, buf)
    };
    MSG_WriteString(out(), text);
}

unsafe fn spawn_f() {
    let f = facts();
    if int_of(host(), f.state) != f.connected {
        CON_Printf(PRINT_NORMAL, c"Spawn not valid -- already spawned\n".as_ptr());
        return;
    }
    if !same_level(c"SV_Spawn_f") {
        return;
    }

    // set up the edict
    let ent = edict_of(host());
    let fields = *at::<c_int>((*f.progs).cast_mut(), f.entityfields);
    memset(ent.add(f.v_entvars).cast(), 0, fields.wrapping_mul(4) as isize as usize);
    *at::<c_float>(ent, f.v_colormap) = NUM_FOR_EDICT(ent) as c_float;
    if *f.dm_mode == f.dm_siege && !(*f.g_def_losses).is_null() {
        *at::<c_float>(ent, f.v_team) = *at::<c_float>(ent, f.v_siege_team);
    } else {
        *at::<c_float>(ent, f.v_team) = 0.0;
    }

    *at::<c_int>(ent, f.v_netname) = PR_SetEngineString(at::<c_char>(host(), f.name));
    *at::<c_float>(ent, f.v_next_playerclass) = int_of(host(), f.next_playerclass) as c_float;
    *at::<c_float>(ent, f.v_has_portals) = int_of(host(), f.portals) as c_float;

    *at::<c_float>(host(), f.entgravity) = 1.0;
    let val = GetEdictFieldValue(ent, c"gravity".as_ptr());
    if !val.is_null() {
        *val = 1.0;
    }
    *at::<c_float>(host(), f.cl_maxspeed) = *f.maxspeed;
    let val = GetEdictFieldValue(ent, c"maxspeed".as_ptr());
    if !val.is_null() {
        *val = *f.maxspeed;
    }

    // send all current names, colors, and frag counts
    SZ_Clear(out());

    // send current status of all other players
    for i in 0..f.max_clients {
        SV_FullClientUpdate(client(i), out());
    }

    // send all current light styles
    for i in 0..f.max_lightstyles {
        MSG_WriteByte(out(), f.svc_lightstyle);
        MSG_WriteByte(out(), i as i8 as c_int);
        MSG_WriteString(out(), *f.lightstyles.add(i as usize));
    }

    // force stats to be updated
    memset(at(host(), f.stats), 0, f.stats_size);

    for (stat, global) in [
        (f.stat_totalsecrets, f.g_total_secrets),
        (f.stat_totalmonsters, f.g_total_monsters),
        (f.stat_secrets, f.g_found_secrets),
        (f.stat_monsters, f.g_killed_monsters),
    ] {
        MSG_WriteByte(out(), f.svc_updatestatlong);
        MSG_WriteByte(out(), stat);
        MSG_WriteLong(out(), cvt_c(**global));
    }

    // get the client to check and download skins
    // when that is completed, a begin command will be issued
    MSG_WriteByte(out(), f.svc_stufftext);
    let text = va(c"skins\n".as_ptr());
    MSG_WriteString(out(), text);
}

unsafe fn spawn_spectator() {
    let f = facts();
    for i in 0..3 {
        *at::<c_float>(player(), f.v_origin).add(i) = 0.0;
    }
    for i in 0..3 {
        *at::<c_float>(player(), f.v_view_ofs).add(i) = 0.0;
    }
    *at::<c_float>(player(), f.v_view_ofs).add(2) = 22.0;

    // search for an info_playerstart to spawn the spectator at
    let mut i = f.max_clients - 1;
    while i < *f.num_edicts {
        let e = EDICT_NUM(i);
        if strcmp(PR_GetString(*at::<c_int>(e, f.v_classname)), c"info_player_start".as_ptr()) == 0 {
            for k in 0..3 {
                *at::<c_float>(player(), f.v_origin).add(k) = *at::<c_float>(e, f.v_origin).add(k);
            }
            return;
        }
        i += 1;
    }
}

/// Copy spawn parms out of the client_t, as both begin paths do.
unsafe fn copy_parms() {
    let f = facts();
    for i in 0..f.spawn_parms_count as usize {
        *(*f.g_parm).add(i) = *at::<c_float>(host(), f.spawn_parms).add(i);
    }
}

/// Set time and self and run the QuakeC function the global names, read
/// after both stores as the C reads it.
unsafe fn run_qc(func: *const *mut c_int, name: &CStr) -> VmResult<()> {
    let f = facts();
    **f.g_time = *f.time as c_float;
    **f.g_self = edict_to_prog(player());
    execute(**func, name.as_ptr())?;
    Ok(())
}

unsafe fn begin_f() -> VmResult<()> {
    let f = facts();
    *at::<c_int>(host(), f.state) = f.spawned;

    // handle the case of a level changing while a client was connecting
    if !same_level(c"SV_Begin_f") {
        return Ok(());
    }

    if int_of(host(), f.spectator) != 0 {
        spawn_spectator();
        if *f.spectator_connect != 0 {
            copy_parms();
            // call the spawn function
            **f.g_time = *f.time as c_float;
            **f.g_self = edict_to_prog(player());
            execute(*f.spectator_connect, c"SpectatorConnect".as_ptr())?;
        }
    } else {
        copy_parms();
        *at::<c_int>(host(), f.send_all_v) = 1;
        // call the spawn function
        run_qc(f.g_client_connect, c"ClientConnect")?;
        // actually spawn the player
        run_qc(f.g_put_client_in_server, c"PutClientInServer")?;
    }

    // clear the net statistics, because connecting gives a bogus picture
    let hc = host();
    *at::<c_float>(hc, f.frame_latency) = 0.0;
    *at::<c_float>(hc, f.frame_rate) = 0.0;
    *at::<c_int>(hc, f.drop_count) = 0;
    *at::<c_int>(hc, f.good_count) = 0;
    Ok(())
}

unsafe fn next_download_f() {
    let f = facts();
    let hc = host();
    let download = at::<*mut c_void>(hc, f.download);
    if (*download).is_null() {
        return;
    }

    let mut buffer = [0u8; 1024];
    let mut r = int_of(hc, f.downloadsize).wrapping_sub(int_of(hc, f.downloadcount));
    if r > 1024 {
        r = 1024;
    }
    if r < 0 {
        // the C's fread would overrun its buffer (see the header)
        abort();
    }
    r = fread(buffer.as_mut_ptr().cast(), 1, r as usize, *download) as c_int;
    MSG_WriteByte(out(), f.svc_download);
    MSG_WriteShort(out(), r);

    let hc = host();
    let count = int_of(hc, f.downloadcount).wrapping_add(r);
    *at::<c_int>(hc, f.downloadcount) = count;
    let mut size = int_of(hc, f.downloadsize);
    if size == 0 {
        size = 1;
    }
    // panics, and so aborts, on INT_MIN / -1 where the C traps
    let percent = count.wrapping_mul(100) / size;
    MSG_WriteByte(out(), percent);
    SZ_Write(out(), buffer.as_ptr().cast(), r);

    let hc = host();
    if int_of(hc, f.downloadcount) != int_of(hc, f.downloadsize) {
        return;
    }
    fclose(*at::<*mut c_void>(hc, f.download));
    *at::<*mut c_void>(host(), f.download) = ptr::null_mut();
}

fn starts_with(name: &[u8], prefix: &[u8]) -> bool {
    name.len() >= prefix.len() && &name[..prefix.len()] == prefix
}

unsafe fn refuse_download() {
    let f = facts();
    MSG_WriteByte(out(), f.svc_download);
    MSG_WriteShort(out(), -1);
    MSG_WriteByte(out(), 0);
}

unsafe fn begin_download_f() {
    let f = facts();
    let mut buffer = [0u8; OSPATH_BUF];
    q_strlcpy(buffer.as_mut_ptr().cast(), Cmd_Argv(1), f.max_ospath as usize);
    let len = strlen(buffer.as_ptr().cast());
    let name = &mut buffer[..len];
    // #1161: lowercase (for case sensitive file systems) before the policy
    // checks, so "MAPS/x.bsp" is subject to allow_download_maps.
    name.make_ascii_lowercase();
    let bytes: &[u8] = name;

    // hacked by zoid to allow more conrol over download
    // first off, no .. or global allow check
    if bytes.windows(2).any(|w| w == b"..")
        || *f.allow_download == 0
        // leading dot is no good
        || bytes.first() == Some(&b'.')
        // leading slash bad as well, must be in subdir
        || bytes.first() == Some(&b'/')
        || bytes.first() == Some(&b'\\')
        // next up, skin check
        || (starts_with(bytes, b"skins/") && *f.allow_skins == 0)
        // now models
        || (starts_with(bytes, b"models/") && *f.allow_models == 0)
        // now sounds
        || (starts_with(bytes, b"sound/") && *f.allow_sounds == 0)
        // now maps (note special case for maps, must not be in pak)
        || (starts_with(bytes, b"maps/") && *f.allow_maps == 0)
        // MUST be in a subdirectory
        || !bytes.contains(&b'/')
    {
        refuse_download();
        return;
    }

    let hc = host();
    let download = at::<*mut c_void>(hc, f.download);
    if !(*download).is_null() {
        fclose(*download);
        *download = ptr::null_mut();
    }

    let is_map = starts_with(name, b"maps/");
    let name = buffer.as_ptr().cast::<c_char>();

    let size = FS_OpenFile(name, at(host(), f.download), ptr::null_mut());
    *at::<c_int>(host(), f.downloadsize) = size as c_int;
    *at::<c_int>(host(), f.downloadcount) = 0;

    if (*at::<*mut c_void>(host(), f.download)).is_null()
        // special check for maps, if it came from a pak file,
        // don't allow download  ZOID
        || (is_map && *f.file_from_pak != 0)
    {
        let download = at::<*mut c_void>(host(), f.download);
        if !(*download).is_null() {
            fclose(*download);
            *at::<*mut c_void>(host(), f.download) = ptr::null_mut();
        }
        CON_Printf(
            PRINT_TERMONLY,
            c"Couldn't download %s to %s\n".as_ptr(),
            name,
            at::<c_char>(host(), f.name),
        );
        refuse_download();
        return;
    }

    next_download_f();
    CON_Printf(
        PRINT_TERMONLY,
        c"Downloading %s to %s\n".as_ptr(),
        name,
        at::<c_char>(host(), f.name),
    );
}

unsafe fn say(team: bool) {
    let f = facts();
    if Cmd_Argc() < 2 {
        return;
    }

    let mut text = [0 as c_char; 2048];
    let mut t1 = [0 as c_char; 32];
    let text_p = text.as_mut_ptr();
    let size = text.len();

    if team {
        q_strlcpy(t1.as_mut_ptr(), Info_ValueForKey(at(host(), f.userinfo), c"team".as_ptr()), t1.len());
    }

    let name = at::<c_char>(host(), f.name);
    if int_of(host(), f.spectator) != 0 && (*f.spectalk_integer == 0 || team) {
        q_snprintf(text_p, size, c"[SPEC] %s: ".as_ptr(), name);
    } else if team {
        q_snprintf(text_p, size, c"(%s): ".as_ptr(), name);
    } else {
        q_snprintf(text_p, size, c"%s: ".as_ptr(), name);
    }

    if *f.fp_messages != 0 {
        let realtime = *f.realtime;
        if realtime < *at::<c_double>(host(), f.lockedtill) {
            let left = cvt_c_f64(*at::<c_double>(host(), f.lockedtill) - *f.realtime);
            SV_ClientPrintf(host(), f.print_chat, c"You can't talk for %d more seconds\n".as_ptr(), left);
            return;
        }
        let hc = host();
        let mut tmp = int_of(hc, f.whensaidhead).wrapping_sub(*f.fp_messages).wrapping_add(1);
        if tmp < 0 {
            tmp += 10;
        }
        let said = *at::<c_double>(hc, f.whensaid).wrapping_offset(tmp as isize);
        if said != 0.0 && *f.realtime - said < *f.fp_persecond as c_double {
            *at::<c_double>(hc, f.lockedtill) = *f.realtime + *f.fp_secondsdead as c_double;
            if *f.fp_msg != 0 {
                SV_ClientPrintf(hc, f.print_chat, c"FloodProt: %s\n".as_ptr(), f.fp_msg);
            } else {
                SV_ClientPrintf(
                    hc,
                    f.print_chat,
                    c"FloodProt: You can't talk for %d seconds.\n".as_ptr(),
                    *f.fp_secondsdead,
                );
            }
            return;
        }
        let head = at::<c_int>(hc, f.whensaidhead);
        *head = (*head).wrapping_add(1);
        if *head > 9 {
            *head = 0;
        }
        *at::<c_double>(hc, f.whensaid).wrapping_offset(*head as isize) = *f.realtime;
    }

    let mut p = Cmd_Args();
    let mut quoted = false;
    if *p == b'"' as c_char {
        p = p.add(1);
        quoted = true;
    }

    let mut speaknum: c_int = -1;
    if *p == b'`' as c_char && int_of(host(), f.spectator) == 0 && *f.allowtaunts_integer != 0 {
        speaknum = atoi(p.add(1));
        if speaknum <= 0 || speaknum > 255 - f.print_sound {
            speaknum = -1;
        } else {
            *text_p.add(strlen(text_p) - 2) = 0;
            q_strlcat(text_p, c" speaks!\n".as_ptr(), size);
        }
    }

    if speaknum == -1 {
        q_strlcat(text_p, p, size);
        if quoted {
            // remove trailing quotes
            let j = strlen(text_p).wrapping_sub(1);
            let last = text_p.wrapping_add(j);
            if *last == b'"' as c_char {
                *last = 0;
            }
        }
        q_strlcat(text_p, c"\n".as_ptr(), size);
    }

    CON_Printf(PRINT_TERMONLY, c"%s".as_ptr(), text_p);

    for j in 0..f.max_clients {
        let cl = client(j);
        if int_of(cl, f.state) != f.spawned {
            continue;
        }
        let hc = host();
        if int_of(hc, f.spectator) != 0 && *f.spectalk_integer == 0 && int_of(cl, f.spectator) == 0 {
            continue;
        }

        if team {
            // the spectator team
            if int_of(hc, f.spectator) != 0 {
                if int_of(cl, f.spectator) == 0 {
                    continue;
                }
            } else {
                let t2 = Info_ValueForKey(at(cl, f.userinfo), c"team".as_ptr());
                let hc = host();
                if *f.dm_mode == f.dm_siege && !(*f.g_def_losses).is_null() {
                    let my_skin = *at::<c_float>(edict_of(hc), f.v_skin);
                    let their_skin = *at::<c_float>(edict_of(cl), f.v_skin);
                    // noteam players can team chat with each other,
                    // cannot recieve team chat of other players
                    if (my_skin == 102.0 && their_skin != 102.0) || (their_skin == 102.0 && my_skin != 102.0) {
                        continue;
                    }
                    if int_of(cl, f.siege_team) != int_of(hc, f.siege_team) {
                        continue; // on different teams
                    }
                } else if strcmp(t1.as_ptr(), t2) != 0 || int_of(cl, f.spectator) != 0 {
                    continue; // on different teams
                }
            }
        }
        if speaknum == -1 {
            // the C's siege arm (other team speaking) prints the same
            SV_ClientPrintf(cl, f.print_chat, c"%s".as_ptr(), text_p);
        } else {
            SV_ClientPrintf(cl, f.print_sound + speaknum - 1, c"%s".as_ptr(), text_p);
        }
    }
}

/// The client is showing the scoreboard, so send new ping times for all
/// clients.
unsafe fn pings_f() {
    let f = facts();
    for j in 0..f.max_clients {
        let cl = client(j);
        if int_of(cl, f.state) != f.spawned {
            continue;
        }
        MSG_WriteByte(out(), f.svc_updateping);
        MSG_WriteByte(out(), j);
        let ping = SV_CalcPing(cl);
        MSG_WriteShort(out(), ping);
    }
}

unsafe fn kill_f() -> VmResult<()> {
    let f = facts();
    let p = player();
    if *at::<c_float>(p, f.v_health) <= 0.0 && *at::<c_float>(p, f.v_deadflag) != f.dead_no as c_float {
        SV_ClientPrintf(host(), f.print_high, c"Can't suicide -- already dead!\n".as_ptr());
        return Ok(());
    }
    run_qc(f.g_client_kill, c"ClientKill")?;
    Ok(())
}

/// The client is going to disconnect, so remove the connection immediately.
unsafe fn drop_f() -> VmResult<()> {
    let f = facts();
    SV_EndRedirect();
    if int_of(host(), f.spectator) == 0 {
        SV_BroadcastPrintf(f.print_high, c"%s dropped\n".as_ptr(), at::<c_char>(host(), f.name));
    }
    drop_client(host())?;
    Ok(())
}

unsafe fn ptrack_f() {
    let f = facts();
    if Cmd_Argc() != 2 {
        // turn off tracking
        *at::<c_int>(host(), f.spec_track) = 0;
        return;
    }
    let i = arg_int(1);
    if i < 0
        || i >= f.max_clients
        || int_of(client(i), f.state) != f.spawned
        || int_of(client(i), f.spectator) != 0
    {
        SV_ClientPrintf(host(), f.print_high, c"Invalid client to track\n".as_ptr());
        *at::<c_int>(host(), f.spec_track) = 0;
        return;
    }
    *at::<c_int>(host(), f.spec_track) = i + 1; // now tracking
}

/// Change the bandwidth estimate for a client.
unsafe fn rate_f() {
    let f = facts();
    if Cmd_Argc() != 2 {
        let rate = cvt_c_f64(1.0 / *at::<c_double>(host(), f.rate) + 0.5);
        SV_ClientPrintf(host(), f.print_high, c"Current rate is %i\n".as_ptr(), rate);
        return;
    }
    let rate = arg_int(1).clamp(500, 10000);
    SV_ClientPrintf(host(), f.print_high, c"Net rate set to %i\n".as_ptr(), rate);
    *at::<c_double>(host(), f.rate) = 1.0 / rate as c_double;
}

/// Change the message level for a client.
unsafe fn msg_f() {
    let f = facts();
    if Cmd_Argc() != 2 {
        SV_ClientPrintf(
            host(),
            f.print_high,
            c"Current msg level is %i\n".as_ptr(),
            int_of(host(), f.messagelevel),
        );
        return;
    }
    *at::<c_int>(host(), f.messagelevel) = arg_int(1);
    SV_ClientPrintf(
        host(),
        f.print_high,
        c"Msg level set to %i\n".as_ptr(),
        int_of(host(), f.messagelevel),
    );
}

/// Allow clients to change userinfo.
unsafe fn setinfo_f() {
    let f = facts();
    if Cmd_Argc() == 1 {
        CON_Printf(PRINT_NORMAL, c"User info settings:\n".as_ptr());
        Info_Print(at(host(), f.userinfo));
        return;
    }
    if Cmd_Argc() != 3 {
        CON_Printf(PRINT_NORMAL, c"usage: setinfo [ <key> <value> ]\n".as_ptr());
        return;
    }
    if *Cmd_Argv(1) == b'*' as c_char {
        return; // don't set priveledged values
    }

    Info_SetValueForKey(at(host(), f.userinfo), Cmd_Argv(1), Cmd_Argv(2), f.max_info_string as usize);
    let name = Info_ValueForKey(at(host(), f.userinfo), c"name".as_ptr());
    q_strlcpy(at(host(), f.name), name, NAME_SIZE);
    *at::<c_int>(host(), f.sendinfo) = 1;

    // process any changed values
    SV_ExtractFromUserinfo(host());
}

/// Dumps the serverinfo info string.
unsafe fn show_serverinfo_f() {
    Info_Print(facts().info);
}

unsafe fn say_f() {
    say(false);
}

unsafe fn say_team_f() {
    say(true);
}

crate::vm_export!(SV_ExecuteUserCommand, SV_TryExecuteUserCommand, execute_user_command(s: *const c_char));

unsafe fn execute_user_command(s: *const c_char) -> VmResult<()> {
    let f = facts();
    Cmd_TokenizeString(s);
    *f.sv_player = edict_of(host());

    SV_BeginRedirect(f.rd_client);

    let command = CStr::from_ptr(Cmd_Argv(0));
    match command.to_bytes() {
        b"new" => new_f(),
        b"modellist" => modellist_f(),
        b"soundlist" => soundlist_f(),
        b"prespawn" => prespawn_f(),
        b"spawn" => spawn_f(),
        b"begin" => begin_f()?,
        b"drop" => drop_f()?,
        b"pings" => pings_f(),
        b"rate" => rate_f(),
        b"kill" => kill_f()?,
        b"msg" => msg_f(),
        b"say" => say_f(),
        b"say_team" => say_team_f(),
        b"setinfo" => setinfo_f(),
        b"serverinfo" => show_serverinfo_f(),
        b"download" => begin_download_f(),
        b"nextdl" => next_download_f(),
        b"ptrack" => ptrack_f(),
        _ => CON_Printf(PRINT_NORMAL, c"Bad user command: %s\n".as_ptr(), Cmd_Argv(0)),
    }

    SV_EndRedirect();
    Ok(())
}

// The current net_message is parsed for the given client.
crate::vm_export!(SV_ExecuteClientMessage, SV_TryExecuteClientMessage, execute_client_message(cl: *mut u8));

pub(crate) unsafe fn execute_client_message(cl: *mut u8) -> VmResult<()> {
    let f = facts();
    let this = c"SV_ExecuteClientMessage".as_ptr();

    // calc ping time
    let frames = cl.add(f.frames);
    let frame = frames.add((int_of(cl, f.incoming_acknowledged) & f.update_mask) as usize * f.frame_size);
    *at::<c_float>(frame, f.ping_time) = (*f.realtime - *at::<c_double>(frame, f.senttime)) as c_float;

    // make sure the reply sequence number matches the incoming
    // sequence number
    if int_of(cl, f.incoming_sequence) >= int_of(cl, f.outgoing_sequence) {
        *at::<c_int>(cl, f.outgoing_sequence) = int_of(cl, f.incoming_sequence);
    } else {
        *at::<c_int>(cl, f.send_message) = 0; // don't reply, sequences have slipped
    }

    // save time for ping calculations
    let frame = frames.add((int_of(cl, f.outgoing_sequence) & f.update_mask) as usize * f.frame_size);
    *at::<c_double>(frame, f.senttime) = *f.realtime;
    *at::<c_float>(frame, f.ping_time) = -1.0;

    *f.host_client = cl;
    *f.sv_player = edict_of(cl);

    // mark time so clients will know how much to predict
    // other players
    *at::<c_double>(cl, f.localtime) = *f.time;
    *at::<c_int>(cl, f.delta_sequence) = -1; // no delta unless requested
    loop {
        if ptr::addr_of!(msg_badread).read() != 0 {
            CON_Printf(PRINT_NORMAL, c"%s: badread\n".as_ptr(), this);
            drop_client(cl)?;
            return Ok(());
        }

        let c = MSG_ReadByte();
        if c == -1 {
            break;
        }

        if c == f.clc_nop {
        } else if c == f.clc_delta {
            *at::<c_int>(cl, f.delta_sequence) = MSG_ReadByte();
        } else if c == f.clc_move {
            let mut oldest = core::mem::MaybeUninit::<UsercmdC>::uninit();
            let mut oldcmd = core::mem::MaybeUninit::<UsercmdC>::uninit();
            let mut newcmd = core::mem::MaybeUninit::<UsercmdC>::uninit();
            MSG_ReadUsercmd(oldest.as_mut_ptr(), 0);
            MSG_ReadUsercmd(oldcmd.as_mut_ptr(), 0);
            MSG_ReadUsercmd(newcmd.as_mut_ptr(), 1);
            if int_of(cl, f.state) != f.spawned {
                continue;
            }
            replay_commands(cl, oldest.as_ptr(), oldcmd.as_ptr(), newcmd.as_ptr())?;
        } else if c == f.clc_stringcmd {
            let s = MSG_ReadString();
            execute_user_command(s)?;
        } else if c == f.clc_tmove {
            let o = [MSG_ReadCoord(), MSG_ReadCoord(), MSG_ReadCoord()];
            // only allowed by spectators
            if int_of(host(), f.spectator) != 0 {
                for (i, v) in o.iter().enumerate() {
                    *at::<c_float>(player(), f.v_origin).add(i) = *v;
                }
                #[cfg(feature = "world_link")]
                crate::world_link::link_edict(player(), 0)?;
                #[cfg(not(feature = "world_link"))]
                SV_LinkEdict(player(), 0);
            }
        } else if c == f.clc_inv_select {
            let item = MSG_ReadByte();
            *at::<c_float>(edict_of(cl), f.v_inventory) = item as c_float;
        } else if c == f.clc_get_effect {
            let c = MSG_ReadByte();
            if c >= 0
                && c < f.max_effects
                && *f.effects.add(c as usize * f.effect_size).cast::<c_int>() != 0
            {
                CON_Printf(PRINT_NORMAL, c"Getting effect %d\n".as_ptr(), c);
                crate::vm_call!(SV_SendEffect, SV_TrySendEffect, out(), c)?;
            }
        } else {
            CON_Printf(PRINT_NORMAL, c"%s: unknown command char\n".as_ptr(), this);
            drop_client(cl)?;
            return Ok(());
        }
    }
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn SV_UserInit() {
    let f = facts();
    Cvar_RegisterVariable(f.rollspeed.cast());
    Cvar_RegisterVariable(f.rollangle.cast());
    Cvar_RegisterVariable(f.spectalk.cast());
    Cvar_RegisterVariable(f.allowtaunts.cast());
}

/// The layout check the harness makes against sv_ucmd_hw_target.c.
#[no_mangle]
pub extern "C" fn SvUcmdHw_RustFactsSize() -> usize {
    core::mem::size_of::<TargetFacts>()
}
