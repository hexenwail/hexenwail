// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the hull selection of engine/hexen2/world.c and
// engine/hexenworld/server/world.c: the box hull (SV_InitBoxHull,
// SV_HullForBox) and SV_HullForEntity.  Phase 7 step 4, the second world.c
// slice (#455, #294); the first was world_trace.rs.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_HullForEntity picks the clipping hull a move tests against one entity:
// a brush model's own hull, chosen by the mover's size or its `hull` field,
// or a six-plane box built around a non-brush entity's bounds.  It is Hexen
// II's, not Quake's -- eight clip hulls and size rules for points, pentacles,
// half players, players and golems -- so the Quake port #455 borrows from
// has no counterpart, and this is a translation of the C alone.  The C originals moved
// verbatim into engine/rust/world_hull/tests/, the reference half of the
// differential harness. SV_ClipMoveToEntity lives in world_move.rs.
//
// THE TWO C ORIGINALS
//
// Beyond the fatal call (Sys_Error in hexen2, SV_Error in hexenworld, chosen
// by the archive's world_trace_hw feature as in world_trace.rs), HexenWorld's
// copy differs in behaviour twice, and the same feature selects its arm:
//
//   * hexen2 gives a mover of size[0] <= 8 the pentacle hull (4) when the
//     world entity's spawnflags has bit 0; hexenworld has no such rule;
//   * hexen2 zeroes the x and y of the offset for an FL_MONSTER mover;
//     hexenworld does not.
//
// LAYOUTS
//
// The structs this reads -- edict_t, entvars_t, qmodel_t, server_t -- are the
// target's own (see engine/rust/world_target.h): qmodel_t differs between the
// GL client, the software renderer and the dedicated servers, entvars_t
// between the protocols.  So the offsets come from engine/rust/world_target.c,
// which each target compiles with its own headers, and sv.models / sv.edicts
// are read through it at call time.
//
// FLOAT TO INT, WHERE C LEAVES IT UNDEFINED
//
// Four conversions -- the `hull` field minus one, the model index, the
// mover's flags and the world's spawnflags -- are undefined in C for NaN or a
// value outside int range.  That is reachable: spawnflags is a worldspawn
// key read with atof (h2shared/pr_edict.c), so a map can set it to 2^31.
// What the C then does depends on the target's conversion instruction, and
// the shipped targets use two:
//
//   * x86_64 (Linux, Windows): GCC and MinGW emit cvttss2si, which gives
//     INT_MIN for NaN and every out-of-range value -- a map with spawnflags
//     2147483648 has bit 0 clear;
//   * wasm32 (the web client): emscripten's clang emits i32.trunc_sat_f32_s,
//     which saturates (INT_MAX, bit 0 set) and gives 0 for NaN.
//
// So the conversion here is per architecture, cvt_c: the x86 rule on x86 and
// x86_64, Rust's `as` -- which saturates and gives 0 for NaN, exactly
// trunc_sat and aarch64's fcvtzs -- everywhere else.  Each target's port
// then picks the hull that target's C picked.
//
// Hull addressing preserves the C index and stride (including signed
// offsets); the engine must supply readable storage for the selected hull.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_int, CStr};

use crate::c_cast::cvt_c;
use crate::mathlib::Vec3;
use crate::movetypes::MOVETYPE_PUSH;
#[cfg(not(feature = "world_trace_hw"))]
use crate::world_consts::FL_MONSTER;
use crate::world_consts::SOLID_BSP;
use crate::world_trace::{BoxHull, Hull};

/// `_PRINT_NORMAL`, engine/h2shared/printsys.h: Con_Printf's flags.
use crate::print_flags::PRINT_NORMAL;

/// world_target.h's `world_target_facts_t`, field for field.
#[repr(C)]
pub struct WorldTargetFacts {
    pub edict_v: usize,
    pub v_solid: usize,
    pub v_movetype: usize,
    pub v_modelindex: usize,
    pub v_hull: usize,
    pub v_flags: usize,
    pub v_spawnflags: usize,
    pub v_origin: usize,
    pub v_mins: usize,
    pub v_maxs: usize,
    pub model_type: usize,
    pub model_hulls: usize,
    pub hull_size: usize,
    pub edict_free: usize,
    pub edict_area: usize,
    pub edict_num_leafs: usize,
    pub edict_leafnums: usize,
    pub v_touch: usize,
    pub v_absmin: usize,
    pub v_absmax: usize,
    pub v_angles: usize,
    pub node_contents: usize,
    pub node_plane: usize,
    pub node_children: usize,
    pub leaf_size: usize,
    pub model_mins: usize,
    pub model_maxs: usize,
    pub model_nodes: usize,
    pub model_leafs: usize,
    pub model_numleafs: usize,
    pub v_size: usize,
    pub v_owner: usize,
    pub v_classname: usize,
    pub v_enemy: usize,
    pub v_view_ofs: usize,
    pub v_groundentity: usize,
    pub v_ideal_yaw: usize,
    pub v_goalentity: usize,
    pub mod_brush: c_int,
    pub max_ent_leafs: c_int,
    pub area_depth: c_int,
    pub area_nodes: c_int,
    pub solid_ghost: c_int,
    pub fl_huntface: c_int,
    pub fl_noz: c_int,
    pub fl_set_trace: c_int,
}

extern "C" {
    static World_TargetFacts: WorldTargetFacts;
}
use crate::libc_ffi::{CON_Printf, World_SvModels};
#[cfg(any(not(feature = "world_trace_hw"), feature = "world_link", feature = "sv_user_hw"))]
use crate::libc_ffi::World_SvEdicts;

#[cfg(not(feature = "world_trace_hw"))]
use crate::libc_ffi::Sys_Error;

#[cfg(feature = "world_trace_hw")]
use crate::libc_ffi::SV_Error;

/// `X_Error ("<message>")`, X per target; the message has no conversions.
/// # Safety
/// `msg` must not contain printf conversions.
unsafe fn fatal(msg: &CStr) -> ! {
    // SAFETY: The caller supplies a conversion-free C string.
    #[cfg(not(feature = "world_trace_hw"))]
    unsafe { Sys_Error(msg.as_ptr()) }
    #[cfg(feature = "world_trace_hw")]
    unsafe { SV_Error(msg.as_ptr()) }
}

// --- the box hull ------------------------------------------------------------

// world.c's `static hull_t box_hull; static mclipnode_t box_clipnodes[6];
// static mplane_t box_planes[6];` -- zero until SV_InitBoxHull, as in C.
static mut BOX_HULL: Hull = Hull {
    clipnodes: core::ptr::null_mut(),
    planes: core::ptr::null_mut(),
    firstclipnode: 0,
    lastclipnode: 0,
    clip_mins: [0.0; 3],
    clip_maxs: [0.0; 3],
};
static mut BOX: BoxHull = BoxHull::EMPTY;

/// Called by SV_ClearWorld for the server's six-plane scratch hull.
///
/// # Safety
/// Run on the server thread, outside any query using the box hull.
#[no_mangle]
pub unsafe extern "C" fn SV_InitBoxHull() {
    let storage = &raw mut BOX;
    // SAFETY: The static box never moves and no trace is using it.
    let hull = unsafe { BoxHull::hull(storage) };
    // SAFETY: The server owns both scratch objects through initialization.
    unsafe {
        BOX_HULL = hull;
        BoxHull::init(storage);
    }
}

// --- field access through the target's facts ----------------------------------

/// # Safety
/// The linked target must provide the matching immutable C layout table
/// for the process lifetime.
#[inline(always)]
pub(crate) unsafe fn facts() -> &'static WorldTargetFacts {
    // SAFETY: World_TargetFacts is const and linked once per engine.
    unsafe { &World_TargetFacts }
}

/// `&ent->v.<member>`, as a float pointer.
///
/// # Safety
/// `ent` must address an edict in this target's layout and `member` must
/// be an offset into its entvars. The returned pointer borrows no fields.
#[inline(always)]
pub(crate) unsafe fn v(ent: *mut u8, member: usize) -> *mut f32 {
    // SAFETY: Both offsets are relative to the supplied edict allocation.
    unsafe { ent.add(facts().edict_v + member).cast::<f32>() }
}

/// # Safety
/// `ent` must be a readable edict in the current target's layout.
#[cfg(any(not(feature = "world_trace_hw"), feature = "world_link"))]
#[inline(always)]
pub(crate) unsafe fn flags(ent: *mut u8) -> c_int {
    // SAFETY: v_flags names one float in this edict.
    let value = unsafe { *v(ent, facts().v_flags) };
    cvt_c(value)
}

// Monster movement, pushers and players have different callback contracts.
// Share only access to the persistent slot, never a borrow of its occupant.
#[cfg(any(feature = "sv_move", feature = "sv_phys_push", feature = "sv_phys_walk"))]
pub(crate) mod slot {
    use super::{facts, v, Vec3};

    #[derive(Clone, Copy)]
    pub(crate) struct Slot(*mut u8);

    impl Slot {
        /// # Safety
        /// The server thread must own this initialized, writable edict and
        /// keep its slot and target layouts valid for every use, including
        /// after callbacks that can replace the contents.
        pub(crate) unsafe fn new(ent: *mut u8) -> Self {
            Self(ent)
        }

        #[cfg(any(feature = "sv_phys_push", feature = "sv_phys_walk"))]
        pub(crate) fn pointer(self) -> *mut u8 {
            self.0
        }

        pub(crate) fn set_origin(self, origin: Vec3) {
            // SAFETY: origin is an aligned, writable three-float vector.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() = origin }
        }

        #[cfg(any(feature = "sv_move", feature = "sv_phys_push"))]
        pub(crate) fn bounds(self) -> crate::world_area::tree::Bounds {
            // SAFETY: copy both absolute bounds from the current occupant.
            unsafe { crate::world_area::abs_bounds(self.0) }
        }
    }

    // The standalone HW client sweep only writes the traced origin.
    #[cfg(any(feature = "sv_move", feature = "sv_phys_push", not(feature = "world_trace_hw")))]
    impl Slot {
        pub(crate) fn origin(self) -> Vec3 {
            // SAFETY: the target supplies an aligned origin vector.
            unsafe { *v(self.0, facts().v_origin).cast::<Vec3>() }
        }

        pub(crate) fn flags(self) -> super::c_int {
            // SAFETY: read through the target's float-to-int conversion.
            unsafe { super::flags(self.0) }
        }

        pub(crate) fn set_flags(self, bits: super::c_int) {
            // SAFETY: the server stores the flags in a writable float.
            unsafe { *v(self.0, facts().v_flags) = bits as f32 }
        }

        pub(crate) fn clear_ground(self) -> bool {
            use crate::world_consts::FL_ONGROUND;
            let bits = self.flags();
            self.set_flags(bits & !FL_ONGROUND);
            bits & FL_ONGROUND != 0
        }
    }
}

/// # Safety
/// `ent` must be a live BSP edict whose model index selects a readable
/// slot in the active server's model table. The slot may contain null.
#[inline]
pub(crate) unsafe fn brush_model(ent: *mut u8) -> *mut u8 {
    // SAFETY: read the target's float field and index the table as C does.
    let index = cvt_c(unsafe { *v(ent, facts().v_modelindex) });
    unsafe { *World_SvModels().wrapping_offset(index as isize) }
}

/// Worldspawn is the first edict, hence byte offset zero in QuakeC.
#[cfg(any(feature = "sv_move", feature = "sv_phys"))]
pub(crate) const PROG_WORLD: c_int = 0;

/// QuakeC entity references are signed byte offsets, not edict indices.
///
/// # Safety
/// Call on the server thread with an installed edict arena.
#[cfg(any(feature = "world_link", feature = "sv_user_hw"))]
#[inline(always)]
pub(crate) unsafe fn edict_to_prog(e: *mut u8) -> c_int {
    // SAFETY: World_SvEdicts returns the current arena base.
    let base = unsafe { World_SvEdicts() };
    crate::edict_offset(base, e)
}

/// # Safety
/// Call on the server thread with an installed edict arena. The caller
/// must validate the resulting edict before accessing it.
#[cfg(feature = "world_move")]
#[inline(always)]
pub(crate) unsafe fn prog_to_edict(e: c_int) -> *mut u8 {
    // SAFETY: Obtain the active arena base; do not dereference the result.
    let base = unsafe { World_SvEdicts() };
    base.wrapping_offset(e as isize)
}

mod selection {
    #![forbid(unsafe_code)]

    use super::{c_int, cvt_c, Hull, Vec3};

    pub(super) fn brush(
        hull_field: f32, mins: Vec3, maxs: Vec3,
        hulls: impl Fn(c_int) -> *mut Hull,
        #[cfg(not(feature = "world_trace_hw"))] spawnflags: impl FnOnce() -> c_int,
        invalid: impl FnOnce(c_int),
    ) -> *mut Hull {
        if hull_field != 0.0 {
            let idx = cvt_c(hull_field - 1.0);
            let h = hulls(idx);
            // Keep C's null-address fallback even for a wrapping index.
            if h.is_null() {
                invalid(idx);
                return hulls(0);
            }
            return h;
        }

        let size: Vec3 = core::array::from_fn(|i| maxs[i] - mins[i]);
        #[cfg(not(feature = "world_trace_hw"))]
        let pentacles = || size[0] <= 8.0 && (spawnflags() & 1) != 0;
        #[cfg(feature = "world_trace_hw")]
        let pentacles = || false;
        if size[0] < 3.0 {
            hulls(0) // Point
        } else if pentacles() {
            hulls(4) // Pentacles (hexen2 only)
        } else if size[0] <= 32.0 && size[2] <= 28.0 {
            hulls(3) // Half Player
        } else if size[0] <= 32.0 {
            hulls(1) // Full Player
        } else {
            hulls(5) // Golem
        }
    }

    // Read inputs lazily, interleaved with output writes as in VectorSubtract
    // and VectorAdd. The C ABI permits overlapping input and output vectors.
    pub(super) fn center(
        clip_min: impl Fn(usize) -> f32, min: impl Fn(usize) -> f32,
        origin: impl Fn(usize) -> f32, offset: impl Fn(usize) -> f32,
        store: impl Fn(usize, f32),
        #[cfg(not(feature = "world_trace_hw"))] monster: impl FnOnce() -> bool,
    ) {
        for i in 0..3 {
            store(i, clip_min(i) - min(i));
        }
        #[cfg(not(feature = "world_trace_hw"))]
        if monster() && (offset(0) != 0.0 || offset(1) != 0.0) {
            store(0, 0.0);
            store(1, 0.0);
        }
        for i in 0..3 {
            store(i, offset(i) + origin(i));
        }
    }
}

/// `hull_t *SV_HullForEntity (edict_t *ent, vec3_t mins, vec3_t maxs,
/// vec3_t offset, edict_t *move_ent)`.
///
/// Static in both C files.  Its one live caller, SV_ClipMoveToEntity, was C
/// when this was ported and is now world_move.rs; it stays exported and
/// declared in h2shared/world.h. Statement order, and the order of the
/// Vector macros' element writes, are the C's: `offset` is written before
/// `mins`'s later elements are read, which matters only to a caller that
/// aliases them, and that caller then sees what the C gave it.
///
/// # Safety
/// Run on the server thread with valid target facts, live edicts, models
/// and initialized scratch storage. `mins` and `maxs` must be readable
/// vec3s, `offset` writable. For a brush, `move_ent` must be readable and
/// model and hull indices must address their respective storage. Finish
/// using a returned box before another query updates it.
#[no_mangle]
pub unsafe extern "C" fn SV_HullForEntity(
    ent: *mut u8,
    mins: *const f32,
    maxs: *const f32,
    offset: *mut f32,
    move_ent: *mut u8,
) -> *mut Hull {
    // SAFETY: Both fields belong to the supplied edict's target layout.
    let f = unsafe { facts() };
    let (solid, origin) = unsafe { (*v(ent, f.v_solid), v(ent, f.v_origin)) };
    if solid != SOLID_BSP {
        // SAFETY: All inputs are vec3s; the server thread owns the box.
        unsafe {
            BoxHull::expand(
                &raw mut BOX,
                *v(ent, f.v_mins).cast::<Vec3>(), *v(ent, f.v_maxs).cast::<Vec3>(),
                *mins.cast::<Vec3>(), *maxs.cast::<Vec3>(),
            );
        }
        for i in 0..3 {
            // SAFETY: Copy one component at a time to preserve alias order.
            unsafe { *offset.add(i) = *origin.add(i) };
        }
        return &raw mut BOX_HULL;
    }

    // SAFETY: v_movetype and v_modelindex are scalar fields on this edict.
    if unsafe { *v(ent, f.v_movetype) } != MOVETYPE_PUSH as f32 {
        // SAFETY: Literal with no conversions.
        unsafe { fatal(c"SOLID_BSP without MOVETYPE_PUSH") };
    }
    // SAFETY: The brush's index selects a slot in the live model table.
    let model = unsafe { brush_model(ent) };
    // SAFETY: A non-null slot holds a model with the target's type field.
    if model.is_null() || unsafe { *model.add(f.model_type).cast::<c_int>() } != f.mod_brush {
        // SAFETY: Literal with no conversions.
        unsafe { fatal(c"SOLID_BSP with a non bsp model") };
    }

    // SAFETY: The mover and its bounds are live. No writes have occurred.
    let (field, lo, hi) = unsafe { (*v(move_ent, f.v_hull), *mins.cast::<Vec3>(), *maxs.cast::<Vec3>()) };
    let base = model.wrapping_add(f.model_hulls);
    let hull = selection::brush(
        field, lo, hi,
        |i| base.wrapping_offset((i as isize).wrapping_mul(f.hull_size as isize)).cast(),
        #[cfg(not(feature = "world_trace_hw"))]
        // SAFETY: The first installed edict is worldspawn.
        || cvt_c(unsafe { *v(World_SvEdicts(), f.v_spawnflags) }),
        // SAFETY: The format expects one promoted int.
        |idx| unsafe { CON_Printf(PRINT_NORMAL, c"ERROR: hull %d is null.\n".as_ptr(), idx) },
    );

    // SAFETY: Selection addresses a live hull. center uses only axes
    // 0..3 and reads each offset component only after initializing it.
    selection::center(
        |i| unsafe { (*hull).clip_mins[i] },
        |i| unsafe { *mins.add(i) },
        |i| unsafe { *origin.add(i) },
        |i| unsafe { *offset.add(i) },
        |i, x| unsafe { *offset.add(i) = x },
        #[cfg(not(feature = "world_trace_hw"))]
        || (unsafe { flags(move_ent) } & FL_MONSTER) != 0,
    );
    hull
}

// --- ABI cross-check surface (scripts/check-rust-abi.sh) ----------------------

#[no_mangle]
pub extern "C" fn WorldTargetFacts_sizeof() -> usize {
    core::mem::size_of::<WorldTargetFacts>()
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_hull_size() -> usize {
    core::mem::offset_of!(WorldTargetFacts, hull_size)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_mod_brush() -> usize {
    core::mem::offset_of!(WorldTargetFacts, mod_brush)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_model_leafs() -> usize {
    core::mem::offset_of!(WorldTargetFacts, model_leafs)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_model_numleafs() -> usize {
    core::mem::offset_of!(WorldTargetFacts, model_numleafs)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_area_nodes() -> usize {
    core::mem::offset_of!(WorldTargetFacts, area_nodes)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_v_classname() -> usize {
    core::mem::offset_of!(WorldTargetFacts, v_classname)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_solid_ghost() -> usize {
    core::mem::offset_of!(WorldTargetFacts, solid_ghost)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_v_goalentity() -> usize {
    core::mem::offset_of!(WorldTargetFacts, v_goalentity)
}
#[no_mangle]
pub extern "C" fn WorldTargetFacts_offsetof_fl_set_trace() -> usize {
    core::mem::offset_of!(WorldTargetFacts, fl_set_trace)
}
