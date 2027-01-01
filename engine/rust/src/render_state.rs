// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2025-2026  Hexenwail contributors
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// gl_pipeline.c/h, gl_texbind.c, gl_buffer.c: no GL calls here. Each
// transition completes before returning the work to issue to the driver.
// The single render thread owns the shadows, including under SDL_GPU.
// gl_rmain.c, gl_rsurf.c, r_main.c, gl_draw.c, glquake.h, soft_web.h,
// brush_render_state.h and bsp_liquid.h: material and entity draw policy.

use crate::shared_consts::DRF_TRANSLUCENT;

// Mirror rpipestate_t / rpipeline_t. qboolean occupies a C int, not a byte.
#[repr(C)]
pub struct Shadow {
    blend: i32,
    src: [u32; 2],
    dst: [u32; 2],
    effective_src: [u32; 2],
    effective_dst: [u32; 2],
    depth_test: i32,
    depth_mask: i32,
    depth_func: u32,
    near: f64,
    far: f64,
    cull: i32,
    face: u32,
    polygon: u32,
    fill: i32,
    line: i32,
    factor: f32,
    units: f32,
    stencil: i32,
    stencil_func: u32,
    stencil_ref: i32,
    stencil_mask: u32,
    stencil_ops: [u32; 3],
    color_mask: [i32; 4],
    coverage: i32,
    program: u32,
    known: i32,
}

#[repr(C)]
pub struct Pipeline {
    program: u32,
    blend: i32,
    src: u32,
    dst: u32,
    depth_test: i32,
    depth_write: i32,
    depth_func: u32,
    cull: i32,
    face: u32,
    polygon: u32,
    coverage: i32,
}

// GL's initial state, reasserted on every context restart.
const INITIAL: Shadow = Shadow {
    blend: 0, src: [1; 2], dst: [0; 2], effective_src: [1; 2], effective_dst: [0; 2],
    depth_test: 0, depth_mask: 1, depth_func: 0x0201, // GL_LESS
    near: 0.0, far: 1.0,
    cull: 0, face: 0x0405, polygon: 0x1b02, // GL_BACK, GL_FILL
    fill: 0, line: 0, factor: 0.0, units: 0.0,
    stencil: 0, stencil_func: 0x0207, stencil_ref: 0, stencil_mask: u32::MAX, // GL_ALWAYS
    stencil_ops: [0x1e00; 3], // GL_KEEP
    color_mask: [1; 4], coverage: 0, program: 0, known: 1,
};

// wasm32 archives keep data symbols local. Export the address there, not
// a second copy of the state or its defaults in the C adapter.
#[cfg_attr(not(target_family = "wasm"), export_name = "h2_rs_shadow")]
static mut SHADOW: Shadow = INITIAL;

#[cfg(target_family = "wasm")]
#[no_mangle]
pub extern "C" fn h2_rs_shadow_ptr() -> *mut Shadow {
    core::ptr::addr_of_mut!(SHADOW)
}

#[no_mangle]
pub extern "C" fn h2_rs_reset(s: &mut Shadow) {
    *s = INITIAL;
}

#[forbid(unsafe_code)]
fn change<T: PartialEq>(slot: &mut T, new: T) -> i32 {
    if *slot == new { return 0; }
    *slot = new;
    1
}

fn flag(v: i32) -> i32 { (v != 0) as i32 }

#[no_mangle]
pub extern "C" fn h2_rs_blend(s: &mut Shadow, on: i32) -> i32 {
    if change(&mut s.blend, flag(on)) == 0 { return 0; }
    // Some drivers overwrite indexed funcs on enable. Invalidate the
    // comparison, never the effective pair used by the SDL_GPU pipeline.
    if on != 0 {
        s.src = [u32::MAX; 2];
        s.dst = [u32::MAX; 2];
    }
    1
}

#[no_mangle]
pub extern "C" fn h2_rs_blend_func(s: &mut Shadow, src: u32, dst: u32) -> i32 {
    if s.src == [src; 2] && s.dst == [dst; 2] { return 0; }
    s.src = [src; 2];
    s.dst = [dst; 2];
    s.effective_src = s.src;
    s.effective_dst = s.dst;
    1
}

#[no_mangle]
pub extern "C" fn h2_rs_blend_index(s: &mut Shadow, available: i32, index: u32, src: u32, dst: u32) -> i32 {
    if available == 0 { return 0; }
    let i = index as usize;
    if i >= s.src.len() { return 1; } // Untracked targets always reach GL.
    if s.src[i] == src && s.dst[i] == dst { return 0; }
    s.src[i] = src;
    s.dst[i] = dst;
    s.effective_src[i] = src;
    s.effective_dst[i] = dst;
    1
}

macro_rules! toggle {
    ($name:ident, $field:ident) => {
        #[no_mangle]
        pub extern "C" fn $name(s: &mut Shadow, on: i32) -> i32 {
            change(&mut s.$field, flag(on))
        }
    };
}
toggle!(h2_rs_depth_test, depth_test);
toggle!(h2_rs_depth_mask, depth_mask);
toggle!(h2_rs_cull, cull);
toggle!(h2_rs_stencil, stencil);
toggle!(h2_rs_coverage, coverage);

#[no_mangle]
pub extern "C" fn h2_rs_depth_func(s: &mut Shadow, func: u32) -> i32 {
    change(&mut s.depth_func, func)
}

#[no_mangle]
pub extern "C" fn h2_rs_range(s: &mut Shadow, near: f64, far: f64) -> i32 {
    if s.near == near && s.far == far { return 0; }
    s.near = near;
    s.far = far;
    1
}

#[no_mangle]
pub extern "C" fn h2_rs_face(s: &mut Shadow, face: u32) -> i32 {
    change(&mut s.face, face)
}

#[no_mangle]
pub extern "C" fn h2_rs_polygon(s: &mut Shadow, mode: u32) -> i32 {
    change(&mut s.polygon, mode)
}

#[no_mangle]
pub extern "C" fn h2_rs_offset(s: &mut Shadow, line: i32, on: i32, factor: f32, units: f32) -> i32 {
    // Fill and line have independent enables but one shared offset pair.
    let enabled = if line != 0 { &mut s.line } else { &mut s.fill };
    let mut actions = change(enabled, flag(on));
    let (factor, units) = if on != 0 { (factor, units) } else { (0.0, 0.0) };
    if s.factor != factor || s.units != units {
        s.factor = factor;
        s.units = units;
        actions |= 2;
    }
    actions
}

#[no_mangle]
pub extern "C" fn h2_rs_stencil_func(s: &mut Shadow, func: u32, reference: i32, mask: u32) -> i32 {
    change(&mut s.stencil_func, func) | change(&mut s.stencil_ref, reference) | change(&mut s.stencil_mask, mask)
}

#[no_mangle]
pub extern "C" fn h2_rs_stencil_op(s: &mut Shadow, fail: u32, depth_fail: u32, pass: u32) -> i32 {
    change(&mut s.stencil_ops, [fail, depth_fail, pass])
}

#[no_mangle]
pub extern "C" fn h2_rs_color_mask(s: &mut Shadow, r: i32, g: i32, b: i32, a: i32) -> i32 {
    change(&mut s.color_mask, [flag(r), flag(g), flag(b), flag(a)])
}

#[no_mangle]
pub extern "C" fn h2_rs_program(s: &mut Shadow, name: u32) -> i32 {
    change(&mut s.known, 1) | change(&mut s.program, name)
}

#[no_mangle]
pub extern "C" fn h2_rs_forget_program(s: &mut Shadow) {
    s.known = 0; // Deleted names can be immediately recycled.
}

#[no_mangle]
pub extern "C" fn h2_rs_bind_pipeline(s: &mut Shadow, p: &Pipeline, desktop: i32) -> i32 {
    // Action bits follow the original issue order. Zero means KEEP for
    // compare, face and polygon only; GL_ZERO is a valid blend factor.
    let mut bits = h2_rs_program(s, p.program);
    bits |= h2_rs_blend(s, p.blend) << 1;
    if p.blend != 0 { bits |= h2_rs_blend_func(s, p.src, p.dst) << 2; }
    bits |= h2_rs_depth_test(s, p.depth_test) << 3;
    bits |= h2_rs_depth_mask(s, p.depth_write) << 4;
    if p.depth_func != 0 { bits |= h2_rs_depth_func(s, p.depth_func) << 5; }
    if p.face != 0 { bits |= h2_rs_face(s, p.face) << 6; }
    bits |= h2_rs_cull(s, p.cull) << 7;
    if desktop != 0 && p.polygon != 0 { bits |= h2_rs_polygon(s, p.polygon) << 8; }
    bits | (h2_rs_coverage(s, p.coverage) << 9)
}

#[no_mangle]
pub extern "C" fn h2_rs_sample_shading(frac: f32, gpu: i32, desktop: i32) -> i32 {
    if gpu != 0 { return if frac > 0.0 { 2 } else { 0 }; }
    if desktop == 0 { 0 } else if frac > 0.0 { 1 } else { -1 }
}

// Texture slots track each target independently. A GL edit addresses
// slot zero; the six face enums edit its one cube binding.
#[repr(C)]
pub struct Textures {
    slots: [[u32; 4]; 21],
    active: u32,
}

#[forbid(unsafe_code)]
fn target_index(target: u32) -> Option<usize> {
    match target {
        0x0de1 => Some(0), 0x806f => Some(1), // 2D, 3D
        0x9100 => Some(2), 0x8513 => Some(3), // 2D multisample, cube
        _ => None,
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_activate(t: &mut Textures, slot: u32) -> i32 {
    change(&mut t.active, slot)
}

#[no_mangle]
pub extern "C" fn h2_rs_texture(t: &mut Textures, slot: u32, target: u32, name: u32) -> i32 {
    match (t.slots.get_mut(slot as usize), target_index(target)) {
        (Some(bindings), Some(i)) => change(&mut bindings[i], name),
        _ => 1,
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_edit_texture(t: &Textures, target: u32) -> u32 {
    let target = if (0x8515..=0x851a).contains(&target) { 0x8513 } else { target };
    target_index(target).map_or(u32::MAX, |i| t.slots[0][i])
}

#[no_mangle]
pub extern "C" fn h2_rs_reset_textures(t: &mut Textures) {
    t.slots.fill([u32::MAX; 4]); // Zero means unbound, not unknown.
}

#[derive(Clone, Copy, Default, PartialEq)]
#[repr(C)]
pub struct BufferRange { buffer: u32, offset: isize, size: isize }

type Ranges = [[BufferRange; 8]; 2];

#[forbid(unsafe_code)]
fn bindings(ranges: &mut Ranges, target: u32) -> Option<&mut [BufferRange; 8]> {
    match target {
        0x90d2 => Some(&mut ranges[0]), // GL_SHADER_STORAGE_BUFFER
        0x8a11 => Some(&mut ranges[1]), // GL_UNIFORM_BUFFER
        _ => None,
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_buffer(ranges: &mut Ranges, target: u32, index: u32, buffer: u32, offset: isize, size: isize) -> i32 {
    match bindings(ranges, target).and_then(|r| r.get_mut(index as usize)) {
        Some(slot) => change(slot, BufferRange { buffer, offset, size }),
        None => 1,
    }
}

/// # Safety
/// For the requested bindings in the tracked row, `names`, `offsets` and
/// `sizes` must be readable parallel arrays disjoint from `ranges`.
#[no_mangle]
pub unsafe extern "C" fn h2_rs_buffers(ranges: &mut Ranges, target: u32, first: u32, count: i32,
    names: *const u32, offsets: *const isize, sizes: *const isize) {
    if let Some(row) = bindings(ranges, target) {
        for (i, slot) in row.iter_mut().skip(first as usize).take(count.max(0) as usize).enumerate() {
            // SAFETY: skip/take limits i to the requested prefix actually tracked.
            *slot = unsafe {
                BufferRange { buffer: *names.add(i), offset: *offsets.add(i), size: *sizes.add(i) }
            };
        }
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_forget_buffer(ranges: &mut Ranges, handle: u32) {
    if handle != 0 {
        for slot in ranges.iter_mut().flatten() {
            if slot.buffer == handle { *slot = BufferRange::default(); }
        }
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_clear_buffers(ranges: &mut Ranges) {
    *ranges = Ranges::default();
}

// Software copies the entity draw bit directly into the surface flags.
const SURF_TRANSLUCENT: i32 = DRF_TRANSLUCENT;
const EF_TRANSPARENT: i32 = 1 << 12;
const EF_HOLEY: i32 = 1 << 14;
const EF_SPECIAL_TRANS: i32 = 1 << 15;
const LIQUID: i32 = 1;
const CUTOUT: i32 = 2;
use crate::world_consts::{CONTENTS_LAVA as LAVA, CONTENTS_SLIME as SLIME, CONTENTS_WATER as WATER};

#[forbid(unsafe_code)]
fn decode(alpha: u8) -> f32 {
    if alpha == 0 { 1.0 } else { (f32::from(alpha) - 1.0) / 254.0 }
}

#[no_mangle]
pub extern "C" fn h2_rs_translucent(value: f32, water: f32) -> f32 {
    if value < 0.0 { water } else if value > 1.0 { 1.0 } else { value }
}

#[no_mangle]
pub extern "C" fn h2_rs_water_byte(model: f32, water: f32) -> u8 {
    let a = h2_rs_translucent(model, water);
    // Only material opacity has a floor; explicit opacity can reach zero.
    (255.0 * if model >= 0.0 { a } else { a.clamp(0.1, 1.0) }) as u8
}

#[repr(C)]
pub struct BrushInput {
    explicit: i32,
    alpha: f32,
    material: f32,
    translucent: i32,
    kind: i32,
}

#[repr(C)]
pub struct Brush {
    explicit: i32,
    visible: i32,
    translucent: i32,
    cutout: i32,
    alpha: f32,
}

#[no_mangle]
pub extern "C" fn h2_rs_brush(input: &BrushInput) -> Brush {
    // A fade scales a liquid's material opacity; for regular surfaces it
    // replaces the fallback. A legacy cutout alone never requests blend.
    let alpha = match (input.explicit != 0, input.kind) {
        (false, _) => input.material,
        (true, LIQUID) => input.alpha * input.material,
        (true, _) => input.alpha,
    };
    let visible = alpha > 0.0;
    let legacy = input.translucent != 0 && input.kind != LIQUID && (input.kind != CUTOUT || input.explicit != 0);
    Brush { explicit: input.explicit, visible: visible as i32,
        translucent: (visible && (alpha < 1.0 || legacy)) as i32,
        cutout: (input.kind == CUTOUT) as i32, alpha }
}

#[repr(C)]
pub struct Liquid { water: f32, lava: f32, slime: f32, tele: f32, turb: f32 }

#[forbid(unsafe_code)]
fn override_alpha(value: f32, default: f32) -> f32 {
    if value <= 0.0 { default } else { value.clamp(0.1, 1.0) }
}

// BSP texture names occupy 16 bytes and need not be NUL-terminated.
#[no_mangle]
pub extern "C" fn h2_rs_liquid(name: &[u8; 16], contents: i32, marked: i32, unknown_water: i32, a: &Liquid) -> f32 {
    match contents {
        WATER => if marked != 0 { a.water.clamp(0.1, 1.0) } else { 1.0 },
        LAVA => override_alpha(a.lava, 1.0),
        SLIME => override_alpha(a.slime, 1.0),
        _ if unknown_water != 0 => a.water.clamp(0.1, 1.0),
        _ if name[..5].eq_ignore_ascii_case(b"*lava") => override_alpha(a.lava, 1.0),
        _ if name[..6].eq_ignore_ascii_case(b"*slime") => override_alpha(a.slime, 1.0),
        _ if name[..5].eq_ignore_ascii_case(b"*tele") => override_alpha(a.tele, 0.7),
        _ => a.turb.clamp(0.1, 1.0),
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_forced_liquid(contents: i32, marked: i32, enabled: i32, vis: i32,
    water: f32, lava: f32, slime: f32, brush: f32) -> f32 {
    let authored = match contents {
        WATER => marked != 0, LAVA => lava > 0.0, SLIME => slime > 0.0, _ => true,
    };
    if enabled == 0 || water >= 1.0 || vis == 0 || authored { return 1.0; }
    if h2_rs_translucent(brush, water) > 0.0 { 0.4 + 0.6 * water } else { water }
}

#[repr(C)]
pub struct WaterPass { blocked: i32, refract: i32, draw: i32, opaque: i32, blend_func: i32 }

#[no_mangle]
pub extern "C" fn h2_rs_water_pass(alpha: f32, forced: i32, phase: i32, oit: i32) -> WaterPass {
    let opaque = alpha >= 1.0;
    let prepass = phase != 2;
    WaterPass {
        blocked: (forced != 0 && alpha < 1.0 && prepass) as i32,
        refract: (!opaque && prepass) as i32,
        draw: (if opaque { phase != 2 } else { phase != 1 }) as i32,
        opaque: opaque as i32, blend_func: (!opaque && oit == 0) as i32,
    }
}

#[repr(C)]
pub struct BrushDraw {
    state: Brush,
    blend_func: i32,
    opaque: i32,
    restore: i32,
    threshold: f32,
    coverage: i32,
}

#[no_mangle]
pub extern "C" fn h2_rs_brush_draw(alpha: u8, draw: i32, turb: i32, fence: i32,
    material: f32, brush: f32, water: f32, oit: i32, a2c: i32) -> BrushDraw {
    let kind = if turb != 0 { LIQUID } else if fence != 0 { CUTOUT } else { 0 };
    let translucent = draw & DRF_TRANSLUCENT != 0;
    let material = match kind {
        LIQUID => material,
        0 if translucent => h2_rs_translucent(brush, water),
        _ => 1.0,
    };
    let state = h2_rs_brush(&BrushInput { explicit: (alpha != 0) as i32, alpha: decode(alpha),
        material, translucent: translucent as i32, kind });
    BrushDraw {
        blend_func: (oit == 0 && state.translucent != 0) as i32,
        opaque: (oit == 0 && state.translucent == 0 && kind != 0) as i32,
        restore: (oit == 0 && (state.translucent != 0 || kind == LIQUID)) as i32,
        // The shader thresholds tex.a * entity.a. Don't fade cutouts twice.
        threshold: 0.666 * state.alpha,
        coverage: if a2c == 0 { -1 } else { (alpha == 0) as i32 },
        state,
    }
}

#[no_mangle]
pub extern "C" fn h2_rs_stipple(alpha: f32) -> i32 {
    if alpha >= 1.0 { 16 } else if alpha <= 0.0 { 0 } else { (alpha * 16.0 + 0.5) as i32 }
}

#[no_mangle]
pub extern "C" fn h2_rs_water_coverage(alpha: f32) -> i32 {
    const NATIVE: f32 = 0.33;
    if alpha < NATIVE { h2_rs_stipple(alpha / NATIVE) - 16 }
    else { h2_rs_stipple((alpha - NATIVE) / (1.0 - NATIVE)) }
}

#[no_mangle]
pub extern "C" fn h2_rs_soft_brush(alpha: u8, draw: i32, flags: i32, fence: i32,
    web: i32, liquid: f32, brush: f32, coverage: &mut i32) -> Brush {
    const TURB: i32 = 0x10;
    const SKY_BLACK_BACKGROUND_TILED: i32 = 4 | 0x100 | 0x40 | 0x20;
    let kind = if flags & TURB != 0 { LIQUID } else if fence != 0 { CUTOUT } else { 0 };
    let marked = flags & SURF_TRANSLUCENT != 0;
    let legacy = draw & DRF_TRANSLUCENT != 0 || (kind == 0 && marked);
    let numeric = web != 0 && flags & SKY_BLACK_BACKGROUND_TILED == 0 &&
        (alpha != 0 || (kind == 0 && legacy && brush >= 0.0));
    let material = match kind {
        LIQUID if web != 0 => liquid,
        LIQUID if marked => 0.5,
        _ if numeric && alpha == 0 => brush.min(1.0),
        _ => 1.0,
    };
    let mut state = h2_rs_brush(&BrushInput { explicit: (alpha != 0) as i32,
        alpha: decode(alpha), material, translucent: legacy as i32, kind });
    // Classify after quantization, before edge scan. An empty mask must
    // not occlude the next face, and a full one must write depth.
    let floor = if web != 0 && kind == LIQUID {
        *coverage = h2_rs_water_coverage(state.alpha);
        -16
    } else if numeric {
        *coverage = h2_rs_stipple(state.alpha);
        0
    } else {
        *coverage = -1;
        return state;
    };
    state.visible = (*coverage > floor) as i32;
    state.translucent = (*coverage > floor && *coverage < 16) as i32;
    state
}

#[forbid(unsafe_code)]
fn translucent_sprite(draw: i32, flags: i32) -> bool {
    draw & DRF_TRANSLUCENT != 0 || flags & EF_TRANSPARENT != 0
}

#[no_mangle]
pub extern "C" fn h2_rs_skip_sprite(alpha: u8, draw: i32, flags: i32, fx: f32) -> i32 {
    (alpha == 1 || (alpha == 0 && fx == 0.0 && translucent_sprite(draw, flags))) as i32
}

#[no_mangle]
pub extern "C" fn h2_rs_sprite_alpha(alpha: u8, draw: i32, flags: i32, indexed: i32,
    fx: f32, sprite: f32, water: f32, software: i32) -> f32 {
    if alpha != 0 { return decode(alpha); }
    let translucent = translucent_sprite(draw, flags);
    if translucent && fx >= 0.0 { return h2_rs_translucent(fx, water); }
    if indexed != 0 && sprite >= 0.0 {
        if flags & EF_TRANSPARENT != 0 { return 127.0 / 255.0; }
        return if sprite >= 255.0 { 1.0 } else { (sprite as i32) as f32 / 255.0 };
    }
    if !translucent { 1.0 } else if software != 0 { -1.0 } else { h2_rs_translucent(fx, water) }
}

#[repr(C)]
pub struct SpriteDraw { blend: i32, blend_func: i32, threshold: f32, restore: i32 }

#[no_mangle]
pub extern "C" fn h2_rs_sprite_draw(alpha: f32, draw: i32, flags: i32, indexed: i32,
    sprite: f32, soft: i32, oit: i32) -> SpriteDraw {
    let indexed_alpha = indexed != 0 && sprite >= 0.0;
    let blend = translucent_sprite(draw, flags) || alpha < 1.0 || soft != 0 || indexed_alpha;
    SpriteDraw { blend: if blend { 1 } else if oit != 0 { -1 } else { 0 },
        blend_func: (blend && oit == 0) as i32,
        threshold: if indexed_alpha { 0.01 * alpha } else { -1.0 }, restore: (oit == 0) as i32 }
}

#[no_mangle]
pub extern "C" fn h2_rs_sprite_coverage(alpha: f32) -> i32 {
    if alpha < 0.0 { -1 } else { h2_rs_stipple(alpha) }
}

#[no_mangle]
pub extern "C" fn h2_rs_soft_sprites(enabled: i32, distance: f32) -> i32 {
    (enabled != 0 && distance >= 1.0 && distance.is_finite()) as i32
}

#[no_mangle]
pub extern "C" fn h2_rs_alias_coverage(alpha: u8, draw: i32, flags: i32, model: f32) -> i32 {
    if alpha == 1 { return 0; }
    if flags & EF_SPECIAL_TRANS != 0 { return -1; }
    if draw & DRF_TRANSLUCENT != 0 {
        if alpha != 0 { return h2_rs_stipple(decode(alpha)); }
        return if model >= 0.0 { h2_rs_stipple(model) } else { -1 };
    }
    if flags & (EF_TRANSPARENT | EF_HOLEY) != 0 && matches!(alpha, 0 | 255) { return -1; }
    h2_rs_stipple(decode(alpha))
}

#[no_mangle]
pub extern "C" fn h2_rs_skip_alias(alpha: u8, draw: i32, flags: i32, model: f32) -> i32 {
    (model == 0.0 && draw & DRF_TRANSLUCENT != 0 && alpha == 0 && flags & EF_SPECIAL_TRANS == 0) as i32
}

#[repr(C)]
pub struct AliasDraw {
    branch: *const core::ffi::c_char,
    alpha: f32,
    blend: i32,
    blend_func: i32,
    no_cull: i32,
    threshold: f32,
    coverage: i32,
    force_opaque: f32,
    no_depth: i32,
    fullbright: i32,
    restore_blend: i32,
    restore_func: i32,
    restore_coverage: i32,
}

#[no_mangle]
pub extern "C" fn h2_rs_alias_draw(alpha: u8, draw: i32, flags: i32, soft_skin: i32,
    model: f32, water: f32, oit: i32, a2c: i32) -> AliasDraw {
    let special = flags & EF_SPECIAL_TRANS != 0;
    let legacy = draw & DRF_TRANSLUCENT != 0;
    let transparent = flags & EF_TRANSPARENT != 0;
    let holey = flags & EF_HOLEY != 0;
    let soft = holey && soft_skin != 0;
    let fading = !matches!(alpha, 0 | 255);
    let masked = holey && !soft && !special && !legacy && !transparent;
    let blended = special || legacy || transparent || soft || (!holey && alpha != 0);
    let translucent = special || legacy || transparent || fading;
    let branch = if special { c"EF_SPECIAL_TRANS" }
        else if legacy { c"DRF_TRANSLUCENT" }
        else if transparent { c"EF_TRANSPARENT" }
        else if soft { c"EF_HOLEY (soft alpha -> blend)" }
        else if holey { c"EF_HOLEY (alpha test)" }
        else if alpha != 0 { c"per-entity ENTALPHA" }
        else { c"opaque" };
    let opacity = if special { 1.0 } else if legacy && alpha == 0 { h2_rs_translucent(model, water) } else { decode(alpha) };
    // No viewmodel exemption. The OIT pass owns the blend funcs, and the
    // base pass writes depth except for authored soft-alpha mist skins.
    AliasDraw {
        branch: branch.as_ptr(), alpha: opacity,
        blend: if blended { 1 } else if oit != 0 { -1 } else { fading as i32 },
        blend_func: (oit == 0 && (!masked || fading)) as i32,
        no_cull: special as i32,
        threshold: if masked { 0.666 * opacity } else { -1.0 },
        coverage: (masked && !fading && a2c != 0) as i32,
        force_opaque: if blended || fading { 0.0 } else { 1.0 },
        no_depth: (soft && oit == 0) as i32,
        fullbright: (oit == 0 && !translucent) as i32,
        restore_blend: (oit == 0 && translucent) as i32,
        restore_func: (oit == 0 && special) as i32,
        restore_coverage: (holey && !soft && a2c != 0) as i32,
    }
}

// The same predicate excludes alias models from instancing and shadow
// casting and defers them to the transparent entity queue. (gl_shadow.c)
#[no_mangle]
pub extern "C" fn h2_rs_alias_translucent(alpha: u8, draw: i32, flags: i32) -> i32 {
    (draw & DRF_TRANSLUCENT != 0 || flags & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS) != 0
        || !matches!(alpha, 0 | 255)) as i32
}

#[no_mangle]
pub extern "C" fn h2_rs_batch_brush(state: &Brush, draw: i32, flags: i32, deferred: i32) -> i32 {
    const MLS_MASKIN: i32 = 7;
    (state.visible != 0 && deferred == 0 && state.translucent == 0 &&
        draw & MLS_MASKIN == 0 && flags & EF_TRANSPARENT == 0) as i32
}

#[no_mangle]
pub extern "C" fn h2_rs_trans_depth(write: &mut i32, sprite: i32, oit: i32) -> i32 {
    if oit != 0 { 0 } else { change(write, (sprite == 0) as i32) }
}

#[no_mangle]
pub extern "C" fn h2_rs_sort_enabled(count: i32, sort: i32, map_checks: i32) -> i32 {
    (count > 1 && sort != 0 && map_checks == 0) as i32
}

// r_alphasort.inc: stable back-to-front sort. The host fills only the
// entity pointer, so the distance slot starts out uninitialized.
#[derive(Clone, Copy)]
#[repr(C)]
pub struct Entry<D = core::mem::MaybeUninit<f32>> {
    entity: *const u8,
    distance: D,
}

#[forbid(unsafe_code)]
fn distance_sq(pos: &[f32; 3], eye: &[f32; 3]) -> f32 {
    let [x, y, z] = [pos[0] - eye[0], pos[1] - eye[1], pos[2] - eye[2]];
    x * x + y * y + z * z
}

/// # Safety
/// For two or more entries, supply exclusive, disjoint arrays of `count`
/// slots. Scratch is initialized static storage. Each input entity points
/// to a readable vec3 at `offset`, outside both arrays. The input distance
/// slots need not be initialized.
#[no_mangle]
pub unsafe extern "C" fn h2_rs_sort(entries: *mut Entry, scratch: *mut Entry, count: i32,
    offset: usize, eye: &[f32; 3]) {
    if count < 2 { return; }
    let n = count as usize;
    // SAFETY: the host initialized each entity, but possibly not its distance.
    let list = unsafe { core::slice::from_raw_parts_mut(entries, n) };
    let mut last = 0;
    let mut sorted = true;
    for entry in list.iter_mut() {
        // SAFETY: offset is the native offsetof(entity_t, origin).
        let pos = unsafe { &*entry.entity.add(offset).cast::<[f32; 3]>() };
        let d = distance_sq(pos, eye);
        entry.distance.write(d);
        let key = !d.to_bits();
        sorted &= key >= last;
        last = key;
    }
    if sorted { return; }
    // SAFETY: repr(C) Entry has the same layout with f32 as with
    // MaybeUninit<f32>, and the loop initialized every distance.
    let measured = unsafe {
        core::slice::from_raw_parts_mut(list.as_mut_ptr().cast::<Entry<f32>>(), n)
    };
    if n <= 32 {
        insertion_sort(measured);
        return;
    }
    // SAFETY: initialized scratch of equal length, disjoint from the list.
    let tmp = unsafe { core::slice::from_raw_parts_mut(scratch.cast::<Entry<f32>>(), n) };
    radix_sort(measured, tmp, last);
}

#[forbid(unsafe_code)]
fn insertion_sort(list: &mut [Entry<f32>]) {
    for i in 1..list.len() {
        let value = list[i];
        let key = !value.distance.to_bits();
        let mut j = i;
        while j > 0 && !list[j - 1].distance.to_bits() > key {
            list[j] = list[j - 1];
            j -= 1;
        }
        list[j] = value;
    }
}

#[forbid(unsafe_code)]
fn radix_sort<'a>(list: &'a mut [Entry<f32>], scratch: &'a mut [Entry<f32>], last: u32) {
    let entries = list.as_ptr();
    let n = list.len();
    let mut histogram = [[0u32; 256]; 4];
    for entry in list.iter() {
        let bytes = (!entry.distance.to_bits()).to_le_bytes();
        for (row, b) in histogram.iter_mut().zip(bytes) {
            row[b as usize] += 1;
        }
    }
    let mut src = list;
    let mut dst = scratch;
    for (i, row) in histogram.iter_mut().enumerate() {
        let shift = 8 * i;
        if row[((last >> shift) & 255) as usize] == n as u32 { continue; }
        let mut sum = 0;
        for bin in row.iter_mut() {
            let count = *bin;
            *bin = sum;
            sum += count;
        }
        for entry in src.iter() {
            let key = !entry.distance.to_bits();
            let bin = &mut row[((key >> shift) & 255) as usize];
            dst[*bin as usize] = *entry;
            *bin += 1;
        }
        core::mem::swap(&mut src, &mut dst);
    }
    if src.as_ptr() != entries { dst.copy_from_slice(src); }
}

// r_alias.c, r_aclip.c, d_polyse.c and d_sprite.c. Select the legacy
// raster family once per draw, not per triangle, edge or texel.
const SOLID: i32 = 0;
const TINT: i32 = 1;
const ODD: i32 = 2;
const HOLEY: i32 = 3;
const SPECIAL: i32 = 5;

#[repr(C)]
pub struct SoftAlias {
    mode: i32,
    coverage: i32,
    stipple: i32,
    spans: i32,
    depth: i32,
    pass: i32,
}

#[forbid(unsafe_code)]
fn soft_pass(coverage: i32, soft: bool) -> i32 {
    if coverage == 0 { -1 } else { (coverage < 16 || soft) as i32 }
}

#[no_mangle]
pub extern "C" fn h2_rs_soft_alias(alpha: u8, draw: i32, flags: i32, model: f32,
    web: i32, weapon: i32) -> SoftAlias {
    let mode = if flags & EF_SPECIAL_TRANS != 0 { SPECIAL }
        else if draw & DRF_TRANSLUCENT != 0 { TINT }
        else if flags & EF_TRANSPARENT != 0 { ODD }
        else if flags & EF_HOLEY != 0 { HOLEY }
        else { SOLID };
    let coverage = if web != 0 { h2_rs_alias_coverage(alpha, draw, flags, model) }
        else if mode == SOLID { 16 } else { -1 };
    // Subdivision revisits pixels, so palette blending requires spans.
    let blend = mode == SPECIAL || mode == ODD || (mode == TINT && coverage < 0);
    SoftAlias { mode, coverage, stipple: (0..16).contains(&coverage) as i32,
        spans: (web != 0 && blend) as i32, depth: (coverage == 16 || weapon != 0) as i32,
        pass: soft_pass(coverage, false) }
}

#[repr(C)]
pub struct SoftSprite {
    alpha: f32,
    scale: f32,
    coverage: i32,
    mode: i32,
    pass: i32,
}

#[no_mangle]
pub extern "C" fn h2_rs_soft_sprite(alpha: u8, draw: i32, flags: i32, fx: f32, sprite: f32,
    enabled: i32, distance: f32, web: i32) -> SoftSprite {
    let alpha = if web != 0 { h2_rs_sprite_alpha(alpha, draw, flags, 1, fx, sprite, 0.0, 1) }
        else if translucent_sprite(draw, flags) { -1.0 } else { 1.0 };
    let coverage = h2_rs_sprite_coverage(alpha);
    let soft = h2_rs_soft_sprites(enabled, distance) != 0;
    let mode = if coverage >= 0 { SOLID } else if draw & DRF_TRANSLUCENT != 0 { TINT } else { ODD };
    SoftSprite { alpha, scale: if soft { 32768.0 / distance } else { 0.0 },
        coverage, mode, pass: soft_pass(coverage, soft) }
}

#[no_mangle]
pub extern "C" fn h2_rs_surface_flags(flags: i32, draw: i32, classified: i32) -> i32 {
    if classified < 0 { flags | (draw & DRF_TRANSLUCENT) }
    else if classified != 0 { flags | SURF_TRANSLUCENT }
    else { flags & !SURF_TRANSLUCENT }
}
