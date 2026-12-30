// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

mod disconnect {
    #![forbid(unsafe_code)]

    // h2ded skips QC after deactivation. A listen host still lets QC put
    // the player body in its final pose during shutdown.
    pub(super) fn run_qc(active: i32, spawned: i32) -> bool {
        (!cfg!(feature = "h2ded_target") || active != 0) && spawned != 0
    }

    // The VM identifies an entity by byte offset, not by slot number.
    pub(super) fn self_entity(edict: usize, base: usize) -> i32 {
        edict.wrapping_sub(base) as i32
    }
}

crate::vm_export!(SV_DropClient, SV_TryDropClient, drop_client(crash: c_int));

/// # Safety
/// On the server thread, `host_client` must select an active slot in
/// `svs.clients` with a live edict, message and driver-compatible socket.
/// Spawned clients require a live VM. Returning callbacks must leave the
/// cursor and server storage valid; cancellation ends the pass immediately.
pub(crate) unsafe fn drop_client(crash: c_int) -> crate::vm_callback::VmResult<()> {
    use crate::server_client_h2::{sv, sv_globals, PRINT_TERMONLY};
    if crash == 0 {
        // SAFETY: the driver accepts the current connection (including a
        // disconnected socket). Do not borrow the client across driver calls.
        if unsafe { NET_CanSendMessage((*host_client).netconnection) } != 0 {
            // SAFETY: the current slot owns a writable reliable buffer. Read
            // the cursor again for the send after the potentially overflowing write.
            unsafe {
                MSG_WriteByte(&raw mut (*host_client).message, SVC_DISCONNECT.into());
                NET_SendMessage((*host_client).netconnection, &raw mut (*host_client).message);
            }
        }
        // SAFETY: only copy the current slot's fields after the driver returns.
        let (edict, active, spawned) = unsafe { ((*host_client).edict, sv.active, (*host_client).spawned) };
        if !edict.is_null() && disconnect::run_qc(active, spawned) {
            // SAFETY: a spawned client has bound QC globals and a map edict.
            let (saved, base) = unsafe { (*sv_globals.self_entity, sv.map.edicts) };
            let entity = disconnect::self_entity(edict as usize, base as usize);
            // SAFETY: install self for this call only. On cancellation the
            // VM owns recovery; never write back into a discarded program.
            unsafe {
                *sv_globals.self_entity = entity;
                crate::vm_callback::execute(
                    *sv_globals.client_disconnect,
                    c"ClientDisconnect".as_ptr(),
                )?;
                *sv_globals.self_entity = saved;
            }
        }
        #[cfg(feature = "h2ded_target")]
        let announce = true;
        #[cfg(not(feature = "h2ded_target"))]
        // SAFETY: re-read host state after QC, on the server thread.
        let announce = unsafe { svs.maxclients > 1 || isDedicated != 0 };
        if announce {
            // SAFETY: the current slot's name is terminated and printed synchronously.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"%s disconnected\n".as_ptr(),
                    (&raw const (*host_client).name).cast::<c_char>(),
                );
            }
        }
    }

    // SAFETY: release the current connection before clearing the slot.
    unsafe { NET_Close((*host_client).netconnection) };
    // SAFETY: the host owns the selected slot; old_v is a plain C record.
    // ED_ClearEdict receives the still-live player edict, not a Rust borrow.
    unsafe {
        (*host_client).netconnection = core::ptr::null_mut();
        (*host_client).active = 0;
        (*host_client).name[0] = 0;
        (*host_client).old_frags = -999999;
        core::ptr::write_bytes(&raw mut (*host_client).old_v, 0, 1);
        ED_ClearEdict((*host_client).edict.cast());
        (*host_client).send_all_v = 1;
        net_activeconnections -= 1;
    }

    // Keep individual writes: a full reliable buffer may overflow between fields.
    // SAFETY: the cursor and base belong to the same client allocation.
    let (slot, count) = unsafe { (host_client.offset_from(svs.clients) as c_int, svs.maxclients) };
    for i in 0..count {
        // SAFETY: the server retains all count slots for the broadcast.
        let peer = unsafe { svs.clients.add(i as usize) };
        // SAFETY: the in-range slot is initialized even if inactive.
        if unsafe { (*peer).active } == 0 {
            continue;
        }
        // SAFETY: an active peer owns a live reliable buffer. Each writer
        // consumes its argument immediately and manages its own overflow.
        unsafe {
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
    }
    Ok(())
}

/// The network driver and QC both observe the global cursor. Start a new
/// pass after NET_SendToAll, which also walks the clients through it.
///
/// # Safety
/// The host owns the client array for this pass. On success `action` must
/// leave the cursor on the visited slot and preserve the remaining slots.
unsafe fn visit(
    mut action: impl FnMut() -> crate::vm_callback::VmResult<()>,
) -> crate::vm_callback::VmResult<()> {
    // SAFETY: reset the global cursor to this pass's live array.
    unsafe { host_client = svs.clients };
    let mut i = 0;
    // SAFETY: re-read the host-owned bound on every iteration.
    while i < unsafe { svs.maxclients } {
        // SAFETY: the bound excludes the one-past cursor.
        if unsafe { (*host_client).active } != 0 {
            action()?;
        }
        // SAFETY: only advance after success, at most to one past the end.
        unsafe { host_client = host_client.add(1) };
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

/// End of a game, not a level transition. The client may re-enter shutdown
/// from CL_Disconnect, so mark the server inactive before detaching it.
///
/// # Safety
/// Run on the host thread. An active server owns `maxclientslimit` writable
/// slots, with the first `maxclients` available for traversal and active
/// slots meeting `drop_client`'s contract. Callbacks may reenter but must
/// not reclaim that storage on normal return.
#[cfg(any(feature = "net_loop_h2", feature = "h2ded_target"))]
pub(crate) unsafe fn shutdown_server(crash: c_int) -> crate::vm_callback::VmResult<()> {
    use crate::server_client_h2::sv;
    // SAFETY: serialized host access, including nested shutdown calls.
    if unsafe { sv.active } == 0 {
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
        // SAFETY: the save worker must finish while the server is still active.
        unsafe { Host_WaitForSaveThread() };
        // SAFETY: the host owns both flags. Revoke the old map's hooks and
        // publish inactivity before any client callback can reenter.
        let connected = unsafe {
            sv.active = 0;
            qm_fixture_calls = 0;
            crate::client_static::cls.state == 2
        };
        if connected {
            // ca_connected
            #[cfg(feature = "engine_storage")]
            // SAFETY: the client is connected; no server borrow spans disconnect.
            unsafe { crate::host_client_commands::disconnect() }?;
            #[cfg(not(feature = "engine_storage"))]
            // SAFETY: the isolated host supplies the corresponding C entry.
            unsafe { crate::vm_callback::invoke(CL_Disconnect) }?;
        }
    }
    #[cfg(feature = "h2ded_target")]
    // SAFETY: the dedicated host has no local client to detach.
    unsafe {
        sv.active = 0;
    }

    // SAFETY: the platform clock is live throughout host teardown.
    let start = unsafe { Sys_DoubleTime() };
    loop {
        let mut pending = false;
        let flush = || {
            // SAFETY: visit selects an active client. The driver leaves the
            // cursor in place; reacquire its message after each driver call.
            unsafe {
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
            }
            Ok(())
        };
        // SAFETY: flush neither drops slots nor changes the traversal cursor.
        unsafe { visit(flush) }?;
        // SAFETY: sample the live clock only if a client is still blocked.
        if !pending || unsafe { Sys_DoubleTime() } - start > 3.0 {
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
    // SAFETY: the synchronous send may move host_client but does not retain
    // the stack packet or its single initialized disconnect byte.
    let count = unsafe { NET_SendToAll(&raw mut packet, 5.0) };
    if count != 0 {
        // SAFETY: the failure count matches the integer conversion.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"Host_ShutdownServer: NET_SendToAll failed for %d clients\n".as_ptr(),
                count,
            );
        }
    }
    // SAFETY: a fresh pass selects each active slot for drop_client. A
    // cancelled callback stops traversal before the allocation is cleared.
    unsafe { visit(|| drop_client(crash)) }?;
    // SAFETY: all drops succeeded. Clear the entire host-owned allocation,
    // including reserved slots. The map survives until Host_ClearMemory.
    unsafe { core::ptr::write_bytes(svs.clients, 0, svs.maxclientslimit as usize) };
    Ok(())
}
