// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;
use crate::cl_demo::{advance_time, drain, DemoResult};
use crate::cl_init::cl_shownet;

extern "C" {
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

#[cfg(feature = "cl_hw_serverdata")]
mod routing {
    #![forbid(unsafe_code)]

    // A demo has no qsocket, but still needs the complete parse loop.
    pub(super) fn drain_hexen(has_socket: bool, playback: i32) -> bool {
        has_socket || playback != 0
    }
}

/// # Safety
/// Run once per frame on the client thread with the renderer, connection
/// and recovery target installed. No client borrows may survive callbacks.
pub(crate) unsafe fn frame() -> DemoResult<()> {
    // SAFETY: update the live renderer before inspecting current client state.
    unsafe { invoke(R_UpdateParticles) }?;
    if unsafe { cls.state != 2 } {
        #[cfg(feature = "cl_hw_serverdata")]
        // SAFETY: HW owns its connection independently of the H2 state.
        if unsafe { HWCL_Active() == 0 } { return Ok(()); }
        #[cfg(not(feature = "cl_hw_serverdata"))]
        return Ok(());
    }
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: checked callbacks stop on cancellation. Read the channel and
    // clock afresh after the frame, and hold no references into either
    // across time advancement, state application or presentation.
    unsafe {
        invoke(HWCL_Frame)?;
        // The frame may have closed the netchan. Never drain its packets
        // through an H2 qsocket, even if the old connection is still set.
        // SAFETY: inspect the post-frame connection on the host thread.
        if unsafe { HWCL_Active() } != 0 {
            // SAFETY: the active channel, muzzle ring, cvar and clock all
            // belong to this frame. Read the ack before advancing time.
            unsafe {
                crate::cl_muzzle::acknowledge(HWCL_IncomingAcknowledged(), crate::cl_init::cl_muzzle_hw.integer != 0, crate::host_frame::realtime);
            }
            // SAFETY: no client references span the clock or state callbacks.
            unsafe { advance_time()? };
            unsafe { invoke(HWCL_ApplyState)? };
            // SAFETY: the checked state update completed for this HW frame.
            return Ok(unsafe { present(true)? });
        }
        if !routing::drain_hexen(!cls.netcon.is_null(), cls.demoplayback) { return Ok(()); }
    }
    // SAFETY: the H2 socket or playback source is active. No borrow of
    // the source crosses packet parsing or a possible protocol fallback.
    let result = unsafe { drain() }?;
    #[cfg(feature = "cl_hw_serverdata")]
    if unsafe { connection::fallback(result == -1) }? { return Ok(()); }
    if result == -1 {
        // SAFETY: the recovery bridge consumes a static error message.
        unsafe { crate::vm_callback::host_error(c"CL_ReadFromServer: lost server connection".as_ptr()) }?;
    }
    // SAFETY: the frame owns the registered cvar and active renderer.
    if unsafe { cl_shownet.integer != 0 } {
        unsafe { CON_Printf(PRINT_NORMAL, c"\n".as_ptr()) };
    }
    Ok(unsafe { present(false) }?)
}

/// # Safety
/// Call on the client thread after applying this protocol's current frame.
/// Checked effects callbacks may re-enter and replace client state.
unsafe fn present(world: bool) -> VmResult<()> {
    // SAFETY: the relink bridge returns cancellation before any effects run.
    status(unsafe { crate::cl_entities::relink_frame() })?;
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: only a live HW frame has packed projectiles.
    if world { unsafe { invoke(HWCL_LinkPackedProjectiles) }?; }
    // SAFETY: each effect callback sees the current frame, with no borrowed
    // state carried across calls. Stop at the first cancelled callback.
    unsafe {
        invoke(CL_UpdateEffects)?;
        invoke(CL_Muzzle_ApplyEffects)?;
        invoke(CL_UpdateTEnts)?;
    }
    #[cfg(feature = "cl_hw_serverdata")]
    // SAFETY: HW owns its temporary entities for this frame.
    if world { unsafe { invoke(HWCL_UpdateTempEntities) }?; }
    // SAFETY: sample only the completed client frame.
    unsafe { crate::host_stats::sample() };
    Ok(())
}
