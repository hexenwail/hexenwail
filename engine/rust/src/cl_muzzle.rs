// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Projectile lifetimes and retail weapon tips from hexen2/cl_muzzle.c (#567).

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, CStr};

use crate::server_client_h2::map::MAX_EDICTS;

const RING: usize = 64;
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Sent {
    seq: i32,
    time: f64,
    eye: [f32; 3],
    angles: [f32; 3],
}

#[cfg_attr(test, no_mangle)]
pub static mut mz_hw_ring: [Sent; RING] = [Sent {
    seq: -1,
    time: 0.0,
    eye: [0.0; 3],
    angles: [0.0; 3],
}; RING];

/// # Safety
/// `ring` covers RING aligned, exclusively writable Sent slots. Only the
/// sequence tags are initialized; other fields may still be uninitialized.
#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_RingClear(ring: *mut Sent) {
    for i in 0..RING {
        // SAFETY: i stays in the array. Write just this tag, without
        // borrowing the possibly uninitialized payload of the C slot.
        unsafe { (*ring.add(i)).seq = -1 };
    }
}

// A choked tick may be stamped again when the packet actually goes out.
/// # Safety
/// Supply a writable RING-slot array and two readable, aligned vectors.
/// The selected slot must be exclusive when written.
#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_Record(
    ring: *mut Sent,
    seq: i32,
    time: f64,
    eye: *const [f32; 3],
    angles: *const [f32; 3],
) {
    // SAFETY: snapshot both input vectors before replacing the slot.
    let (eye, angles) = unsafe { (*eye, *angles) };
    // SAFETY: modulo selects a slot within the caller's array.
    unsafe { ring.add(seq as usize % RING).write(Sent { seq, time, eye, angles }) };
}

/// # Safety
/// `ring` is a live RING-slot array cleared or populated by the functions
/// above. A returned slot may only be read until the next write to it.
#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_Sent(ring: *const Sent, seq: i32) -> *const Sent {
    // SAFETY: the bounded slot has an initialized tag even after RingClear.
    let slot = unsafe { ring.add(seq as usize % RING) };
    // SAFETY: only a matching, nonnegative tag promises a complete record.
    if seq >= 0 && unsafe { (*slot).seq } == seq {
        slot
    } else {
        core::ptr::null()
    }
}

// Search newest first: the ordinary exact ack needs just one probe. Never
// use an unacknowledged camera or one a full ring behind the ack.
/// # Safety
/// Uphold `MZ_HW_Sent`'s ring and returned-slot contract throughout the scan.
#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_FiringEye(ring: *const Sent, ack: i32) -> *const Sent {
    if ack < 0 {
        return core::ptr::null();
    }
    for age in 0..RING as i32 {
        // SAFETY: all probes use the same stable, initialized sequence tags.
        let slot = unsafe { MZ_HW_Sent(ring, ack - age) };
        if !slot.is_null() {
            return slot;
        }
    }
    core::ptr::null()
}

// Attack is recorded when the command is sent. The HW-only reset invalidates
// the matching ack and volley clocks without discarding a pending local attack.
#[no_mangle]
pub static mut mz_attacktime: f64 = -1.0;
#[no_mangle]
pub static mut mz_hw_consumed: f64 = -1.0;
#[no_mangle]
pub static mut mz_hw_rtt: f64 = -1.0;
#[cfg_attr(test, no_mangle)]
pub static mut mz_hw_lastack: i32 = -1;
#[no_mangle]
pub static mut mz_hw_tetype: i32 = -1;
#[no_mangle]
pub static mut mz_hw_tetime: f64 = -1.0;
#[no_mangle]
pub static mut mz_hw_pmtype: i32 = -1;
#[no_mangle]
pub static mut mz_hw_pmtime: f64 = -1.0;

// Prediction drew the firing camera a round trip ago. Leave both current
// view pointers untouched if no acknowledged camera survives in the ring.
/// # Safety
/// Call on the client thread with writable pointer outputs disjoint from
/// the ring. Use returned vectors only until the next ring update.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_FiringEye(eye: *mut *const f32, angles: *mut *const f32) {
    // SAFETY: the client owns the static ring and its acknowledgment clock.
    let sent = unsafe { MZ_HW_FiringEye((&raw const mz_hw_ring).cast(), mz_hw_lastack) };
    if !sent.is_null() {
        // SAFETY: the search returned a complete record; only publish raw
        // pointers, not borrows that could survive the next packet.
        unsafe {
            *eye = (&raw const (*sent).eye).cast();
            *angles = (&raw const (*sent).angles).cast();
        }
    }
}

static mut POOL_OFFSET: f64 = 0.0;

// hwsv answers commands immediately. Use their send times so bunched or
// delayed replies don't distort velocity. On a missing ack, advance on the
// local clock with the last measured offset instead of jumping to realtime.
/// # Safety
/// The client thread owns the ring and the pooled-projectile clock.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_PoolClock(now: f64) -> f64 {
    // SAFETY: no packet can overwrite the selected slot during this lookup.
    let sent = unsafe { MZ_HW_Sent((&raw const mz_hw_ring).cast(), mz_hw_lastack).as_ref() };
    // SAFETY: the offset is exclusive and disjoint from the ring.
    let offset = unsafe { &mut *(&raw mut POOL_OFFSET) };
    if let Some(sent) = sent.filter(|s| s.time >= 0.0) {
        *offset = now - sent.time;
        sent.time
    } else {
        now - *offset
    }
}

/// # Safety
/// Run on the client thread with initialized cvars, clock, and readable
/// view vectors. No retained ring pointers may be in use.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_HWSent(sequence: i32) {
    extern "C" {
        static V_ViewOrigin: *mut [f32; 3];
        static V_ViewAngles: *mut [f32; 3];
    }
    // SAFETY: the client owns the registered setting throughout this send.
    if unsafe { crate::cl_init::cl_muzzle_hw.integer } == 0 {
        return;
    }
    // SAFETY: the host supplies stable camera vectors and the global ring
    // is exclusively owned by this send until the record is complete.
    unsafe {
        MZ_HW_Record(
            (&raw mut mz_hw_ring).cast(),
            sequence,
            crate::host_frame::realtime,
            V_ViewOrigin,
            V_ViewAngles,
        );
    }
}

// Advance even when the packet predates opt-in or its ring slot was reused.
// The firing camera falls back to earlier packets; RTT needs an exact match.
/// # Safety
/// The packet thread must own the ack and RTT clocks and the sent ring.
#[cfg(feature = "cl_hw_serverdata")]
pub(crate) unsafe fn acknowledge(ack: i32, enabled: bool, now: f64) {
    // SAFETY: the ack clock is exclusive and disjoint from RTT and the ring.
    let last = unsafe { &mut *(&raw mut mz_hw_lastack) };
    if !enabled || ack == *last {
        return;
    }
    *last = ack;
    // SAFETY: the ring has valid tags and an exact hit is fully initialized.
    let sent = unsafe { MZ_HW_Sent((&raw const mz_hw_ring).cast(), ack).as_ref() };
    if let Some(sent) = sent {
        // SAFETY: no callback or concurrent packet can update this clock.
        let estimate = unsafe { &mut *(&raw mut mz_hw_rtt) };
        *estimate = round_trip(*estimate, now - sent.time);
    }
}

#[cfg(feature = "cl_hw_serverdata")]
#[forbid(unsafe_code)]
fn round_trip(estimate: f64, sample: f64) -> f64 {
    // A backwards clock step is not a network measurement.
    if sample < 0.0 {
        estimate
    } else if estimate < 0.0 {
        sample
    } else {
        estimate + 0.125 * (sample - estimate)
    }
}

/// # Safety
/// The client thread owns both the level clock and the attack stamp.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Attack() {
    // SAFETY: the current time and attack stamp are distinct live scalars.
    unsafe { mz_attacktime = crate::cl_storage::cl.time };
}

/// # Safety
/// The client thread owns all HW clocks and the entire camera ring.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ResetClocks() {
    // SAFETY: invalidate only the HW volley clocks, not a pending attack.
    unsafe {
        mz_hw_consumed = -1.0;
        mz_hw_rtt = -1.0;
        mz_hw_lastack = -1;
        POOL_OFFSET = 0.0;
        mz_hw_tetype = -1;
        mz_hw_tetime = -1.0;
        mz_hw_pmtype = -1;
        mz_hw_pmtime = -1.0;
    }
    // SAFETY: the static array provides exactly RING exclusive records.
    unsafe { MZ_HW_RingClear((&raw mut mz_hw_ring).cast()) };
}

// Per-slot history deliberately survives a demo seek. Only the one-shot
// svc_clear_edicts flags are discarded when restoring a snapshot.
#[derive(Clone, Copy)]
struct Life {
    model: *const u8,
    time: f64,
}
const EMPTY: Life = Life {
    model: core::ptr::null(),
    time: 0.0,
};
static mut LIFE: [Life; MAX_EDICTS as usize] = [EMPTY; MAX_EDICTS as usize];
static mut REMOVED: [u32; (MAX_EDICTS as usize).div_ceil(32)] =
    [0; (MAX_EDICTS as usize).div_ceil(32)];

/// # Safety
/// The client must not update projectile history during this lookup.
/// `model` is only an identity token and is never dereferenced.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_SameLife(num: i32, model: *const u8, now: f64) -> i32 {
    // SAFETY: the client's initialized lifetime table is stable for this call.
    let history = unsafe { &*(&raw const LIFE) };
    let Some(last) = history.get(num as usize) else {
        return 0;
    };
    // ED_Alloc normally holds freed slots for half a second. As before, a
    // same-model reuse during the first two map seconds can look like a resend.
    (model == last.model && now >= last.time && now - last.time < 0.5) as i32
}

/// # Safety
/// Call with exclusive ownership of projectile history. `model` is opaque.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Remember(num: i32, model: *const u8, now: f64) {
    // SAFETY: no concurrent lookup or reset may access this table.
    let history = unsafe { &mut *(&raw mut LIFE) };
    if let Some(last) = history.get_mut(num as usize) {
        *last = Life { model, time: now };
    }
}

#[forbid(unsafe_code)]
fn removal(removed: &mut [u32], num: i32, set: bool) -> i32 {
    if num <= 0 || num >= MAX_EDICTS {
        return 0;
    }
    let mask = 1u32 << (num & 31);
    let word = &mut removed[num as usize / 32];
    let was_set = *word & mask != 0;
    if set {
        *word |= mask;
    } else {
        *word &= !mask;
    }
    was_set as i32
}

/// # Safety
/// The packet thread owns the one-shot removal bits.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Removed(num: i32) {
    // SAFETY: the exclusive table covers all MAX_EDICTS slots.
    removal(unsafe { &mut *(&raw mut REMOVED) }, num, true);
}

/// # Safety
/// The packet thread owns the one-shot removal bits.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_TakeRemoved(num: i32) -> i32 {
    // SAFETY: consumption has exclusive access to the same bit table.
    removal(unsafe { &mut *(&raw mut REMOVED) }, num, false)
}

/// # Safety
/// The client must have exclusive access to the one-shot removal bits.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ResetRemoved() {
    // SAFETY: reset owns the whole table, including the partial final word.
    unsafe { (*(&raw mut REMOVED)).fill(0) };
}

/// # Safety
/// The client must own lifetime history, removal bits and attack time.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ResetHistory() {
    // SAFETY: these are disjoint level-owned stores; reset invokes no callbacks.
    unsafe { (*(&raw mut LIFE)).fill(EMPTY) };
    // SAFETY: no packet may consume removal flags during the level reset.
    unsafe { CL_Muzzle_ResetRemoved() };
    // SAFETY: the attack stamp belongs to the old level.
    unsafe { mz_attacktime = -1.0 };
}

// Forward, right, up in the firing frame (+Y in the model is left). The
// spellbook uses the casting hand, not the book corner (#583). Portals
// replacements share the same tips. Keep fire-frame comments for muzzle_sheet.py.
#[forbid(unsafe_code)]
fn tips(model: &[u8]) -> &'static [[f32; 3]] {
    match model {
        b"models/v_assgr.mdl" => &[
            [11.0, 19.0, -3.0], // assgren.hc throw5
        ],
        b"models/axe.mdl" => &[
            [43.0, -4.0, -15.0], // axe.hc 1stAxe15, tomed blade
        ],
        b"models/spllbook.mdl" => &[
            [23.0, 7.0, -4.0],  // magicmis.hc mfire5, casting hand
            [23.0, 11.0, -4.0], // boner.hc fire3, casting hand
        ],
        b"models/crossbow.mdl" => &[
            [34.0, 0.0, -11.0], // crossbow.hc shoot2..shoot4
        ],
        b"models/icestaff.mdl" => &[
            [27.0, 0.0, -9.0],  // icemace.hc fire1a..fire5a
            [20.0, 0.0, -10.0], // icemace.hc power1
        ],
        b"models/meteor.mdl" => &[
            [18.0, 0.0, -8.0], // meteor.hc Shoot1
        ],
        b"models/purifier.mdl" => &[
            [27.0, 0.0, -11.0],  // purifier.hc power2
            [38.0, 8.0, -10.0],  // purifier.hc 1Rshot1
            [38.0, -8.0, -10.0], // purifier.hc 1Lshot1
        ],
        b"models/ravenstf.mdl" => &[
            [18.0, 0.0, -7.0], // ravenstf.hc fire1, fire3
        ],
        b"models/scarabst.mdl" => &[
            [33.0, 0.0, -12.0], // setstaff.hc scarab2
            [30.0, 0.0, -12.0], // setstaff.hc build15
        ],
        b"models/vorpal.mdl" => &[
            [14.0, 10.0, -1.0], // vorpal.hc 3rdSwd9
        ],
        b"models/warhamer.mdl" => &[
            [22.0, 2.0, -6.0], // warhamer.hc Throw7
        ],
        b"models/sucwp1.mdl" => &[
            [33.0, -14.0, -15.0], // portals bldrain.hc fire7, left hand
        ],
        b"models/sucwp2.mdl" => &[
            [33.0, -15.0, -15.0], // portals acidorb.hc acidon141, left hand
        ],
        b"models/sucwp3.mdl" => &[
            [33.0, -18.0, -10.0], // portals flameorb.hc fireon52, left hand
        ],
        b"models/sucwp4.mdl" => &[
            [25.0, 0.0, -10.0], // portals lightwp.hc fidle1, between the hands
        ],
        _ => &[],
    }
}

// Passing no output only asks whether a mod replaced a known weapon.
/// # Safety
/// `name` must be readable through its terminating NUL. A non-null `out`
/// must be aligned and writable for a pointer to static tip data.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Tips(name: *const c_char, out: *mut *const [f32; 3]) -> i32 {
    // SAFETY: the name is live for the lookup and no input borrow escapes.
    let points = tips(unsafe { CStr::from_ptr(name) }.to_bytes());
    if !out.is_null() {
        // SAFETY: non-null output is writable and points are static.
        unsafe { out.write(points.as_ptr()) };
    }
    points.len() as i32
}
