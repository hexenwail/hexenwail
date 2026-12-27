// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the hull-trace core of engine/hexen2/world.c and
// engine/hexenworld/server/world.c: SV_HullPointContents and
// SV_RecursiveHullCheck.  Phase 7, step 4 of #294; the first slice of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Adapted from quake-srp: https://github.com/terrapapagalli1516/quake-srp/blob/f3f372bc0779199f2bffc7b77b0dd081edd6624a/quake-rs/src/world.rs
//
// Every collision query in the engine ends here: SV_Move, droptofloor, the
// monster step checks, the chase camera (chase.rs) and the client's
// view-blend probe (hexen2/cl_main.c) all walk a hull_t's clipnode tree
// through these two functions. HW player traces use the same walk with
// single-precision oblique planes. The two server oracles live in
// engine/rust/world_trace/tests/; prediction is checked against pmovetst.c.
//
// WHAT CAME FROM QUAKE-SRP, AND WHAT DID NOT
//
// quake-srp ports WinQuake's version of these functions.  Taken from it: the
// shape of the port -- an iterative point walk beside a recursive trace, the
// distance helper both share -- and the observation that the slanted-plane
// distance must be summed in double, which this engine's C already says
// outright with DotProductDBL.  The trace's two tail calls are a loop here,
// after the C's `goto loc0`; quake-srp writes them as recursion.  Deliberately
// NOT taken, because quake-srp chose to be total where this engine's C is not,
// and parity with the C is the contract here (#61, rule 1):
//
//   * a bad node number is Sys_Error (SV_Error in HexenWorld), not "solid";
//   * there is no recursion depth guard: the C has none, and a cyclic hull
//     overflows the stack in both;
//   * `frac -= 0.1` subtracts the DOUBLE 0.1 and rounds back to float, as C's
//     float-minus-double-literal does; quake-srp subtracts 0.1f32, which is a
//     different number and can land the backed-up point a bit apart;
//   * the crosspoint fraction is computed in double for the same reason:
//     DIST_EPSILON is the double literal (0.03125), so
//     `(t1 + DIST_EPSILON)/(t1-t2)` is a double division rounded once;
//   * the clamp is the C's `if (frac < 0) ... else if (frac > 1)`, not
//     f32::clamp, and there is no zero-denominator escape: t1 == t2 cannot
//     reach the split (both signs would match), and a NaN t1 or t2 takes the
//     C's path through it.  (A NaN frac in the backup loop is the exception;
//     see NaN below.)
//
// THE TWO C ORIGINALS
//
// Hexen II's and HexenWorld's copies differ in three places, and only one of
// them is behaviour:
//
//   * the fatal call: Sys_Error in hexen2, SV_Error in hexenworld/server.
//     SV_Error exists only in hwsv, so the name is chosen by the archive's
//     feature set (#233): `world_trace_hw` is in hwsv's set alone;
//   * hexen2 computes the backed-up midpoint through WackyBugFixer, a helper
//     taking frac by pointer, where hexenworld writes the same expression
//     inline.  The name says why it existed: forcing frac through memory
//     rounded it to float on x87.  On every target this engine builds for,
//     float arithmetic is IEEE single already, and the expression is the same;
//   * the backup loop is `while (1) { if (!solid) break; ... }` in one and
//     `while (solid) { ... }` in the other -- the same loop.
//
// The differential harness compiles BOTH originals and holds this one module
// to each, with the error name each target links.
//
// FLOATING POINT AND THE SHIPPED C
//
// Every engine target compiles its C with -ffast-math (engine/CMakeLists.txt).
// That licenses the compiler to reassociate floating-point arithmetic and to
// assume no NaN or infinity reaches a comparison, so the C as it shipped has
// no single defined result: GCC on x86_64 regroups DotProductDBL as
// (n0*p0 + n1*p1) + (n2*p2 - dist), clang and emscripten are free to choose
// otherwise, and a plane whose normal has a component below the double
// rounding window of the others then sees a point land on a different side.
// This module computes what the C SOURCE says, in IEEE single and double, and
// that is the contract the harness holds it to, against the C original built
// without -ffast-math:
//
//   * for any input -- finite, near overflow, NaN, infinite -- wherever the
//     source's IEEE behaviour returns, the same result byte for byte (a
//     NaN's payload and sign aside: IEEE leaves them unspecified);
//   * the port always returns (see NaN below).
//
// The engine-flags build is compared as well, and its differences counted,
// not enforced.  They are real but rare: GCC's regrouping moves the last bits
// of the double sum, and where a slanted plane's distance nearly cancels --
// a qbsp face slightly off axial, millions of units out, crossed a few units
// above it -- t1/t2 round differently and the fraction moves.  A review's
// targeted probe, not re-measured by the gate, put that at 0.02% of such
// crossings, relative difference up to 1.4e-4.  On a sub-ulp normal
// component a point can land on the other side.  The harness prints how
// often it sees each, phase by phase: in the gate's run, nothing in the
// main phase, one trace in the cancellation phase, and in the timed phase,
// the only one with sub-ulp normals and NaN, tens of traces and a couple of
// point contents, plus in the Hexen II run a few hangs of its own.  Those are differences
// between the C source and one compiler's reading of it; this port takes the
// source.  What the shipped engine actually does with real
// maps is checked end to end instead: h2ded's spawn-time state on demo1-3
// against origin/master's C was byte-identical.
//
// NaN.  With a NaN frac, the C source's backup loop never ends: `frac < 0` is
// false for NaN, mid stays NaN, and the point walk keeps finding SOLID.  A
// NaN frac needs no NaN input: finite coordinates near overflow give
// t1 = inf, t2 = -inf and inf/inf.  The IEEE build hangs there, and the
// engine's -ffast-math build hangs on some trees and not others, depending on
// how the compiler lowered that `<`.  A
// hung server is never the behaviour anyone wants from a mod's NaN origin, so
// the port's loop exit is `!(frac >= 0)`: identical for every finite frac, and
// for NaN it takes the "backup past 0" exit.  That is the one place this
// module departs from the C source, and the only inputs it changes are ones
// where the source never returns.
//
// 32-bit x86.  No shipped target is i686 (the Windows builds are
// x86_64-w64-mingw32), but CMake would map one.  A C build there could use
// x87 -- the hazard hexen2's WackyBugFixer was written against -- and round
// differently from the SSE2 arithmetic Rust's i686 targets use.
//
// The arithmetic is written operation for operation as the C evaluates it,
// with C's usual arithmetic conversions spelled out (`as f64` where C
// promotes a float to double, `as f32` where it assigns back).  Rust never
// contracts a*b+c into a fused multiply-add; C may, where the target has FMA
// and the compiler is allowed to (GCC defaults to -ffp-contract=fast on
// aarch64).  This engine passes no -ffp-contract flag, so an aarch64 C build
// could round a trace differently in the last place where the Rust cannot.
// The mathlib port carries the same exposure; the harness runs on x86_64,
// where neither side fuses.

use core::ffi::{c_char, c_int, c_uint, CStr};

use crate::mathlib::{MPlane, Vec3};

/// `CONTENTS_EMPTY` / `CONTENTS_SOLID` from common/bspfile.h.  Every other
/// negative number is "some liquid" to the trace: inwater.
pub(crate) const CONTENTS_EMPTY: c_int = -1;
pub(crate) const CONTENTS_SOLID: c_int = -2;
#[cfg(any(feature = "world_move", feature = "pmove"))]
pub(crate) const CONTENTS_WATER: c_int = -3;

/// `#define DIST_EPSILON (0.03125)` -- a double, in both quakedef.h files.
pub(crate) const DIST_EPSILON: f64 = 0.03125;

/// `_PRINT_DEVEL`, engine/h2shared/printsys.h: what the Con_DPrintf macro
/// passes as CON_Printf's first argument.
const PRINT_DEVEL: c_uint = 2;

/// `mclipnode_t`.  ENABLE_BSP2 is always defined (engine/h2shared/h2config.h),
/// so in every model header -- gl_model.h, model.h, sv_model.h -- this is
/// `dclipnode2_t` from common/bspfile.h: int children, not short.
#[repr(C)]
pub struct MClipNode {
    pub planenum: c_int,
    pub children: [c_int; 2],
}

/// `hull_t`, identical in gl_model.h, model.h and sv_model.h ("if this is
/// changed, it must be changed in asm_i386.h too").
#[repr(C)]
pub struct Hull {
    pub clipnodes: *mut MClipNode,
    pub planes: *mut MPlane,
    pub firstclipnode: c_int,
    pub lastclipnode: c_int,
    pub clip_mins: Vec3,
    pub clip_maxs: Vec3,
}

// Each subsystem owns its own scratch hull. The integrated client can use
// both server collision and HW prediction; neither may overwrite the other.
#[cfg(any(feature = "world_hull", feature = "pmovetst"))]
pub(crate) struct BoxHull {
    nodes: [MClipNode; 6],
    planes: [MPlane; 6],
}

#[cfg(any(feature = "world_hull", feature = "pmovetst"))]
impl BoxHull {
    pub const EMPTY: Self = Self {
        nodes: [const { MClipNode { planenum: 0, children: [0; 2] } }; 6],
        planes: [const {
            MPlane { normal: [0.0; 3], dist: 0.0, r#type: 0, signbits: 0, pad: [0; 2] }
        }; 6],
    };

    // Storage must be static; the hull is retained across queries.
    pub const unsafe fn hull(storage: *mut Self) -> Hull {
        Hull {
            clipnodes: (&raw mut (*storage).nodes).cast(),
            planes: (&raw mut (*storage).planes).cast(),
            firstclipnode: 0,
            lastclipnode: 5,
            clip_mins: [0.0; 3],
            clip_maxs: [0.0; 3],
        }
    }

    // Keep using raw pointers: the Hull retains pointers into both arrays.
    pub unsafe fn init(storage: *mut Self) {
        for i in 0..6 {
            let side = i & 1;
            (*storage).nodes[i].planenum = i as c_int;
            (*storage).nodes[i].children[side] = CONTENTS_EMPTY;
            (*storage).nodes[i].children[side ^ 1] = if i == 5 { CONTENTS_SOLID } else { (i + 1) as c_int };
            (*storage).planes[i].r#type = (i / 2) as u8;
            (*storage).planes[i].normal[i / 2] = 1.0;
        }
    }

    pub unsafe fn expand(storage: *mut Self, mins: Vec3, maxs: Vec3, mover_mins: Vec3, mover_maxs: Vec3) {
        for i in 0..3 {
            (*storage).planes[2 * i].dist = maxs[i] - mover_mins[i];
            (*storage).planes[2 * i + 1].dist = mins[i] - mover_maxs[i];
        }
    }
}

/// `plane_t`, world.h: the trace's impact plane (no type/signbits).
#[repr(C)]
pub struct TracePlane {
    pub normal: Vec3,
    pub dist: f32,
}

/// `trace_t`, identical in engine/hexen2/world.h and
/// engine/hexenworld/server/world.h. pmtrace_t substitutes a physent index
/// for the edict pointer; the shared walk never reads or writes that field.
#[repr(C)]
pub struct Trace<E = *mut core::ffi::c_void> {
    pub allsolid: c_int,
    pub startsolid: c_int,
    pub inopen: c_int,
    pub inwater: c_int,
    pub fraction: f32,
    pub endpos: Vec3,
    pub plane: TracePlane,
    pub ent: E,
}

#[cfg(any(feature = "world_move", feature = "pmovetst"))]
impl<E> Trace<E> {
    // A hull starts solid until the walk finds open space. The caller seeds
    // the world endpoint and chooses the entity representation.
    #[inline]
    pub(crate) fn sweep(endpos: Vec3, ent: E) -> Self {
        Self {
            allsolid: 1,
            startsolid: 0,
            inopen: 0,
            inwater: 0,
            fraction: 1.0,
            endpos,
            plane: TracePlane { normal: [0.0; 3], dist: 0.0 },
            ent,
        }
    }

    #[inline]
    pub(crate) fn rotate_impact(&mut self, angles: Option<Vec3>) {
        if self.fraction == 1.0 {
            return;
        }
        if let Some(angles) = angles {
            let rotate = crate::movement::rotation(angles.map(|x| -x));
            self.endpos = rotate(self.endpos);
            self.plane.normal = rotate(self.plane.normal);
        }
    }
}

extern "C" {
    /// The real function behind Con_DPrintf, in every target.
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

#[cfg(not(feature = "world_trace_hw"))]
extern "C" {
    /// engine/h2shared/sys.h, FUNC_NORETURN.  What hexen2/world.c calls.
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

#[cfg(feature = "world_trace_hw")]
extern "C" {
    /// engine/hexenworld/server/host.h, FUNC_NORETURN.  What
    /// hexenworld/server/world.c calls; hwsv alone defines it.
    fn SV_Error(fmt: *const c_char, ...) -> !;
}

// Static dispatch keeps precision, the trace ABI and fatal diagnostics tied
// to the caller. hwsv itself needs both policies, not just world_trace_hw.
pub(crate) trait HullQuery {
    type Entity;
    const POINT: &'static CStr;
    const TRACE: &'static CStr;
    unsafe fn bad_node(func: *const c_char) -> !;
    fn oblique(plane: &MPlane, p: &Vec3) -> f32;
}

struct World;

impl HullQuery for World {
    type Entity = *mut core::ffi::c_void;
    const POINT: &'static CStr = c"SV_HullPointContents";
    const TRACE: &'static CStr = c"SV_RecursiveHullCheck";

    unsafe fn bad_node(func: *const c_char) -> ! {
        #[cfg(not(feature = "world_trace_hw"))]
        Sys_Error(c"%s: bad node number".as_ptr(), func);
        #[cfg(feature = "world_trace_hw")]
        SV_Error(c"%s: bad node number".as_ptr(), func);
    }

    // DotProductDBL subtracts dist before rounding the result to float.
    #[inline]
    fn oblique(plane: &MPlane, p: &Vec3) -> f32 {
        let n = &plane.normal;
        let dot = n[0] as f64 * p[0] as f64
            + n[1] as f64 * p[1] as f64
            + n[2] as f64 * p[2] as f64;
        (dot - plane.dist as f64) as f32
    }
}

#[inline(always)]
unsafe fn plane_dist<Q: HullQuery>(plane: *const MPlane, p: *const f32) -> f32 {
    let axis = (*plane).r#type as usize;
    if axis < 3 {
        *p.add(axis) - (*plane).dist
    } else {
        Q::oblique(&*plane, &*p.cast())
    }
}

#[inline(always)]
unsafe fn split<Q: HullQuery>(hull: *const Hull, num: c_int, caller: &CStr) -> (*const MClipNode, *const MPlane) {
    if num < (*hull).firstclipnode || num > (*hull).lastclipnode {
        Q::bad_node(caller.as_ptr());
    }
    let node = (*hull).clipnodes.add(num as usize);
    (node, (*hull).planes.offset((*node).planenum as isize))
}

/// `int SV_HullPointContents (hull_t *hull, int num, vec3_t p)`.
///
/// Static in both C files, and so never exported before.  It was exported for
/// world.c's other callers, then C: SV_PointContents, now world_move.rs.
/// SV_TruePointContents (only under QUAKE2) and HexenWorld's
/// SV_TestPlayerPosition (under `#if 0`) call it too, in no build.
/// hexen2/world.h declared it only behind the dead id386 arm and
/// hexenworld/server/world.h not at all; both now declare it unconditionally.
#[no_mangle]
pub unsafe extern "C" fn SV_HullPointContents(hull: *mut Hull, num: c_int, p: *mut f32) -> c_int {
    contents::<World>(hull, num, p, World::POINT)
}

#[inline]
pub(crate) unsafe fn contents<Q: HullQuery>(hull: *const Hull, mut num: c_int, p: *const f32, caller: &CStr) -> c_int {
    while num >= 0 {
        let (node, plane) = split::<Q>(hull, num, caller);
        // Keep the branch for coherent runs through the same BSP (#1561).
        if plane_dist::<Q>(plane, p) < 0.0 {
            num = (*node).children[1];
        } else {
            num = (*node).children[0];
        }
    }

    num
}

// The far side needs a point-contents test before tracing the remaining
// segment. Descend their common path just once. At the first split, test
// only the midpoint's child and let the trace resume at that split.
unsafe fn far_start<Q: HullQuery>(hull: *const Hull, mut num: c_int, mid: *const f32, end: *const f32) -> c_int {
    while num >= 0 {
        let (node, plane) = split::<Q>(hull, num, Q::POINT);
        let a = plane_dist::<Q>(plane, mid);
        let b = plane_dist::<Q>(plane, end);
        if a >= 0.0 && b >= 0.0 {
            num = (*node).children[0];
        } else if a < 0.0 && b < 0.0 {
            num = (*node).children[1];
        } else {
            let child = (*node).children[(a < 0.0) as usize];
            if contents::<Q>(hull, child, mid, Q::POINT) == CONTENTS_SOLID {
                return CONTENTS_SOLID;
            }
            break;
        }
    }
    num
}

/// `qboolean SV_RecursiveHullCheck (hull_t *hull, int num, float p1f,
/// float p2f, vec3_t p1, vec3_t p2, trace_t *trace)`.
///
/// Returns 1 while the move is still clear, 0 once it has been clipped.
/// The near half recurses; the far half resumes with the split midpoint.
#[no_mangle]
pub unsafe extern "C" fn SV_RecursiveHullCheck(
    hull: *mut Hull,
    num: c_int,
    p1f: f32,
    p2f: f32,
    p1: *mut f32,
    p2: *mut f32,
    trace: *mut Trace,
) -> c_int {
    hull_check::<World>(hull, num, p1f, p2f, p1, p2, trace)
}

pub(crate) unsafe fn hull_check<Q: HullQuery>(
    hull: *const Hull,
    mut num: c_int,
    mut p1f: f32,
    p2f: f32,
    mut p1: *const f32,
    p2: *const f32,
    trace: *mut Trace<Q::Entity>,
) -> c_int {
    // Only near splits need a stack frame. Keep the far segment's new
    // start separate from the midpoint being computed on the next split.
    let mut from: Vec3;
    loop {
        // check for empty
        if num < 0 {
            if num != CONTENTS_SOLID {
                (*trace).allsolid = 0;
                if num == CONTENTS_EMPTY {
                    (*trace).inopen = 1;
                } else {
                    (*trace).inwater = 1;
                }
            } else {
                (*trace).startsolid = 1;
            }
            return 1; // empty
        }

        let (node, plane) = split::<Q>(hull, num, Q::TRACE);
        let t1 = plane_dist::<Q>(plane, p1);
        let t2 = plane_dist::<Q>(plane, p2);

        if t1 >= 0.0 && t2 >= 0.0 {
            num = (*node).children[0];
            continue;
        }
        if t1 < 0.0 && t2 < 0.0 {
            num = (*node).children[1];
            continue;
        }

        // put the crosspoint DIST_EPSILON pixels on the near side.  side is
        // `(t1 < 0)`; the numerator is float +/- the double DIST_EPSILON, the
        // denominator the float t1-t2 promoted, and the quotient rounds once.
        let side: usize = (t1 < 0.0) as usize;
        let mut frac: f32 = if side != 0 {
            ((t1 as f64 + DIST_EPSILON) / (t1 - t2) as f64) as f32
        } else {
            ((t1 as f64 - DIST_EPSILON) / (t1 - t2) as f64) as f32
        };
        if frac < 0.0 {
            frac = 0.0;
        } else if frac > 1.0 {
            frac = 1.0;
        }

        let mut midf: f32 = p1f + (p2f - p1f) * frac;
        let mut mid: Vec3 = [0.0; 3];
        for i in 0..3 {
            mid[i] = *p1.add(i) + frac * (*p2.add(i) - *p1.add(i));
        }

        // move up to the node
        if hull_check::<Q>(hull, (*node).children[side], p1f, midf, p1, mid.as_ptr(), trace) == 0 {
            return 0;
        }

        // (PARANOID's mid-in-solid check is compiled out in both originals.)

        let far = far_start::<Q>(hull, (*node).children[side ^ 1], mid.as_ptr(), p2);
        if far != CONTENTS_SOLID {
            num = far;
            p1f = midf;
            from = mid;
            p1 = from.as_ptr();
            continue;
        }

        if (*trace).allsolid != 0 {
            return 0; // never got out of the solid area
        }

        // the other side of the node is solid, this is the impact point
        if side == 0 {
            (*trace).plane.normal = (*plane).normal;
            (*trace).plane.dist = (*plane).dist;
        } else {
            let n = (*plane).normal;
            (*trace).plane.normal = [-n[0], -n[1], -n[2]];
            (*trace).plane.dist = -(*plane).dist;
        }

        // "shouldn't really happen, but does occasionally"
        while contents::<Q>(hull, (*hull).firstclipnode, mid.as_ptr(), Q::POINT) == CONTENTS_SOLID {
            // float -= double literal: promote, subtract 0.1 (double), round.
            frac = (frac as f64 - 0.1) as f32;
            // The C's `if (frac < 0)`, written so a NaN frac takes the exit.
            // For every finite frac the two are the same test.  For NaN the
            // C's never fires, and since mid is then NaN in every component
            // the point walk below takes the same path to SOLID each time:
            // the C spins forever.  This is the port's one deliberate
            // departure from the C source -- see "NaN" in the header.
            if !(frac >= 0.0) {
                (*trace).fraction = midf;
                (*trace).endpos = mid;
                CON_Printf(PRINT_DEVEL, c"backup past 0\n".as_ptr());
                return 0;
            }
            midf = p1f + (p2f - p1f) * frac;
            for i in 0..3 {
                mid[i] = *p1.add(i) + frac * (*p2.add(i) - *p1.add(i));
            }
        }

        (*trace).fraction = midf;
        (*trace).endpos = mid;

        return 0;
    }
}

// --- ABI cross-check surface (scripts/check-rust-abi.sh) --------------------

#[no_mangle]
pub extern "C" fn WorldMClipNode_sizeof() -> usize {
    core::mem::size_of::<MClipNode>()
}
#[no_mangle]
pub extern "C" fn WorldMClipNode_offsetof_planenum() -> usize {
    core::mem::offset_of!(MClipNode, planenum)
}
#[no_mangle]
pub extern "C" fn WorldMClipNode_offsetof_children() -> usize {
    core::mem::offset_of!(MClipNode, children)
}

#[no_mangle]
pub extern "C" fn WorldHull_sizeof() -> usize {
    core::mem::size_of::<Hull>()
}
#[no_mangle]
pub extern "C" fn WorldHull_alignof() -> usize {
    core::mem::align_of::<Hull>()
}
#[no_mangle]
pub extern "C" fn WorldHull_offsetof_clipnodes() -> usize {
    core::mem::offset_of!(Hull, clipnodes)
}
#[no_mangle]
pub extern "C" fn WorldHull_offsetof_planes() -> usize {
    core::mem::offset_of!(Hull, planes)
}
#[no_mangle]
pub extern "C" fn WorldHull_offsetof_firstclipnode() -> usize {
    core::mem::offset_of!(Hull, firstclipnode)
}
#[no_mangle]
pub extern "C" fn WorldHull_offsetof_lastclipnode() -> usize {
    core::mem::offset_of!(Hull, lastclipnode)
}
#[no_mangle]
pub extern "C" fn WorldHull_offsetof_clip_mins() -> usize {
    core::mem::offset_of!(Hull, clip_mins)
}
#[no_mangle]
pub extern "C" fn WorldHull_offsetof_clip_maxs() -> usize {
    core::mem::offset_of!(Hull, clip_maxs)
}

#[no_mangle]
pub extern "C" fn WorldTrace_sizeof() -> usize {
    core::mem::size_of::<Trace>()
}
#[no_mangle]
pub extern "C" fn WorldTrace_alignof() -> usize {
    core::mem::align_of::<Trace>()
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_allsolid() -> usize {
    core::mem::offset_of!(Trace, allsolid)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_startsolid() -> usize {
    core::mem::offset_of!(Trace, startsolid)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_inopen() -> usize {
    core::mem::offset_of!(Trace, inopen)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_inwater() -> usize {
    core::mem::offset_of!(Trace, inwater)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_fraction() -> usize {
    core::mem::offset_of!(Trace, fraction)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_endpos() -> usize {
    core::mem::offset_of!(Trace, endpos)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_plane_normal() -> usize {
    core::mem::offset_of!(Trace, plane) + core::mem::offset_of!(TracePlane, normal)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_plane_dist() -> usize {
    core::mem::offset_of!(Trace, plane) + core::mem::offset_of!(TracePlane, dist)
}
#[no_mangle]
pub extern "C" fn WorldTrace_offsetof_ent() -> usize {
    core::mem::offset_of!(Trace, ent)
}
