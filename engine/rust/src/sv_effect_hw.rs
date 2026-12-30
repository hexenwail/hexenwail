// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld client effects, engine/hexenworld/server/sv_effect.c (#1153,
// Phase 7 of #294): the effect slots, SV_SendEffect's svc_start_effect
// encoder and its multicast, the starteffect and multieffect builtins'
// SV_ParseEffect and SV_ParseMultiEffect, SV_GetMultiEffectId, the seeded
// random generator QuakeC shares with the client (SV_setseed, SV_seedrand),
// and SV_SaveEffects and SV_LoadEffects.  The whole file moved; the C is
// frozen in engine/rust/sv_effect_hw/tests/original.c. The replay checks
// the adapter against its recorded effect state and wire bytes.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// HexenWorld only: hwsv alone links the sv_effect_hw feature, and the wire
// is HexenWorld's (Hexen II's sv_effect.c is a different protocol).  The
// slots, buffers, edicts and QuakeC globals are the server's, reached through
// SvEffectHw_TargetFacts (engine/rust/sv_effect_hw_target.c), which also pins
// every CE_* number matched below.
//
// The target C adapter delivers PR_RunError after the effect operation
// returns, including a failed send inside a parse.  The dedicated server's
// clc_get_effect handler (sv_ucmd_hw.rs) calls that same SV_SendEffect
// adapter; an error terminates hwsv rather than jumping back into the host.
// The adapter likewise owns savegame fclose and SV_Error. NUM_FOR_EDICT and EDICT_NUM
// still use the engine's extern "C" calls.
//
// C SEMANTICS KEPT
//
//   * A slot is free when its type is 0 or its expire_time is set and not
//     after sv.time; the scan takes the first.
//   * The type byte of starteffect is `(byte) G_FLOAT(OFS_PARM0)`: 300 is 44.
//   * CE_FLOOR_EXPLOSION3 has a test origin in SV_SendEffect's first switch
//     but no payload in its second, no arm in SV_ParseEffect and none in the
//     save code: a slot of that type can never be sent (PR_RunError after
//     the three header bytes) or saved.  Kept, as #61 asks.  Starting one is
//     no longer fatal (FIXED below).
//   * An owner outside 0..num_edicts sends CE_DEATHBUBBLES nowhere at all.
//   * CE_SCARABCHAIN sends owner + material as one short; the sum wraps.
//   * SV_SaveEffects and SV_LoadEffects have no caller in hwsv ("saving and
//     loading games not supported in hexenworld yet").
//   * SV_LoadEffects counts read failures in `err' across a slot's fields and
//     fails after the slot, closing the file first, as every error path does.
//
// THE FLOATS
//
//   * QuakeC floats the C converts to int (the effect type byte, rain and
//     fountain colour and count, bubble count, crossbow bolts and seed) and
//     the float fields SV_SendEffect writes as a byte or short (the bubble
//     offsets and the drilla speed) go through `cvt_c`, the x86 cvttss2si
//     result: NaN and anything past the int range is INT_MIN.  The harness
//     feeds every one NaN, both infinities, 3e9, -3e9 and 2^31.
//   * expire_time is `sv.time + n' in double, rounded once to float; the
//     free-slot test promotes it back to double.  Where that float is not
//     past sv.time (a large sv.time), the next float up is taken instead
//     (FIXED below).
//   * The comparisons are the C source's in IEEE.  The engine compiles the C
//     with -O2 -ffast-math, under which GCC drops the unordered check from
//     float comparisons.  The one place that shows is `sv_ce_scale.value >
//     0': the shipped C reads a NaN sv_ce_scale as positive and multicasts to
//     the PVS (MULTICAST_PVS_R), where the IEEE reading sends the effect to
//     every client (MULTICAST_ALL_R).  This port takes the IEEE reading, as
//     sv_send_hw and sv_spawn_hw do.  A NaN expire_time is no difference: the
//     slot stays taken in both readings (`NaN &&' is true, `NaN <= t' false).
//     The generator audits fast-math C against IEEE C, accepting only
//     cases with a NaN sv_ce_scale.
//   * SV_seedrand's `(float)randomseed / 9968' is the one finite departure
//     from the IEEE C, and it is deliberate.  The engine's -ffast-math build
//     multiplies by the float reciprocal of 9968 instead, which rounds 15 of
//     the 9968 values the seed can hold one ulp differently (1135 is the
//     first). The client and server now share the recurrence and product
//     in effect_seed.rs, with separate state. The harness checks all 9968 values
//     bit for bit on all three sides: the IEEE C against the quotient, the
//     -ffast-math C and the Rust against the product.
//
// FIXED, IN THE FROZEN C TOO (#1156)
//
//   * CE_DEATHBUBBLES tested visibility from PROG_TO_EDICT(owner), but owner
//     is an edict NUMBER and PROG_TO_EDICT takes a byte offset: the origin
//     came from `owner' bytes into the world edict, so bubbles reached the
//     clients that could see a point made of the world's own fields.  It is
//     EDICT_NUM(owner)'s origin now.  The wire is unchanged.
//   * SV_ParseEffect stored the type and the return value before it knew the
//     type, so a bad one left its slot claimed when PR_RunError fired.  Both
//     are stored after the type is validated.
//   * SV_ParseMultiEffect claimed three slots without clearing them, so the
//     last effect's fields, client_list included, carried over.  Each slot
//     is cleared as SV_ParseEffect clears it, so client_list starts at 0: a
//     multieffect is written to the caller's buffer, not multicast, so there
//     is no recipient set to record.  The hw and siege progs never call it.
//   * At a large sv.time `(float)(sv.time + n)' rounded to sv.time or below,
//     which freed a slot the moment it was claimed: SV_ParseMultiEffect could
//     hand one slot out three times, and every effect could be overwritten at
//     once.  The next float up is past any finite sv.time, so a claimed slot
//     stays claimed; only an infinite sv.time has no float past it.
//   * SV_SaveEffects wrote CE_TELEPORTERBODY's origin only, so a load lost
//     its velocity and skin.  When either is set, the line goes on past the
//     origin with velocity[0] and the skin; the loader reads them when the
//     line goes on and stops at the origin when it ends there, so a save
//     without them is the old line byte for byte and every older one loads.
//   * Starting CE_FLOOR_EXPLOSION3 was a PR_RunError, which takes hwsv down.
//     It has no HexenWorld payload, and a stock client's CL_ParseEffect has
//     no case for it and would Host_Error, so there is nothing safe to send.
//     It is dropped before the slot scan: nothing is written or multicast,
//     no slot is touched, starteffect returns -1 (which endeffect, turneffect
//     and updateeffect reject), and the first drop says so under developer.
//     Every call that did not end the server is unchanged.  The shipped hw
//     and siege progs never start it.
//
// KEPT ON PURPOSE (#1201)
//
//   * CE_BONESHRAPNEL/CE_HWBONEBALL copy PARM2, the velocity, into
//     avelocity, as every stock HexenWorld server does, and the wire
//     carries it as the last three floats.  hw boner.hc passes a random
//     spin as PARM4 for the bone ball; stock ignores it, and so do we,
//     because a HexenWorld server must look the same to its clients as a
//     stock one.  #1177 took PARM4 (#1173 item 1); #1201 put PARM2 back.
//
// FIXED, IN THE FROZEN C TOO (#1173)
//
//   * SV_SaveEffects wrote a smoke's frame length but never its frame (the
//     frame is not on the wire; only a load sees it).  A frame that is set
//     follows the frame length, the Hexen II 1.12 smoke line; one that is 0
//     or -0 is saved as the old line, and the loader reads both.
//   * SV_LoadEffects reused a repeated index's slot without clearing it, so
//     fields of the first effect the second did not read survived.  Each
//     index starts from a clear slot.
//
// DEPARTURE, UNDEFINED BEHAVIOUR ONLY
//
//   * SV_GetMultiEffectId past the tenth call since the last multieffect:
//     the C reads MultiEffectIds[] past its end.  The port returns -1, which
//     every effect builtin (endeffect, turneffect, updateeffect) rejects as
//     an index, rather than whatever lies beyond the array.  The counter
//     still advances as in the C.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};
use core::ptr;

#[path = "sv_effect_kinds.rs"]
mod kinds;
#[path = "sv_effect_wire.rs"]
mod wire;

use self::init::{EffectStatus, Params};
use self::kinds::*;
use crate::c_cast::cvt_c;
use self::wire::{Effect, Field, Message, Table, Vec3};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};

/// sv_effect_hw_target.c's SvEffectHw_TargetFacts, field for field.
#[repr(C)]
struct TargetFacts {
    effects: *mut u8,
    effect_size: usize,
    multicast: *mut SizeBufC,
    time: *const c_double,
    num_edicts: *const c_int,
    edicts: *const *mut u8,
    globals: *const *mut c_float,
    ce_scale: *const c_float,
    origin: usize,
    kind: Field<c_int>,
    expire_time: Field<c_float>,
    client_list: Field<c_uint>,
    rain_e_size: Field<Vec3>,
    rain_dir: Field<Vec3>,
    rain_min_org: Field<Vec3>,
    rain_max_org: Field<Vec3>,
    rain_next_time: Field<c_float>,
    rain_wait: Field<c_float>,
    rain_color: Field<c_int>,
    rain_count: Field<c_int>,
    fountain_pos: Field<Vec3>,
    fountain_angle: Field<Vec3>,
    fountain_movedir: Field<Vec3>,
    fountain_color: Field<c_int>,
    fountain_cnt: Field<c_int>,
    quake_origin: Field<Vec3>,
    quake_radius: Field<c_float>,
    smoke_origin: Field<Vec3>,
    smoke_velocity: Field<Vec3>,
    smoke_framelength: Field<c_float>,
    smoke_frame: Field<c_float>,
    chain_origin: Field<Vec3>,
    chain_velocity: Field<Vec3>,
    chain_owner: Field<c_int>,
    chain_state: Field<c_int>,
    chain_material: Field<c_int>,
    chain_tag: Field<c_int>,
    flash_origin: Field<Vec3>,
    rd_origin: Field<Vec3>,
    teleporter_origin: Field<Vec3>,
    teleporter_velocity: Field<Vec3>,
    teleporter_skinnum: Field<c_float>,
    missile_angle: Field<Vec3>,
    missile_origin: Field<Vec3>,
    missile_avelocity: Field<Vec3>,
    missile_velocity: Field<Vec3>,
    missile_speed: Field<c_float>,
    xbow_origin: Field<[Vec3; 6]>,
    xbow_angle: Field<Vec3>,
    xbow_vel: Field<[Vec3; 5]>,
    xbow_activebolts: Field<c_int>,
    xbow_turnedbolts: Field<c_int>,
    xbow_bolts: Field<c_int>,
    xbow_randseed: Field<c_int>,
    bubble_offset: Field<Vec3>,
    bubble_owner: Field<c_int>,
    bubble_count: Field<c_int>,
    max_effects: c_int,
    start_effect: c_int,
    multieffect: c_int,
    pvs_r: c_int,
    all_r: c_int,
}

/// `FILE`, only ever passed back to libc.
type File = c_void;

#[cfg(feature = "sv_multicast_hw")]
use crate::sv_multicast_hw::SV_Multicast;
#[cfg(not(feature = "sv_multicast_hw"))]
extern "C" {
    fn SV_Multicast(origin: *const f32, to: c_int);
}

extern "C" {
    static SvEffectHw_TargetFacts: TargetFacts;
    static mut clients_multicast: c_uint;
    fn NUM_FOR_EDICT(ent: *mut u8) -> c_int;
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn fprintf(stream: *mut File, fmt: *const c_char, ...) -> c_int;
    fn fscanf(stream: *mut File, fmt: *const c_char, ...) -> c_int;
    fn fgetc(stream: *mut File) -> c_int;
    fn ungetc(c: c_int, stream: *mut File) -> c_int;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

/// printsys.h's _PRINT_DEVEL: Con_DPrintf.
const PRINT_DEVEL: c_uint = 2;

/// stdio's EOF; glibc, musl and the Windows CRT all define it as -1.
const EOF: c_int = -1;

// HexenWorld's own effects and mission pack IDs; sv_effect_hw_target.c asserts each one.
const CE_HWMISSILESTAR: c_int = 42;
const CE_HWEIDOLONSTAR: c_int = 43;
const CE_HWSHEEPINATOR: c_int = 44;
const CE_TRIPMINE: c_int = 45;
const CE_HWBONEBALL: c_int = 46;
const CE_HWRAVENSTAFF: c_int = 47;
const CE_TRIPMINESTILL: c_int = 48;
const CE_SCARABCHAIN: c_int = 49;
const CE_SM_EXPLOSION2: c_int = 50;
const CE_HWSPLITFLASH: c_int = 51;
const CE_HWXBOWSHOOT: c_int = 52;
const CE_HWRAVENPOWER: c_int = 53;
const CE_HWDRILLA: c_int = 54;
const CE_DEATHBUBBLES: c_int = 55;
const CE_RIPPLE: c_int = 56;
const CE_BLDRN_EXPL: c_int = 57;
const CE_ACID_MUZZFL: c_int = 58;
const CE_ACID_HIT: c_int = 59;
const CE_FIREWALL_SMALL: c_int = 60;
const CE_FIREWALL_MEDIUM: c_int = 61;
const CE_FIREWALL_LARGE: c_int = 62;
const CE_LBALL_EXPL: c_int = 63;
const CE_ACID_SPLAT: c_int = 64;
const CE_ACID_EXPL: c_int = 65;
const CE_FBOOM: c_int = 66;
const CE_BOMB: c_int = 67;
const CE_BRN_BOUNCE: c_int = 68;
const CE_LSHOCK: c_int = 69;
const CE_FLAMEWALL: c_int = 70;
const CE_FLAMEWALL2: c_int = 71;
const CE_FLOOR_EXPLOSION3: c_int = 72;
const CE_ONFIRE: c_int = 73;
const CE_FLAMESTREAM: c_int = 74;

// pr_comp.h; sv_effect_hw_target.c asserts them.
const OFS_RETURN: usize = 1;
const OFS_PARM0: usize = 4;
const OFS_PARM1: usize = 7;
const OFS_PARM2: usize = 10;
const OFS_PARM3: usize = 13;
const OFS_PARM4: usize = 16;
const OFS_PARM5: usize = 19;
const OFS_PARM6: usize = 22;
const OFS_PARM7: usize = 25;

macro_rules! smoke_qc {
    () => {
        common_smoke_qc!() | CE_RIPPLE
    };
}

/// CE_FLOOR_EXPLOSION3 has a test origin but no payload in HW.
macro_rules! explosion {
    () => {
        common_explosion!() | CE_SM_EXPLOSION2
    };
}

macro_rules! flash {
    () => {
        common_flash!() | CE_HWSPLITFLASH
    };
}

/// The missiles that carry an origin and a velocity.
macro_rules! missile {
    () => {
        CE_BONESHARD | CE_HWRAVENSTAFF | CE_HWMISSILESTAR | CE_HWEIDOLONSTAR | CE_HWRAVENPOWER
    };
}

/// SV_seedrand's state, set by SV_setseed (PF_setseed).
static mut RANDOMSEED: c_uint = 0;
/// The slots of the last multieffect and how many SV_GetMultiEffectId has
/// handed out since.
static mut MULTI_EFFECT_IDS: [c_float; 10] = [0.0; 10];
static mut MULTI_EFFECT_ID_COUNT: c_int = 0;
static mut FLOOR_EXPLOSION3_WARNED: bool = false;

#[inline(always)]
fn facts() -> &'static TargetFacts {
    // SAFETY: the matching target exports this immutable repr(C) table for
    // the process lifetime. Its pointers do not borrow any mutable storage.
    unsafe { &SvEffectHw_TargetFacts }
}

#[inline(always)]
fn parm_offset(n: usize) -> usize {
    const OFFSETS: [usize; 8] = [
        OFS_PARM0, OFS_PARM1, OFS_PARM2, OFS_PARM3, OFS_PARM4, OFS_PARM5, OFS_PARM6, OFS_PARM7,
    ];
    OFFSETS[n]
}

fn return_offset() -> usize {
    OFS_RETURN
}

#[path = "sv_effect_init.rs"]
mod init;
#[path = "sv_effect_save.rs"]
mod save;

use self::save::{floats, FileResult, Saved};
use self::logic::{expiration, variant_fields};

const OTHER_SPINNING_MISSILE: c_int = CE_HWBONEBALL;

#[forbid(unsafe_code)]
mod logic {
    use super::*;

    pub(super) fn expiration(now: c_double, seconds: c_double) -> c_float {
        let mut t = (now + seconds) as c_float;
        // #1156: a float at or below sv.time would free the slot at once.
        if t as c_double <= now {
            t = next_up(t);
        }
        t
    }

    /// C's nextafterf(x, INFINITY); f32::next_up is newer than the crate's MSRV.
    fn next_up(x: f32) -> f32 {
        if x.is_nan() || x == f32::INFINITY {
            return x;
        }
        if x == 0.0 {
            return f32::from_bits(1);
        }
        let bits = x.to_bits();
        f32::from_bits(if x > 0.0 { bits + 1 } else { bits - 1 })
    }

    pub(super) fn visibility(e: Effect, scale: c_float, num_edicts: impl FnOnce() -> c_int,
                             owner_origin: impl FnOnce(c_int) -> Vec3) -> Result<Option<(Vec3, c_int)>, EffectStatus> {
        let f = facts();
        let mut do_test = scale > 0.0;
        let mut test = [0.0; 3];
        match e.get(f.kind) {
            CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => test = e.get(f.xbow_origin.element(5)),
            CE_SCARABCHAIN | CE_TRIPMINE => test = e.get(f.chain_origin),
            CE_TRIPMINESTILL | CE_RAIN | CE_FOUNTAIN | CE_RIDER_DEATH => do_test = false,
            CE_QUAKE => test = e.get(f.quake_origin),
            smoke!() | explosion!() | CE_FLOOR_EXPLOSION3 | flash!() => test = e.get(f.smoke_origin),
            CE_TELEPORTERPUFFS | CE_TELEPORTERBODY => test = e.get(f.teleporter_origin),
            CE_DEATHBUBBLES => {
                let owner = e.get(f.bubble_owner);
                if owner < 0 || owner >= num_edicts() {
                    return Ok(None); // no recipients, no header
                }
                test = owner_origin(owner);
            }
            CE_HWDRILLA | CE_BONESHRAPNEL | CE_HWBONEBALL | missile!() => test = e.get(f.missile_origin),
            _ => return Err(EffectStatus::BadSend),
        }
        Ok(Some((test, if do_test { f.pvs_r } else { f.all_r })))
    }

    fn turned_bolts(msg: Message, e: Effect) {
        let f = facts();
        let turned = e.get(f.xbow_turnedbolts);
        for i in 0..5 {
            if (1 << i) & turned != 0 {
                msg.coords(e.get(f.xbow_origin.element(i)));
                let vel = e.get(f.xbow_vel.element(i));
                msg.angle(vel[0]);
                msg.angle(vel[1]);
            }
        }
    }

    pub(super) fn encode(msg: Message, idx: c_int, e: Effect) -> EffectStatus {
        let f = facts();
        let kind = e.get(f.kind);
        msg.header(f.start_effect, idx, kind);

        match kind {
            CE_RAIN => msg.rain(e),
            CE_FOUNTAIN => msg.fountain(e, |angle| msg.angle(angle)),
            CE_QUAKE => msg.quake(e),
            smoke!() => msg.smoke(e),
            explosion!() | flash!() => msg.coords(e.get(f.smoke_origin)),
            CE_RIDER_DEATH => msg.coords(e.get(f.rd_origin)),
            CE_TELEPORTERPUFFS => msg.coords(e.get(f.teleporter_origin)),
            CE_TELEPORTERBODY => {
                msg.motion(e, f.teleporter_origin, f.teleporter_velocity);
                msg.float(e.get(f.teleporter_skinnum));
            }
            CE_BONESHRAPNEL | CE_HWBONEBALL => msg.spinning_missile(e),
            missile!() => msg.motion(e, f.missile_origin, f.missile_velocity),
            CE_HWDRILLA => {
                msg.coords(e.get(f.missile_origin));
                let angle = e.get(f.missile_angle);
                msg.angle(angle[0]);
                msg.angle(angle[1]);
                msg.short(cvt_c(e.get(f.missile_speed)));
            }
            CE_DEATHBUBBLES => {
                msg.short(e.get(f.bubble_owner));
                for value in e.get(f.bubble_offset) {
                    msg.byte(cvt_c(value));
                }
                msg.byte(e.get(f.bubble_count));
            }
            CE_SCARABCHAIN => {
                msg.coords(e.get(f.chain_origin));
                let owner = e.get(f.chain_owner);
                msg.short(owner.wrapping_add(e.get(f.chain_material)));
                msg.byte(e.get(f.chain_tag));
            }
            CE_TRIPMINESTILL | CE_TRIPMINE => msg.motion(e, f.chain_origin, f.chain_velocity),
            CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => {
                msg.coords(e.get(f.xbow_origin.element(5)));
                let angle = e.get(f.xbow_angle);
                msg.angle(angle[0]);
                msg.angle(angle[1]);
                if kind == CE_HWXBOWSHOOT {
                    msg.byte(e.get(f.xbow_bolts));
                    msg.byte(e.get(f.xbow_randseed));
                }
                msg.byte(e.get(f.xbow_turnedbolts));
                msg.byte(e.get(f.xbow_activebolts));
                turned_bolts(msg, e);
            }
            _ => return EffectStatus::BadSend,
        }

        EffectStatus::Ok
    }

    pub(super) fn fill(p: Params, e: Effect, kind: c_int, owner: impl FnOnce() -> c_int) -> bool {
        let f = facts();
        match kind {
            missile!() => {
                init::motion(p, e, f.missile_origin, f.missile_velocity);
                init::expire_in(e, 10.0);
            }
            CE_DEATHBUBBLES => {
                e.set(f.bubble_offset, p.vector(2));
                e.set(f.bubble_owner, owner());
                e.set(f.bubble_count, cvt_c(p.float(3)));
                init::expire_in(e, 30.0);
            }
            CE_HWDRILLA => {
                e.set(f.missile_origin, p.vector(1));
                e.set(f.missile_angle, p.vector(2));
                e.set(f.missile_speed, p.float(3));
                init::expire_in(e, 10.0);
            }
            CE_TRIPMINESTILL | CE_TRIPMINE => {
                e.set(f.chain_origin, p.vector(1));
                e.set(f.chain_velocity, p.vector(2));
                init::expire_in(e, if kind == CE_TRIPMINESTILL { 70.0 } else { 10.0 });
            }
            CE_SCARABCHAIN => {
                e.set(f.chain_origin, p.vector(1));
                e.set(f.chain_owner, owner());
                e.set(f.chain_material, p.int(3));
                e.set(f.chain_tag, p.int(4));
                e.set(f.chain_state, 0);
                init::expire_in(e, 15.0);
            }
            CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => {
                let origin = p.vector(1);
                for i in 0..6 {
                    e.set(f.xbow_origin.element(i), origin);
                }
                e.set(f.xbow_angle, p.vector(2));
                if kind == CE_HWSHEEPINATOR {
                    e.set(f.xbow_bolts, 5);
                    e.set(f.xbow_activebolts, 31);
                    e.set(f.xbow_randseed, 0);
                    e.set(f.xbow_turnedbolts, 0);
                    init::expire_in(e, 7.0);
                } else {
                    let bolts = cvt_c(p.float(3));
                    e.set(f.xbow_bolts, bolts);
                    e.set(f.xbow_randseed, cvt_c(p.float(4)));
                    e.set(f.xbow_turnedbolts, 0);
                    e.set(f.xbow_activebolts, if bolts == 3 { 7 } else { 31 });
                    init::expire_in(e, 15.0);
                }
            }
            _ => return false,
        }
        true
    }

    pub(super) fn next_id(ids: &[c_float; 10], count: c_int) -> c_float {
        // DEPARTURE (header): the C reads past the array here.
        match usize::try_from(count.wrapping_sub(1)) {
            Ok(i) if i < ids.len() => ids[i],
            _ => -1.0,
        }
    }

    pub(super) fn variant_fields(kind: c_int, visit: &mut impl FnMut(Saved)) -> bool {
        let f = facts();
        match kind {
            missile!() => {
                floats(visit, f.missile_origin);
                floats(visit, f.missile_velocity);
            }
            CE_DEATHBUBBLES => {
                floats(visit, f.bubble_offset);
                visit(Saved::Int(f.bubble_owner));
                visit(Saved::Int(f.bubble_count));
            }
            CE_HWDRILLA => {
                floats(visit, f.missile_origin);
                floats(visit, f.missile_angle);
                visit(Saved::Float(f.missile_speed));
            }
            CE_SCARABCHAIN => {
                floats(visit, f.chain_origin);
                visit(Saved::Int(f.chain_owner));
                visit(Saved::Int(f.chain_material));
                visit(Saved::Int(f.chain_tag));
            }
            CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => {
                floats(visit, f.xbow_origin.element(5));
                floats(visit, f.xbow_angle);
                visit(Saved::Int(f.xbow_bolts));
                visit(Saved::Int(f.xbow_activebolts));
                visit(Saved::Int(f.xbow_turnedbolts));
            }
            CE_TRIPMINESTILL | CE_TRIPMINE => {
                floats(visit, f.chain_origin);
                floats(visit, f.chain_velocity);
            }
            _ => return false,
        }
        true
    }
}

/// # Safety
/// The server thread owns the initialized effect and edict tables, multicast
/// buffer and recipient mask. idx is in 0..MAX_EFFECTS. A non-null sb must
/// remain a writable engine sizebuf separate from the multicast storage.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Send(sb: *mut SizeBufC, idx: c_int) -> EffectStatus {
    let f = facts();
    // SAFETY: the caller supplies a valid index and serialized server state.
    let e = unsafe { Table::new().slot(idx) };
    // SAFETY: the target points at the server cvar's live float value.
    let scale = unsafe { *f.ce_scale };
    let visibility = logic::visibility(e, scale,
        // SAFETY: the server maintains the count for its live edict table.
        || unsafe { *f.num_edicts },
        |owner| {
            // SAFETY: visibility checked this edict NUMBER against num_edicts.
            // Copy its origin at the target's aligned v.origin offset (#1156).
            unsafe { *EDICT_NUM(owner).add(f.origin).cast::<Vec3>() }
        },
    );
    let (test, to) = match visibility {
        Ok(Some(target)) => target,
        Ok(None) => return EffectStatus::Ok,
        Err(status) => return status,
    };
    let msg = f.multicast;
    // SAFETY: the staging buffer is live for every individual MSG write.
    let status = logic::encode(unsafe { Message::new(msg) }, idx, e);
    if !matches!(status, EffectStatus::Ok) {
        return status;
    }
    if !sb.is_null() {
        // SAFETY: the encoded staging bytes are initialized and disjoint
        // from sb. Only clear them after SZ_Write has consumed the bytes.
        unsafe {
            SZ_Write(sb, (*msg).data as *const c_void, (*msg).cursize);
            SZ_Clear(msg);
        }
    } else {
        // SAFETY: test is a full vec3 for the synchronous multicast. Read
        // its resulting mask only after the call returns, without a borrow.
        unsafe { SV_Multicast(test.as_ptr(), to) };
        // SAFETY: the server thread alone updates this mask.
        e.set(f.client_list, unsafe { clients_multicast });
    }
    EffectStatus::Ok
}

/// # Safety
/// As for SvEffect_Send, with initialized QC parameters, a writable return
/// word and valid program edict offsets for bubble or chain owners.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Parse(sb: *mut SizeBufC) -> EffectStatus {
    let f = facts();
    // SAFETY: the caller supplies the current VM and serialized effects.
    let (p, table) = unsafe { (Params::new(), Table::new()) };
    let effect = cvt_c(p.float(0)) as u8;

    // #1156: no HexenWorld payload. Drop before scanning for a free slot.
    if effect as c_int == CE_FLOOR_EXPLOSION3 {
        // SAFETY: server-thread-only flag. Publish before reentering console.
        if !unsafe { FLOOR_EXPLOSION3_WARNED } {
            // SAFETY: serialized flag write; %s names a static C string.
            unsafe {
                FLOOR_EXPLOSION3_WARNED = true;
                CON_Printf(
                    PRINT_DEVEL,
                    c"%s: CE_FLOOR_EXPLOSION3 has no HexenWorld encoding, dropped\n".as_ptr(),
                    c"SV_ParseEffect".as_ptr(),
                );
            }
        }
        p.result(-1.0);
        return EffectStatus::Ok;
    }

    let Some((idx, e)) = init::start(table) else {
        return EffectStatus::Full;
    };
    let owner = || {
        let offset = p.int(if effect as c_int == CE_DEATHBUBBLES { 1 } else { 2 });
        // SAFETY: the owner parameter is a byte offset in the current edicts;
        // NUM_FOR_EDICT is called only for the two owner-bearing effects.
        unsafe { NUM_FOR_EDICT((*f.edicts).wrapping_offset(offset as isize)) }
    };
    if !init::fill(p, e, effect as c_int, || logic::fill(p, e, effect as c_int, owner)) {
        return EffectStatus::BadParse;
    }
    // #1156: a bad type claims no slot and sets no return value.
    e.set(f.kind, effect as c_int);
    p.result(idx as c_float);
    // SAFETY: start selected an in-range slot; the caller supplies the buffers.
    unsafe { SvEffect_Send(sb, idx) }
}

/// # Safety
/// Serialize seed access on the HW server thread.
#[no_mangle]
pub unsafe extern "C" fn SV_setseed(seed: c_int) {
    let value = seed as c_uint;
    // SAFETY: serialized seed store, no reference retained.
    unsafe { RANDOMSEED = value };
}

/// # Safety
/// Serialize seed access on the HW server thread.
#[no_mangle]
pub unsafe extern "C" fn SV_seedrand() -> c_float {
    // SAFETY: the seed is exclusively accessed for the callback-free step.
    let seed = unsafe { &mut *ptr::addr_of_mut!(RANDOMSEED) };
    crate::effect_seed::scaled(seed, 1.0)
}

/// # Safety
/// The server thread owns the initialized QC argument slots, effect table
/// and ID state. sb remains writable through each MSG callback.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_ParseMulti(sb: *mut SizeBufC) -> EffectStatus {
    let f = facts();
    // SAFETY: the caller supplies exclusive ID state and the live VM.
    unsafe { MULTI_EFFECT_ID_COUNT = 0 };
    // SAFETY: QC slots and the table remain live through the writes below.
    let (p, table) = unsafe { (Params::new(), Table::new()) };
    let effect = cvt_c(p.float(0)) as u8;
    if effect as c_int != CE_HWRAVENPOWER {
        return EffectStatus::BadMulti;
    }
    // SAFETY: the caller supplies this message's writable buffer.
    let msg = unsafe { Message::new(sb) };
    msg.byte(f.multieffect);
    msg.byte(effect as c_int);
    let origin = p.vector(1);
    msg.coords(origin);
    let velocity = p.vector(2);
    msg.coords(velocity);
    for count in 0..3 {
        let Some((idx, e)) = init::free_slot(table) else {
            return EffectStatus::Full;
        };
        msg.byte(idx);
        // #1156: cleared, so nothing of the slot's last effect carries over.
        e.clear();
        e.set(f.kind, CE_HWRAVENPOWER);
        e.set(f.missile_origin, origin);
        e.set(f.missile_velocity, velocity);
        init::expire_in(e, 10.0);
        // SAFETY: count is one of the first three of ten server-owned IDs.
        unsafe { (*ptr::addr_of_mut!(MULTI_EFFECT_IDS))[count] = idx as c_float };
    }
    EffectStatus::Ok
}

/// # Safety
/// The server thread serializes access to the multieffect IDs and cursor.
#[no_mangle]
pub unsafe extern "C" fn SV_GetMultiEffectId() -> c_float {
    // SAFETY: advance the serialized cursor, with no callback during the
    // subsequent shared read of the separate ID array.
    let (count, ids) = unsafe {
        MULTI_EFFECT_ID_COUNT = MULTI_EFFECT_ID_COUNT.wrapping_add(1);
        (MULTI_EFFECT_ID_COUNT, &*ptr::addr_of!(MULTI_EFFECT_IDS))
    };
    logic::next_id(ids, count)
}

/// # Safety
/// The server thread provides an initialized effect table and a writable
/// FILE that stays open for the operation.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Save(fh: *mut File) -> FileResult {
    // SAFETY: the caller owns the writable stream and the live table.
    let (output, table) = unsafe { (save::Output::new(fh), Table::new()) };
    save::write(output, table, false)
}

fn load_smoke_frame(input: &mut save::Input, e: Effect) -> c_int {
    save::load_line_tail(input, e, save::Tail::Smoke)
}

/// # Safety
/// The server thread has exclusive use of the writable effect table and a
/// readable FILE that stays open for the operation.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Load(fh: *mut File) -> FileResult {
    // SAFETY: the caller supplies the open stream and serialized table.
    let (input, table) = unsafe { (save::Input::new(fh), Table::new()) };
    save::read(input, table)
}
