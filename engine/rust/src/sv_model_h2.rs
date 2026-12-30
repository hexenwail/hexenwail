// SPDX-License-Identifier: GPL-2.0-or-later
// Server-visible qmodel_t fields from sv_model.h, model.h and gl_model.h.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::{server_client_h2::map::MAX_QPATH, world_trace::Hull};
use core::ffi::{c_char, c_void};

#[repr(C)]
struct List<T> {
    count: i32,
    data: *mut T,
}

#[repr(C)]
pub struct TextureHeader {
    pub name: [c_char; 16],
    pub width: u32,
    pub height: u32,
}

#[repr(C)]
struct GlFlags {
    ex_flags: i32,
    has_sky: i32,
    lit_water: i32,
    lit: i32,
}

// Prefix only: models belong to the loader. Never stride an array with this type.
// The first count may start in the middle of a pointer-sized word, unlike the
// following count/pointer pairs. Keep it directly after the surface range.
#[repr(C)]
struct Model<Meta, const LISTS: usize, Textures, Delux> {
    name: [c_char; MAX_QPATH],
    path_id: u32,
    needload: i32,
    kind: i32,
    meta: Meta,
    mins: [f32; 3],
    maxs: [f32; 3],
    radius: f32,
    first_surface: i32,
    surface_count: i32,
    numsubmodels: i32,
    submodels: *mut c_void,
    planes: List<c_void>,
    leafs: List<c_void>,
    // Vertices, nodes, texinfo, surfaces, clipnodes; clients also have edges,
    // surfedges and marksurfaces. Only the number of pairs matters here.
    lists: [List<c_void>; LISTS],
    hulls: [Hull; 8],
    textures: Textures,
    visdata: *mut u8,
    lightdata: *mut u8,
    delux: Delux,
    entities: *mut c_char,
}

// Dedicated: flags, numframes. Clients: numframes, synctype, flags.
type Dedicated = Model<[i32; 2], 5, (), ()>;
type Software = Model<[i32; 3], 8, List<*mut TextureHeader>, ()>;
#[repr(C)]
struct GlMeta {
    common: [i32; 3],
    flags: GlFlags,
}
type GlBrush = Model<GlMeta, 8, List<*mut TextureHeader>, *mut u8>;
#[repr(C)]
pub struct GlModel {
    brush: GlBrush,
    pub glow: [f32; 10],
}

impl GlModel {
    /// # Safety
    /// `model` must point to the readable prefix of a GL qmodel_t.
    pub unsafe fn flags(model: *const Self) -> i32 {
        // SAFETY: the caller selected GL and supplied the loader's live model.
        unsafe { (*model).brush.meta.flags.ex_flags }
    }
}

#[repr(i32)]
#[derive(Clone, Copy)]
#[allow(dead_code)] // A shipping archive constructs only its own variant.
pub enum Kind {
    Dedicated,
    Software,
    Gl,
}
#[cfg(feature = "engine_storage")]
pub const MODEL_KIND: Kind = if cfg!(feature = "h2ded_target") {
    Kind::Dedicated
} else if cfg!(feature = "platform_web_soft") {
    Kind::Software
} else {
    Kind::Gl
};

// The isolated replay links one archive to each of the three C layouts.
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    #[link_name = "SvMain_ModelKind"]
    pub static MODEL_KIND: Kind;
}

#[inline(always)]
fn kind() -> Kind {
    #[cfg(feature = "engine_storage")]
    { MODEL_KIND }
    #[cfg(not(feature = "engine_storage"))]
    // SAFETY: every harness links a constant valid discriminant for its C headers.
    unsafe { MODEL_KIND }
}

macro_rules! field {
    ($model:expr, $($member:ident).+) => {
        match kind() {
            // SAFETY: each accessor requires a live model of the linked kind.
            Kind::Dedicated => unsafe { (*$model.cast::<Dedicated>()).$($member).+ },
            // SAFETY: the software prefix includes the client lists.
            Kind::Software => unsafe { (*$model.cast::<Software>()).$($member).+ },
            // SAFETY: the GL prefix also includes the renderer flags.
            Kind::Gl => unsafe { (*$model.cast::<GlBrush>()).$($member).+ },
        }
    };
}

/// # Safety
/// `model` must be a readable qmodel_t of the linked kind.
pub unsafe fn numframes(model: *mut u8) -> i32 {
    match kind() {
        // SAFETY: the dedicated model stores flags before numframes.
        Kind::Dedicated => unsafe { (*model.cast::<Dedicated>()).meta[1] },
        // SAFETY: the client layouts put numframes first in the metadata.
        Kind::Software => unsafe { (*model.cast::<Software>()).meta[0] },
        // SAFETY: GL's common metadata precedes its renderer flags.
        Kind::Gl => unsafe { (*model.cast::<GlBrush>()).meta.common[0] },
    }
}

/// # Safety
/// `model` must be a live brush model of the linked kind. The hulls
/// belong to the loader and expire with the model.
pub(crate) unsafe fn first_hull(model: *mut u8) -> *mut Hull {
    match kind() {
        // SAFETY: each projection stays inside the corresponding brush prefix.
        Kind::Dedicated => unsafe { (&raw mut (*model.cast::<Dedicated>()).hulls).cast() },
        // SAFETY: the caller supplies the software layout on this target.
        Kind::Software => unsafe { (&raw mut (*model.cast::<Software>()).hulls).cast() },
        // SAFETY: the caller supplies the GL layout on this target.
        Kind::Gl => unsafe { (&raw mut (*model.cast::<GlBrush>()).hulls).cast() },
    }
}

/// # Safety
/// `model` must have the linked brush layout and readable entities field.
pub unsafe fn entities(model: *mut u8) -> *mut c_char {
    field!(model, entities)
}
/// # Safety
/// `model` must have the linked brush layout and readable leaf count.
pub unsafe fn numleafs(model: *mut u8) -> i32 {
    field!(model, leafs.count)
}
/// # Safety
/// `model` must have the linked brush layout and readable submodel count.
pub unsafe fn numsubmodels(model: *mut u8) -> i32 {
    field!(model, numsubmodels)
}
/// # Safety
/// `model` must have the linked brush layout and readable light data field.
pub unsafe fn lightdata(model: *mut u8) -> *mut u8 {
    field!(model, lightdata)
}
/// # Safety
/// `model` must have the linked brush layout and readable visibility field.
pub unsafe fn visdata(model: *mut u8) -> *mut u8 {
    field!(model, visdata)
}

/// # Safety
/// `model` must be a live client brush model of the linked kind.
unsafe fn textures(model: *mut u8) -> *const List<*mut TextureHeader> {
    match kind() {
        // SAFETY: raw projections into the caller's matching client prefix.
        Kind::Gl => unsafe { &raw const (*model.cast::<GlBrush>()).textures },
        // SAFETY: the software prefix has a different offset for this list.
        Kind::Software => unsafe { &raw const (*model.cast::<Software>()).textures },
        Kind::Dedicated => unreachable!(),
    }
}

/// # Safety
/// `model` must be a loaded client brush model with an initialized texture list.
pub unsafe fn numtextures(model: *mut u8) -> i32 {
    // SAFETY: read only the count in that live client model.
    unsafe { (*textures(model)).count }
}

/// # Safety
/// `model` must be a loaded client brush model and `index` must be in its
/// texture list. Individual entries may be null.
pub unsafe fn texture(model: *mut u8, index: i32) -> *mut TextureHeader {
    // SAFETY: the caller checked this index against this model's count.
    unsafe { *(*textures(model)).data.offset(index as isize) }
}

// Check the selected prefix independently of which fields a given map exercises.
/// # Safety
/// `offsets` must point to the harness's readable nine-element layout table.
#[cfg(all(feature = "sv_main_spawn", not(feature = "engine_storage")))]
#[no_mangle]
pub unsafe extern "C" fn SvMain_CheckModelLayout(offsets: *const [usize; 9]) -> i32 {
    // SAFETY: the harness supplies a complete table for the linked kind.
    let actual = unsafe { &*offsets };
    (*actual == layout_offsets(kind())) as i32
}

#[cfg(all(feature = "sv_main_spawn", not(feature = "engine_storage")))]
#[forbid(unsafe_code)]
fn layout_offsets(kind: Kind) -> [usize; 9] {
    use core::mem::offset_of;
    macro_rules! layout {
        ($ty:ty, $textures:expr, $effects:expr) => {{
            let [count, list] = $textures;
            let [flags, glow] = $effects;
            [
                offset_of!($ty, numsubmodels),
                offset_of!($ty, leafs.count),
                offset_of!($ty, visdata),
                offset_of!($ty, lightdata),
                offset_of!($ty, entities),
                count,
                list,
                flags,
                glow,
            ]
        }};
    }
    match kind {
        Kind::Dedicated => layout!(Dedicated, [0; 2], [0; 2]),
        Kind::Software => layout!(
            Software,
            [
                offset_of!(Software, textures.count),
                offset_of!(Software, textures.data)
            ],
            [0; 2]
        ),
        Kind::Gl => layout!(
            GlBrush,
            [
                offset_of!(GlBrush, textures.count),
                offset_of!(GlBrush, textures.data)
            ],
            [
                offset_of!(GlBrush, meta.flags.ex_flags),
                offset_of!(GlModel, glow)
            ]
        ),
    }
}
