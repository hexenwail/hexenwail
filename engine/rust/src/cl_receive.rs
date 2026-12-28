// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;
use crate::cl_init::cl_shownet;
use crate::host_stats::CL_UpdateDevStats;

extern "C" {
    fn R_UpdateParticles();
    fn Host_TryDrain(result: *mut i32) -> i32;
    fn CL_RelinkEntities();
    fn CL_UpdateEffects();
    fn CL_Muzzle_ApplyEffects();
    fn CL_UpdateTEnts();
}

#[cfg(feature = "cl_hw_serverdata")]
extern "C" {
    fn HWCL_Frame();
    fn HWCL_IncomingAcknowledged() -> i32;
    fn CL_Muzzle_HWAck(ack: i32);
    fn CL_AdvanceTime();
    fn HWCL_ApplyState();
    fn HWCL_LinkPackedProjectiles();
    fn HWCL_UpdateTempEntities();
}

pub(crate) unsafe fn frame() -> VmResult<()> {
    invoke(R_UpdateParticles)?;
    if cls.state != 2 {
        #[cfg(feature = "cl_hw_serverdata")]
        if HWCL_Active() == 0 { return Ok(()); }
        #[cfg(not(feature = "cl_hw_serverdata"))]
        return Ok(());
    }
    #[cfg(feature = "cl_hw_serverdata")]
    {
        invoke(HWCL_Frame)?;
        // The frame may have closed the netchan. Never drain its packets
        // through an H2 qsocket, even if the old connection is still set.
        if HWCL_Active() != 0 {
            CL_Muzzle_HWAck(HWCL_IncomingAcknowledged());
            invoke(CL_AdvanceTime)?;
            invoke(HWCL_ApplyState)?;
            return present(true);
        }
        // A demo has no qsocket, but still needs the complete parse loop.
        if cls.netcon.is_null() && cls.demoplayback == 0 { return Ok(()); }
    }
    let mut result = 0;
    status(Host_TryDrain(&mut result))?;
    #[cfg(feature = "cl_hw_serverdata")]
    if connection::fallback(result == -1)? { return Ok(()); }
    if result == -1 {
        return crate::vm_callback::host_error(c"CL_ReadFromServer: lost server connection".as_ptr());
    }
    if cl_shownet.integer != 0 { CON_Printf(PRINT_NORMAL, c"\n".as_ptr()); }
    present(false)
}

unsafe fn present(world: bool) -> VmResult<()> {
    invoke(CL_RelinkEntities)?;
    #[cfg(feature = "cl_hw_serverdata")]
    if world { invoke(HWCL_LinkPackedProjectiles)?; }
    invoke(CL_UpdateEffects)?;
    invoke(CL_Muzzle_ApplyEffects)?;
    invoke(CL_UpdateTEnts)?;
    #[cfg(feature = "cl_hw_serverdata")]
    if world { invoke(HWCL_UpdateTempEntities)?; }
    CL_UpdateDevStats();
    Ok(())
}
