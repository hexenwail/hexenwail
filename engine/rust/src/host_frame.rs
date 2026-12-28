// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::CvarC;
use crate::server_client_h2::{svs, PRINT_NORMAL};
use core::ffi::{c_char, c_int};

#[no_mangle]
pub static mut host_parms: *mut crate::zone::QuakeParmsC = core::ptr::null_mut();
#[no_mangle]
pub static mut host_initialized: c_int = 0;
#[no_mangle]
pub static mut realtime: f64 = 0.0;
#[no_mangle]
pub static mut host_frametime: f64 = 0.0;

#[no_mangle]
pub static mut serverprofile: CvarC = CvarC::new(c"serverprofile", c"0", 0);
#[no_mangle]
pub static mut host_framerate: CvarC = CvarC::new(c"host_framerate", c"0", 0);
#[no_mangle]
pub static mut host_timescale: CvarC = CvarC::new(c"host_timescale", c"0", 0);

extern "C" {
    fn Sys_DoubleTime() -> f64;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    // The graphical frame keeps its setjmp recovery point inside the C call.
    #[cfg(not(feature = "h2ded_target"))]
    fn Host_RunFrame(delta: f32);
}

#[cfg(feature = "h2ded_target")]
unsafe fn Host_RunFrame(delta: f32) {
    use crate::host_tick::{Host_FilterTime, Schedule};
    extern "C" {
        fn rand() -> c_int;
    }
    rand();
    Host_FilterTime(
        &raw mut realtime,
        core::ptr::null_mut(),
        &raw mut host_frametime,
        delta,
        host_framerate.value,
        host_timescale.value,
        0.0,
        0,
        0,
    );
    crate::cmd::Cbuf_Execute();
    crate::net_main_h2::NET_Poll();
    crate::sv_main_init::Host_GetConsoleCommands();

    drive(Schedule::dedicated());
}

#[cfg(not(feature = "h2ded_target"))]
#[no_mangle]
pub unsafe extern "C" fn Host_DriveTicks(plan: crate::host_tick::Plan, split: i32) -> i32 {
    drive(crate::host_tick::Schedule::listen(plan, host_frametime, split))
}

unsafe fn drive(schedule: crate::host_tick::Schedule) -> i32 {
    use crate::host_tick::Action;
    use crate::server_client_h2::{sv, sv_globals};
    #[cfg(feature = "h2ded_target")]
    extern "C" { fn SV_SendClientMessagesQuake(); }
    #[cfg(not(feature = "h2ded_target"))]
    extern "C" {
        fn Host_TrySendCmd() -> i32;
        fn Host_TryAccept() -> i32;
        fn Host_TryGates() -> i32;
        fn Host_TryFixtures() -> i32;
        fn Host_TryTrace() -> i32;
        fn Host_TrySendQuake() -> i32;
        fn Key_GetDest() -> i32;
    }
    schedule.drive(&raw mut host_frametime, || (sv.active, sv.paused, svs.maxclients), |op| {
        match op {
            Action::FrameTime | Action::SubstepTime => *sv_globals.frametime = host_frametime as f32,
            Action::Clear => crate::sv_main_datagram::SV_ClearDatagram(),
            Action::Stats => crate::sv_quakestats::SV_UpdateQuakeStats(),
            Action::Clients => crate::sv_input_h2::run_clients().map_err(|_| ())?,
            Action::Physics => crate::sv_phys_move::physics_frame().map_err(|_| ())?,
            #[cfg(feature = "h2ded_target")]
            Action::Accept => crate::sv_main_connect::SV_CheckForNewClients(),
            #[cfg(feature = "h2ded_target")]
            Action::Send => SV_SendClientMessagesQuake(),
            #[cfg(not(feature = "h2ded_target"))]
            Action::KeyDest => return Ok(Key_GetDest() == 0),
            #[cfg(not(feature = "h2ded_target"))]
            Action::Autosave => crate::host_autosave::check().map_err(|_| ())?,
            #[cfg(not(feature = "h2ded_target"))]
            other => {
                let failed = match other {
                    Action::LocalCommand | Action::RemoteCommand => Host_TrySendCmd(),
                    Action::Accept => Host_TryAccept(),
                    Action::Gates => Host_TryGates(),
                    Action::Fixtures => Host_TryFixtures(),
                    Action::Trace => Host_TryTrace(),
                    Action::Send => Host_TrySendQuake(),
                    _ => unreachable!(),
                };
                if failed != 0 { return Err(()); }
            }
            #[cfg(feature = "h2ded_target")]
            _ => unreachable!(),
        }
        Ok(false)
    })
}

#[no_mangle]
pub unsafe extern "C" fn Host_Frame(delta: f32) {
    static mut TOTAL: f64 = 0.0;
    static mut COUNT: c_int = 0;
    // A command can change serverprofile during the frame. Only the value
    // on entry decides whether it belongs to the current sample window.
    if serverprofile.integer == 0 {
        Host_RunFrame(delta);
        return;
    }
    let start = Sys_DoubleTime();
    Host_RunFrame(delta);
    TOTAL += Sys_DoubleTime() - start;
    COUNT += 1;
    if COUNT == 1000 {
        let millis = crate::c_cast::cvt_c_f64(TOTAL * 1000.0 / f64::from(COUNT));
        TOTAL = 0.0;
        COUNT = 0;
        let mut clients: c_int = 0;
        for i in 0..svs.maxclients {
            clients += c_int::from((*svs.clients.add(i as usize)).active != 0);
        }
        CON_Printf(
            PRINT_NORMAL,
            c"serverprofile: %2i clients %2i msec\n".as_ptr(),
            clients,
            millis,
        );
    }
}
