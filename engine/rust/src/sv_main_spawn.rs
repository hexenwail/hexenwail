// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the map spawn of engine/hexen2/sv_main.c:
// SV_SpawnServer, and the map_checks readout it prints, SV_PrintMapChecklist
// with SV_MapCheckThresh and SV_MapCheckTitle.  E2 of #469 slice E, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_SpawnServer is the start of every level: it settles the cvars, clears
// the hunk and the server (Host_ClearMemory), loads the progs and sniffs them
// for the protocol they need, allocates the per-map server memory, loads the
// world model and its submodels, spawns the entities (ED_LoadFromFile), runs
// two settle frames, builds the baselines and sends serverinfo to every
// connected client.  With map_checks (or developer) on it then prints the
// checklist.  The C originals moved verbatim into
// engine/rust/sv_main/tests/sv_main_spawn_h2.c.
//
// Hexen II only: hwsv's SV_SpawnServer is in sv_spawn_hw.rs. Both use
// sv_spawn_edicts.rs. The archive features select the loading UI and model layout.
//
// ENGINE SERVICES AND THE ISOLATED SPAWN HARNESS
//
//   Host_ClearMemory, PR_LoadProgs, PR_HasField, Host_LoadStrings,
//   Hunk_AllocName, SZ_Init, EDICT_NUM, ED_ClearEdict, Mod_ForName,
//   SV_ParseWorldspawnSky, SV_ClearWorld, ED_LoadFromFile, SV_Physics,
//   Cvar_Set, Cvar_SetValue, PR_SetEngineString, va,
//   q_strlcpy, q_snprintf, q_strncasecmp, COM_SkipPath, FS_FileExists,
//   SV_GetLevelname, SV_ClientInventoryPage, CON_Printf; and slice D's
//   SV_SendReconnect, SV_CreateBaseline, SV_SendServerinfo. The isolated
//   harness records calls to modules omitted from its build.
//
// C SEMANTICS KEPT
//
//   * The `#if !defined(SERVERONLY)` arms (scr_centertime_off, the loading
//     plaque counters and D_ShowLoadingSize, SCR_EndLoadingPlaque on the
//     failure path) and SV_PrintMapChecklist's `#ifndef SERVERONLY` sky
//     texture block require the loading record; only GL builds supply
//     the flush_textures pointer. These
//     are build-time facts, not isDedicated: hexenwail -dedicated compiled
//     the client arms and ran them, so it still does.
//   * `(int) max_edicts.value` and `(int) sv.edicts->v.message` are the
//     target's own float-to-int conversion (c_cast.rs's cvt_c).
//   * current_skill is clamped in the global, then re-read for
//     Cvar_SetValue's float, as the C does.
//   * `coop.integer` picks the branch and `coop.value` is what is stored;
//     `deathmatch.value` likewise.  `*sv_globals.serverflags` is the int
//     converted to float.
//   * The protocol sniff negates first_statement with wrapping arithmetic:
//     -INT_MIN is the one input the C leaves undefined, and the wrapped
//     value (INT_MIN) is outside 107..112, which is also what the C's
//     compiled code concludes.
//   * The hunk sizes: `svs.maxclients * sizeof(client_state2_t)` and
//     `MAX_ITEMS_EX * sizeof(ex_item_t)` are size_t products narrowed to
//     Hunk_AllocName's int; `sv_max_edicts*pr_edict_size` is an int product;
//     `(svs.maxclients * MAX_INVENTORY_EX_PAGES) * sizeof(...)` is an int
//     product widened to size_t.  Each is computed in that type.
//   * The server name and startspot are passed through as the caller's
//     pointers, never copied ahead: Host_ClearMemory zeroes sv, so a caller
//     whose `server` points into sv.name sees "" from then on in both.
//   * Every global the C reads in a loop condition (svs.maxclients,
//     max_temp_edicts.integer, sv.worldmodel->numsubmodels, ...) is re-read
//     on every iteration, and host_client is the global the serverinfo loop
//     walks, left one past the last client as the C leaves it.
//   * The two "auto-upgraded" lines carry the C's UTF-8 em dash, E2 80 94.
//   * Both precaches start with the same writable, process-lifetime string.
//   * SV_MapCheckTitle works on bytes: below 32 and 127 become one space, no
//     leading, doubled or trailing space; 128..255 pass through.
//
// DEPARTURES FROM THE C, UNDEFINED BEHAVIOUR ONLY
//
//   * A world model with MAX_MODELS (2048) or more submodels: the C reads
//     localmodels[] past its end and writes sv.model_precache[] and
//     sv.models[] past theirs.  The port's index check aborts instead.  No
//     loader caps numsubmodels; the model cache (MAX_MOD_KNOWN, also 2048)
//     Host_Errors first unless the world and its "*N" entries are all it
//     holds, which a first map load on h2ded can be.  Filed separately.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::CvarC;
use crate::sv_settings_h2::{coop, deathmatch};
use crate::server_client_h2::{PRINT_DEVEL, PRINT_NORMAL, PRINT_SAFE};
use crate::edict_h2::Edict;
use crate::server_client_h2::{PROTOCOL_HEXENWAIL_1, PROTOCOL_UH2_114};
use crate::server_client_h2::{INVENTORY_PAGES, MAX_ITEMS};
use crate::sv_model_h2::{self as brush, TextureHeader};
use crate::server_client_h2::map::{MIN_EDICTS, MAX_EDICTS, MAX_MODELS, MAX_QPATH};
use crate::server_client_h2::{map::{ClientState2, Item, SIGNON_BUFFERS, SIGNON_SIZE}, InventoryPage};
use crate::server_client_h2::{self as server, host_client, is_js19, pr_functions, sv, sv_globals, sv_protocol, sv_protocol_userset, svs, ServerClient};
use core::ffi::{c_char, c_double, c_float, c_int, c_uint, c_void};

use crate::c_cast::cvt_c;

#[path = "sv_spawn_edicts.rs"]
mod edicts;
#[path = "sv_spawn_precache.rs"]
mod precache;

#[repr(C)]
pub struct Loading {
    center_time_off: *mut c_float,
    total: *mut c_int,
    current: *mut c_int,
    stage: *mut c_int,
    show: unsafe extern "C" fn(),
    end: unsafe extern "C" fn(),
}

/// sv_main_target.h's `sv_main_spawn_facts_t`.
#[repr(C)]
pub struct SvMainSpawnFacts {
    pub loading: *const Loading,
    pub flush_textures: *mut c_int,
}

const SS_LOADING: c_int = 0;
const SS_ACTIVE: c_int = 1;

// Layout accessors, for engine/rust/tests/abi_layout.c (the facts table)
// and the differential harness.
#[cfg(not(feature = "engine_storage"))]
macro_rules! accessor {
    ($name:ident, $e:expr) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            $e
        }
    };
}
#[cfg(not(feature = "engine_storage"))]
accessor!(
    SvMainSpawnFacts_sizeof,
    core::mem::size_of::<SvMainSpawnFacts>()
);
#[cfg(not(feature = "engine_storage"))]
accessor!(
    SvMainSpawnFacts_offsetof_flush_textures,
    core::mem::offset_of!(SvMainSpawnFacts, flush_textures)
);

#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_Set, Cvar_SetValue};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_Set(var_name: *const c_char, value: *const c_char);
    fn Cvar_SetValue(var_name: *const c_char, value: c_float);
}
#[cfg(feature = "quakefs")]
use crate::quakefs::FS_FileExists;
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_FileExists(filename: *const c_char, path_id: *mut c_uint) -> c_int;
}
#[cfg(feature = "sizebuf")]
use crate::sizebuf::SZ_Init;
#[cfg(not(feature = "sizebuf"))]
extern "C" {
    fn SZ_Init(buf: *mut u8, data: *mut u8, length: c_int);
}
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}
#[cfg(feature = "sv_main_connect")]
use crate::sv_main_connect::{SvMain_TryCreateBaseline, SV_SendServerinfo};
#[cfg(not(feature = "sv_main_connect"))]
extern "C" {
    fn SV_SendServerinfo(client: *mut ServerClient);
    fn SvMain_TryCreateBaseline() -> *const c_char;
}
#[cfg(feature = "sv_main_inv")]
use crate::sv_main_inv::{SV_ClientInventoryPage, SV_GetLevelname, SV_ParseWorldspawnSky};
#[cfg(not(feature = "sv_main_inv"))]
extern "C" {
    fn SV_ClientInventoryPage(clientnum: c_int) -> *mut InventoryPage;
    fn SV_GetLevelname() -> *const c_char;
    fn SV_ParseWorldspawnSky();
}
#[cfg(feature = "world_link")]
use crate::world_link::SV_ClearWorld;
#[cfg(not(feature = "world_link"))]
extern "C" {
    fn SV_ClearWorld();
}
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::Hunk_AllocName;
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void;
}

crate::vm_import!(all(feature = "sv_phys_move", not(feature = "world_trace_hw")), sv_phys_move::physics_frame,
    SV_Physics, Phys_TryPhysics, ());

static mut PRECACHE_DUMMY: [c_char; 8] = [0; 8];

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    static SvMainSpawn_TargetFacts: SvMainSpawnFacts;
    static mut progs: *const crate::pr_records::Program;
    static mut sv_physics_walk: c_int;
    static mut host_frametime: c_double;
    static mut fs_gamedir_nopath: [c_char; 64];
    static mut hostname: CvarC;
    static mut skill: CvarC;
    static mut map_checks: CvarC;
    static mut developer: CvarC;
    static mut max_temp_edicts: CvarC;
    static mut randomclass: CvarC;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    fn Host_TryLoadModel(name: *const c_char, model: *mut *mut u8) -> c_int;
    #[cfg(not(feature = "engine_storage"))]
    fn SaveGamestate(clients_only: c_int) -> c_int;
    #[cfg(not(feature = "sv_main_connect"))]
    fn SV_SendReconnect();
    fn q_strncasecmp(s1: *const c_char, s2: *const c_char, n: usize) -> c_int;
    #[cfg(not(feature = "engine_storage"))]
    fn Host_ClearMemory();
    fn q_snprintf(str: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;
    fn PR_LoadProgs();
    fn PR_HasField(name: *const c_char) -> c_int;
    fn Host_LoadStrings();
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn ED_ClearEdict(e: *mut u8);
    fn Mod_ForName(name: *const c_char, crash: c_int) -> *mut u8;
    fn va(format: *const c_char, ...) -> *mut c_char;
    fn PR_SetEngineString(s: *const c_char) -> c_int;
    #[cfg(feature = "vm_callbacks")]
    fn ED_TryLoadFromFile(data: *const c_char) -> c_int;
    #[cfg(not(feature = "vm_callbacks"))]
    fn ED_LoadFromFile(data: *const c_char);
    fn COM_SkipPath(pathname: *const c_char) -> *const c_char;
    fn strncmp(s1: *const c_char, s2: *const c_char, n: usize) -> c_int;
}

#[cfg(not(feature = "engine_storage"))]
#[inline(always)]
fn facts() -> &'static SvMainSpawnFacts {
    // SAFETY: the harness supplies an immutable descriptor for its linked
    // target. This borrows the descriptor, not the mutable UI state.
    unsafe { &*(&raw const SvMainSpawn_TargetFacts) }
}

#[cfg(feature = "engine_storage")]
#[inline(always)]
fn facts() -> SvMainSpawnFacts {
    #[cfg(not(feature = "h2ded_target"))]
    let loading = {
        extern "C" {
            static mut scr_centertime_off: c_float;
            static mut total_loading_size: c_int;
            static mut current_loading_size: c_int;
            static mut loading_stage: c_int;
            fn D_ShowLoadingSize();
            fn SCR_EndLoadingPlaque();
        }
        static mut LOADING: Loading = Loading {
            center_time_off: &raw mut scr_centertime_off,
            total: &raw mut total_loading_size,
            current: &raw mut current_loading_size,
            stage: &raw mut loading_stage,
            show: D_ShowLoadingSize,
            end: SCR_EndLoadingPlaque,
        };
        &raw const LOADING
    };
    #[cfg(feature = "h2ded_target")]
    let loading = core::ptr::null();
    #[cfg(not(any(feature = "h2ded_target", feature = "platform_web_soft")))]
    let flush_textures = {
        extern "C" { static mut flush_textures: c_int; }
        &raw mut flush_textures
    };
    #[cfg(any(feature = "h2ded_target", feature = "platform_web_soft"))]
    let flush_textures = core::ptr::null_mut();
    SvMainSpawnFacts { loading, flush_textures }
}

// Preserve the array bound without borrowing mutable server storage across a host call.
const fn array_len<T, const N: usize>(_: *const [T; N]) -> usize {
    N
}

/// `svs.maxclients`, read where the C reads it.
///
/// # Safety
/// The current server thread must own the persistent server state.
#[inline(always)]
unsafe fn maxclients() -> c_int {
    // SAFETY: caller serializes access to the active client limit.
    unsafe { svs.maxclients }
}

/// `&svs.clients[i]`.
///
/// # Safety
/// `i` must be a live client index on the server thread.
#[inline(always)]
unsafe fn client(i: c_int) -> *mut ServerClient {
    // SAFETY: the caller checked i against the current array.
    unsafe { svs.clients.offset(i as isize) }
}

/// `sv.worldmodel`, read where the C reads it.
///
/// # Safety
/// Call on the server thread. The pointer is only valid until model reset.
#[inline(always)]
unsafe fn worldmodel() -> *mut u8 {
    // SAFETY: the current map belongs to the calling thread.
    unsafe { sv.map.worldmodel.cast() }
}

/// `current_loading_size += n; D_ShowLoadingSize ();`, client builds only.
///
/// # Safety
/// The host thread must own the initialized loading UI, if present.
#[inline(always)]
unsafe fn loading_step(n: c_int) -> crate::vm_callback::VmResult<()> {
    let f = facts();
    if !f.loading.is_null() {
        // SAFETY: a non-null loading descriptor pairs the writable counter
        // with its host callback. No counter borrow survives the update.
        unsafe {
            let p = (*f.loading).current;
            *p = (*p).wrapping_add(n);
            crate::vm_callback::invoke((*f.loading).show)?;
        }
    }
    Ok(())
}

/// `total_loading_size = 0; loading_stage = 0;`, client builds only.
///
/// # Safety
/// The caller must have checked that the host has a live loading UI.
#[inline(always)]
unsafe fn loading_done() {
    let f = facts();
    // SAFETY: both counters are writable in the selected client build.
    unsafe {
        *(*f.loading).total = 0;
        *(*f.loading).stage = 0;
    }
}

// --- the map checklist -------------------------------------------------------

#[forbid(unsafe_code)]
#[derive(Clone, Copy)]
enum MapCheck {
    Failed,
    Partial,
    Ok,
    NotApplicable,
}

#[forbid(unsafe_code)]
fn check_mark(status: MapCheck) -> u8 {
    match status {
        MapCheck::Failed => b' ',
        MapCheck::Partial => b'~',
        MapCheck::Ok => b'x',
        MapCheck::NotApplicable => b'-',
    }
}

/// # Safety
/// `text` must be a C string valid through printing. The current map's
/// warning counter must be writable on return.
unsafe fn print_check(safe: c_uint, status: MapCheck, text: *const c_char) {
    let mark = check_mark(status);
    // SAFETY: the promoted mark and terminated text match the format.
    unsafe { CON_Printf(safe, c"[%c] %s\n".as_ptr(), mark as c_int, text); }
    if matches!(status, MapCheck::Failed | MapCheck::Partial) {
        // SAFETY: read the current count after the console callback.
        unsafe { sv.map.mapchecks.warnings += 1; }
    }
}

/// SV_MapCheckThresh: FAILED at or below zero, OK at or past the target,
/// PARTIAL between.
#[forbid(unsafe_code)]
fn map_check_thresh(current: c_int, target: c_int) -> MapCheck {
    if current <= 0 {
        return MapCheck::Failed;
    }
    if current >= target {
        return MapCheck::Ok;
    }
    MapCheck::Partial
}

/// SV_MapCheckTitle: `in` squeezed onto one line into `out`, which it
/// always terminates.  `out` must hold at least one byte, as in the C (its
/// only caller passes 1024).
///
/// # Safety
/// `src` is null or a C string disjoint from the nonempty output buffer.
unsafe fn map_check_title(out: &mut [u8], mut src: *const c_char) {
    if src.is_null() {
        src = c"".as_ptr();
    }
    title_bytes(out, core::iter::from_fn(|| {
        // SAFETY: src starts at a C string and advances only on non-NUL
        // bytes. Stop reading as soon as the output has filled.
        let c = unsafe { *src as u8 };
        if c == 0 {
            return None;
        }
        src = src.wrapping_add(1);
        Some(c)
    }));
}

#[forbid(unsafe_code)]
fn title_bytes(out: &mut [u8], mut bytes: impl Iterator<Item = u8>) {
    let outsize = out.len();
    let mut n = 0usize;
    while n + 1 < outsize {
        let Some(mut c) = bytes.next() else { break; };
        if c < 32 || c == 127 {
            if n == 0 || out[n - 1] == b' ' {
                continue; // no leading or doubled space
            }
            c = b' ';
        }
        out[n] = c;
        n += 1;
    }
    while n > 0 && out[n - 1] == b' ' {
        n -= 1;
    }
    out[n] = 0;
}

#[forbid(unsafe_code)]
fn has_skill_levels(triggers: c_int, ents: [c_int; 3]) -> bool {
    // (spawn_mutants.sh EQUIVALENT: comparing [0] with [2] in the second
    // test is the same predicate -- if [0] != [1] the first test is already
    // true, and if [0] == [1] the two second tests coincide.)
    triggers > 0
        || (ents[0] != ents[1] || ents[1] != ents[2])
}

/// SV_PrintMapChecklist.  Each check's rationale is at its C original, in
/// engine/rust/sv_main/tests/sv_main_spawn_h2.c.
///
/// # Safety
/// Run on the server thread with the current map, world model, world edict
/// and census initialized. The host must keep those objects and their C
/// strings live through console and filesystem callbacks.
unsafe fn print_map_checklist() {
    const MIN_DM_SPAWN_POINTS: c_int = 5;
    const MIN_COOP_SPAWN_POINTS: c_int = 3;

    let f = facts();
    let safe = PRINT_SAFE;
    let mut buf = [0u8; 1024];

    // Bound the text before adding the mark and newline, as in the C readout.
    let mut line = [0 as c_char; 1024];
    macro_rules! check {
        ($status:expr, $fmt:expr $(, $arg:expr)* $(,)?) => {{
            let status = $status;
            // SAFETY: each call supplies a static format with matching C
            // arguments. q_snprintf terminates the local buffer before print.
            unsafe {
                q_snprintf(line.as_mut_ptr(), line.len(), $fmt $(, $arg)*);
                print_check(safe, status, line.as_ptr());
            }
        }};
    }

    // SAFETY: the model path is a live C string. SkipPath returns a suffix
    // of that string; each other header line has no format arguments.
    unsafe {
        CON_Printf(safe, c"\n".as_ptr());
        CON_Printf(safe, c"=====================================\n".as_ptr());
        CON_Printf(safe, c"\n".as_ptr());
        CON_Printf(
            safe,
            c"Map checklist (%s):\n\n".as_ptr(),
            COM_SkipPath((&raw mut sv.map.modelname).cast::<c_char>()),
        );
    }

    // SAFETY: the world model has the selected brush layout.
    let lit = unsafe { !brush::lightdata(worldmodel()).is_null() };
    check!(
        if lit {
            MapCheck::Ok
        } else {
            MapCheck::Failed
        },
        c"lightmap data".as_ptr(),
    );

    // SAFETY: re-read the world after printing the light check.
    if unsafe { brush::visdata(worldmodel()).is_null() } {
        // MAX_QPATH includes the terminating NUL of sv.name.
        let mut pointfile = [0 as c_char; MAX_QPATH + b"maps/.pts".len()];
        // SAFETY: sv.name is terminated and the bounded destination is
        // local. The filesystem permits a null path-id output.
        let exists = unsafe {
            q_snprintf(
                pointfile.as_mut_ptr(),
                pointfile.len(),
                c"maps/%s.pts".as_ptr(),
                (&raw mut sv.name).cast::<c_char>(),
            );
            FS_FileExists(pointfile.as_ptr(), core::ptr::null_mut()) != 0
        };
        if exists {
            check!(
                MapCheck::Failed,
                c"vis data (unsealed map? %s exists)".as_ptr(),
                pointfile.as_ptr(),
            );
        } else {
            check!(MapCheck::Failed, c"vis data".as_ptr());
        }
    } else {
        check!(MapCheck::Ok, c"vis data".as_ptr());
    }

    // SAFETY: read this check's counters together, without borrowing
    // census storage through the following print.
    let (triggers, valid) = unsafe {
        (sv.map.mapchecks.trigger_changelevel, sv.map.mapchecks.valid_changelevel)
    };
    if triggers == 0 {
        check!(MapCheck::Failed, c"trigger_changelevel".as_ptr());
    } else if triggers == 1 {
        if valid == triggers {
            // SAFETY: a valid single trigger has terminated map and spot arrays.
            let (level, spot) = unsafe {
                (
                    (&raw mut sv.map.mapchecks.changelevel).cast::<c_char>(),
                    (&raw mut sv.map.mapchecks.changespot).cast::<c_char>(),
                )
            };
            // SAFETY: the fixed-size spot array has a readable first byte.
            if unsafe { *spot } != 0 {
                check!(
                    MapCheck::Ok,
                    c"trigger_changelevel (%s, startspot \"%s\")".as_ptr(),
                    level,
                    spot,
                );
            } else {
                check!(
                    MapCheck::Ok,
                    c"trigger_changelevel (%s)".as_ptr(),
                    level,
                );
            }
        } else {
            check!(
                MapCheck::Partial,
                c"trigger_changelevel (missing \"map\" key)".as_ptr(),
            );
        }
    } else if valid == triggers {
        check!(
            MapCheck::Ok,
            c"trigger_changelevel (%d)".as_ptr(),
            triggers,
        );
    } else {
        check!(
            MapCheck::Partial,
            c"trigger_changelevel (%d/%d missing \"map\" key)".as_ptr(),
            triggers.wrapping_sub(valid),
            triggers,
        );
    }

    // intermission camera: never a warning (see the C)
    // SAFETY: read the new census values after the changelevel callback.
    let (intermission, dm_spawns) = unsafe {
        (sv.map.mapchecks.intermission, sv.map.mapchecks.dm_spawns)
    };
    if intermission != 0 {
        check!(
            MapCheck::Ok,
            c"info_intermission (%d)".as_ptr(),
            intermission,
        );
    } else if dm_spawns > 0 {
        check!(
            MapCheck::NotApplicable,
            c"info_intermission (none: deathmatch views the round end from info_player_start)"
                .as_ptr(),
        );
    } else {
        check!(
            MapCheck::NotApplicable,
            c"info_intermission (n/a: Hexen II shows the intermission in deathmatch only)"
                .as_ptr(),
        );
    }

    // SAFETY: the census stores counts for all three skill groups.
    let skill_levels = unsafe {
        has_skill_levels(sv.map.mapchecks.skill_triggers, sv.map.mapchecks.skill_ents)
    };
    check!(
        if skill_levels {
            MapCheck::Ok
        } else {
            MapCheck::Failed
        },
        c"skill spawnflags/triggers".as_ptr(),
    );

    // SAFETY: each spawn count belongs to the active census. Re-read
    // between print callbacks rather than snapshotting the whole census.
    let sp_spawns = unsafe { sv.map.mapchecks.sp_spawns };
    check!(
        if sp_spawns > 0 {
            MapCheck::Ok
        } else {
            MapCheck::Failed
        },
        c"info_player_start (%d)".as_ptr(),
        sp_spawns,
    );

    // SAFETY: read the current coop count after the previous print.
    let coop_spawns = unsafe { sv.map.mapchecks.coop_spawns };
    check!(
        map_check_thresh(coop_spawns, MIN_COOP_SPAWN_POINTS),
        c"info_player_coop (%d/%d+)".as_ptr(),
        coop_spawns,
        MIN_COOP_SPAWN_POINTS,
    );

    // SAFETY: the earlier deathmatch count predates multiple callbacks.
    let dm_spawns = unsafe { sv.map.mapchecks.dm_spawns };
    check!(
        map_check_thresh(dm_spawns, MIN_DM_SPAWN_POINTS),
        c"info_player_deathmatch (%d/%d+)%s".as_ptr(),
        dm_spawns,
        MIN_DM_SPAWN_POINTS,
        if dm_spawns != 0 {
            c"".as_ptr()
        } else {
            c" -- deathmatch on this map would hang the spawn search".as_ptr()
        },
    );

    // music track: worldspawn's MIDI and CD keys (see the C)
    // SAFETY: worldspawn populated the fixed MIDI name and CD byte.
    let (midi, cd) = unsafe { ((&raw mut sv.map.midi_name).cast::<c_char>(), sv.map.cd_track) };
    // SAFETY: the embedded array is nonempty, even for an absent name.
    let has_midi = unsafe { *midi != 0 };
    if has_midi && cd != 0 {
        check!(
            MapCheck::Ok,
            c"music (MIDI \"%s\", CD track %d)".as_ptr(),
            midi,
            cd as c_int,
        );
    } else if has_midi {
        check!(MapCheck::Ok, c"music (MIDI \"%s\")".as_ptr(), midi);
    } else if cd != 0 {
        check!(MapCheck::Ok, c"music (CD track %d)".as_ptr(), cd as c_int);
    } else {
        check!(
            MapCheck::Failed,
            c"music (worldspawn \"MIDI\" or \"CD\" key)".as_ptr(),
        );
    }

    // map title: strings.txt's entry, or netname (see the C)
    // SAFETY: the host returns a live string or null. The title is local.
    unsafe { map_check_title(&mut buf, SV_GetLevelname()); }
    if buf[0] != 0 {
        check!(
            MapCheck::Ok,
            c"map title (%s)".as_ptr(),
            buf.as_ptr().cast::<c_char>(),
        );
    } else {
        // SAFETY: the loaded world occupies the first edict slot.
        let message = unsafe { (*sv.map.edicts.cast::<Edict>()).v.message };
        if cvt_c(message) > 0 {
            check!(
                MapCheck::Partial,
                c"map title (worldspawn \"message\" is %d, past the end of strings.txt)".as_ptr(),
                cvt_c(message),
            );
        } else {
            check!(
                MapCheck::Failed,
                c"map title (worldspawn \"message\" index or \"netname\" string)".as_ptr(),
            );
        }
    }

    // Sky textures: the C's `#ifndef SERVERONLY` block (h2ded's sv_model.h
    // has no texture list).
    if !f.loading.is_null() {
        let mut numskies: c_int = 0;
        let mut oddsized: c_int = 0;

        let mut i: c_int = 0;
        // SAFETY: loading is present only on targets with texture lists.
        while i < unsafe { brush::numtextures(worldmodel()) } {
            // SAFETY: i was just checked against this world's list.
            let tex = unsafe { sky_texture(i) };
            i += 1;
            if tex.is_null() {
                continue;
            }
            numskies += 1;
            // SAFETY: a non-null entry has a live texture header.
            if !sky_256x128(unsafe { &*tex }) {
                oddsized += 1;
            }
        }

        if numskies > 1 || oddsized > 0 {
            check!(
                MapCheck::Failed,
                c"compat: single %ssky texture (%d found)".as_ptr(),
                if oddsized > 0 {
                    c"256 x 128 ".as_ptr()
                } else {
                    c"".as_ptr()
                },
                numskies,
            );
            let mut i: c_int = 0;
            // SAFETY: re-check the current texture list after each print.
            while i < unsafe { brush::numtextures(worldmodel()) } {
                // SAFETY: i is within this client's current texture list.
                let tex = unsafe { sky_texture(i) };
                i += 1;
                if tex.is_null() {
                    continue;
                }
                // SAFETY: this live texture has a terminated name and u32
                // dimensions. No header reference survives a console call.
                unsafe {
                    let name = (&raw const (*tex).name).cast::<c_char>();
                    if !sky_256x128(&*tex) {
                        CON_Printf(
                            safe,
                            c"      %s (%u x %u)\n".as_ptr(),
                            name,
                            (*tex).width,
                            (*tex).height,
                        );
                    } else {
                        CON_Printf(safe, c"      %s\n".as_ptr(), name);
                    }
                }
            }
        }
    }

    // SAFETY: read the live warning counter after all checks.
    let warnings = unsafe { sv.map.mapchecks.warnings };
    // SAFETY: the separator requires no arguments.
    unsafe { CON_Printf(safe, c"\n".as_ptr()); }
    if warnings != 0 {
        // SAFETY: the signed count and static suffix match the format.
        unsafe {
            CON_Printf(
                safe,
                c"%d item%s to look at.\n".as_ptr(),
                warnings,
                if warnings == 1 {
                    c"".as_ptr()
                } else {
                    c"s".as_ptr()
                },
            );
        }
    } else {
        // SAFETY: this static format requires no arguments.
        unsafe { CON_Printf(safe, c"Nothing to look at.\n".as_ptr()); }
    }
    // SAFETY: both footer formats require no arguments.
    unsafe {
        CON_Printf(safe, c"=====================================\n".as_ptr());
        CON_Printf(safe, c"\n".as_ptr());
    }
}

/// `sv.worldmodel->textures[i]` when it is a texture whose name starts
/// "sky", else NULL: the C's `if (!tex || strncmp (tex->name, "sky", 3) != 0)
/// continue;`.
///
/// # Safety
/// `i` must index the current client world's texture list. Non-null
/// entries must have readable texture headers.
unsafe fn sky_texture(i: c_int) -> *mut TextureHeader {
    // SAFETY: the caller just checked the live count on this client target.
    let tex = unsafe { brush::texture(worldmodel(), i) };
    // SAFETY: short-circuit holes before comparing three of the 16 name bytes.
    if tex.is_null() || unsafe { strncmp((&raw const (*tex).name).cast::<c_char>(), c"sky".as_ptr(), 3) } != 0 {
        return core::ptr::null_mut();
    }
    tex
}

/// `tex->width == 256 && tex->height == 128`.
#[forbid(unsafe_code)]
fn sky_256x128(tex: &TextureHeader) -> bool {
    tex.width == 256
        && tex.height == 128
}

#[cfg(feature = "engine_storage")]
static mut LEVEL_MARK: c_int = 0;

/// # Safety
/// Call on the host thread after permanent hunk allocations, before the
/// first level, with the zone allocator initialized.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_MarkLevelMemory() {
    // SAFETY: the initialized hunk accepts a zero-size named marker.
    unsafe { crate::zone::Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr()); }
    // SAFETY: the caller owns the hunk and mark; record the post-allocation value.
    unsafe { LEVEL_MARK = crate::zone::Hunk_LowMark(); }
}

#[cfg(feature = "engine_storage")]
crate::vm_export!(Host_ClearMemory, Host_TryClearMemory, clear_memory());

/// # Safety
/// Run on the host thread with a valid level mark and initialized engine
/// services. No references into level storage may survive the reset.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn clear_memory() -> crate::vm_callback::VmResult<()> {
    use crate::vm_callback::invoke;
    extern "C" { fn Mod_ClearAll(); }
    // SAFETY: static format without arguments.
    unsafe { CON_Printf(PRINT_DEVEL, c"Clearing memory\n".as_ptr()); }
    #[cfg(not(feature = "h2ded_target"))]
    {
        extern "C" {
            fn CL_ShutdownCSProgs();
            fn D_FlushCaches();
        }
        // Shutdown can run QC. Keep its statements and globals alive until
        // it returns, and never rewind the hunk after a failed callback.
        // SAFETY: the old map is still live for both shutdown callbacks.
        unsafe {
            invoke(CL_ShutdownCSProgs)?;
            invoke(D_FlushCaches)?;
        }
    }
    // SAFETY: model teardown precedes freeing any hunk storage.
    unsafe { invoke(Mod_ClearAll)?; }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: client shutdown has finished and no string borrow is retained.
    unsafe {
        crate::host_string::Host_ClearStrings();
        crate::cl_string::CL_ClearStrings();
    }
    // SAFETY: teardown succeeded and the persistent mark precedes this map.
    unsafe { crate::zone::Hunk_FreeToLowMark(LEVEL_MARK); }
    // SAFETY: the host owns the persistent signon state and cleared level
    // records. Zero is their C initialization representation.
    unsafe {
        #[cfg(not(feature = "h2ded_target"))]
        { crate::client_static::cls.signon = 0; }
        core::ptr::write_bytes(&raw mut sv, 0, 1);
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: client storage is likewise unborrowed and zero-initializable.
    unsafe {
        core::ptr::write_bytes(&raw mut crate::cl_storage::cl, 0, 1);
    }
    Ok(())
}

/// # Safety
/// The replay host must provide its level reset callback and own all
/// server and hunk storage affected by that callback.
#[cfg(not(feature = "engine_storage"))]
unsafe fn clear_memory() -> crate::vm_callback::VmResult<()> {
    // SAFETY: forward the reset to the isolated host with no live borrows.
    unsafe { crate::vm_callback::invoke(Host_ClearMemory) }
}

// --- the spawn ---------------------------------------------------------------

#[forbid(unsafe_code)]
mod rules {
    use super::{c_int, cvt_c, MIN_EDICTS, MAX_EDICTS};

    pub(super) fn clamp_skill(current_skill: &mut c_int) {
        // EQUIVALENT: `< 1` only adds 0, which would be stored as 0 again.
        if *current_skill < 0 {
            *current_skill = 0;
        }
        if *current_skill > 4 {
            *current_skill = 4;
        }
    }

    pub(super) fn extended_builtins(first: impl Iterator<Item = c_int>) -> bool {
        let mut needs_114 = false;
        for first_statement in first {
            let bi = first_statement.wrapping_neg();
            // EQUIVALENT: the range implies a negative first_statement
            // (INT_MIN wraps to itself); scanning on cannot undo a match.
            if first_statement < 0 && bi >= 107 && bi <= 112 {
                needs_114 = true;
                break;
            }
        }
        needs_114
    }

    pub(super) fn edict_limit(value: f32, js19: bool) -> c_int {
        let mut limit = cvt_c(value);
        if limit < MIN_EDICTS {
            limit = MIN_EDICTS;
        }
        if limit > MAX_EDICTS {
            limit = MAX_EDICTS;
        }
        // JS1.9 hard-stops on entity numbers >= 600, even for baselines.
        if js19 { limit.min(600) } else { limit }
    }
}

crate::vm_export!(SV_SpawnServer, SV_TrySpawnServer, spawn_server(server: *const c_char, startspot: *const c_char));
/// SV_SpawnServer: the start of every level.
///
/// # Safety
/// Call on the host thread with initialized cvars, hunk, persistent clients
/// and engine services. `server` and any non-null `startspot` must remain
/// readable C strings through the reset and last use (their contents may
/// change). Successful loaders must establish the target's VM, model,
/// edict and client layouts. No level borrows may survive a callback.
pub(crate) unsafe fn spawn_server(server: *const c_char, startspot: *const c_char) -> crate::vm_callback::VmResult<()> {
    let f = facts();
    let normal = PRINT_NORMAL;
    let devel = PRINT_DEVEL;

    // SAFETY: hostname is registered with a readable string; both setter
    // arguments are terminated constants.
    if unsafe { *hostname.string == 0 } {
        // SAFETY: host cvar storage is initialized.
        unsafe { Cvar_Set(c"hostname".as_ptr(), c"UNNAMED".as_ptr()); }
    }
    if !f.loading.is_null() {
        // SAFETY: the client loading descriptor supplies this writable float.
        unsafe { *(*f.loading).center_time_off = 0.0; }
    }

    // SAFETY: server is a C string and both arguments match the format.
    unsafe { CON_Printf(devel, c"%s: %s\n".as_ptr(), c"SV_SpawnServer".as_ptr(), server); }

    // A Host_Error out of SV_Physics skips its reset; a map loaded after it
    // would stamp every entity with that walk's value instead of 0 (#138).
    // SAFETY: the host owns the physics cursor and persistent server flags.
    unsafe { sv_physics_walk = 0; }

    // SAFETY: test the persistent flag before clearing level memory.
    if unsafe { svs.changelevel_issued } != 0 {
        // SAFETY: the previous map is still live; propagate cancellation.
        #[cfg(feature = "engine_storage")]
        unsafe { crate::host_reentry::save_level(1)?; }
        // SAFETY: replay provides the equivalent save callback.
        #[cfg(not(feature = "engine_storage"))]
        unsafe { SaveGamestate(1); }
    }

    // SAFETY: re-read active after saving; the previous clients are still live.
    if unsafe { sv.active } != 0 {
        // SAFETY: reconnect uses the current client array before teardown.
        #[cfg(feature = "sv_main_connect")]
        unsafe { crate::sv_main_connect::send_reconnect()?; }
        // SAFETY: the replay callback observes the same active clients.
        #[cfg(not(feature = "sv_main_connect"))]
        unsafe { SV_SendReconnect(); }
    }

    // GL builds: tell D_FlushCaches whether to flush the textures
    if !f.flush_textures.is_null() {
        // SAFETY: only GL supplies this writable flag. Compare the current
        // name before reset; server may itself point into that array.
        unsafe {
            *f.flush_textures =
                (q_strncasecmp(server, (&raw mut sv.name).cast::<c_char>(), 64) != 0) as c_int;
        }
    }

    // SAFETY: cvars are registered; any callback runs before the skill read.
    if unsafe { coop.integer } != 0 {
        // SAFETY: the setter receives static C strings.
        unsafe { Cvar_Set(c"deathmatch".as_ptr(), c"0".as_ptr()); }
    }

    let current_skill = &raw mut server::current_skill;
    // SAFETY: the host owns the skill latch. Its short mutable borrow ends
    // before the setter runs and the setter sees the clamped global value.
    unsafe {
        *current_skill = skill.integer;
        rules::clamp_skill(&mut *current_skill);
        Cvar_SetValue(c"skill".as_ptr(), *current_skill as c_float);
    }

    // SAFETY: no old level borrow survives host shutdown.
    unsafe { clear_memory()?; }

    // SAFETY: use the original caller pointers after reset, with each
    // destination's actual capacity. The name may now be empty.
    unsafe {
        q_strlcpy((&raw mut sv.name).cast::<c_char>(), server, array_len(&raw const sv.name));
    }
    if !startspot.is_null() {
        // SAFETY: the supplied non-null startspot remains a readable C string.
        unsafe {
            q_strlcpy((&raw mut sv.map.startspot).cast::<c_char>(), startspot, array_len(&raw const sv.map.startspot));
        }
    }

    // SAFETY: the registered cvars control the freshly cleared census.
    unsafe {
        if map_checks.integer != 0 || developer.integer != 0 {
            sv.map.mapchecks.active = 1;
        }
    }

    // load progs to get entity field count
    if !f.loading.is_null() {
        // SAFETY: the UI descriptor supplies all counters and the display
        // callback. Publish the initial state before invoking the host.
        unsafe {
            *(*f.loading).total = 100;
            *(*f.loading).current = 0;
            *(*f.loading).stage = 1;
            crate::vm_callback::invoke((*f.loading).show)?;
        }
    }
    // SAFETY: progs load against the cleared server. Stop on cancellation.
    unsafe { crate::vm_callback::invoke(PR_LoadProgs)?; }

    // Auto-detect protocol: extended builtins (107-112) need protocol 21
    // (UH2_114), and a .alpha field needs PROTOCOL_HEXENWAIL_1.
    // SAFETY: the protocol latch is owned by the host.
    if unsafe { sv_protocol_userset } == 0 {
        // SAFETY: the loader published the function count and table.
        // The iterator reads only first_statement and makes no host calls.
        let needs_114 = unsafe {
            rules::extended_builtins((0..(*progs).functions).map(|fi| {
                (*pr_functions.add(fi as usize)).first
            }))
        };
        if needs_114 {
            // SAFETY: publish the selected protocol before the diagnostic;
            // the format consumes one signed protocol number.
            unsafe {
                sv_protocol = PROTOCOL_UH2_114;
                CON_Printf(
                    normal,
                    c"Progs uses extended builtins \xe2\x80\x94 auto-upgraded to protocol %d\n".as_ptr(),
                    sv_protocol,
                );
            }
        }

        // SAFETY: query the active field table with a static C string.
        if unsafe { PR_HasField(c"alpha".as_ptr()) != 0 } {
            // SAFETY: the host owns the protocol, printed as one signed integer.
            unsafe {
                sv_protocol = PROTOCOL_HEXENWAIL_1;
                CON_Printf(
                    normal,
                    c"Progs uses .alpha \xe2\x80\x94 auto-upgraded to protocol %d\n".as_ptr(),
                    sv_protocol,
                );
            }
        }
    }

    // SAFETY: the host UI (if present) and string loader are initialized.
    // Each callback can cancel before the next step.
    unsafe {
        loading_step(10)?;
        crate::vm_callback::invoke(Host_LoadStrings)?;
        loading_step(5)?;
    }

    // SAFETY: the live client limit bounds this hunk allocation. The
    // allocator returns suitably aligned storage or fails without returning.
    unsafe {
        sv.map.states = Hunk_AllocName(
            (maxclients() as usize).wrapping_mul(core::mem::size_of::<ClientState2>()) as c_int,
            c"states".as_ptr(),
        ).cast();
    }
    // Latch the ceiling for this map before anything can allocate against it.
    let sv_max_edicts = &raw mut server::sv_max_edicts;
    // SAFETY: read the registered limit and protocol after allocating
    // states. The loaded progs determine the edict stride.
    unsafe {
        *sv_max_edicts = rules::edict_limit(crate::sv_settings_h2::max_edicts.value, is_js19(sv_protocol));
        sv.map.edicts = Hunk_AllocName(
            (*sv_max_edicts).wrapping_mul(server::pr_edict_size),
            c"edicts".as_ptr(),
        ).cast();
    }

    // SAFETY: each cleared sizebuf gets its own disjoint embedded array
    // and exact capacity. All names have static storage.
    unsafe {
        SZ_Init(
            (&raw mut sv.map.datagram).cast(),
            (&raw mut sv.map.datagram_buf).cast(),
            array_len(&raw const sv.map.datagram_buf) as c_int,
        );
        sv.map.datagram.name = c"sv.datagram".as_ptr();
        SZ_Init(
            (&raw mut sv.map.reliable_datagram).cast(),
            (&raw mut sv.map.reliable_datagram_buf).cast(),
            array_len(&raw const sv.map.reliable_datagram_buf) as c_int,
        );
        sv.map.reliable_datagram.name = c"sv.reliable_datagram".as_ptr();
        // Start the signon list over: buffer 0 is the one being filled.
        sv.map.num_signon_buffers = 0;
        SZ_Init((&raw mut sv.map.signon).cast(), (&raw mut sv.map.signon_bufs).cast(), SIGNON_SIZE as c_int);
        sv.map.signon.name = c"sv.signon".as_ptr();
    }

    // SAFETY: the new array includes client and temporary slots. Re-read
    // the client pointer after EDICT_NUM, using the live client limit.
    unsafe {
        edicts::reserve_clients(
            &raw mut sv.map.num_edicts,
            max_temp_edicts.integer,
            || maxclients(),
            |i, ent| {
                let cl = client(i);
                (*cl).edict = ent.cast();
                (*cl).send_all_v = 1;
            },
        );
    }

    let mut i: c_int = 0;
    // SAFETY: read the live temporary count after each clear callback.
    while i < unsafe { max_temp_edicts.integer } {
        // SAFETY: the reserved range follows the world and player slots.
        // The clear leaves this slot's engine fields writable.
        unsafe {
            let ent = EDICT_NUM(i.wrapping_add(maxclients()).wrapping_add(1));
            ED_ClearEdict(ent);
            let ent = ent.cast::<Edict>();
            (*ent).free = 1;
            (*ent).freetime = -999.0;
        }
        i += 1;
    }

    // SAFETY: the host owns the new map. Both names are bounded by the
    // actual destination arrays; re-read the caller string after callbacks.
    unsafe {
        sv.map.state = SS_LOADING;
        sv.paused = 0;
        sv.time = 1.0;
        q_strlcpy((&raw mut sv.name).cast::<c_char>(), server, array_len(&raw const sv.name));
        q_snprintf(
            (&raw mut sv.map.modelname).cast::<c_char>(),
            array_len(&raw const sv.map.modelname),
            c"maps/%s.bsp".as_ptr(),
            server,
        );
    }

    // SAFETY: the model slot is writable and distinct from the terminated path.
    let model = unsafe { (&raw mut sv.map.worldmodel).cast::<*mut u8>() };
    // SAFETY: the checked loader publishes into the server's actual model slot.
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    unsafe { crate::vm_callback::status(Host_TryLoadModel((&raw mut sv.map.modelname).cast::<c_char>(), model))?; }
    // SAFETY: the legacy loader accepts the same path and may return null.
    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    unsafe { *model = Mod_ForName((&raw mut sv.map.modelname).cast::<c_char>(), 0); }
    // SAFETY: the host still owns the map after the load.
    if unsafe { worldmodel().is_null() } {
        // SAFETY: the path is terminated. Mark inactive after printing, as in C.
        unsafe {
            CON_Printf(
                normal,
                c"Couldn't spawn server %s\n".as_ptr(),
                (&raw mut sv.map.modelname).cast::<c_char>(),
            );
            sv.active = 0;
        }
        if !f.loading.is_null() {
            // SAFETY: this build supplies both the loading counters and the
            // plaque callback. End the plaque even on a missing map.
            unsafe {
                loading_done();
                crate::vm_callback::invoke((*f.loading).end)?;
            }
        }
        return Ok(());
    }
    // SAFETY: the model array reserves slot one for the loaded world.
    let models = unsafe {
        let models = (&raw mut sv.map.models).cast::<*mut u8>();
        *models.add(1) = worldmodel();
        models
    };

    // SAFETY: the published world owns the entity text. The filesystem
    // supplies a terminated game directory and mod_name bounds the copy.
    unsafe {
        SV_ParseWorldspawnSky();
        q_strlcpy(
            (&raw mut sv.map.mod_name).cast::<c_char>(),
            (&raw const fs_gamedir_nopath).cast(),
            array_len(&raw const sv.map.mod_name),
        );
    }

    // SAFETY: the new world is live and owns its interaction links.
    unsafe { SV_ClearWorld(); }

    // SAFETY: names, models and localmodels all have MAX_MODELS slots.
    // The dummy and world name are stable, and each callback re-reads the
    // current model count before selecting the next bounded local name.
    unsafe {
        let model_precache = (&raw mut sv.map.model_precache).cast::<*const c_char>();
        precache::seed(
            (&raw mut sv.map.sound_precache).cast(),
            model_precache,
            (&raw mut PRECACHE_DUMMY).cast(),
            (&raw mut sv.map.modelname).cast::<c_char>(),
        );
        precache::load_inline(
            model_precache, models, MAX_MODELS,
            |i| (&raw const server::localmodels[i]).cast(),
            || brush::numsubmodels(worldmodel()),
        );
    }

    // SAFETY: the server owns the current extended inventory.
    unsafe { sv.map.num_ex_items = 0; }
    // SAFETY: a previous callback may already have allocated the array.
    if unsafe { sv.map.ex_items.is_null() } {
        // SAFETY: hunk allocation returns space for all items or fails fatally.
        unsafe {
            sv.map.ex_items = Hunk_AllocName(
                MAX_ITEMS.wrapping_mul(core::mem::size_of::<Item>()) as c_int,
                c"ex_items".as_ptr(),
            ).cast();
        }
        let mut i: c_int = 0;
        while i < 15 {
            // SAFETY: the 15 default items fit MAX_ITEMS. Consume va's
            // transient string immediately into the fixed-size icon array.
            unsafe {
                sv.map.num_ex_items += 1;
                let item = sv.map.ex_items.add(i as usize);
                (*item).id = i + 1;
                q_strlcpy(
                    (&raw mut (*item).icon).cast(),
                    va(c"gfx/arti%02d.lmp".as_ptr(), i),
                    MAX_QPATH,
                );
            }
            i += 1;
        }
    }

    // SAFETY: inspect the current page pointer after the icon callbacks.
    if unsafe { sv.map.ex_inventory_pages.is_null() } {
        // SAFETY: the live client limit bounds the per-client page allocation.
        unsafe {
            sv.map.ex_inventory_pages = Hunk_AllocName(
                (maxclients().wrapping_mul(INVENTORY_PAGES) as usize)
                    .wrapping_mul(core::mem::size_of::<InventoryPage>()) as c_int,
                c"ex_pages".as_ptr(),
            ).cast();
        }
    }

    // Re-point every client that is still connected: Host_ClearMemory freed
    // the previous array and clients survive a changelevel (uhexen2-rutp).
    let mut i: c_int = 0;
    // SAFETY: the persistent client array and its limit are host-owned.
    while i < unsafe { maxclients() } {
        // SAFETY: i indexes a live client. Reacquire its pointer after
        // the page callback, with no borrow spanning that call.
        unsafe {
            if (*client(i)).active != 0 {
                (*client(i)).ex_inventory = SV_ClientInventoryPage(i);
            }
        }
        i += 1;
    }

    // SAFETY: edict zero is reserved and the VM-sized allocation includes
    // all entity_fields, including the H2 extensions after the fixed prefix.
    let ent = unsafe { EDICT_NUM(0).cast::<Edict>() };
    // SAFETY: clear only the allocated VM tail, not engine-owned fields.
    unsafe {
        let vars = (&raw mut (*ent).v).cast::<u8>();
        core::ptr::write_bytes(
            vars,
            0,
            (*progs).entity_fields.wrapping_mul(4) as usize,
        );
    }
    // SAFETY: the world edict and model are live. Each target layout
    // starts with the model's persistent name.
    unsafe {
        edicts::init_world(
            &raw mut (*ent).free,
            &raw mut (*ent).v.model,
            &raw mut (*ent).v.modelindex,
            &raw mut (*ent).v.solid,
            &raw mut (*ent).v.movetype,
            worldmodel().cast::<c_char>(),
        );
    }

    // SAFETY: the loaded VM bound the game-mode floats. Only randomclass
    // may be absent. The branch uses the integer but writes the float.
    unsafe {
        if coop.integer != 0 {
            *sv_globals.coop = coop.value;
        } else {
            *sv_globals.deathmatch = deathmatch.value;
        }
        if !sv_globals.randomclass.is_null() {
            *sv_globals.randomclass = randomclass.value;
        }
    }
    // SAFETY: both inputs are terminated in persistent server storage;
    // resolve each VM destination after registering the corresponding name.
    unsafe {
        *sv_globals.mapname = PR_SetEngineString((&raw mut sv.name).cast::<c_char>());
        *sv_globals.startspot = PR_SetEngineString((&raw mut sv.map.startspot).cast::<c_char>());
        *sv_globals.serverflags = svs.serverflags as c_float;
    }

    // SAFETY: UI state is live if present. The current model owns the
    // entity text; do not proceed to activation if either callback fails.
    unsafe {
        loading_step(5)?;
        crate::vm_call!(ED_LoadFromFile, ED_TryLoadFromFile, brush::entities(worldmodel()))?;
    }

    // SAFETY: the host owns the server state and frame clock through both
    // physics callbacks; activation closes precaching first.
    unsafe {
        sv.active = 1;
        edicts::activate_and_settle(
            &raw mut sv.map.state,
            SS_ACTIVE,
            &raw mut host_frametime,
            0.1,
            None,
            || physics_frame(),
        )?;
    }

    // SAFETY: the world has settled and the signon buffers are initialized.
    let error = unsafe { SvMain_TryCreateBaseline() };
    if !error.is_null() {
        // SAFETY: the baseline provider returned a live diagnostic string.
        return unsafe { crate::vm_callback::host_error(error) };
    }

    // SAFETY: signon reservation bounds the closed buffer count. The
    // harness also exercises the next slot, still inside the server object.
    let (total, buffers) = unsafe {
        let signon_size = (&raw const sv.map.signon_size).cast::<c_int>();
        let mut total: c_int = 0;
        let mut i: c_int = 0;
        while i < sv.map.num_signon_buffers {
            total = total.wrapping_add(*signon_size.offset(i as isize));
            i += 1;
        }
        total = total.wrapping_add(sv.map.signon.cursize);
        (total, (sv.map.num_signon_buffers).wrapping_add(1))
    };
    // SAFETY: the format takes three signed integers.
    unsafe {
        CON_Printf(
            devel,
            c"Signon: %d bytes in %d/%d buffers\n".as_ptr(),
            total,
            buffers,
            SIGNON_BUFFERS as c_int,
        );
    }

    // send serverinfo to all connected clients
    let mut i: c_int = 0;
    // SAFETY: the cursor starts at the host-owned client array.
    unsafe { host_client = svs.clients; }
    // SAFETY: re-read the live count after each serverinfo callback.
    while i < unsafe { maxclients() } {
        // SAFETY: the current cursor is in the array. Pass a raw pointer
        // so the host may mutate the client or redirect the cursor.
        unsafe {
            if (*host_client).active != 0 {
                SV_SendServerinfo(host_client);
            }
        }
        i += 1;
        // SAFETY: advance the live cursor, possibly to one past the array.
        unsafe { host_client = host_client.add(1); }
    }

    // SAFETY: the server owns the persistent flag and the static format
    // takes no arguments. Read the checklist flag after printing.
    unsafe {
        svs.changelevel_issued = 0;
        CON_Printf(devel, c"Server spawned.\n".as_ptr());
    }

    // SAFETY: the newly spawned map and census remain live for printing.
    if unsafe { sv.map.mapchecks.active != 0 } {
        // SAFETY: the completed map has its model and world edict.
        unsafe { print_map_checklist(); }
    }

    if !f.loading.is_null() {
        // SAFETY: client targets expose writable loading counters.
        unsafe { loading_done(); }
    }
    Ok(())
}

// --- test hooks for the differential harness ---------------------------------

/// SV_MapCheckThresh, for the harness.
///
/// # Safety
/// No engine state is accessed; the harness may pass any C integers.
#[no_mangle]
pub unsafe extern "C" fn SvMainSpawn_TestMapCheckThresh(current: c_int, target: c_int) -> c_int {
    map_check_thresh(current, target) as c_int
}

/// SV_MapCheckTitle, for the harness; `outsize` must be at least 1.
///
/// # Safety
/// `out` must be exclusively writable for `outsize` bytes. `src` must be
/// null or a readable C string disjoint from `out`.
#[no_mangle]
pub unsafe extern "C" fn SvMainSpawn_TestMapCheckTitle(
    out: *mut c_char,
    outsize: usize,
    src: *const c_char,
) {
    // SAFETY: the harness supplies the output capacity and exclusive buffer.
    let out = unsafe { core::slice::from_raw_parts_mut(out.cast::<u8>(), outsize) };
    // SAFETY: the input is disjoint and the harness always reserves a terminator.
    unsafe { map_check_title(out, src); }
}

/// SV_PrintMapChecklist, for the harness.
///
/// # Safety
/// The harness must install a complete current world, census, string
/// tables and console services, as for `print_map_checklist`.
#[no_mangle]
pub unsafe extern "C" fn SvMainSpawn_TestPrintMapChecklist() {
    // SAFETY: the harness supplies the same map state as a completed spawn.
    unsafe { print_map_checklist(); }
}
