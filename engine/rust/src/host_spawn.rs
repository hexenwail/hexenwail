// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::c_cast::cvt_c;
use crate::edict_h2::Edict;
use crate::msg_io::{
    MSG_WriteByte, MSG_WriteFloat, MSG_WriteLong, MSG_WriteShort, MSG_WriteString,
};
use crate::server_client_h2::{
    host_client, is_js19, sv, sv_globals, sv_protocol, svs, write_angle, PRINT_NORMAL,
    PRINT_TERMONLY,
};
use crate::sizebuf::{SZ_Clear, SizeBufC};
use crate::vm_callback::{execute, invoke, VmResult};
use core::ffi::c_char;

#[cfg(feature = "engine_storage")]
use crate::{
    cmd::cmd_source, host_rules::deathmatch, net_main_h2::NET_QSocketGetTime, player_h2::sv_player,
    sv_main_datagram::SV_WriteClientdataToMessage, sv_quakestats::SV_SpawnQuakeStats,
};

// The command generator and replay own their peer and program images.
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    static mut cmd_source: i32;
    static mut deathmatch: crate::cvar::CvarC;
    static mut sv_player: *mut Edict;
    fn NET_QSocketGetTime(socket: *const crate::net_loop_h2::QSocket) -> f64;
    fn SV_SpawnQuakeStats(client: *mut crate::server_client_h2::ServerClient);
    fn SV_WriteClientdataToMessage(
        client: *mut crate::server_client_h2::ServerClient,
        player: *mut Edict,
        msg: *mut SizeBufC,
    );
}

extern "C" {
    static mut progs: *const crate::pr_records::Program;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn PR_InitSpawnParms();
    fn Sys_DoubleTime() -> f64;
    fn EDICT_NUM(index: i32) -> *mut u8;
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    fn Host_TryUpdateEffects(msg: *mut SizeBufC) -> i32;
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    fn SV_UpdateEffects(msg: *mut SizeBufC);
}

const SVC_UPDATESTAT: i32 = 3;
const SVC_TIME: i32 = 7;
const SVC_SETANGLE: i32 = 10;
const SVC_LIGHTSTYLE: i32 = 12;
const SVC_UPDATENAME: i32 = 13;
const SVC_UPDATEFRAGS: i32 = 14;
const SVC_UPDATECOLORS: i32 = 17;
const SVC_SIGNONNUM: i32 = 25;
const SVC_UPDATECLASS: i32 = 37;

unsafe fn enter() -> VmResult<()> {
    sv.paused = 0;
    if sv.loadgame != 0 {
        return Ok(());
    }
    let ent = (*host_client).edict;
    if (*ent).v.stats_restored != 0.0 && deathmatch.integer == 0 {
        return Ok(());
    }
    // Clear all gamecode fields, including those beyond the engine prefix.
    (&raw mut (*ent).v)
        .cast::<u32>()
        .write_bytes(0, (*progs).entity_fields as usize);
    crate::host_reentry::set_identity(ent);
    invoke(PR_InitSpawnParms)?;
    *sv_globals.time = sv.time as f32;
    *sv_globals.self_entity = (sv_player as usize).wrapping_sub(sv.map.edicts as usize) as i32;
    execute(*sv_globals.client_connect, c"ClientConnect".as_ptr())?;
    if Sys_DoubleTime() - NET_QSocketGetTime((*host_client).netconnection) <= sv.time {
        CON_Printf(
            PRINT_TERMONLY,
            c"%s entered the game\n".as_ptr(),
            (*host_client).name.as_ptr(),
        );
    }
    execute(
        *sv_globals.put_client_in_server,
        c"PutClientInServer".as_ptr(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn Host_Spawn_f() {
    if cmd_source == 1 {
        CON_Printf(
            PRINT_NORMAL,
            c"spawn is not valid from the console\n".as_ptr(),
        );
        return;
    }
    if (*host_client).spawned != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"Spawn not valid -- already spawned\n".as_ptr(),
        );
        return;
    }
    SZ_Clear(&raw mut (*host_client).message);
    if enter().is_err() {
        return;
    }
    let msg = &raw mut (*host_client).message;
    MSG_WriteByte(msg, SVC_TIME);
    MSG_WriteFloat(msg, sv.time as f32);
    for i in 0..svs.maxclients {
        let client = svs.clients.add(i as usize);
        MSG_WriteByte(msg, SVC_UPDATENAME);
        MSG_WriteByte(msg, i);
        MSG_WriteString(msg, (*client).name.as_ptr());
        MSG_WriteByte(msg, SVC_UPDATECLASS);
        MSG_WriteByte(msg, i);
        MSG_WriteByte(msg, cvt_c((*client).playerclass));
        MSG_WriteByte(msg, SVC_UPDATEFRAGS);
        MSG_WriteByte(msg, i);
        MSG_WriteShort(msg, (*client).old_frags);
        MSG_WriteByte(msg, SVC_UPDATECOLORS);
        MSG_WriteByte(msg, i);
        MSG_WriteByte(msg, (*client).colors);
    }
    let js = is_js19(sv_protocol);
    // jsHexen2 rejects even an empty style at index 64.
    let count = if js { 64 } else { 256 };
    for i in 0..count {
        MSG_WriteByte(msg, SVC_LIGHTSTYLE);
        MSG_WriteByte(msg, i);
        MSG_WriteString(msg, sv.map.lightstyles[i as usize]);
    }
    let stats = [
        sv_globals.total_secrets,
        sv_globals.total_monsters,
        sv_globals.found_secrets,
        sv_globals.killed_monsters,
    ];
    for (i, value) in stats.into_iter().enumerate() {
        MSG_WriteByte(msg, SVC_UPDATESTAT);
        MSG_WriteByte(msg, 11 + i as i32);
        MSG_WriteLong(msg, cvt_c(*value));
    }
    SV_SpawnQuakeStats(host_client);
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    if Host_TryUpdateEffects(msg) != 0 {
        return;
    }
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    SV_UpdateEffects(msg);

    // A saved view can still carry temporary roll; never restore the tilt.
    let slot = host_client.offset_from(svs.clients) as i32;
    let ent = EDICT_NUM(1 + slot).cast::<Edict>();
    MSG_WriteByte(msg, SVC_SETANGLE);
    write_angle(msg, (*ent).v.angles[0], js);
    write_angle(msg, (*ent).v.angles[1], js);
    write_angle(msg, 0.0, js);
    SV_WriteClientdataToMessage(host_client, sv_player, msg);
    MSG_WriteByte(msg, SVC_SIGNONNUM);
    MSG_WriteByte(msg, 3);
    (*host_client).sendsignon = 1;
}
