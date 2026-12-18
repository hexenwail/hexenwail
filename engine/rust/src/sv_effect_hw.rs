// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld client effects, engine/hexenworld/server/sv_effect.c (#1153,
// Phase 7 of #294): the effect slots, SV_SendEffect's svc_start_effect
// encoder and its multicast, the starteffect and multieffect builtins'
// SV_ParseEffect and SV_ParseMultiEffect, SV_GetMultiEffectId, the seeded
// random generator QuakeC shares with the client (SV_setseed, SV_seedrand),
// and SV_SaveEffects and SV_LoadEffects.  The whole file moved; the C is
// frozen in engine/rust/sv_effect_hw/tests/original.c, and the differential
// harness beside it holds this module to it byte for byte.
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
// Every engine function is called as the C called it, through extern "C":
// SV_Multicast (sv_multicast_hw.rs), NUM_FOR_EDICT, EDICT_NUM, PR_RunError, SV_Error
// (HexenWorld's Host_Error), and libc's fprintf, fscanf and fclose for the
// save file.  Clients ask for live effects when they connect with
// clc_get_effect, which sv_user.c answers through SV_SendEffect with the
// client's reliable buffer.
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
//     offsets and the drilla speed) go through `integer`, the x86 cvttss2si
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
//     run_diff_harness.sh builds a second, -ffast-math copy of the oracle and
//     counts it against the Rust: of the default 14,000 cases, 198 of the
//     4,669 whose fixture drew a NaN differ, every one with a NaN sv_ce_scale,
//     and none of the 4,669 finite cases or the 4,662 with infinities and no
//     NaN.
//   * SV_seedrand's `(float)randomseed / 9968' is the one finite departure
//     from the IEEE C, and it is deliberate.  The engine's -ffast-math build
//     multiplies by the float reciprocal of 9968 instead, which rounds 15 of
//     the 9968 values the seed can hold one ulp differently (1135 is the
//     first).  The client's copy of this generator, CL_HWEffectRandom in
//     cl_effect.c, is compiled -ffast-math too, and the generator exists so
//     the two sides draw the same numbers (crossbow bolts, the randseed in
//     svc_start_effect).  So the port multiplies, as the shipped server and
//     client do; the IEEE quotient would put the server one ulp off the
//     client for those 15.  The harness checks every one of the 9968 values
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

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};
use core::ptr;

use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};

type Vec3 = [f32; 3];
const VEC3: usize = core::mem::size_of::<Vec3>();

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
    kind: usize,
    expire_time: usize,
    client_list: usize,
    rain_e_size: usize,
    rain_dir: usize,
    rain_min_org: usize,
    rain_max_org: usize,
    rain_next_time: usize,
    rain_wait: usize,
    rain_color: usize,
    rain_count: usize,
    fountain_pos: usize,
    fountain_angle: usize,
    fountain_movedir: usize,
    fountain_color: usize,
    fountain_cnt: usize,
    quake_origin: usize,
    quake_radius: usize,
    smoke_origin: usize,
    smoke_velocity: usize,
    smoke_framelength: usize,
    smoke_frame: usize,
    chain_origin: usize,
    chain_velocity: usize,
    chain_owner: usize,
    chain_state: usize,
    chain_material: usize,
    chain_tag: usize,
    flash_origin: usize,
    rd_origin: usize,
    teleporter_origin: usize,
    teleporter_velocity: usize,
    teleporter_skinnum: usize,
    missile_angle: usize,
    missile_origin: usize,
    missile_avelocity: usize,
    missile_velocity: usize,
    missile_speed: usize,
    xbow_origin: usize,
    xbow_angle: usize,
    xbow_vel: usize,
    xbow_activebolts: usize,
    xbow_turnedbolts: usize,
    xbow_bolts: usize,
    xbow_randseed: usize,
    bubble_offset: usize,
    bubble_owner: usize,
    bubble_count: usize,
    max_effects: c_int,
    start_effect: c_int,
    multieffect: c_int,
    pvs_r: c_int,
    all_r: c_int,
}

/// `FILE`, only ever passed back to libc.
type File = c_void;

extern "C" {
    static SvEffectHw_TargetFacts: TargetFacts;
    static mut clients_multicast: c_uint;
    fn SV_Multicast(origin: *const f32, to: c_int);
    fn NUM_FOR_EDICT(ent: *mut u8) -> c_int;
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn PR_RunError(fmt: *const c_char, ...) -> !;
    fn SV_Error(fmt: *const c_char, ...) -> !;
    fn fprintf(stream: *mut File, fmt: *const c_char, ...) -> c_int;
    fn fscanf(stream: *mut File, fmt: *const c_char, ...) -> c_int;
    fn fclose(stream: *mut File) -> c_int;
    fn fgetc(stream: *mut File) -> c_int;
    fn ungetc(c: c_int, stream: *mut File) -> c_int;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

/// printsys.h's _PRINT_DEVEL: Con_DPrintf.
const PRINT_DEVEL: c_uint = 2;

/// stdio's EOF; glibc, musl and the Windows CRT all define it as -1.
const EOF: c_int = -1;

// effects.h; sv_effect_hw_target.c asserts each one.
const CE_RAIN: c_int = 1;
const CE_FOUNTAIN: c_int = 2;
const CE_QUAKE: c_int = 3;
const CE_WHITE_SMOKE: c_int = 4;
const CE_BLUESPARK: c_int = 5;
const CE_YELLOWSPARK: c_int = 6;
const CE_SM_CIRCLE_EXP: c_int = 7;
const CE_BG_CIRCLE_EXP: c_int = 8;
const CE_SM_WHITE_FLASH: c_int = 9;
const CE_WHITE_FLASH: c_int = 10;
const CE_YELLOWRED_FLASH: c_int = 11;
const CE_BLUE_FLASH: c_int = 12;
const CE_SM_BLUE_FLASH: c_int = 13;
const CE_RED_FLASH: c_int = 14;
const CE_SM_EXPLOSION: c_int = 15;
const CE_LG_EXPLOSION: c_int = 16;
const CE_FLOOR_EXPLOSION: c_int = 17;
const CE_RIDER_DEATH: c_int = 18;
const CE_BLUE_EXPLOSION: c_int = 19;
const CE_GREEN_SMOKE: c_int = 20;
const CE_GREY_SMOKE: c_int = 21;
const CE_RED_SMOKE: c_int = 22;
const CE_SLOW_WHITE_SMOKE: c_int = 23;
const CE_REDSPARK: c_int = 24;
const CE_GREENSPARK: c_int = 25;
const CE_TELESMK1: c_int = 26;
const CE_TELESMK2: c_int = 27;
const CE_ICEHIT: c_int = 28;
const CE_MEDUSA_HIT: c_int = 29;
const CE_MEZZO_REFLECT: c_int = 30;
const CE_FLOOR_EXPLOSION2: c_int = 31;
const CE_XBOW_EXPLOSION: c_int = 32;
const CE_NEW_EXPLOSION: c_int = 33;
const CE_MAGIC_MISSILE_EXPLOSION: c_int = 34;
const CE_GHOST: c_int = 35;
const CE_BONE_EXPLOSION: c_int = 36;
const CE_REDCLOUD: c_int = 37;
const CE_TELEPORTERPUFFS: c_int = 38;
const CE_TELEPORTERBODY: c_int = 39;
const CE_BONESHARD: c_int = 40;
const CE_BONESHRAPNEL: c_int = 41;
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

/// The smoke puffs: origin, velocity and frame length on the wire.
macro_rules! smoke {
    () => {
        CE_WHITE_SMOKE
            | CE_GREEN_SMOKE
            | CE_GREY_SMOKE
            | CE_RED_SMOKE
            | CE_SLOW_WHITE_SMOKE
            | CE_TELESMK1
            | CE_TELESMK2
            | CE_GHOST
            | CE_REDCLOUD
            | CE_FLAMESTREAM
            | CE_ACID_MUZZFL
            | CE_FLAMEWALL
            | CE_FLAMEWALL2
            | CE_ONFIRE
            | CE_RIPPLE
    };
}

/// The sprite explosions: an origin only.
macro_rules! explosion {
    () => {
        CE_SM_WHITE_FLASH
            | CE_YELLOWRED_FLASH
            | CE_BLUESPARK
            | CE_YELLOWSPARK
            | CE_SM_CIRCLE_EXP
            | CE_BG_CIRCLE_EXP
            | CE_SM_EXPLOSION
            | CE_SM_EXPLOSION2
            | CE_LG_EXPLOSION
            | CE_FLOOR_EXPLOSION
            | CE_BLUE_EXPLOSION
            | CE_REDSPARK
            | CE_GREENSPARK
            | CE_ICEHIT
            | CE_MEDUSA_HIT
            | CE_MEZZO_REFLECT
            | CE_FLOOR_EXPLOSION2
            | CE_XBOW_EXPLOSION
            | CE_NEW_EXPLOSION
            | CE_MAGIC_MISSILE_EXPLOSION
            | CE_BONE_EXPLOSION
            | CE_BLDRN_EXPL
            | CE_ACID_HIT
            | CE_ACID_SPLAT
            | CE_ACID_EXPL
            | CE_LBALL_EXPL
            | CE_FIREWALL_SMALL
            | CE_FIREWALL_MEDIUM
            | CE_FIREWALL_LARGE
            | CE_FBOOM
            | CE_BOMB
            | CE_BRN_BOUNCE
            | CE_LSHOCK
    };
}

/// The flashes: an origin only, in the Flash member.
macro_rules! flash {
    () => {
        CE_WHITE_FLASH | CE_BLUE_FLASH | CE_SM_BLUE_FLASH | CE_HWSPLITFLASH | CE_RED_FLASH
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
unsafe fn facts() -> &'static TargetFacts {
    &*ptr::addr_of!(SvEffectHw_TargetFacts)
}

/// The C's `(int) f` for a float: cvttss2si on x86, saturating elsewhere.
#[inline(always)]
fn integer(f: f32) -> c_int {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    if f.is_nan() || f >= 2147483648.0 {
        return c_int::MIN;
    }
    f as c_int
}

#[inline(always)]
unsafe fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.add(offset).cast::<T>()
}

#[inline(always)]
unsafe fn slot(idx: c_int) -> *mut u8 {
    let f = facts();
    f.effects.offset(idx as isize * f.effect_size as isize)
}

#[inline(always)]
unsafe fn vec3(e: *mut u8, offset: usize) -> Vec3 {
    *at::<Vec3>(e, offset)
}

#[inline(always)]
unsafe fn g_float(ofs: usize) -> c_float {
    *(*facts().globals).add(ofs)
}

#[inline(always)]
unsafe fn g_int(ofs: usize) -> c_int {
    *(*facts().globals).add(ofs).cast::<c_int>()
}

#[inline(always)]
unsafe fn g_vector(ofs: usize) -> Vec3 {
    *(*facts().globals).add(ofs).cast::<Vec3>()
}

/// G_EDICTNUM: the global holds a byte offset into the edicts.
#[inline(always)]
unsafe fn g_edictnum(ofs: usize) -> c_int {
    NUM_FOR_EDICT((*facts().edicts).wrapping_offset(g_int(ofs) as isize))
}

unsafe fn coords(sb: *mut SizeBufC, v: Vec3) {
    for value in v {
        MSG_WriteCoord(sb, value);
    }
}

unsafe fn floats(sb: *mut SizeBufC, v: Vec3) {
    for value in v {
        MSG_WriteFloat(sb, value);
    }
}

unsafe fn bad_type(function: &core::ffi::CStr) -> ! {
    PR_RunError(c"%s: bad type".as_ptr(), function.as_ptr())
}

/// The first slot that is unused or has expired, or max_effects.
unsafe fn free_slot() -> c_int {
    let f = facts();
    let mut idx = 0;
    while idx < f.max_effects {
        let e = slot(idx);
        let expire = *at::<c_float>(e, f.expire_time);
        if *at::<c_int>(e, f.kind) == 0 || (expire != 0.0 && expire as c_double <= *f.time) {
            break;
        }
        idx += 1;
    }
    idx
}

unsafe fn expire_in(e: *mut u8, seconds: c_double) {
    let f = facts();
    let mut t = (*f.time + seconds) as c_float;
    // #1156: a float at or below sv.time would free the slot at once.
    if t as c_double <= *f.time {
        t = next_up(t);
    }
    *at::<c_float>(e, f.expire_time) = t;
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

/// The crossbow bolts that have turned, each after the volley's own fields.
unsafe fn turned_bolts(msg: *mut SizeBufC, e: *mut u8) {
    let f = facts();
    let turned = *at::<c_int>(e, f.xbow_turnedbolts);
    for i in 0..5 {
        if (1 << i) & turned != 0 {
            coords(msg, vec3(e, f.xbow_origin + i * VEC3));
            let vel = vec3(e, f.xbow_vel + i * VEC3);
            MSG_WriteAngle(msg, vel[0]);
            MSG_WriteAngle(msg, vel[1]);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn SV_SendEffect(sb: *mut SizeBufC, idx: c_int) {
    let f = facts();
    let e = slot(idx);
    let mut do_test = *f.ce_scale > 0.0;
    let mut test: Vec3 = [0.0; 3];

    match *at::<c_int>(e, f.kind) {
        CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => test = vec3(e, f.xbow_origin + 5 * VEC3),
        CE_SCARABCHAIN | CE_TRIPMINE => test = vec3(e, f.chain_origin),
        CE_TRIPMINESTILL | CE_RAIN | CE_FOUNTAIN | CE_RIDER_DEATH => do_test = false,
        CE_QUAKE => test = vec3(e, f.quake_origin),
        smoke!() | explosion!() | CE_FLOOR_EXPLOSION3 | flash!() => test = vec3(e, f.smoke_origin),
        CE_TELEPORTERPUFFS | CE_TELEPORTERBODY => test = vec3(e, f.teleporter_origin),
        CE_DEATHBUBBLES => {
            let owner = *at::<c_int>(e, f.bubble_owner);
            if owner < 0 || owner >= *f.num_edicts {
                return;
            }
            // #1156: the owner's own origin (see FIXED in the header).
            test = vec3(EDICT_NUM(owner), f.origin);
        }
        CE_HWDRILLA | CE_BONESHRAPNEL | CE_HWBONEBALL | missile!() => test = vec3(e, f.missile_origin),
        _ => bad_type(c"SV_SendEffect"),
    }

    let msg = f.multicast;
    let kind = *at::<c_int>(e, f.kind);
    MSG_WriteByte(msg, f.start_effect);
    MSG_WriteByte(msg, idx);
    MSG_WriteByte(msg, kind);

    match kind {
        CE_RAIN => {
            coords(msg, vec3(e, f.rain_min_org));
            coords(msg, vec3(e, f.rain_max_org));
            coords(msg, vec3(e, f.rain_e_size));
            coords(msg, vec3(e, f.rain_dir));
            MSG_WriteShort(msg, *at::<c_int>(e, f.rain_color));
            MSG_WriteShort(msg, *at::<c_int>(e, f.rain_count));
            MSG_WriteFloat(msg, *at::<c_float>(e, f.rain_wait));
        }
        CE_FOUNTAIN => {
            coords(msg, vec3(e, f.fountain_pos));
            for value in vec3(e, f.fountain_angle) {
                MSG_WriteAngle(msg, value);
            }
            coords(msg, vec3(e, f.fountain_movedir));
            MSG_WriteShort(msg, *at::<c_int>(e, f.fountain_color));
            MSG_WriteByte(msg, *at::<c_int>(e, f.fountain_cnt));
        }
        CE_QUAKE => {
            coords(msg, vec3(e, f.quake_origin));
            MSG_WriteFloat(msg, *at::<c_float>(e, f.quake_radius));
        }
        smoke!() => {
            coords(msg, vec3(e, f.smoke_origin));
            floats(msg, vec3(e, f.smoke_velocity));
            MSG_WriteFloat(msg, *at::<c_float>(e, f.smoke_framelength));
        }
        explosion!() | flash!() => coords(msg, vec3(e, f.smoke_origin)),
        CE_RIDER_DEATH => coords(msg, vec3(e, f.rd_origin)),
        CE_TELEPORTERPUFFS => coords(msg, vec3(e, f.teleporter_origin)),
        CE_TELEPORTERBODY => {
            coords(msg, vec3(e, f.teleporter_origin));
            floats(msg, vec3(e, f.teleporter_velocity));
            MSG_WriteFloat(msg, *at::<c_float>(e, f.teleporter_skinnum));
        }
        CE_BONESHRAPNEL | CE_HWBONEBALL => {
            coords(msg, vec3(e, f.missile_origin));
            floats(msg, vec3(e, f.missile_velocity));
            floats(msg, vec3(e, f.missile_angle));
            floats(msg, vec3(e, f.missile_avelocity));
        }
        missile!() => {
            coords(msg, vec3(e, f.missile_origin));
            floats(msg, vec3(e, f.missile_velocity));
        }
        CE_HWDRILLA => {
            coords(msg, vec3(e, f.missile_origin));
            let angle = vec3(e, f.missile_angle);
            MSG_WriteAngle(msg, angle[0]);
            MSG_WriteAngle(msg, angle[1]);
            MSG_WriteShort(msg, integer(*at::<c_float>(e, f.missile_speed)));
        }
        CE_DEATHBUBBLES => {
            MSG_WriteShort(msg, *at::<c_int>(e, f.bubble_owner));
            for value in vec3(e, f.bubble_offset) {
                MSG_WriteByte(msg, integer(value));
            }
            MSG_WriteByte(msg, *at::<c_int>(e, f.bubble_count));
        }
        CE_SCARABCHAIN => {
            coords(msg, vec3(e, f.chain_origin));
            let owner = *at::<c_int>(e, f.chain_owner);
            MSG_WriteShort(msg, owner.wrapping_add(*at::<c_int>(e, f.chain_material)));
            MSG_WriteByte(msg, *at::<c_int>(e, f.chain_tag));
        }
        CE_TRIPMINESTILL | CE_TRIPMINE => {
            coords(msg, vec3(e, f.chain_origin));
            floats(msg, vec3(e, f.chain_velocity));
        }
        CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => {
            coords(msg, vec3(e, f.xbow_origin + 5 * VEC3));
            let angle = vec3(e, f.xbow_angle);
            MSG_WriteAngle(msg, angle[0]);
            MSG_WriteAngle(msg, angle[1]);
            if kind == CE_HWXBOWSHOOT {
                MSG_WriteByte(msg, *at::<c_int>(e, f.xbow_bolts));
                MSG_WriteByte(msg, *at::<c_int>(e, f.xbow_randseed));
            }
            MSG_WriteByte(msg, *at::<c_int>(e, f.xbow_turnedbolts));
            MSG_WriteByte(msg, *at::<c_int>(e, f.xbow_activebolts));
            turned_bolts(msg, e);
        }
        _ => bad_type(c"SV_SendEffect"),
    }

    if !sb.is_null() {
        SZ_Write(sb, (*msg).data as *const c_void, (*msg).cursize);
        SZ_Clear(msg);
    } else {
        SV_Multicast(test.as_ptr(), if do_test { f.pvs_r } else { f.all_r });
        *at::<c_uint>(e, f.client_list) = clients_multicast;
    }
}

#[no_mangle]
pub unsafe extern "C" fn SV_ParseEffect(sb: *mut SizeBufC) {
    let f = facts();
    let effect = integer(g_float(OFS_PARM0)) as u8;

    // #1156: no HexenWorld payload, and a stock client would Host_Error on
    // it; dropped rather than fatal (see FIXED above).
    if effect as c_int == CE_FLOOR_EXPLOSION3 {
        if !FLOOR_EXPLOSION3_WARNED {
            FLOOR_EXPLOSION3_WARNED = true;
            CON_Printf(
                PRINT_DEVEL,
                c"%s: CE_FLOOR_EXPLOSION3 has no HexenWorld encoding, dropped\n".as_ptr(),
                c"SV_ParseEffect".as_ptr(),
            );
        }
        *(*f.globals).add(OFS_RETURN) = -1.0;
        return;
    }

    let idx = free_slot();
    if idx >= f.max_effects {
        PR_RunError(c"MAX_EFFECTS reached".as_ptr());
    }

    let e = slot(idx);
    ptr::write_bytes(e, 0, f.effect_size);

    match effect as c_int {
        CE_RAIN => {
            *at::<Vec3>(e, f.rain_min_org) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.rain_max_org) = g_vector(OFS_PARM2);
            *at::<Vec3>(e, f.rain_e_size) = g_vector(OFS_PARM3);
            *at::<Vec3>(e, f.rain_dir) = g_vector(OFS_PARM4);
            *at::<c_int>(e, f.rain_color) = integer(g_float(OFS_PARM5));
            *at::<c_int>(e, f.rain_count) = integer(g_float(OFS_PARM6));
            *at::<c_float>(e, f.rain_wait) = g_float(OFS_PARM7);
            *at::<c_float>(e, f.rain_next_time) = 0.0;
        }
        CE_FOUNTAIN => {
            *at::<Vec3>(e, f.fountain_pos) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.fountain_angle) = g_vector(OFS_PARM2);
            *at::<Vec3>(e, f.fountain_movedir) = g_vector(OFS_PARM3);
            *at::<c_int>(e, f.fountain_color) = integer(g_float(OFS_PARM4));
            *at::<c_int>(e, f.fountain_cnt) = integer(g_float(OFS_PARM5));
        }
        CE_QUAKE => {
            *at::<Vec3>(e, f.quake_origin) = g_vector(OFS_PARM1);
            *at::<c_float>(e, f.quake_radius) = g_float(OFS_PARM2);
        }
        CE_WHITE_SMOKE | CE_GREEN_SMOKE | CE_GREY_SMOKE | CE_RED_SMOKE | CE_SLOW_WHITE_SMOKE
        | CE_TELESMK1 | CE_TELESMK2 | CE_GHOST | CE_REDCLOUD | CE_RIPPLE => {
            *at::<Vec3>(e, f.smoke_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.smoke_velocity) = g_vector(OFS_PARM2);
            *at::<c_float>(e, f.smoke_framelength) = g_float(OFS_PARM3);
            expire_in(e, 1.0);
        }
        CE_ACID_MUZZFL | CE_FLAMESTREAM | CE_FLAMEWALL | CE_FLAMEWALL2 | CE_ONFIRE => {
            *at::<Vec3>(e, f.smoke_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.smoke_velocity) = g_vector(OFS_PARM2);
            *at::<c_float>(e, f.smoke_framelength) = 0.05;
            *at::<c_float>(e, f.smoke_frame) = g_float(OFS_PARM3);
            expire_in(e, 1.0);
        }
        explosion!() => {
            *at::<Vec3>(e, f.smoke_origin) = g_vector(OFS_PARM1);
            expire_in(e, 1.0);
        }
        flash!() => {
            *at::<Vec3>(e, f.flash_origin) = g_vector(OFS_PARM1);
            expire_in(e, 1.0);
        }
        CE_RIDER_DEATH => *at::<Vec3>(e, f.rd_origin) = g_vector(OFS_PARM1),
        CE_TELEPORTERPUFFS => {
            *at::<Vec3>(e, f.teleporter_origin) = g_vector(OFS_PARM1);
            expire_in(e, 1.0);
        }
        CE_TELEPORTERBODY => {
            *at::<Vec3>(e, f.teleporter_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.teleporter_velocity) = g_vector(OFS_PARM2);
            *at::<c_float>(e, f.teleporter_skinnum) = g_float(OFS_PARM3);
            expire_in(e, 1.0);
        }
        CE_BONESHRAPNEL | CE_HWBONEBALL => {
            *at::<Vec3>(e, f.missile_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.missile_velocity) = g_vector(OFS_PARM2);
            *at::<Vec3>(e, f.missile_angle) = g_vector(OFS_PARM3);
            // PARM2, the velocity, on purpose: stock's spin (#1201, see
            // the header)
            *at::<Vec3>(e, f.missile_avelocity) = g_vector(OFS_PARM2);
            expire_in(e, 10.0);
        }
        missile!() => {
            *at::<Vec3>(e, f.missile_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.missile_velocity) = g_vector(OFS_PARM2);
            expire_in(e, 10.0);
        }
        CE_DEATHBUBBLES => {
            *at::<Vec3>(e, f.bubble_offset) = g_vector(OFS_PARM2);
            *at::<c_int>(e, f.bubble_owner) = g_edictnum(OFS_PARM1);
            *at::<c_int>(e, f.bubble_count) = integer(g_float(OFS_PARM3));
            expire_in(e, 30.0);
        }
        CE_HWDRILLA => {
            *at::<Vec3>(e, f.missile_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.missile_angle) = g_vector(OFS_PARM2);
            *at::<c_float>(e, f.missile_speed) = g_float(OFS_PARM3);
            expire_in(e, 10.0);
        }
        CE_TRIPMINESTILL | CE_TRIPMINE => {
            *at::<Vec3>(e, f.chain_origin) = g_vector(OFS_PARM1);
            *at::<Vec3>(e, f.chain_velocity) = g_vector(OFS_PARM2);
            expire_in(e, if effect as c_int == CE_TRIPMINESTILL { 70.0 } else { 10.0 });
        }
        CE_SCARABCHAIN => {
            *at::<Vec3>(e, f.chain_origin) = g_vector(OFS_PARM1);
            *at::<c_int>(e, f.chain_owner) = g_edictnum(OFS_PARM2);
            *at::<c_int>(e, f.chain_material) = g_int(OFS_PARM3);
            *at::<c_int>(e, f.chain_tag) = g_int(OFS_PARM4);
            *at::<c_int>(e, f.chain_state) = 0;
            expire_in(e, 15.0);
        }
        CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => {
            let origin = g_vector(OFS_PARM1);
            for i in 0..6 {
                *at::<Vec3>(e, f.xbow_origin + i * VEC3) = origin;
            }
            *at::<Vec3>(e, f.xbow_angle) = g_vector(OFS_PARM2);
            if effect as c_int == CE_HWSHEEPINATOR {
                *at::<c_int>(e, f.xbow_bolts) = 5;
                *at::<c_int>(e, f.xbow_activebolts) = 31;
                *at::<c_int>(e, f.xbow_randseed) = 0;
                *at::<c_int>(e, f.xbow_turnedbolts) = 0;
                expire_in(e, 7.0);
            } else {
                let bolts = integer(g_float(OFS_PARM3));
                *at::<c_int>(e, f.xbow_bolts) = bolts;
                *at::<c_int>(e, f.xbow_randseed) = integer(g_float(OFS_PARM4));
                *at::<c_int>(e, f.xbow_turnedbolts) = 0;
                *at::<c_int>(e, f.xbow_activebolts) = if bolts == 3 { 7 } else { 31 };
                expire_in(e, 15.0);
            }
        }
        _ => bad_type(c"SV_ParseEffect"),
    }

    // #1156: stored once the type is known, so a bad one claims no slot.
    *at::<c_int>(e, f.kind) = effect as c_int;
    *(*f.globals).add(OFS_RETURN) = idx as c_float;

    SV_SendEffect(sb, idx);
}

#[no_mangle]
pub unsafe extern "C" fn SV_setseed(seed: c_int) {
    RANDOMSEED = seed as c_uint;
}

#[no_mangle]
pub unsafe extern "C" fn SV_seedrand() -> c_float {
    RANDOMSEED = RANDOMSEED.wrapping_mul(877).wrapping_add(573) % 9968;
    // The shipped -ffast-math quotient, which the client's CL_HWEffectRandom
    // also computes (see THE FLOATS).
    RANDOMSEED as c_float * (1.0 / 9968.0)
}

#[no_mangle]
pub unsafe extern "C" fn SV_ParseMultiEffect(sb: *mut SizeBufC) {
    let f = facts();
    MULTI_EFFECT_ID_COUNT = 0;
    let effect = integer(g_float(OFS_PARM0)) as u8;
    if effect as c_int != CE_HWRAVENPOWER {
        bad_type(c"SV_ParseMultiEffect");
    }
    // Three effect ids are set aside for the one message.
    MSG_WriteByte(sb, f.multieffect);
    MSG_WriteByte(sb, effect as c_int);
    let origin = g_vector(OFS_PARM1);
    coords(sb, origin);
    let velocity = g_vector(OFS_PARM2);
    coords(sb, velocity);
    for count in 0..3 {
        let idx = free_slot();
        if idx >= f.max_effects {
            PR_RunError(c"MAX_EFFECTS reached".as_ptr());
        }
        MSG_WriteByte(sb, idx);
        let e = slot(idx);
        // #1156: cleared, so nothing of the slot's last effect carries over.
        ptr::write_bytes(e, 0, f.effect_size);
        *at::<c_int>(e, f.kind) = CE_HWRAVENPOWER;
        *at::<Vec3>(e, f.missile_origin) = origin;
        *at::<Vec3>(e, f.missile_velocity) = velocity;
        expire_in(e, 10.0);
        (*ptr::addr_of_mut!(MULTI_EFFECT_IDS))[count] = idx as c_float;
    }
}

#[no_mangle]
pub unsafe extern "C" fn SV_GetMultiEffectId() -> c_float {
    MULTI_EFFECT_ID_COUNT = MULTI_EFFECT_ID_COUNT.wrapping_add(1);
    let ids = &*ptr::addr_of!(MULTI_EFFECT_IDS);
    // DEPARTURE (header): the C reads past the array here.
    match usize::try_from(MULTI_EFFECT_ID_COUNT.wrapping_sub(1)) {
        Ok(i) if i < ids.len() => ids[i],
        _ => -1.0,
    }
}

/// One field of a saved effect: a float or an int, at an offset in the
/// slot, followed by a space or, for the last of some types, a newline.
#[derive(Clone, Copy)]
enum Saved {
    Float(usize),
    Int(usize),
    FloatLine(usize),
    IntLine(usize),
    /// The line's last float, then `Tail`'s fields after it when any is
    /// set (#1156, #1173): see save_line_end and load_line_tail.
    End(usize, Tail),
}

/// What may follow a line's last float; an old save never has it.
#[derive(Clone, Copy)]
enum Tail {
    /// CE_TELEPORTERBODY: velocity[0] and the skin, after origin[2].
    Body,
    /// The smokes: the frame, after the frame length.
    Smoke,
}

impl Tail {
    /// The tail's float offsets, and how many there are.
    unsafe fn fields(self) -> ([usize; 4], usize) {
        let f = facts();
        match self {
            Tail::Body => {
                let v = f.teleporter_velocity; // velocity[0]
                ([v, v + 4, v + 8, f.teleporter_skinnum], 4)
            }
            Tail::Smoke => ([f.smoke_frame, 0, 0, 0], 1),
        }
    }
}

impl Saved {
    fn format(self) -> *const c_char {
        match self {
            Saved::Float(_) => c"%f ".as_ptr(),
            Saved::Int(_) => c"%d ".as_ptr(),
            Saved::FloatLine(_) => c"%f\n".as_ptr(),
            Saved::IntLine(_) => c"%d\n".as_ptr(),
            Saved::End(..) => c"%f".as_ptr(),
        }
    }
}

/// The fields SV_SaveEffects writes and SV_LoadEffects reads for a type, in
/// order; false for a type neither handles.
unsafe fn saved_fields(kind: c_int, mut visit: impl FnMut(Saved)) -> bool {
    let f = facts();
    let visit = &mut visit;
    let floats = |visit: &mut dyn FnMut(Saved), offset: usize, count: usize| {
        for i in 0..count {
            visit(Saved::Float(offset + i * 4));
        }
    };
    match kind {
        CE_RAIN => {
            floats(visit, f.rain_min_org, 3);
            floats(visit, f.rain_max_org, 3);
            floats(visit, f.rain_e_size, 3);
            floats(visit, f.rain_dir, 3);
            visit(Saved::Int(f.rain_color));
            visit(Saved::Int(f.rain_count));
            visit(Saved::FloatLine(f.rain_wait));
        }
        CE_FOUNTAIN => {
            floats(visit, f.fountain_pos, 3);
            floats(visit, f.fountain_angle, 3);
            floats(visit, f.fountain_movedir, 3);
            visit(Saved::Int(f.fountain_color));
            visit(Saved::IntLine(f.fountain_cnt));
        }
        CE_QUAKE => {
            floats(visit, f.quake_origin, 3);
            visit(Saved::FloatLine(f.quake_radius));
        }
        smoke!() => {
            floats(visit, f.smoke_origin, 3);
            floats(visit, f.smoke_velocity, 3);
            visit(Saved::End(f.smoke_framelength, Tail::Smoke));
        }
        CE_TELEPORTERBODY => {
            floats(visit, f.teleporter_origin, 2);
            visit(Saved::End(f.teleporter_origin + 8, Tail::Body));
        }
        explosion!() | flash!() | CE_RIDER_DEATH | CE_TELEPORTERPUFFS => {
            let origin = match kind {
                explosion!() => f.smoke_origin,
                flash!() => f.flash_origin,
                CE_RIDER_DEATH => f.rd_origin,
                _ => f.teleporter_origin,
            };
            floats(visit, origin, 2);
            visit(Saved::FloatLine(origin + 8));
        }
        CE_BONESHRAPNEL | CE_HWBONEBALL => {
            floats(visit, f.missile_origin, 3);
            floats(visit, f.missile_velocity, 3);
            floats(visit, f.missile_angle, 3);
            floats(visit, f.missile_avelocity, 3);
        }
        missile!() => {
            floats(visit, f.missile_origin, 3);
            floats(visit, f.missile_velocity, 3);
        }
        CE_DEATHBUBBLES => {
            floats(visit, f.bubble_offset, 3);
            visit(Saved::Int(f.bubble_owner));
            visit(Saved::Int(f.bubble_count));
        }
        CE_HWDRILLA => {
            floats(visit, f.missile_origin, 3);
            floats(visit, f.missile_angle, 3);
            visit(Saved::Float(f.missile_speed));
        }
        CE_SCARABCHAIN => {
            floats(visit, f.chain_origin, 3);
            visit(Saved::Int(f.chain_owner));
            visit(Saved::Int(f.chain_material));
            visit(Saved::Int(f.chain_tag));
        }
        CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => {
            floats(visit, f.xbow_origin + 5 * VEC3, 3);
            floats(visit, f.xbow_angle, 3);
            visit(Saved::Int(f.xbow_bolts));
            visit(Saved::Int(f.xbow_activebolts));
            visit(Saved::Int(f.xbow_turnedbolts));
        }
        CE_TRIPMINESTILL | CE_TRIPMINE => {
            floats(visit, f.chain_origin, 3);
            floats(visit, f.chain_velocity, 3);
        }
        _ => return false,
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn SV_SaveEffects(fh: *mut File) {
    let f = facts();
    let mut count: c_int = 0;
    for idx in 0..f.max_effects {
        if *at::<c_int>(slot(idx), f.kind) != 0 {
            count += 1;
        }
    }
    fprintf(fh, c"Effects: %d\n".as_ptr(), count);

    for idx in 0..f.max_effects {
        let e = slot(idx);
        let kind = *at::<c_int>(e, f.kind);
        if kind == 0 {
            continue;
        }
        let expire = *at::<c_float>(e, f.expire_time) as c_double;
        fprintf(fh, c"Effect: %d %d %f: ".as_ptr(), idx, kind, expire);
        let known = saved_fields(kind, |field| match field {
            Saved::Float(o) | Saved::FloatLine(o) => {
                fprintf(fh, field.format(), *at::<c_float>(e, o) as c_double);
            }
            Saved::Int(o) | Saved::IntLine(o) => {
                fprintf(fh, field.format(), *at::<c_int>(e, o));
            }
            Saved::End(o, tail) => save_line_end(fh, e, o, tail),
        });
        if !known {
            SV_Error(c"%s: bad type".as_ptr(), c"SV_SaveEffects".as_ptr());
        }
    }
}

/// #1156: not 0 or -0, a NaN included; the C reads the bits too, as
/// -ffast-math may take a NaN for 0 in a comparison.
unsafe fn float_set(e: *mut u8, offset: usize) -> bool {
    (*at::<c_float>(e, offset)).to_bits() & 0x7fff_ffff != 0
}

/// A line's last float, then the tail when any of it is set; without it the
/// line ends at that float, as every save before #1156 and #1173 did.
unsafe fn save_line_end(fh: *mut File, e: *mut u8, last: usize, tail: Tail) {
    let (fields, n) = tail.fields();
    let fields = &fields[..n];
    let value = |o: usize| *at::<c_float>(e, o) as c_double;
    if fields.iter().any(|&o| float_set(e, o)) {
        fprintf(fh, c"%f ".as_ptr(), value(last));
        for (i, &o) in fields.iter().enumerate() {
            let format = if i + 1 < n { c"%f ".as_ptr() } else { c"%f\n".as_ptr() };
            fprintf(fh, format, value(o));
        }
    } else {
        fprintf(fh, c"%f\n".as_ptr(), value(last));
    }
}

/// After a line's last float: the tail when the line goes on, or what the
/// old "%f\n" skipped when it ends there.  Returns the failed scans.
unsafe fn load_line_tail(fh: *mut File, e: *mut u8, tail: Tail) -> c_int {
    let mut c = fgetc(fh);
    while c == b' ' as c_int || c == b'\t' as c_int {
        c = fgetc(fh);
    }
    ungetc(c, fh);
    if c == b'\n' as c_int || c == b'\r' as c_int || c == EOF {
        fscanf(fh, c"\n".as_ptr());
        return 0;
    }
    let (fields, n) = tail.fields();
    let mut err = 0;
    for (i, &o) in fields[..n].iter().enumerate() {
        let format = if i + 1 < n { c"%f ".as_ptr() } else { c"%f\n".as_ptr() };
        err += (fscanf(fh, format, e.add(o)) != 1) as c_int;
    }
    err
}

unsafe fn load_failed(fh: *mut File) -> ! {
    fclose(fh);
    SV_Error(c"Error while loading effects.".as_ptr())
}

#[no_mangle]
pub unsafe extern "C" fn SV_LoadEffects(fh: *mut File) {
    let f = facts();
    let mut total: c_int = -1;
    let mut err: c_int = 0;
    // The map is freshly loaded: clear any effects its spawn functions started.
    ptr::write_bytes(f.effects, 0, f.max_effects as usize * f.effect_size);

    if fscanf(fh, c"Effects: %d\n".as_ptr(), &mut total as *mut c_int) != 1 {
        load_failed(fh);
    }
    if total < 0 || total > f.max_effects {
        fclose(fh);
        SV_Error(c"%s: bad numeffects".as_ptr(), c"SV_LoadEffects".as_ptr());
    }

    for _ in 0..total {
        let mut idx: c_int = -1;
        if fscanf(fh, c"Effect: %d ".as_ptr(), &mut idx as *mut c_int) != 1 {
            load_failed(fh);
        }
        if idx < 0 || idx >= f.max_effects {
            fclose(fh);
            SV_Error(c"%s: bad index".as_ptr(), c"SV_LoadEffects".as_ptr());
        }
        let e = slot(idx);
        // #1173: a repeated index starts from a clear slot.
        ptr::write_bytes(e, 0, f.effect_size);
        let header = fscanf(fh, c"%d %f: ".as_ptr(), at::<c_int>(e, f.kind), at::<c_float>(e, f.expire_time));
        err += (header != 2) as c_int;
        let known = saved_fields(*at::<c_int>(e, f.kind), |field| {
            let (Saved::Float(o) | Saved::Int(o) | Saved::FloatLine(o) | Saved::IntLine(o) | Saved::End(o, _)) =
                field;
            err += (fscanf(fh, field.format(), e.add(o)) != 1) as c_int;
            if let Saved::End(_, tail) = field {
                err += load_line_tail(fh, e, tail);
            }
        });
        if !known {
            fclose(fh);
            SV_Error(c"%s: bad type".as_ptr(), c"SV_LoadEffects".as_ptr());
        }
        if err != 0 {
            load_failed(fh);
        }
    }
}
