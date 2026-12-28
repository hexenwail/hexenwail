// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::client_static::cls;
use crate::cvar::{CvarC, CVAR_ARCHIVE};
use crate::host_frame::{drive, host_framerate, host_frametime, host_timescale, realtime};
use crate::host_tick::{Host_FilterTime, Host_PhysInterval, Host_PlanTicks, Schedule};
use crate::server_client_h2::{PRINT_NORMAL, PRINT_SAFE};
use crate::cl_demo::{outcome, DemoResult, Outcome};
use crate::vm_callback::status;
use core::ffi::c_char;

#[no_mangle]
pub static mut host_tick_remainder: f64 = 0.0;
#[no_mangle]
pub static mut host_framecount: i32 = 0;
#[no_mangle]
pub static mut host_maxfps: CvarC = CvarC::new(c"host_maxfps", c"72", CVAR_ARCHIVE);
#[no_mangle]
pub static mut startmap: CvarC = CvarC::new(c"startmap", c"", 0);
pub(crate) static mut host_speeds: CvarC = CvarC::new(c"host_speeds", c"0", 0);
pub(crate) static mut cl_fixangle_hold: CvarC =
    CvarC::new(c"cl_fixangle_hold", c"0.06", CVAR_ARCHIVE);
// Session only: air acceleration depends on ticks, not just elapsed time.
pub(crate) static mut sv_physfps: CvarC = CvarC::new(c"sv_physfps", c"72", 0);

extern "C" {
    fn rand() -> i32;
    fn VID_MenuGetVSync() -> i32;
    fn Sys_DoubleTime() -> f64;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Host_TryEvents() -> i32;
    fn Host_TryInput(hold: f64) -> i32;
    fn Host_TryScreen() -> i32;
    fn Host_TryAudio() -> i32;
}

pub(crate) unsafe extern "C" fn map_checks_changed(var: *mut CvarC) {
    static mut SHOWN: bool = false;
    if (*var).integer != 0 && !SHOWN {
        SHOWN = true;
        CON_Printf(
            PRINT_SAFE,
            c"Note: %s overrides gl_zfix, r_oit and r_alphasort\n".as_ptr(),
            (*var).name,
        );
    }
}

pub(crate) unsafe extern "C" fn tick_changed(var: *mut CvarC) {
    if (*var).value != 72.0 {
        CON_Printf(PRINT_SAFE, c"Note: sv_physfps %s is not the stock tick; movement and physics feel differs from 72\n".as_ptr(), (*var).string);
    }
}

// The C frame holds the recovery target. Abort only after dropping the Rust
// frame so the diagnostic can safely disconnect a client and reenter QC.
#[no_mangle]
pub unsafe extern "C" fn Host_TryRenderFrame(delta: f32, split: i32) -> Outcome {
    outcome(render(delta, split).map(|()| 0))
}

unsafe fn render(delta: f32, split: i32) -> DemoResult<()> {
    static mut LAST: f64 = 0.0;
    static mut ACCUM: f64 = 0.0;
    static mut FLUSHED: f64 = 0.0;
    static mut SERVER: f64 = 0.0;
    static mut SCREEN: f64 = 0.0;
    static mut END: f64 = 0.0;
    rand();
    if Host_FilterTime(
        &raw mut realtime,
        &raw mut LAST,
        &raw mut host_frametime,
        delta,
        host_framerate.value,
        host_timescale.value,
        host_maxfps.value,
        cls.timedemo,
        VID_MenuGetVSync(),
    ) == 0
    {
        return Ok(());
    }
    status(Host_TryEvents())?;
    crate::cmd::execute_buffer()?;
    crate::net_main_h2::NET_Poll();
    #[cfg(not(target_arch = "wasm32"))]
    crate::host_async::Host_DrainSaveError();
    crate::sv_main_init::Host_GetConsoleCommands();

    // Sample at render rate, but keep a forced view latched across two ticks.
    let interval = Host_PhysInterval(sv_physfps.value);
    let mut hold = cl_fixangle_hold.value as f64;
    if hold > 0.0 && hold < 2.0 * interval {
        hold = 2.0 * interval;
    }
    status(Host_TryInput(hold))?;
    let plan = Host_PlanTicks(
        &raw mut ACCUM,
        host_frametime,
        interval,
        (host_framerate.value > 0.0) as i32,
        &raw mut host_tick_remainder,
    );
    status(drive(Schedule::listen(plan, host_frametime, split)))?;
    crate::host_client_commands::receive::frame()?;
    if host_speeds.integer != 0 {
        SERVER = Sys_DoubleTime();
    }
    status(Host_TryScreen())?;
    if host_speeds.integer != 0 {
        SCREEN = Sys_DoubleTime();
    }
    status(Host_TryAudio())?;
    // Bound write frequency while a settings slider is being dragged.
    if crate::cvar::Cvar_ConfigDirty() != 0 && realtime - FLUSHED >= 2.0 {
        crate::host_config::Host_WriteConfiguration(c"config.cfg".as_ptr());
        FLUSHED = realtime;
    }
    crate::host_stats::update();
    if host_speeds.integer != 0 {
        let millis = |seconds: f64| crate::c_cast::cvt_c_f64(seconds * 1000.0);
        let server = millis(SERVER - END);
        END = Sys_DoubleTime();
        let gfx = millis(SCREEN - SERVER);
        let snd = millis(END - SCREEN);
        CON_Printf(
            PRINT_NORMAL,
            c"%3i tot %3i server %3i gfx %3i snd\n".as_ptr(),
            server.wrapping_add(gfx).wrapping_add(snd),
            server,
            gfx,
            snd,
        );
    }
    host_framecount = host_framecount.wrapping_add(1);
    Ok(())
}
