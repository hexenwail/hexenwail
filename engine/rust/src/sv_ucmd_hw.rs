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
// engine/rust/sv_ucmd_hw/tests/original.c, which supplies the command
// and message records for the replay.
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
//     only at a NULL: with a full model precache the C continues into the
//     sound precache (including the spawn dummy, ""). The port switches
//     arrays explicitly; it never reads beyond either array.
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
//     The generator checks fast-math C against IEEE C, permitting only
//     differences on NaN inputs (e.g. say_team's siege skin test).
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

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void, CStr};
use core::ptr;

use crate::c_cast::cvt_c;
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
use crate::print_flags::{PRINT_NORMAL, PRINT_TERMONLY};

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
    fn Cvar_RegisterVariable(variable: *mut crate::cvar::CvarC);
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

// Only this table is immutable. Its pointees are live C storage, not
// references: callbacks may change host_client, sv_player and QC globals.
#[inline(always)]
fn facts() -> &'static TargetFacts {
    // SAFETY: the matching C target exports a const table for the whole process.
    unsafe { &*ptr::addr_of!(SvUcmdHw_TargetFacts) }
}

mod rules {
    #![forbid(unsafe_code)]

    use super::TargetFacts;
    use crate::c_cast::cvt_c_f64;

    pub(super) enum Command {
        New, Models, Sounds, Prespawn, Spawn, Begin, Drop, Pings, Rate, Kill,
        Msg, Say(bool), Setinfo, Serverinfo, Download, NextDownload, Track, Unknown,
    }

    pub(super) fn command(name: &[u8]) -> Command {
        match name {
            b"new" => Command::New,
            b"modellist" => Command::Models,
            b"soundlist" => Command::Sounds,
            b"prespawn" => Command::Prespawn,
            b"spawn" => Command::Spawn,
            b"begin" => Command::Begin,
            b"drop" => Command::Drop,
            b"pings" => Command::Pings,
            b"rate" => Command::Rate,
            b"kill" => Command::Kill,
            b"msg" => Command::Msg,
            b"say" => Command::Say(false),
            b"say_team" => Command::Say(true),
            b"setinfo" => Command::Setinfo,
            b"serverinfo" => Command::Serverinfo,
            b"download" => Command::Download,
            b"nextdl" => Command::NextDownload,
            b"ptrack" => Command::Track,
            _ => Command::Unknown,
        }
    }

    pub(super) enum Message {
        End, Nop, Delta, Move, StringCmd, Teleport, Inventory, Effect, Unknown,
    }

    pub(super) fn message(c: i32, f: &TargetFacts) -> Message {
        match c {
            -1 => Message::End,
            _ if c == f.clc_nop => Message::Nop,
            _ if c == f.clc_delta => Message::Delta,
            _ if c == f.clc_move => Message::Move,
            _ if c == f.clc_stringcmd => Message::StringCmd,
            _ if c == f.clc_tmove => Message::Teleport,
            _ if c == f.clc_inv_select => Message::Inventory,
            _ if c == f.clc_get_effect => Message::Effect,
            _ => Message::Unknown,
        }
    }

    pub(super) fn player_number(edict: i32, spectator: bool) -> i32 {
        let mut playernum = edict - 1;
        if spectator {
            playernum |= 128;
        }
        playernum
    }

    // #1161: a negative index would read before both signon arrays.
    pub(super) fn signon_index(buf: i32, count: i32) -> i32 {
        if buf < 0 || buf >= count { 0 } else { buf }
    }

    // The wire index counts entries after the spawn dummy. Negative
    // arguments are rejected by the same unsigned comparison as in C.
    pub(super) fn chunk_start(index: i32, last: u32) -> Option<u32> {
        let n = index as u32;
        if n >= last { None } else { Some(n) }
    }

    pub(super) struct Downloads {
        pub enabled: bool,
        pub skins: bool,
        pub models: bool,
        pub sounds: bool,
        pub maps: bool,
    }

    // A map also needs a file-origin check after open. #1161: lower-case
    // before checking policy, including the entire "models/" prefix.
    pub(super) fn download(bytes: &mut [u8], allow: Downloads) -> Option<bool> {
        bytes.make_ascii_lowercase();
        let is_map = bytes.starts_with(b"maps/");
        if bytes.windows(2).any(|w| w == b"..")
            || !allow.enabled
            || bytes.first() == Some(&b'.')
            || bytes.first() == Some(&b'/')
            || bytes.first() == Some(&b'\\')
            || (bytes.starts_with(b"skins/") && !allow.skins)
            || (bytes.starts_with(b"models/") && !allow.models)
            || (bytes.starts_with(b"sound/") && !allow.sounds)
            || (is_map && !allow.maps)
            || !bytes.contains(&b'/')
        {
            None
        } else {
            Some(is_map)
        }
    }

    pub(super) fn chunk_size(size: i32, count: i32) -> i32 {
        size.wrapping_sub(count).min(1024)
    }

    pub(super) fn percent(count: i32, size: i32) -> i32 {
        // INT_MIN / -1 aborts where the C traps.
        count.wrapping_mul(100) / if size == 0 { 1 } else { size }
    }

    pub(super) fn lock_remaining(realtime: f64, locked: f64) -> Option<i32> {
        if realtime < locked { Some(cvt_c_f64(locked - realtime)) } else { None }
    }

    pub(super) fn history(head: i32, messages: i32) -> (i32, i32) {
        let mut tmp = head.wrapping_sub(messages).wrapping_add(1);
        if tmp < 0 {
            tmp += 10;
        }
        let next = head.wrapping_add(1);
        (tmp, if next > 9 { 0 } else { next })
    }

    pub(super) fn flooding(said: f64, now: f64, window: i32) -> bool {
        said != 0.0 && now - said < window as f64
    }

    pub(super) fn taunt(speaknum: i32, print_sound: i32) -> Option<i32> {
        if speaknum <= 0 || speaknum > 255 - print_sound {
            None
        } else {
            Some(print_sound + speaknum - 1)
        }
    }

    pub(super) enum Audience { Everyone, Spectators, Team }

    pub(super) fn audience(spectator: bool, spectalk: bool, team: bool) -> Audience {
        if spectator && (!spectalk || team) {
            Audience::Spectators
        } else if team {
            Audience::Team
        } else {
            Audience::Everyone
        }
    }

    pub(super) fn siege_chat(my_skin: f32, their_skin: f32, my_team: i32, their_team: i32) -> bool {
        // Players without a team (skin 102) can only talk to each other.
        (my_skin == 102.0) == (their_skin == 102.0) && my_team == their_team
    }

    pub(super) fn rate(value: i32) -> i32 {
        value.clamp(500, 10000)
    }

    pub(super) fn current_rate(interval: f64) -> i32 {
        cvt_c_f64(1.0 / interval + 0.5)
    }

    pub(super) fn reply_sequence(incoming: i32, outgoing: i32) -> Option<i32> {
        if incoming >= outgoing { Some(incoming) } else { None }
    }
}

#[path = "sv_command_fields_hw.rs"]
mod fields;
use fields::{at, client, edict_of, edict_to_prog, host, int_of, player};

/// # Safety
/// The command tokenizer must have an active argument list on this thread.
#[inline(always)]
unsafe fn arg_int(n: c_int) -> c_int {
    // SAFETY: Cmd_Argv supplies a terminated string even for a missing argument.
    unsafe { atoi(Cmd_Argv(n)) }
}

/// # Safety
/// host_client must select a live client_t on the server thread.
#[inline(always)]
unsafe fn out() -> *mut SizeBufC {
    // SAFETY: fetch the live client for each write, including after callbacks.
    at(unsafe { host() }, facts().message)
}

/// # Safety
/// A signon command is active with a live host client and loaded level.
unsafe fn same_level(func: &CStr) -> bool {
    // SAFETY: read the active command and server spawn counter before any restart.
    if unsafe { arg_int(1) != *facts().spawncount } {
        // SAFETY: the diagnostic takes one C string; the signon context is still live.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%s from different level\n".as_ptr(), func.as_ptr());
            new_f();
        }
        return false;
    }
    true
}

/// # Safety
/// As for `same_level`; `kind` identifies this command in diagnostics.
unsafe fn connecting(kind: &CStr, func: &CStr) -> bool {
    let f = facts();
    // SAFETY: state is an int in the current host client.
    if unsafe { int_of(host(), f.state) } != f.connected {
        // SAFETY: the sole %s receives the command's terminated name.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s not valid -- already spawned\n".as_ptr(), kind.as_ptr()) };
        return false;
    }
    // SAFETY: the command and client are unchanged on this path.
    unsafe { same_level(func) }
}

/// Sends the first message from the server to a connected client.  This
/// will be sent on the initial connection and upon each server load.
///
/// # Safety
/// The host client, its edict, level and outgoing channel must be live.
unsafe fn new_f() {
    let f = facts();
    // SAFETY: these client fields are writable on the server thread.
    unsafe {
        let hc = host();
        if int_of(hc, f.state) == f.spawned {
            return;
        }
        *at::<c_int>(hc, f.state) = f.connected;
        *at::<c_double>(hc, f.connection_started) = *f.realtime;
        *at::<c_int>(hc, f.sendinfo) = 1;
    }

    // SAFETY: the info lookup returns a C string valid until the next lookup.
    let mut gamedir = unsafe { Info_ValueForKey(f.info, c"*gamedir".as_ptr()) };
    // SAFETY: even an empty result has a readable terminator.
    if unsafe { *gamedir } == 0 {
        gamedir = c"hw".as_ptr();
    }

    // SAFETY: write the header in wire order through the live host channel.
    unsafe {
        MSG_WriteByte(out(), f.svc_serverdata);
        MSG_WriteLong(out(), int_of(host(), f.protocol));
        MSG_WriteLong(out(), *f.spawncount);
        MSG_WriteString(out(), gamedir);
    }
    // SAFETY: NUM_FOR_EDICT gets the current client's edict; reload host afterwards.
    let (edict, spectator) = unsafe {
        (NUM_FOR_EDICT(edict_of(host())), int_of(host(), f.spectator) != 0)
    };
    let number = rules::player_number(edict, spectator);
    // SAFETY: the levelname and music fields are engine strings; the C target
    // pins ten consecutive movevars. Consume va's buffer before another va.
    unsafe {
        MSG_WriteByte(out(), number);
        let levelname = SV_GetLevelname();
        MSG_WriteString(out(), levelname);
        for i in 0..10 {
            MSG_WriteFloat(out(), *f.movevars.add(i));
        }
        MSG_WriteByte(out(), f.svc_cdtrack);
        MSG_WriteByte(out(), *f.cd_track as c_int);
        MSG_WriteByte(out(), f.svc_midi_name);
        MSG_WriteString(out(), f.midi_name);
        MSG_WriteByte(out(), f.svc_stufftext);
        let text = va(c"fullserverinfo \"%s\"\n".as_ptr(), f.info);
        MSG_WriteString(out(), text);
    }
}

/// Write up to the first null and report whether the array was full.
///
/// # Safety
/// `first` is 0 or 1, `list` covers `max` live precache entries (null or
/// C string), and a connected client owns the current outgoing channel.
unsafe fn classic_list(list: *const *const c_char, first: c_int, max: c_int) -> bool {
    for i in first..max {
        // SAFETY: first is 0 or 1; the loop never inspects the slot at max.
        let name = unsafe { *list.add(i as usize) };
        if name.is_null() {
            return false;
        }
        // SAFETY: non-null precache strings live for the level.
        unsafe { MSG_WriteString(out(), name) };
    }
    true
}

/// # Safety
/// A model or sound list command is active for the current level and client.
unsafe fn list_f(models: bool) {
    let f = facts();
    let (list, max, svc, kind, func) = if models {
        (f.model_precache, f.max_models, f.svc_modellist, c"modellist", c"SV_Modellist_f")
    } else {
        (f.sound_precache, f.max_sounds, f.svc_soundlist, c"soundlist", c"SV_Soundlist_f")
    };
    // SAFETY: read protocol before the signon checks, as in the C handlers.
    let protocol = unsafe { int_of(host(), f.protocol) };
    // SAFETY: both names are literals for the selected signon command.
    if !unsafe { connecting(kind, func) } {
        return;
    }
    if protocol < f.protocol_ext {
        // SAFETY: list and max come from the same array. #964: the last sound
        // can be non-null. Only a full *model* list continues with sound slot 0.
        let full = unsafe {
            MSG_WriteByte(out(), svc);
            classic_list(list, 1, max)
        };
        if full && models {
            // SAFETY: switch bases rather than reading off the end of the models.
            unsafe { classic_list(f.sound_precache, 0, f.max_sounds) };
        }
        // SAFETY: terminate the list on the active channel.
        unsafe { MSG_WriteByte(out(), 0) };
        return;
    }

    let last = (max - 1) as c_uint;
    // SAFETY: this command's second argument is still active.
    let index = unsafe { arg_int(2) };
    let Some(mut n) = rules::chunk_start(index, last) else {
        // SAFETY: both %s arguments are literals; restart the live client.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%s: Invalid %s index\n".as_ptr(), func.as_ptr(), kind.as_ptr());
            new_f();
        }
        return;
    };
    // SAFETY: the connected client's channel accepts the protocol 26 header.
    unsafe {
        MSG_WriteByte(out(), svc);
        MSG_WriteLong(out(), n as c_int);
    }
    while n < last {
        // SAFETY: the unsigned bound leaves room for the skipped spawn dummy.
        let name = unsafe { *list.add(1 + n as usize) };
        // SAFETY: out points to the active client's embedded sizebuf.
        if name.is_null() || unsafe { (*out()).cursize } >= f.max_datagram / 2 {
            break;
        }
        // SAFETY: the name is a non-null level string.
        unsafe { MSG_WriteString(out(), name) };
        n += 1;
    }
    // SAFETY: write to the active channel, then check the bounded entry again.
    unsafe { MSG_WriteByte(out(), 0) };
    // SAFETY: n < last keeps the dummy-relative index within the list.
    let more = n < last && unsafe { !(*list.add(1 + n as usize)).is_null() };
    // SAFETY: the continuation index follows the terminator on this channel.
    unsafe { MSG_WriteLong(out(), if more { n as c_int } else { 0 }) };
}

/// # Safety
/// The active signon command has a live client and initialized signon buffers.
unsafe fn prespawn_f() {
    let f = facts();
    // SAFETY: the host is the client issuing this prespawn command.
    if !unsafe { connecting(c"prespawn", c"SV_PreSpawn_f") } {
        return;
    }
    // SAFETY: sample the active argument and the level's buffer count together.
    let buf = unsafe { rules::signon_index(arg_int(2), *f.num_signon) };
    let data = f.signon_buffers.wrapping_add(buf as usize * f.signon_stride);
    // SAFETY: the index selects a signon slot (slot zero on invalid input).
    // Its recorded length is valid for that slot; consume va's string at once.
    unsafe {
        let size = *f.signon_sizes.wrapping_offset(buf as isize);
        SZ_Write(out(), data.cast(), size);
        MSG_WriteByte(out(), f.svc_stufftext);
        let text = if buf + 1 == *f.num_signon {
            va(c"cmd spawn %i\n".as_ptr(), *f.spawncount)
        } else {
            va(c"cmd prespawn %i %i\n".as_ptr(), *f.spawncount, buf + 1)
        };
        MSG_WriteString(out(), text);
    }
}

/// # Safety
/// A signon command is active with the level's progs and client edicts loaded.
unsafe fn spawn_f() {
    let f = facts();
    // SAFETY: the host is the client issuing this spawn command.
    if !unsafe { connecting(c"Spawn", c"SV_Spawn_f") } {
        return;
    }

    // SAFETY: current progs describe the allocated edict's four-byte words.
    let ent = unsafe { edict_of(host()) };
    // SAFETY: initialize only this edict's QC field block, using target offsets.
    unsafe {
        let fields = int_of((*f.progs).cast_mut(), f.entityfields);
        memset(at(ent, f.v_entvars), 0, fields.wrapping_mul(4) as isize as usize);
        *at::<c_float>(ent, f.v_colormap) = NUM_FOR_EDICT(ent) as c_float;
        *at::<c_float>(ent, f.v_team) = if *f.dm_mode == f.dm_siege && !(*f.g_def_losses).is_null() {
            *at::<c_float>(ent, f.v_siege_team)
        } else {
            0.0
        };
    }

    // SAFETY: name is client-owned, not temporary. Reacquire the host for
    // class and portal fields after registering it as an engine string.
    unsafe {
        *at::<c_int>(ent, f.v_netname) = PR_SetEngineString(at::<c_char>(host(), f.name));
        *at::<c_float>(ent, f.v_next_playerclass) = int_of(host(), f.next_playerclass) as c_float;
        *at::<c_float>(ent, f.v_has_portals) = int_of(host(), f.portals) as c_float;
    }

    // SAFETY: optional field lookups return null or a writable QC float.
    unsafe {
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
    }

    // SAFETY: clear the live channel before writing bounded client updates.
    unsafe { SZ_Clear(out()) };
    for i in 0..f.max_clients {
        // SAFETY: i indexes svs.clients; reload the channel after every update.
        unsafe { SV_FullClientUpdate(client(i), out()) };
    }
    for i in 0..f.max_lightstyles {
        // SAFETY: i indexes the level's lightstyles; MSG_WriteString accepts null.
        unsafe {
            MSG_WriteByte(out(), f.svc_lightstyle);
            MSG_WriteByte(out(), i as i8 as c_int);
            MSG_WriteString(out(), *f.lightstyles.add(i as usize));
        }
    }

    // SAFETY: stats_size is the target's exact size of the client's stats array.
    unsafe { memset(at(host(), f.stats), 0, f.stats_size) };
    for (stat, global) in [
        (f.stat_totalsecrets, f.g_total_secrets),
        (f.stat_totalmonsters, f.g_total_monsters),
        (f.stat_secrets, f.g_found_secrets),
        (f.stat_monsters, f.g_killed_monsters),
    ] {
        // SAFETY: fetch the host and the bound QC float at each write, never
        // holding either by reference across the previous message operation.
        unsafe {
            crate::sv_stats::write_long(|| out(), f.svc_updatestatlong, stat, || cvt_c(**global));
        }
    }

    // SAFETY: the active client's channel consumes va's string immediately.
    unsafe {
        MSG_WriteByte(out(), f.svc_stufftext);
        let text = va(c"skins\n".as_ptr());
        MSG_WriteString(out(), text);
    }
}

/// # Safety
/// sv_player is the spectator edict in the active level's edict array.
unsafe fn spawn_spectator() {
    let f = facts();
    // SAFETY: v_origin and v_view_ofs are writable three-float vectors.
    unsafe {
        *at::<[c_float; 3]>(player(), f.v_origin) = [0.0; 3];
        *at::<[c_float; 3]>(player(), f.v_view_ofs) = [0.0, 0.0, 22.0];
    }

    let mut i = f.max_clients - 1;
    // SAFETY: num_edicts belongs to the active level.
    while i < unsafe { *f.num_edicts } {
        // SAFETY: i is a live edict number, and classname is a QC string index.
        let e = unsafe { EDICT_NUM(i) };
        // SAFETY: compare PR_GetString's result before any further engine calls.
        let start = unsafe {
            strcmp(PR_GetString(int_of(e, f.v_classname)), c"info_player_start".as_ptr()) == 0
        };
        if start {
            // SAFETY: copy the origin by value; the two edicts may be the same.
            unsafe { *at::<[c_float; 3]>(player(), f.v_origin) = *at::<[c_float; 3]>(e, f.v_origin) };
            return;
        }
        i += 1;
    }
}

/// Copy spawn parms out of the client_t, as both begin paths do.
///
/// # Safety
/// The client and the loaded program must each supply NUM_SPAWN_PARMS floats.
unsafe fn copy_parms() {
    let f = facts();
    for i in 0..f.spawn_parms_count as usize {
        // SAFETY: the target bound applies to both arrays.
        unsafe { *(*f.g_parm).add(i) = *at::<c_float>(host(), f.spawn_parms).add(i) };
    }
}

/// # Safety
/// `func` names a bound function slot in the current program. The current
/// player and QC globals must be valid for execution on this server thread.
unsafe fn run_qc(func: *const *mut c_int, name: &CStr) -> VmResult<()> {
    let f = facts();
    // SAFETY: time and self are writable QC globals. Resolve the function
    // only after both stores; no borrowed VM state crosses execute.
    let number = unsafe {
        **f.g_time = *f.time as c_float;
        **f.g_self = edict_to_prog(player());
        **func
    };
    // SAFETY: number came from the current program; name covers this call.
    unsafe { execute(number, name.as_ptr()) }
}

/// # Safety
/// The current client, player and level VM must be ready for a begin command.
unsafe fn begin_f() -> VmResult<()> {
    let f = facts();
    // SAFETY: mark the live client spawned *before* even a failed level check.
    unsafe { *at::<c_int>(host(), f.state) = f.spawned; }
    // SAFETY: begin uses the active command's level argument.
    if !unsafe { same_level(c"SV_Begin_f") } {
        return Ok(());
    }

    // SAFETY: spectator is a client_t int on the current host.
    if unsafe { int_of(host(), f.spectator) } != 0 {
        // SAFETY: sv_player identifies this spectator's live edict.
        unsafe { spawn_spectator() };
        // SAFETY: this server slot stores the optional spectator function number.
        if unsafe { *f.spectator_connect } != 0 {
            // SAFETY: initialize the live VM slots before invoking SpectatorConnect.
            unsafe {
                copy_parms();
                **f.g_time = *f.time as c_float;
                **f.g_self = edict_to_prog(player());
                execute(*f.spectator_connect, c"SpectatorConnect".as_ptr())?;
            }
        }
    } else {
        // SAFETY: these functions are bound for players. Re-read globals after
        // ClientConnect, and do not enter the second callback on cancellation.
        unsafe {
            copy_parms();
            *at::<c_int>(host(), f.send_all_v) = 1;
            run_qc(f.g_client_connect, c"ClientConnect")?;
            run_qc(f.g_put_client_in_server, c"PutClientInServer")?;
        }
    }

    // SAFETY: reacquire the host after QC; clear just its connection statistics.
    unsafe {
        let hc = host();
        *at::<c_float>(hc, f.frame_latency) = 0.0;
        *at::<c_float>(hc, f.frame_rate) = 0.0;
        *at::<c_int>(hc, f.drop_count) = 0;
        *at::<c_int>(hc, f.good_count) = 0;
    }
    Ok(())
}

/// # Safety
/// The active client's download slot is null or owns a readable FILE.
unsafe fn next_download_f() {
    let f = facts();
    // SAFETY: the slot and counters belong to the current host.
    let hc = unsafe { host() };
    // SAFETY: download is the target's FILE pointer field.
    let download = unsafe { *at::<*mut c_void>(hc, f.download) };
    if download.is_null() {
        return;
    }
    // SAFETY: both counters are ints in this client.
    let r = unsafe { rules::chunk_size(int_of(hc, f.downloadsize), int_of(hc, f.downloadcount)) };
    if r < 0 {
        // SAFETY: abort takes no arguments. The C fread would overrun the buffer.
        unsafe { abort() };
    }
    let mut buffer = [0u8; 1024];
    // SAFETY: r is now in 0..=1024; the stream is still open.
    let r = unsafe { fread(buffer.as_mut_ptr().cast(), 1, r as usize, download) as c_int };
    // SAFETY: emit the actual read size and reload host after the header.
    let (count, size) = unsafe {
        MSG_WriteByte(out(), f.svc_download);
        MSG_WriteShort(out(), r);
        let hc = host();
        let count = int_of(hc, f.downloadcount).wrapping_add(r);
        *at::<c_int>(hc, f.downloadcount) = count;
        (count, int_of(hc, f.downloadsize))
    };
    let percent = rules::percent(count, size);
    // SAFETY: r bytes were read into the local buffer.
    unsafe {
        MSG_WriteByte(out(), percent);
        SZ_Write(out(), buffer.as_ptr().cast(), r);
    }
    // SAFETY: check completion on the current client, not the pre-write snapshot.
    let done = unsafe {
        let hc = host();
        int_of(hc, f.downloadcount) == int_of(hc, f.downloadsize)
    };
    if done {
        // SAFETY: the client owns the stream; clear the slot after closing.
        unsafe { close_download() };
    }
}

/// # Safety
/// host_client owns its non-null FILE until closed here, with no concurrent I/O.
unsafe fn close_download() {
    let f = facts();
    // SAFETY: download is the live client's optional stream.
    let file = unsafe { *at::<*mut c_void>(host(), f.download) };
    if !file.is_null() {
        // SAFETY: release the owned stream once and clear the client's slot.
        unsafe {
            fclose(file);
            *at::<*mut c_void>(host(), f.download) = ptr::null_mut();
        }
    }
}

/// # Safety
/// A live client owns the current outgoing channel.
unsafe fn refuse_download() {
    let f = facts();
    // SAFETY: write the refusal's byte, signed short and percent in order.
    unsafe {
        MSG_WriteByte(out(), f.svc_download);
        MSG_WriteShort(out(), -1);
        MSG_WriteByte(out(), 0);
    }
}

/// # Safety
/// A download command is active; the server filesystem and host client
/// (including any owned download stream) are live on this thread.
unsafe fn begin_download_f() {
    let f = facts();
    let mut buffer = [0u8; OSPATH_BUF];
    // SAFETY: MAX_OSPATH is positive and pinned to fit the local buffer.
    let len = unsafe {
        q_strlcpy(buffer.as_mut_ptr().cast(), Cmd_Argv(1), f.max_ospath as usize);
        strlen(buffer.as_ptr().cast())
    };
    // SAFETY: the table points to the server's initialized policy cvars.
    let allow = unsafe {
        rules::Downloads {
            enabled: *f.allow_download != 0,
            skins: *f.allow_skins != 0,
            models: *f.allow_models != 0,
            sounds: *f.allow_sounds != 0,
            maps: *f.allow_maps != 0,
        }
    };
    let Some(is_map) = rules::download(&mut buffer[..len], allow) else {
        // SAFETY: refuse without disturbing an existing stream.
        unsafe { refuse_download() };
        return;
    };
    let name = buffer.as_ptr().cast::<c_char>();
    // SAFETY: close the previous stream before opening into the live client's
    // slot. The normalized local path remains terminated throughout.
    let failed = unsafe {
        close_download();
        let size = FS_OpenFile(name, at(host(), f.download), ptr::null_mut());
        *at::<c_int>(host(), f.downloadsize) = size as c_int;
        *at::<c_int>(host(), f.downloadcount) = 0;
        (*at::<*mut c_void>(host(), f.download)).is_null() || (is_map && *f.file_from_pak != 0)
    };
    if failed {
        // SAFETY: close any rejected map stream; both diagnostic strings live
        // until CON_Printf returns and the client's channel remains available.
        unsafe {
            close_download();
            CON_Printf(PRINT_TERMONLY, c"Couldn't download %s to %s\n".as_ptr(), name, at::<c_char>(host(), f.name));
            refuse_download();
        }
        return;
    }

    // SAFETY: the client now owns the open file. Read its name again after I/O.
    unsafe {
        next_download_f();
        CON_Printf(PRINT_TERMONLY, c"Downloading %s to %s\n".as_ptr(), name, at::<c_char>(host(), f.name));
    }
}

/// # Safety
/// The live host has the server's ten-slot history, with a head in 0..10.
/// Flood protection permits at most ten messages in its configured window.
unsafe fn chat_blocked() -> bool {
    let f = facts();
    // SAFETY: fp_messages is the server thread's flood control setting.
    let messages = unsafe { *f.fp_messages };
    if messages == 0 {
        return false;
    }
    // SAFETY: both clocks have the target's double width.
    let (hc, now, locked) = unsafe {
        let hc = host();
        (hc, *f.realtime, *at::<c_double>(hc, f.lockedtill))
    };
    if let Some(left) = rules::lock_remaining(now, locked) {
        // SAFETY: %d takes the remaining seconds as a C int.
        unsafe { SV_ClientPrintf(hc, f.print_chat, c"You can't talk for %d more seconds\n".as_ptr(), left) };
        return true;
    }
    // SAFETY: whensaidhead is the initialized history cursor.
    let head = unsafe { int_of(hc, f.whensaidhead) };
    let (oldest, next) = rules::history(head, messages);
    // SAFETY: head and messages keep the wrapped index in the ten-slot array.
    let (said, window) = unsafe { (*at::<c_double>(hc, f.whensaid).add(oldest as usize), *f.fp_persecond) };
    if rules::flooding(said, now, window) {
        // SAFETY: write the lock before printing. fp_msg is a terminated
        // server buffer, and the fallback takes the integer timeout.
        unsafe {
            *at::<c_double>(hc, f.lockedtill) = now + *f.fp_secondsdead as c_double;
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
        }
        return true;
    }
    // SAFETY: next wraps to 0 after slot 9. No intervening callback switched hc.
    unsafe {
        *at::<c_int>(hc, f.whensaidhead) = next;
        *at::<c_double>(hc, f.whensaid).add(next as usize) = now;
    }
    false
}

/// # Safety
/// `cl` is a spawned client; both it and the current host have live userinfo
/// and edicts. `sender_team` is the local, terminated copy from the sender.
unsafe fn receives_chat(cl: *mut u8, team: bool, sender_team: &[c_char; 32]) -> bool {
    use rules::Audience;
    let f = facts();
    // SAFETY: read the live sender and spectator setting for each recipient.
    let audience = unsafe {
        rules::audience(int_of(host(), f.spectator) != 0, *f.spectalk_integer != 0, team)
    };
    match audience {
        Audience::Everyone => return true,
        // SAFETY: the recipient's spectator flag is a client_t int.
        Audience::Spectators => return unsafe { int_of(cl, f.spectator) != 0 },
        Audience::Team => (),
    }
    // SAFETY: the recipient's userinfo is terminated. Look up team even for
    // siege and only then reload host, since the lookup calls the engine.
    let t2 = unsafe { Info_ValueForKey(at(cl, f.userinfo), c"team".as_ptr()) };
    // SAFETY: siege requires the mode *and* a bound defLosses QC slot.
    if unsafe { *f.dm_mode == f.dm_siege && !(*f.g_def_losses).is_null() } {
        // SAFETY: spawned clients supply both edicts, with float skin fields.
        unsafe {
            let hc = host();
            rules::siege_chat(
                *at::<c_float>(edict_of(hc), f.v_skin),
                *at::<c_float>(edict_of(cl), f.v_skin),
                int_of(hc, f.siege_team),
                int_of(cl, f.siege_team),
            )
        }
    } else {
        // SAFETY: compare the two C strings before any subsequent info lookup.
        unsafe { strcmp(sender_team.as_ptr(), t2) == 0 && int_of(cl, f.spectator) == 0 }
    }
}

/// # Safety
/// say or say_team is active for the live host; command arguments, flood
/// history and the server client table are available on this thread.
unsafe fn say(team: bool) {
    let f = facts();
    // SAFETY: the tokenizer owns the active command.
    if unsafe { Cmd_Argc() } < 2 {
        return;
    }
    let mut text = [0 as c_char; 2048];
    let mut t1 = [0 as c_char; 32];
    let size = text.len();
    if team {
        // SAFETY: copy the temporary info result before the next engine call.
        unsafe {
            q_strlcpy(t1.as_mut_ptr(), Info_ValueForKey(at(host(), f.userinfo), c"team".as_ptr()), t1.len());
        }
    }
    // SAFETY: the host and cvar are read after the team lookup.
    let audience = unsafe {
        rules::audience(int_of(host(), f.spectator) != 0, *f.spectalk_integer != 0, team)
    };
    let prefix = match audience {
        rules::Audience::Spectators => c"[SPEC] %s: ",
        rules::Audience::Team => c"(%s): ",
        rules::Audience::Everyone => c"%s: ",
    };
    // SAFETY: each prefix takes one client name; text has size bytes.
    unsafe { q_snprintf(text.as_mut_ptr(), size, prefix.as_ptr(), at::<c_char>(host(), f.name)) };
    // SAFETY: check the active host's flood window after formatting the prefix.
    if unsafe { chat_blocked() } {
        return;
    }

    // SAFETY: argc >= 2 supplies a terminated argument tail. Consume it
    // before any console or client callback can replace the command.
    let (p, quoted) = unsafe { crate::chat_tail::open(Cmd_Args()) };
    // SAFETY: p points at the first byte (possibly NUL) inside that tail.
    let taunt = if unsafe { *p == b'`' as c_char && int_of(host(), f.spectator) == 0 && *f.allowtaunts_integer != 0 } {
        // SAFETY: the backtick is non-NUL, so the suffix is a C string.
        rules::taunt(unsafe { atoi(p.add(1)) }, f.print_sound)
    } else {
        None
    };
    if taunt.is_some() {
        // SAFETY: the prefix ends with ": " even for an empty name and a
        // 32-byte client name cannot truncate it in the 2048-byte buffer.
        unsafe {
            let len = strlen(text.as_ptr());
            *text.as_mut_ptr().add(len - 2) = 0;
            q_strlcat(text.as_mut_ptr(), c" speaks!\n".as_ptr(), size);
        }
    } else {
        // SAFETY: text is a terminated local buffer distinct from the command.
        unsafe {
            crate::chat_tail::append(&mut text, p, quoted);
            q_strlcat(text.as_mut_ptr(), c"\n".as_ptr(), size);
        }
    }

    // SAFETY: text remains terminated for the diagnostic and all recipients.
    unsafe { CON_Printf(PRINT_TERMONLY, c"%s".as_ptr(), text.as_ptr()) };
    for j in 0..f.max_clients {
        let cl = client(j);
        // SAFETY: j is in bounds; only spawned clients have chat state.
        if unsafe { int_of(cl, f.state) == f.spawned && receives_chat(cl, team, &t1) } {
            // SAFETY: the recipient and local string cover this print call.
            unsafe { SV_ClientPrintf(cl, taunt.unwrap_or(f.print_chat), c"%s".as_ptr(), text.as_ptr()) };
        }
    }
}

/// The client is showing the scoreboard, so send new ping times for all
/// clients.
///
/// # Safety
/// The server client array and current outgoing channel must be live.
unsafe fn pings_f() {
    let f = facts();
    for j in 0..f.max_clients {
        let cl = client(j);
        // SAFETY: j is bounded by this target's client count.
        if unsafe { int_of(cl, f.state) } != f.spawned {
            continue;
        }
        // SAFETY: calculate ping only for a spawned client, then reload out.
        unsafe {
            MSG_WriteByte(out(), f.svc_updateping);
            MSG_WriteByte(out(), j);
            let ping = SV_CalcPing(cl);
            MSG_WriteShort(out(), ping);
        }
    }
}

/// # Safety
/// The active client and its player edict are bound in the level VM.
unsafe fn kill_f() -> VmResult<()> {
    let f = facts();
    // SAFETY: read both QC floats from the same live player.
    let (health, deadflag) = unsafe {
        let p = player();
        (*at::<c_float>(p, f.v_health), *at::<c_float>(p, f.v_deadflag))
    };
    if crate::player_commands::already_dead(health, deadflag, f.dead_no as f32) {
        // SAFETY: the client is active and the print takes no arguments.
        unsafe { SV_ClientPrintf(host(), f.print_high, c"Can't suicide -- already dead!\n".as_ptr()) };
        return Ok(());
    }
    // SAFETY: the bound ClientKill slot and current player belong to this VM.
    unsafe { run_qc(f.g_client_kill, c"ClientKill") }
}

/// # Safety
/// Command redirection is active for the live client being dropped.
unsafe fn drop_f() -> VmResult<()> {
    let f = facts();
    // SAFETY: end the active redirect before broadcasting.
    unsafe { SV_EndRedirect() };
    // SAFETY: reload the active client after ending the redirect.
    if unsafe { int_of(host(), f.spectator) } == 0 {
        // SAFETY: %s receives the live client's terminated name.
        unsafe { SV_BroadcastPrintf(f.print_high, c"%s dropped\n".as_ptr(), at::<c_char>(host(), f.name)) };
    }
    // SAFETY: no client data is borrowed through the disconnect callback.
    unsafe { drop_client(host()) }
}

/// # Safety
/// A tracking command is active and the server client array is live.
unsafe fn ptrack_f() {
    let f = facts();
    // SAFETY: read the argument only when present in the active command.
    let track = if unsafe { Cmd_Argc() } == 2 {
        // SAFETY: argument 1 is the requested client number.
        let i = unsafe { arg_int(1) };
        if i >= 0 && i < f.max_clients
            // SAFETY: both bounds precede indexing the target client array.
            && unsafe { int_of(client(i), f.state) == f.spawned && int_of(client(i), f.spectator) == 0 }
        {
            i + 1 // tracking numbers are one-based
        } else {
            // SAFETY: the requester is live and the diagnostic takes no arguments.
            unsafe { SV_ClientPrintf(host(), f.print_high, c"Invalid client to track\n".as_ptr()) };
            0
        }
    } else {
        0
    };
    // SAFETY: reacquire the host after a possible diagnostic.
    unsafe { *at::<c_int>(host(), f.spec_track) = track };
}

/// # Safety
/// A rate command is active for a live client with an initialized netchan.
unsafe fn rate_f() {
    let f = facts();
    // SAFETY: the command is active on this server thread.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: netchan.rate is a double in the current host.
        let rate = rules::current_rate(unsafe { *at::<c_double>(host(), f.rate) });
        // SAFETY: the rate is a C int for %i.
        unsafe { SV_ClientPrintf(host(), f.print_high, c"Current rate is %i\n".as_ptr(), rate) };
        return;
    }
    // SAFETY: argument 1 is present in the active command.
    let rate = rules::rate(unsafe { arg_int(1) });
    // SAFETY: print the int, then update the live host's double interval.
    unsafe {
        SV_ClientPrintf(host(), f.print_high, c"Net rate set to %i\n".as_ptr(), rate);
        *at::<c_double>(host(), f.rate) = 1.0 / rate as c_double;
    }
}

/// # Safety
/// A msg command is active for the current client.
unsafe fn msg_f() {
    let f = facts();
    // SAFETY: the active argument list determines query versus update.
    let fmt = if unsafe { Cmd_Argc() } != 2 {
        c"Current msg level is %i\n"
    } else {
        // SAFETY: argument 1 is present and messagelevel is writable.
        unsafe { *at::<c_int>(host(), f.messagelevel) = arg_int(1) };
        c"Msg level set to %i\n"
    };
    // SAFETY: both formats take the current host's int message level.
    unsafe { SV_ClientPrintf(host(), f.print_high, fmt.as_ptr(), int_of(host(), f.messagelevel)) };
}

/// # Safety
/// A setinfo command is active for a client with writable userinfo and name.
unsafe fn setinfo_f() {
    let f = facts();
    // SAFETY: the tokenizer owns this command until the next dispatch.
    if unsafe { Cmd_Argc() } == 1 {
        // SAFETY: the current host supplies the terminated info string.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"User info settings:\n".as_ptr());
            Info_Print(at(host(), f.userinfo));
        }
        return;
    }
    // SAFETY: verify both key and value arguments before using them.
    if unsafe { Cmd_Argc() } != 3 {
        // SAFETY: this usage literal has no format conversions.
        unsafe { CON_Printf(PRINT_NORMAL, c"usage: setinfo [ <key> <value> ]\n".as_ptr()) };
        return;
    }
    // SAFETY: even an empty key points to a readable terminator.
    if unsafe { *Cmd_Argv(1) } == b'*' as c_char {
        return; // privileged key
    }

    // SAFETY: the target pins both capacities. Copy the info result before
    // another lookup and re-read host for each update after engine calls.
    unsafe {
        Info_SetValueForKey(at(host(), f.userinfo), Cmd_Argv(1), Cmd_Argv(2), f.max_info_string as usize);
        let name = Info_ValueForKey(at(host(), f.userinfo), c"name".as_ptr());
        q_strlcpy(at(host(), f.name), name, NAME_SIZE);
        *at::<c_int>(host(), f.sendinfo) = 1;
        SV_ExtractFromUserinfo(host());
    }
}

crate::vm_export!(SV_ExecuteUserCommand, SV_TryExecuteUserCommand, execute_user_command(s: *const c_char));

/// # Safety
/// `s` is a terminated command string valid for tokenization. The server
/// thread owns the current client, level VM, redirect and command globals.
unsafe fn execute_user_command(s: *const c_char) -> VmResult<()> {
    use rules::Command;
    let f = facts();
    // SAFETY: rebind sv_player to the post-tokenization host before redirecting.
    unsafe {
        Cmd_TokenizeString(s);
        *f.sv_player = edict_of(host());
        SV_BeginRedirect(f.rd_client);
    }

    // SAFETY: argv[0] is a C string; no borrow survives dispatch or reentry.
    let command = rules::command(unsafe { CStr::from_ptr(Cmd_Argv(0)) }.to_bytes());
    // SAFETY: each handler runs synchronously with the command, client and
    // redirect installed above. Cancellation stops here, before EndRedirect.
    unsafe {
        match command {
            Command::New => new_f(),
            Command::Models => list_f(true),
            Command::Sounds => list_f(false),
            Command::Prespawn => prespawn_f(),
            Command::Spawn => spawn_f(),
            Command::Begin => begin_f()?,
            Command::Drop => drop_f()?,
            Command::Pings => pings_f(),
            Command::Rate => rate_f(),
            Command::Kill => kill_f()?,
            Command::Msg => msg_f(),
            Command::Say(team) => say(team),
            Command::Setinfo => setinfo_f(),
            Command::Serverinfo => Info_Print(f.info),
            Command::Download => begin_download_f(),
            Command::NextDownload => next_download_f(),
            Command::Track => ptrack_f(),
            Command::Unknown => CON_Printf(PRINT_NORMAL, c"Bad user command: %s\n".as_ptr(), Cmd_Argv(0)),
        }
    }
    // SAFETY: normal completion always ends redirect, including after drop.
    unsafe { SV_EndRedirect() };
    Ok(())
}

// The current net_message is parsed for the given client.
crate::vm_export!(SV_ExecuteClientMessage, SV_TryExecuteClientMessage, execute_client_message(cl: *mut u8));

/// # Safety
/// `cl` is a live, writable server client with initialized netchan frames,
/// edict and message buffer. The server thread owns the level and packet
/// reader. Its client slots remain allocated even when a command drops one.
pub(crate) unsafe fn execute_client_message(cl: *mut u8) -> VmResult<()> {
    use rules::Message;
    let f = facts();
    let this = c"SV_ExecuteClientMessage".as_ptr();
    let frames = cl.wrapping_add(f.frames);
    // SAFETY: the target's update mask bounds both frame indexes. Record
    // the acknowledged frame before possibly reusing it for this reply.
    let (incoming, outgoing) = unsafe {
        let frame = frames.add((int_of(cl, f.incoming_acknowledged) & f.update_mask) as usize * f.frame_size);
        *at::<c_float>(frame, f.ping_time) = (*f.realtime - *at::<c_double>(frame, f.senttime)) as c_float;
        (int_of(cl, f.incoming_sequence), int_of(cl, f.outgoing_sequence))
    };
    if let Some(seq) = rules::reply_sequence(incoming, outgoing) {
        // SAFETY: update the live client's netchan sequence.
        unsafe { *at::<c_int>(cl, f.outgoing_sequence) = seq };
    } else {
        // SAFETY: suppress the reply in the same client when sequences slip.
        unsafe { *at::<c_int>(cl, f.send_message) = 0 };
    }

    // SAFETY: timestamp the masked outgoing frame and install this client
    // and its edict for command callbacks before reading the first opcode.
    unsafe {
        let frame = frames.add((int_of(cl, f.outgoing_sequence) & f.update_mask) as usize * f.frame_size);
        *at::<c_double>(frame, f.senttime) = *f.realtime;
        *at::<c_float>(frame, f.ping_time) = -1.0;
        *f.host_client = cl;
        *f.sv_player = edict_of(cl);
        *at::<c_double>(cl, f.localtime) = *f.time;
        *at::<c_int>(cl, f.delta_sequence) = -1;
    }
    loop {
        // SAFETY: the packet reader is server-thread confined. A previous
        // payload failure is checked before consuming another command byte.
        if unsafe { ptr::addr_of!(msg_badread).read() } != 0 {
            // SAFETY: cl is still a server slot; %s receives a literal.
            unsafe { CON_Printf(PRINT_NORMAL, c"%s: badread\n".as_ptr(), this) };
            // SAFETY: cancellation propagates directly to the packet driver.
            return unsafe { drop_client(cl) };
        }

        // SAFETY: MSG_ReadByte checks the current packet and returns -1 at end.
        match rules::message(unsafe { MSG_ReadByte() }, f) {
            Message::End => return Ok(()),
            Message::Nop => (),
            Message::Delta => {
                // SAFETY: store the next byte in the originating client's int.
                unsafe { *at::<c_int>(cl, f.delta_sequence) = MSG_ReadByte() };
            }
            Message::Move => {
                let mut oldest = core::mem::MaybeUninit::<UsercmdC>::uninit();
                let mut oldcmd = core::mem::MaybeUninit::<UsercmdC>::uninit();
                let mut newcmd = core::mem::MaybeUninit::<UsercmdC>::uninit();
                // SAFETY: each decoder receives its own writable usercmd.
                // Even an unspawned client must consume the whole payload.
                unsafe {
                    MSG_ReadUsercmd(oldest.as_mut_ptr(), 0);
                    MSG_ReadUsercmd(oldcmd.as_mut_ptr(), 0);
                    MSG_ReadUsercmd(newcmd.as_mut_ptr(), 1);
                }
                // SAFETY: the original client slot is still live after decoding.
                if unsafe { int_of(cl, f.state) } != f.spawned {
                    continue;
                }
                // SAFETY: all three decoded commands live through synchronous replay.
                unsafe { replay_commands(cl, oldest.as_ptr(), oldcmd.as_ptr(), newcmd.as_ptr())? };
            }
            Message::StringCmd => {
                // SAFETY: tokenize the reader's terminated string before reusing it.
                unsafe { execute_user_command(MSG_ReadString())? };
            }
            Message::Teleport => {
                // SAFETY: consume all coordinates even for non-spectators.
                let origin = unsafe { [MSG_ReadCoord(), MSG_ReadCoord(), MSG_ReadCoord()] };
                // SAFETY: consult the live host after any preceding user command.
                if unsafe { int_of(host(), f.spectator) } != 0 {
                    // SAFETY: copy the vector into the current spectator edict,
                    // then link without retaining a reference through the callback.
                    unsafe {
                        *at::<[c_float; 3]>(player(), f.v_origin) = origin;
                        #[cfg(feature = "world_link")]
                        crate::world_link::link_edict(player(), 0)?;
                        #[cfg(not(feature = "world_link"))]
                        SV_LinkEdict(player(), 0);
                    }
                }
            }
            Message::Inventory => {
                // SAFETY: the originating client supplies the target edict.
                unsafe {
                    let item = MSG_ReadByte();
                    *at::<c_float>(edict_of(cl), f.v_inventory) = item as c_float;
                }
            }
            Message::Effect => {
                // SAFETY: read a single packet byte; -1 is not an effect index.
                let c = unsafe { MSG_ReadByte() };
                if c >= 0 && c < f.max_effects
                    // SAFETY: the bounded index and C stride select a type int.
                    && unsafe { *f.effects.add(c as usize * f.effect_size).cast::<c_int>() != 0 }
                {
                    // SAFETY: the effect exists; fetch the channel after printing.
                    unsafe {
                        CON_Printf(PRINT_NORMAL, c"Getting effect %d\n".as_ptr(), c);
                        crate::vm_call!(SV_SendEffect, SV_TrySendEffect, out(), c)?;
                    }
                }
            }
            Message::Unknown => {
                // SAFETY: the diagnostic takes a literal and cl is a live slot.
                unsafe { CON_Printf(PRINT_NORMAL, c"%s: unknown command char\n".as_ptr(), this) };
                // SAFETY: do not consume more bytes after this disconnect.
                return unsafe { drop_client(cl) };
            }
        }
    }
}

/// # Safety
/// Call on the server thread during startup with the cvar registry ready.
#[no_mangle]
pub unsafe extern "C" fn SV_UserInit() {
    let f = facts();
    // Registration order is observable in the cvar registry.
    for var in [f.rollspeed, f.rollangle, f.spectalk, f.allowtaunts] {
        // SAFETY: the C target supplies four distinct static cvar_t objects.
        unsafe { Cvar_RegisterVariable(var.cast()) };
    }
}

/// The layout check the harness makes against sv_ucmd_hw_target.c.
#[no_mangle]
pub extern "C" fn SvUcmdHw_RustFactsSize() -> usize {
    core::mem::size_of::<TargetFacts>()
}
