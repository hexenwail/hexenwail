// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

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

pub(crate) unsafe fn frame() -> DemoResult<()> {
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
            crate::cl_muzzle::acknowledge(HWCL_IncomingAcknowledged(), crate::cl_init::cl_muzzle_hw.integer != 0, crate::host_frame::realtime);
            advance_time()?;
            invoke(HWCL_ApplyState)?;
            return Ok(present(true)?);
        }
        // A demo has no qsocket, but still needs the complete parse loop.
        if cls.netcon.is_null() && cls.demoplayback == 0 { return Ok(()); }
    }
    let result = drain()?;
    #[cfg(feature = "cl_hw_serverdata")]
    if connection::fallback(result == -1)? { return Ok(()); }
    if result == -1 {
        crate::vm_callback::host_error(c"CL_ReadFromServer: lost server connection".as_ptr())?;
    }
    if cl_shownet.integer != 0 { CON_Printf(PRINT_NORMAL, c"\n".as_ptr()); }
    Ok(present(false)?)
}

unsafe fn present(world: bool) -> VmResult<()> {
    status(crate::cl_entities::relink_frame())?;
    #[cfg(feature = "cl_hw_serverdata")]
    if world { invoke(HWCL_LinkPackedProjectiles)?; }
    invoke(CL_UpdateEffects)?;
    invoke(CL_Muzzle_ApplyEffects)?;
    invoke(CL_UpdateTEnts)?;
    #[cfg(feature = "cl_hw_serverdata")]
    if world { invoke(HWCL_UpdateTempEntities)?; }
    crate::host_stats::sample();
    Ok(())
}
