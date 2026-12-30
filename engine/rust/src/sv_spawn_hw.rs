// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the functions of engine/hexenworld/server/sv_init.c:
// SV_ModelIndex, SV_FlushSignon, SV_CreateBaseline, SV_GetLevelname,
// SV_SaveSpawnparms, SV_CalcPHS and SV_SpawnServer (#1136, Phase 7 of #294).
// sv_init.c keeps only the server's globals (sv, svs, localmodels,
// localinfo).  The C originals are frozen in
// engine/rust/sv_spawn_hw/tests/original.c, the source of the frozen
// signon and VM callback records.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// HexenWorld only: hwsv alone links the sv_spawn_hw feature.  Hexen II's map
// spawn is sv_main_spawn.rs.  Layouts, constants and globals come through
// engine/rust/sv_spawn_hw_target.c.
//
// The standalone harness records calls to subsystems it does not link.
// SV_Error is C-variadic and stays C.
//
// C SEMANTICS KEPT
//
//   * Every global the C re-reads (sv.num_edicts per baseline, host_client
//     across PR_ExecuteProgram, the cvars after Cvar_Set) is re-read.
//   * SV_FlushSignon indexes signon_buffer_size[num_signon_buffers-1] with
//     the same pointer arithmetic as the C.
//   * SV_CalcPHS counts only bits 0..num of each row, as the C loops do, and
//     never expands a row by a bit past leaf num, even when the row padding
//     is not the hunk's zeroes.
//
// THE FLOATS
//
//   * QuakeC floats the C converts to int (the baseline frame, skin and
//     drawflags; v.message in SV_GetLevelname; serverflags in
//     SV_SaveSpawnparms) go through `cvt_c`, the x86 cvttss2si result: NaN and
//     anything past the int range is INT_MIN.  scale and abslight are
//     multiplied in double, as the C's 100.0 and 255.0 literals make them,
//     and go through `cvt_c_f64`, cvttsd2si's, before the `& 255`.  The harness
//     feeds all of them NaN, both infinities, 3e9, -3e9 and 2^31.
//   * The test is the C source's in IEEE.  The engine compiles the C with
//     -O2 -ffast-math, under which GCC drops the unordered check from the
//     float truth test, so a NaN tests equal to zero.  The shipped C
//     therefore made no baseline for an edict past the player slots whose
//     v.modelindex is NaN; the IEEE reading, `!NaN` false, does, and sends
//     it in the signon.  That one test is the only difference:
//     the generator checks fast-math C against IEEE C and permits only
//     NaN fixtures whose first difference is that skipped baseline. This
//     port takes the IEEE reading, as sv_ents_hw's G1 to G4 and sv_send_hw do.
//   * Undefined in the C, and the port gives what GCC on x86 gives: the float
//     conversions above, svs.spawncount++ past INT_MAX and the edict count
//     and hunk size products overflowing (all wrap).
//
// DEPARTURE, UNDEFINED BEHAVIOUR ONLY
//
//   * A world model with MAX_MODELS or more submodels: the C reads
//     localmodels[] past its end and writes sv.model_precache[] and
//     sv.models[] past theirs.  The port aborts instead, as sv_main_spawn.rs
//     does for Hexen II.  No retail map comes near it.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};
use core::ptr;

use crate::c_cast::cvt_c;
use crate::msg_io::MSG_WriteAngle;
use crate::sizebuf::SizeBufC;
use crate::vm_callback::VmResult;

#[path = "sv_levelname.rs"]
mod levelname;

#[path = "sv_model_index.rs"]
mod model_index;

#[path = "sv_baseline.rs"]
mod baseline;
use crate::sv_appearance::{light_byte, percent_byte};

#[path = "sv_spawn_edicts.rs"]
mod edicts;
#[path = "sv_spawn_precache.rs"]
mod precache;

#[repr(C)]
struct SpawnBuffer {
    buf: *mut SizeBufC,
    data: *mut u8,
    size: c_int,
}

/// sv_spawn_hw_target.c's `sv_spawn_hw_facts_t`, field for field.
#[repr(C)]
struct TargetFacts {
    sv: *mut u8,
    sv_size: usize,
    state: *mut c_int,
    time: *mut c_double,
    current_skill: *mut c_int,
    num_edicts: *mut c_int,
    edicts: *mut *mut u8,
    world: *mut *mut u8,
    models: *mut *mut u8,
    model_precache: *mut *const c_char,
    sound_precache: *mut *const c_char,
    pvs: *mut *mut u8,
    phs: *mut *mut u8,
    dummy: *mut c_char,
    localmodels: *mut c_char,
    localmodel_size: usize,
    name: *mut c_char,
    startspot: *mut c_char,
    modelname: *mut c_char,
    info: *mut c_char,
    name_size: usize,
    startspot_size: usize,
    modelname_size: usize,
    info_size: usize,
    datagram: SpawnBuffer,
    reliable: SpawnBuffer,
    multicast: SpawnBuffer,
    master: SpawnBuffer,
    signon: SpawnBuffer,
    num_signon: *mut c_int,
    signon_sizes: *mut c_int,
    signon_buffers: *mut u8,
    signon_stride: usize,
    spawncount: *mut c_int,
    serverflags: *mut c_int,
    changelevel_issued: *mut c_int,
    clients: *mut u8,
    host_client: *mut *mut u8,
    client_size: usize,
    client_state: usize,
    client_edict: usize,
    client_old_frags: usize,
    client_spawn_parms: usize,
    edict_size: *const c_int,
    hunklevel: *const c_int,
    string_count: *const c_int,
    frametime: *mut c_double,
    realtime: *mut c_double,
    model_name: usize,
    model_submodels: usize,
    model_entities: usize,
    model_numleafs: usize,
    model_leafs: usize,
    leaf_size: usize,
    e_free: usize,
    es_origin: usize,
    es_angles: usize,
    es_modelindex: usize,
    es_frame: usize,
    es_colormap: usize,
    es_skin: usize,
    es_scale: usize,
    es_drawflags: usize,
    es_abslight: usize,
    v_origin: usize,
    v_angles: usize,
    v_frame: usize,
    v_skin: usize,
    v_model: usize,
    v_modelindex: usize,
    v_scale: usize,
    v_drawflags: usize,
    v_abslight: usize,
    v_solid: usize,
    v_movetype: usize,
    v_message: usize,
    v_netname: usize,
    g_self: *const *mut c_int,
    g_change_parms: *const *mut c_int,
    g_parm: *const *mut c_float,
    g_serverflags: *const *mut c_float,
    g_startspot: *const *mut c_int,
    g_mapname: *const *mut c_int,
    g_coop: *const *mut c_float,
    g_deathmatch: *const *mut c_float,
    g_randomclass: *const *mut c_float,
    g_damage_scale: *const *mut c_float,
    g_shy_respawn: *const *mut c_float,
    g_spartan_print: *const *mut c_float,
    g_melee_scale: *const *mut c_float,
    g_mana_scale: *const *mut c_float,
    g_tome_mode: *const *mut c_float,
    g_tome_respawn: *const *mut c_float,
    g_w2_respawn: *const *mut c_float,
    g_alt_respawn: *const *mut c_float,
    g_fixed_level: *const *mut c_float,
    g_auto_items: *const *mut c_float,
    g_dm_mode: *const *mut c_float,
    g_easy_fourth: *const *mut c_float,
    g_pattern_runner: *const *mut c_float,
    g_max_players: *const *mut c_float,
    coop_integer: *const c_int,
    skill_integer: *const c_int,
    temp_edicts: *const c_int,
    coop: *const c_float,
    deathmatch: *const c_float,
    randomclass: *const c_float,
    damage_scale: *const c_float,
    shy_respawn: *const c_float,
    spartan_print: *const c_float,
    melee_scale: *const c_float,
    mana_scale: *const c_float,
    tome_mode: *const c_float,
    tome_respawn: *const c_float,
    w2_respawn: *const c_float,
    alt_respawn: *const c_float,
    fixed_level: *const c_float,
    auto_items: *const c_float,
    dm_mode: *const c_float,
    easy_fourth: *const c_float,
    pattern_runner: *const c_float,
    maxclients: *const c_float,
    max_models: c_int,
    max_signon: c_int,
    max_clients: c_int,
    spawn_parms: c_int,
    max_leafs: c_int,
    max_edicts: c_int,
    connected: c_int,
    spawned: c_int,
    dead: c_int,
    loading: c_int,
    active: c_int,
    spawnbaseline: c_int,
    normal: c_int,
    developer: c_int,
    frame_time: c_double,
}

#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_Set, Cvar_SetValue};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_Set(name: *const c_char, value: *const c_char);
    fn Cvar_SetValue(name: *const c_char, value: c_float);
}
#[cfg(feature = "info_str")]
use crate::info_str::Info_SetValueForKey;
#[cfg(not(feature = "info_str"))]
extern "C" {
    fn Info_SetValueForKey(s: *mut c_char, key: *const c_char, value: *const c_char, maxsize: usize);
}
#[cfg(feature = "sv_user_hw")]
use crate::pmove::SV_SetMoveVars;
#[cfg(not(feature = "sv_user_hw"))]
extern "C" {
    fn SV_SetMoveVars();
}
use crate::sizebuf::SZ_Init;
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}
#[cfg(feature = "sv_ents_hw")]
use crate::sv_ents_hw::SV_ResolveAlphaField;
#[cfg(not(feature = "sv_ents_hw"))]
extern "C" {
    fn SV_ResolveAlphaField();
}
#[cfg(feature = "sv_send_hw")]
use crate::sv_send_hw::SV_FindModelNumbers;
#[cfg(not(feature = "sv_send_hw"))]
extern "C" {
    fn SV_FindModelNumbers();
}
#[cfg(feature = "world_link")]
use crate::world_link::SV_ClearWorld;
#[cfg(not(feature = "world_link"))]
extern "C" {
    fn SV_ClearWorld();
}
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::{Hunk_AllocName, Hunk_FreeToLowMark};
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void;
    fn Hunk_FreeToLowMark(mark: c_int);
}

crate::vm_import!(all(feature = "sv_phys_move", feature = "world_trace_hw"), sv_phys_move::physics_frame_hw,
    SV_Physics, Phys_TryPhysicsHw, ());
crate::vm_import!(all(feature = "sv_phys_move", feature = "world_trace_hw"), sv_phys_move::prog_start_frame,
    SV_ProgStartFrame, Phys_TryProgStartFrame, ());

extern "C" {
    static SvSpawnHw_TargetFacts: TargetFacts;
    #[cfg(not(feature = "vm_callbacks"))]
    fn SV_Error(fmt: *const c_char, ...) -> !;
    #[cfg(feature = "vm_callbacks")]
    fn VM_RecordHostError(fmt: *const c_char, ...);
    // The checked C providers return null after recording a fatal error.
    #[cfg(feature = "vm_callbacks")]
    fn SvSpawnHw_TryBaselineEdict(n: c_int) -> *mut u8;
    #[cfg(feature = "vm_callbacks")]
    fn SvSpawnHw_TryWorld(name: *const c_char) -> *mut u8;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn PR_GetString(num: c_int) -> *const c_char;
    fn Host_GetString(idx: c_int) -> *const c_char;
    fn PR_SetEngineString(s: *const c_char) -> c_int;
    fn PR_LoadProgs();
    fn Host_LoadHWStrings() -> c_int;
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn Mod_ClearAll();
    fn Mod_ForName(name: *const c_char, crash: c_int) -> *mut u8;
    fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
    #[cfg(feature = "vm_callbacks")]
    fn ED_TryLoadFromFile(data: *const c_char) -> c_int;
    #[cfg(not(feature = "vm_callbacks"))]
    fn ED_LoadFromFile(data: *const c_char);
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn memset(s: *mut c_void, c: c_int, n: usize) -> *mut c_void;
}

#[inline(always)]
fn facts() -> &'static TargetFacts {
    // SAFETY: the linked C target provides an immutable, layout-matched
    // descriptor. Only the storage behind its raw pointers can change.
    unsafe { &*ptr::addr_of!(SvSpawnHw_TargetFacts) }
}

#[inline(always)]
fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.wrapping_add(offset).cast::<T>()
}

macro_rules! spawn_error {
    ($($args:expr),+) => {{
        // SAFETY: the call sites supply static formats and matching C arguments.
        #[cfg(not(feature = "vm_callbacks"))]
        unsafe { SV_Error($($args),+); }
        #[cfg(feature = "vm_callbacks")]
        {
            // SAFETY: the recording callback takes the same variadic arguments.
            unsafe { VM_RecordHostError($($args),+); }
            return Err(crate::vm_callback::Cancelled);
        }
    }};
}

crate::vm_export!(SV_ModelIndex, SV_TryModelIndex, model_index(name: *const c_char) -> c_int);
/// # Safety
/// On the server thread, `name` must be null or a C string and the
/// current map's precache must contain only live strings up to its sentinel.
pub(crate) unsafe fn model_index(name: *const c_char) -> VmResult<c_int> {
    let f = facts();
    // SAFETY: the target gives the actual slot count and the caller owns the list.
    if let Some(index) = unsafe { model_index::lookup(name, f.model_precache, f.max_models) } {
        return Ok(index);
    }
    spawn_error!(c"%s: model %s not precached".as_ptr(), c"SV_ModelIndex".as_ptr(), name);
}

crate::vm_export!(SV_FlushSignon, SV_TryFlushSignon, flush_signon());
/// # Safety
/// Signon must be initialized, with a live current buffer and a one-based
/// count within the target's backing arrays, owned by the server thread.
unsafe fn flush_signon() -> VmResult<()> {
    let f = facts();
    let signon = f.signon.buf;
    // SAFETY: signon is the current initialized sizebuf.
    let (used, capacity) = unsafe { ((*signon).cursize, (*signon).maxsize) };
    if used < capacity - 100 {
        return Ok(());
    }
    // SAFETY: the count is live and is not changed by the size check.
    let num = unsafe { *f.num_signon };
    if num == f.max_signon - 1 {
        spawn_error!(c"sv.num_signon_buffers == MAX_SIGNON_BUFFERS-1".as_ptr());
    }
    // SAFETY: the one-based count identifies the old slot; the check above
    // leaves room for the next buffer. No callbacks during the switch.
    unsafe {
        *f.signon_sizes.offset(num as isize - 1) = used;
        (*signon).data = f.signon_buffers.wrapping_offset(num as isize * f.signon_stride as isize);
        *f.num_signon = num + 1;
        (*signon).cursize = 0;
    }
    Ok(())
}

/// # Safety
/// The server thread owns initialized edicts, VM strings, model precache
/// and signon buffers. Live edicts must match the target field offsets and
/// remain allocated through lookup and serialization.
unsafe fn create_baseline() -> VmResult<()> {
    let f = facts();
    let msg = f.signon.buf;
    let mut entnum: c_int = 0;
    // SAFETY: re-read the live count after every callback.
    while entnum < unsafe { *f.num_edicts } {
        // SAFETY: the loop bounds entnum; the checked provider signals failure by null.
        #[cfg(feature = "vm_callbacks")]
        let e = unsafe { SvSpawnHw_TryBaselineEdict(entnum) };
        #[cfg(feature = "vm_callbacks")]
        if e.is_null() {
            return Err(crate::vm_callback::Cancelled);
        }
        // SAFETY: the live count bounds this legacy lookup.
        #[cfg(not(feature = "vm_callbacks"))]
        let e = unsafe { EDICT_NUM(entnum) };
        let number = entnum;
        entnum += 1;
        // SAFETY: e is a valid edict; the target offsets select aligned fields.
        if unsafe { *at::<c_int>(e, f.e_free) } != 0 {
            continue;
        }
        // create baselines for all player slots, and any other edict that
        // has a visible model
        // SAFETY: only non-free non-player entities need a VM model index.
        if number > f.max_clients && unsafe { *at::<f32>(e, f.v_modelindex) } == 0.0 {
            continue;
        }
        // SAFETY: these VM and baseline fields belong to the same live edict.
        // The target pairs each source vector with a distinct three-float field.
        unsafe {
            for (src, dst) in [(f.v_origin, f.es_origin), (f.v_angles, f.es_angles)] {
                *at::<[f32; 3]>(e, dst) = *at::<[f32; 3]>(e, src);
            }
            let frame = *at::<f32>(e, f.v_frame);
            *at::<c_int>(e, f.es_frame) = cvt_c(frame);
            *at::<c_int>(e, f.es_skin) = cvt_c(*at(e, f.v_skin));
        }
        let name = if number > 0 && number <= f.max_clients {
            // SAFETY: es_colormap is the writable integer field in e's baseline.
            unsafe { *at::<c_int>(e, f.es_colormap) = number; }
            c"models/paladin.mdl".as_ptr()
        } else {
            // SAFETY: v_model is a VM string handle. Publish colormap before lookup.
            unsafe {
                *at::<c_int>(e, f.es_colormap) = 0;
                PR_GetString(*at::<c_int>(e, f.v_model))
            }
        };
        // SAFETY: the model name is static or owned by the active VM.
        let index = unsafe { model_index(name) }?;
        // SAFETY: e is stable through lookup; read appearance only after it returns.
        unsafe {
            *at::<c_int>(e, f.es_modelindex) = index;
            *at::<c_int>(e, f.es_scale) = percent_byte(*at(e, f.v_scale)) as c_int;
            *at::<c_int>(e, f.es_drawflags) = cvt_c(*at(e, f.v_drawflags));
            *at::<c_int>(e, f.es_abslight) = light_byte(*at(e, f.v_abslight)) as c_int;
        }
        // baseline.alpha stays 0: see the note in the C original.

        // SAFETY: signon is initialized. A failed flush stops before any bytes are sent.
        unsafe { flush_signon()?; }

        // SAFETY: the flush left room for a baseline. Re-read fields and pass
        // raw vector pointers so no edict borrow spans a message callback.
        unsafe {
            baseline::write(
                msg, f.spawnbaseline, number, *at(e, f.es_modelindex),
                [f.es_frame, f.es_colormap, f.es_skin, f.es_scale, f.es_drawflags, f.es_abslight]
                    .map(|offset| *at::<c_int>(e, offset)),
                at(e, f.es_origin), at(e, f.es_angles), |a| MSG_WriteAngle(msg, a),
            );
        }
    }
    Ok(())
}

/// # Safety
/// Call on the server thread with a live world edict and initialized VM
/// and host strings. The returned string is borrowed from those tables.
#[no_mangle]
pub unsafe extern "C" fn SV_GetLevelname() -> *const c_char {
    let f = facts();
    // SAFETY: the edict array begins with the world and v_message is a float.
    let world = unsafe { *f.edicts };
    // SAFETY: the target offsets refer to that world. String resolution
    // consults the current tables and reads netname only on fallback.
    unsafe {
        levelname::resolve(
            *at::<f32>(world, f.v_message),
            || *f.string_count,
            || *at::<c_int>(world, f.v_netname),
        )
    }
}

crate::vm_export!(SV_SaveSpawnparms, SV_TrySaveSpawnparms, save_spawnparms());
/// # Safety
/// The server thread owns the server and clients. When active, VM globals
/// and edicts must be live. SetChangeParms may redirect host_client but it
/// must leave the cursor and subsequent iterations within the client array.
unsafe fn save_spawnparms() -> crate::vm_callback::VmResult<()> {
    let f = facts();
    // SAFETY: state is readable even before the first map.
    if unsafe { *f.state } == 0 {
        return Ok(()); // no progs loaded yet
    }
    // SAFETY: progs are loaded and the persistent server fields are writable.
    unsafe {
        *f.serverflags = cvt_c(**f.g_serverflags);
        *f.host_client = f.clients;
    }
    let mut i = 0;
    while i < f.max_clients {
        // SAFETY: the cursor starts in the client array and the previous
        // callback left it valid for this iteration.
        let client = unsafe { *f.host_client };
        // SAFETY: client_state is an initialized integer at the target offset.
        if unsafe { *at::<c_int>(client, f.client_state) } == f.spawned {
            // SAFETY: spawned clients have a live edict. The VM uses a byte
            // offset from the edict base, not an entity number.
            unsafe {
                *at::<c_int>(client, f.client_state) = f.connected;
                let edict = *at::<*mut u8>(client, f.client_edict);
                **f.g_self = (edict as isize).wrapping_sub(*f.edicts as isize) as c_int;
                crate::vm_callback::execute(**f.g_change_parms, c"SetChangeParms".as_ptr())?;
            }
            // SAFETY: SetChangeParms may move host_client. Both parameter
            // arrays have the target's spawn_parms floats after it returns.
            unsafe {
                let client = *f.host_client;
                let parms = at::<f32>(client, f.client_spawn_parms);
                for j in 0..f.spawn_parms as usize {
                    *parms.add(j) = *(*f.g_parm).add(j);
                }
            }
        }
        i += 1;
        // SAFETY: advance the live cursor, leaving it one past the last slot.
        unsafe { *f.host_client = (*f.host_client).wrapping_add(f.client_size); }
    }
    Ok(())
}

#[forbid(unsafe_code)]
mod visibility {
    // Count only bits 0..num, never the hunk padding.
    fn row_bits(row: &[u8], num: usize) -> u32 {
        let mut bytes = row.iter();
        let mut n: u32 = bytes.by_ref().take(num >> 3).map(|b| b.count_ones()).sum();
        if num & 7 != 0 {
            if let Some(&last) = bytes.next() {
                n += (last & ((1u8 << (num & 7)) - 1)).count_ones();
            }
        }
        n
    }

    pub(super) fn finish_row(row: &mut [u8], n: usize, i: usize, vcount: &mut u32) {
        if n & 7 != 0 {
            // mod_novis is all ones: no bits past leaf num.
            if let Some(last) = row.last_mut() {
                *last &= (1u8 << (n & 7)) - 1;
            }
        }
        if i != 0 {
            *vcount = vcount.wrapping_add(row_bits(row, n));
        }
    }

    pub(super) fn expand(pvs: &[u8], phs: &mut [u8], rowbytes: usize, n: usize) -> u32 {
        let mut count: u32 = 0;
        let rows = pvs.chunks_exact(rowbytes);
        for (i, (scan, dest)) in rows.clone().zip(phs.chunks_exact_mut(rowbytes)).enumerate() {
            dest.copy_from_slice(scan);
            if i == 0 {
                continue; // solid leaf zero is already all-visible
            }
            for (j, &bitbyte) in scan.iter().enumerate() {
                if bitbyte == 0 {
                    continue;
                }
                for k in 0..8 {
                    if bitbyte & (1 << k) == 0 {
                        continue;
                    }
                    // Bit zero represents leaf one. Padding has no matching row.
                    let idx = (j << 3) + k + 1;
                    if let Some(src) = rows.clone().nth(idx) {
                        for (d, s) in dest.iter_mut().zip(src) {
                            *d |= *s;
                        }
                    }
                }
            }
            count = count.wrapping_add(row_bits(dest, n));
        }
        count
    }
}

/// # Safety
/// The server thread owns the map hunk and a loaded brush model. For a
/// valid count its leaf array includes solid leaf zero; Mod_LeafPVS must
/// return the packed visibility bytes for each leaf through the next call.
unsafe fn calc_phs() -> VmResult<()> {
    let f = facts();
    // SAFETY: static format without arguments; read the world after printing.
    unsafe { CON_Printf(f.normal as c_uint, c"Building PHS...\n".as_ptr()); }

    // SAFETY: the loaded model has the target's integer leaf count.
    let num = unsafe { *at::<c_int>(*f.world, f.model_numleafs) };
    if num < 1 || num > f.max_leafs {
        spawn_error!(c"%s: invalid visible leaf count %d".as_ptr(), c"SV_CalcPHS".as_ptr(), num);
    }
    // #1131: rows are indexed by actual BSP leaf, 0..num, so the last
    // visible leaf has a row of its own.  Bits start with leaf 1; solid
    // leaf 0 has no bit, and its row (mod_novis) sees every leaf.
    let n = num as usize;
    let rowwords = (n + 31) >> 5;
    let rowbytes = rowwords * 4;
    let size = (rowbytes as c_int) * (num + 1);

    // SAFETY: the target's leaf limit bounds size. The hunk returns initialized
    // storage for all padded rows, or fails without returning.
    let pvs = unsafe { Hunk_AllocName(size, c"pvs".as_ptr()).cast::<u8>() };
    // SAFETY: publish the table before invoking the first leaf callback.
    unsafe { *f.pvs = pvs; }
    let used = (n + 7) >> 3;
    let mut vcount: u32 = 0;
    for i in 0..=n {
        // SAFETY: the loaded leaf array spans 0..=n. Re-read the world
        // before each callback and copy its transient result immediately.
        let scan = unsafe {
            let world = *f.world;
            let leaf = (*at::<*mut u8>(world, f.model_leafs)).wrapping_add(i * f.leaf_size);
            let scan = pvs.add(i * rowbytes);
            ptr::copy_nonoverlapping(Mod_LeafPVS(leaf, world), scan, used);
            core::slice::from_raw_parts_mut(scan, used)
        };
        visibility::finish_row(scan, n, i, &mut vcount);
    }

    // SAFETY: this allocation has the same bounded size and is disjoint
    // from pvs. No callbacks occur while the hunk slices are borrowed.
    let count = unsafe {
        let phs = Hunk_AllocName(size, c"phs".as_ptr()).cast::<u8>();
        *f.phs = phs;
        visibility::expand(
            core::slice::from_raw_parts(pvs, size as usize),
            core::slice::from_raw_parts_mut(phs, size as usize),
            rowbytes,
            n,
        )
    };

    // SAFETY: the format takes two unsigned averages and a signed count.
    unsafe {
        CON_Printf(
            f.normal as c_uint,
            c"Average leafs visible / hearable / total: %u / %u / %i\n".as_ptr(),
            vcount / num as u32,
            count / num as u32,
            num,
        );
    }
    Ok(())
}

// Harness doors to the two functions sv_init.c had static.
crate::vm_export!(SvSpawnHw_CalcPHS, SvSpawnHw_TryCalcPHS, calc_phs());
crate::vm_export!(SvSpawnHw_CreateBaseline, SvSpawnHw_TryCreateBaseline, create_baseline());

/// The layout check the harness makes against sv_spawn_hw_target.c.
#[no_mangle]
pub extern "C" fn SvSpawnHw_RustFactsSize() -> usize {
    core::mem::size_of::<TargetFacts>()
}

/// # Safety
/// The descriptor must identify a writable sizebuf and `size` bytes of
/// distinct backing storage owned by this server.
unsafe fn init_buffer(b: &SpawnBuffer) {
    // SAFETY: the descriptor pairs the native buffer with its own array.
    unsafe { SZ_Init(b.buf, b.data, b.size); }
}

/// # Safety
/// The VM global must be bound to a writable float and the cvar readable.
unsafe fn set_global(global: *const *mut c_float, value: *const c_float) {
    // SAFETY: caller checks optional bindings before copying the cvar.
    unsafe { **global = *value; }
}

crate::vm_export!(SV_SpawnServer, SV_TrySpawnServer, spawn_server(server: *const c_char, startspot: *const c_char));
/// Change the server to a new map, taking all connected clients along with
/// it.  Only SV_Map_f calls it.
///
/// # Safety
/// Run on the server thread with initialized persistent state, hunk mark,
/// clients and engine callbacks. `server` and non-null `startspot` must be
/// C strings that remain readable through the hunk reset and last copy.
/// Successful loaders must establish the target's VM, model and edict layouts.
pub(crate) unsafe fn spawn_server(server: *const c_char, startspot: *const c_char) -> crate::vm_callback::VmResult<()> {
    let f = facts();
    let this = c"SV_SpawnServer".as_ptr();
    // SAFETY: both strings match the diagnostic format.
    unsafe { CON_Printf(f.developer as c_uint, c"%s: %s\n".as_ptr(), this, server); }

    // SAFETY: save the active VM's client data before discarding the old map.
    unsafe { save_spawnparms()?; }

    // SAFETY: the persistent spawn count and state are server-owned.
    unsafe {
        *f.spawncount = (*f.spawncount).wrapping_add(1);
        *f.state = f.dead;
    }

    // SAFETY: the old map is dead. No references to models or hunk storage
    // survive the reset. The target supplies the full per-level structure size.
    unsafe {
        Mod_ClearAll();
        Hunk_FreeToLowMark(*f.hunklevel);
        memset(f.sv.cast(), 0, f.sv_size);
    }

    // SAFETY: each descriptor pairs a cleared sizebuf with its own backing
    // array. The first signon buffer is active, as counted from one.
    unsafe {
        init_buffer(&f.datagram);
        (*f.datagram.buf).allowoverflow = 1;
        init_buffer(&f.reliable);
        init_buffer(&f.multicast);
        init_buffer(&f.master);
        init_buffer(&f.signon);
        *f.num_signon = 1;
    }

    // SAFETY: the name is still live and the target supplies the array bound.
    unsafe { q_strlcpy(f.name, server, f.name_size); }
    if !startspot.is_null() {
        // SAFETY: non-null startspot is a C string with a separate destination.
        unsafe { q_strlcpy(f.startspot, startspot, f.startspot_size); }
    }

    // SAFETY: the reset server can load progs. Resolve alpha only after
    // the loader has populated the field table and determined edict size.
    unsafe {
        PR_LoadProgs();
        SV_ResolveAlphaField();
    }
    // HexenWorld's own string table, never data1's or portals' (#214).
    // SAFETY: the host string loader runs with initialized filesystem state.
    if unsafe { Host_LoadHWStrings() } == 0 {
        spawn_error!(c"%s: no HexenWorld string table".as_ptr(), this);
    }

    // SAFETY: the loaded VM supplies edict size, and the hunk returns
    // initialized storage for the target's edict array.
    unsafe {
        *f.edicts = Hunk_AllocName(f.max_edicts.wrapping_mul(*f.edict_size), c"edicts".as_ptr()).cast();
    }

    // SAFETY: the reserved client slots are within that array. Client offsets
    // and stride come from the same target as the fixed slot count.
    unsafe {
        edicts::reserve_clients(
            f.num_edicts,
            *f.temp_edicts,
            || f.max_clients,
            |i, ent| {
                let cl = f.clients.add(i as usize * f.client_size);
                *at::<*mut u8>(cl, f.client_edict) = ent;
                *at::<c_int>(cl, f.client_old_frags) = 0;
            },
        );
    }

    // SAFETY: the map fields are writable; server is still a C string
    // and both destinations use their target capacities.
    unsafe {
        *f.time = 1.0;
        q_strlcpy(f.name, server, f.name_size);
        q_snprintf(f.modelname, f.modelname_size, c"maps/%s.bsp".as_ptr(), server);
    }
    // SAFETY: q_snprintf terminated the map path; null reports cancellation.
    #[cfg(feature = "vm_callbacks")]
    let world = unsafe { SvSpawnHw_TryWorld(f.modelname) };
    #[cfg(feature = "vm_callbacks")]
    if world.is_null() {
        return Err(crate::vm_callback::Cancelled);
    }
    // SAFETY: the legacy loader takes the same path and fails fatally.
    #[cfg(not(feature = "vm_callbacks"))]
    let world = unsafe { Mod_ForName(f.modelname, 1) };
    // SAFETY: both successful paths return a loaded world with a leaf array.
    unsafe {
        *f.world = world;
        calc_phs()?;
    }

    // SAFETY: the new world and visibility tables are published.
    unsafe { SV_ClearWorld(); }

    // SAFETY: both precaches have a dummy slot and the model arrays have
    // max_models slots. Inline names have stable target-sized storage; the
    // count closure consults the current world after each model load.
    unsafe {
        precache::seed(f.sound_precache, f.model_precache, f.dummy, f.modelname);
        *f.models.add(1) = *f.world;
        precache::load_inline(
            f.model_precache, f.models, f.max_models as usize,
            |i| f.localmodels.add(i * f.localmodel_size),
            || *at::<c_int>(*f.world, f.model_submodels),
        );
    }

    // SAFETY: slot zero is reserved; allow precaching before looking it up.
    let ent = unsafe {
        *f.state = f.loading;
        EDICT_NUM(0)
    };
    // SAFETY: the target offsets address writable fields of the world edict.
    // Use the model's own persistent name, not the server's path buffer.
    unsafe {
        edicts::init_world(
            at(ent, f.e_free),
            at(ent, f.v_model),
            at(ent, f.v_modelindex),
            at(ent, f.v_solid),
            at(ent, f.v_movetype),
            (*f.world).add(f.model_name).cast(),
        );
    }

    // SAFETY: coop is registered and both setter arguments are static strings.
    if unsafe { *f.coop_integer } != 0 {
        // SAFETY: cvars are live; re-read their values after the callback.
        unsafe { Cvar_Set(c"deathmatch".as_ptr(), c"0".as_ptr()); }
    }

    // SAFETY: PR_LoadProgs bound the required floats. Only v0.12 and later
    // bind spartanPrint and maxPlayers; test those slots before writing.
    unsafe {
        set_global(f.g_coop, f.coop);
        set_global(f.g_deathmatch, f.deathmatch);
        set_global(f.g_randomclass, f.randomclass);
        set_global(f.g_damage_scale, f.damage_scale);
        set_global(f.g_shy_respawn, f.shy_respawn);
        if !(*f.g_spartan_print).is_null() {
            set_global(f.g_spartan_print, f.spartan_print);
        }
        set_global(f.g_melee_scale, f.melee_scale);
        set_global(f.g_mana_scale, f.mana_scale);
        set_global(f.g_tome_mode, f.tome_mode);
        set_global(f.g_tome_respawn, f.tome_respawn);
        set_global(f.g_w2_respawn, f.w2_respawn);
        set_global(f.g_alt_respawn, f.alt_respawn);
        set_global(f.g_fixed_level, f.fixed_level);
        set_global(f.g_auto_items, f.auto_items);
        set_global(f.g_dm_mode, f.dm_mode);
        set_global(f.g_easy_fourth, f.easy_fourth);
        set_global(f.g_pattern_runner, f.pattern_runner);
        if !(*f.g_max_players).is_null() {
            set_global(f.g_max_players, f.maxclients);
        }
    }

    // SAFETY: startspot is terminated (empty after reset if absent), and
    // the skill cvar and its latch are live throughout the setter.
    unsafe {
        **f.g_startspot = PR_SetEngineString(f.startspot);
        *f.current_skill = (*f.skill_integer).clamp(0, 3);
        Cvar_SetValue(c"skill".as_ptr(), *f.current_skill as c_float);
    }

    // SAFETY: the server name survives the map and these globals are bound.
    unsafe {
        **f.g_mapname = PR_SetEngineString(f.name);
        **f.g_serverflags = *f.serverflags as c_float;
    }

    // SAFETY: QC globals are ready. Do not hold any VM or map borrow
    // through StartFrame, or proceed if it fails.
    unsafe { prog_start_frame()?; }

    // SAFETY: the current brush model owns its entity text through parsing.
    unsafe {
        crate::vm_call!(ED_LoadFromFile, ED_TryLoadFromFile, *at::<*const c_char>(*f.world, f.model_entities))?;
    }

    // SAFETY: entity loading finished populating the model precache.
    unsafe { SV_FindModelNumbers(); }

    // SAFETY: the engine owns these clocks through both physics callbacks.
    unsafe {
        edicts::activate_and_settle(
            f.state,
            f.active,
            f.frametime,
            f.frame_time,
            Some(f.realtime),
            || physics_frame_hw(),
        )?;
    }

    // SAFETY: settled edicts, movement cvars and signon storage are live.
    unsafe {
        SV_SetMoveVars();
        create_baseline()?;
    }
    // SAFETY: the successful flush path left a valid one-based buffer count.
    unsafe { *f.signon_sizes.offset(*f.num_signon as isize - 1) = (*f.signon.buf).cursize; }

    // SAFETY: the server info array has the given capacity; map name and
    // diagnostic are terminated. Reset the flag only after both calls return.
    unsafe {
        Info_SetValueForKey(f.info, c"map".as_ptr(), f.name, f.info_size);
        CON_Printf(f.developer as c_uint, c"Server spawned.\n".as_ptr());
        *f.changelevel_issued = 0;
    }

    Ok(())
}
