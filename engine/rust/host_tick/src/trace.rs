// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

use crate::host_tick::{Action, Plan, Schedule};

// The standalone C trace recorder supplies only the observable operations.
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
        Schedule::listen(plan, *frame, split)
    };
    schedule.drive(
        frame,
        || (*active, *paused, *clients),
        |op| {
            let event = match op {
                FrameTime | SubstepTime => {
                    *qc = *frame as f32;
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
            let result = record(event.into());
            if matches!(op, Clients | Physics) && result != 0 {
                Err(())
            } else {
                Ok(result != 0)
            }
        },
    )
}
