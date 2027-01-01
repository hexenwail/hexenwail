// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

#[repr(C)]
pub struct Function {
    pub(crate) first: i32,
    pub(crate) start: i32,
    pub(crate) locals: i32,
    pub(crate) profile: i32,
    pub(crate) name: i32,
    pub(crate) file: i32,
    pub(crate) num_params: i32,
    pub(crate) widths: [u8; 8],
}

// dprograms_t: all offsets are bytes from the beginning of the image.
#[repr(C)]
pub struct Program {
    pub(crate) version: i32,
    pub(crate) crc: i32,
    pub(crate) statement_offset: i32,
    pub(crate) statements: i32,
    pub(crate) globaldef_offset: i32,
    pub(crate) globaldefs: i32,
    pub(crate) fielddef_offset: i32,
    pub(crate) fielddefs: i32,
    pub(crate) function_offset: i32,
    pub(crate) functions: i32,
    pub(crate) string_offset: i32,
    pub(crate) strings: i32,
    pub(crate) global_offset: i32,
    pub(crate) globals: i32,
    pub(crate) entity_fields: i32,
}

extern "C" {
    pub static mut progs: *const Program;
    pub static mut pr_functions: *mut Function;
}
