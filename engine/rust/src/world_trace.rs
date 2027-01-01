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

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, CStr};

use crate::mathlib::{MPlane, Vec3};

/// `CONTENTS_EMPTY` / `CONTENTS_SOLID` from common/bspfile.h.  Every other
/// negative number is "some liquid" to the trace: inwater.
pub(crate) use crate::world_consts::CONTENTS_EMPTY;
pub(crate) use crate::world_consts::CONTENTS_SOLID;
#[cfg(any(feature = "world_move", feature = "pmove"))]
pub(crate) use crate::world_consts::CONTENTS_WATER;

/// `#define DIST_EPSILON (0.03125)` -- a double, in both quakedef.h files.
pub(crate) use crate::shared_consts::DIST_EPSILON;

/// `_PRINT_DEVEL`, engine/h2shared/printsys.h: what the Con_DPrintf macro
/// passes as CON_Printf's first argument.
use crate::print_flags::PRINT_DEVEL;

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

    /// # Safety
    /// `storage` must point to a live, stationary box for the lifetime of
    /// every hull built from it. The engine uses separate static boxes.
    pub const unsafe fn hull(storage: *mut Self) -> Hull {
        // SAFETY: Project only the two arrays of the supplied box. Do not
        // borrow the whole box: these pointers survive init and expansion.
        let (clipnodes, planes) = unsafe {
            ((&raw mut (*storage).nodes).cast(), (&raw mut (*storage).planes).cast())
        };
        Hull {
            clipnodes,
            planes,
            firstclipnode: 0,
            lastclipnode: 5,
            clip_mins: [0.0; 3],
            clip_maxs: [0.0; 3],
        }
    }

    /// # Safety
    /// `storage` is the subsystem's initialized scratch box. No query may
    /// use its arrays until initialization finishes.
    pub unsafe fn init(storage: *mut Self) {
        // SAFETY: No outstanding borrows through retained hull pointers.
        let data = unsafe { &mut *storage };
        walk::init_box(data);
    }

    /// # Safety
    /// The subsystem must have exclusive access to the initialized box
    /// until the new plane distances are installed.
    pub unsafe fn expand(storage: *mut Self, mins: Vec3, maxs: Vec3, mover_mins: Vec3, mover_maxs: Vec3) {
        // SAFETY: No query is using the box while its owner updates it.
        let data = unsafe { &mut *storage };
        walk::expand_box(data, mins, maxs, mover_mins, mover_maxs);
    }
}

mod walk {
    #![forbid(unsafe_code)]

    use super::*;

    #[cfg(any(feature = "world_hull", feature = "pmovetst"))]
    pub(super) fn init_box(storage: &mut BoxHull) {
        for i in 0..6 {
            let side = i & 1;
            storage.nodes[i].planenum = i as c_int;
            storage.nodes[i].children[side] = CONTENTS_EMPTY;
            storage.nodes[i].children[side ^ 1] = if i == 5 { CONTENTS_SOLID } else { (i + 1) as c_int };
            storage.planes[i].r#type = (i / 2) as u8;
            storage.planes[i].normal[i / 2] = 1.0;
        }
    }

    #[cfg(any(feature = "world_hull", feature = "pmovetst"))]
    pub(super) fn expand_box(storage: &mut BoxHull, mins: Vec3, maxs: Vec3, mover_mins: Vec3, mover_maxs: Vec3) {
        for i in 0..3 {
            storage.planes[2 * i].dist = maxs[i] - mover_mins[i];
            storage.planes[2 * i + 1].dist = mins[i] - mover_maxs[i];
        }
    }

    #[inline]
    pub(super) fn oblique(plane: &MPlane, p: &Vec3) -> f32 {
        // DotProductDBL subtracts dist before rounding the result to float.
        let n = &plane.normal;
        let dot = n[0] as f64 * p[0] as f64
            + n[1] as f64 * p[1] as f64
            + n[2] as f64 * p[2] as f64;
        (dot - plane.dist as f64) as f32
    }

    #[inline(always)]
    fn plane_dist<Q: HullQuery>(plane: &MPlane, p: &Vec3) -> f32 {
        let axis = plane.r#type as usize;
        if axis < 3 {
            p[axis] - plane.dist
        } else {
            Q::oblique(plane, p)
        }
    }

    #[inline]
    pub(super) fn contents<Q: HullQuery>(tree: &Tree, mut num: c_int, p: &Vec3, caller: &CStr) -> c_int {
        while num >= 0 {
            let (node, plane) = tree.split::<Q>(num, caller);
            // Keep the branch for coherent runs through the same BSP (#1561).
            if plane_dist::<Q>(plane, p) < 0.0 {
                num = node.children[1];
            } else {
                num = node.children[0];
            }
        }
        num
    }

    // Share the axial BSP path under all four feet. At a split or slope,
    // resume the original point tests at that node, in the original order.
    #[cfg(feature = "sv_move")]
    pub(super) fn corners(tree: &Tree, mins: &Vec3, maxs: &Vec3) -> bool {
        let z = mins[2] - 1.0;
        let mut num = 0;
        while num >= 0 {
            let (node, plane) = tree.split::<World>(num, World::POINT);
            let axis = plane.r#type as usize;
            let back = match axis {
                0 | 1 => {
                    let side = mins[axis] - plane.dist < 0.0;
                    if side != (maxs[axis] - plane.dist < 0.0) {
                        break;
                    }
                    side
                }
                2 => z - plane.dist < 0.0,
                _ => break,
            };
            num = node.children[back as usize];
        }
        if num < 0 {
            return num == CONTENTS_SOLID;
        }
        for x in [mins[0], maxs[0]] {
            for y in [mins[1], maxs[1]] {
                if contents::<World>(tree, num, &[x, y, z], World::POINT) != CONTENTS_SOLID {
                    return false;
                }
            }
        }
        true
    }

    // Descend the common path once; test only the midpoint's child at
    // the first split and let the far trace resume there.
    fn far_start<Q: HullQuery>(tree: &Tree, mut num: c_int, mid: &Vec3, end: &Vec3) -> c_int {
        while num >= 0 {
            let (node, plane) = tree.split::<Q>(num, Q::POINT);
            let a = plane_dist::<Q>(plane, mid);
            let b = plane_dist::<Q>(plane, end);
            if a >= 0.0 && b >= 0.0 {
                num = node.children[0];
            } else if a < 0.0 && b < 0.0 {
                num = node.children[1];
            } else {
                let child = node.children[(a < 0.0) as usize];
                if contents::<Q>(tree, child, mid, Q::POINT) == CONTENTS_SOLID {
                    return CONTENTS_SOLID;
                }
                break;
            }
        }
        num
    }

    pub(super) fn check<Q: HullQuery>(
        tree: &Tree, mut num: c_int, mut p1f: f32, p2f: f32,
        mut p1: Vec3, p2: &Vec3, trace: &mut Trace<Q::Entity>,
    ) -> c_int {
        // Only near splits need a stack frame.
        loop {
            if num < 0 {
                if num != CONTENTS_SOLID {
                    trace.allsolid = 0;
                    if num == CONTENTS_EMPTY {
                        trace.inopen = 1;
                    } else {
                        trace.inwater = 1;
                    }
                } else {
                    trace.startsolid = 1;
                }
                return 1;
            }

            let (node, plane) = tree.split::<Q>(num, Q::TRACE);
            let t1 = plane_dist::<Q>(plane, &p1);
            let t2 = plane_dist::<Q>(plane, p2);
            if t1 >= 0.0 && t2 >= 0.0 {
                num = node.children[0];
                continue;
            }
            if t1 < 0.0 && t2 < 0.0 {
                num = node.children[1];
                continue;
            }

            // Bias the crosspoint toward the near side. Promote the float
            // difference to double, not its operands, and round just once.
            let side = (t1 < 0.0) as usize;
            let mut frac = if side != 0 {
                ((t1 as f64 + DIST_EPSILON) / (t1 - t2) as f64) as f32
            } else {
                ((t1 as f64 - DIST_EPSILON) / (t1 - t2) as f64) as f32
            };
            if frac < 0.0 {
                frac = 0.0;
            } else if frac > 1.0 {
                frac = 1.0;
            }

            let midpoint = |frac| {
                let midf = p1f + (p2f - p1f) * frac;
                let mid: Vec3 = core::array::from_fn(|i| p1[i] + frac * (p2[i] - p1[i]));
                (midf, mid)
            };
            let (mut midf, mut mid) = midpoint(frac);
            if check::<Q>(tree, node.children[side], p1f, midf, p1, &mid, trace) == 0 {
                return 0;
            }

            let far = far_start::<Q>(tree, node.children[side ^ 1], &mid, p2);
            if far != CONTENTS_SOLID {
                num = far;
                p1f = midf;
                p1 = mid;
                continue;
            }
            if trace.allsolid != 0 {
                return 0; // never got out of the solid area
            }

            if side == 0 {
                trace.plane.normal = plane.normal;
                trace.plane.dist = plane.dist;
            } else {
                trace.plane.normal = plane.normal.map(|x| -x);
                trace.plane.dist = -plane.dist;
            }

            while contents::<Q>(tree, tree.first(), &mid, Q::POINT) == CONTENTS_SOLID {
                // float -= double literal: promote, subtract, round.
                frac = (frac as f64 - 0.1) as f32;
                // Also exit for NaN, where C spins forever (see header).
                if !(frac >= 0.0) {
                    trace.fraction = midf;
                    trace.endpos = mid;
                    backup_warning();
                    return 0;
                }
                (midf, mid) = midpoint(frac);
            }
            trace.fraction = midf;
            trace.endpos = mid;
            return 0;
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

/// Trace a point using the server's shared zero bounds.
///
/// # Safety
/// The simulation thread must own the live collision world and scratch hull.
/// `pass` must be a live mover with valid hull selection. The engine or replay
/// host must only read the vectors and must not retain them after the call.
#[cfg(any(feature = "sv_user_h2", feature = "sv_send_hw", feature = "sv_move"))]
pub(crate) unsafe fn trace_point(start: &Vec3, end: &Vec3, kind: c_int, pass: *mut u8) -> Trace {
    #[cfg(feature = "mathlib")]
    use crate::vec3_origin;
    #[cfg(not(feature = "mathlib"))]
    use crate::libc_ffi::vec3_origin;

    #[cfg(feature = "world_move")]
    use crate::world_move::SV_Move;
    #[cfg(not(feature = "world_move"))]
    extern "C" {
        fn SV_Move(
            start: *const f32, mins: *const f32, maxs: *const f32, end: *const f32,
            kind: c_int, pass: *mut u8,
        ) -> Trace;
    }

    let zero = (&raw const vec3_origin).cast::<f32>();
    // SAFETY: the caller provides the world and mover. Both bounds alias
    // the same read-only input; no reference to engine storage is needed.
    unsafe { SV_Move(start.as_ptr(), zero, zero, end.as_ptr(), kind, pass) }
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

use crate::libc_ffi::CON_Printf;

#[cfg(not(feature = "world_trace_hw"))]
use crate::libc_ffi::Sys_Error;

#[cfg(feature = "world_trace_hw")]
use crate::libc_ffi::SV_Error;

// Static dispatch keeps precision, the trace ABI and fatal diagnostics tied
// to the caller. hwsv itself needs both policies, not just world_trace_hw.
pub(crate) trait HullQuery {
    type Entity;
    const POINT: &'static CStr;
    const TRACE: &'static CStr;
    /// # Safety
    /// `func` must be a readable NUL-terminated diagnostic name.
    unsafe fn bad_node(func: *const c_char) -> !;
    fn oblique(plane: &MPlane, p: &Vec3) -> f32;
}

struct World;

impl HullQuery for World {
    type Entity = *mut core::ffi::c_void;
    const POINT: &'static CStr = c"SV_HullPointContents";
    const TRACE: &'static CStr = c"SV_RecursiveHullCheck";

    unsafe fn bad_node(func: *const c_char) -> ! {
        // SAFETY: The literal's sole %s is the caller-supplied C string.
        #[cfg(not(feature = "world_trace_hw"))]
        unsafe { Sys_Error(c"%s: bad node number".as_ptr(), func) }
        #[cfg(feature = "world_trace_hw")]
        unsafe { SV_Error(c"%s: bad node number".as_ptr(), func) }
    }

    #[inline]
    fn oblique(plane: &MPlane, p: &Vec3) -> f32 {
        walk::oblique(plane, p)
    }
}

#[cold]
fn backup_warning() {
    // SAFETY: Constant, conversion-free format; no variadic arguments.
    unsafe { CON_Printf(PRINT_DEVEL, c"backup past 0\n".as_ptr()) }
}

// A hull has no plane count. Keep the trust in the loader's planenum
// validation behind a private constructor, not in the recursive walk.
mod bsp {
    use super::*;

    pub(super) struct Tree<'a>(&'a Hull);

    impl<'a> Tree<'a> {
        /// # Safety
        /// For `'a`, the hull and its reachable nodes and planes must be
        /// readable and immutable. Nonnegative node indices in the declared
        /// range must address clipnodes with valid plane indices.
        pub(super) unsafe fn new(hull: *const Hull) -> Self {
            // SAFETY: The caller lends this hull for the query.
            Self(unsafe { &*hull })
        }

        pub(super) fn first(&self) -> c_int {
            self.0.firstclipnode
        }

        #[inline(always)]
        pub(super) fn split<Q: HullQuery>(&self, num: c_int, caller: &CStr) -> (&MClipNode, &MPlane) {
            if num < 0 || num < self.first() || num > self.0.lastclipnode {
                // SAFETY: The CStr remains live for the fatal diagnostic.
                unsafe { Q::bad_node(caller.as_ptr()) }
            }
            // SAFETY: The bounds above and Tree's invariant cover this
            // node and the plane it names. Both borrows end with the query.
            let node = unsafe { &*self.0.clipnodes.add(num as usize) };
            let plane = unsafe { &*self.0.planes.offset(node.planenum as isize) };
            (node, plane)
        }
    }
}

use bsp::Tree;

/// # Safety
/// `hull` must be the live, immutable world point hull, with the node
/// range and plane indices guaranteed by the BSP loader.
#[cfg(feature = "sv_move")]
pub(crate) unsafe fn solid_corners(hull: *const Hull, mins: &Vec3, maxs: &Vec3) -> bool {
    // SAFETY: The world remains installed throughout this read-only walk.
    let tree = unsafe { Tree::new(hull) };
    walk::corners(&tree, mins, maxs)
}

/// `int SV_HullPointContents (hull_t *hull, int num, vec3_t p)`.
///
/// Static in both C files, and so never exported before.  It was exported for
/// world.c's other callers, then C: SV_PointContents, now world_move.rs.
/// SV_TruePointContents (only under QUAKE2) and HexenWorld's
/// SV_TestPlayerPosition (under `#if 0`) call it too, in no build.
/// hexen2/world.h declared it only behind the dead id386 arm and
/// hexenworld/server/world.h not at all; both now declare it unconditionally.
///
/// # Safety
/// Supply a readable vec3 and a stable, loaded hull, as for `contents`.
#[no_mangle]
pub unsafe extern "C" fn SV_HullPointContents(hull: *mut Hull, num: c_int, p: *mut f32) -> c_int {
    // SAFETY: The C caller supplies the hull and point described above.
    unsafe { contents::<World>(hull, num, p, World::POINT) }
}

/// # Safety
/// `p` is a readable vec3. The hull, its declared clipnode range and
/// referenced planes must be live and immutable throughout the query.
#[inline]
pub(crate) unsafe fn contents<Q: HullQuery>(hull: *const Hull, num: c_int, p: *const f32, caller: &CStr) -> c_int {
    if num < 0 {
        return num;
    }
    // SAFETY: The caller supplies read-only BSP storage and three floats.
    let (tree, point) = unsafe { (Tree::new(hull), &*p.cast::<Vec3>()) };
    walk::contents::<Q>(&tree, num, point, caller)
}

/// `qboolean SV_RecursiveHullCheck (hull_t *hull, int num, float p1f,
/// float p2f, vec3_t p1, vec3_t p2, trace_t *trace)`.
///
/// Returns 1 while the move is still clear, 0 once it has been clipped.
/// The near half recurses; the far half resumes with the split midpoint.
///
/// # Safety
/// Supply a stable loaded hull, two readable vec3s and an initialized,
/// exclusively writable trace, as for `hull_check`.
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
    // SAFETY: Forward the engine's hull, endpoints and exclusive trace.
    unsafe { hull_check::<World>(hull, num, p1f, p2f, p1, p2, trace) }
}

/// # Safety
/// The hull, its declared nodes and their planes must be live and immutable
/// throughout the query. Both points are readable vec3s; `trace` is an
/// initialized, exclusive result disjoint from those inputs.
pub(crate) unsafe fn hull_check<Q: HullQuery>(
    hull: *const Hull,
    num: c_int,
    p1f: f32,
    p2f: f32,
    p1: *const f32,
    p2: *const f32,
    trace: *mut Trace<Q::Entity>,
) -> c_int {
    // SAFETY: The caller lends stable hull data and two vec3s for the walk.
    let (tree, from, to) = unsafe { (Tree::new(hull), *p1.cast::<Vec3>(), &*p2.cast::<Vec3>()) };
    // SAFETY: No input aliases the caller's initialized trace.
    let trace = unsafe { &mut *trace };
    walk::check::<Q>(&tree, num, p1f, p2f, from, to, trace)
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
