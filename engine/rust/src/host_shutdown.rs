// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::server_client_h2::{host_client, svs, PRINT_NORMAL};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int};

#[cfg(feature = "net_dispatch_h2")]
use crate::net_dispatch_h2::{
    NET_CanSendMessage, NET_Close, NET_GetMessage, NET_SendMessage, NET_SendToAll,
};
#[cfg(not(feature = "net_dispatch_h2"))]
use crate::net_loop_h2::QSocket;
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
    fn NET_Close(sock: *mut QSocket);
    fn NET_CanSendMessage(sock: *mut QSocket) -> c_int;
    fn NET_GetMessage(sock: *mut QSocket) -> c_int;
    fn NET_SendMessage(sock: *mut QSocket, msg: *mut SizeBufC) -> c_int;
    fn NET_SendToAll(msg: *mut SizeBufC, timeout: f64) -> c_int;
}
#[cfg(feature = "sizebuf")]
use crate::sizebuf::SZ_Clear;
extern "C" {
    #[cfg(not(feature = "sizebuf"))]
    fn SZ_Clear(msg: *mut SizeBufC);
    fn Sys_DoubleTime() -> f64;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    #[cfg(not(feature = "h2ded_target"))]
    static mut isDedicated: c_int;
    static mut net_activeconnections: c_int;
    fn ED_ClearEdict(edict: *mut u8);
}

const SVC_DISCONNECT: u8 = 2;
const SVC_UPDATENAME: c_int = 13;
const SVC_UPDATEFRAGS: c_int = 14;
const SVC_UPDATECOLORS: c_int = 17;

#[cfg(feature = "msg_io")]
use crate::msg_io::{MSG_WriteByte, MSG_WriteShort, MSG_WriteString};
#[cfg(not(feature = "msg_io"))]
extern "C" {
    fn MSG_WriteByte(msg: *mut SizeBufC, value: c_int);
    fn MSG_WriteShort(msg: *mut SizeBufC, value: c_int);
    fn MSG_WriteString(msg: *mut SizeBufC, value: *const c_char);
}

crate::vm_export!(SV_DropClient, SV_TryDropClient, drop_client(crash: c_int));

pub(crate) unsafe fn drop_client(crash: c_int) -> crate::vm_callback::VmResult<()> {
    use crate::server_client_h2::{sv, sv_globals, PRINT_TERMONLY};
    if crash == 0 {
        if NET_CanSendMessage((*host_client).netconnection) != 0 {
            MSG_WriteByte(&raw mut (*host_client).message, SVC_DISCONNECT.into());
            NET_SendMessage(
                (*host_client).netconnection,
                &raw mut (*host_client).message,
            );
        }
        // h2ded skips QC after deactivation. The listen host still uses it
        // to leave the player body in its final pose during shutdown.
        let edict = (*host_client).edict;
        if (!cfg!(feature = "h2ded_target") || sv.active != 0)
            && !edict.is_null()
            && (*host_client).spawned != 0
        {
            let saved = *sv_globals.self_entity;
            *sv_globals.self_entity =
                (edict as usize).wrapping_sub(sv.map.edicts as usize) as c_int;
            crate::vm_callback::execute(
                *sv_globals.client_disconnect,
                c"ClientDisconnect".as_ptr(),
            )?;
            *sv_globals.self_entity = saved;
        }
        #[cfg(feature = "h2ded_target")]
        let announce = true;
        #[cfg(not(feature = "h2ded_target"))]
        let announce = svs.maxclients > 1 || isDedicated != 0;
        if announce {
            CON_Printf(
                PRINT_TERMONLY,
                c"%s disconnected\n".as_ptr(),
                (&raw const (*host_client).name).cast::<c_char>(),
            );
        }
    }

    NET_Close((*host_client).netconnection);
    (*host_client).netconnection = core::ptr::null_mut();
    (*host_client).active = 0;
    (*host_client).name[0] = 0;
    (*host_client).old_frags = -999999;
    core::ptr::write_bytes(&raw mut (*host_client).old_v, 0, 1);
    ED_ClearEdict((*host_client).edict.cast());
    (*host_client).send_all_v = 1;
    net_activeconnections -= 1;

    // Keep individual writes: a full reliable buffer may overflow between fields.
    let slot = host_client.offset_from(svs.clients) as c_int;
    for i in 0..svs.maxclients {
        let peer = svs.clients.add(i as usize);
        if (*peer).active == 0 {
            continue;
        }
        let msg = &raw mut (*peer).message;
        MSG_WriteByte(msg, SVC_UPDATENAME);
        MSG_WriteByte(msg, slot);
        MSG_WriteString(msg, c"".as_ptr());
        MSG_WriteByte(msg, SVC_UPDATEFRAGS);
        MSG_WriteByte(msg, slot);
        MSG_WriteShort(msg, 0);
        MSG_WriteByte(msg, SVC_UPDATECOLORS);
        MSG_WriteByte(msg, slot);
        MSG_WriteByte(msg, 0);
    }
    Ok(())
}

// The network driver and QC both observe the global cursor. Start a new
// pass after NET_SendToAll, which also walks the clients through it.
unsafe fn visit(
    mut action: impl FnMut() -> crate::vm_callback::VmResult<()>,
) -> crate::vm_callback::VmResult<()> {
    host_client = svs.clients;
    let mut i = 0;
    while i < svs.maxclients {
        if (*host_client).active != 0 {
            action()?;
        }
        host_client = host_client.add(1);
        i += 1;
    }
    Ok(())
}

#[cfg(any(feature = "net_loop_h2", feature = "h2ded_target"))]
crate::vm_export!(
    Host_ShutdownServer,
    Host_TryShutdownServer,
    shutdown_server(crash: c_int)
);

// End of a game, not a level transition. The client may re-enter shutdown
// from CL_Disconnect, so mark the server inactive before detaching it.
#[cfg(any(feature = "net_loop_h2", feature = "h2ded_target"))]
pub(crate) unsafe fn shutdown_server(crash: c_int) -> crate::vm_callback::VmResult<()> {
    use crate::server_client_h2::sv;
    if sv.active == 0 {
        return Ok(());
    }
    #[cfg(not(feature = "h2ded_target"))]
    {
        extern "C" {
            #[cfg(not(target_arch = "wasm32"))]
            fn Host_WaitForSaveThread();
            #[cfg(not(feature = "engine_storage"))]
            fn CL_Disconnect();
            static mut qm_fixture_calls: c_int;
        }
        #[cfg(not(target_arch = "wasm32"))]
        Host_WaitForSaveThread();
        sv.active = 0;
        // The old server's Quake map hooks must not reach CSQC or a later server.
        qm_fixture_calls = 0;
        if crate::client_static::cls.state == 2 {
            // ca_connected
            #[cfg(feature = "engine_storage")]
            crate::host_client_commands::disconnect()?;
            #[cfg(not(feature = "engine_storage"))]
            crate::vm_callback::invoke(CL_Disconnect)?;
        }
    }
    #[cfg(feature = "h2ded_target")]
    {
        sv.active = 0;
    }

    let start = Sys_DoubleTime();
    loop {
        let mut pending = false;
        visit(|| {
            if (*host_client).message.cursize != 0 {
                let sock = (*host_client).netconnection;
                if NET_CanSendMessage(sock) != 0 {
                    NET_SendMessage(sock, &raw mut (*host_client).message);
                    SZ_Clear(&raw mut (*host_client).message);
                } else {
                    NET_GetMessage(sock);
                    pending = true;
                }
            }
            Ok(())
        })?;
        if !pending || Sys_DoubleTime() - start > 3.0 {
            break;
        }
    }

    let mut message = [SVC_DISCONNECT, 0, 0, 0];
    let mut packet = SizeBufC {
        data: message.as_mut_ptr(),
        maxsize: message.len() as c_int,
        cursize: 1,
        allowoverflow: 0,
        overflowed: 0,
        name: core::ptr::null(),
    };
    let count = NET_SendToAll(&mut packet, 5.0);
    if count != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"Host_ShutdownServer: NET_SendToAll failed for %d clients\n".as_ptr(),
            count,
        );
    }
    visit(|| drop_client(crash))?;
    // Also clear reserved slots above maxclients. The server itself lives
    // until Host_ClearMemory at the next spawn.
    core::ptr::write_bytes(svs.clients, 0, svs.maxclientslimit as usize);
    Ok(())
}
