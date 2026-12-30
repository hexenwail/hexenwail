// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

use crate::host_tick::{Action, Plan, Schedule};

/// Drive ticks against the standalone C trace recorder.
///
/// # Safety
/// Keep both clocks writable and all three state fields readable for the
/// entire drive. The recorder may update them but must not invalidate them.
#[no_mangle]
pub unsafe extern "C" fn Host_TestDriveTicks(
    plan: Plan,
    dedicated: i32,
    split: i32,
    frame: *mut f64,
    qc: *mut f32,
    active: *const i32,
    paused: *const i32,
    clients: *const i32,
    record: unsafe extern "C" fn(i32) -> i32,
) -> i32 {
    use Action::*;
    let schedule = if dedicated != 0 {
        Schedule::dedicated()
    } else {
        // SAFETY: The caller supplies an initialized frame clock.
        Schedule::listen(plan, unsafe { *frame }, split)
    };
    // SAFETY: Read the current state between callbacks, without retaining borrows.
    let state = || unsafe { (*active, *paused, *clients) };
    let run = |op| {
        let event = match op {
            FrameTime | SubstepTime => {
                // SAFETY: Both clocks are live for this synchronous transfer.
                unsafe { *qc = *frame as f32; }
                return Ok(false);
            }
            LocalCommand | RemoteCommand => b'D',
            Clear => b'C',
            Accept => b'A',
            Clients => b'R',
            KeyDest => b'K',
            Gates => b'G',
            Physics => b'P',
            Fixtures => b'F',
            Trace => b'T',
            Stats => b'U',
            Send => b'S',
            Autosave => b'B',
            Begin | Done | Cancelled => unreachable!(),
        };
        // SAFETY: The recorder accepts every event in this trace alphabet.
        let result = unsafe { record(event.into()) };
        if matches!(op, Clients | Physics) && result != 0 {
            Err(())
        } else {
            Ok(result != 0)
        }
    };
    // SAFETY: Both callbacks preserve the writable frame clock throughout.
    unsafe { schedule.drive(frame, state, run) }
}
