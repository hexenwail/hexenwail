// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;
use crate::edict_h2::Edict;
use crate::libc_ffi::{CON_Printf, EDICT_NUM, Sys_DoubleTime};
use crate::msg_io::{
    MSG_WriteByte, MSG_WriteFloat, MSG_WriteShort, MSG_WriteString,
};
use crate::pr_records::progs;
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
#[cfg(not(feature = "engine_storage"))]
use crate::libc_ffi::cmd_source;

// The fixture generator and command replay both build this H2 host module
// without the live command registry. Share its player and VM bindings.
#[cfg(not(feature = "engine_storage"))]
#[path = "player_commands.rs"]
mod player_commands;
#[cfg(not(feature = "engine_storage"))]
#[path = "host_kill.rs"]
mod host_kill;

extern "C" {
    fn PR_InitSpawnParms();
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    fn Host_TryUpdateEffects(msg: *mut SizeBufC) -> i32;
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    fn SV_UpdateEffects(msg: *mut SizeBufC);
}

use crate::svc_ops::{
    SVC_SETANGLE, SVC_SIGNONNUM, SVC_TIME, SVC_UPDATECLASS, SVC_UPDATECOLORS,
    SVC_UPDATEFRAGS, SVC_UPDATENAME, SVC_UPDATESTAT,
};
const SVC_LIGHTSTYLE: i32 = 12;

mod signon {
    #![forbid(unsafe_code)]

    pub(super) fn restored(stats: f32, deathmatch: i32) -> bool {
        stats != 0.0 && deathmatch == 0
    }

    pub(super) fn announce(now: f64, connected: f64, map_time: f64) -> bool {
        now - connected <= map_time
    }

    pub(super) fn lightstyles(js: bool) -> core::ops::Range<i32> {
        // jsHexen2 rejects even an empty style at index 64.
        0..if js { 64 } else { 256 }
    }
}

/// # Safety
/// The host thread must have selected a client, its allocated map edict
/// and the matching program. Successful callbacks must restore that context.
unsafe fn enter() -> VmResult<()> {
    // SAFETY: server state belongs to this spawn. Unpause even on restore.
    unsafe { sv.paused = 0 };
    if unsafe { sv.loadgame != 0 } {
        return Ok(());
    }
    // SAFETY: the selected client owns an initialized player edict.
    let ent = unsafe { (*host_client).edict };
    let (stats, mode) = unsafe { ((*ent).v.stats_restored, deathmatch.integer) };
    if signon::restored(stats, mode) {
        return Ok(());
    }
    // SAFETY: the edict allocator reserved entity_fields aligned words at
    // v, including the mod's extension beyond the engine prefix.
    unsafe {
        (&raw mut (*ent).v)
            .cast::<u32>()
            .write_bytes(0, (*progs).entity_fields as usize);
        crate::host_reentry::set_identity(ent);
    }
    // SAFETY: the VM can re-enter the host; no edict borrow crosses the call.
    unsafe { invoke(PR_InitSpawnParms) }?;
    // SAFETY: reload the active VM slots after initialization. The self
    // argument is the byte offset of this player in the current edict pool.
    let connect = unsafe {
        *sv_globals.time = sv.time as f32;
        *sv_globals.self_entity = (sv_player as usize).wrapping_sub(sv.map.edicts as usize) as i32;
        *sv_globals.client_connect
    };
    // SAFETY: spawn arguments are installed and the VM is unborrowed.
    unsafe { execute(connect, c"ClientConnect".as_ptr()) }?;
    // SAFETY: on success the current client and its socket are live again.
    let (now, connected, time) = unsafe {
        (Sys_DoubleTime(), NET_QSocketGetTime((*host_client).netconnection), sv.time)
    };
    if signon::announce(now, connected, time) {
        // SAFETY: the peer owns a terminated name for this synchronous print.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"%s entered the game\n".as_ptr(),
                (&raw const (*host_client).name).cast::<c_char>(),
            );
        }
    }
    // SAFETY: use the current program's entry with no live client borrows.
    unsafe { execute(*sv_globals.put_client_in_server, c"PutClientInServer".as_ptr()) }
}

/// # Safety
/// Dispatch on the server thread. Client commands require a live client
/// slot, edict, program and signon buffers. The dispatcher must propagate
/// recorded VM failures; successful callbacks restore the command context.
#[no_mangle]
pub unsafe extern "C" fn Host_Spawn_f() {
    // SAFETY: the dispatcher sets the source before selecting a client.
    if unsafe { cmd_source == 1 } {
        // SAFETY: static format with no arguments; no client is needed.
        unsafe { CON_Printf(PRINT_NORMAL, c"spawn is not valid from the console\n".as_ptr()) };
        return;
    }
    // SAFETY: a client command has a current slot.
    if unsafe { (*host_client).spawned != 0 } {
        // SAFETY: static format with no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Spawn not valid -- already spawned\n".as_ptr()) };
        return;
    }
    // SAFETY: reset the selected slot's reliable stream before VM entry.
    unsafe { SZ_Clear(&raw mut (*host_client).message) };
    // SAFETY: the unspawned player and VM are installed; stop on cancellation.
    if unsafe { enter() }.is_err() {
        return;
    }
    // SAFETY: reacquire the current slot after VM entry. All signon writes
    // use the initialized sizebuf and its normal overflow policy.
    let msg = unsafe { &raw mut (*host_client).message };
    let count = unsafe {
        MSG_WriteByte(msg, SVC_TIME);
        MSG_WriteFloat(msg, sv.time as f32);
        svs.maxclients
    };
    for i in 0..count {
        // SAFETY: maxclients bounds the peer array; each slot has a
        // terminated name. The message writers consume all inputs inline.
        unsafe {
            let client = svs.clients.add(i as usize);
            MSG_WriteByte(msg, SVC_UPDATENAME);
            MSG_WriteByte(msg, i);
            MSG_WriteString(msg, (&raw const (*client).name).cast());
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
    }
    // SAFETY: protocol selection is stable for the running map.
    let js = unsafe { is_js19(sv_protocol) };
    for i in signon::lightstyles(js) {
        // SAFETY: both ranges fit the map table. MSG_WriteString also
        // accepts a null pointer for an unused style.
        unsafe {
            MSG_WriteByte(msg, SVC_LIGHTSTYLE);
            MSG_WriteByte(msg, i);
            MSG_WriteString(msg, sv.map.lightstyles[i as usize]);
        }
    }
    // SAFETY: the loaded VM supplies all four stat slots through the write loop.
    let stats = unsafe { [
        sv_globals.total_secrets,
        sv_globals.total_monsters,
        sv_globals.found_secrets,
        sv_globals.killed_monsters,
    ] };
    for (i, value) in stats.into_iter().enumerate() {
        // SAFETY: read the slot only after the opcode and index are written.
        unsafe {
            crate::sv_stats::write_long(|| msg, SVC_UPDATESTAT, 11 + i as i32, || cvt_c(*value));
        }
    }
    // SAFETY: the current client owns its HUD cache and message.
    unsafe { SV_SpawnQuakeStats(host_client) };
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    // SAFETY: the checked effects writer catches nonlocal exits; no live
    // client references cross the call.
    if unsafe { Host_TryUpdateEffects(msg) } != 0 {
        return;
    }
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    // SAFETY: replay and direct hosts write synchronously to the same stream.
    unsafe { SV_UpdateEffects(msg) };

    // A saved view can still carry temporary roll; never restore the tilt.
    // SAFETY: on success the current slot is in svs.clients. The map
    // reserves player edicts at one-based indices following the world.
    let (msg, ent) = unsafe {
        let slot = host_client.offset_from(svs.clients) as i32;
        (&raw mut (*host_client).message, EDICT_NUM(1 + slot).cast::<Edict>())
    };
    // SAFETY: read only the two restored angles; the client data writer
    // consumes the selected slot, player and initialized stream synchronously.
    unsafe {
        MSG_WriteByte(msg, SVC_SETANGLE);
        write_angle(msg, (*ent).v.angles[0], js);
        write_angle(msg, (*ent).v.angles[1], js);
        write_angle(msg, 0.0, js);
        SV_WriteClientdataToMessage(host_client, sv_player, msg);
        MSG_WriteByte(msg, SVC_SIGNONNUM);
        MSG_WriteByte(msg, 3);
        (*host_client).sendsignon = 1;
    }
}
