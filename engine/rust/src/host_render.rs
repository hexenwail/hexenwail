// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

use crate::c_rand as rand;
extern "C" {
    fn VID_MenuGetVSync() -> i32;
    fn Sys_DoubleTime() -> f64;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Host_TryEvents() -> i32;
    fn Host_TryInput(hold: f64) -> i32;
    fn Host_TryScreen() -> i32;
    fn Host_TryAudio() -> i32;
}

#[forbid(unsafe_code)]
mod timing {
    // Sample at render rate, but keep a forced view latched across two ticks.
    pub(super) fn input_hold(hold: f64, interval: f64) -> f64 {
        if hold > 0.0 && hold < 2.0 * interval { 2.0 * interval } else { hold }
    }

    pub(super) fn speeds(previous: f64, server: f64, screen: f64, end: f64) -> [i32; 4] {
        let millis = |seconds: f64| crate::c_cast::cvt_c_f64(seconds * 1000.0);
        let server_ms = millis(server - previous);
        let gfx = millis(screen - server);
        let snd = millis(end - screen);
        [server_ms.wrapping_add(gfx).wrapping_add(snd), server_ms, gfx, snd]
    }
}

/// # Safety
/// Host-thread cvar dispatch must supply a registered cvar with a live name.
pub(crate) unsafe extern "C" fn map_checks_changed(var: *mut CvarC) {
    static mut SHOWN: bool = false;
    // SAFETY: the private latch belongs to cvar dispatch. Set it before
    // entering console code so nested changes don't repeat the message.
    if unsafe { (*var).integer != 0 && !SHOWN } {
        // SAFETY: the registered name is a C string consumed by the sole %s.
        unsafe {
            SHOWN = true;
            CON_Printf(
                PRINT_SAFE,
                c"Note: %s overrides gl_zfix, r_oit and r_alphasort\n".as_ptr(),
                (*var).name,
            );
        }
    }
}

/// # Safety
/// Host-thread cvar dispatch must supply a live cvar and terminated value.
pub(crate) unsafe extern "C" fn tick_changed(var: *mut CvarC) {
    // SAFETY: read the current value and pass its string only to the print call.
    if unsafe { (*var).value } != 72.0 {
        unsafe {
            CON_Printf(PRINT_SAFE, c"Note: sv_physfps %s is not the stock tick; movement and physics feel differs from 72\n".as_ptr(), (*var).string);
        }
    }
}

/// # Safety
/// Run on the host thread with initialized client, server and platform state.
/// The calling C frame must own the recovery target and only propagate an
/// abort after Rust returns; diagnostics may disconnect a client and reenter QC.
#[no_mangle]
pub unsafe extern "C" fn Host_TryRenderFrame(delta: f32, split: i32) -> Outcome {
    // SAFETY: the C frame remains in charge of recovery through both steps.
    let result = unsafe { render(delta, split) };
    unsafe { outcome(result.map(|()| 0)) }
}

/// # Safety
/// Requires the host state and callback recovery boundary of `Host_TryRenderFrame`.
unsafe fn render(delta: f32, split: i32) -> DemoResult<()> {
    static mut LAST: f64 = 0.0;
    static mut ACCUM: f64 = 0.0;
    static mut FLUSHED: f64 = 0.0;
    static mut SERVER: f64 = 0.0;
    static mut SCREEN: f64 = 0.0;
    static mut END: f64 = 0.0;
    // SAFETY: advance the engine RNG even on rejected frames. The filter
    // gets three distinct host clocks and only scalar cvar/client snapshots.
    let accepted = unsafe {
        rand();
        Host_FilterTime(
            &raw mut realtime,
            &raw mut LAST,
            &raw mut host_frametime,
            delta,
            host_framerate.value,
            host_timescale.value,
            host_maxfps.value,
            cls.timedemo,
            VID_MenuGetVSync(),
        )
    };
    if accepted == 0 {
        return Ok(());
    }
    // SAFETY: each callback gets the host thread without borrowed engine
    // state. Stop immediately on cancellation, before polling or sampling.
    status(unsafe { Host_TryEvents() })?;
    unsafe { crate::cmd::execute_buffer() }?;
    // SAFETY: the network and console queues are initialized on this host.
    unsafe { crate::net_main_h2::NET_Poll() };
    #[cfg(not(target_arch = "wasm32"))]
    unsafe { crate::host_async::Host_DrainSaveError() };
    unsafe { crate::sv_main_init::Host_GetConsoleCommands() };

    // SAFETY: read the live cvars after commands; the input bridge catches
    // aborts and sees only a scalar hold duration.
    let interval = Host_PhysInterval(unsafe { sv_physfps.value });
    let hold = timing::input_hold(unsafe { cl_fixangle_hold.value } as f64, interval);
    status(unsafe { Host_TryInput(hold) })?;
    // SAFETY: independent accumulator and remainder, owned by the host
    // thread. The plan consumes the post-input clock before reentering QC.
    let plan = unsafe {
        Host_PlanTicks(
            &raw mut ACCUM,
            host_frametime,
            interval,
            (host_framerate.value > 0.0) as i32,
            &raw mut host_tick_remainder,
        )
    };
    // SAFETY: checked frame dispatch and receive return on every abort;
    // neither borrows the clocks across a nested host operation.
    status(unsafe { drive(Schedule::listen(plan, host_frametime, split)) })?;
    unsafe { crate::host_client_commands::receive::frame() }?;
    // SAFETY: the host owns the timing slots. Recheck the live switch on
    // both sides of the screen callback, which may change it or abort.
    if unsafe { host_speeds.integer } != 0 {
        unsafe { SERVER = Sys_DoubleTime() };
    }
    status(unsafe { Host_TryScreen() })?;
    if unsafe { host_speeds.integer } != 0 {
        unsafe { SCREEN = Sys_DoubleTime() };
    }
    // SAFETY: use the audio recovery bridge before any end-of-frame work.
    status(unsafe { Host_TryAudio() })?;
    // Bound write frequency while a settings slider is being dragged.
    // SAFETY: FLUSHED is host local. Read realtime again after the config
    // writer returns; the filename is static and terminated.
    if crate::cvar::Cvar_ConfigDirty() != 0 && unsafe { realtime - FLUSHED } >= 2.0 {
        unsafe {
            crate::host_config::Host_WriteConfiguration(c"config.cfg".as_ptr());
            FLUSHED = realtime;
        }
    }
    // SAFETY: the host still owns the video backend and live client state.
    unsafe { crate::host_stats::update() };
    // SAFETY: read the clocks after the title callback and publish the new
    // end time before printing the four integer durations.
    if unsafe { host_speeds.integer } != 0 {
        let previous = unsafe { END };
        unsafe { END = Sys_DoubleTime() };
        let [total, server, gfx, snd] = unsafe { timing::speeds(previous, SERVER, SCREEN, END) };
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%3i tot %3i server %3i gfx %3i snd\n".as_ptr(),
                total, server, gfx, snd,
            );
        }
    }
    // SAFETY: only a completed host frame advances this counter.
    unsafe { host_framecount = host_framecount.wrapping_add(1) };
    Ok(())
}
