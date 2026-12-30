// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II listen and dedicated host clocks and server frames (#294).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// THE FLOATS: the render and physics clocks are double. Raven's alternate
// loop saves the outer step and rounds *each* subtraction to float, but
// compares and subtracts in double. QC sees the last substep even at send.
// Do not replace repeated subtraction in either loop with a quotient: the
// residue decides which side of a tick boundary the next frame lands on.
//
// Rust owns the tick loop. Read live fields after every operation; checked
// callbacks return before C propagates a host error or disconnect.

use core::ffi::c_int;

// The clock replay includes this file in its crate root after other items;
// use outer lint attributes for the four unsafe adapters.
#[forbid(unsafe_code)]
mod clocks {
    use super::{c_int, Plan};

    const MAX_STEP: f64 = 0.1;
    const MAX_SUBSTEPS: c_int = 10;

    pub(super) fn filter(
        delta: f32, elapsed: Option<f64>, fixed: f32, scale: f32,
        maxfps: f32, timedemo: c_int, vsync: c_int,
    ) -> Option<f64> {
        let step = if let Some(elapsed) = elapsed {
            if elapsed < 0.001
                || (timedemo == 0 && maxfps > 0.0 && vsync != 0 && elapsed < 1.0 / f64::from(maxfps))
            {
                return None;
            }
            if elapsed > MAX_STEP { MAX_STEP } else { elapsed }
        } else {
            f64::from(delta).clamp(0.001, 0.05)
        };
        // Scale after the clamp, including when host_framerate pins the step.
        let step = if fixed > 0.0 { f64::from(fixed) } else { step };
        Some(if scale > 0.0 { step * f64::from(scale) } else { step })
    }

    pub(super) fn fixed(frametime: f64) -> Plan {
        // Advance by exactly host_framerate (#139). Cap before adding one so
        // even a saturated float-to-int conversion cannot overflow the budget.
        let mut ticks = ((frametime / MAX_STEP) as c_int).clamp(1, MAX_SUBSTEPS);
        if ticks < MAX_SUBSTEPS && f64::from(ticks) * MAX_STEP < frametime {
            ticks += 1;
        }
        Plan { ticks, step: frametime / f64::from(ticks) }
    }

    pub(super) fn accumulate(accum: &mut f64, frametime: f64, interval: f64) -> Plan {
        *accum += frametime;
        if *accum > MAX_STEP + interval {
            *accum = MAX_STEP + interval;
        }
        let mut ticks = 0;
        while *accum >= interval {
            *accum -= interval;
            ticks += 1;
        }
        Plan { ticks, step: interval }
    }
}

/// A null last-render clock selects h2ded, paced separately by sys_ticrate.
/// Rejected listen frames still advance realtime but not either other clock.
///
/// # Safety
/// Supply aligned, writable clocks with initialized realtime and, if non-null,
/// last_render. The caller must serialize access until this call returns.
#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn Host_FilterTime(
    realtime: *mut f64,
    last_render: *mut f64,
    frame: *mut f64,
    delta: f32,
    fixed: f32,
    scale: f32,
    maxfps: f32,
    timedemo: c_int,
    vsync: c_int,
) -> c_int {
    // SAFETY: the input clocks are initialized and exclusively accessed here.
    let elapsed = unsafe {
        *realtime += f64::from(delta);
        last_render.as_ref().map(|last| *realtime - *last)
    };
    let Some(step) = clocks::filter(delta, elapsed, fixed, scale, maxfps, timedemo, vsync) else {
        return 0;
    };
    if elapsed.is_some() {
        // SAFETY: elapsed came from the non-null listen clock.
        unsafe { *last_render = *realtime };
    }
    // SAFETY: the output is writable, even if not initialized on entry.
    unsafe { *frame = step };
    1
}

#[no_mangle]
pub extern "C" fn Host_PhysInterval(physfps: f32) -> f64 {
    1.0 / f64::from(physfps).clamp(10.0, 250.0)
}

#[repr(C)]
pub struct Plan {
    ticks: c_int,
    step: f64,
}

/// # Safety
/// `remainder` must be writable. For variable ticks, supply an exclusively
/// accessible, initialized accumulator and a Host_PhysInterval step.
#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
pub unsafe extern "C" fn Host_PlanTicks(
    accum: *mut f64,
    frametime: f64,
    interval: f64,
    fixed: c_int,
    remainder: *mut f64,
) -> Plan {
    if fixed != 0 {
        // SAFETY: the caller supplies a writable output. Do not touch accum.
        unsafe { *remainder = 0.0 };
        return clocks::fixed(frametime);
    }
    // SAFETY: this variable-tick call owns the accumulator until planning ends.
    let plan = clocks::accumulate(unsafe { &mut *accum }, frametime, interval);
    // SAFETY: the accumulator borrow ended; publish its exact prediction residue.
    unsafe { *remainder = *accum; }
    plan
}

#[derive(Clone, Copy)]
pub enum Action {
    Begin,
    LocalCommand,
    RemoteCommand,
    FrameTime,
    Clear,
    Accept,
    SubstepTime,
    Clients,
    KeyDest,
    Gates,
    Physics,
    Fixtures,
    Trace,
    Stats,
    Send,
    Autosave,
    Done,
    Cancelled,
}

pub struct Schedule {
    plan: Plan,
    render: f64,
    saved: f32,
    remaining: f32,
    dedicated: c_int,
    split: c_int,
    action: Action,
}

#[forbid(unsafe_code)]
impl Schedule {
    pub fn dedicated() -> Self {
        Self {
            plan: Plan { ticks: 0, step: 0.0 },
            render: 0.0,
            saved: 0.0,
            remaining: 0.0,
            dedicated: 1,
            split: 0,
            action: Action::Begin,
        }
    }

    fn substep(&mut self, frame: &mut f64) -> Action {
        if self.split != 0 {
            let left = f64::from(self.remaining);
            if left > 1.0 / 72.0 {
                *frame = if left > 0.05 { 0.05 } else { left };
                self.remaining = (left - *frame) as f32;
                return Action::SubstepTime;
            }
            *frame = f64::from(self.saved);
        }
        Action::Stats
    }

    fn next(&mut self, frame: &mut f64, active: bool, paused: bool, clients: c_int, result: bool) -> Action {
        use Action::*;
        match self.action {
            Begin if self.dedicated != 0 => if active { FrameTime } else { Done },
            Begin => {
                if self.plan.ticks == 0 {
                    *frame = self.render;
                    return Done;
                }
                self.plan.ticks -= 1;
                *frame = self.plan.step;
                if active { LocalCommand } else { RemoteCommand }
            }
            LocalCommand => if active { FrameTime } else { RemoteCommand },
            FrameTime => Clear,
            Clear => Accept,
            Accept if self.split != 0 => {
                self.saved = *frame as f32;
                self.remaining = self.saved;
                self.substep(frame)
            }
            Accept | SubstepTime => Clients,
            Clients | Physics if result => {
                // Restore the substep clock before C delivers the diagnostic.
                // As in Host_Propagate, the render restore is skipped on abort.
                if self.split != 0 {
                    *frame = f64::from(self.saved);
                }
                Cancelled
            }
            Clients if paused => self.substep(frame),
            Clients if self.dedicated != 0 => Physics,
            Clients if clients <= 1 => KeyDest,
            Clients => Gates,
            KeyDest if !result => self.substep(frame),
            KeyDest => Gates,
            Gates => Physics,
            Physics if self.dedicated != 0 => Stats,
            Physics => Fixtures,
            Fixtures => Trace,
            Trace => self.substep(frame),
            Stats => Send,
            Send if self.dedicated != 0 => Done,
            Send => Autosave,
            Autosave if !active => RemoteCommand,
            Autosave | RemoteCommand => Begin,
            Done | Cancelled => self.action,
        }
    }
    pub fn listen(plan: Plan, render: f64, split: c_int) -> Self {
        Self { plan, render, split, dedicated: 0, ..Self::dedicated() }
    }

    fn advance(&mut self, frame: &mut f64, active: bool, paused: bool, clients: i32, result: bool) -> Action {
        loop {
            self.action = self.next(frame, active, paused, clients, result);
            if !matches!(self.action, Action::Begin) {
                return self.action;
            }
        }
    }
}

#[deny(unsafe_op_in_unsafe_fn)]
impl Schedule {
    /// # Safety
    /// `frame` must point to an initialized, writable clock between callbacks.
    /// Callbacks may change its value but cannot invalidate it, retain a borrow
    /// or perform a non-local exit through the scheduler.
    pub unsafe fn drive(mut self, frame: *mut f64, mut state: impl FnMut() -> (i32, i32, i32),
                        mut run: impl FnMut(Action) -> Result<bool, ()>) -> i32 {
        let mut result = false;
        loop {
            let (active, paused, clients) = state();
            // SAFETY: state() returned, and resume borrows only until run().
            match unsafe { resume(&mut self, frame, active, paused, clients, result.into()) } {
                Action::Done => return 0,
                Action::Cancelled => return 1,
                op => match run(op) {
                    Ok(value) => result = value,
                    // Client and physics failures first restore the substep clock.
                    Err(()) if matches!(op, Action::Clients | Action::Physics) => result = true,
                    Err(()) => return 1,
                },
            }
        }
    }
}

/// Begin is internal between listen ticks.
///
/// # Safety
/// Schedule and clock must be distinct, initialized and exclusively accessible
/// for this transition only. Commands can pause or disconnect after it.
#[deny(unsafe_op_in_unsafe_fn)]
unsafe fn resume(
    schedule: *mut Schedule,
    frame: *mut f64,
    active: c_int,
    paused: c_int,
    clients: c_int,
    result: c_int,
) -> Action {
    // SAFETY: neither reference escapes the callback-free state transition.
    let (state, clock) = unsafe { (&mut *schedule, &mut *frame) };
    state.advance(clock, active != 0, paused != 0, clients, result != 0)
}
