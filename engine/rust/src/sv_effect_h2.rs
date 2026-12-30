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
//   own fprintf, fscanf, fgetc, ungetc and feof, called through FFI,
//   so the stream's buffer, position, pushback and EOF flag are exactly what
//   the C left.  fscanf writes straight into sv.Effects, through the same
//   member addresses the C passes.  glibc's headers redirect the C's fscanf
//   to __isoc99_fscanf, which differs from the plain fscanf this links only
//   in %a; the formats here are %d, %u, %f, %32767s, literals and white
//   space. Only the host closes the stream after a failed load.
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

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};
use core::ptr;

#[path = "sv_effect_kinds.rs"]
mod kinds;
#[path = "sv_effect_wire.rs"]
mod wire;

use self::init::{EffectStatus, Params};
use self::kinds::{common_flash as flash, common_smoke_qc as smoke_qc, *};
use crate::c_cast::cvt_c;
use self::wire::{Effect, Field, Message, Table, Vec3};
use crate::sizebuf::SizeBufC;

/// sv_effect_h2_target.c's `sv_effect_h2_facts_t`, field for field.
#[repr(C)]
struct TargetFacts {
    effects: *mut u8,
    effect_size: usize,
    max_effects: c_int,
    max_lightstyles: c_int,
    kind: Field<c_int>,
    expire_time: Field<c_float>,
    rain_min_org: Field<Vec3>,
    rain_max_org: Field<Vec3>,
    rain_e_size: Field<Vec3>,
    rain_dir: Field<Vec3>,
    rain_next_time: Field<c_float>,
    rain_wait: Field<c_float>,
    rain_color: Field<c_int>,
    rain_count: Field<c_int>,
    rain_flags: Field<c_int>,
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
    flash_origin: Field<Vec3>,
    rd_origin: Field<Vec3>,
    rd_color: Field<c_int>,
    rd_lifetime: Field<c_float>,
    teleporter_origin: Field<Vec3>,
    teleporter_velocity: Field<Vec3>,
    teleporter_skinnum: Field<c_float>,
    missile_origin: Field<Vec3>,
    missile_velocity: Field<Vec3>,
    missile_angle: Field<Vec3>,
    missile_avelocity: Field<Vec3>,
    chunk_origin: Field<Vec3>,
    chunk_type: Field<u8>,
    chunk_src_vel: Field<Vec3>,
    chunk_num_chunks: Field<u8>,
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
    globals: *mut *mut c_float,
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
fn facts() -> &'static TargetFacts {
    // SAFETY: the matching target exports this immutable repr(C) table for
    // the process lifetime. Its pointers do not borrow any mutable storage.
    unsafe { &SvEffectH2_TargetFacts }
}

// H2's mission pack IDs. The harness sends, saves and loads every type
// 0..=255 through both sides, so a renumbered header fails it.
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

/// Only H2 has a payload for the third floor explosion.
macro_rules! explosion {
    () => {
        common_explosion!() | CE_FLOOR_EXPLOSION3
    };
}

/// The C's `(unsigned char) f`: the low byte of the int conversion, as GCC
/// compiles it.
#[inline(always)]
fn byte_f(f: f32) -> u8 {
    cvt_c(f) as u8
}

#[path = "sv_effect_init.rs"]
mod init;
#[path = "sv_effect_save.rs"]
mod save;

pub(crate) use self::save::FileResult;
use self::save::{floats, FileStatus, Saved};
use self::CFile as File;
use self::logic::{expiration, load_smoke_frame, variant_fields};

const OTHER_SPINNING_MISSILE: c_int = CE_BONESHARD;

#[forbid(unsafe_code)]
mod logic {
    use super::*;

    pub(super) fn expiration(now: c_double, seconds: c_double) -> c_float {
        (now + seconds) as c_float
    }

    pub(super) fn range(e: Effect) -> Result<Option<(Vec3, c_float)>, EffectStatus> {
        let f = facts();
        let origin = |field, distance| Some((e.get(field), distance));
        Ok(match e.get(f.kind) {
            CE_RAIN | CE_SNOW | CE_FOUNTAIN | CE_RIDER_DEATH | CE_GRAVITYWELL => None,
            CE_QUAKE => origin(f.quake_origin, 700.0),
            smoke!() | explosion!() | flash!() => origin(f.smoke_origin, 250.0),
            CE_TELEPORTERPUFFS => origin(f.teleporter_origin, 350.0),
            CE_TELEPORTERBODY => origin(f.teleporter_origin, 350.0),
            CE_BONESHARD | CE_BONESHRAPNEL => origin(f.missile_origin, 600.0),
            CE_CHUNK => origin(f.chunk_origin, 600.0),
            _ => return Err(EffectStatus::BadSend),
        })
    }

    pub(super) fn outside(at: Vec3, origin: Vec3, test_distance: c_float) -> bool {
        let diff = [at[0] - origin[0], at[1] - origin[1], at[2] - origin[2]];
        let size = (diff[0] * diff[0]) + (diff[1] * diff[1]) + (diff[2] * diff[2]);
        size > test_distance
    }

    pub(super) fn encode(msg: Message, idx: c_int, e: Effect) -> EffectStatus {
        let f = facts();
        msg.header(f.msg_start_effect, idx, e.get(f.kind));
        match e.get(f.kind) {
            CE_RAIN => msg.rain(e),
            CE_SNOW => {
                msg.coords(e.get(f.rain_min_org));
                msg.coords(e.get(f.rain_max_org));
                msg.byte(e.get(f.rain_flags));
                msg.coords(e.get(f.rain_dir));
                msg.byte(e.get(f.rain_count));
            }
            CE_FOUNTAIN => msg.fountain(e, |angle| {
                if js_protocol19() {
                    msg.float(angle);
                } else {
                    msg.angle(angle);
                }
            }),
            CE_QUAKE => msg.quake(e),
            smoke!() => {
                msg.smoke(e);
                if protocol() > f.raven_111 {
                    msg.float(e.get(f.smoke_frame));
                }
            }
            explosion!() | flash!() => msg.coords(e.get(f.smoke_origin)),
            CE_RIDER_DEATH => msg.coords(e.get(f.rd_origin)),
            CE_TELEPORTERPUFFS => msg.coords(e.get(f.teleporter_origin)),
            CE_TELEPORTERBODY => {
                msg.motion(e, f.teleporter_origin, f.teleporter_velocity);
                msg.float(e.get(f.teleporter_skinnum));
            }
            CE_BONESHARD | CE_BONESHRAPNEL => msg.spinning_missile(e),
            CE_GRAVITYWELL => {
                msg.coords(e.get(f.rd_origin));
                msg.short(e.get(f.rd_color));
                msg.float(e.get(f.rd_lifetime));
            }
            CE_CHUNK => {
                msg.coords(e.get(f.chunk_origin));
                msg.byte(e.get(f.chunk_type) as c_int);
                msg.coords(e.get(f.chunk_src_vel));
                msg.byte(e.get(f.chunk_num_chunks) as c_int);
            }
            _ => return EffectStatus::BadSend,
        }
        EffectStatus::Ok
    }

    pub(super) fn fill(p: Params, e: Effect, kind: c_int) -> bool {
        let f = facts();
        match kind {
            CE_SNOW => {
                e.set(f.rain_min_org, p.vector(1));
                e.set(f.rain_max_org, p.vector(2));
                e.set(f.rain_flags, cvt_c(p.float(3)));
                e.set(f.rain_dir, p.vector(4));
                e.set(f.rain_count, cvt_c(p.float(5)));
                e.set(f.rain_next_time, 0.0);
            }
            CE_GRAVITYWELL => {
                e.set(f.rd_origin, p.vector(1));
                e.set(f.rd_color, cvt_c(p.float(2)));
                e.set(f.rd_lifetime, p.float(3));
            }
            CE_CHUNK => {
                e.set(f.chunk_origin, p.vector(1));
                e.set(f.chunk_type, byte_f(p.float(2)));
                e.set(f.chunk_src_vel, p.vector(3));
                e.set(f.chunk_num_chunks, byte_f(p.float(4)));
                init::expire_in(e, 12.0);
            }
            _ => return false,
        }
        true
    }

    pub(super) fn variant_fields(kind: c_int, visit: &mut impl FnMut(Saved)) -> bool {
        let f = facts();
        match kind {
            CE_SNOW => {
                floats(visit, f.rain_min_org);
                floats(visit, f.rain_max_org);
                visit(Saved::Int(f.rain_flags));
                floats(visit, f.rain_dir);
                visit(Saved::Int(f.rain_count));
            }
            CE_GRAVITYWELL => {
                floats(visit, f.rd_origin);
                visit(Saved::GravityColor(f.rd_color));
                visit(Saved::FloatLine(f.rd_lifetime));
            }
            CE_CHUNK => {
                floats(visit, f.chunk_origin);
                visit(Saved::Byte(f.chunk_type));
                floats(visit, f.chunk_src_vel);
                visit(Saved::Byte(f.chunk_num_chunks));
            }
            _ => return false,
        }
        true
    }

    // Old smoke records look for a line break immediately after frame length.
    // Otherwise consume one separator before scanning the frame.
    pub(super) fn load_smoke_frame(input: &mut save::Input, e: Effect) -> c_int {
        let mut c = input.get(); // read one char, see what it is
        if c == b'\n' as c_int || c == b'\r' as c_int {
            e.set(facts().smoke_frame, 0.0);
            while !input.eof() && (c == b'\n' as c_int || c == b'\r' as c_int) {
                c = input.get();
            }
            if !input.eof() {
                input.unget(c);
            }
            0
        } else {
            input.scan_frame(e)
        }
    }
}

#[inline(always)]
fn parm_offset(n: usize) -> usize {
    facts().ofs_parm[n] as usize
}

fn return_offset() -> usize {
    facts().ofs_return as usize
}

fn protocol() -> c_int {
    // SAFETY: the linked server owns this static, read on its own thread.
    unsafe { *facts().protocol }
}

fn js_protocol19() -> bool {
    let f = facts();
    // SAFETY: js_protocol19 points at the server's static qboolean (C int).
    let js = unsafe { *f.js_protocol19 };
    js != 0 && protocol() == f.raven_112
}

/// # Safety
/// Server-thread access to the live client array, active clients' edicts and
/// datagrams. sb is a writable engine sizebuf, disjoint from the effect table.
unsafe fn send_effect(sb: *mut SizeBufC, idx: c_int, e: Effect) -> EffectStatus {
    let f = facts();
    // SAFETY: ce_scale is the server cvar's live float value.
    let do_test = sb == f.reliable_datagram && unsafe { *f.ce_scale } > 0.0;
    let range = match logic::range(e) {
        Ok(range) => range,
        Err(status) => return status,
    };
    let Some((origin, mut test_distance)) = range.filter(|_| do_test) else {
        // SAFETY: direct delivery uses the caller's live sizebuf.
        return logic::encode(unsafe { Message::new(sb) }, idx, e);
    };
    // SAFETY: read the active scale from the same live cvar.
    test_distance *= unsafe { *f.ce_scale };
    test_distance *= test_distance;
    // SAFETY: maxclients describes the array at *clients on this server.
    let count = unsafe { *f.maxclients };
    for i in 0..count {
        // SAFETY: the loop bounds select an existing client. Reload the base
        // after any previous write and use the target's client_t offsets.
        let client = unsafe { (*f.clients).add(i as usize * f.client_size) };
        // SAFETY: active is an initialized int-sized qboolean.
        let active = unsafe { *client.add(f.client_active).cast::<c_int>() };
        if active == 0 {
            continue;
        }
        // SAFETY: only active clients have a live edict. Copy its origin, not
        // a reference that would survive a message callback.
        let at = unsafe {
            let edict = *client.add(f.client_edict).cast::<*mut u8>();
            *edict.add(f.edict_origin).cast::<Vec3>()
        };
        if logic::outside(at, origin, test_distance) {
            continue;
        }
        // SAFETY: datagram is the active client's embedded sizebuf; ce_max_size
        // points to a server cvar, read anew for each recipient.
        let (sb, limit) = unsafe {
            (client.add(f.client_datagram).cast::<SizeBufC>(), *f.ce_max_size)
        };
        // SAFETY: the embedded datagram is initialized for an active client.
        if limit > 0.0 && unsafe { (*sb).cursize } as c_float > limit {
            continue;
        }
        // SAFETY: delivery uses this client's writable datagram.
        let status = logic::encode(unsafe { Message::new(sb) }, idx, e);
        if !matches!(status, EffectStatus::Ok) {
            return status;
        }
    }
    EffectStatus::Ok
}

/// Send every live effect to a newly connected client.
///
/// # Safety
/// Called on the server thread with initialized effects and clients (including
/// active edicts) and a writable sizebuf that stays live through MSG writes.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Update(sb: *mut SizeBufC) -> EffectStatus {
    // SAFETY: serialized access to the server's live table per caller.
    let table = unsafe { Table::new() };
    for (idx, e) in table.iter() {
        if e.get(facts().kind) != 0 {
            // SAFETY: the client and buffer contract above covers each send.
            let status = unsafe { send_effect(sb, idx, e) };
            if !matches!(status, EffectStatus::Ok) {
                return status;
            }
        }
    }
    EffectStatus::Ok
}

/// # Safety
/// As for SvEffect_Update, with live QC argument and return slots for the
/// current PF_starteffect invocation.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Parse(sb: *mut SizeBufC) -> EffectStatus {
    let f = facts();
    // SAFETY: the caller supplies the current VM and serialized effects.
    let (p, table) = unsafe { (Params::new(), Table::new()) };
    let effect = byte_f(p.float(0));
    let Some((idx, e)) = init::start(table) else {
        return EffectStatus::Full;
    };
    if !init::fill(p, e, effect as c_int, || logic::fill(p, e, effect as c_int)) {
        return EffectStatus::BadParse;
    }
    // #1158: a bad type claims no slot and sets no return value.
    e.set(f.kind, effect as c_int);
    p.result(idx as c_float);
    // SAFETY: the same client and sizebuf obligations as SvEffect_Update.
    unsafe { send_effect(sb, idx, e) }
}

// The host owns the FILE, including on cancellation. The isolated replay
// needs the same diagnostic after the codec has returned to its C caller.
/// # Safety
/// For a formatted diagnostic, text points to 128 writable bytes. The returned
/// pointer is either null, a static string or valid only as long as text.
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
        MissingStyle => {
            // SAFETY: the caller provides 128 bytes and i matches %d.
            unsafe { q_snprintf(buf, 128, c"Truncated savefile: missing light style %d".as_ptr(), i) }
        }
        EarlyHeader => {
            let suffix = if i == 64 { c" (jsHexen2 layout)" } else { c"" };
            // SAFETY: two C ints and a static NUL-terminated suffix match
            // %d%d%s; q_snprintf is bounded by the caller's storage.
            unsafe {
                q_snprintf(buf, 128, c"Incompatible version-5 save: %d light styles, expected %d%s".as_ptr(),
                           i, facts().max_lightstyles, suffix.as_ptr())
            }
        }
        Malformed => {
            // SAFETY: the caller provides 128 bytes and i matches %d.
            unsafe { q_snprintf(buf, 128, c"SV_LoadEffects: truncated or malformed effect %d".as_ptr(), i) }
        }
    };
    buf
}

/// # Safety
/// fh is a writable FILE owned by the caller. The server thread serializes
/// access to the initialized effect table until the stream writes finish.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Save(fh: *mut CFile) -> FileResult {
    // SAFETY: the caller owns the writable stream and the live table.
    let (output, table) = unsafe { (save::Output::new(fh), Table::new()) };
    save::write(output, table, protocol() > facts().raven_111)
}

/// # Safety
/// s points at the successful, NUL-terminated %32767s scan.
unsafe fn is_effects_header(s: *const c_char) -> bool {
    for (i, &w) in b"Effects:\0".iter().enumerate() {
        // SAFETY: every previous match was non-NUL; stop at the first
        // mismatch or the matching terminator, even for short strings.
        if unsafe { *s.add(i) } as u8 != w {
            return false;
        }
    }
    true
}

/// # Safety
/// The server thread owns the live hunk and MAX_LIGHTSTYLES pointer array.
/// f_ is a readable FILE and str_ is disjoint writable storage for 32768 bytes.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_LoadLightstyles(f_: *mut CFile, str_: *mut c_char) -> FileResult {
    let f = facts();
    for i in 0..f.max_lightstyles {
        // SAFETY: the field width leaves room for the terminating NUL.
        if unsafe { fscanf(f_, c"%32767s\n".as_ptr(), str_) } != 1 {
            return FileStatus::MissingStyle.at(i);
        }
        // SAFETY: the scan succeeded, including termination.
        if unsafe { is_effects_header(str_) } {
            return FileStatus::EarlyHeader.at(i);
        }
        // SAFETY: both strings are terminated; no borrow crosses the hunk call.
        let style = unsafe { Hunk_Strdup(str_, c"lightstyles".as_ptr()) };
        // SAFETY: the loop bounds are the target's lightstyle array extent.
        unsafe { *f.lightstyles.add(i as usize) = style };
    }
    FileStatus::Ok.at(-1)
}

/// # Safety
/// fh is a readable FILE owned by the caller, positioned after light styles.
/// The server thread has exclusive use of the writable effect table.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Load(fh: *mut CFile) -> FileResult {
    // SAFETY: the caller provides a live stream and serialized table access.
    let (input, table) = unsafe { (save::Input::new(fh), Table::new()) };
    save::read(input, table)
}
