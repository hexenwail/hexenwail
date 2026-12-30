// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Projectile lifetimes and retail weapon tips from hexen2/cl_muzzle.c (#567).

use core::ffi::{c_char, CStr};

use crate::server_client_h2::map::MAX_EDICTS;

// Both packet pools hold at most 32 missiles. The wire carries neither IDs
// nor lifetimes. Match by prediction before changing any track positions.
const TRACKS: usize = 64;
const MAX_SPEED: f32 = 1500.0;
const SLACK: f32 = 16.0;
const MARGIN: f32 = 8.0;
const POOL_BASE: i32 = 512;
const RAVEN_SHOT: i32 = POOL_BASE + 17;
type Point = [f32; 3];

// CE effects use their wire IDs. Temp entities, packed flyers and packet
// entities occupy separate ranges even where their low bytes coincide.
const BONE_SHARD: i32 = 40;
const CROSSBOW: i32 = 71;
const ENTITY_BASE: i32 = 768;
const HAMMER: i32 = ENTITY_BASE + 1;
const GRENADE: i32 = ENTITY_BASE + 2;
const SUPER_RAVEN: i32 = ENTITY_BASE + 3;
const SCARAB: i32 = ENTITY_BASE + 4;
const WINGS: i32 = ENTITY_BASE + 5;
const BLIZZARD: i32 = POOL_BASE + 1;
const MAGIC_MISSILE: i32 = POOL_BASE + 2;

#[no_mangle]
pub unsafe extern "C" fn MZ_HW_EntKind(model: *const c_char) -> i32 {
    if model.is_null() {
        return 0;
    }
    match CStr::from_ptr(model).to_bytes() {
        b"models/hamthrow.mdl" => HAMMER,
        b"models/assgren.mdl" => GRENADE,
        b"models/birdmsl2.mdl" => SUPER_RAVEN,
        b"models/scrbpbdy.mdl" => SCARAB,
        b"models/scrbpwng.mdl" => WINGS,
        _ => 0,
    }
}

// Secondary ravens split from a missile in flight; scarab wings ride the
// ball. Neither is a new shot from a weapon.
fn gun(kind: i32) -> Option<&'static CStr> {
    Some(match kind {
        BONE_SHARD | 67 | MAGIC_MISSILE => c"models/spllbook.mdl",
        CROSSBOW => c"models/crossbow.mdl",
        73 | SCARAB => c"models/scarabst.mdl",
        325 => c"models/sucwp1.mdl",
        326 => c"models/axe.mdl",
        327 => c"models/purifier.mdl",
        328 => c"models/vorpal.mdl",
        329 | BLIZZARD => c"models/icestaff.mdl",
        330 | 332 => c"models/meteor.mdl",
        331 => c"models/sucwp4.mdl",
        335 | 336 => c"models/sucwp2.mdl",
        RAVEN_SHOT | SUPER_RAVEN => c"models/ravenstf.mdl",
        HAMMER => c"models/warhamer.mdl",
        GRENADE => c"models/v_assgr.mdl",
        _ => return None,
    })
}

#[no_mangle]
pub extern "C" fn MZ_HW_EffectGun(kind: i32) -> *const c_char {
    gun(kind).map_or(core::ptr::null(), CStr::as_ptr)
}

#[no_mangle]
pub unsafe extern "C" fn MZ_HW_GunMatches(kind: i32, model: *const c_char) -> i32 {
    (!model.is_null() && gun(kind).is_some_and(|name| CStr::from_ptr(model) == name)) as i32
}

#[no_mangle]
pub extern "C" fn MZ_HW_VolleyMask(kind: i32, bolts: i32, turned: i32, active: i32) -> i32 {
    if kind != CROSSBOW {
        return gun(kind).is_some() as i32;
    }
    if bolts != 3 && bolts != 5 {
        return 0;
    }
    ((1 << bolts) - 1) & !turned & active
}

#[repr(C)]
#[derive(Default)]
pub struct Track {
    live: i32,
    kind: i32,
    id: i32,
    group: i32,
    hasvel: i32,
    isnew: i32,
    ambiguous: i32,
    misses: i32,
    org: Point,
    prev: Point,
    vel: Point,
    time: f64,
    movetime: f64,
}

fn dot(a: Point, b: Point) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn root(x: f32) -> f32 {
    extern "C" {
        fn sqrt(x: f64) -> f64;
    }
    unsafe { sqrt(x as f64) as f32 }
}

#[no_mangle]
pub extern "C" fn MZ_HW_PoolKind(nails: i32, packed: i32) -> i32 {
    if nails != 0 {
        POOL_BASE + 16 + (packed & 1)
    } else {
        POOL_BASE + (packed & 15)
    }
}

#[no_mangle]
pub extern "C" fn MZ_HW_OffAxis(eye_distance: f32, front: f32) -> f32 {
    let side2 = eye_distance * eye_distance - front * front;
    if side2 > 0.0 {
        root(side2)
    } else {
        0.0
    }
}

// The server has already advanced the missile. Only backward travel along
// the view gets that extra allowance; remove camera motion on every axis.
#[no_mangle]
pub unsafe extern "C" fn MZ_HW_PoolOffsetTooLong(
    offset: *const Point,
    eye_shift: *const Point,
    forward: *const Point,
) -> i32 {
    const MAX_OFFSET: f32 = 40.0;
    const AHEAD: f32 = 208.0;
    let rest = core::array::from_fn(|i| (*offset)[i] - (*eye_shift)[i]);
    let along = dot(rest, *forward);
    let side2 = dot(rest, rest) - along * along;
    (side2 > MAX_OFFSET * MAX_OFFSET || along > MAX_OFFSET || along < -(AHEAD + MAX_OFFSET)) as i32
}

#[no_mangle]
pub extern "C" fn MZ_HW_PoolSplits(kind: i32) -> i32 {
    (kind == RAVEN_SHOT) as i32
}

impl Track {
    fn cost(&self, entry: Point, now: f64) -> f32 {
        let dt = (now - self.movetime).max(0.0);
        let d = core::array::from_fn(|i| entry[i] - self.org[i]);
        let dist2 = dot(d, d);
        // Allow a whole extra server tick. A late message can underestimate speed.
        let ticks = (dt + 0.1) as f32;
        if self.hasvel == 0 {
            let reach = SLACK + MAX_SPEED * ticks;
            return if dist2 > reach * reach {
                -1.0
            } else {
                root(dist2)
            };
        }
        let speed = root(dot(self.vel, self.vel));
        if speed <= 0.0 {
            return -1.0;
        }
        let along = dot(d, self.vel) / speed;
        if along < -SLACK || along > MAX_SPEED * ticks + SLACK {
            return -1.0;
        }
        let side = SLACK + 0.25 * along.max(0.0);
        if dist2 - along * along > side * side {
            return -1.0;
        }
        let error = core::array::from_fn(|i| d[i] - self.vel[i] * dt as f32);
        root(dot(error, error))
    }

    fn advance(&mut self, entry: Point, now: f64) {
        self.misses = 0;
        let dt = now - self.movetime;
        let delta = core::array::from_fn(|i| entry[i] - self.org[i]);
        self.prev = self.org;
        self.org = entry;
        self.time = now;
        let len2 = dot(delta, delta);
        if len2 > 0.25 && dt > 0.005 {
            let cap = MAX_SPEED * dt as f32;
            let length = if len2 > cap * cap { root(len2) } else { 0.0 };
            for (v, d) in self.vel.iter_mut().zip(delta) {
                let step = if length > 0.0 { d * cap / length } else { d };
                let sample = (step as f64 / dt) as f32;
                *v = if self.hasvel != 0 {
                    *v + 0.5 * (sample - *v)
                } else {
                    sample
                };
            }
            self.hasvel = 1;
            self.movetime = now;
        }
    }
}

// Greedy minimum cost, breaking ties by track and then packet order. Cache
// each winning cost for the ambiguity checks below.
fn match_pool(tracks: &mut [Track], orgs: &[Point], kinds: &[i32], now: f64, assign: &mut [i32]) {
    let mut used = 0u64;
    let mut costs = [0.0; TRACKS];
    assign.fill(-1);
    loop {
        let mut best = None;
        for (k, t) in tracks.iter().enumerate() {
            if t.live == 0 || used & (1 << k) != 0 {
                continue;
            }
            for (i, &entry) in orgs.iter().enumerate() {
                if assign[i] >= 0 || kinds[i] != t.kind {
                    continue;
                }
                let cost = t.cost(entry, now);
                if cost >= 0.0 && best.is_none_or(|(_, _, prev)| cost < prev) {
                    best = Some((k, i, cost));
                }
            }
        }
        let Some((k, i, cost)) = best else {
            break;
        };
        used |= 1 << k;
        assign[i] = k as i32;
        costs[i] = cost;
    }
    for (i, &slot) in assign.iter().enumerate() {
        if slot < 0 {
            continue;
        }
        let k = slot as usize;
        for (j, &other) in assign.iter().enumerate() {
            let a = &tracks[k];
            if other < 0 {
                // A raven shot can split in flight. Its children do not contest it.
                if a.kind != kinds[j] || MZ_HW_PoolSplits(a.kind) != 0 {
                    continue;
                }
                let alt = a.cost(orgs[j], now);
                if alt >= 0.0 && alt <= costs[i] + MARGIN {
                    tracks[k].ambiguous = 1;
                }
            } else if j > i {
                let b = &tracks[other as usize];
                if a.kind != b.kind || (a.group != 0 && a.group == b.group) {
                    continue;
                }
                let ab = a.cost(orgs[j], now);
                let ba = b.cost(orgs[i], now);
                if ab >= 0.0 && ba >= 0.0 && ab + ba <= costs[i] + costs[j] + MARGIN {
                    tracks[k].ambiguous = 1;
                    tracks[other as usize].ambiguous = 1;
                }
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn MZ_HW_PoolUpdate(
    tracks: *mut Track,
    ntracks: i32,
    next_id: *mut i32,
    orgs: *const Point,
    kinds: *const i32,
    count: i32,
    now: f64,
    assign: *mut i32,
) {
    let tracks = core::slice::from_raw_parts_mut(tracks, ntracks.clamp(0, TRACKS as i32) as usize);
    let count = count.clamp(0, TRACKS as i32) as usize;
    let orgs = core::slice::from_raw_parts(orgs, count);
    let kinds = core::slice::from_raw_parts(kinds, count);
    let assign = core::slice::from_raw_parts_mut(assign, count);
    for t in tracks.iter_mut() {
        t.isnew = 0;
        t.ambiguous = 0;
        // Distinguish a missed update from a slow client frame.
        let age = now - t.time;
        if t.live != 0 && ((t.misses != 0 && !(age <= 0.1)) || !(age <= 1.0)) {
            t.live = 0;
        }
        t.misses = t.misses.wrapping_add(1);
    }
    match_pool(tracks, orgs, kinds, now, assign);
    let mut free = 0;
    for (i, slot) in assign.iter_mut().enumerate() {
        if *slot >= 0 {
            tracks[*slot as usize].advance(orgs[i], now);
            continue;
        }
        while free < tracks.len() && tracks[free].live != 0 {
            free += 1;
        }
        if free == tracks.len() {
            continue;
        }
        *next_id = (*next_id).wrapping_add(1);
        tracks[free] = Track {
            live: 1,
            kind: kinds[i],
            id: *next_id,
            isnew: 1,
            org: orgs[i],
            prev: orgs[i],
            time: now,
            movetime: now,
            ..Track::default()
        };
        *slot = free as i32;
    }
}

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

#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_RingClear(ring: *mut Sent) {
    for i in 0..RING {
        (*ring.add(i)).seq = -1;
    }
}

// A choked tick may be stamped again when the packet actually goes out.
#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_Record(
    ring: *mut Sent,
    seq: i32,
    time: f64,
    eye: *const [f32; 3],
    angles: *const [f32; 3],
) {
    ring.add(seq as usize % RING).write(Sent {
        seq,
        time,
        eye: *eye,
        angles: *angles,
    });
}

#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_Sent(ring: *const Sent, seq: i32) -> *const Sent {
    let slot = ring.add(seq as usize % RING);
    if seq >= 0 && (*slot).seq == seq {
        slot
    } else {
        core::ptr::null()
    }
}

// Search newest first: the ordinary exact ack needs just one probe. Never
// use an unacknowledged camera or one a full ring behind the ack.
#[cfg_attr(test, no_mangle)]
pub unsafe extern "C" fn MZ_HW_FiringEye(ring: *const Sent, ack: i32) -> *const Sent {
    if ack < 0 {
        return core::ptr::null();
    }
    for age in 0..RING as i32 {
        let slot = MZ_HW_Sent(ring, ack - age);
        if !slot.is_null() {
            return slot;
        }
    }
    core::ptr::null()
}

// A bone-shard tap can spawn several missiles. Other retail weapons get
// one lead per attack, even when the server resends a flyer as a new effect.
#[no_mangle]
pub extern "C" fn MZ_HW_OncePerAttack(kind: i32) -> i32 {
    (kind != BONE_SHARD && gun(kind).is_some()) as i32
}

#[cfg_attr(test, no_mangle)]
pub extern "C" fn MZ_HW_AttackFresh(attack: f64, consumed: f64, now: f64) -> i32 {
    // A future consumption belongs to the clock before a rewind.
    (attack >= 0.0 && (consumed > now || attack > consumed)) as i32
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_AttackFresh(now: f64) -> i32 {
    MZ_HW_AttackFresh(mz_attacktime, mz_hw_consumed, now)
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_AttackAge(now: f64) -> f64 {
    if mz_attacktime < 0.0 {
        -1.0
    } else {
        now - mz_attacktime
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ConsumeAttack() {
    mz_hw_consumed = mz_attacktime;
}

// Attack is recorded when the command is sent. The HW-only reset invalidates
// the matching ack and volley clocks without discarding a pending local attack.
#[cfg_attr(test, no_mangle)]
pub static mut mz_attacktime: f64 = -1.0;
#[cfg_attr(test, no_mangle)]
pub static mut mz_hw_consumed: f64 = -1.0;
#[no_mangle]
pub static mut mz_hw_rtt: f64 = -1.0;
#[cfg_attr(test, no_mangle)]
pub static mut mz_hw_lastack: i32 = -1;
#[derive(Clone, Copy)]
struct Volley {
    kind: i32,
    time: f64,
    origin: [f32; 3],
}
const NO_VOLLEY: Volley = Volley {
    kind: -1,
    time: -1.0,
    origin: [0.0; 3],
};
static mut VOLLEYS: [Volley; 2] = [NO_VOLLEY; 2];
static mut GROUP: i32 = 0;

#[no_mangle]
pub unsafe extern "C" fn MZ_HW_JoinsWithin(
    kind: i32,
    time: f64,
    org: *const [f32; 3],
    last_kind: i32,
    last_time: f64,
    last_org: *const [f32; 3],
    range: f32,
) -> i32 {
    if kind != last_kind || time != last_time {
        return 0;
    }
    let [x, y, z]: [f32; 3] = core::array::from_fn(|i| (*org)[i] - (*last_org)[i]);
    (x * x + y * y + z * z <= range * range) as i32
}

// Temp entities and pooled missiles have distinct leaders but share the
// slide group counter. Measure every part from the first, never the last.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Volley(
    pooled: i32,
    kind: i32,
    time: f64,
    origin: *const [f32; 3],
    group: *mut i32,
) -> i32 {
    let last = &mut VOLLEYS[(pooled != 0) as usize];
    // The final tomed magic missile can be one physics tick (50 units) ahead.
    let range = if pooled != 0 { 64.0 } else { 16.0 };
    let follows = MZ_HW_JoinsWithin(
        kind,
        time,
        origin,
        last.kind,
        last.time,
        &last.origin,
        range,
    );
    if follows == 0 {
        GROUP = GROUP.wrapping_add(1);
        *last = Volley {
            kind,
            time,
            origin: *origin,
        };
    }
    *group = GROUP;
    follows
}

// Prediction drew the firing camera a round trip ago. Leave both current
// view pointers untouched if no acknowledged camera survives in the ring.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_FiringEye(eye: *mut *const f32, angles: *mut *const f32) {
    let sent = MZ_HW_FiringEye((&raw const mz_hw_ring).cast(), mz_hw_lastack);
    if !sent.is_null() {
        *eye = (&raw const (*sent).eye).cast();
        *angles = (&raw const (*sent).angles).cast();
    }
}

static mut POOL_OFFSET: f64 = 0.0;

// hwsv answers commands immediately. Use their send times so bunched or
// delayed replies don't distort velocity. On a missing ack, advance on the
// local clock with the last measured offset instead of jumping to realtime.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_PoolClock(now: f64) -> f64 {
    let sent = MZ_HW_Sent((&raw const mz_hw_ring).cast(), mz_hw_lastack);
    if !sent.is_null() && (*sent).time >= 0.0 {
        POOL_OFFSET = now - (*sent).time;
        (*sent).time
    } else {
        now - POOL_OFFSET
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_HWSent(sequence: i32) {
    extern "C" {
        static V_ViewOrigin: *mut [f32; 3];
        static V_ViewAngles: *mut [f32; 3];
    }
    if crate::cl_init::cl_muzzle_hw.integer == 0 {
        return;
    }
    MZ_HW_Record(
        (&raw mut mz_hw_ring).cast(),
        sequence,
        crate::host_frame::realtime,
        V_ViewOrigin,
        V_ViewAngles,
    );
}

// Advance even when the packet predates opt-in or its ring slot was reused.
// The firing camera falls back to earlier packets; RTT needs an exact match.
#[cfg(feature = "cl_hw_serverdata")]
pub(crate) unsafe fn acknowledge(ack: i32, enabled: bool, now: f64) {
    if !enabled || ack == mz_hw_lastack {
        return;
    }
    mz_hw_lastack = ack;
    let sent = MZ_HW_Sent((&raw const mz_hw_ring).cast(), ack);
    if !sent.is_null() {
        let sample = now - (*sent).time;
        // A backwards clock step is not a network measurement.
        if sample < 0.0 {
            return;
        }
        mz_hw_rtt = if mz_hw_rtt < 0.0 {
            sample
        } else {
            mz_hw_rtt + 0.125 * (sample - mz_hw_rtt)
        };
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Attack() {
    mz_attacktime = crate::cl_storage::cl.time;
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ResetClocks() {
    mz_hw_consumed = -1.0;
    mz_hw_rtt = -1.0;
    mz_hw_lastack = -1;
    MZ_HW_RingClear((&raw mut mz_hw_ring).cast());
    POOL_OFFSET = 0.0;
    VOLLEYS = [NO_VOLLEY; 2];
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

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_SameLife(num: i32, model: *const u8, now: f64) -> i32 {
    let Some(last) = (&*(&raw const LIFE)).get(num as usize) else {
        return 0;
    };
    // ED_Alloc normally holds freed slots for half a second. As before, a
    // same-model reuse during the first two map seconds can look like a resend.
    (model == last.model && now >= last.time && now - last.time < 0.5) as i32
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Remember(num: i32, model: *const u8, now: f64) {
    if let Some(last) = (&mut *(&raw mut LIFE)).get_mut(num as usize) {
        *last = Life { model, time: now };
    }
}

unsafe fn removal(num: i32, set: bool) -> i32 {
    if num <= 0 || num >= MAX_EDICTS {
        return 0;
    }
    let mask = 1u32 << (num & 31);
    let word = &mut REMOVED[num as usize / 32];
    let was_set = *word & mask != 0;
    if set {
        *word |= mask;
    } else {
        *word &= !mask;
    }
    was_set as i32
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Removed(num: i32) {
    removal(num, true);
}
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_TakeRemoved(num: i32) -> i32 {
    removal(num, false)
}

#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ResetRemoved() {
    (*(&raw mut REMOVED)).fill(0);
}
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_ResetHistory() {
    (*(&raw mut LIFE)).fill(EMPTY);
    CL_Muzzle_ResetRemoved();
    mz_attacktime = -1.0;
}

// Forward, right, up in the firing frame (+Y in the model is left). The
// spellbook uses the casting hand, not the book corner (#583). Portals
// replacements share the same tips. Keep fire-frame comments for muzzle_sheet.py.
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
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Tips(name: *const c_char, out: *mut *const [f32; 3]) -> i32 {
    let points = tips(CStr::from_ptr(name).to_bytes());
    if !out.is_null() {
        *out = points.as_ptr();
    }
    points.len() as i32
}
