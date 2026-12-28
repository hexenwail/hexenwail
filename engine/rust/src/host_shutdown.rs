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
use crate::net_dispatch_h2::{NET_CanSendMessage, NET_GetMessage, NET_SendMessage, NET_SendToAll};
#[cfg(not(feature = "net_dispatch_h2"))]
use crate::net_loop_h2::QSocket;
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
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
    #[cfg(not(feature = "vm_callbacks"))]
    fn SV_DropClient(crash: c_int);
    #[cfg(feature = "vm_callbacks")]
    fn SV_TryDropClient(crash: c_int) -> c_int;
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

crate::vm_export!(
    Host_ShutdownClients,
    Host_TryShutdownClients,
    shutdown_clients(crash: c_int)
);

// Both hosts have deactivated the server and detached any local client.
unsafe fn shutdown_clients(crash: c_int) -> crate::vm_callback::VmResult<()> {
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

    const SVC_DISCONNECT: u8 = 2;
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
    visit(|| crate::vm_call!(SV_DropClient, SV_TryDropClient, crash))?;
    // Also clear reserved slots above maxclients. The server itself lives
    // until Host_ClearMemory at the next spawn.
    core::ptr::write_bytes(svs.clients, 0, svs.maxclientslimit as usize);
    Ok(())
}
