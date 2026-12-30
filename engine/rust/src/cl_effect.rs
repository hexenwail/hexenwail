// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Persistent renderer entities from hexen2/cl_effect.c. A single effect can
// own several slots, so this is independent of the client's active effects.
// Both clients replace a wire index by freeing its old children first.
// If the pool or visedict list is full, release any children acquired
// for the new effect and leave that index empty; never evict another
// effect. HW multi-effects try each of three indices independently.
// In contrast, HW temporary debris in cl_hw_tent_fx.inc can evict a live
// explosion per piece. Neither policy applies to keyed streams (cl_stream.rs).

#![deny(unsafe_op_in_unsafe_fn)]

// HW and H2 agree through CE_BONESHRAPNEL. The integrated client appends
// HW-only renderers after the H2 expansion effects. The two aliases reuse
// existing H2 renderers; the later expansion ranges skip H2's CE_CHUNK.
#[no_mangle]
pub extern "C" fn HWCL_TranslateEffectType(wire: i32) -> i32 {
    match wire {
        1..=41 => wire,
        42..=49 => wire + 21,
        50 => 15, // small explosion
        51 => 13, // split flash uses the small blue flash
        52..=56 => wire + 19,
        57..=66 => wire - 12,
        67..=73 => wire - 11,
        74 => 42, // flame stream
        _ => 0,
    }
}

// Preflight without advancing MSG. Zero means truncated, -1 means unknown.
// HW field widths are independent of the H2 protocol selected for playback.
/// # Safety
/// `packet` must remain readable for `packet_size` bytes during this call.
unsafe fn hw_effect_end(
    wire: i32, packet: *const u8, cursor: i32, packet_size: i32,
) -> i32 {
    if cursor < 0 || packet_size < cursor {
        return 0;
    }
    let remaining = packet_size - cursor;
    let width = match wire {
        1 => 32, // rain
        2 | 40 | 42 | 43 | 45 | 47 | 48 | 53 => 18,
        3 | 54 => 10, // quake, drill
        4 | 20..=23 | 26 | 27 | 35 | 37 | 39 | 56 | 58 | 70 | 71 | 73 | 74 => 22,
        5..=19 | 24 | 25 | 28..=34 | 36 | 38 | 50 | 51 | 55 | 57 | 59..=69 | 72 => 6,
        41 | 46 => 42, // shrapnel, bone ball
        49 => 9, // scarab chain
        44 | 52 => {
            // Eight-byte pose, optional crossbow count and seed, then
            // turned and active masks. Even a three-bolt shot can carry
            // all five optional poses; high mask bits add no poses.
            let header = if wire == 44 { 10 } else { 12 };
            if remaining < header {
                return 0;
            }
            // SAFETY: the complete header fits in the caller's packet.
            let turned = unsafe { *packet.add((cursor + header - 2) as usize) };
            header + 8 * (turned & 31).count_ones() as i32
        }
        _ => return -1,
    };
    if remaining < width {
        return 0;
    }
    cursor + width
}

#[repr(C)]
pub struct HWStartResult {
    wire: i32,
    known_layout: i32,
}

#[cfg(feature = "engine_storage")]
use crate::msg_io::{msg_badread, msg_readcount, MSG_ReadByte};
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    static mut msg_badread: i32;
    static mut msg_readcount: i32;
    fn MSG_ReadByte() -> i32;
}

/// # Safety
/// Own the active MSG cursor. `packet` must be its readable `size`-byte
/// buffer. Callbacks may consume fields but must not replace the packet.
unsafe fn dispatch_start<E>(
    packet: *const u8,
    size: i32,
    translate: impl FnOnce(i32) -> i32,
    render: impl FnOnce(i32, i32) -> Result<(), E>,
) -> Result<HWStartResult, E> {
    // SAFETY: MSG bounds both header bytes on the caller's active packet.
    let (slot, wire) = unsafe { (MSG_ReadByte(), MSG_ReadByte()) };
    let handled = HWStartResult { wire: -1, known_layout: 1 };
    // SAFETY: the same cursor owns the sticky read status.
    if unsafe { msg_badread } != 0 {
        return Ok(handled);
    }
    // SAFETY: the cursor still refers to this packet. Preflight finishes
    // before any callback can read the payload or replace an effect.
    let end = unsafe { hw_effect_end(wire, packet, msg_readcount, size) };
    if end < 0 {
        return Ok(HWStartResult { wire, known_layout: 0 });
    }
    if end == 0 {
        // SAFETY: report truncation on the exclusively owned cursor.
        unsafe { msg_badread = 1 };
        return Ok(handled);
    }
    let kind = translate(wire);
    if kind != 0 {
        render(slot, kind)?;
    }
    // Unsupported renderers and partially allocated volleys still occupy
    // the complete wire record (#213).
    // SAFETY: preflight bounded the end in the still-active packet.
    unsafe { msg_readcount = end };
    Ok(if kind == 0 { HWStartResult { wire, known_layout: 1 } } else { handled })
}

// Standalone wire fixture: use its renderer and MSG cursor, not the live pool.
/// # Safety
/// Own the fixture's MSG cursor and renderer. `packet` must be the active
/// `size`-byte buffer and remain live throughout both callbacks.
#[cfg(all(not(feature = "engine_storage"), not(test)))]
#[no_mangle]
pub unsafe extern "C" fn CL_ParseHWEffect(packet: *const u8, size: i32) -> HWStartResult {
    extern "C" {
        fn available_renderer(wire: i32) -> i32;
        fn observe_start(slot: i32, kind: i32);
    }
    // SAFETY: the fixture accepts any wire byte and observes only a
    // preflighted slot with an available renderer.
    let translate = |wire| unsafe { available_renderer(wire) };
    let render = |slot, kind| {
        unsafe { observe_start(slot, kind) };
        Ok::<_, core::convert::Infallible>(())
    };
    // SAFETY: both callbacks use the fixture's packet without replacing it.
    let Ok(result) = unsafe { dispatch_start(packet, size, translate, render) };
    result
}

type Slots = [u32; 8];

// Choose the lowest unused index, not the most recently released one. Only
// occupied bits need to travel with a rewind; the count was redundant.
#[forbid(unsafe_code)]
fn reserve(used: &mut Slots) -> Option<usize> {
    for (i, word) in used.iter_mut().enumerate() {
        if *word != u32::MAX {
            let bit = word.trailing_ones();
            *word |= 1 << bit;
            return Some(i * 32 + bit as usize);
        }
    }
    None
}

#[forbid(unsafe_code)]
fn release(used: &mut Slots, index: i32) {
    // Some effects have optional children or fail partway through creation.
    if let Some(word) = used.get_mut(index as usize / 32) {
        *word &= !(1 << (index & 31));
    }
}

#[cfg(all(feature = "engine_storage", feature = "cl_demo"))]
pub(crate) use live::REWIND;

#[cfg(feature = "engine_storage")]
pub(crate) use live::required_model;

#[cfg(feature = "engine_storage")]
mod live {
    use super::*;
    use crate::cl_storage::{cl, cl_numvisedicts, cl_visedicts, RenderEntity};
    use crate::msg_io::{MSG_ReadAngle as angle, MSG_ReadByte as byte, MSG_ReadCoord as coord};
    use crate::vm_callback::VmResult;
    use core::{mem::zeroed, ptr};

    const ENTITY_COUNT: usize = 256;
    // SAFETY: both entity layouts consist of numbers and nullable pointers.
    static mut EFFECT_ENTITIES: [RenderEntity; ENTITY_COUNT] = unsafe { zeroed() };
    static mut USED: Slots = [0; 8];
    use crate::server_client_h2::map::effect_types::{Effect, Xbow};
    type Vec3 = [f32; 3];

    struct Volley {
        origin: Vec3,
        right: Vec3,
        sheep: i32,
    }

    static mut HW_EFFECT_SEED: u32 = 0;
    #[cfg(feature = "cl_demo")]
    pub(crate) const REWIND: [crate::cl_demo::Region; 3] = {
        use crate::cl_demo::region;
        [
            region(&raw mut EFFECT_ENTITIES),
            region(&raw mut USED),
            region(&raw mut HW_EFFECT_SEED),
        ]
    };

    extern "C" {
        fn AngleVectors(a: *const Vec3, f: *mut Vec3, r: *mut Vec3, u: *mut Vec3);
    }

    /// # Safety
    /// Own the active MSG cursor at a volley origin or turned bolt.
    unsafe fn bolt_pose() -> (Vec3, Vec3) {
        // SAFETY: MSG bounds each of the three coordinates and two angles.
        unsafe { ([coord(), coord(), coord()], [angle(), angle(), 0.0]) }
    }

    /// # Safety
    /// Own the packet cursor and effect RNG. `x` is the newly cleared
    /// crossbow payload, not borrowed by another reader.
    unsafe fn read_volley(x: &mut Xbow, sheep: i32) -> (Volley, &'static core::ffi::CStr) {
        // SAFETY: both variants begin with the same checked pose.
        let (origin, angles) = unsafe { bolt_pose() };
        x.angle = angles;
        if sheep == 0 {
            // SAFETY: only the crossbow carries these two checked bytes.
            (x.bolts, x.seed) = unsafe { (byte().min(5), byte()) };
        } else {
            x.bolts = 5;
        }
        // SAFETY: both variants end the header with two checked masks.
        (x.turned, x.active) = unsafe { (byte() & 31, byte() & 31) };
        let mut right = [0.0; 3];
        // SAFETY: input and outputs are disjoint; up is optional.
        unsafe { AngleVectors(&x.angle, &mut x.velocity, &mut right, ptr::null_mut()) };
        crate::cl_stream::direction(&mut x.velocity);
        // SAFETY: the client exclusively owns this rewindable seed.
        unsafe { HW_EFFECT_SEED = x.seed as u32 };
        x.ent = [-1; 5];
        let v = Volley {
            origin,
            right,
            sheep,
        };
        let name = match (sheep, x.bolts) {
            (0, 5) => c"models/flaming.mdl",
            (0, _) => c"models/arrow.mdl",
            _ => c"models/polymrph.spr",
        };
        (v, name)
    }

    // Read one bolt at a time. A full pool or a failed model load must
    // stop *before* consuming the next turned bolt's optional coordinates.
    /// # Safety
    /// Continue the active volley at an index below its five-bolt bound,
    /// with exclusive MSG, seed and child pool access and a live colormap.
    unsafe fn read_bolt(x: &mut Xbow, v: &Volley, index: i32, map: *mut u8) -> Option<usize> {
        let i = index as usize;
        // SAFETY: each draw temporarily borrows the client seed; no callback
        // runs inside the generator.
        let random = |scale| unsafe {
            crate::effect_seed::scaled(&mut *(&raw mut HW_EFFECT_SEED), scale)
        };
        x.gone[i] = 1.0 + random(2.0);
        let turned = x.turned & (1 << i) != 0;
        let mut aim = x.velocity;
        if turned {
            // SAFETY: turned bolts alone carry these five checked fields.
            let (origin, angles) = unsafe { bolt_pose() };
            x.origin[i] = origin;
            // SAFETY: only forward is requested; both vectors are local.
            unsafe { AngleVectors(&angles, &mut aim, ptr::null_mut(), ptr::null_mut()) };
        } else {
            x.origin[i] = v.origin;
        }
        // VectorScale evaluated its multiplier once per axis. A single
        // speed draw would change both the trajectory and all later bolts.
        x.vel[i] = aim.map(|axis| {
            axis * if v.sheep != 0 {
                700.0
            } else {
                800.0 + random(500.0)
            }
        });
        if !turned {
            let spread = if v.sheep != 0 {
                index * 75 - 150
            } else {
                index * 100 - (x.bolts - 1) * 50
            };
            for axis in 0..3 {
                let mut side = v.right[axis] * spread as f32;
                if v.sheep == 0 {
                    side = (side as f64 * 0.333) as f32;
                    x.origin[i][axis] = (v.origin[axis] as f64 + 0.05 * side as f64) as f32;
                }
                x.vel[i][axis] += side;
            }
        }
        // SAFETY: this volley owns its pool allocation and live colormap.
        let slot = unsafe { new_entity(map) };
        x.ent[i] = slot;
        let slot = usize::try_from(slot).ok()?;
        // SAFETY: the newly reserved slot is private until the bolt links.
        unsafe { EFFECT_ENTITIES[slot].origin = x.origin[i] };
        Some(slot)
    }

    extern "C" {
        fn CL_Muzzle_HWEffectMoved(idx: i32, ent: *mut RenderEntity);
    }

    fn orientation(v: Vec3) -> Vec3 {
        crate::orientation::angles(v, crate::cl_stream::fast_sqrt, |a| a as f32)
    }

    extern "C" {
        fn R_ParticleExplosion(origin: *const Vec3);
        fn CL_Muzzle_NewEffect(idx: i32, ent: *mut RenderEntity);
        fn CL_Muzzle_NewHWEffect(idx: i32);
    }

    crate::vm_export!(CL_MultiHWEffect, CL_TryMultiHWEffect, multi_effect() -> i32);
    /// # Safety
    /// Own the live client packet and effect pools. Host model loads must
    /// report cancellation through the checked boundary.
    unsafe fn multi_effect() -> VmResult<i32> {
        // SV_ParseMultiEffect only writes raven power. Any other type has
        // no known extent: return its ID without guessing at a payload.
        // SAFETY: MSG bounds the type byte on the active packet.
        let wire = unsafe { byte() };
        if wire != 53 {
            return Ok(wire);
        }
        // A short volley must not replace even the first live effect.
        // SAFETY: the packet stays live for these nine checked reads;
        // no effect is touched until the sticky error flag has been read.
        let (origin, velocity, slots, bad) = unsafe {
            let origin = [coord(), coord(), coord()];
            let velocity = [coord(), coord(), coord()];
            let slots = [byte(), byte(), byte()];
            (origin, velocity, slots, crate::msg_io::msg_badread)
        };
        if bad != 0 {
            return Ok(-1);
        }
        // SAFETY: the current renderer owns a live palette.
        let map = unsafe { crate::cl_parse_h2::renderer_colormap() };
        for idx in slots {
            // SAFETY: each complete byte selects a slot, and kind 72
            // initializes its cleared missile payload even on duplicate ids.
            unsafe { start_effect(idx, 72) };
            let m = unsafe { &mut cl.effects[idx as usize].data.missile };
            m.origin = origin;
            m.velocity = velocity;
            // SAFETY: the payload borrow ends before the checked model load.
            if !unsafe { init_effect(idx, 1, 0.0, map) }? {
                // SAFETY: only this attempt's children can be live here.
                unsafe { free(idx as usize) };
            }
        }
        // SAFETY: the renderer consumes the local position synchronously.
        unsafe { R_ParticleExplosion(&origin) };
        Ok(-1)
    }

    /// # Safety
    /// Own the current packet and client effect state. Active effects must
    /// retain the initialized payload and children selected by their kind.
    #[no_mangle]
    pub unsafe extern "C" fn CL_TurnHWEffect() -> i32 {
        // SAFETY: MSG checks every field against the current packet.
        let (idx, origin, velocity) = unsafe {
            let idx = byte();
            crate::msg_io::MSG_ReadFloat(); // obsolete interpolation timestamp
            let origin = [coord(), coord(), coord()];
            let velocity = [coord(), coord(), coord()];
            (idx, origin, velocity)
        };
        // Consume every field before publishing a move, even on a short read.
        // SAFETY: the same client thread owns the sticky read status.
        if unsafe { crate::msg_io::msg_badread } != 0 {
            return 0;
        }
        // SAFETY: a complete byte indexes the 256-entry table.
        let e = unsafe { &mut cl.effects[idx as usize] };
        match e.kind {
            40 | 41 | 67 | 68 | 72 => {
                // SAFETY: these kinds own a missile child. The muzzle hook
                // may restore its origin via a saved pointer, so don't take
                // a Rust reference to the child until the hook has returned.
                let m = unsafe { &mut e.data.missile };
                let ent = unsafe { &raw mut EFFECT_ENTITIES[m.entity as usize] };
                unsafe { CL_Muzzle_HWEffectMoved(idx, ent); }
                let ent = unsafe { &mut *ent };
                // HW snaps to the raw server position, leaving launch origin intact.
                ent.origin = origin;
                m.velocity = velocity;
                m.angle = orientation(velocity);
            }
            63 | 64 => {
                // SAFETY: both star variants have an allocated base entity.
                let star = unsafe { &mut e.data.star };
                unsafe { EFFECT_ENTITIES[star.entities[0] as usize].origin = origin };
                star.velocity = velocity;
            }
            _ => (),
        }
        1
    }

    fn redirect(ent: &mut RenderEntity, angles: &Vec3, origin: Vec3, vel: &mut Vec3) {
        let speed = crate::cl_stream::fast_sqrt(crate::cl_stream::squared(*vel));
        ent.angles = *angles;
        let mut forward = [0.0; 3];
        // SAFETY: AngleVectors reads the supplied angles synchronously;
        // forward is a distinct output, and the unused outputs are optional.
        unsafe { AngleVectors(angles, &mut forward, ptr::null_mut(), ptr::null_mut()) };
        *vel = forward.map(|v| v * speed);
        ent.origin = origin;
    }

    /// # Safety
    /// Own the active MSG cursor and live effect and renderer pools on the
    /// client thread. Consume the entire wire update before borrowing a slot.
    #[no_mangle]
    pub unsafe extern "C" fn CL_UpdateHWEffect() -> i32 {
        // SAFETY: MSG bounds both header bytes on the active packet.
        let read_byte = || unsafe { byte() };
        let idx = read_byte();
        let wire = read_byte();
        // The wire type determines the tail even for a stale slot or an
        // unavailable renderer. Do not borrow the pool until it is complete.
        let mut command = 0;
        let mut extra = 0;
        let mut value = 0.0;
        let mut angles = [0.0; 3];
        let mut origin = [0.0; 3];
        // SAFETY: the selected MSG readers bound each scalar and set the
        // sticky error on truncation. No other reader runs during decoding.
        let read_coord = || unsafe { coord() };
        let read_origin = || [read_coord(), read_coord(), read_coord()];
        match wire {
            // SAFETY: the scarab payload is a single MSG short.
            49 => extra = unsafe { crate::msg_io::MSG_ReadShort() },
            44 | 52 | 54 => {
                command = read_byte();
                if wire == 54 && command == 0 {
                    origin = read_origin();
                    extra = read_byte();
                } else if wire != 54 && command & 1 != 0 {
                    value = read_coord();
                } else {
                    // SAFETY: pitch and yaw use the same bounded cursor.
                    angles = unsafe { [-angle(), angle(), 0.0] };
                    if wire == 54 || command & 128 != 0 {
                        origin = read_origin();
                    }
                }
            }
            // PF_updateeffect sends just the header for all other types.
            // Return the ID for the client's once-per-type diagnostic.
            _ => return wire,
        }
        // SAFETY: no intervening packet or callback can reset the error.
        if unsafe { crate::msg_io::msg_badread } != 0 {
            return -1;
        }
        let kind = HWCL_TranslateEffectType(wire);
        // SAFETY: both vectors are local and the live slot is checked below.
        unsafe { apply_update(idx, kind, command, value, &angles, &origin, extra) };
        -1
    }

    /// # Safety
    /// Own the live pools and keep both input vectors disjoint from them
    /// throughout the update, including during muzzle callbacks.
    unsafe fn apply_update(
        idx: i32, kind: i32, command: i32, value: f32, angles: &Vec3, origin: &Vec3, extra: i32,
    ) {
        // SAFETY: the client exclusively owns the table. Validate the
        // foreign index and kind before selecting a union member.
        let effects = unsafe { &mut *(&raw mut cl.effects) };
        let Some(e) = effects.get_mut(idx as usize) else {
            return;
        };
        if kind != e.kind {
            return;
        }
        match kind {
            70 => {
                // SAFETY: kind 70 selects the scarab chain payload.
                let chain = unsafe { &mut e.data.chain };
                chain.material = extra >> 12;
                chain.owner = extra & 0xfff;
                chain.state = if chain.owner == 0 { 2 } else { 1 };
            }
            73 => {
                if command == 0 {
                    // SAFETY: the drill impact supplies a live input point.
                    unsafe { projectile_impact(kind, extra, origin) };
                    return;
                }
                // SAFETY: a live drill owns one missile. Allow the muzzle
                // hook to restore the child before taking its mutable borrow.
                let m = unsafe { &mut e.data.missile };
                let ent = unsafe { &raw mut EFFECT_ENTITIES[m.entity as usize] };
                unsafe { CL_Muzzle_HWEffectMoved(idx, ent); }
                let ent = unsafe { &mut *ent };
                m.origin = *origin;
                redirect(ent, angles, *origin, &mut m.velocity);
            }
            65 | 71 => {
                // SAFETY: both volley kinds use the same crossbow payload.
                let x = unsafe { &mut e.data.xbow };
                let bolt = (command >> 4) & 7;
                if bolt >= 5 || bolt >= x.bolts {
                    return;
                }
                let b = bolt as usize;
                // A late correction can refer to a bolt already released.
                let slot = x.ent[b] as usize;
                if slot >= ENTITY_COUNT {
                    return;
                };
                // SAFETY: the live bolt was checked above; the hook can
                // restore its origin through the original raw pointer.
                let ent = unsafe { &raw mut EFFECT_ENTITIES[slot] };
                unsafe { CL_Muzzle_HWEffectMoved(idx, ent); }
                let ent = unsafe { &mut *ent };
                if command & 1 != 0 {
                    x.active &= !(1 << b);
                    if x.bolts == 5 {
                        // SAFETY: snapshot the current client clock.
                        let now = unsafe { cl.time };
                        x.gone[b] = if command & 128 != 0 {
                            now as f32
                        } else {
                            (x.gone[b] as f64 + now) as f32
                        };
                    }
                    let mut forward = x.vel[b];
                    crate::cl_stream::direction(&mut forward);
                    ent.origin = core::array::from_fn(|i| x.origin[b][i] + value * forward[i]);
                    // SAFETY: the renderer reads the corrected position
                    // synchronously and does not mutate this child.
                    unsafe { projectile_impact(kind, command, &ent.origin) };
                } else {
                    if command & 128 != 0 {
                        x.origin[b] = *origin;
                    }
                    redirect(ent, angles, x.origin[b], &mut x.vel[b]);
                }
            }
            _ => (),
        }
    }

    // Read the fixed payload before renderer/model work. Volley messages are
    // interleaved with allocation, so their decoder remains per bolt.
    /// # Safety
    /// Own the current packet and effect table. `index` is a valid slot
    /// byte and the cursor points to the payload for `kind` and `hw`.
    unsafe fn read_effect(index: i32, kind: i32, hw: i32) -> f32 {
        use crate::msg_io::{MSG_ReadFloat as float, MSG_ReadShort as short};
        // SAFETY: MSG bounds each primitive on the client's active packet.
        // No host work runs between header and payload reads.
        let byte = || unsafe { byte() };
        let short = || unsafe { short() };
        let float = || unsafe { float() };
        let point = || unsafe { [coord(), coord(), coord()] };
        let vector = || [float(), float(), float()];
        // SAFETY: the negotiated protocol describes the current packet.
        let (protocol, js) = unsafe { crate::cl_parse_h2::effect_protocol() };
        let mut skin = 0.0;
        // SAFETY: a nonnegative byte selects one of 256 slots. Replacement
        // clears its entire numeric union before the kind-specific writes.
        unsafe { start_effect(index, kind) };
        let d = unsafe { &mut cl.effects[index as usize].data };
        match kind {
            1 | 43 => {
                // SAFETY: rain and snow share the cleared rain arm.
                let rain = unsafe { &mut d.rain };
                rain.min = point();
                rain.max = point();
                if kind == 1 {
                    rain.size = point();
                    rain.dir = point();
                    rain.color = short();
                    rain.count = short();
                    rain.wait = float();
                } else {
                    rain.flags = byte();
                    rain.dir = point();
                    rain.count = byte();
                }
            }
            2 => {
                // SAFETY: kind 2 selects the cleared fountain arm.
                let f = unsafe { &mut d.fountain };
                f.pos = point();
                // SAFETY: wire_angle reads the negotiated checked format.
                f.angle = core::array::from_fn(|_| unsafe {
                    crate::cl_parse_h2::wire_angle(hw == 0 && js != 0)
                });
                f.movedir = point();
                f.color = short();
                f.count = byte();
                // SAFETY: the three writable axes are distinct from angles.
                unsafe { AngleVectors(&f.angle, &mut f.forward, &mut f.right, &mut f.up) };
            }
            3 => {
                // SAFETY: kind 3 selects the cleared quake arm.
                let q = unsafe { &mut d.quake };
                q.origin = point();
                q.radius = float();
            }
            4 | 20..=23 | 26 | 27 | 35 | 37 | 42 | 46 | 59 | 60 | 62 | 75 => {
                // SAFETY: these moving sprites share the smoke arm.
                let smoke = unsafe { &mut d.smoke };
                smoke.origin = point();
                smoke.velocity = vector();
                smoke.framelength = float();
                // Mission pack smoke carries an extra frame; HW ripple never does.
                if kind != 75 && hw == 0 && protocol > 18 {
                    smoke.frame = float();
                }
            }
            // SAFETY: these four kinds select the cleared flash arm.
            10 | 12..=14 => unsafe { d.flash.origin = point() },
            18 | 44 => {
                // SAFETY: rider and gravity well share the rider arm.
                let rider = unsafe { &mut d.rider };
                rider.origin = point();
                if kind == 44 {
                    rider.color = short();
                    rider.lifetime = float();
                }
            }
            38 | 39 => {
                // SAFETY: both puff and body use the teleporter arm.
                let t = unsafe { &mut d.teleporter };
                t.origin = point();
                if kind == 39 {
                    t.velocity[0] = vector();
                    skin = float();
                }
                t.framelength = 0.05;
            }
            40 | 41 | 67 | 68 | 72 | 73 => {
                // SAFETY: the matched projectile kinds select missile.
                let m = unsafe { &mut d.missile };
                m.origin = point();
                if kind == 73 {
                    // SAFETY: the drill has two checked byte angles.
                    m.angle = unsafe { [angle(), angle(), 0.0] };
                    m.speed = short() as f32;
                    let mut forward = [0.0; 3];
                    // SAFETY: the local forward vector is the only output.
                    unsafe { AngleVectors(&m.angle, &mut forward, ptr::null_mut(), ptr::null_mut()) };
                    m.velocity = forward.map(|a| a * m.speed);
                } else {
                    m.velocity = vector();
                    if matches!(kind, 41 | 67) || (kind == 40 && hw == 0) {
                        m.angle = vector();
                        m.angular = vector();
                    }
                }
            }
            55 => {
                // SAFETY: kind 55 selects the cleared debris payload.
                let chunk = unsafe { &mut d.chunk };
                chunk.origin = point();
                chunk.material = byte() as u8;
                chunk.source_velocity = point();
                chunk.count = byte() as u8;
            }
            63 | 64 => {
                // SAFETY: both star kinds select the star arm.
                let star = unsafe { &mut d.star };
                star.origin = point();
                star.velocity = vector();
            }
            66 | 69 | 70 => {
                // SAFETY: both tripmines and the scarab use chain.
                let chain = unsafe { &mut d.chain };
                chain.origin = point();
                if kind == 70 {
                    let owner = short();
                    chain.tag = byte();
                    chain.material = owner >> 12;
                    chain.owner = owner & 0xfff;
                    chain.height = 16.0;
                } else {
                    chain.velocity = vector();
                }
            }
            74 => {
                // SAFETY: kind 74 selects the cleared bubble arm.
                let bubble = unsafe { &mut d.bubble };
                bubble.owner = short();
                bubble.offset = core::array::from_fn(|_| byte() as f32);
                bubble.count = byte();
            }
            // All remaining base-game sprites carry only the impact point.
            5..=9 | 11 | 15..=17 | 19 | 24 | 25 | 28..=34 | 36 | 45 | 47..=54 | 56..=58 | 61 => {
                // SAFETY: stationary sprites use the smoke origin too.
                unsafe { d.smoke.origin = point() };
            }
            _ => (), // Volley continuation or unknown type reported by the host.
        }
        skin
    }

    #[cfg(not(feature = "platform_web_soft"))]
    mod decals {
        use super::Vec3;
        const IMPACT: i32 = 0;
        pub(super) const BLOOD: i32 = 1;
        const SCORCH: i32 = 2;
        extern "C" {
            pub(super) fn R_AddDecal(origin: &Vec3, kind: i32);
        }

        /// # Safety
        /// The GL renderer and its decal pool must be live on this thread.
        pub(super) unsafe fn sprite(kind: i32, mut origin: Vec3) {
            let decal = match kind {
                28 | 29 | 47 => IMPACT,
                // BecomeExplosion lifts the floor sprite above the actual blast.
                17 => {
                    origin[2] -= 64.0;
                    SCORCH
                }
                7 | 8 | 15 | 16 | 19 | 31..=34 | 36 | 51 | 53 | 54 | 56 | 61 => SCORCH,
                _ => return,
            };
            // SAFETY: the renderer immediately consumes the local point.
            unsafe { R_AddDecal(&origin, decal) };
        }

        /// # Safety
        /// Call with the GL decal pool live on the renderer thread.
        pub(super) unsafe fn projectile(kind: i32, command: i32, origin: &Vec3) {
            // HW GetImpactType packs material above the crossbow hit bit.
            // The drill sends the material alone, not a THINGTYPE value.
            const RED_FLESH: i32 = 4;
            let decal = match kind {
                73 if command == RED_FLESH => BLOOD,
                71 if command & 14 == RED_FLESH => BLOOD,
                71 if command & 128 == 0 => IMPACT,
                _ => return,
            };
            // SAFETY: the renderer consumes the borrowed origin synchronously.
            unsafe { R_AddDecal(origin, decal) };
        }
    }

    /// # Safety
    /// Call with live particle and (on GL) decal pools on the client thread.
    unsafe fn projectile_impact(kind: i32, command: i32, origin: &Vec3) {
        extern "C" {
            fn rand() -> i32;
        }
        #[cfg(not(feature = "platform_web_soft"))]
        // SAFETY: GL owns the active decal pool for this impact.
        unsafe { decals::projectile(kind, command, origin) };
        #[cfg(feature = "platform_web_soft")]
        let _ = command;
        let radius = if kind == 73 { 24.0 } else { 20.0 };
        // SAFETY: the client serializes libc RNG calls.
        let color = if kind == 65 { 144 + unsafe { rand() } % 16 } else { 308 };
        // SAFETY: the renderer reads this point only for the call.
        unsafe { R_RunParticleEffect4(origin, radius, color, 2, 20) };
    }

    /// # Safety
    /// The client's nonnull world model must have a loaded, stable BSP and
    /// collision hull. `origin` may not alias world geometry.
    unsafe fn clear_impact(kind: i32, origin: &mut Vec3) {
        use crate::world_trace::{
            SV_HullPointContents, SV_RecursiveHullCheck, Trace, CONTENTS_SOLID,
        };
        // SAFETY: world storage is stable on the client thread.
        let world = unsafe { cl.world };
        if !matches!(kind, 15 | 16 | 19 | 29 | 32 | 33) || world.is_null() {
            return;
        }
        // SAFETY: the checked model has a live point hull for both traces.
        let hull = unsafe { crate::sv_model_h2::first_hull(world) };
        // SAFETY: hull node zero is the world root and each query borrows
        // three writable floats only for the duration of the trace.
        let solid = |p: &mut Vec3| unsafe {
            SV_HullPointContents(hull, 0, p.as_mut_ptr()) == CONTENTS_SOLID
        };
        // The wire carries a point, not a plane. Probe both sides of the
        // rounded contact to find the wall normal, independent of the camera.
        for axis in 0..3 {
            let (mut a, mut b) = (*origin, *origin);
            a[axis] -= 0.5;
            b[axis] += 0.5;
            if solid(&mut a) {
                core::mem::swap(&mut a, &mut b);
            } else if !solid(&mut b) {
                continue;
            }
            let mut hit = Trace::sweep(b, ptr::null_mut());
            // SAFETY: the stable world hull, disjoint local endpoints and
            // initialized sweep remain live through the collision query.
            unsafe {
                SV_RecursiveHullCheck(hull, 0, 0.0, 1.0, a.as_mut_ptr(), b.as_mut_ptr(), &mut hit);
            }
            if hit.startsolid != 0 || hit.fraction == 1.0 {
                continue;
            }
            // Push half a blast radius out, stopping before any second wall.
            let mut end = hit.endpos;
            advance(&mut end, 12.0, hit.plane.normal);
            let mut moved = Trace::sweep(end, ptr::null_mut());
            // SAFETY: the second trace uses the same live hull, a fresh
            // sweep and nonoverlapping local endpoints.
            unsafe {
                SV_RecursiveHullCheck(
                    hull,
                    0,
                    0.0,
                    1.0,
                    hit.endpos.as_mut_ptr(),
                    end.as_mut_ptr(),
                    &mut moved,
                );
            }
            if moved.startsolid == 0 && moved.allsolid == 0 {
                *origin = moved.endpos;
            }
            break;
        }
    }

    // Model loading can abort the host. Keep the recovery point in C and
    // stop packet or frame work before issuing another draw or wire read.
    /// # Safety
    /// Run with the checked client model loader live. Callers must allow
    /// host callbacks during loading and stop on cancellation.
    pub(crate) unsafe fn required_model(name: &core::ffi::CStr) -> VmResult<*mut u8> {
        extern "C" {
            fn Host_TryRequiredModel(name: *const core::ffi::c_char, out: *mut *mut u8) -> i32;
        }
        let mut model = ptr::null_mut();
        // SAFETY: the name is terminated and the output is local writable
        // storage; neither pointer is retained by the checked loader.
        crate::vm_callback::status(unsafe { Host_TryRequiredModel(name.as_ptr(), &mut model) })?;
        Ok(model)
    }

    crate::vm_export!(CL_ParseEffect, CL_TryParseEffect, parse_effect());
    crate::vm_export!(
        CL_ParseHWEffect,
        CL_TryParseHWEffect,
        parse_hw_effect(packet: *const u8, size: i32) -> HWStartResult
    );

    /// # Safety
    /// Own the H2 message cursor and client/renderer state as in `begin_effect`.
    unsafe fn parse_effect() -> VmResult<()> {
        // SAFETY: MSG checks both header bytes on the current H2 packet.
        let (idx, kind) = unsafe { (byte(), byte()) };
        if idx < 0 {
            return Ok(());
        }
        // SAFETY: a nonnegative byte selects a slot; H2 uses the wire kind.
        unsafe { begin_effect(idx, kind, 0) }
    }

    /// # Safety
    /// Own the HW message cursor and client/renderer state as in `begin_effect`.
    /// `packet` must be the active `size`-byte MSG buffer, and model loads
    /// must not replace the packet while rendering.
    unsafe fn parse_hw_effect(packet: *const u8, size: i32) -> VmResult<HWStartResult> {
        // SAFETY: dispatch only renders a valid slot and preflighted payload.
        let render = |slot, kind| unsafe { begin_effect(slot, kind, 1) };
        // SAFETY: the cursor belongs to this packet throughout dispatch.
        unsafe { dispatch_start(packet, size, |wire| HWCL_TranslateEffectType(wire), render) }
    }

    /// # Safety
    /// Own the client packet, world and renderer state. `idx` is a slot
    /// byte and the cursor points to the payload for `kind` and `hw`.
    /// Model callbacks may inspect but not replace the in-flight effect.
    unsafe fn begin_effect(idx: i32, kind: i32, hw: i32) -> VmResult<()> {
        // SAFETY: the current renderer owns a live palette.
        let map = unsafe { crate::cl_parse_h2::renderer_colormap() };
        // SAFETY: the checked slot and kind came from this packet's header.
        let skin = unsafe { read_effect(idx, kind, hw) };
        if !(1..=75).contains(&kind) {
            // SAFETY: the checked host receives a static diagnostic.
            return unsafe { crate::vm_callback::host_error(c"CL_ParseEffectInternal: bad type".as_ptr()) };
        }
        // SAFETY: read_effect initialized the arm for this validated kind.
        let started = unsafe { init_effect(idx, hw, skin, map) }?;
        // SAFETY: no Rust borrow of the slot survives into these hooks.
        // HW may query several children via CL_EffectMissileEntity; H2
        // only receives a successfully allocated kind-40 missile.
        unsafe {
            match started {
                false => free(idx as usize),
                _ if hw != 0 => CL_Muzzle_NewHWEffect(idx),
                _ if cl.effects[idx as usize].kind == 40 => {
                    // Only a local bone shard starts at the hand; shrapnel starts at impact.
                    let slot = cl.effects[idx as usize].data.missile.entity;
                    CL_Muzzle_NewEffect(idx, &raw mut EFFECT_ENTITIES[slot as usize]);
                }
                _ => (),
            }
        }
        Ok(())
    }

    /// # Safety
    /// The index is a newly started, decoded effect. The client owns the
    /// cursor, pool and renderer; checked loads may inspect but not recycle
    /// the effect or its reserved children.
    unsafe fn init_effect(index: i32, hw: i32, skin: f32, map: *mut u8) -> VmResult<bool> {
        extern "C" {
            fn rand() -> i32;
        }
        let index = index as usize;
        // SAFETY: the wire byte selects an initialized effect on this thread.
        let (kind, valid) = unsafe { (cl.effects[index].kind, crate::msg_io::msg_badread == 0) };
        // SAFETY: allocation only modifies the separate child pool, using
        // this client's colormap. RNG draws are serialized by the client.
        let allocate = || unsafe { new_entity(map) };
        let random = || unsafe { rand() };
        match kind {
            1..=3 | 18 | 43 | 44 | 74 => (),
            4..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                // SAFETY: only the four reversing sprites use flash; all
                // others in this arm have a decoded smoke payload.
                let e = unsafe { &mut cl.effects[index] };
                let (slot, origin, frame) = if matches!(kind, 10 | 12..=14) {
                    let f = unsafe { &mut e.data.flash };
                    (&mut f.entity, f.origin, 0.0)
                } else {
                    let s = unsafe { &mut e.data.smoke };
                    (&mut s.entity, s.origin, s.frame)
                };
                #[cfg(not(feature = "platform_web_soft"))]
                if valid {
                    // SAFETY: GL's decal pool is live and origin is local.
                    unsafe { decals::sprite(kind, origin) };
                }
                *slot = allocate();
                if *slot < 0 {
                    return Ok(false);
                }
                let slot = *slot as usize;
                // SAFETY: the child was just reserved by this effect.
                let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                ent.origin = origin;
                if valid {
                    // SAFETY: the current world is stable during tracing.
                    unsafe { clear_impact(kind, &mut ent.origin) };
                }
                if kind == 75 {
                    // SAFETY: ripples always use the smoke payload.
                    unsafe { cl.effects[index].data.smoke.framelength = 0.05 };
                }
                let name = sprite_model(kind, frame, ent, random);
                // SAFETY: neither the sprite nor child is borrowed while
                // the checked loader runs. Publish only a successful load.
                let model = unsafe { required_model(name) }?;
                unsafe { EFFECT_ENTITIES[slot].model = model };
            }
            38 | 39 => {
                // SAFETY: both teleporter variants use this arm. Mark
                // unallocated children before any fallible allocation.
                let t = unsafe { &mut cl.effects[index].data.teleporter };
                let count = if kind == 38 { 8 } else { 1 };
                t.entities[..count].fill(-1);
                for i in 0..count {
                    let slot = allocate();
                    if slot < 0 {
                        return Ok(false);
                    }
                    // SAFETY: reacquire the payload after any prior load.
                    // Both origin and child index belong to this teleporter.
                    let t = unsafe { &mut cl.effects[index].data.teleporter };
                    t.entities[i] = slot;
                    let slot = slot as usize;
                    unsafe { EFFECT_ENTITIES[slot].origin = t.origin };
                    if kind == 38 {
                        let (sin, cos) = sin_cos(i as f32 * 0.125, true);
                        t.velocity[i] = [10.0 * cos, 10.0 * sin, 0.0];
                        // SAFETY: reservation survives the checked model load.
                        let model = unsafe { required_model(c"models/telesmk2.spr") }?;
                        let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                        ent.model = model;
                        ent.drawflags = 128;
                    } else {
                        // SAFETY: reacquire the body only after loading.
                        let model = unsafe { required_model(c"models/teleport.mdl") }?;
                        let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                        ent.model = model;
                        ent.drawflags = 8 | 128;
                        ent.scale = 100;
                        ent.skin = crate::c_cast::cvt_c(skin);
                    }
                }
            }
            40 | 41 | 67 | 68 | 72 | 73 => {
                // SAFETY: all matched kinds use the missile arm.
                let m = unsafe { &mut cl.effects[index].data.missile };
                if kind == 40 && hw != 0 {
                    m.angle = orientation(m.velocity);
                    m.angular[0] = (random() % 1554 - 777) as f32;
                } else if matches!(kind, 68 | 72) {
                    m.angle = orientation(m.velocity);
                }
                m.entity = allocate();
                if m.entity < 0 {
                    return Ok(false);
                }
                // SAFETY: the checked allocation gives this missile its child.
                let slot = m.entity as usize;
                let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                ent.origin = m.origin;
                if kind != 40 && kind != 41 {
                    ent.angles = m.angle;
                }
                let name = match kind {
                    40 => c"models/boneshot.mdl",
                    41 => c"models/boneshrd.mdl",
                    67 => c"models/bonelump.mdl",
                    68 => {
                        m.angular[2] = 1000.0;
                        c"models/vindsht1.mdl"
                    }
                    72 => c"models/ravproj.mdl",
                    _ => c"models/scrbstp1.mdl",
                };
                // SAFETY: the static name and slot survive the checked load.
                let model = unsafe { required_model(name) }?;
                unsafe { EFFECT_ENTITIES[slot].model = model };
            }
            55 => {
                #[cfg(not(feature = "platform_web_soft"))]
                // SAFETY: kind 55 carries debris material and requested count.
                let c = unsafe { &cl.effects[index].data.chunk };
                #[cfg(not(feature = "platform_web_soft"))]
                if valid && c.material == 4 && c.count != 0 {
                    // SAFETY: GL reads the chunk position synchronously.
                    unsafe { decals::R_AddDecal(&c.origin, decals::BLOOD) };
                }
                // SAFETY: the freshly decoded chunk owns no children yet.
                return unsafe { start_chunks(index, map) };
            }
            63 | 64 => {
                // SAFETY: both kinds own a star payload with three slots.
                let s = unsafe { &mut cl.effects[index].data.star };
                s.angle = orientation(s.velocity);
                s.angular[2] = (300 + random() % 300) as f32;
                s.entities = [-1; 3];
                let n = if kind == 63 { 3 } else { 2 };
                for slot in &mut s.entities[..n] {
                    *slot = allocate();
                    if *slot < 0 {
                        return Ok(false);
                    }
                }
                for i in 0..n {
                    // SAFETY: all n children were reserved above. Reacquire
                    // the star after each host callback, before reading it.
                    let s = unsafe { &cl.effects[index].data.star };
                    let slot = s.entities[i] as usize;
                    let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                    ent.origin = s.origin;
                    if i == 0 {
                        ent.angles = s.angle;
                        // SAFETY: the base remains reserved while loading.
                        let model = unsafe { required_model(c"models/ball.mdl") }?;
                        unsafe { EFFECT_ENTITIES[slot].model = model };
                    } else {
                        let name = if kind == 63 {
                            c"models/star.mdl"
                        } else {
                            c"models/glowball.mdl"
                        };
                        // SAFETY: no entity borrow survives the loader.
                        let model = unsafe { required_model(name) }?;
                        let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                        ent.model = model;
                        ent.drawflags = 7;
                        ent.absolute_light = 127;
                    }
                }
                // SAFETY: model loading left the active star in place.
                let s = unsafe { &mut cl.effects[index].data.star };
                s.scale = 0.3;
                s.scale_dir = 1;
            }
            65 | 71 => {
                // SAFETY: the volley continuation belongs to this packet;
                // read_volley caps the count at the five available children.
                let x = unsafe { &mut cl.effects[index].data.xbow };
                let (v, name) = unsafe { read_volley(x, (kind == 65) as i32) };
                for i in 0..x.bolts {
                    // SAFETY: reacquire the same payload after each load;
                    // this bolt's optional fields are next on the cursor.
                    let x = unsafe { &mut cl.effects[index].data.xbow };
                    let Some(slot) = (unsafe { read_bolt(x, &v, i, map) }) else {
                        return Ok(false);
                    };
                    // SAFETY: read_bolt reserved this slot. Do not borrow
                    // the volley or the child through the checked load.
                    unsafe { EFFECT_ENTITIES[slot].angles = orientation(x.vel[i as usize]) };
                    let model = unsafe { required_model(name) }?;
                    unsafe { EFFECT_ENTITIES[slot].model = model };
                }
            }
            66 | 69 | 70 => {
                // SAFETY: chain and tripmines use this payload.
                let c = unsafe { &mut cl.effects[index].data.chain };
                c.entity = allocate();
                if c.entity < 0 {
                    return Ok(false);
                }
                // SAFETY: allocation succeeded and this child is private.
                let slot = c.entity as usize;
                let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                // The stationary tripmine sends its endpoint as velocity.
                ent.origin = if kind == 69 { c.velocity } else { c.origin };
                let name = if kind == 70 {
                    c"models/scrbpbdy.mdl"
                } else {
                    c"models/twspike.mdl"
                };
                // SAFETY: only the index survives this checked load.
                let model = unsafe { required_model(name) }?;
                unsafe { EFFECT_ENTITIES[slot].model = model };
            }
            _ => unreachable!(),
        }
        Ok(true)
    }

    // Selection happens after successful allocation: an exhausted pool must
    // not consume the random draw for an on-fire sprite.
    #[forbid(unsafe_code)]
    fn sprite_model(
        kind: i32,
        frame: f32,
        ent: &mut RenderEntity,
        random: impl FnOnce() -> i32,
    ) -> &'static core::ffi::CStr {
        const TRANSLUCENT: i32 = 128;
        const ABS_LIGHT: i32 = 7;
        const TORCH: i32 = 3;
        match kind {
            4 | 10..=14 | 20..=23 | 26 | 27 | 60 => ent.drawflags = TRANSLUCENT,
            35 | 46 => {
                ent.drawflags = TRANSLUCENT | ABS_LIGHT;
                ent.absolute_light = if kind == 35 { 127 } else { 51 };
            }
            42 | 62 => {
                ent.drawflags = TRANSLUCENT | if kind == 42 { ABS_LIGHT } else { 0 };
                ent.absolute_light = 255;
                ent.frame = crate::c_cast::cvt_c(frame);
            }
            53 => {
                ent.drawflags = ABS_LIGHT;
                ent.absolute_light = 255;
            }
            58 => {
                ent.drawflags = TORCH;
                ent.angles[2] = 90.0;
                ent.scale = 255;
            }
            75 => {
                ent.drawflags = TRANSLUCENT;
                ent.angles[0] = 90.0;
            }
            _ => (),
        }
        let model = match kind {
            4 | 23 => c"models/whtsmk1.spr",
            5 => c"models/bspark.spr",
            6 | 57 => c"models/spark.spr",
            7 => c"models/fcircle.spr",
            8 => c"models/xplod29.spr",
            9 => c"models/sm_white.spr",
            10 => c"models/gryspt.spr",
            11 => c"models/yr_flsh.spr",
            12 => c"models/bluflash.spr",
            13 => c"models/sm_blue.spr",
            14 => c"models/redspt.spr",
            15 => c"models/sm_expld.spr",
            16 => c"models/bg_expld.spr",
            17 => c"models/fl_expld.spr",
            19 => c"models/xpspblue.spr",
            20 => c"models/grnsmk1.spr",
            21 => c"models/grysmk1.spr",
            22 => c"models/redsmk1.spr",
            24 => c"models/rspark.spr",
            25 => c"models/gspark.spr",
            26 => c"models/telesmk1.spr",
            27 => c"models/telesmk2.spr",
            28 => c"models/icehit.spr",
            29 => c"models/medhit.spr",
            30 => c"models/mezzoref.spr",
            31 => c"models/flrexpl2.spr",
            32 => c"models/xbowexpl.spr",
            33 => c"models/gen_expl.spr",
            34 => c"models/mm_expld.spr",
            35 => c"models/ghost.spr",
            36 => c"models/bonexpld.spr",
            37 => c"models/rcloud.spr",
            42 => c"models/flamestr.spr",
            45 => c"models/xplsn_1.spr",
            46 => c"models/muzzle1.spr",
            47 => c"models/axplsn_2.spr",
            48 | 59 => c"models/firewal1.spr",
            49 => c"models/firewal5.spr",
            50 => c"models/firewal4.spr",
            51 => c"models/Bluexp3.spr",
            52 => c"models/axplsn_1.spr",
            53 => c"models/axplsn_5.spr",
            54 => c"models/fboom.spr",
            56 => c"models/pow.spr",
            58 => c"models/vorpshok.mdl",
            60 => c"models/firewal2.spr",
            61 => c"models/biggy.spr",
            75 => c"models/ripple.spr",
            62 => match random() & 3 {
                0 => c"models/firewal1.spr",
                1 => c"models/firewal2.spr",
                _ => c"models/firewal3.spr",
            },
            _ => unreachable!(),
        };
        model
    }

    // HX_FRAME_TIME is a C double literal, unlike the per-message smoke
    // interval. Round back to float on each subtraction, not once per tick.
    const FRAME: f64 = 0.05;

    // Retain C's double subtraction and float store. A very large clock
    // can round the subtraction back to itself; never retry a stalled tick.
    #[forbid(unsafe_code)]
    fn tick(time: &mut f32, step: f64) -> bool {
        if (*time as f64) < step {
            return false;
        }
        let next = (*time as f64 - step) as f32;
        if next < *time {
            *time = next;
            return true;
        }
        false
    }

    /// # Safety
    /// `e` is a live sprite with an allocated child and any nonnull model
    /// is loaded. The client exclusively owns its visible list for this pass.
    unsafe fn advance_sprite(e: &mut Effect, dt: f32, glows: bool) -> bool {
        use crate::sv_model_h2::numframes;
        let kind = e.kind;
        if matches!(kind, 10 | 12..=14) {
            // SAFETY: reversing flashes own one initialized flash child.
            let f = unsafe { &mut e.data.flash };
            let ent = unsafe { &mut EFFECT_ENTITIES[f.entity as usize] };
            f.time += dt;
            if !ent.model.is_null() {
                // SAFETY: this sprite's checked model is still loaded.
                let last = unsafe { numframes(ent.model) } - 1;
                while tick(&mut f.time, FRAME) {
                    if ent.frame >= last {
                        f.reverse = 1;
                    }
                    ent.frame += if f.reverse == 0 { 1 } else { -1 };
                }
            }
            if f.reverse != 0 && ent.frame <= 0 {
                return false;
            }
            // SAFETY: the child is complete and lives through rendering.
            unsafe { link_entity(ent) };
            return true;
        }
        // SAFETY: the remaining sprite kinds have the smoke payload and
        // own its single child in the separate renderer pool.
        let s = unsafe { &mut e.data.smoke };
        let ent = unsafe { &mut EFFECT_ENTITIES[s.entity as usize] };
        if kind == 58 {
            // Lightning shock shrinks per update, not per animation tick.
            if matches!(ent.skin, 0 | 1) {
                ent.skin ^= 1;
            }
            ent.scale -= 10;
            if ent.scale <= 10 {
                return false;
            }
        } else {
            s.time += dt;
            let ripple = kind == 75;
            let limit = if ripple {
                10
            } else if ent.model.is_null() {
                0
            } else {
                // SAFETY: a nonnull sprite model remains loaded this frame.
                unsafe { numframes(ent.model) }
            };
            if matches!(
                kind,
                4 | 20..=23 | 26 | 27 | 35 | 37 | 42 | 46 | 59 | 60 | 62 | 75
            ) {
                let step = if s.framelength == 0.0 {
                    FRAME as f32
                } else {
                    s.framelength
                };
                if step < 0.0 || (s.time >= step && s.time - step == s.time) {
                    return false;
                }
                if !ripple {
                    let scale = dt / step;
                    for (x, v) in ent.origin.iter_mut().zip(s.velocity) {
                        *x += scale * v;
                    }
                }
                while s.time >= step {
                    ent.frame = ent.frame.wrapping_add(1);
                    if ripple {
                        ent.angles[1] += 1.0;
                    }
                    s.time -= step;
                }
            } else {
                let step = if kind == 8 { FRAME * 2.0 } else { FRAME };
                while tick(&mut s.time, step) {
                    ent.frame += 1;
                }
            }
            if ent.model.is_null() && !ripple || ent.frame >= limit {
                return false;
            }
            if kind == 46 && !glows {
                return true;
            }
        }
        // SAFETY: the sprite owns the child through this render pass.
        unsafe { link_entity(ent) };
        true
    }

    extern "C" {
        static mut r_origin: Vec3;
        fn R_RainEffect(top: &Vec3, size: &Vec3, x: i32, y: i32, z: i32, color: i32, count: i32);
        fn R_SnowEffect(min: &Vec3, max: &Vec3, flags: i32, dir: &Vec3, count: i32);
        fn R_RunParticleEffect2(
            pos: &Vec3,
            min: &Vec3,
            max: &Vec3,
            color: i32,
            kind: i32,
            count: i32,
        );
        fn R_RunQuakeEffect(pos: &Vec3, radius: f32);
        fn RiderParticle(count: i32, pos: &Vec3);
        fn GravityWellParticle(count: i32, pos: &Vec3, color: i32);
    }

    /// # Safety
    /// `e` is rain or snow; the current view and particle pool are live.
    unsafe fn weather(e: &mut Effect, dt: f32) {
        // SAFETY: both weather kinds use the initialized rain arm.
        let r = unsafe { &mut e.data.rain };
        r.next += dt;
        if e.kind == 1 {
            if r.next >= r.wait {
                let top = [r.min[0], r.min[1], r.max[2]];
                let [x, y, z] = r.dir.map(crate::c_cast::cvt_c);
                // SAFETY: the renderer reads both vectors synchronously.
                unsafe { R_RainEffect(&top, &r.size, x, y, z, r.color, r.count) };
                r.next = 0.0;
            }
        } else if r.next as f64 >= 0.10 {
            // Distance to the footprint, not the centre: large brushes must
            // snow everywhere inside, even when the volume is far overhead.
            let gap = |i: usize| {
                // SAFETY: view origin is stable for this weather update.
                let eye = unsafe { r_origin[i] };
                if eye < r.min[i] {
                    r.min[i] - eye
                } else if eye > r.max[i] {
                    eye - r.max[i]
                } else {
                    0.0
                }
            };
            let (x, y) = (gap(0), gap(1));
            if x * x + y * y < 1024.0 * 1024.0 {
                // SAFETY: the renderer consumes the live weather vectors.
                unsafe { R_SnowEffect(&r.min, &r.max, r.flags, &r.dir, r.count) };
                r.next = 0.0;
            }
        }
    }

    /// # Safety
    /// `e` is a decoded fountain; the client particle pool is live.
    unsafe fn fountain(e: &Effect) {
        const FAST_GRAVITY: i32 = 2;
        // SAFETY: kind 2 initializes the fountain basis and color.
        let f = unsafe { &e.data.fountain };
        let spread = |side: f32, up: f32| -> Vec3 {
            core::array::from_fn(|i| {
                (side * f.right[i] * f.movedir[0]
                    + side * f.forward[i] * f.movedir[1]
                    + up * f.up[i] * f.movedir[2])
                    * 15.0
            })
        };
        // SAFETY: the renderer only reads these vectors during this call.
        unsafe {
            R_RunParticleEffect2(
                &f.pos,
                &spread(-3.0, 2.0),
                &spread(3.0, 10.0),
                f.color,
                FAST_GRAVITY,
                f.count,
            );
        }
    }

    // The software renderer samples its 2048-entry table, while GL
    // evaluates the rounded single-precision angle directly.
    fn sin_cos(turns: f32, puff: bool) -> (f32, f32) {
        let rad = (turns as f64 * core::f64::consts::TAU) as f32;
        #[cfg(feature = "platform_web_soft")]
        {
            extern "C" {
                static sincos_tab: [f32; 4096];
            }
            let phase = if puff {
                turns as f64
            } else {
                rad as f64 / core::f64::consts::TAU
            };
            let i = ((phase * 2048.0) as usize & 2047) * 2;
            // SAFETY: the immutable software table holds 2048 pairs and
            // the mask bounds the last index at 4095.
            unsafe { (sincos_tab[i], sincos_tab[i + 1]) }
        }
        #[cfg(not(feature = "platform_web_soft"))]
        {
            extern "C" {
                fn sinf(x: f32) -> f32;
                fn cosf(x: f32) -> f32;
            }
            let _ = puff;
            // SAFETY: libm accepts any scalar float, with no pointers.
            unsafe { (sinf(rad), cosf(rad)) }
        }
    }

    /// # Safety
    /// `e` is a live rider or gravity well. The client owns the particle
    /// and screen-shift state for the frame.
    unsafe fn orbit(e: &mut Effect, dt: f32) -> bool {
        let rider = e.kind == 18;
        // SAFETY: both kinds select the rider payload.
        let r = unsafe { &mut e.data.rider };
        r.time += if rider { dt } else { dt * 2.0 };
        // Advance at most one stage per frame, including after a long pause.
        if r.time >= 1.0 {
            r.time -= 1.0;
            if rider {
                r.stage += 1;
            }
        }
        // SAFETY: the client clock is stable during the orbit update.
        if !rider && (r.lifetime as f64) < unsafe { cl.time } {
            return false;
        }
        let (sin, cos) = sin_cos(r.time, false);
        let mut pos = r.origin;
        pos[0] += sin * 30.0;
        pos[1] += cos * 30.0;
        if rider {
            // SAFETY: the particle call consumes a local point synchronously.
            unsafe { RiderParticle(if r.stage <= 6 { r.stage + 1 } else { 0 }, &pos) };
            if r.stage == 7 {
                // SAFETY: the bonus shift is disjoint from the rider payload.
                unsafe { cl.shifts[2] = [255, 255, 255, 256] };
            }
            r.stage <= 13
        } else {
            extern "C" {
                fn rand() -> i32;
            }
            // SAFETY: single-threaded RNG and a local particle origin.
            unsafe { GravityWellParticle(rand() % 8, &pos, r.color) };
            true
        }
    }

    /// # Safety
    /// A body owns one child, puffs own eight; nonnull models and visible
    /// list storage must be live for this client frame.
    unsafe fn teleporter(e: &mut Effect, dt: f32) -> bool {
        // SAFETY: the matched kinds select the teleporter payload.
        let t = unsafe { &mut e.data.teleporter };
        t.time += dt;
        // SAFETY: both variants always reserve a first child.
        let first = unsafe { &mut EFFECT_ENTITIES[t.entities[0] as usize] };
        let body = e.kind == 39;
        while tick(&mut t.time, FRAME) {
            if body {
                first.scale -= 15;
            } else {
                first.frame += 1;
            }
        }
        if body {
            first.angles[1] += 45.0;
            if first.scale <= 10 {
                return false;
            }
            // SAFETY: the body stays live through rendering.
            unsafe { link_entity(first) };
        } else {
            let frame = first.frame;
            // SAFETY: the puff model is loaded when nonnull.
            if first.model.is_null() || frame >= unsafe { crate::sv_model_h2::numframes(first.model) } {
                return false;
            }
            let scale = dt / t.framelength;
            for i in 0..8 {
                // SAFETY: all eight puffs were allocated together. The
                // first-child borrow ended before revisiting slot zero.
                let ent = unsafe { &mut EFFECT_ENTITIES[t.entities[i] as usize] };
                for axis in 0..3 {
                    ent.origin[axis] += scale * t.velocity[i][axis];
                }
                ent.frame = frame;
                // SAFETY: the puff is initialized for this frame.
                unsafe { link_entity(ent) };
            }
        }
        true
    }

    extern "C" {
        fn CL_Muzzle_EffectTrail(ent: *const RenderEntity, start: *mut Vec3, end: *mut Vec3)
            -> i32;
        fn Mod_PointInLeaf(point: *const Vec3, world: *mut u8) -> *const crate::brush_types::Leaf;
        fn R_RocketTrail(start: *mut Vec3, end: *mut Vec3, kind: i32);
        fn R_RunParticleEffect4(pos: *const Vec3, radius: f32, color: i32, kind: i32, count: i32);
    }

    #[forbid(unsafe_code)]
    fn advance(pos: &mut Vec3, dt: f32, velocity: Vec3) {
        for i in 0..3 {
            pos[i] += dt * velocity[i];
        }
    }

    /// # Safety
    /// `e` is an initialized missile owning a live child. Muzzle and
    /// renderer callbacks run synchronously on the client thread.
    unsafe fn missile(e: &mut Effect, dt: f32) {
        // SAFETY: the active missile kind owns this payload and child.
        let m = unsafe { &mut e.data.missile };
        let ent = unsafe { &mut EFFECT_ENTITIES[m.entity as usize] };
        let mut old = ent.origin;
        advance(&mut ent.origin, dt, m.velocity);
        advance(&mut ent.angles, dt, m.angular);
        match e.kind {
            40 | 41 => m.time += dt,
            67 | 73 => {
                extern "C" {
                    fn rand() -> i32;
                }
                // The trail follows the muzzle slide, not the raw server path.
                let mut end = ent.origin;
                // SAFETY: the hook uses the child's identity and updates
                // only the two distinct local endpoints.
                if unsafe { CL_Muzzle_EffectTrail(ent, &mut old, &mut end) >= 0 } {
                    if e.kind == 73 {
                        // SAFETY: the trail may write both local vectors.
                        unsafe { R_RocketTrail(&mut old, &mut end, 12) };
                    } else {
                        // SAFETY: client RNG, synchronous local point read.
                        unsafe { R_RunParticleEffect4(&end, 10.0, 368 + rand() % 16, 3, 3) };
                    }
                }
            }
            72 => {
                m.time += dt;
                while tick(&mut m.time, FRAME) {
                    ent.frame = (ent.frame + 1) & 7;
                }
            }
            _ => (),
        }
        // SAFETY: this child remains live for the visible pass.
        unsafe { link_entity(ent) };
    }

    /// # Safety
    /// `e` owns a star's base and optional overlay children. The client
    /// has exclusive access to the current visible list.
    unsafe fn star(e: &mut Effect, dt: f32) {
        // SAFETY: both star kinds use this initialized payload.
        let s = unsafe { &mut e.data.star };
        let growing = s.scale_dir != 0;
        s.scale = (s.scale as f64 + if growing { 0.05 } else { -0.05 }) as f32;
        if growing && s.scale >= 1.0 {
            s.scale_dir = 0;
        }
        if !growing && s.scale as f64 <= 0.01 {
            s.scale_dir = 1;
        }
        // SAFETY: slot zero always identifies the allocated base.
        let base = unsafe { &mut EFFECT_ENTITIES[s.entities[0] as usize] };
        advance(&mut base.origin, dt, s.velocity);
        advance(&mut base.angles, dt, s.angular);
        let pos = base.origin;
        // SAFETY: the base is complete for this frame.
        unsafe { link_entity(base) };
        for &slot in &s.entities[1..] {
            if slot < 0 {
                continue;
            }
            // SAFETY: each nonnegative overlay owns a distinct child.
            let ent = unsafe { &mut EFFECT_ENTITIES[slot as usize] };
            ent.origin = pos;
            ent.scale = (s.scale * 100.0) as i32;
            // SAFETY: this overlay remains live for rendering.
            unsafe { link_entity(ent) };
        }
    }

    #[forbid(unsafe_code)]
    fn bolt_count(x: &Xbow) -> usize {
        // MSG_ReadByte returns -1 for a truncated bolt count.
        x.bolts.clamp(0, x.ent.len() as i32) as usize
    }

    /// # Safety
    /// `index` selects a live volley with reserved children. The client
    /// owns the renderer and packet state; checked model callbacks must
    /// preserve the volley and its children.
    unsafe fn bolts(index: usize, dt: f32) -> VmResult<()> {
        // SAFETY: both volley kinds have the same initialized xbow arm.
        let kind = unsafe { cl.effects[index].kind };
        let count = bolt_count(unsafe { &cl.effects[index].data.xbow });
        for i in 0..count {
            // SAFETY: the index and payload stay live after each checked
            // model load; take a new borrow for each bolt.
            let x = unsafe { &mut cl.effects[index].data.xbow };
            if x.ent[i] < 0 {
                continue;
            }
            let slot = x.ent[i] as usize;
            if x.active & (1 << i) != 0 {
                // SAFETY: a nonnegative active bolt owns this child.
                let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                advance(&mut ent.origin, dt, x.vel[i]);
                if kind == 65 {
                    extern "C" {
                        fn rand() -> i32;
                    }
                    // The original used two rand() arguments. Shipped Clang
                    // targets evaluated color first and GCC evaluated count first.
                    // SAFETY: the client serializes these two RNG draws.
                    let (first, second) = unsafe { (rand(), rand()) };
                    let (color, count) =
                        if cfg!(any(target_arch = "wasm32", target_vendor = "apple")) {
                            (first, second)
                        } else {
                            (second, first)
                        };
                    // SAFETY: the particle call only reads this live origin.
                    unsafe {
                        R_RunParticleEffect4(&ent.origin, 7.0, 144 + color % 15, 6, 1 + count % 5);
                    }
                }
            } else {
                // Only five-bolt crossbows keep a stuck bolt and then explode it.
                if kind != 71 || x.bolts != 5 || x.state[i] >= 2 {
                    continue;
                }
                // SAFETY: this thread owns the current client clock.
                if x.state[i] == 0 && x.gone[i] as f64 <= unsafe { cl.time } {
                    x.state[i] = 1;
                    // SAFETY: no payload or child borrow crosses the host
                    // callback. On success the bolt still owns this slot.
                    let model = unsafe { required_model(c"models/xbowexpl.spr") }?;
                    let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                    ent.model = model;
                    ent.frame = 0;
                    unsafe { cl.effects[index].data.xbow.gone[i] = (cl.time + FRAME * 2.0) as f32 };
                }
                // SAFETY: resume the current bolt after any model callback.
                let x = unsafe { &mut cl.effects[index].data.xbow };
                if x.state[i] == 1 {
                    // SAFETY: the exploding bolt owns this child; the clock
                    // remains stable while advancing its animation.
                    let ent = unsafe { &mut EFFECT_ENTITIES[slot] };
                    let now = unsafe { cl.time };
                    while x.gone[i] as f64 <= now {
                        let next = (x.gone[i] as f64 + FRAME * 0.75) as f32;
                        if next == x.gone[i] {
                            // At large absolute times a float can no longer
                            // represent the next deadline. Retire this bolt.
                            x.state[i] = 2;
                            break;
                        }
                        ent.frame += 1;
                        x.gone[i] = next;
                    }
                    // SAFETY: the nonnull model came from the active loader.
                    if x.state[i] == 2 || ent.model.is_null()
                        || ent.frame >= unsafe { crate::sv_model_h2::numframes(ent.model) }
                    {
                        x.state[i] = 2;
                        continue;
                    }
                }
            }
            // SAFETY: this live child has finished updating for the frame.
            unsafe { link_entity(&raw mut EFFECT_ENTITIES[slot]) };
        }
        Ok(())
    }

    /// # Safety
    /// Read only while the client entity table and its count are stable.
    unsafe fn owner_origin(owner: i32) -> Option<Vec3> {
        // SAFETY: the signed wire id must also fit the live entity prefix.
        if owner <= 0 || owner >= unsafe { cl.num_entities } {
            return None;
        }
        // SAFETY: the client owns the table and only a copied origin escapes.
        let entities = unsafe { &*(&raw const crate::cl_storage::cl_entities) };
        let ent = entities.get(owner as usize)?;
        (ent.baseline.flags & 1 != 0).then_some(ent.origin)
    }

    /// # Safety
    /// `e` is a bubble emitter. The world BSP, entity table and particle
    /// renderer must be live on this thread.
    unsafe fn bubbles(e: &mut Effect, dt: f32) -> bool {
        extern "C" {
            fn rand() -> i32;
        }
        // SAFETY: kind 74 selects the initialized bubble payload.
        let b = unsafe { &mut e.data.bubble };
        b.time += dt;
        if b.time as f64 > 0.1 {
            b.time = 0.0;
            b.count -= 1;
            // SAFETY: owner lookup reads the stable client entity table.
            if let Some(mut pos) = unsafe { owner_origin(b.owner) } {
                advance(&mut pos, 1.0, b.offset);
                // SAFETY: a loaded world returns a live BSP leaf; consume
                // its contents before any particle callback.
                if unsafe { (*Mod_PointInLeaf(&pos, cl.world)).contents } != -3 {
                    return false;
                }
                // SAFETY: client RNG, synchronous particle call on local data.
                unsafe { R_RunParticleEffect4(&pos, 2.0, 406 + rand() % 8, 3, 1) };
            }
        }
        b.count > 0
    }

    /// # Safety
    /// `index` owns an active chain or tripmine child. Effects, stream
    /// slots and checked model loading are owned by the client thread.
    unsafe fn chain(index: usize, dt: f32) -> VmResult<()> {
        // SAFETY: these kinds all use the chain payload and its one child.
        let e = unsafe { &mut cl.effects[index] };
        let c = unsafe { &mut e.data.chain };
        let ent = unsafe { &mut EFFECT_ENTITIES[c.entity as usize] };
        let mut tag = 1;
        if e.kind == 66 {
            advance(&mut ent.origin, dt, c.velocity);
        }
        if e.kind == 70 {
            tag = c.tag;
            let returning = c.state == 2;
            let target = if returning {
                Some(c.origin)
            } else {
                // SAFETY: checked owner lookup copies a live origin.
                unsafe { owner_origin(c.owner) }.map(|mut p| {
                    p[2] += c.height;
                    p
                })
            };
            if let Some(pos) = target {
                let step = if returning { 350.0 } else { 500.0 } * dt;
                let mut dir = core::array::from_fn(|i| pos[i] - ent.origin[i]);
                if c.state == 1 || crate::cl_stream::direction(&mut dir) <= step {
                    if returning {
                        // Reuse the chain's slot. Save its index before switching union arms.
                        let slot = c.entity;
                        e.kind = 14;
                        // SAFETY: the chain borrow has ended. Its initialized
                        // numeric storage also admits the smaller flash arm.
                        let flash = unsafe { &mut e.data.flash };
                        flash.entity = slot;
                        flash.origin = ent.origin;
                        flash.reverse = 0;
                        flash.time = 0.0;
                        // SAFETY: the host sees the new kind and child slot,
                        // with neither borrowed across its checked callback.
                        let model = unsafe { required_model(c"models/redspt.spr") }?;
                        let ent = unsafe { &mut EFFECT_ENTITIES[slot as usize] };
                        ent.model = model;
                        ent.frame = 0;
                        ent.drawflags = 128;
                        return Ok(());
                    }
                    c.state = 1;
                    ent.origin = pos;
                } else {
                    advance(&mut ent.origin, step, dir);
                }
            }
        }
        let (source, dest) = (c.origin, ent.origin);
        // SAFETY: publish this frame's initialized child and pass copied
        // endpoints so stream model loads can query client state.
        unsafe { link_entity(ent) };
        unsafe { crate::cl_stream::effect_stream(index as i32, tag, cl.time, source, dest) }
    }

    /// # Safety
    /// `index` is a freshly decoded chunk. The client owns the pool and
    /// colormap; checked model callbacks must preserve acquired children.
    unsafe fn start_chunks(index: usize, map: *mut u8) -> VmResult<bool> {
        extern "C" {
            fn rand() -> i32;
        }
        // SAFETY: the client serializes the libc draws; no random value
        // may be consumed until its corresponding allocation succeeds.
        let random = || unsafe { rand() };
        // SAFETY: the decoded kind selects the initialized chunk payload.
        let c = unsafe { &mut cl.effects[index].data.chunk };
        // H2 keeps the group through exactly 12 seconds of simulation;
        // HWTE_CHUNK pieces expire individually at their absolute deadline.
        c.time = 12.0;
        c.scale = 30.0 + 2.5 * c.count as f32;
        let requested = (c.count as usize).min(c.entities.len());
        // Count only acquired slots. A partial allocation must not release
        // entity zero through the untouched tail of the array.
        c.count = 0;
        for i in 0..requested {
            // SAFETY: the effect owns this allocation and its colormap.
            let slot = unsafe { new_entity(map) };
            if slot < 0 {
                return Ok(false);
            }
            // SAFETY: reacquire after the previous load, and publish the
            // acquired prefix before any further fallible work.
            let c = unsafe { &mut cl.effects[index].data.chunk };
            c.entities[i] = slot;
            c.count += 1;
            let ent = unsafe { &mut EFFECT_ENTITIES[slot as usize] };
            ent.origin = c.origin;
            // VectorScale drew three multipliers before the three jitters.
            c.velocity[i] = c
                .source_velocity
                .map(|v| (v as f64 * (0.8 + (random() % 4) as f64 / 10.0)) as f32);
            for v in &mut c.velocity[i] {
                *v += ((random() % 140) - 70) as f32;
            }
            ent.angles = core::array::from_fn(|_| (random() % 360) as f32);
            ent.scale = (c.scale + (random() % 40) as f32) as i32;
            let material = c.material;
            let debris = crate::cl_debris::select(material as i32, random() % 100);
            // SAFETY: no borrow of either table survives the checked load.
            let model = unsafe { required_model(debris.name()) }?;
            let ent = unsafe { &mut EFFECT_ENTITIES[slot as usize] };
            ent.model = model;
            ent.skin = debris.skin;
            ent.drawflags = debris.flags;
            if material == 18 {
                ent.frame = random() % 2;
                ent.absolute_light = 127;
            }
        }
        // SAFETY: the payload remains live after the last model callback.
        let c = unsafe { &mut cl.effects[index].data.chunk };
        for spin in &mut c.angular {
            *spin = core::array::from_fn(|_| (random() % 850 - 425) as f32);
        }
        Ok(true)
    }

    /// # Safety
    /// `e` is an initialized chunk with the acquired child prefix recorded
    /// by start_chunks. A loaded BSP and the renderer are live this frame.
    unsafe fn chunks(e: &mut Effect, dt: f32) -> bool {
        // SAFETY: kind 55 selects the initialized chunk arm.
        let c = unsafe { &mut e.data.chunk };
        c.time -= dt;
        if c.time < 0.0 {
            return false;
        }
        for (i, &slot) in c.entities.iter().take(c.count as usize).enumerate() {
            // SAFETY: every recorded child is uniquely owned by this chunk.
            let ent = unsafe { &mut EFFECT_ENTITIES[slot as usize] };
            let mut old = ent.origin;
            advance(&mut ent.origin, dt, c.velocity[i]);
            // SAFETY: the live BSP returns a leaf for the supplied position.
            let moving = unsafe { (*Mod_PointInLeaf(&ent.origin, cl.world)).contents } == -1;
            if moving {
                advance(&mut ent.angles, dt, c.angular[i % 3]);
            } else {
                ent.origin = old;
                c.velocity[i] = [0.0; 3];
            }
            if c.time < dt * 3.0 {
                ent.scale = (ent.scale as f64 * 0.7) as i32;
            }
            // SAFETY: the renderer consumes the visible pointer only after
            // this pass, including the trail's endpoint adjustment.
            unsafe { link_entity(ent) };
            c.velocity[i][2] -= dt * 500.0;
            let trail = match c.material {
                4 if moving => 17,       // flesh: bloodshot
                18 if moving => 8,       // ice
                21 | 23 if moving => 16, // acid or green flesh
                22 => 1,                 // meteors smoke even on contact
                _ => continue,
            };
            // SAFETY: local start and live child endpoint are distinct.
            unsafe { R_RocketTrail(&mut old, &mut ent.origin, trail) };
        }
        true
    }

    crate::vm_export!(CL_UpdateEffects, CL_TryUpdateEffects, update_effects());
    /// # Safety
    /// Run on the client thread during visible-list construction. Active
    /// slots must have initialized payloads and children, with world and
    /// renderer resources live. Host callbacks must not recycle these slots.
    unsafe fn update_effects() -> VmResult<()> {
        extern "C" {
            static mut gl_missile_glows: crate::cvar::CvarC;
            static mut host_frametime: f64;
        }
        // SAFETY: frame timing and client connection state are stable here.
        let (dt, state) = unsafe { (host_frametime as f32, crate::client_static::cls.state) };
        if state == 1 || dt <= 0.0 {
            return Ok(());
        }
        // SAFETY: renderer cvars are initialized for this frame.
        let glows = unsafe { gl_missile_glows.integer };
        // Snapshot one word at a time. Updates can release slots, and both
        // RNG consumption and visible-list insertion follow ascending slots.
        for word in 0..8 {
            // SAFETY: the client owns all eight active words. Copy just
            // this one before callbacks that can observe the effect table.
            let mut pending = unsafe { cl.active_effects[word] };
            while pending != 0 {
                let index = word * 32 + pending.trailing_zeros() as usize;
                pending &= pending - 1;
                // SAFETY: eight 32-bit words cover exactly the effect array.
                // Each arm below selects the corresponding live payload;
                // paths that can load models pass only an index to the host adapter.
                let effect = unsafe { &mut cl.effects[index] };
                let keep = match effect.kind {
                    1 | 43 => {
                        unsafe { weather(effect, dt) };
                        continue;
                    }
                    2 => {
                        unsafe { fountain(effect) };
                        continue;
                    }
                    3 => {
                        // SAFETY: kind 3 selects quake and the renderer
                        // reads its position only for this call.
                        let q = unsafe { &effect.data.quake };
                        unsafe { R_RunQuakeEffect(&q.origin, q.radius) };
                        continue;
                    }
                    18 | 44 => unsafe { orbit(effect, dt) },
                    38 | 39 => unsafe { teleporter(effect, dt) },
                    40 | 41 | 67 | 68 | 72 | 73 => {
                        unsafe { missile(effect, dt) };
                        continue;
                    }
                    55 => unsafe { chunks(effect, dt) },
                    63 | 64 => {
                        unsafe { star(effect, dt) };
                        continue;
                    }
                    65 | 71 => {
                        unsafe { bolts(index, dt) }?;
                        continue;
                    }
                    66 | 69 | 70 => {
                        unsafe { chain(index, dt) }?;
                        continue;
                    }
                    74 => unsafe { bubbles(effect, dt) },
                    4..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                        unsafe { advance_sprite(effect, dt, glows != 0) }
                    }
                    _ => continue,
                };
                if !keep {
                    // SAFETY: this update finished using the expiring slot.
                    unsafe { free(index) };
                }
            }
        }
        Ok(())
    }

    /// # Safety
    /// The payload must be initialized for the current kind and remain
    /// stable for the returned child-index slice.
    unsafe fn missiles(effect: &Effect) -> &[i32] {
        match effect.kind {
            // SAFETY: these projectiles store one missile child index.
            40 | 41 | 67 | 68 | 72 | 73 => {
                core::slice::from_ref(unsafe { &effect.data.missile.entity })
            }
            65 | 71 => {
                // SAFETY: both volley kinds store up to five child indices.
                let x = unsafe { &effect.data.xbow };
                &x.ent[..bolt_count(x)]
            }
            _ => &[],
        }
    }

    /// # Safety
    /// Query the client thread's initialized effects. Only dereference a
    /// returned nonnull pointer while its child is live and not borrowed
    /// by an update; it may be recycled after replacement or release.
    #[no_mangle]
    pub unsafe extern "C" fn CL_EffectMissileEntity(index: i32, part: i32) -> *mut RenderEntity {
        // SAFETY: a query may reenter from the muzzle hook. Borrow only
        // for lookup and never take a mutable borrow of the renderer pool.
        let effects = unsafe { &*(&raw const cl.effects) };
        let Some(effect) = effects.get(index as usize) else {
            return ptr::null_mut();
        };
        // SAFETY: the checked effect's tag selects its initialized indices.
        let Some(&i) = unsafe { missiles(effect) }.get(part as usize) else {
            return ptr::null_mut();
        };
        if i as usize >= ENTITY_COUNT {
            return ptr::null_mut();
        }
        // SAFETY: the slot is in range and its address is stable. Returning
        // a raw address preserves other child pointers saved by the hook.
        unsafe { &raw mut EFFECT_ENTITIES[i as usize] }
    }

    /// # Safety
    /// Exclusively own this slot and allocation bitmap on the client thread.
    /// The effect kind must describe its initialized child indices, including
    /// a partially allocated prefix when initialization failed.
    unsafe fn free(index: usize) {
        // SAFETY: the effect and its child bitmap are disjoint and no
        // callback runs between releasing the children and clearing the tag.
        let e = unsafe { &mut cl.effects[index] };
        let used = unsafe { &mut *(&raw mut USED) };
        // Ownership differs from rendering: a teleporter body has only
        // one entity, for example, while a puff effect has eight.
        match e.kind {
            4..=9 | 11 | 15..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                // SAFETY: stationary and moving sprites use smoke.
                release(used, unsafe { e.data.smoke.entity })
            }
            // SAFETY: these kinds own the single flash child.
            10 | 12..=14 => release(used, unsafe { e.data.flash.entity }),
            38 | 39 => {
                let count = if e.kind == 38 { 8 } else { 1 };
                // SAFETY: these teleporter slots start at -1 before allocation.
                let t = unsafe { &e.data.teleporter };
                for &i in &t.entities[..count] {
                    release(used, i);
                }
            }
            55 => {
                // SAFETY: the chunk records only successfully acquired slots.
                let c = unsafe { &e.data.chunk };
                for &i in c.entities.iter().take(c.count as usize) {
                    release(used, i);
                }
            }
            63 | 64 => {
                // SAFETY: both stars initialize all three indices, using
                // -1 for the optional child.
                for i in unsafe { e.data.star.entities } {
                    release(used, i);
                }
            }
            // SAFETY: chain and tripmine each own one chain child.
            66 | 69 | 70 => release(used, unsafe { e.data.chain.entity }),
            _ => {
                // SAFETY: missiles selects the bounded prefix by kind.
                for &i in unsafe { missiles(e) } {
                    release(used, i);
                }
            }
        }
        // SAFETY: all-zero is a valid inactive numeric payload. The same
        // checked slot determines the word and bit to clear.
        unsafe {
            ptr::write_bytes(e, 0, 1);
            cl.active_effects[index / 32] &= !(1 << (index % 32));
        }
    }

    /// # Safety
    /// `index` is a complete wire byte. Own the client effects and child
    /// bitmap; initialize the selected payload before the next update.
    unsafe fn start_effect(index: i32, kind: i32) {
        let index = index as usize;
        // SAFETY: the wire index is in range and replacement owns the
        // previous children until free clears their bitmap entries.
        if unsafe { cl.effects[index].kind } != 0 {
            unsafe { free(index) };
        }
        // SAFETY: publish the new tag and matching active bit together.
        unsafe {
            cl.effects[index].kind = kind;
            cl.active_effects[index / 32] |= 1 << (index % 32);
        }
    }

    /// # Safety
    /// Own the packet and live effects on the client thread. HW raven
    /// children and the particle renderer must be valid until release.
    unsafe fn end_effect(hw: bool) -> bool {
        // SAFETY: use the active cursor's checked byte and sticky status.
        let (index, bad) = unsafe { (byte(), crate::msg_io::msg_badread) };
        if index < 0 || (hw && bad != 0) {
            return false;
        }
        // Both protocols address the 256-slot pool with one byte. Only
        // HW ravens spark at the current missile position before release.
        let index = index as usize;
        // SAFETY: only these two kinds use the raven missile payload.
        if hw && matches!(unsafe { cl.effects[index].kind }, 68 | 72) {
            let entity = unsafe { cl.effects[index].data.missile.entity } as usize;
            // SAFETY: the child is still allocated; pass a copied point
            // so no pool borrow survives the particle call.
            let origin = unsafe { EFFECT_ENTITIES[entity].origin };
            unsafe { R_ParticleExplosion(&origin) };
        }
        // SAFETY: no child borrow survives into release.
        unsafe { free(index) };
        true
    }

    /// # Safety
    /// Own the HW packet, effect state and live particle renderer.
    #[no_mangle]
    pub unsafe extern "C" fn CL_EndHWEffect() -> i32 {
        // SAFETY: the caller supplies the HW end-effect context.
        unsafe { end_effect(true) as i32 }
    }

    /// # Safety
    /// Own the H2 packet and effect state on the client thread.
    #[no_mangle]
    pub unsafe extern "C" fn CL_EndEffect() {
        // SAFETY: H2 end-effect needs no particle renderer.
        unsafe { end_effect(false) };
    }

    /// # Safety
    /// Reset only while the client exclusively owns all effects and their
    /// children, outside updates, model callbacks and demo restoration.
    #[no_mangle]
    pub unsafe extern "C" fn CL_ClearEffects() {
        // SAFETY: zeroes are valid for all numeric payloads. Clear the
        // effect table before making its child slots available again.
        unsafe { ptr::write_bytes(&raw mut cl.effects, 0, 1) };
        unsafe {
            cl.active_effects = [0; 8];
            USED = [0; 8];
        }
    }

    /// # Safety
    /// The client exclusively owns the pool and visible list. `colormap`
    /// remains live while the child can be drawn.
    unsafe fn new_entity(colormap: *mut u8) -> i32 {
        // SAFETY: the visible list and its count are stable during allocation.
        let (count, capacity) = unsafe { (cl_numvisedicts, (&*(&raw const cl_visedicts)).len()) };
        if count as usize >= capacity {
            return -1;
        }
        // SAFETY: the bitmap only tracks this fixed renderer pool.
        let used = unsafe { &mut *(&raw mut USED) };
        let Some(i) = reserve(used) else {
            return -1;
        };
        // SAFETY: reserve grants one unused in-bounds slot. Numeric and
        // raw pointer fields admit zeroes in both renderer layouts.
        let e = unsafe { &mut EFFECT_ENTITIES[i] };
        unsafe { ptr::write_bytes(e, 0, 1) };
        e.colormap = colormap;
        i as i32
    }

    /// # Safety
    /// Append a live pool child on the client thread. The renderer must
    /// not consume the pointer until the update pass finishes.
    unsafe fn link_entity(entity: *mut RenderEntity) {
        // SAFETY: the list is separate from the child pool. Only increment
        // the count after checking capacity and publishing the pointer.
        let (visible, count) = unsafe { (&mut *(&raw mut cl_visedicts), cl_numvisedicts as usize) };
        if let Some(slot) = visible.get_mut(count) {
            *slot = entity;
            unsafe { cl_numvisedicts += 1 };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn effect_slot_reuse_and_rewind() {
        let mut used = [0; 8];
        for i in 0..256 {
            assert_eq!(reserve(&mut used), Some(i));
        }
        release(&mut used, -1);
        release(&mut used, 256);
        assert_eq!(reserve(&mut used), None);
        for i in [32, 31, 255, 31] {
            release(&mut used, i);
        }
        let saved = used;
        for i in [31, 32, 255] {
            assert_eq!(reserve(&mut used), Some(i));
        }
        assert_eq!(reserve(&mut used), None);
        used = saved;
        assert_eq!(reserve(&mut used), Some(31));
        assert_eq!(reserve(&mut used), Some(32));
    }
}
