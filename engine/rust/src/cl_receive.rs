// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

use super::*;
use crate::cl_demo::{advance_time, drain, DemoResult};
use crate::cl_init::cl_shownet;

extern "C" {
    fn Host_TryPacketPrint(text: *const c_char) -> i32;
    fn R_UpdateParticles();
    fn CL_UpdateEffects();
    fn CL_Muzzle_ApplyEffects();
    fn CL_UpdateTEnts();
}

#[cfg(feature = "cl_hw_serverdata")]
extern "C" {
    fn HWCL_Frame();
    fn HWCL_IncomingAcknowledged() -> i32;
    fn HWCL_ApplyState();
    fn HWCL_LinkPackedProjectiles();
    fn HWCL_UpdateTempEntities();
}

/// # Safety
/// Run once per frame on the host thread with initialized client, network,
/// renderer and recovery state. No client borrows may survive callbacks.
pub(crate) unsafe fn frame() -> DemoResult<()> {
    // SAFETY: particles run even while disconnected; check state afterwards.
    unsafe { invoke(R_UpdateParticles)? };
    // SAFETY: the client thread owns the current connection state.
    if unsafe { cls.state != 2 } {
        #[cfg(feature = "cl_hw_serverdata")]
        // SAFETY: the HW connection flag is owned by the same thread.
        if unsafe { HWCL_Active() } == 0 { return Ok(()); }
        #[cfg(not(feature = "cl_hw_serverdata"))]
        return Ok(());
    }
    #[cfg(feature = "cl_hw_serverdata")]
    let world = {
        // SAFETY: no references into the client survive the checked frame.
        unsafe { invoke(HWCL_Frame)? };
        // Select the transport after polling: the callback may have closed
        // the channel. Keep this decision through the whole presentation.
        // SAFETY: inspect the current connection on the host thread.
        if unsafe { HWCL_Active() } != 0 {
            // SAFETY: the active channel, muzzle ring, cvar and clock all
            // belong to this frame. Read the ack before advancing time.
            unsafe {
                crate::cl_muzzle::acknowledge(HWCL_IncomingAcknowledged(), crate::cl_init::cl_muzzle_hw.integer != 0, crate::host_frame::realtime);
            }
            // SAFETY: no client references span the clock or state callbacks.
            unsafe { advance_time()? };
            unsafe { invoke(HWCL_ApplyState)? };
            true
        } else {
            // A demo has no qsocket but still needs the full H2 parse loop.
            // SAFETY: re-read both fields after the checked channel poll.
            if unsafe { cls.netcon.is_null() && cls.demoplayback == 0 } { return Ok(()); }
            false
        }
    };
    #[cfg(not(feature = "cl_hw_serverdata"))]
    let world = false;

    if !world {
        // SAFETY: no client borrows span parsing or provisional fallback.
        let result = unsafe { drain()? };
        #[cfg(feature = "cl_hw_serverdata")]
        if unsafe { connection::fallback(result == -1)? } { return Ok(()); }
        if result == -1 {
            // SAFETY: the checked host consumes a static diagnostic.
            unsafe { crate::vm_callback::host_error(c"CL_ReadFromServer: lost server connection".as_ptr())? };
        }
        // SAFETY: the checked sink consumes static text before relinking.
        if unsafe { cl_shownet.integer != 0 } {
            status(unsafe { Host_TryPacketPrint(c"\n".as_ptr()) })?;
        }
    }

    // SAFETY: relink owns the current client entities until it returns.
    status(unsafe { crate::cl_entities::relink_frame() })?;
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: only an applied HW frame has packed projectiles.
    if world { unsafe { invoke(HWCL_LinkPackedProjectiles)? }; }
    // SAFETY: callbacks run in frame order without outstanding borrows;
    // cancellation must stop the chain before the next consumer.
    unsafe {
        invoke(CL_UpdateEffects)?;
        invoke(CL_Muzzle_ApplyEffects)?;
        invoke(CL_UpdateTEnts)?;
    }
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: only an applied HW frame has HW temporary entities.
    if world { unsafe { invoke(HWCL_UpdateTempEntities)? }; }
    // SAFETY: sample the completed frame on the host thread.
    unsafe { crate::host_stats::sample() };
    Ok(())
}
