// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Hexen II cl_main.c, gl_model.c and model.c. The client and its listen
// server share stable C model addresses. Never retain a reference over an
// engine call: cache operations can relocate data, and a load or renderer
// callback can exit the frame entirely. Yield to the C caller for loads and
// abortable particle trails. The engine owns the pools; replays supply their own.

use crate::brush_types::Style;
use core::{ffi::{c_char, CStr}, ptr};

#[cfg(feature = "engine_storage")]
#[path = "cl_diagnostics.rs"]
pub(crate) mod diagnostics;

type Vec3 = [f32; 3];
type Glow = [f32; 10];

// Match the engine pools and the standalone C replay (cl_entities.h).
#[cfg(feature = "engine_storage")]
use crate::server_client_h2::map::MAX_EDICTS;
#[cfg(feature = "engine_storage")]
use crate::cl_parse_h2::MAX_STATICS;
#[cfg(not(feature = "engine_storage"))]
const MAX_EDICTS: i32 = 32000;
#[cfg(not(feature = "engine_storage"))]
const MAX_STATICS: i32 = 2048;

// The two renderer layouts and pointer widths differ. These tables are
// computed with offsetof by the compiler building the actual target. Each
// typed accessor borrows just one initialized field, not struct padding or
// objects reachable through pointers. Slots never alias the layout table.
macro_rules! fields {
    ($layout:ident, $slot:ident, $($name:ident: $ty:ty),+ $(,)?) => {
        #[repr(C)]
        pub struct $layout { pub(crate) stride: usize, $(pub(crate) $name: usize),+ }
        struct $slot<'a> { base: *mut u8, layout: &'a $layout }
        impl $layout {
            /// # Safety
            /// `base` covers slot i with the stride and aligned, initialized
            /// fields specified by this target's layout. Keep the slot live
            /// and grant exclusive access to each mutably borrowed field.
            unsafe fn slot(&self, base: *mut u8, i: usize) -> $slot<'_> {
                // SAFETY: i is inside the caller's contiguous table.
                $slot { base: unsafe { base.add(i * self.stride) }, layout: self }
            }
        }
        impl $slot<'_> {
            $(fn $name(&mut self) -> &mut $ty {
                // SAFETY: slot construction guarantees this field's type,
                // alignment and extent. The borrow cannot outlive &mut self.
                unsafe { &mut *self.base.add(self.layout.$name).cast() }
            })+
        }
    };
}

fields!(Models, Model,
    name: [u8; 64], load: i32, kind: i32, placeholder: i32, data: *mut u8,
    flags: i32, extra: i32, glow: Glow, orig_flags: i32, orig_extra: i32,
    orig_glow: Glow, saved: i32, hunk: i32, pending: *mut u8,
);
const ALIAS: i32 = 2;
const SPRITE: i32 = 1;
const PRESENT: i32 = 0;
const NEEDS_LOAD: i32 = 1;
const UNREFERENCED: i32 = 2;

impl Model<'_> {
    // Zero offsets denote fields absent from the software qmodel_t.
    fn gl(&self) -> bool { self.layout.hunk != 0 }
    fn on_hunk(&mut self) -> bool { self.gl() && *self.hunk() != 0 }
    fn pending_skins(&mut self) -> bool { self.gl() && !self.pending().is_null() }
}

/// # Safety
/// Supply an exclusive, initialized `capacity`-slot model registry matching
/// `layout`, a readable bucket at `key`, `capacity` initialized chain
/// links and disjoint counters. `name` is a readable C string, possibly
/// a registered name.
/// No registry mutation or cache callbacks may race the lookup.
#[no_mangle]
pub unsafe extern "C" fn h2_mod_find(
    layout: &Models, base: *mut u8, count: &mut i32, capacity: i32,
    name: *const c_char, key: i32, buckets: *const i32, next: *const i32, create: i32, insert: &mut i32,
) -> i32 {
    // SAFETY: the caller provides a terminated, stable lookup key.
    let bytes = unsafe { CStr::from_ptr(name) }.to_bytes();
    if bytes.is_empty() { return -1; }
    if !(0..=capacity).contains(count) || !(0..capacity).contains(&key) { return -2; }
    // SAFETY: Hash_Allocate sizes both tables to capacity; key is in range.
    let mut index = unsafe { *buckets.add(key as usize) };
    // Only active indices can occur in a chain, at most once each. Never
    // follow a bad link or insert into a cyclic chain.
    for _ in 0..*count {
        if index < 0 { break; }
        if index >= *count { return -2; }
        // The search key may be this slot's own name (Mod_TouchModel).
        // Do not take a mutable borrow while comparing the two strings.
        // SAFETY: the checked slot has an initialized MAX_QPATH field and
        // this lookup only shares it with the possibly identical key.
        let stored = unsafe {
            let slot = layout.slot(base, index as usize);
            &*slot.base.add(layout.name).cast::<[u8; 64]>()
        };
        if bytes.len() < stored.len() && stored[bytes.len()] == 0 && stored.starts_with(bytes) {
            return index;
        }
        // SAFETY: index was checked against the live registry prefix.
        index = unsafe { *next.add(index as usize) };
    }
    if index >= 0 { return -2; }
    if create == 0 { return -1; }
    // Never recycle early: external model handles and cache users are
    // addresses into this array. Software keeps unreferenced aliases.
    index = *count;
    if index < capacity {
        *count += 1;
    } else {
        let Some(i) = (0..capacity).find(|&i| {
            // SAFETY: the full table is initialized and the scan is bounded.
            let mut slot = unsafe { layout.slot(base, i as usize) };
            *slot.load() == UNREFERENCED && (slot.gl() || *slot.kind() != ALIAS)
        }) else { return -2; };
        index = i;
        // SAFETY: the scan returned an existing unreferenced model.
        let mut slot = unsafe { layout.slot(base, index as usize) };
        if !slot.gl() && *slot.kind() == SPRITE { *slot.data() = ptr::null_mut(); }
    }
    // SAFETY: either appended within capacity or recycled a checked slot.
    let mut slot = unsafe { layout.slot(base, index as usize) };
    // SAFETY: the layout gives the writable 64-byte name. Use raw pointers
    // for a key drawn from the registry, including overlapping storage.
    let dest = unsafe { slot.base.add(layout.name) };
    let n = bytes.len().min(64 - 1);
    // SAFETY: n excludes the terminator, fits both buffers and leaves room
    // for the NUL. The shared lookup borrow ended at the length calculation.
    unsafe {
        ptr::copy(name.cast::<u8>(), dest, n);
        dest.add(n).write(0);
    }
    *slot.load() = NEEDS_LOAD;
    *slot.placeholder() = 0;
    *insert = 1;
    index
}

#[repr(i32)]
pub enum Clear { Keep, Remove, FreeCache, FreeHunk }

/// # Safety
/// `base` is one exclusive, initialized model described by `layout`.
/// The host must complete any returned release action before reusing it.
#[no_mangle]
pub unsafe extern "C" fn h2_mod_clear(
    layout: &Models, base: *mut u8, invalidate: i32, flush: i32, purge: i32, skins: i32,
) -> Clear {
    // SAFETY: the caller lends this exact model, not a cache payload.
    let mut m = unsafe { layout.slot(base, 0) };
    if !m.gl() {
        *m.load() = UNREFERENCED;
        return Clear::Keep;
    }
    if invalidate != 0 {
        if *m.kind() != ALIAS || m.name()[0] == 0 { return Clear::Keep; }
        // Enhanced meshes are hunk-backed: never pass them to Cache_Free.
        return if m.on_hunk() { Clear::FreeHunk } else { Clear::FreeCache };
    }
    if *m.kind() != ALIAS || m.on_hunk() {
        if m.name()[0] != 0 { return Clear::Remove; }
        // SAFETY: this unnamed model needs no hash removal or cache callback.
        unsafe { h2_mod_retire(layout, base, Clear::Remove, 0) };
    } else if m.pending_skins() || (flush != 0 && purge != 0) || skins != 0 {
        return Clear::FreeCache;
    }
    Clear::Keep
}

/// # Safety
/// Supply the exclusive model and matching layout used by `h2_mod_clear`
/// after the requested hash/cache operation. Invalidation is GL-only.
#[no_mangle]
pub unsafe extern "C" fn h2_mod_retire(layout: &Models, base: *mut u8, action: Clear, invalidate: i32) {
    // SAFETY: the same registry slot remains live after the host callback.
    let mut m = unsafe { layout.slot(base, 0) };
    if matches!(action, Clear::Remove) {
        // SAFETY: stride covers one exclusive C model, valid when zeroed.
        unsafe { base.write_bytes(0, layout.stride) };
        *m.load() = UNREFERENCED;
    } else {
        if invalidate != 0 {
            *m.hunk() = 0;
            *m.data() = ptr::null_mut();
        }
        *m.load() = NEEDS_LOAD;
    }
}

#[repr(i32)]
pub enum Cache { Return, Check, Load, LoadKeepFlags, Failed }

#[repr(i32)]
pub enum CachePhase { Touch, Probe, Reload, Loaded }

/// # Safety
/// `base` must be an exclusive initialized model matching `layout` for
/// this phase. Complete any cache work between calls, never during one.
#[no_mangle]
pub unsafe extern "C" fn h2_mod_cache(layout: &Models, base: *mut u8, phase: CachePhase, stream: i32) -> Cache {
    // SAFETY: the caller lends the model fields for this decision only.
    let mut m = unsafe { layout.slot(base, 0) };
    match phase {
        CachePhase::Touch if *m.load() == PRESENT && *m.kind() == ALIAS && !m.on_hunk() => Cache::Check,
        CachePhase::Probe if !m.on_hunk() => Cache::Check,
        CachePhase::Probe if m.data().is_null() => Cache::Load,
        CachePhase::Reload if m.pending_skins() || (stream != 0 && *m.kind() == ALIAS && *m.load() == PRESENT) => Cache::LoadKeepFlags,
        CachePhase::Reload => Cache::Load,
        CachePhase::Loaded if m.data().is_null() => Cache::Failed,
        _ => Cache::Return,
    }
}

/// # Safety
/// `base` must point to one exclusive initialized model matching `layout`.
#[no_mangle]
pub unsafe extern "C" fn h2_mod_defaults(layout: &Models, base: *mut u8, save: i32) -> i32 {
    // SAFETY: both live and original settings belong to this model.
    let mut m = unsafe { layout.slot(base, 0) };
    if save != 0 {
        *m.orig_flags() = *m.flags();
        *m.orig_extra() = *m.extra();
        *m.orig_glow() = *m.glow();
        *m.saved() = 1;
        return 0;
    }
    if *m.kind() != ALIAS || *m.saved() == 0 { return 0; }
    // Only alpha, holey and special-translucent changes affect GL skins.
    let changed = (*m.flags() ^ *m.orig_flags()) & 0xd000;
    *m.flags() = *m.orig_flags();
    *m.extra() = *m.orig_extra();
    *m.glow() = *m.orig_glow();
    if changed != 0 { 3 } else { 1 }
}

// Retire statics before the host loses the previous level's count. Clear
// the other pools separately, after the view, demo and message reset hooks.
/// # Safety
/// Supply disjoint, exclusive zeroable regions: `size` client bytes and
/// `count` static entities of `stride` bytes, in their respective allocations.
unsafe fn h2_cl_clear(client: *mut u8, size: usize, statics: *mut u8, count: i32, stride: usize) {
    let count = count.clamp(0, MAX_STATICS);
    // SAFETY: the level lends its old static prefix and the whole client.
    unsafe { statics.write_bytes(0, count as usize * stride) };
    // SAFETY: all-zero is the client's initial state.
    unsafe { client.write_bytes(0, size) };
}

#[cfg(feature = "cl_entities")]
mod reset {
    use super::*;
    use crate::vm_callback::{invoke, VmResult};

    #[repr(C)]
    struct Region { data: *mut u8, size: usize }

    #[repr(C)]
    struct Reset {
        active: *const i32,
        client: Region,
        statics: *mut u8,
        count: *const i32,
        stride: usize,
        message: *mut crate::sizebuf::SizeBufC,
        frags: Region,
        entities: Region,
        lights: Region,
        styles: Region,
        free: *mut *mut Efrag,
        frame: *mut u8,
        sequence: *mut u8,
        reference: *mut u8,
        last: *mut u8,
        last_sequence: *mut u8,
        build: *mut u8,
    }

    #[cfg(feature = "engine_storage")]
    // SAFETY: only form raw addresses of permanent engine storage; access
    // is deferred until the client thread enters clear_state.
    const CL_ResetFields: Reset = unsafe {
        use crate::{cl_storage::*, client_static::cls, server_client_h2::sv};
        use core::mem::size_of;
        const fn region<T>(data: *mut T) -> Region {
            Region { data: data.cast(), size: size_of::<T>() }
        }
        Reset {
            active: &raw const sv.active,
            client: region(&raw mut cl),
            statics: (&raw mut cl_static_entities).cast(),
            count: &raw const cl.num_statics,
            stride: size_of::<RenderEntity>(),
            message: &raw mut cls.message,
            frags: region(&raw mut cl_efrags),
            entities: region(&raw mut cl_entities),
            lights: region(&raw mut cl_dlights),
            styles: region(&raw mut cl_lightstyle),
            free: &raw mut cl.free_efrags,
            frame: &raw mut cl.current_frame,
            sequence: &raw mut cl.current_sequence,
            reference: &raw mut cl.reference_frame,
            last: &raw mut cl.last_frame,
            last_sequence: &raw mut cl.last_sequence,
            build: &raw mut cl.need_build,
        }
    };

    extern "C" {
        #[cfg(not(feature = "engine_storage"))]
        static CL_ResetFields: Reset;
        static mut v_bloodscreen: crate::texteff::Blood;
        fn CL_ShutdownCSProgs();
        fn V_ResetPunchAngle();
        fn CL_ClearTEnts();
        fn CL_ClearEffects();
        fn CL_Muzzle_Clear();
        fn SCR_SetPlaqueMessage(message: *const c_char);
        fn SB_InvReset();
        #[cfg(not(feature = "engine_storage"))]
        fn Host_ClearMemory();
        #[cfg(not(feature = "cl_demo"))]
        fn CL_DemoKeys_Clear();
    }

    crate::vm_export!(CL_ClearState, CL_TryClearState, clear_state());
    /// # Safety
    /// Run on the engine thread with exclusive level pools and a live reset
    /// descriptor whose fields match their target storage. Hooks must return
    /// normally or propagate cancellation through the checked host boundary.
    unsafe fn clear_state() -> VmResult<()> {
        // SAFETY: the checked shutdown runs before borrowing any level data.
        unsafe { invoke(CL_ShutdownCSProgs) }?;
        // SAFETY: the descriptor is immutable for the session; only copy
        // its scalars before the host can invalidate the old level state.
        let (f, count, active) = unsafe { (&CL_ResetFields, *CL_ResetFields.count, *CL_ResetFields.active) };
        // Host_ClearMemory also zeroes cl on remote joins. Preserve the old
        // length so an aborted or smaller load cannot inherit static models.
        if active == 0 {
            #[cfg(feature = "engine_storage")]
            // SAFETY: no listen server or client pool borrow survives here.
            unsafe { crate::sv_main_spawn::clear_memory() }?;
            #[cfg(not(feature = "engine_storage"))]
            // SAFETY: the replay supplies the same synchronous reset hook.
            unsafe { Host_ClearMemory() };
        }
        // SAFETY: the permanently allocated pools survive Host_ClearMemory.
        unsafe { h2_cl_clear(f.client.data, f.client.size, f.statics, count, f.stride) };
        // SAFETY: the view owns live punch state and no client borrow is held.
        unsafe { V_ResetPunchAngle() };
        // Blood timers and demo keyframes belong to the old level clock.
        // SAFETY: exclusive, initialized blood state is outside the cleared pools.
        unsafe { crate::texteff::TextEff_BloodReset(&raw mut v_bloodscreen) };
        #[cfg(feature = "cl_demo")]
        // SAFETY: no demo read or seek is active during this reset.
        unsafe { crate::cl_demo::CL_DemoKeys_Clear() };
        #[cfg(not(feature = "cl_demo"))]
        // SAFETY: the replay hook has the same exclusive keyframe ownership.
        unsafe { CL_DemoKeys_Clear() };
        // SAFETY: the descriptor points to the permanent client message.
        unsafe { crate::sizebuf::SZ_Clear(f.message) };
        for region in [&f.frags, &f.entities, &f.lights, &f.styles] {
            // SAFETY: each region spans exactly one zeroable level pool.
            unsafe { region.data.write_bytes(0, region.size) };
        }
        // SAFETY: these synchronous subsystem resets own separate pools;
        // no references to their contents are live across the calls.
        unsafe { CL_ClearTEnts() };
        // SAFETY: effect storage is live and exclusively owned by the client.
        unsafe { CL_ClearEffects() };
        // SAFETY: no projectile history or firing camera is borrowed.
        unsafe { CL_Muzzle_Clear() };
        let frags = f.frags.size / core::mem::size_of::<Efrag>();
        // SAFETY: the cleared region is an Efrag array. The free head and
        // six sentinel bytes are disjoint client fields, not part of it.
        unsafe {
            *f.free = h2_cl_link_pool(f.frags.data.cast(), frags as i32, &mut *f.frame,
                &mut *f.sequence, &mut *f.reference, &mut *f.last, &mut *f.last_sequence, &mut *f.build);
        }
        // SAFETY: the plaque hook receives a permanent terminated string.
        unsafe { SCR_SetPlaqueMessage(c"".as_ptr()) };
        // SAFETY: reset has released all client borrows before the HUD hook.
        unsafe { SB_InvReset() };
        Ok(())
    }
}


#[repr(C)]
pub struct Efrag { links: [*mut u8; 3], next: *mut Efrag }

/// # Safety
/// `pool` covers `count` exclusive, initialized Efrags, disjoint from the
/// six sentinel bytes. Keep it at a stable address while the list is live.
unsafe fn h2_cl_link_pool(
    pool: *mut Efrag, count: i32, frame: &mut u8, seq: &mut u8, reference: &mut u8,
    last: &mut u8, last_seq: &mut u8, build: &mut u8,
) -> *mut Efrag {
    let mut next = ptr::null_mut();
    for i in (0..count).rev() {
        // SAFETY: reverse traversal visits each in-bounds slot once, and
        // next is null or a previously linked slot in the same pool.
        let slot = unsafe { pool.add(i as usize) };
        // SAFETY: only this exclusive slot's next field is modified.
        unsafe { (*slot).next = next };
        next = slot;
    }
    *frame = 99;
    *seq = 99;
    *reference = 199;
    *last = 199;
    *last_seq = 199;
    *build = 2;
    next
}

#[repr(C)]
pub struct State {
    hints: [u16; 512], seed: u32, relinks: i32, presented: i32, count: i32, discard: Light,
}

// The world walk appends statics. Re-rendering without a new client frame
// (timerefresh, envmap) must start with just the dynamic list again.
#[forbid(unsafe_code)]
fn present(state: &mut State, count: &mut i32) {
    if state.presented != state.relinks {
        state.presented = state.relinks;
        state.count = *count;
    } else if *count > state.count {
        *count = state.count;
    }
}

#[forbid(unsafe_code)]
fn lerp(time: &mut f64, msg: &mut [f64; 2], disabled: i32, timedemo: i32) -> f32 {
    let mut tick = (msg[0] - msg[1]) as f32;
    if tick == 0.0 || disabled != 0 || timedemo != 0 {
        *time = msg[0];
        return 1.0;
    }
    if f64::from(tick) > 0.1 {
        msg[1] = msg[0] - 0.1;
        tick = 0.1;
    }
    let frac = ((*time - msg[1]) / f64::from(tick)) as f32;
    if f64::from(frac) < -0.01 { *time = msg[1]; }
    if frac > 2.0 { *time = msg[0] + f64::from(tick); }
    frac.clamp(0.0, 2.0)
}

#[forbid(unsafe_code)]
fn blend(old: Vec3, new: Vec3, fraction: f32, angles: bool) -> Vec3 {
    core::array::from_fn(|i| {
        let mut d = new[i] - old[i];
        if angles {
            if d > 180.0 { d -= 360.0; }
            else if d < -180.0 { d += 360.0; }
        }
        old[i] + fraction * d
    })
}

#[forbid(unsafe_code)]
fn begin(
    state: &mut State, count: &mut i32, frac: f32, speeds: &[Vec3; 2], velocity: &mut Vec3,
    views: &[Vec3; 2], angles: &mut Vec3, demo: i32, intro: i32,
) {
    *count = 0;
    state.relinks = state.relinks.wrapping_add(1);
    *velocity = blend(speeds[1], speeds[0], frac, false);
    if demo != 0 && intro == 0 { *angles = blend(views[1], views[0], frac, true); }
}

#[repr(C)]
pub struct Frame<'a> {
    pool: Pool, latest: f64, fraction: f32, intensity: f32, view: i32, step: i32,
    chase: i32, profiles: i32, dynamic: i32, extra: i32, torch: i32, missile: i32,
    colored: i32, renderer: i32,
    layout: &'a Entities, model_type: usize, model_flags: usize, model_profile: usize,
    visible: *mut *mut u8, count: *mut i32, capacity: i32,
}

#[derive(Default)]
pub struct Actor {
    index: i32, effects: i32, quake: i32, darkfield: i32, alias_flash: i32,
    muzzle: i32, trail_light: i32, old: Vec3, forward: Vec3,
}

fields!(Entities, Entity,
    model: *mut u8, force: i32, baseline: u8, msgtime: f64, origins: [Vec3; 2],
    origin: Vec3, angles: [Vec3; 2], angle: Vec3, previous: Vec3, current: Vec3,
    previous_angle: Vec3, current_angle: Vec3, start: f64, window: f32, flags: i32, finish: f64,
    effects: i32, alpha: u8, draw: i32,
);
const STEP: i32 = 1;
const RESET_MOVE: i32 = 2;
const RESET_ANIM: i32 = 4;
const FINISH: i32 = 16;
const FLASH_HELD: i32 = 64;

#[forbid(unsafe_code)]
impl Entity<'_> {
    fn step_move(&mut self, now: f64, pos: Vec3, angle: Vec3) {
        if *self.flags() & RESET_MOVE != 0 {
            *self.start() = 0.0;
            *self.window() = 0.1;
            *self.previous() = pos;
            *self.current() = pos;
            *self.previous_angle() = angle;
            *self.current_angle() = angle;
            *self.flags() &= !RESET_MOVE;
        }
        // Advance the old window before retargeting. A monster can move
        // every tick while airborne, or only every think on the ground.
        let start = *self.start();
        let fraction = if *self.flags() & FINISH != 0 {
            let finish = *self.finish();
            if finish <= start { 1.0 } else { (now - start) / (finish - start) }
        } else {
            let window = *self.window();
            (now - start) / f64::from(if window > 0.0 { window } else { 0.1 })
        };
        let f = (fraction as f32).clamp(0.0, 1.0);
        *self.origin() = blend(*self.previous(), *self.current(), f, false);
        *self.angle() = blend(*self.previous_angle(), *self.current_angle(), f, true);
        if pos != *self.current() || angle != *self.current_angle() {
            if *self.window() <= 0.0 { *self.window() = 0.1; }
            *self.start() = now;
            *self.previous() = *self.origin();
            *self.current() = pos;
            *self.previous_angle() = *self.angle();
            *self.current_angle() = angle;
        }
    }

    fn move_to_frame(&mut self, frame: &Frame, viewer: bool, fresh: bool) {
        let [pos, last] = *self.origins();
        let [angle, old] = *self.angles();
        let teleport = fresh && (0..3).any(|i| (pos[i] - last[i]).abs() > 100.0);
        let force = *self.force() != 0;
        if force || teleport { *self.flags() |= RESET_MOVE | RESET_ANIM; }
        if !force && !viewer && frame.step != 0 && *self.flags() & STEP != 0 {
            self.step_move(frame.pool.time, pos, angle);
        } else if force || !fresh {
            // BE_ON holds a delta-coded entity at its last destination. Its
            // old message pair belongs to a different interpolation window.
            *self.origin() = pos;
            *self.angle() = angle;
        } else {
            let f = if teleport || (viewer && frame.fraction > 1.0) { 1.0 } else { frame.fraction };
            *self.origin() = blend(last, pos, f, false);
            *self.angle() = blend(old, angle, f, true);
        }
    }
}

/// # Safety
/// `entities` contains the live `count`-slot prefix with the frame's layout.
/// The cursor starts at world zero and the client owns these slots exclusively.
unsafe fn next_actor(
    frame: &Frame, actor: &mut Actor, entities: *mut u8, count: i32,
) -> i32 {
    // Start after the world; skip sparse slots without crossing the ABI.
    let count = count.min(MAX_EDICTS);
    while actor.index + 1 < count {
        actor.index += 1;
        // SAFETY: the forward-only cursor is inside the current live prefix.
        let mut ent = unsafe { frame.layout.slot(entities, actor.index as usize) };
        if ent.model().is_null() {
            if *ent.force() != 0 { return 1; } // remove stale efrags
            continue;
        }
        let fresh = *ent.msgtime() == frame.latest;
        if !fresh && *ent.baseline() & 1 == 0 {
            *ent.model() = ptr::null_mut();
            *ent.force() = 1; // svc_reference may restore the model alone
            continue;
        }
        actor.old = *ent.origin();
        ent.move_to_frame(frame, actor.index == frame.view, fresh);
        return 2; // apply local muzzle displacement before lights and trails
    }
    0
}

// Each relink owns the only mutable borrow of the light pool until it
// returns to the renderer. Hint keys survive level clears, so always verify.
#[repr(C)]
#[derive(Default)]
pub struct Light {
    origin: Vec3, radius: f32, die: f32, decay: f32, minlight: f32,
    key: i32, dark: i32, color: [f32; 4],
}

impl Light {
    fn temporary(&mut self, origin: Vec3, now: f64, radius: f32, color: Option<[f32; 4]>) {
        self.origin = origin;
        self.radius = radius;
        self.die = (now + 0.5) as f32;
        self.decay = 300.0;
        if let Some(color) = color { self.color = color; }
    }
}

#[cfg(feature = "cl_hw_serverdata")]
pub(crate) fn projectile_light(
    light: &mut Light, origin: &Vec3, now: f64, flame_draw: Option<extern "C" fn() -> i32>,
) {
    if let Some(draw) = flame_draw {
        // Both flame variants keep the allocator's color and decay.
        light.origin = *origin;
        light.radius = (200 + (draw() & 31)) as f32;
        light.die = (now + 0.001) as f32;
    } else {
        light.temporary(*origin, now, 350.0, Some([0.2, 0.1, 0.05, 0.7]));
    }
}

/// # Safety
/// The client thread must own the current level and light pool exclusively.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn temporary_light(origin: Vec3, radius: f32, color: Option<[f32; 4]>) {
    // SAFETY: allocation always returns an exclusive slot (or the discard
    // light). No callback runs before its initialization is complete.
    let light = unsafe { &mut *presentation::CL_AllocDlight(0) };
    // SAFETY: the client clock is live and disjoint from the chosen light.
    light.temporary(origin, unsafe { crate::cl_storage::cl.time }, radius, color);
}

/// # Safety
/// No renderer or client callback may mutate the light pool during the scan.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn active_lights(now: f64) -> i32 {
    use crate::cl_storage::cl_dlights;
    // SAFETY: the fixed pool is initialized and shared only for this count.
    let lights = unsafe { &*(&raw const cl_dlights) };
    lights.iter().filter(|dl| f64::from(dl.die) >= now && dl.radius != 0.0).count() as i32
}

#[repr(C)]
pub struct Profile { color: Vec3, radius: i32, jitter: u32, torch: i32 }
#[repr(C)]
pub struct Pool {
    state: *mut State, lights: *mut [Light; 128], styles: *const [Style; 256],
    eye: *const Vec3, time: f64,
}

extern "C" {
    fn sqrt(x: f64) -> f64;
    fn sin(x: f64) -> f64;
    fn rand() -> i32;
}

struct Lights<'a> {
    state: &'a mut State, lights: &'a mut [Light; 128], styles: &'a [Style; 256],
    eye: Vec3, now: f64,
}

impl Pool {
    /// # Safety
    /// Lend exclusive initialized state and lights, disjoint from stable
    /// styles and eye. Drop all borrows before any renderer callback.
    unsafe fn borrow(&self) -> Lights<'_> {
        // SAFETY: borrow only the four typed pools/fields for this operation.
        let (state, lights, styles, eye) = unsafe {
            (&mut *self.state, &mut *self.lights, &*self.styles, *self.eye)
        };
        Lights { state, lights, styles, eye, now: self.time }
    }
}


#[cfg(feature = "cl_entities")]
unsafe fn alias_flash(renderer: i32, index: i32, event: bool) {
    extern "C" {
        fn CL_AliasFlash(index: i32, event: i32);
    }
    // SAFETY: a GL client owns the live entity slot through this synchronous hook.
    if renderer == 0 { unsafe { CL_AliasFlash(index, event.into()); } }
}

#[cfg(feature = "cl_entities")]
mod presentation {
    use super::*;
    #[cfg(feature = "engine_storage")]
    use crate::{cl_storage::{cl, cl_dlights, cl_entities, cl_lightstyle, cl_numvisedicts}, host_frame::host_frametime};

    // Interpolation and light hints survive level changes, unlike the pools.
    // SAFETY: the hints, counters and scratch light contain only numeric values.
    static mut STATE: State = State { presented: -1, ..unsafe { core::mem::zeroed() } };
    #[cfg(feature = "engine_storage")]
    use crate::{cl_storage::{cl_entity_layout, cl_visedicts}, client_static::cls,
        cl_init::{cl_nolerp, r_lerpmove, r_dlight_profiles}, chase::chase_active, cl_demo::intro_playing};
    use crate::cvar::CvarC;

    #[repr(C)]
    struct RenderLayout { kind: usize, flags: usize, profile: usize, extra: usize, renderer: i32 }

    #[repr(C)]
    struct Inputs {
        time: *mut f64, times: *mut [f64; 2],
        speeds: *const [Vec3; 2], velocity: *mut Vec3, views: *const [Vec3; 2], angles: *mut Vec3,
        demo: *const i32, timedemo: *const i32, view: *const i32, count: *const i32,
        clients: *const i32,
    }
    #[cfg(feature = "engine_storage")]
    // SAFETY: take only addresses of permanent client/connection fields.
    const INPUTS: Inputs = unsafe {
        Inputs {
            time: &raw mut cl.time, times: &raw mut cl.msg_time,
            speeds: &raw const cl.msg_velocity, velocity: &raw mut cl.velocity,
            views: &raw const cl.demo_angles, angles: &raw mut cl.view_angles,
            demo: &raw const cls.demoplayback, timedemo: &raw const cls.timedemo,
            view: &raw const cl.view_entity, count: &raw const cl.num_entities,
            clients: &raw const cl.max_clients,
        }
    };

    extern "C" {
        static r_origin: Vec3;
        static CL_RenderLayout: RenderLayout;
        static mut gl_flashintensity: CvarC;
        static mut r_dynamic: CvarC;
        static mut gl_extra_dynamic_lights: CvarC;
        static mut gl_torch_dlight: CvarC;
        static mut gl_missile_glows: CvarC;
        static mut gl_coloredlight: CvarC;
        #[cfg(any(feature = "cl_hw_serverdata", not(feature = "engine_storage")))]
        fn HWCL_Active() -> i32;
        #[cfg(any(feature = "cl_hw_serverdata", not(feature = "engine_storage")))]
        fn HWCL_LerpPoint() -> f32;
        fn CL_Muzzle_BeginFrame();
    }
    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        static cl_entity_layout: Entities;
        static mut cl_numvisedicts: i32;
        static mut cl_dlights: [Light; 128];
        static cl_lightstyle: [Style; 256];
        static mut cl_entities: u8;
        #[link_name = "CL_ReplayFrame"]
        static INPUTS: Inputs;
        static mut cl_visedicts: [*mut u8; 16384];
        static mut cl_nolerp: CvarC;
        static mut intro_playing: i32;
        static mut r_lerpmove: CvarC;
        static mut chase_active: CvarC;
        static mut r_dlight_profiles: CvarC;
        static host_frametime: f64;
    }

    /// # Safety
    /// Call on the client thread while the input clock and pools are live.
    unsafe fn light_pool() -> Pool {
        Pool {
            state: &raw mut STATE,
            lights: &raw mut cl_dlights,
            styles: &raw const cl_lightstyle,
            eye: &raw const r_origin,
            // SAFETY: the frame descriptor identifies the current level clock.
            time: unsafe { *INPUTS.time },
        }
    }

    /// # Safety
    /// Own the client entity and light pools. Finish using the returned
    /// slot before another allocation, level reset or renderer callback.
    #[no_mangle]
    pub unsafe extern "C" fn CL_AllocDlight(key: i32) -> *mut Light {
        // SAFETY: the host supplies matching layout, entity storage and
        // current live prefix, disjoint from the exclusive light pool.
        unsafe { alloc_light(&light_pool(), key, &cl_entity_layout, (&raw mut cl_entities).cast(), *INPUTS.count) }
    }

    /// # Safety
    /// Own the client MSG cursor and renderer pools. Both packet tables must
    /// remain initialized until the event pose is copied.
    #[cfg(feature = "cl_entities_hw")]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_ParseMuzzleFlash(
        players: *const [crate::cl_entities_hw::Entity; crate::cl_entities_hw::PLAYERS],
        entities: *const [crate::cl_entities_hw::Entity; crate::cl_entities_hw::ENTITIES],
    ) {
        // SAFETY: copy the network pose and release the tables before renderer callbacks.
        let Some((key, origin)) = (unsafe { crate::cl_entities_hw::read_muzzle_flash(&*players, &*entities) })
            else { return };
        // HW sends one-shot events, not H2's retained EF_MUZZLEFLASH.
        // SAFETY: key was checked against the packet table. Notify GL before
        // borrowing the render pose or allocating from the exclusive light pool.
        unsafe {
            alias_flash(CL_RenderLayout.renderer, key, true);
            let forward = if key == *INPUTS.view {
                muzzle_forward(&*INPUTS.angles)
            } else {
                let base = (&raw mut cl_entities).cast();
                muzzle_forward(cl_entity_layout.slot(base, key as usize).angle())
            };
            (*CL_AllocDlight(key)).muzzle(origin, &forward, *INPUTS.time, 1.0, [0.2, 0.1, 0.05]);
        }
    }

    /// # Safety
    /// The client thread owns the light pool and both frame clocks.
    #[no_mangle]
    pub unsafe extern "C" fn CL_DecayLights() {
        // SAFETY: the clocks are live and disjoint from the exclusive array.
        let (lights, now, dt) = unsafe { (&mut *(&raw mut cl_dlights), *INPUTS.time, host_frametime) };
        decay(lights, now, dt as f32);
    }

    /// # Safety
    /// Run between relink and the world walk with exclusive presentation state.
    #[no_mangle]
    pub unsafe extern "C" fn CL_VisEdictsForRender() {
        // SAFETY: the relink counters and visible length are distinct globals.
        let (state, count) = unsafe { (&mut *(&raw mut STATE), &mut *(&raw mut cl_numvisedicts)) };
        present(state, count);
    }

    /// # Safety
    /// The client owns the active clock, cvars and disjoint input fields.
    unsafe fn interpolation(f: &Inputs) -> f32 {
        // Replays exercise both clocks. The web client links only H2.
        #[cfg(any(feature = "cl_hw_serverdata", not(feature = "engine_storage")))]
        // SAFETY: HW clock hooks run before any time fields are borrowed.
        if unsafe { HWCL_Active() } != 0 {
            // SAFETY: the integrated HW connection is active.
            return unsafe { HWCL_LerpPoint() };
        }
        // SAFETY: the level owns both distinct clocks and the settings are live.
        let (time, times, disabled, timedemo) = unsafe {
            (&mut *f.time, &mut *f.times, cl_nolerp.integer, *f.timedemo)
        };
        lerp(time, times, disabled, timedemo)
    }

    /// # Safety
    /// Enter on the client thread with live frame inputs and renderer
    /// layouts. Use the snapshot only during the current relink.
    unsafe fn frame() -> Frame<'static> {
        // SAFETY: only the immutable descriptor survives clock selection.
        let (f, fraction) = unsafe { (&INPUTS, interpolation(&INPUTS)) };
        // SAFETY: clock borrows have ended before muzzle restoration.
        unsafe { CL_Muzzle_BeginFrame() };
        // SAFETY: the descriptor's input, output and counter fields are
        // initialized and pairwise disjoint. begin invokes no callbacks.
        unsafe {
            begin(&mut *(&raw mut STATE), &mut *(&raw mut cl_numvisedicts), fraction,
                &*f.speeds, &mut *f.velocity, &*f.views, &mut *f.angles, *f.demo, intro_playing);
        }
        // SAFETY: snapshot live settings and the static layout. Keep only
        // raw pool pointers, never client borrows, across renderer calls.
        unsafe {
            let model = &CL_RenderLayout;
            Frame {
                pool: light_pool(), latest: (*f.times)[0], fraction, intensity: gl_flashintensity.value,
                view: *f.view, step: r_lerpmove.integer, chase: chase_active.integer,
                profiles: r_dlight_profiles.integer, dynamic: r_dynamic.integer,
                extra: gl_extra_dynamic_lights.integer, torch: gl_torch_dlight.integer,
                missile: gl_missile_glows.integer, colored: gl_coloredlight.integer,
                renderer: model.renderer, layout: &cl_entity_layout,
                model_type: model.kind, model_flags: model.flags, model_profile: model.profile,
                visible: (&raw mut cl_visedicts).cast(), count: &raw mut cl_numvisedicts, capacity: 16384,
            }
        }
    }

    #[repr(C)]
    struct Override {
        active: i32, extra: i32, trail_flags: i32, trail_override: i32, orb: i32, light: i32,
        origin: Vec3, model: *const u8, glow: Glow,
    }

    /// # Safety
    /// The client thread must own live renderer and client pools and the
    /// target's layout tables. Hooks may update slots synchronously but must
    /// not relocate the pools or unwind through Rust.
    #[cfg_attr(not(feature = "engine_storage"), export_name = "CL_TryRelinkEntities")]
    pub(crate) unsafe extern "C" fn relink_frame() -> i32 {
        extern "C" {
            fn R_GetPimpSelfOnly(keys: *mut *const i32) -> i32;
            fn R_GetPimpOverride(key: i32) -> *const Override;
        }
        // SAFETY: take the current snapshot before borrowing any entity.
        let frame = unsafe { frame() };
        let entities = (&raw mut cl_entities).cast();
        let mut actor = Actor::default();
        // SAFETY: count and max_clients point into stable client storage,
        // disjoint from the entity array and stack-owned cursor.
        if !unsafe { relink(&frame, &mut actor, entities, INPUTS.count, INPUTS.clients) } { return 1; }

        // Self-only controllers are never sent as visible entities. A slot
        // ever seen in the PVS must go dark when it leaves it.
        let mut keys = ptr::null();
        // SAFETY: the renderer publishes its compacted list and length
        // together. R_GetPimpOverride does not rebuild or free the list.
        let len = unsafe { R_GetPimpSelfOnly(&mut keys) };
        const MAX_PIMP_SELF_ONLY: i32 = 1024;
        for i in 0..len.min(MAX_PIMP_SELF_ONLY) {
            // SAFETY: i is inside the returned initialized prefix.
            let key = unsafe { *keys.add(i as usize) };
            if !(0..MAX_EDICTS).contains(&key) { continue; }
            // SAFETY: this lookup returns null or a stable override for key.
            let Some(p) = (unsafe { R_GetPimpOverride(key).as_ref() }) else { continue; };
            if p.light == 0 || p.extra & NO_LIGHT != 0 { continue; }
            // SAFETY: a non-null override model is live with target layout.
            if !p.model.is_null() && unsafe { *p.model.add(CL_RenderLayout.extra).cast::<i32>() } & NO_LIGHT != 0 {
                continue;
            }
            // SAFETY: self-only keys address the full pool, not just the
            // transmitted prefix. The msgtime borrow ends before lighting.
            let msgtime = unsafe { *frame.layout.slot(entities, key as usize).msgtime() };
            if msgtime == 0.0 {
                // SAFETY: no callback or other light borrow runs during cast.
                unsafe { frame.pool.borrow() }.cast(key, p.origin, &p.glow);
            }
        }
        0
    }
}

#[cfg(feature = "engine_storage")]
pub(crate) use presentation::relink_frame;

fn distance(a: Vec3, b: Vec3) -> f64 {
    let [x, y, z] = [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
    // SAFETY: libm takes a scalar sum of squares and returns a scalar.
    unsafe { sqrt(f64::from(x*x + y*y + z*z)) }
}

fn sine(phase: f64) -> f64 {
    // SAFETY: libm's scalar sine has no pointer or callback preconditions.
    unsafe { sin(phase) }
}

#[forbid(unsafe_code)]
impl Lights<'_> {
    fn choose(&self, key: i32, owner: Option<Vec3>, hint: usize) -> Option<usize> {
        if key != 0 && self.lights[hint].key == key { return Some(hint); }
        let mut expired = None;
        for (i, dl) in self.lights.iter().enumerate() {
            if key != 0 && dl.key == key { return Some(i); }
            if expired.is_none() && f64::from(dl.die) < self.now {
                if key == 0 { return Some(i); }
                expired = Some(i);
            }
        }
        if expired.is_some() { return expired; }

        // The dead band prevents nearby and distant lights swapping places
        // on successive frames. Unowned temporary lights always get a slot.
        if owner.is_some_and(|org| distance(org, self.eye) > 600.0) { return None; }
        let (mut victim, mut worst, mut far) = (0, 0.0, 0.0);
        for (i, dl) in self.lights.iter().enumerate() {
            let dist = distance(dl.origin, self.eye) as f32;
            let score = dist - dl.radius.abs();
            if i == 0 || score > worst { (victim, worst, far) = (i, score, dist); }
        }
        if owner.is_some() && far < 1200.0 { None } else { Some(victim) }
    }

    fn alloc(&mut self, key: i32, owner: Option<Vec3>) -> &mut Light {
        let hash = key as u32 as usize % self.state.hints.len();
        let dl = match self.choose(key, owner, self.state.hints[hash] as usize) {
            Some(i) => {
                if key != 0 { self.state.hints[hash] = i as u16; }
                &mut self.lights[i]
            }
            None => &mut self.state.discard,
        };
        *dl = Light { key, color: [1.0; 4], ..Light::default() };
        dl
    }

    fn emit(&mut self, key: i32, org: Vec3, radius: f32, life: f64, rgb: Vec3) -> &mut Light {
        let die = (self.now + life) as f32;
        let dl = self.alloc(key, Some(org));
        dl.origin = org;
        dl.radius = radius;
        dl.die = die;
        dl.color = [rgb[0], rgb[1], rgb[2], 0.7];
        dl
    }

    fn cast(&mut self, key: i32, org: Vec3, gs: &Glow) {
        let style = gs[8] as i32;
        let mut intensity = 1.0;
        if (1..256).contains(&style) {
            let ls = &self.styles[style as usize];
            if (1..=ls.map.len() as i32).contains(&ls.len) {
                let i = ((self.now * 10.0) as i32).rem_euclid(ls.len) as usize;
                intensity = ((ls.map[i] as i32 - 97) * 22) as f32 / 255.0;
            }
        }
        let die = (self.now + 0.001) as f32;
        let dl = self.alloc(key, Some(org));
        dl.die = die;
        dl.origin = core::array::from_fn(|i| org[i] + gs[i + 4]);
        dl.radius = if gs[9] >= 1.0 { gs[9] } else { 200.0 };
        for (i, c) in dl.color.iter_mut().enumerate() {
            if gs[i] != 0.0 { *c = gs[i]; }
            if i < 3 { *c *= intensity; }
        }
    }

    fn profile(&mut self, key: i32, org: Vec3, p: &Profile, rotate: bool, colored: bool) {
        let mut radius = p.radius as f32;
        if p.jitter != 0 {
            radius -= (crate::texteff::TextEff_Rand(&mut self.state.seed) % p.jitter) as f32;
        }
        let now = self.now;
        let dl = self.alloc(key, Some(org));
        dl.origin = org;
        if rotate {
            let phase = f64::from(org[0] + org[1]) + now * 3.0;
            dl.origin[2] = (f64::from(org[2]) + sine(phase) * 16.0) as f32;
        }
        dl.radius = radius;
        dl.die = (now + 0.01) as f32;
        if colored { dl.color[..3].copy_from_slice(&p.color); }
    }
}

/// # Safety
/// Uphold `Pool::borrow` and supply the matching initialized entity prefix
/// at `base`. Finish using the returned light before another pool operation.
unsafe fn alloc_light(
    pool: &Pool, key: i32, layout: &Entities, base: *mut u8, count: i32,
) -> *mut Light {
    // SAFETY: only a live, non-world owner can supply an origin; copy it
    // before lending the lights to the allocator.
    let org = (key > 0 && key < count.min(MAX_EDICTS)).then(|| unsafe {
        *layout.slot(base, key as usize).origin()
    });
    // SAFETY: the caller exclusively lends the pool for this allocation.
    unsafe { pool.borrow() }.alloc(key, org)
}

#[forbid(unsafe_code)]
fn decay(lights: &mut [Light; 128], now: f64, frame: f32) {
    for dl in lights {
        if f64::from(dl.die) < now || dl.decay == 0.0 || dl.radius == 0.0 { continue; }
        if dl.radius > 0.0 {
            dl.radius -= frame * dl.decay;
            if dl.radius < 0.0 { dl.radius = 0.0; }
        } else {
            dl.radius += frame * dl.decay;
            if dl.radius > 0.0 { dl.radius = 0.0; }
        }
    }
}

const FLASH: i32 = 2;
const BRIGHT: i32 = 4;
const DIM: i32 = 8;
const DARK: i32 = 16; // quad in Quake
const FIELD: i32 = 32; // pent in Quake
const LIGHT: i32 = 64;
const NODRAW: i32 = 128;
const TORCH: i32 = 1;
const CAST: i32 = 128;
const NO_LIGHT: i32 = 256;

/// # Safety
/// `base` is the exclusive current actor slot described by `frame.layout`.
unsafe fn visuals(
    frame: &Frame, actor: &mut Actor, base: *mut u8, applied: i32, quake: i32,
) -> i32 {
    // SAFETY: the muzzle hook has returned and the actor slot remains live.
    let mut ent = unsafe { frame.layout.slot(base, 0) };
    if applied == 0 {
        *ent.force() = 0;
        return 0;
    }
    let effects = *ent.effects();
    actor.effects = effects;
    actor.quake = if quake != 0 { effects & (DARK | FIELD) } else { 0 };
    actor.darkfield = effects & !actor.quake & FIELD;
    actor.alias_flash = (effects & FLASH) | (*ent.flags() & FLASH_HELD);
    actor.muzzle = if frame.missile != 0 { effects & FLASH } else { 0 };
    1
}

// Ordered model flags -> particle.h rt_type_t. First match wins, even
// when a magic missile's random particle is skipped.
#[forbid(unsafe_code)]
fn trail(flags: i32) -> i32 {
    const TRAILS: [(u8, i32); 18] = [
        (2, 2), (5, 4), (23, 17), (4, 3), (6, 5), (0, 0), (8, 7), (22, 16),
        (9, 8), (11, 9), (13, 10), (1, 1), (7, 6), (17, 11), (18, 12),
        (19, 13), (20, 14), (21, 15),
    ];
    // Ignore non-trail model flags with a single constant mask. Borrow
    // the priority table; consuming it by value copies it to the stack.
    let mask = TRAILS.iter().fold(0, |mask, &(bit, _)| mask | (1 << bit));
    if flags & mask != 0 {
        for &(bit, kind) in &TRAILS {
            if flags & (1 << bit) != 0 { return kind; }
        }
    }
    -1
}

fn random() -> i32 {
    // SAFETY: libc rand takes no arguments; the client serializes samples.
    unsafe { rand() }
}

fn jitter(radius: i32) -> f32 { (radius + (random() & 31)) as f32 }

#[forbid(unsafe_code)]
impl Light {
    fn muzzle(&mut self, origin: Vec3, forward: &Vec3, now: f64, intensity: f32, rgb: Vec3) {
        for i in 0..3 {
            self.origin[i] = origin[i] + 18.0 * forward[i];
        }
        self.radius = jitter(200) * intensity;
        self.minlight = 32.0;
        self.die = (now + 0.1) as f32;
        self.color = [rgb[0], rgb[1], rgb[2], 0.7];
    }
}

fn muzzle_forward(angles: &Vec3) -> Vec3 {
    extern "C" {
        fn AngleVectors(angles: *const Vec3, forward: *mut Vec3, right: *mut Vec3, up: *mut Vec3);
    }
    let mut forward = [0.0; 3];
    // Both math backends accept null for the unused right and up axes.
    unsafe { AngleVectors(angles, &mut forward, ptr::null_mut(), ptr::null_mut()) };
    forward
}

// Keep the light pool and its scratch state out of the common unlit path.
/// # Safety
/// Uphold `Pool::borrow`. If a profile is supplied, `model` is a live
/// model with the frame's flags offset, disjoint from the light pool.
#[inline(never)]
unsafe fn entity_lights(
    frame: &Frame, actor: &Actor, org: &Vec3, pimp: i32, gs: &Glow,
    model: *const u8, profile: Option<&Profile>,
) {
    // SAFETY: no renderer callback occurs during this lighting pass.
    let mut lights = unsafe { frame.pool.borrow() };
    let key = actor.index;
    let effects = actor.effects;
    // Muzzle flashes belong to the shot, not the standing light of a prop.
    if actor.muzzle != 0 {
        let mut origin = *org;
        origin[2] += 16.0;
        let now = lights.now;
        lights.alloc(key, Some(*org)).muzzle(origin, &actor.forward, now, frame.intensity, [1.0, 1.0, 0.5]);
    }
    if pimp & NO_LIGHT == 0 {
        for (mask, radius, rgb) in [
            (effects & BRIGHT, 400, [0.8, 0.8, 1.0]),
            (effects & DIM, 200, [0.8, 0.6, 0.2]),
            (actor.quake & DARK, 200, [0.25, 0.25, 1.0]),
            (actor.quake & FIELD, 200, [1.0, 0.25, 0.25]),
        ] {
            if mask != 0 {
                let dl = lights.emit(key, *org, jitter(radius) * frame.intensity, 0.001, rgb);
                if mask == BRIGHT { dl.origin[2] += 16.0; }
            }
        }
        if effects & !actor.quake & DARK != 0 {
            let dl = lights.emit(key, *org, jitter(200), 0.001, [1.0; 3]);
            dl.dark = 1;
            dl.color[3] = 1.0;
        }
        if effects & LIGHT != 0 { lights.emit(key, *org, 200.0, 0.001, [0.8, 0.4, 0.2]); }
        if pimp & CAST != 0 {
            lights.cast(key, *org, gs);
        } else if let Some(p) = profile {
            if effects & (BRIGHT | DIM | DARK | LIGHT) == 0 && actor.muzzle == 0 {
                // SAFETY: a selected profile implies a live matching model.
                let flags = unsafe { *model.add(frame.model_flags).cast::<i32>() };
                lights.profile(key, *org, p, flags & 8 != 0, frame.colored != 0);
            }
        } else if frame.torch != 0 && pimp & TORCH != 0 {
            lights.emit(key, *org, 150.0, 0.001, [gs[0], gs[1], gs[2]]).origin[2] += 8.0;
        }
    }
}

// Most actors need no renderer call between lighting and publication. Only
// suspend for a real trail; its callback can consume random numbers, mutate
// the entity, or abort the frame. No borrow crosses that callback.
/// # Safety
/// `base` is the current exclusive slot. Its model and any profile match
/// the target offsets. The frame lends disjoint light and visibility pools.
unsafe fn submit(
    frame: &Frame, actor: &mut Actor, base: *mut u8, pimp: i32, gs: &Glow, flags: i32,
) -> i32 {
    // SAFETY: the host returned the same stable actor slot after its hooks.
    let mut ent = unsafe { frame.layout.slot(base, 0) };
    let model = *ent.model();
    // SAFETY: the live model's profile field is null or points to an
    // initialized profile. No borrow survives the next renderer callback.
    let profile = unsafe { (*model.add(frame.model_profile).cast::<*const Profile>()).as_ref() };
    let profile = profile.filter(|p| {
        frame.profiles != 0 && frame.dynamic != 0 && frame.extra != 0
            // SAFETY: the same target model has an aligned type field.
            && unsafe { *model.add(frame.model_type).cast::<i32>() } == ALIAS
            && (actor.index != frame.view || frame.chase != 0) && actor.effects & NODRAW == 0
            && *ent.alpha() != 1 && (p.torch == 0 || frame.torch != 0)
    });
    if actor.effects != 0 || pimp & (CAST | TORCH) != 0 || profile.is_some() {
        // SAFETY: model, profile and origin stay live and disjoint from lights.
        unsafe { entity_lights(frame, actor, ent.origin(), pimp, gs, model, profile) };
    }
    let kind = trail(flags);
    if kind >= 0 {
        actor.trail_light = if profile.is_none() { kind } else { -1 };
        if kind != 13 || random() & 3 == 0 { return kind; }
        // The random skip suppresses the particle, not the missile light.
        // SAFETY: the previous light borrow has ended; no renderer call ran.
        unsafe { trail_light(frame, actor, ent.origin()) };
    }
    // SAFETY: visibility storage is exclusive and no actor fields are borrowed.
    unsafe { publish(frame, actor.index, ent) };
    -1
}

/// # Safety
/// The frame's light pool must be available exclusively and disjoint from org.
unsafe fn trail_light(frame: &Frame, actor: &Actor, org: &Vec3) {
    // R_RocketTrail consumes the same random stream; sample *after* it.
    let light = match actor.trail_light {
        7 => Some((120, 0.01, [0.8, 0.2, 0.2])),
        16 => Some((120, 0.01, [0.2, 0.8, 0.2])),
        9 => Some((-120, 0.05, [0.2, 0.6, 0.2])),
        11 if frame.extra != 0 => Some((240, 0.01, [0.3, 0.3, 0.8])),
        13 if frame.extra != 0 => Some((240, 0.01, [0.1, 0.1, 0.8])),
        15 if frame.extra != 0 => Some((240, 0.01, [0.9, 0.6, 0.1])),
        _ => None,
    };
    if let Some((radius, life, color)) = light {
        // SAFETY: this is a fresh pool borrow, after any renderer callback.
        unsafe { frame.pool.borrow() }.emit(actor.index, *org, (radius - random() % 20) as f32, life, color);
    }
}

/// # Safety
/// Supply the current frame's stable entity array, live count and client
/// count. Renderer callbacks must preserve pool addresses, release borrowed
/// arguments before returning and report trail cancellation through status.
#[cfg(feature = "cl_entities")]
unsafe fn relink(
    frame: &Frame, actor: &mut Actor, entities: *mut u8, count: *const i32, clients: *const i32,
) -> bool {
    extern "C" {
        fn R_RemoveEfrags(ent: *mut u8);
        fn CL_Muzzle_Apply(ent: *mut u8, old: *mut Vec3) -> i32;
        fn CL_QuakeLights(index: i32, clients: i32) -> i32;
        fn R_DarkFieldParticles(ent: *mut u8);
        fn R_GetPimpFlags(ent: *mut u8, glow: *mut *const Glow) -> i32;
        fn R_GetEntityModelFlags(ent: *mut u8) -> i32;
        fn Host_TryRocketTrail(start: *mut Vec3, end: *mut Vec3, kind: i32) -> i32;
    }
    loop {
        // SAFETY: resample the live count after each callback; next_actor
        // touches only the owned prefix and leaves no field borrowed.
        let action = unsafe { next_actor(frame, actor, entities, *count) };
        if action == 0 { return true; }
        // SAFETY: next_actor selected this in-bounds slot. The handle holds
        // only a raw slot pointer and the immutable layout between hooks.
        let mut ent = unsafe { frame.layout.slot(entities, actor.index as usize) };
        if action == 1 {
            // SAFETY: the stale slot is exclusive for this synchronous unlink.
            unsafe { R_RemoveEfrags(ent.base) };
            continue;
        }
        // SAFETY: the hook receives a live entity and a disjoint trail start.
        let applied = unsafe { CL_Muzzle_Apply(ent.base, &raw mut actor.old) };
        // SAFETY: only scalar client state is sampled after muzzle application.
        let quake = applied != 0 && unsafe { CL_QuakeLights(actor.index, *clients) } != 0;
        // SAFETY: reacquire the same slot after the muzzle and lighting hooks.
        if unsafe { visuals(frame, actor, ent.base, applied, quake as i32) } == 0 { continue; }
        if actor.darkfield != 0 {
            // SAFETY: particle generation sees no outstanding entity borrow.
            unsafe { R_DarkFieldParticles(ent.base) };
        }
        let mut glow = ptr::null();
        // SAFETY: the renderer writes a pointer to its model/override glow
        // array or the static null-glow settings, live through submission.
        let pimp = unsafe { R_GetPimpFlags(ent.base, &mut glow) };
        if actor.alias_flash != 0 {
            // SAFETY: the GL flash hook receives the selected live index.
            unsafe { alias_flash(frame.renderer, actor.index, false) };
        }
        if actor.muzzle != 0 {
            actor.forward = muzzle_forward(ent.angle());
        }
        // SAFETY: flags are read from the current live actor.
        let flags = unsafe { R_GetEntityModelFlags(ent.base) };
        // SAFETY: glow is initialized above and borrowed only until submit
        // returns. The frame owns both visibility and light storage.
        let trail = unsafe { submit(frame, actor, ent.base, pimp, &*glow, flags) };
        if trail >= 0 {
            // The renderer may abort, move the endpoint or remove the model.
            // Do not publish a partial actor or retain borrows over the call.
            // SAFETY: the target origin offset denotes one writable Vec3.
            let end = unsafe { ent.base.add(frame.layout.origin).cast() };
            // SAFETY: start and end are distinct and the checked host wrapper
            // traps cancellation before returning to this Rust frame.
            if unsafe { Host_TryRocketTrail(&raw mut actor.old, end, trail) } != 0 { return false; }
            // SAFETY: read the possibly moved endpoint only after success.
            unsafe { trail_light(frame, actor, ent.origin()) };
            // SAFETY: publication reloads model and alpha from the stable slot.
            unsafe { publish(frame, actor.index, ent) };
        }
    }
}

/// # Safety
/// The actor's current model is null or valid for the target layout.
/// The frame exclusively owns the count and initialized visibility slots.
unsafe fn publish(frame: &Frame, index: i32, mut ent: Entity<'_>) {
    *ent.force() = 0;
    if (index == frame.view && frame.chase == 0) || *ent.effects() & NODRAW != 0 { return; }
    if frame.renderer != 0 {
        let model = *ent.model();
        // SAFETY: a surviving model has the target's aligned type field.
        let kind = if model.is_null() { ALIAS } else { unsafe { *model.add(frame.model_type).cast::<i32>() } };
        if h2_cl_visible(frame.renderer, kind, i32::from(*ent.alpha()), ent.draw()) == 0 { return; }
    }
    // Empty replay frames may have a null list. Keep renderer filtering
    // above this check: it also updates the actor's draw flags.
    if frame.capacity <= 0 { return; }
    // SAFETY: the frame owns the pointer array and separate count. No
    // renderer callback runs while either is borrowed.
    unsafe {
        let list = core::slice::from_raw_parts_mut(frame.visible, frame.capacity as usize);
        crate::cl_visible::append(list, &mut *frame.count, || ent.base);
    }
}

#[no_mangle]
pub extern "C" fn h2_cl_visible(renderer: i32, kind: i32, alpha: i32, draw: &mut i32) -> i32 {
    if renderer != 0 && kind != 0 {
        if alpha == 1 { return 0; }
        // WEBSOFT reads the alpha itself and must not inherit a drawflag.
        if renderer == 2 && alpha != 0 && alpha < 255 { *draw |= 128; }
    }
    1
}
