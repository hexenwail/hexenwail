// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;
use crate::server_client_h2::{svs, PRINT_NORMAL};
use core::ffi::{c_char, c_int};

#[no_mangle]
pub static mut host_parms: *mut crate::host_args::QuakeParmsC = core::ptr::null_mut();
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

#[forbid(unsafe_code)]
mod profile {
    pub(super) struct Window {
        total: f64,
        count: i32,
    }

    impl Window {
        pub(super) const EMPTY: Self = Self { total: 0.0, count: 0 };

        pub(super) fn sample(&mut self, seconds: f64) -> Option<i32> {
            self.total += seconds;
            self.count += 1;
            if self.count != 1000 {
                return None;
            }
            let ms = crate::c_cast::cvt_c_f64(self.total * 1000.0 / f64::from(self.count));
            *self = Self::EMPTY;
            Some(ms)
        }
    }
}

/// # Safety
/// Run on the initialized dedicated host thread with no borrowed command,
/// network, server or VM state. Dedicated errors terminate the process.
#[cfg(feature = "h2ded_target")]
unsafe fn Host_RunFrame(delta: f32) {
    use crate::host_tick::{Host_FilterTime, Schedule};
    extern "C" {
        fn rand() -> c_int;
    }
    // SAFETY: the host thread owns the cvars and clocks. Null selects h2ded.
    unsafe {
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
    }
    // SAFETY: each dispatcher runs synchronously; none borrows the other's state.
    unsafe {
        crate::cmd::Cbuf_Execute();
        crate::net_main_h2::NET_Poll();
        crate::sv_main_init::Host_GetConsoleCommands();
    }
    // SAFETY: no state retained from commands; the schedule reads live fields.
    unsafe { drive(Schedule::dedicated()) };
}

/// # Safety
/// Supply the schedule for this host variant on its frame thread. The server
/// must provide live VM globals whenever active. Release engine borrows before
/// entry; callbacks may run gamecode, disconnect, or cancel the frame.
pub(crate) unsafe fn drive(schedule: crate::host_tick::Schedule) -> i32 {
    use crate::host_tick::Action;
    use crate::server_client_h2::{sv, sv_globals};
    #[cfg(feature = "h2ded_target")]
    extern "C" { fn SV_SendClientMessagesQuake(); }
    #[cfg(not(feature = "h2ded_target"))]
    extern "C" {
        fn Host_TryAccept() -> i32;
        fn Host_TryGates() -> i32;
        fn Host_TryFixtures() -> i32;
        fn Host_TryTrace() -> i32;
        fn Host_TrySendQuake() -> i32;
        fn Key_GetDest() -> i32;
    }
    // SAFETY: these host-thread globals survive a disconnect. Return copies
    // so commands can change all three before the next transition.
    let state = || unsafe { (sv.active, sv.paused, svs.maxclients) };
    let run = |op| {
        match op {
            // SAFETY: the active server binds the VM slot; never cache it.
            Action::FrameTime | Action::SubstepTime => unsafe {
                *sv_globals.frametime = host_frametime as f32;
            },
            // SAFETY: active-frame services use current server storage. No
            // references into it survive client or physics callbacks.
            Action::Clear => unsafe { crate::sv_main_datagram::SV_ClearDatagram() },
            Action::Stats => unsafe { crate::sv_quakestats::SV_UpdateQuakeStats() },
            Action::Clients => unsafe { crate::sv_input_h2::run_clients() }.map_err(|_| ())?,
            Action::Physics => unsafe { crate::sv_phys_move::physics_frame() }.map_err(|_| ())?,
            #[cfg(feature = "h2ded_target")]
            // SAFETY: dedicated services run on the host thread without recovery.
            other => unsafe {
                match other {
                    Action::Accept => crate::sv_main_connect::SV_CheckForNewClients(),
                    Action::Send => SV_SendClientMessagesQuake(),
                    _ => unreachable!(),
                }
            },
            #[cfg(not(feature = "h2ded_target"))]
            // SAFETY: client input and autosave are live only on the listen host.
            Action::KeyDest => return Ok(unsafe { Key_GetDest() } == 0),
            #[cfg(not(feature = "h2ded_target"))]
            Action::Autosave => unsafe { crate::host_autosave::check() }.map_err(|_| ())?,
            #[cfg(not(feature = "h2ded_target"))]
            other => {
                // SAFETY: checked listen callbacks catch errors beneath Rust.
                // Only the status survives; do not consult the old VM on failure.
                let failed = unsafe {
                    match other {
                        Action::LocalCommand | Action::RemoteCommand => crate::cl_input::CL_SendCmd(),
                        Action::Accept => Host_TryAccept(),
                        Action::Gates => Host_TryGates(),
                        Action::Fixtures => Host_TryFixtures(),
                        Action::Trace => Host_TryTrace(),
                        Action::Send => Host_TrySendQuake(),
                        _ => unreachable!(),
                    }
                };
                if failed != 0 { return Err(()); }
            }
        }
        Ok(false)
    };
    // SAFETY: the global clock has stable storage and neither closure keeps
    // references across operations. C propagates cancellation after we return.
    unsafe { schedule.drive(&raw mut host_frametime, state, run) }
}

/// # Safety
/// Enter on the initialized engine thread without outstanding borrows of
/// engine state. Graphical recovery must stay inside the C Host_RunFrame call.
#[no_mangle]
pub unsafe extern "C" fn Host_Frame(delta: f32) {
    static mut WINDOW: profile::Window = profile::Window::EMPTY;
    // A command can change serverprofile during the frame. Only the value
    // on entry decides whether it belongs to the current sample window.
    // SAFETY: the host owns this cvar and clock. Finish both reads before
    // entering gamecode; a disabled profile must not sample the system clock.
    let start = unsafe { (serverprofile.integer != 0).then(|| Sys_DoubleTime()) };
    // SAFETY: no live engine reference crosses the C recovery point.
    unsafe { Host_RunFrame(delta) };
    let Some(start) = start else { return };
    // SAFETY: sample only after returning to the host, without borrowing the
    // window across time queries or printing.
    let elapsed = unsafe { Sys_DoubleTime() } - start;
    let window = &raw mut WINDOW;
    // SAFETY: private, host-thread storage; sample makes no callbacks.
    let Some(millis) = (unsafe { (*window).sample(elapsed) }) else { return };
    // SAFETY: the post-frame client array covers maxclients slots. No calls
    // can replace it during the count; zero clients requires no pointer access.
    let (base, count) = unsafe { (svs.clients, svs.maxclients) };
    let mut clients: c_int = 0;
    for i in 0..count {
        // SAFETY: i is in the current server's allocated prefix.
        clients += c_int::from(unsafe { (*base.add(i as usize)).active } != 0);
    }
    // SAFETY: both variadic arguments are C ints matching the static format.
    unsafe {
        CON_Printf(
            PRINT_NORMAL,
            c"serverprofile: %2i clients %2i msec\n".as_ptr(),
            clients,
            millis,
        );
    }
}
