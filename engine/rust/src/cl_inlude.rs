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

enum Action {
    Ready,
    LoadStrings,
    BadNumber,
}

#[repr(C)]
struct Fields {
    oem: *const c_int,
    time: *const f64,
    realtime: *const f64,
    intermission: *mut c_int,
    completed: *mut c_int,
    message: *mut c_int,
    flags: *mut c_int,
    picture: *mut *const c_char,
    lasting: *mut c_int,
    next: *mut c_int,
}

#[cfg(feature = "engine_storage")]
const F: Fields = unsafe {
    use crate::cl_storage::cl;
    Fields {
        oem: &raw const crate::quakefs::oem.integer,
        time: &raw const cl.time,
        realtime: &raw const crate::host_frame::realtime,
        intermission: &raw mut cl.intermission,
        completed: &raw mut cl.completed_time,
        message: &raw mut cl.message_index,
        flags: &raw mut cl.intermission_flags,
        picture: &raw mut cl.intermission_pic,
        lasting: &raw mut cl.lasting_time,
        next: &raw mut cl.intermission_next,
    }
};

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    #[link_name = "Intermission_Fields"]
    static F: Fields;
    fn Host_LoadStrings();
    fn Host_RecordError(message: *const c_char);
    fn va(format: *const c_char, ...) -> *mut c_char;
}

// Publish the entire screen before an abort or a reentrant strings load.
// quake_finale is a separate mode, not part of the H2 page sequence.
#[no_mangle]
pub unsafe extern "C" fn CL_TrySetupIntermission(num: c_int) -> c_int {
    let f = &F;
    *f.intermission = if *f.oem != 0 && num == 1 { 9 } else { num };
    *f.lasting = 0;
    *f.next = 0;
    let mut clock = *f.time;
    let mut action = Action::Ready;
    (*f.message, *f.flags, *f.picture) = match *f.intermission {
        1 => (395, 0, c"gfx/meso.lmp".as_ptr()),
        2 => (396, 0, c"gfx/egypt.lmp".as_ptr()),
        3 => (397, 0, c"gfx/roman.lmp".as_ptr()),
        4 => (398, 0, c"gfx/castle.lmp".as_ptr()),
        // The demo cannot run with the mission pack's differently indexed table.
        5 => (408, 0, c"gfx/castle.lmp".as_ptr()),
        6 | 7 => {
            // Eidolon's first two pages advance automatically; the third stays up.
            *f.lasting = 15;
            *f.next = num + 1;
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
            clock = *f.realtime;
            action = Action::LoadStrings;
            (561, NOT_CONNECTED | NO_MENUS, c"gfx/end-3.lmp".as_ptr())
        }
        _ => {
            action = Action::BadNumber;
            (c_int::MAX, 0, ptr::null())
        }
    };
    *f.completed = cvt_c_f64(clock);
    match action {
        Action::Ready => 0,
        Action::LoadStrings => crate::vm_callback::invoke(Host_LoadStrings).is_err() as c_int,
        Action::BadNumber => {
            Host_RecordError(va(c"CL_SetupIntermission: Bad intermission number %d".as_ptr(), *f.intermission));
            1
        }
    }
}
