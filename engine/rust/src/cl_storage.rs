// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Renderer storage from hexen2/render.h and client.h. Addresses stay stable
// across level changes; the reset path clears the pools in place.

use crate::brush_types::Style;
use crate::cl_entities::{Efrag, Light};
use crate::cl_parse_h2::{Base, MAX_STATICS};
use crate::server_client_h2::map::MAX_EDICTS;
use core::mem::{align_of, size_of, zeroed};

type Vec3 = [f32; 3];

#[cfg(not(feature = "platform_web_soft"))]
#[repr(C)]
struct LightCache {
    surface: i32,
    position: Vec3,
    spot: Vec3,
    texel: [i32; 2],
}

#[repr(C)]
pub(crate) struct RenderEntity {
    force_link: i32,
    update_type: i32,
    baseline: Base,
    msgtime: f64,
    msg_origins: [Vec3; 2],
    origin: Vec3,
    msg_angles: [Vec3; 2],
    angles: Vec3,
    model: *mut u8,
    efrag: *mut Efrag,
    frame: i32,
    syncbase: f32,
    colormap: *mut u8,
    source_colormap: *mut u8,
    color_shade: u8,
    effects: i32,
    skin: i32,
    scale: i32,
    drawflags: i32,
    absolute_light: i32,
    alpha: u8,
    visframe: i32,
    dlightframe: i32,
    dlightbits: [u32; 4],
    trivial_accept: i32,
    topnode: *mut u8,
    previous_origin: Vec3,
    current_origin: Vec3,
    previous_angles: Vec3,
    current_angles: Vec3,
    move_start: f64,
    move_duration: f32,
    think_time: f64,
    lerp_flags: i32,
    lerp_finish: f64,
    previous_pose: i32,
    current_pose: i32,
    lerp_start: f32,
    lerp_duration: f32,
    #[cfg(not(feature = "platform_web_soft"))]
    light_cache: LightCache,
    light_model: *mut u8,
    light_frame: u32,
    #[cfg(not(feature = "platform_web_soft"))]
    light_history: Vec3,
    #[cfg(feature = "platform_web_soft")]
    light_history: [f32; 2],
}

// Paired with the target compiler's assertions in cl_entities.h. The light
// cache is GL-only; 32-bit x86 and wasm align double differently.
const _: () = {
    let soft = cfg!(feature = "platform_web_soft");
    let stride = match (size_of::<usize>(), align_of::<f64>(), soft) {
        (8, _, false) => 400,
        (8, _, true) => 360,
        (4, 8, false) => 376,
        (4, 8, true) => 336,
        (4, 4, false) => 364,
        (4, 4, true) => 324,
        _ => panic!("unsupported renderer ABI"),
    };
    assert!(size_of::<RenderEntity>() == stride);
    assert!(size_of::<Efrag>() == 4 * size_of::<usize>());
    assert!(size_of::<Light>() == 52 && size_of::<Style>() == 72);
};

#[no_mangle]
pub(crate) static mut cl_efrags: [Efrag; 32768] = unsafe { zeroed() };
#[no_mangle]
pub(crate) static mut cl_entities: [RenderEntity; MAX_EDICTS as usize] = unsafe { zeroed() };
#[no_mangle]
pub(crate) static mut cl_static_entities: [RenderEntity; MAX_STATICS as usize] = unsafe { zeroed() };
#[no_mangle]
pub(crate) static mut cl_lightstyle: [Style; 256] = unsafe { zeroed() };
#[no_mangle]
pub(crate) static mut cl_dlights: [Light; 128] = unsafe { zeroed() };
#[no_mangle]
pub(crate) static mut cl_numvisedicts: i32 = 0;
#[no_mangle]
pub(crate) static mut cl_visedicts: [*mut RenderEntity; 16384] = [core::ptr::null_mut(); 16384];
