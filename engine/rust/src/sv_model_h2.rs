// SPDX-License-Identifier: GPL-2.0-or-later
// Server-visible qmodel_t fields from sv_model.h, model.h and gl_model.h.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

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
    pub unsafe fn flags(model: *const Self) -> i32 {
        (*model).brush.meta.flags.ex_flags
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

macro_rules! field {
    ($model:expr, $($member:ident).+) => {
        match MODEL_KIND {
            Kind::Dedicated => (*$model.cast::<Dedicated>()).$($member).+,
            Kind::Software => (*$model.cast::<Software>()).$($member).+,
            Kind::Gl => (*$model.cast::<GlBrush>()).$($member).+,
        }
    };
}

pub unsafe fn numframes(model: *mut u8) -> i32 {
    match MODEL_KIND {
        Kind::Dedicated => (*model.cast::<Dedicated>()).meta[1],
        Kind::Software => (*model.cast::<Software>()).meta[0],
        Kind::Gl => (*model.cast::<GlBrush>()).meta.common[0],
    }
}
pub(crate) unsafe fn first_hull(model: *mut u8) -> *mut Hull {
    match MODEL_KIND {
        Kind::Dedicated => (&raw mut (*model.cast::<Dedicated>()).hulls).cast(),
        Kind::Software => (&raw mut (*model.cast::<Software>()).hulls).cast(),
        Kind::Gl => (&raw mut (*model.cast::<GlBrush>()).hulls).cast(),
    }
}
pub unsafe fn entities(model: *mut u8) -> *mut c_char {
    field!(model, entities)
}
pub unsafe fn numleafs(model: *mut u8) -> i32 {
    field!(model, leafs.count)
}
pub unsafe fn numsubmodels(model: *mut u8) -> i32 {
    field!(model, numsubmodels)
}
pub unsafe fn lightdata(model: *mut u8) -> *mut u8 {
    field!(model, lightdata)
}
pub unsafe fn visdata(model: *mut u8) -> *mut u8 {
    field!(model, visdata)
}

unsafe fn textures(model: *mut u8) -> *const List<*mut TextureHeader> {
    match MODEL_KIND {
        Kind::Gl => &raw const (*model.cast::<GlBrush>()).textures,
        Kind::Software => &raw const (*model.cast::<Software>()).textures,
        Kind::Dedicated => unreachable!(),
    }
}
pub unsafe fn numtextures(model: *mut u8) -> i32 {
    (*textures(model)).count
}
pub unsafe fn texture(model: *mut u8, index: i32) -> *mut TextureHeader {
    *(*textures(model)).data.offset(index as isize)
}

// Check the selected prefix independently of which fields a given map exercises.
#[cfg(all(feature = "sv_main_spawn", not(feature = "engine_storage")))]
#[no_mangle]
pub unsafe extern "C" fn SvMain_CheckModelLayout(offsets: *const [usize; 9]) -> i32 {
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
    let expected = match MODEL_KIND {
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
    };
    (*offsets == expected) as i32
}
