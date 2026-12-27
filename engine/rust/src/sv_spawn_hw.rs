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
    solid_bsp: c_int,
    movetype_push: c_int,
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
unsafe fn facts() -> &'static TargetFacts {
    &*ptr::addr_of!(SvSpawnHw_TargetFacts)
}

#[inline(always)]
unsafe fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.add(offset).cast::<T>()
}

macro_rules! spawn_error {
    ($($args:expr),+) => {{
        #[cfg(not(feature = "vm_callbacks"))]
        SV_Error($($args),+);
        #[cfg(feature = "vm_callbacks")]
        {
            VM_RecordHostError($($args),+);
            return Err(crate::vm_callback::Cancelled);
        }
    }};
}

crate::vm_export!(SV_ModelIndex, SV_TryModelIndex, model_index(name: *const c_char) -> c_int);
pub(crate) unsafe fn model_index(name: *const c_char) -> VmResult<c_int> {
    if let Some(index) = model_index::lookup(name, facts().model_precache, facts().max_models) {
        return Ok(index);
    }
    spawn_error!(c"%s: model %s not precached".as_ptr(), c"SV_ModelIndex".as_ptr(), name);
}

crate::vm_export!(SV_FlushSignon, SV_TryFlushSignon, flush_signon());
unsafe fn flush_signon() -> VmResult<()> {
    let f = facts();
    let signon = f.signon.buf;
    if (*signon).cursize < (*signon).maxsize - 100 {
        return Ok(());
    }
    let num = *f.num_signon;
    if num == f.max_signon - 1 {
        spawn_error!(c"sv.num_signon_buffers == MAX_SIGNON_BUFFERS-1".as_ptr());
    }
    *f.signon_sizes.offset(num as isize - 1) = (*signon).cursize;
    (*signon).data = f.signon_buffers.wrapping_offset(num as isize * f.signon_stride as isize);
    *f.num_signon = num + 1;
    (*signon).cursize = 0;
    Ok(())
}

unsafe fn create_baseline() -> VmResult<()> {
    let f = facts();
    let msg = f.signon.buf;
    let mut entnum: c_int = 0;
    while entnum < *f.num_edicts {
        #[cfg(feature = "vm_callbacks")]
        let e = SvSpawnHw_TryBaselineEdict(entnum);
        #[cfg(feature = "vm_callbacks")]
        if e.is_null() {
            return Err(crate::vm_callback::Cancelled);
        }
        #[cfg(not(feature = "vm_callbacks"))]
        let e = EDICT_NUM(entnum);
        let number = entnum;
        entnum += 1;
        if *at::<c_int>(e, f.e_free) != 0 {
            continue;
        }
        // create baselines for all player slots, and any other edict that
        // has a visible model
        if number > f.max_clients && *at::<f32>(e, f.v_modelindex) == 0.0 {
            continue;
        }
        for (src, dst) in [(f.v_origin, f.es_origin), (f.v_angles, f.es_angles)] {
            *at::<[f32; 3]>(e, dst) = *at::<[f32; 3]>(e, src);
        }
        let frame = *at::<f32>(e, f.v_frame);
        *at::<c_int>(e, f.es_frame) = cvt_c(frame);
        *at::<c_int>(e, f.es_skin) = cvt_c(*at(e, f.v_skin));
        if number > 0 && number <= f.max_clients {
            *at::<c_int>(e, f.es_colormap) = number;
            *at::<c_int>(e, f.es_modelindex) = model_index(c"models/paladin.mdl".as_ptr())?;
        } else {
            *at::<c_int>(e, f.es_colormap) = 0;
            *at::<c_int>(e, f.es_modelindex) = model_index(PR_GetString(*at::<c_int>(e, f.v_model)))?;
        }
        *at::<c_int>(e, f.es_scale) = percent_byte(*at(e, f.v_scale)) as c_int;
        *at::<c_int>(e, f.es_drawflags) = cvt_c(*at(e, f.v_drawflags));
        *at::<c_int>(e, f.es_abslight) = light_byte(*at(e, f.v_abslight)) as c_int;
        // baseline.alpha stays 0: see the note in the C original.

        flush_signon()?;

        baseline::write(
            msg, f.spawnbaseline, number, *at(e, f.es_modelindex),
            [f.es_frame, f.es_colormap, f.es_skin, f.es_scale, f.es_drawflags, f.es_abslight]
                .map(|offset| *at::<c_int>(e, offset)),
            at(e, f.es_origin), at(e, f.es_angles), |a| MSG_WriteAngle(msg, a),
        );
    }
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn SV_GetLevelname() -> *const c_char {
    let f = facts();
    let world = *f.edicts;
    levelname::resolve(
        *world.add(f.v_message).cast::<f32>(),
        || *f.string_count,
        || *world.add(f.v_netname).cast::<c_int>(),
    )
}

crate::vm_export!(SV_SaveSpawnparms, SV_TrySaveSpawnparms, save_spawnparms());
unsafe fn save_spawnparms() -> crate::vm_callback::VmResult<()> {
    let f = facts();
    if *f.state == 0 {
        return Ok(()); // no progs loaded yet
    }
    *f.serverflags = cvt_c(**f.g_serverflags);
    // host_client is the loop variable, as in the C: SetChangeParms may move it.
    *f.host_client = f.clients;
    let mut i = 0;
    while i < f.max_clients {
        let client = *f.host_client;
        if *at::<c_int>(client, f.client_state) == f.spawned {
            *at::<c_int>(client, f.client_state) = f.connected;
            let edict = *at::<*mut u8>(client, f.client_edict);
            **f.g_self = (edict as isize).wrapping_sub(*f.edicts as isize) as c_int;
            crate::vm_callback::execute(**f.g_change_parms, c"SetChangeParms".as_ptr())?;
            let client = *f.host_client;
            let parms = at::<f32>(client, f.client_spawn_parms);
            for j in 0..f.spawn_parms as usize {
                *parms.add(j) = *(*f.g_parm).add(j);
            }
        }
        i += 1;
        *f.host_client = (*f.host_client).wrapping_add(f.client_size);
    }
    Ok(())
}

/// Bits 0..num of a visibility row, as the C's per-bit loops count them.
#[inline(always)]
unsafe fn row_bits(row: *const u8, num: usize) -> u32 {
    let full = core::slice::from_raw_parts(row, num >> 3);
    let mut n: u32 = full.iter().map(|b| b.count_ones()).sum();
    if num & 7 != 0 {
        n += (*row.add(num >> 3) & ((1u8 << (num & 7)) - 1)).count_ones();
    }
    n
}

unsafe fn calc_phs() -> VmResult<()> {
    let f = facts();
    CON_Printf(f.normal as c_uint, c"Building PHS...\n".as_ptr());

    let num = *at::<c_int>(*f.world, f.model_numleafs);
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

    let pvs = Hunk_AllocName(size, c"pvs".as_ptr()).cast::<u8>();
    *f.pvs = pvs;
    let used = (n + 7) >> 3;
    let mut vcount: u32 = 0;
    for i in 0..=n {
        let world = *f.world;
        let leaf = (*at::<*mut u8>(world, f.model_leafs)).wrapping_add(i * f.leaf_size);
        let scan = pvs.add(i * rowbytes);
        ptr::copy_nonoverlapping(Mod_LeafPVS(leaf, world), scan, used);
        if n & 7 != 0 {
            // mod_novis is all ones: no bits past leaf num
            *scan.add(n >> 3) &= (1u8 << (n & 7)) - 1;
        }
        if i != 0 {
            vcount = vcount.wrapping_add(row_bits(scan, n));
        }
    }

    let phs = Hunk_AllocName(size, c"phs".as_ptr()).cast::<u8>();
    *f.phs = phs;
    let mut count: u32 = 0;
    // Row zero is already all-visible.  Only expand real source rows.
    ptr::copy_nonoverlapping(pvs, phs, rowbytes);
    for i in 1..=n {
        let scan = core::slice::from_raw_parts(pvs.add(i * rowbytes), rowbytes);
        let dest = core::slice::from_raw_parts_mut(phs.add(i * rowbytes), rowbytes);
        dest.copy_from_slice(scan);
        for (j, &bitbyte) in scan.iter().enumerate() {
            if bitbyte == 0 {
                continue;
            }
            for k in 0..8 {
                if bitbyte & (1 << k) == 0 {
                    continue;
                }
                // or this pvs row into the phs; +1 because pvs is 1 based
                let idx = (j << 3) + k + 1;
                if idx > n {
                    continue;
                }
                let src = core::slice::from_raw_parts(pvs.add(idx * rowbytes), rowbytes);
                for (d, s) in dest.iter_mut().zip(src) {
                    *d |= *s;
                }
            }
        }
        count = count.wrapping_add(row_bits(dest.as_ptr(), n));
    }

    CON_Printf(
        f.normal as c_uint,
        c"Average leafs visible / hearable / total: %u / %u / %i\n".as_ptr(),
        vcount / num as u32,
        count / num as u32,
        num,
    );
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

unsafe fn init_buffer(b: &SpawnBuffer) {
    SZ_Init(b.buf, b.data, b.size);
}

unsafe fn set_global(global: *const *mut c_float, value: *const c_float) {
    **global = *value;
}

crate::vm_export!(SV_SpawnServer, SV_TrySpawnServer, spawn_server(server: *const c_char, startspot: *const c_char));
/// Change the server to a new map, taking all connected clients along with
/// it.  Only SV_Map_f calls it.
pub(crate) unsafe fn spawn_server(server: *const c_char, startspot: *const c_char) -> crate::vm_callback::VmResult<()> {
    let f = facts();
    let this = c"SV_SpawnServer".as_ptr();
    CON_Printf(f.developer as c_uint, c"%s: %s\n".as_ptr(), this, server);

    save_spawnparms()?;

    // any partially connected client will be restarted
    *f.spawncount = (*f.spawncount).wrapping_add(1);

    *f.state = f.dead;

    Mod_ClearAll();
    Hunk_FreeToLowMark(*f.hunklevel);

    // wipe the entire per-level structure
    memset(f.sv.cast(), 0, f.sv_size);

    init_buffer(&f.datagram);
    (*f.datagram.buf).allowoverflow = 1;
    init_buffer(&f.reliable);
    init_buffer(&f.multicast);
    init_buffer(&f.master);
    init_buffer(&f.signon);
    *f.num_signon = 1;

    q_strlcpy(f.name, server, f.name_size);
    if !startspot.is_null() {
        q_strlcpy(f.startspot, startspot, f.startspot_size);
    }

    // load progs to get entity field count, which determines how big each
    // edict is
    PR_LoadProgs();
    SV_ResolveAlphaField(); // must follow PR_LoadProgs: reads the field table
    // HexenWorld's own string table, never data1's or portals' (#214).
    if Host_LoadHWStrings() == 0 {
        spawn_error!(c"%s: no HexenWorld string table".as_ptr(), this);
    }

    // allocate edicts
    *f.edicts = Hunk_AllocName(f.max_edicts.wrapping_mul(*f.edict_size), c"edicts".as_ptr()).cast();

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

    *f.time = 1.0;

    q_strlcpy(f.name, server, f.name_size);
    q_snprintf(f.modelname, f.modelname_size, c"maps/%s.bsp".as_ptr(), server);
    #[cfg(feature = "vm_callbacks")]
    let world = SvSpawnHw_TryWorld(f.modelname);
    #[cfg(feature = "vm_callbacks")]
    if world.is_null() {
        return Err(crate::vm_callback::Cancelled);
    }
    #[cfg(not(feature = "vm_callbacks"))]
    let world = Mod_ForName(f.modelname, 1);
    *f.world = world;
    calc_phs()?;

    // clear physics interaction links
    SV_ClearWorld();

    precache::seed(f.sound_precache, f.model_precache, f.dummy, f.modelname);
    *f.models.add(1) = *f.world;
    precache::load_inline(
        f.model_precache, f.models, f.max_models as usize,
        |i| f.localmodels.add(i * f.localmodel_size),
        || *at::<c_int>(*f.world, f.model_submodels),
    );

    // spawn the rest of the entities on the map; precache and static
    // commands can be issued during map initialization
    *f.state = f.loading;

    let ent = EDICT_NUM(0);
    edicts::init_world(
        at(ent, f.e_free),
        at(ent, f.v_model),
        at(ent, f.v_modelindex),
        at(ent, f.v_solid),
        at(ent, f.v_movetype),
        (*f.world).add(f.model_name).cast(),
    );

    if *f.coop_integer != 0 {
        Cvar_Set(c"deathmatch".as_ptr(), c"0".as_ptr());
    }

    set_global(f.g_coop, f.coop);
    set_global(f.g_deathmatch, f.deathmatch);
    set_global(f.g_randomclass, f.randomclass);
    set_global(f.g_damage_scale, f.damage_scale);
    set_global(f.g_shy_respawn, f.shy_respawn);
    if !(*f.g_spartan_print).is_null() {
        // need v0.12 or newer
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
        // need v0.12 or newer
        set_global(f.g_max_players, f.maxclients);
    }

    **f.g_startspot = PR_SetEngineString(f.startspot);

    *f.current_skill = (*f.skill_integer).clamp(0, 3);
    Cvar_SetValue(c"skill".as_ptr(), *f.current_skill as c_float);

    **f.g_mapname = PR_SetEngineString(f.name);
    // serverflags are for cross level information (sigils)
    **f.g_serverflags = *f.serverflags as c_float;

    // run the frame start qc function to let progs check cvars
    prog_start_frame()?;

    // load and spawn all other entities
    crate::vm_call!(ED_LoadFromFile, ED_TryLoadFromFile, *at::<*const c_char>(*f.world, f.model_entities))?;

    // look up some model indexes for specialized message compression
    SV_FindModelNumbers();

    // all spawning is completed, any further precache statements or prog
    // writes to the signon message are errors
    *f.state = f.active;

    // run two frames to allow everything to settle; realtime moves only by
    // a fraction, or the two SV_Physics calls return at once (romeric5).
    *f.frametime = f.frame_time;
    *f.realtime += f.frame_time;
    physics_frame_hw()?;
    *f.realtime += f.frame_time;
    physics_frame_hw()?;

    // save movement vars
    SV_SetMoveVars();

    // create a baseline for more efficient communications
    create_baseline()?;
    *f.signon_sizes.offset(*f.num_signon as isize - 1) = (*f.signon.buf).cursize;

    Info_SetValueForKey(f.info, c"map".as_ptr(), f.name, f.info_size);
    CON_Printf(f.developer as c_uint, c"Server spawned.\n".as_ptr());

    *f.changelevel_issued = 0; // now safe to issue another
    Ok(())
}
