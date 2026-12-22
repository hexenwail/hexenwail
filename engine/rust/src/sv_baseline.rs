// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entity baselines from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// H2 offsets are relative to entvars and entity_state respectively. HW
// measures both sets from the edict and stores full ints even for wire bytes.

use core::ffi::c_int;

use super::{facts, BaselineField, BaselineModel};
use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord, MSG_WriteShort};
use crate::sizebuf::SizeBufC;

pub(super) unsafe fn init(vars: *const u8, state: *mut u8) {
    let f = facts();
    for (src, dst) in [(f.v_origin, f.es_origin), (f.v_angles, f.es_angles)] {
        *state.add(dst).cast::<[f32; 3]>() = *vars.add(src).cast::<[f32; 3]>();
    }
    let frame = *vars.add(f.v_frame).cast::<f32>();
    let skin = *vars.add(f.v_skin).cast::<f32>();
    *state.add(f.es_frame).cast::<BaselineField>() = cvt_c(frame) as BaselineField;
    *state.add(f.es_skin).cast::<BaselineField>() = cvt_c(skin) as BaselineField;
}

// The fallible model lookup precedes these stores only in HexenWorld.
pub(super) unsafe fn appearance(vars: *const u8, state: *mut u8) {
    let f = facts();
    let scale = *vars.add(f.v_scale).cast::<f32>();
    let flags = *vars.add(f.v_drawflags).cast::<f32>();
    let light = *vars.add(f.v_abslight).cast::<f32>();
    *state.add(f.es_scale).cast::<BaselineField>() = (cvt_c_f64(scale as f64 * 100.0) & 255) as BaselineField;
    *state.add(f.es_drawflags).cast::<BaselineField>() = cvt_c(flags) as BaselineField;
    *state.add(f.es_abslight).cast::<BaselineField>() = (cvt_c_f64(light as f64 * 255.0) & 255) as BaselineField;
}

// Read back the stored fields after the host reserves or flushes signon space.
pub(super) unsafe fn write(
    msg: *mut SizeBufC,
    opcode: c_int,
    number: c_int,
    state: *const u8,
    write_angle: impl Fn(f32),
) {
    let f = facts();
    MSG_WriteByte(msg, opcode);
    MSG_WriteShort(msg, number);
    MSG_WriteShort(msg, *state.add(f.es_modelindex).cast::<BaselineModel>() as c_int);
    for offset in [
        f.es_frame,
        f.es_colormap,
        f.es_skin,
        f.es_scale,
        f.es_drawflags,
        f.es_abslight,
    ] {
        MSG_WriteByte(msg, *state.add(offset).cast::<BaselineField>() as c_int);
    }
    let origin = state.add(f.es_origin).cast::<f32>();
    let angles = state.add(f.es_angles).cast::<f32>();
    for i in 0..3 {
        MSG_WriteCoord(msg, *origin.add(i));
        write_angle(*angles.add(i));
    }
}
