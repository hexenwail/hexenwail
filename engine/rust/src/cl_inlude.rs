// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hexen II intermissions: only the screen number comes from the server.
// Copyright (C) 2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::c_cast::cvt_c_f64;
use core::ffi::{c_char, c_int};
use core::ptr;

// client.h's INTERMISSION_* flags, consumed by both screen renderers.
const NOT_CONNECTED: c_int = 1 << 0;
const NO_MENUS: c_int = 1 << 1;
const PRINT_TOP: c_int = 1 << 3;
const PRINT_TOPMOST: c_int = 1 << 4;
const PRINT_WHITE: c_int = 1 << 5;
const PRINT_DELAY: c_int = 1 << 6;

#[repr(i32)]
pub enum Action {
    Ready,
    LoadStrings,
    BadNumber,
}

// Borrow the target's individual client fields, leaving quake_finale and the
// rest of the live client untouched. The host dispatches the action on return.
#[no_mangle]
pub extern "C" fn h2_setup_intermission(
    num: c_int,
    oem: c_int,
    time: f64,
    realtime: f64,
    intermission: &mut c_int,
    completed_time: &mut c_int,
    message_index: &mut c_int,
    flags: &mut c_int,
    picture: &mut *const c_char,
    lasting_time: &mut c_int,
    next: &mut c_int,
) -> Action {
    *intermission = if oem != 0 && num == 1 { 9 } else { num };
    *lasting_time = 0;
    *next = 0;
    let mut clock = time;
    let mut action = Action::Ready;
    (*message_index, *flags, *picture) = match *intermission {
        1 => (395, 0, c"gfx/meso.lmp".as_ptr()),
        2 => (396, 0, c"gfx/egypt.lmp".as_ptr()),
        3 => (397, 0, c"gfx/roman.lmp".as_ptr()),
        4 => (398, 0, c"gfx/castle.lmp".as_ptr()),
        // The demo cannot run with the mission pack's differently indexed table.
        5 => (408, 0, c"gfx/castle.lmp".as_ptr()),
        6 | 7 => {
            // Eidolon's first two pages advance automatically; the third stays up.
            *lasting_time = 15;
            *next = num + 1;
            let pic = if num == 6 { c"gfx/end-1.lmp" } else { c"gfx/end-2.lmp" };
            (386 + num, PRINT_DELAY | PRINT_WHITE | PRINT_TOP, pic.as_ptr())
        }
        8 => (394, PRINT_DELAY | PRINT_WHITE | PRINT_TOPMOST, c"gfx/end-3.lmp".as_ptr()),
        9 => (391, PRINT_WHITE, c"gfx/castle.lmp".as_ptr()),
        10 => (538, 0, c"gfx/mpend.lmp".as_ptr()),
        11 => (545, 0, c"gfx/mpmid.lmp".as_ptr()),
        12 => {
            // The mission pack menu starts this before connecting to a server:
            // cl.time isn't running and strings.txt may not be loaded yet.
            clock = realtime;
            action = Action::LoadStrings;
            (561, NOT_CONNECTED | NO_MENUS, c"gfx/end-3.lmp".as_ptr())
        }
        _ => {
            action = Action::BadNumber;
            (c_int::MAX, 0, ptr::null())
        }
    };
    *completed_time = cvt_c_f64(clock);
    action
}
