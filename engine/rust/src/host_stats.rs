// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::client_static::cls;
use crate::cvar::{CvarC, CVAR_ARCHIVE};
use crate::host_frame::host_frametime;
use crate::host_rules::skill;
use crate::server_client_h2::sv;
use core::ffi::{c_char, CStr};
use core::ptr;

pub(crate) static mut cl_titlestats: CvarC = CvarC::new(c"cl_titlestats", c"1", CVAR_ARCHIVE);

#[no_mangle]
pub static mut devstats: CvarC = CvarC::new(c"devstats", c"0", 0);

// devstats_t in client.h. The target asserts each slot before exposing
// the two arrays to the overlay and the stream counter.
#[no_mangle]
pub static mut dev_stats: [i32; 7] = [0; 7];
#[no_mangle]
pub static mut dev_peakstats: [i32; 7] = [0; 7];

#[repr(C)]
struct ClientStats {
    map: *const c_char,
    level: *const c_char,
    kills: *const i32,
    total: *const i32,
    efrags: *const i32,
    active_effects: *const [u32; 8],
    time: *const f64,
}

// Sample after both effect and temporary entity updates. Packet size,
// server edicts and streams retain the values published by their owners.
#[no_mangle]
pub unsafe extern "C" fn CL_UpdateDevStats() {
    if devstats.integer == 0 { return; }
    let f = &CL_Stats;
    dev_stats[2] = cl_numvisedicts;
    dev_stats[3] = *f.efrags;
    dev_stats[4] = (*f.active_effects).iter().map(|word| word.count_ones() as i32).sum();
    dev_stats[6] = crate::cl_entities::active_lights(*f.time);
    for i in 0..7 {
        dev_peakstats[i] = dev_peakstats[i].max(dev_stats[i]);
    }
}

extern "C" {
    static CL_Stats: ClientStats;
    static mut cl_numvisedicts: i32;
    fn EDICT_NUM(index: i32) -> *mut u8;
    fn VID_SetWindowTitle(title: *const c_char);
    fn q_snprintf(dst: *mut c_char, len: usize, fmt: *const c_char, ...) -> i32;
}

// At most eight title updates per second. Avoid a window-manager round trip
// when the text hasn't changed, including when the stats are disabled.
unsafe fn title(map: *const c_char, level: *const c_char, kills: i32, total: i32) {
    static mut REMAINING: f32 = 0.0;
    static mut LAST: [c_char; 192] = [0; 192];
    REMAINING -= host_frametime as f32;
    if REMAINING > 0.0 {
        return;
    }
    REMAINING = 0.125;
    let mut text = [0; 192];
    if cl_titlestats.integer != 0 && cls.state == 2 && cls.signon == 4 && *map != 0 {
        // The gold glyph row shares its low seven bits with the normal row.
        let mut plain = [0; 40];
        for (i, dst) in plain[..39].iter_mut().enumerate() {
            let glyph = *level.add(i) as u8;
            if glyph == 0 {
                break;
            }
            *dst = (glyph & 0x7f).max(b' ') as c_char;
        }
        if plain[0] != 0 {
            q_snprintf(
                text.as_mut_ptr(),
                text.len(),
                c"%s (%s)  |  skill %d  |  %d/%d kills  -  ".as_ptr(),
                plain.as_ptr(),
                map,
                skill.integer,
                kills,
                total,
            );
        } else {
            q_snprintf(
                text.as_mut_ptr(),
                text.len(),
                c"%s  |  skill %d  |  %d/%d kills  -  ".as_ptr(),
                map,
                skill.integer,
                kills,
                total,
            );
        }
    }
    let current = CStr::from_ptr(text.as_ptr());
    let last = (&raw mut LAST).cast::<c_char>();
    if current != CStr::from_ptr(last) {
        ptr::copy_nonoverlapping(text.as_ptr(), last, current.to_bytes_with_nul().len());
        VID_SetWindowTitle(if text[0] == 0 {
            ptr::null()
        } else {
            text.as_ptr()
        });
    }
}

pub(crate) unsafe fn update() {
    let f = &CL_Stats;
    title(f.map, f.level, *f.kills, *f.total);
    // Skip the linear scan unless requested. A remote client's last local
    // count stays intact: the remote server's allocation is unknown here.
    if devstats.integer != 0 && sv.active != 0 {
        let mut count = 0;
        for i in 0..sv.map.num_edicts {
            let ent = EDICT_NUM(i).cast::<crate::edict_h2::Edict>();
            count += ((*ent).free == 0) as i32;
        }
        dev_stats[1] = count;
    }
}
