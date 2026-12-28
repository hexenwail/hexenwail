// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/hexen2/sv_effect.c, Hexen II's server side of
// the client effects (#1152, Phase 7 of #294): SV_ClearEffects,
// SV_SendEffect, SV_UpdateEffects, SV_ParseEffect, SV_SaveEffects,
// SV_LoadLightstyles and SV_LoadEffects.  The C is frozen in
// engine/rust/sv_effect_h2/tests/original.c. Its full-state checkpoints
// cover the listen and dedicated adapters independently.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Hexen II only: hexenwail (the listen server, the web build included) and
// h2ded link the sv_effect_h2 feature.  HexenWorld's server has its own,
// sv_effect_hw.rs (#1153).  Layouts, constants and globals come through
// engine/rust/sv_effect_h2_target.c. Its C entry points deliver PR_RunError
// or Host_Error only after the operation has returned its status.
//
// sv.Effects[] is a table of MAX_EFFECTS struct EffectT.  PF_starteffect
// (pr_cmds.c) calls SV_ParseEffect, which takes the first free or expired
// slot, fills it from the QuakeC parameters, hands its index back to QC and
// sends it.  SV_UpdateEffects sends every live slot to a client that has
// just connected.  The savegame carries the table as text: SV_SaveEffects
// writes it, SV_LoadLightstyles reads the light styles before it, and
// SV_LoadEffects reads it back.
//
// THE WIRE, PER PROTOCOL
//
//   Every effect is svc_start_effect, the slot, the type and the type's
//   fields.  Two things depend on the protocol, both read when the effect is
//   sent, as the C reads them:
//
//   * a smoke's frame is sent only when sv_protocol > PROTOCOL_RAVEN_111
//     (18): 1.11 clients do not read it;
//   * a fountain's angles are SV_WriteAngle's: four-byte floats for a
//     jsHexen2 client (svs.js_protocol19 and sv_protocol ==
//     PROTOCOL_RAVEN_112), one-byte angles for everyone else.
//
//   The savegame's smoke line follows the first rule only for a frame of
//   0: 1.11 style (no frame) at sv_protocol <= 18 (#1158).
//   SV_LoadEffects reads either style.
//
// THE STDIO FUNCTIONS CALL THE C LIBRARY
//
//   As in sv_main_inv.rs: SV_SaveEffects, SV_LoadLightstyles and
//   SV_LoadEffects read and write the engine's `FILE *` with the C library's
//   own fprintf, fscanf, fgetc, ungetc, feof and fclose, called through FFI,
//   so the stream's buffer, position, pushback and EOF flag are exactly what
//   the C left.  fscanf writes straight into sv.Effects, through the same
//   member addresses the C passes.  glibc's headers redirect the C's fscanf
//   to __isoc99_fscanf, which differs from the plain fscanf this links only
//   in %a; the formats here are %d, %u, %f, %32767s, literals and white
//   space.
//
// C SEMANTICS KEPT
//
//   * CE_BONESHARD/CE_BONESHRAPNEL: SV_ParseEffect copies PARM2, the
//     velocity, into avelocity, on purpose.  The gamecode passes an
//     avelocity as PARM4, but h2 and portals boner.hc never set it for a
//     shard, and the client never applies the effect's angles.  Stock
//     Hexen II therefore spins the bones by their velocity, and that
//     tumble is the vanilla look.  #1170 took PARM4 (#1158 item 1), and
//     every shard was drawn frozen, pointing east; #1201 put PARM2 back.
//   * A slot is free when its type is 0, or when its expire_time is set
//     (non-zero, which a NaN is) and not after sv.time.
//   * Only sv.reliable_datagram is range-tested (sv_ce_scale > 0): the
//     effect then goes to the unreliable datagram of every active client
//     within range and under sv_ce_max_size, and not to the reliable one.
//     Rain, snow, fountains, rider deaths and gravity wells are never
//     range-tested.
//   * SV_LoadEffects' unsigned `u` lives for the whole function, so a
//     chunk whose %u fails to scan stores the previous chunk's value before
//     the load fails.
//   * SV_SendEffect's second switch keeps its `default:` PR_RunError,
//     though the first switch already refused every type it does not
//     handle; the harness's coverage pass exempts exactly that C line.
//
// FIXED, IN THE FROZEN C TOO (#1158)
//
//   * SV_ParseEffect wrote the type into the slot before it checked it, so
//     an unknown type left that slot live with the bad type when PR_RunError
//     ended the frame (a later SV_UpdateEffects or SV_SaveEffects then
//     failed on it too).  The type and the return value are stored once the
//     type is known.
//   * SV_LoadEffects closed the file before the "missing or invalid effect
//     count" Host_Error only, and checked no fscanf after the count: a short
//     or garbled line ran on with zero fields.  Every error path closes the
//     file now, and every scan is checked; one that fails ends the effect's
//     line in "truncated or malformed effect".  The one scan left unchecked
//     is a gravity well's colour: saves written before SV_SaveEffects put
//     separators in that line hold "%f%d%f" run together, where it fails,
//     and those saves still load as they always did, colour 0.
//   * SV_LoadEffects' repeated index reused the slot without clearing it, so
//     fields of the first effect the second did not read survived.  Each
//     index starts from a clear slot.
//   * CE_TELEPORTERBODY: SV_SaveEffects wrote only the origin, so a loaded
//     one had no velocity and skin 0.  When either is set, the line goes on
//     past the origin with velocity[0] and the skin; the loader reads them
//     when the line goes on and stops at the origin when it ends there, so
//     every save written before still loads, and one without them is
//     written the old way, byte for byte.
//   * A save written at sv_protocol 18 dropped every smoke's frame.  The
//     frame is written whatever the protocol when it is not 0; the loader
//     always read both styles, and a protocol-18 save of a frame-0 smoke
//     is still 1.11 style.
//
// THE FLOATS
//
//   * QuakeC floats the C converts to int (rain and fountain color and
//     count, snow flags, gravity-well color) go through `cvt_c`, the x86
//     cvttss2si result: NaN and anything outside the int range is INT_MIN.
//     The ones it converts to a byte (the effect type, a chunk's type and
//     count) are the same conversion's low byte, as GCC compiles a float to
//     unsigned char.  The harness feeds every one NaN, both infinities, 3e9,
//     -3e9 and 2^31.
//   * expire_time is `sv.time + 1` (10, 12) in double, rounded to float.
//     The range test is in float, as the C's: the distance (an int) times
//     sv_ce_scale, squared, against the sum of the three squared
//     differences, left to right.  sv_ce_max_size is compared with the
//     buffer's cursize converted to float.
//   * The tests are the C source's in IEEE.  The engine compiles the C with
//     -O2 -ffast-math, under which GCC may answer an ordered comparison
//     with a NaN either way. The generator checks fast-math C against
//     IEEE C. All differences must involve NaN sv_ce_scale: IEEE reads
//     `NaN > 0` as false and sends untested to sv.reliable_datagram,
//     while fast math can range-test against a NaN distance. The audit
//     rejects any other difference, including NaN times and origins. This
//     port takes the IEEE reading, as the other server ports do.
//
// UNSPECIFIED, NOT UNDEFINED
//
//   SV_LoadEffects can read its `u` before any fscanf has assigned it (the
//   first chunk's %u fails to scan).  Its address was taken, so in C11 that
//   is an unspecified value, not undefined behaviour; the port's is 0.  The
//   harness compiles the C with -ftrivial-auto-var-init=zero so these inputs
//   are compared too.

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};
use core::ptr;

#[path = "sv_effect_init.rs"]
mod init;
#[path = "sv_effect_wire.rs"]
mod wire;

use self::init::{copy_parm_vec, EffectStatus};
use crate::c_cast::cvt_c;
use self::wire::{at, coords, vec3};
use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::SizeBufC;

/// sv_effect_h2_target.c's `sv_effect_h2_facts_t`, field for field.
#[repr(C)]
struct TargetFacts {
    effects: *mut u8,
    effect_size: usize,
    max_effects: c_int,
    max_lightstyles: c_int,
    e_type: usize,
    e_expire_time: usize,
    rain_min_org: usize,
    rain_max_org: usize,
    rain_e_size: usize,
    rain_dir: usize,
    rain_next_time: usize,
    rain_wait: usize,
    rain_color: usize,
    rain_count: usize,
    rain_flags: usize,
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
    flash_origin: usize,
    rd_origin: usize,
    rd_color: usize,
    rd_lifetime: usize,
    tele_origin: usize,
    tele_velocity: usize,
    tele_skinnum: usize,
    missile_origin: usize,
    missile_velocity: usize,
    missile_angle: usize,
    missile_avelocity: usize,
    chunk_origin: usize,
    chunk_type: usize,
    chunk_src_vel: usize,
    chunk_num_chunks: usize,
    reliable_datagram: *mut SizeBufC,
    time: *mut c_double,
    lightstyles: *mut *const c_char,
    maxclients: *mut c_int,
    clients: *mut *mut u8,
    client_size: usize,
    client_active: usize,
    client_datagram: usize,
    client_edict: usize,
    edict_origin: usize,
    protocol: *mut c_int,
    js_protocol19: *mut c_int,
    pr_globals: *mut *mut c_float,
    ce_scale: *mut c_float,
    ce_max_size: *mut c_float,
    ofs_return: c_int,
    ofs_parm: [c_int; 8],
    msg_start_effect: c_int,
    raven_111: c_int,
    raven_112: c_int,
}

/// For the harness: the Rust side of the facts layout check.
#[no_mangle]
pub extern "C" fn SvEffectH2_RustFactsSize() -> usize {
    core::mem::size_of::<TargetFacts>()
}

/// The C library's `FILE`, opaque, as sv_main_inv.rs and cvar.rs spell it.
type CFile = c_void;

/// stdio's EOF; glibc, musl and the Windows CRT all define it as -1.
const EOF: c_int = -1;

#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::Hunk_Strdup;
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Hunk_Strdup(s: *const c_char, name: *const c_char) -> *mut c_char;
}

extern "C" {
    static SvEffectH2_TargetFacts: TargetFacts;
    fn fprintf(stream: *mut CFile, format: *const c_char, ...) -> c_int;
    fn fscanf(stream: *mut CFile, format: *const c_char, ...) -> c_int;
    fn fgetc(stream: *mut CFile) -> c_int;
    fn ungetc(c: c_int, stream: *mut CFile) -> c_int;
    fn feof(stream: *mut CFile) -> c_int;
}

#[inline(always)]
unsafe fn facts() -> &'static TargetFacts {
    &*ptr::addr_of!(SvEffectH2_TargetFacts)
}

// effects.h's CE_* numbers.  The harness sends, saves and loads every type
// 0..=255 through both sides, so a renumbered header fails it.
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
const CE_FLAMESTREAM: c_int = 42;
const CE_SNOW: c_int = 43;
const CE_GRAVITYWELL: c_int = 44;
const CE_BLDRN_EXPL: c_int = 45;
const CE_ACID_MUZZFL: c_int = 46;
const CE_ACID_HIT: c_int = 47;
const CE_FIREWALL_SMALL: c_int = 48;
const CE_FIREWALL_MEDIUM: c_int = 49;
const CE_FIREWALL_LARGE: c_int = 50;
const CE_LBALL_EXPL: c_int = 51;
const CE_ACID_SPLAT: c_int = 52;
const CE_ACID_EXPL: c_int = 53;
const CE_FBOOM: c_int = 54;
const CE_CHUNK: c_int = 55;
const CE_BOMB: c_int = 56;
const CE_BRN_BOUNCE: c_int = 57;
const CE_LSHOCK: c_int = 58;
const CE_FLAMEWALL: c_int = 59;
const CE_FLAMEWALL2: c_int = 60;
const CE_FLOOR_EXPLOSION3: c_int = 61;
const CE_ONFIRE: c_int = 62;

/// SV_ParseEffect's first smoke group: the frame length comes from QC.
macro_rules! smoke_qc {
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
    };
}
/// The mission pack's smokes: QC gives the frame, the length is 0.05.
macro_rules! smoke_mp {
    () => {
        CE_ACID_MUZZFL | CE_FLAMESTREAM | CE_FLAMEWALL | CE_FLAMEWALL2 | CE_ONFIRE
    };
}
/// Every smoke: the two groups above.
macro_rules! smoke {
    () => {
        smoke_qc!() | smoke_mp!()
    };
}
/// The sprite explosions and sparks: an origin only.
macro_rules! explosion {
    () => {
        CE_SM_WHITE_FLASH
            | CE_YELLOWRED_FLASH
            | CE_BLUESPARK
            | CE_YELLOWSPARK
            | CE_SM_CIRCLE_EXP
            | CE_BG_CIRCLE_EXP
            | CE_SM_EXPLOSION
            | CE_LG_EXPLOSION
            | CE_FLOOR_EXPLOSION
            | CE_FLOOR_EXPLOSION3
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
/// The flashes: an origin only, Flash.origin.
macro_rules! flash {
    () => {
        CE_WHITE_FLASH | CE_BLUE_FLASH | CE_SM_BLUE_FLASH | CE_RED_FLASH
    };
}

/// The C's `(unsigned char) f`: the low byte of the int conversion, as GCC
/// compiles it.
#[inline(always)]
fn byte_f(f: f32) -> u8 {
    cvt_c(f) as u8
}

// ---- struct EffectT, by the target's offsets ------------------------------------

/// `&sv.Effects[idx]`, 0 <= idx < MAX_EFFECTS.
#[inline(always)]
unsafe fn slot(idx: c_int) -> *mut u8 {
    let f = facts();
    f.effects.add(idx as usize * f.effect_size)
}

#[inline(always)]
unsafe fn int_at(e: *mut u8, member: usize) -> *mut c_int {
    at(e, member)
}

#[inline(always)]
unsafe fn float_at(e: *mut u8, member: usize) -> *mut c_float {
    at(e, member)
}

#[inline(always)]
unsafe fn etype(e: *mut u8) -> c_int {
    *int_at(e, facts().e_type)
}

/// `G_FLOAT(o)`, pr_globals re-read as the macro does.
#[inline(always)]
unsafe fn g_float(o: c_int) -> *mut c_float {
    (*facts().pr_globals).add(o as usize)
}

#[inline(always)]
unsafe fn parm(n: usize) -> *mut c_float {
    g_float(facts().ofs_parm[n])
}

unsafe fn expire_in(e: *mut u8, seconds: c_double) {
    let f = facts();
    *float_at(e, f.e_expire_time) = (*f.time + seconds) as c_float;
}

/// `H2_JSProtocol19 (sv_protocol)`.
#[inline(always)]
unsafe fn js_protocol19() -> bool {
    let f = facts();
    *f.js_protocol19 != 0 && *f.protocol == f.raven_112
}

/// quakeinc.h's `SV_WriteAngle`.
#[inline(always)]
unsafe fn sv_write_angle(sb: *mut SizeBufC, angle: c_float) {
    if js_protocol19() {
        MSG_WriteFloat(sb, angle);
    } else {
        MSG_WriteAngle(sb, angle);
    }
}

// ---- sending ----------------------------------------------------------------------

/// `SV_SendEffect`: slot `idx` to `sb`, or, from sv.reliable_datagram with
/// sv_ce_scale > 0, to the datagram of every active client in range.
unsafe fn send_effect(mut sb: *mut SizeBufC, idx: c_int) -> EffectStatus {
    let f = facts();
    let e = slot(idx);
    let mut do_test = sb == f.reliable_datagram && *f.ce_scale > 0.0;
    let mut test_o1 = [0.0f32; 3];
    let mut test_distance: c_float = 0.0;
    let mut origin = |member: usize, distance: c_float| {
        let v = float_at(e, member);
        test_o1 = [*v, *v.add(1), *v.add(2)];
        test_distance = distance;
    };

    match etype(e) {
        CE_RAIN | CE_SNOW => do_test = false,
        CE_FOUNTAIN => do_test = false,
        CE_QUAKE => origin(f.quake_origin, 700.0),
        smoke!() => origin(f.smoke_origin, 250.0),
        explosion!() => origin(f.smoke_origin, 250.0),
        flash!() => origin(f.smoke_origin, 250.0),
        CE_RIDER_DEATH => do_test = false,
        CE_GRAVITYWELL => do_test = false,
        CE_TELEPORTERPUFFS => origin(f.tele_origin, 350.0),
        CE_TELEPORTERBODY => origin(f.tele_origin, 350.0),
        CE_BONESHARD | CE_BONESHRAPNEL => origin(f.missile_origin, 600.0),
        CE_CHUNK => origin(f.chunk_origin, 600.0),
        _ => return EffectStatus::BadSend,
    }

    let count = if !do_test {
        1
    } else {
        test_distance *= *f.ce_scale;
        test_distance *= test_distance;
        *f.maxclients
    };

    for i in 0..count.max(0) {
        if do_test {
            let client = (*f.clients).add(i as usize * f.client_size);
            if *(client.add(f.client_active) as *const c_int) == 0 {
                continue;
            }
            sb = client.add(f.client_datagram) as *mut SizeBufC;
            let edict = *(client.add(f.client_edict) as *const *mut u8);
            let at = edict.add(f.edict_origin) as *const c_float;
            let diff = [*at - test_o1[0], *at.add(1) - test_o1[1], *at.add(2) - test_o1[2]];
            let size = (diff[0] * diff[0]) + (diff[1] * diff[1]) + (diff[2] * diff[2]);

            if size > test_distance {
                continue;
            }
            if *f.ce_max_size > 0.0 && (*sb).cursize as c_float > *f.ce_max_size {
                continue;
            }
        }

        wire::header(sb, f.msg_start_effect, idx, etype(e));

        match etype(e) {
            CE_RAIN => wire::rain(sb, e),
            CE_SNOW => {
                coords(sb, vec3(e, f.rain_min_org));
                coords(sb, vec3(e, f.rain_max_org));
                MSG_WriteByte(sb, *int_at(e, f.rain_flags));
                coords(sb, vec3(e, f.rain_dir));
                MSG_WriteByte(sb, *int_at(e, f.rain_count));
            }
            CE_FOUNTAIN => wire::fountain(sb, e, |angle| sv_write_angle(sb, angle)),
            CE_QUAKE => wire::quake(sb, e),
            smoke!() => {
                wire::smoke(sb, e);
                // smoke frame is a mission pack thing only
                if *f.protocol > f.raven_111 {
                    MSG_WriteFloat(sb, *float_at(e, f.smoke_frame));
                }
            }
            explosion!() | flash!() => coords(sb, vec3(e, f.smoke_origin)),
            CE_RIDER_DEATH => coords(sb, vec3(e, f.rd_origin)),
            CE_TELEPORTERPUFFS => coords(sb, vec3(e, f.tele_origin)),
            CE_TELEPORTERBODY => {
                wire::motion(sb, e, f.tele_origin, f.tele_velocity); // velocity[0]
                MSG_WriteFloat(sb, *float_at(e, f.tele_skinnum));
            }
            CE_BONESHARD | CE_BONESHRAPNEL => wire::spinning_missile(sb, e),
            CE_GRAVITYWELL => {
                coords(sb, vec3(e, f.rd_origin));
                MSG_WriteShort(sb, *int_at(e, f.rd_color));
                MSG_WriteFloat(sb, *float_at(e, f.rd_lifetime));
            }
            CE_CHUNK => {
                coords(sb, vec3(e, f.chunk_origin));
                MSG_WriteByte(sb, *e.add(f.chunk_type) as c_int);
                coords(sb, vec3(e, f.chunk_src_vel));
                MSG_WriteByte(sb, *e.add(f.chunk_num_chunks) as c_int);
            }
            // The first match accepted exactly these types and the type
            // cannot change between the two, so this is unreachable, as the
            // C's second `default:` is.
            _ => return EffectStatus::BadSend,
        }
    }
    EffectStatus::Ok
}

/// `SV_UpdateEffects`: every live effect, to a client that has just
/// connected.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Update(sb: *mut SizeBufC) -> EffectStatus {
    for idx in 0..facts().max_effects {
        if etype(slot(idx)) != 0 {
            let status = send_effect(sb, idx);
            if !matches!(status, EffectStatus::Ok) {
                return status;
            }
        }
    }
    EffectStatus::Ok
}

/// `SV_ParseEffect`: PF_starteffect.  Takes the first free or expired slot,
/// fills it from the QuakeC parameters, returns its index to QC and sends
/// it.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Parse(sb: *mut SizeBufC) -> EffectStatus {
    let f = facts();
    let effect = byte_f(*parm(0));

    let Some((idx, e)) = init::start(f.e_type, f.e_expire_time) else {
        return EffectStatus::Full;
    };
    match effect as c_int {
        CE_RAIN => init::rain(e),
        CE_SNOW => {
            copy_parm_vec(1, e, f.rain_min_org);
            copy_parm_vec(2, e, f.rain_max_org);
            *int_at(e, f.rain_flags) = cvt_c(*parm(3));
            copy_parm_vec(4, e, f.rain_dir);
            *int_at(e, f.rain_count) = cvt_c(*parm(5));
            *float_at(e, f.rain_next_time) = 0.0;
        }
        CE_FOUNTAIN => init::fountain(e),
        CE_QUAKE => init::quake(e),
        smoke_qc!() => init::smoke(e),
        smoke_mp!() => init::smoke_mp(e),
        explosion!() => init::puff(e, f.smoke_origin),
        flash!() => init::puff(e, f.flash_origin),
        CE_RIDER_DEATH => copy_parm_vec(1, e, f.rd_origin),
        CE_GRAVITYWELL => {
            copy_parm_vec(1, e, f.rd_origin);
            *int_at(e, f.rd_color) = cvt_c(*parm(2));
            *float_at(e, f.rd_lifetime) = *parm(3);
        }
        CE_TELEPORTERPUFFS => init::puff(e, f.tele_origin),
        CE_TELEPORTERBODY => init::body(e, f.tele_origin, f.tele_velocity, f.tele_skinnum),
        CE_BONESHARD | CE_BONESHRAPNEL => init::spinning_missile(e),
        CE_CHUNK => {
            copy_parm_vec(1, e, f.chunk_origin);
            *e.add(f.chunk_type) = byte_f(*parm(2));
            copy_parm_vec(3, e, f.chunk_src_vel);
            *e.add(f.chunk_num_chunks) = byte_f(*parm(4));
            expire_in(e, 12.0);
        }
        _ => return EffectStatus::BadParse,
    }

    // #1158: stored once the type is known, so a bad one claims no slot.
    *int_at(e, f.e_type) = effect as c_int;
    *g_float(f.ofs_return) = idx as c_float;

    send_effect(sb, idx)
}

// ---- the savegame -------------------------------------------------------------------

#[path = "sv_effect_save.rs"]
mod save;

pub(crate) use self::save::FileResult;
use self::save::{floats, FileStatus, Saved};
use self::CFile as File;

const OTHER_SPINNING_MISSILE: c_int = CE_BONESHARD;

unsafe fn teleporter_offsets() -> (usize, usize, usize) {
    let f = facts();
    (f.tele_origin, f.tele_velocity, f.tele_skinnum)
}

unsafe fn variant_fields(kind: c_int, visit: &mut impl FnMut(Saved)) -> bool {
    let f = facts();
    match kind {
        CE_SNOW => {
            floats(visit, f.rain_min_org, 3);
            floats(visit, f.rain_max_org, 3);
            visit(Saved::Int(f.rain_flags));
            floats(visit, f.rain_dir, 3);
            visit(Saved::Int(f.rain_count));
        }
        CE_GRAVITYWELL => {
            floats(visit, f.rd_origin, 3);
            visit(Saved::GravityColor(f.rd_color));
            visit(Saved::FloatLine(f.rd_lifetime));
        }
        CE_CHUNK => {
            floats(visit, f.chunk_origin, 3);
            visit(Saved::Byte(f.chunk_type));
            floats(visit, f.chunk_src_vel, 3);
            visit(Saved::Byte(f.chunk_num_chunks));
        }
        _ => return false,
    }
    true
}

// The host owns the FILE, including on cancellation. The isolated replay
// needs the same diagnostic after the codec has returned to its C caller.
#[cfg_attr(not(feature = "host_save"), no_mangle)]
pub(crate) unsafe extern "C" fn effect_file_error(
    result: FileResult, writing: c_int, text: *mut [c_char; 128],
) -> *const c_char {
    extern "C" {
        fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
    }
    let buf = text.cast::<c_char>();
    let i = result.index;
    use FileStatus::*;
    match result.status {
        Ok => return ptr::null(),
        BadType if writing != 0 => return c"SV_SaveEffects: bad type".as_ptr(),
        BadType => return c"SV_LoadEffects: bad type".as_ptr(),
        MissingCount | BadCount => return c"SV_LoadEffects: missing or invalid effect count".as_ptr(),
        MissingIndex | BadIndex => return c"SV_LoadEffects: bad index".as_ptr(),
        MissingStyle => q_snprintf(buf, 128, c"Truncated savefile: missing light style %d".as_ptr(), i),
        EarlyHeader => {
            let suffix = if i == 64 { c" (jsHexen2 layout)" } else { c"" };
            q_snprintf(buf, 128, c"Incompatible version-5 save: %d light styles, expected %d%s".as_ptr(),
                       i, facts().max_lightstyles, suffix.as_ptr())
        }
        Malformed => q_snprintf(buf, 128, c"SV_LoadEffects: truncated or malformed effect %d".as_ptr(), i),
    };
    buf
}

/// `SV_SaveEffects`: the live effects as savegame text.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Save(fh: *mut CFile) -> FileResult {
    let f = facts();
    save::write(fh, f.e_type, f.e_expire_time, *f.protocol > f.raven_111)
}

/// The NUL-terminated `s` is "Effects:".
unsafe fn is_effects_header(s: *const c_char) -> bool {
    let want = b"Effects:\0";
    for (i, &w) in want.iter().enumerate() {
        if *s.add(i) as u8 != w {
            return false;
        }
    }
    true
}

/// `SV_LoadLightstyles`: the MAX_LIGHTSTYLES light styles before a map
/// save's "Effects:" line, into the hunk.  Refuses a save that runs out
/// first, and names jsHexen2's 64-style layout.  `str_` is the caller's
/// 32768-byte buffer.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_LoadLightstyles(f_: *mut CFile, str_: *mut c_char) -> FileResult {
    let f = facts();
    for i in 0..f.max_lightstyles {
        if fscanf(f_, c"%32767s\n".as_ptr(), str_) != 1 {
            return FileStatus::MissingStyle.at(i);
        }
        if is_effects_header(str_) {
            return FileStatus::EarlyHeader.at(i);
        }
        *f.lightstyles.add(i as usize) = Hunk_Strdup(str_, c"lightstyles".as_ptr());
    }
    FileStatus::Ok.at(-1)
}

// Unlike the body tail, old smoke records look for a line break immediately
// after frame length. Otherwise consume one separator before scanning the frame.
unsafe fn load_smoke_frame(fh: *mut CFile, e: *mut u8) -> c_int {
    let f = facts();
    let mut c = fgetc(fh); // read one char, see what it is
    if c == b'\n' as c_int || c == b'\r' as c_int {
        // 1.11 style
        *float_at(e, f.smoke_frame) = 0.0;
        // past the line ends, then one char back
        while feof(fh) == 0 && (c == b'\n' as c_int || c == b'\r' as c_int) {
            c = fgetc(fh);
        }
        if feof(fh) == 0 {
            ungetc(c, fh);
        }
        0
    } else {
        (fscanf(fh, c" %f\n".as_ptr(), float_at(e, f.smoke_frame)) != 1) as c_int
    }
}

/// `SV_LoadEffects`: the effects of a map save, after the light styles.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Load(fh: *mut CFile) -> FileResult {
    let f = facts();
    save::read(fh, f.e_type, f.e_expire_time)
}
