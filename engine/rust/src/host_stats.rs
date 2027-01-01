// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::client_static::cls;
use crate::cl_storage::cl;
use crate::cvar::{CvarC, CVAR_ARCHIVE};
use crate::host_state::host_frametime;
use crate::cvar::game::skill;
use crate::server_client_h2::sv;
use core::ffi::c_char;
use core::ptr;

pub(crate) static mut cl_titlestats: CvarC = CvarC::new(c"cl_titlestats", c"1", CVAR_ARCHIVE);

#[no_mangle]
pub static mut devstats: CvarC = CvarC::new(c"devstats", c"0", 0);

// devstats_t in client.h. The target asserts each slot before exposing
// the two arrays to the overlay and the stream counter.
// The Streams row counts rendered segments and layers from the previous
// pass, not the number of keyed beams active now.
pub(crate) const STREAM_ENTITIES: usize = 5;
#[no_mangle]
pub static mut dev_stats: [i32; 7] = [0; 7];
#[no_mangle]
pub static mut dev_peakstats: [i32; 7] = [0; 7];

#[forbid(unsafe_code)]
mod display {
    use core::ffi::c_char;

    pub(super) fn effects(words: &[u32]) -> i32 {
        words.iter().map(|word| word.count_ones() as i32).sum()
    }

    pub(super) fn peaks(stats: &[i32; 7], peak: &mut [i32; 7]) {
        for (&current, high) in stats.iter().zip(peak) {
            *high = (*high).max(current);
        }
    }

    // At most eight title updates per second.
    pub(super) fn due(remaining: &mut f32, elapsed: f32) -> bool {
        *remaining -= elapsed;
        if *remaining > 0.0 {
            return false;
        }
        *remaining = 0.125;
        true
    }

    pub(super) fn level_name(level: &[c_char; 40]) -> [c_char; 40] {
        // The gold glyph row shares its low seven bits with the normal row.
        let mut plain = [0; 40];
        for (&glyph, dst) in level.iter().zip(&mut plain[..39]) {
            if glyph == 0 {
                break;
            }
            *dst = (glyph as u8 & 0x7f).max(b' ') as c_char;
        }
        plain
    }

    // Compare only the terminated prefix; bytes past an old NUL are stale.
    pub(super) fn changed(last: &mut [c_char; 192], text: &[c_char; 192]) -> bool {
        let end = text.iter().position(|&ch| ch == 0).expect("terminated title");
        if last[..=end] == text[..=end] {
            return false;
        }
        last[..=end].copy_from_slice(&text[..=end]);
        true
    }
}

/// Sample after both effect and temporary entity updates. Packet size,
/// server edicts and streams retain the values published by their owners.
///
/// # Safety
/// The host thread must own the client, light pool and stats arrays.
pub(crate) unsafe fn sample() {
    // SAFETY: the host owns all counters; finish reading the effect bitset
    // before querying lights and updating the independent high-water marks.
    if unsafe { devstats.integer } == 0 {
        return;
    }
    unsafe {
        dev_stats[2] = crate::cl_storage::cl_numvisedicts;
        dev_stats[3] = cl.num_efrags;
        dev_stats[4] = display::effects(&*(&raw const cl.active_effects));
    }
    // SAFETY: these disjoint arrays are borrowed only for the pure peak pass.
    unsafe {
        dev_stats[6] = crate::cl_entities::active_lights(cl.time);
        display::peaks(&*(&raw const dev_stats), &mut *(&raw mut dev_peakstats));
    }
}

extern "C" {
    fn VID_SetWindowTitle(title: *const c_char);
}
use crate::libc_ffi::{EDICT_NUM, q_snprintf};

/// # Safety
/// The host thread owns title state and the client's terminated map name.
/// The video backend must consume the title synchronously.
unsafe fn title() {
    static mut REMAINING: f32 = 0.0;
    static mut LAST: [c_char; 192] = [0; 192];
    // SAFETY: the timer borrow ends before formatting or entering video code.
    if !display::due(unsafe { &mut *(&raw mut REMAINING) }, unsafe { host_frametime } as f32) {
        return;
    }
    // A blank prefix restores the stock title, even when stats are disabled.
    let mut text = [0; 192];
    // SAFETY: the host owns the client's fixed map-name field.
    let map = unsafe { &raw const cl.map_name }.cast::<c_char>();
    // SAFETY: only read the current map name after signon has completed.
    if unsafe { cl_titlestats.integer != 0 && cls.state == 2 && cls.signon == 4 && *map != 0 } {
        // SAFETY: the level field has 40 bytes; no client borrow survives formatting.
        let plain = display::level_name(unsafe { &*(&raw const cl.level_name) });
        let (difficulty, kills, total) = unsafe { (skill.integer, cl.stats[14], cl.stats[12]) };
        // SAFETY: each format matches the terminated names and three integer
        // arguments; q_snprintf terminates within the provided local buffer.
        if plain[0] != 0 {
            unsafe {
                q_snprintf(
                    text.as_mut_ptr(), text.len(),
                    c"%s (%s)  |  skill %d  |  %d/%d kills  -  ".as_ptr(),
                    plain.as_ptr(), map, difficulty, kills, total,
                );
            }
        } else {
            unsafe {
                q_snprintf(
                    text.as_mut_ptr(), text.len(),
                    c"%s  |  skill %d  |  %d/%d kills  -  ".as_ptr(),
                    map, difficulty, kills, total,
                );
            }
        }
    }
    // SAFETY: release the private title cache before calling the window manager.
    if display::changed(unsafe { &mut *(&raw mut LAST) }, &text) {
        let prefix = if text[0] == 0 { ptr::null() } else { text.as_ptr() };
        // SAFETY: null resets the title, otherwise the local buffer lives through the call.
        unsafe { VID_SetWindowTitle(prefix) };
    }
}

/// # Safety
/// Requires `title`'s host and video context and a valid edict range for an
/// active local server.
pub(crate) unsafe fn update() {
    // SAFETY: enter video code before consulting any server state.
    unsafe { title() };
    // Skip the linear scan unless requested. A remote client's last local
    // count stays intact: the remote server's allocation is unknown here.
    // SAFETY: read the live range only after the window title callback returns.
    if unsafe { devstats.integer != 0 && sv.active != 0 } {
        let mut count = 0;
        for i in 0..unsafe { sv.map.num_edicts } {
            // SAFETY: EDICT_NUM uses the current map's stride for this in-range slot.
            let ent = unsafe { EDICT_NUM(i) }.cast::<crate::edict_h2::Edict>();
            count += (unsafe { (*ent).free } == 0) as i32;
        }
        // SAFETY: this slot belongs to the host's local-server scan.
        unsafe { dev_stats[1] = count };
    }
}
