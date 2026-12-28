// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Deterministic sprite and alias fixtures for the renderer sweeps (#340).

use super::{Base, F, H2_ParseRenderer, Model, Vec3};
use crate::client_static::cls;
use crate::cmd::{Cmd_Argc, Cmd_Argv};
use crate::host_rules::skill;
use crate::quakefs::{FS_OpenFileHandle, FS_fclose, FS_fread};
use crate::server_client_h2::{sv, sv_globals};
use core::{ffi::c_char, mem::MaybeUninit, ptr};

extern "C" {
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn Host_TryLoadModel(name: *const c_char, model: *mut Model) -> i32;
    fn Host_TryAddEfrags(entity: *mut u8) -> i32;
    fn atof(text: *const c_char) -> f64;
    fn atoi(text: *const c_char) -> i32;
    static cl_fixture_model_type: usize;
}

#[no_mangle]
pub unsafe extern "C" fn CL_TestFixtureAllowed() -> i32 {
    if cls.state != 2 || (*F.world).is_null() || sv.active == 0
        || *sv_globals.deathmatch != 0.0 || *sv_globals.coop != 0.0 || skill.integer > 2
    {
        CON_Printf(0, c"%s: single player only, skill 2 or under\n".as_ptr(), Cmd_Argv(0));
        return 0;
    }
    1
}

pub(crate) unsafe extern "C" fn test_entity() {
    let argc = Cmd_Argc();
    if !matches!(argc, 5 | 8..=10) {
        CON_Printf(0, c"usage: testentity <model> <x> <y> <z> [<pitch> <yaw> <roll> [<frame> [<drawflags>]]]\n".as_ptr());
        return;
    }
    if CL_TestFixtureAllowed() == 0 { return; }
    if *F.num_statics >= super::MAX_STATICS {
        CON_Printf(0, c"testentity: too many static entities\n".as_ptr());
        return;
    }
    // Check the file, not its extension. Loading a brush mid-map would
    // replace the inline submodels still referenced by the live world.
    let name = Cmd_Argv(1);
    let mut file = MaybeUninit::uninit();
    if FS_OpenFileHandle(name, file.as_mut_ptr(), ptr::null_mut()) < 0 {
        CON_Printf(0, c"testentity: can't find %s\n".as_ptr(), name);
        return;
    }
    let mut id = [0u8; 4];
    let n = FS_fread(id.as_mut_ptr().cast(), 1, 4, file.as_mut_ptr());
    FS_fclose(file.as_mut_ptr());
    if n != 4 || !matches!(&id, b"IDSP" | b"IDPO" | b"RAPO") {
        CON_Printf(0, c"testentity: %s is not a sprite or an alias model\n".as_ptr(), name);
        return;
    }
    let mut model = ptr::null_mut();
    if Host_TryLoadModel(name, &mut model) != 0 { return; }
    if model.is_null() || !matches!(*model.add(cl_fixture_model_type).cast::<i32>(), 1 | 2) {
        CON_Printf(0, c"testentity: can't load %s\n".as_ptr(), name);
        return;
    }
    let e = F.statics.add(*F.num_statics as usize * F.stride);
    *F.num_statics += 1;
    e.write_bytes(0, F.stride);
    field!(e, model, Model) = model;
    field!(e, colormap, *mut u8) = *H2_ParseRenderer.colors;
    let xyz = |first| core::array::from_fn(|i| atof(Cmd_Argv(first + i as i32)) as f32);
    let origin = xyz(2);
    let angles = if argc >= 8 { xyz(5) } else { [0.0; 3] };
    let frame = if argc >= 9 { atoi(Cmd_Argv(8)) } else { 0 };
    let flags = if argc >= 10 { atoi(Cmd_Argv(9)) } else { 0 };
    field!(e, origin, Vec3) = origin;
    field!(e, angles, Vec3) = angles;
    field!(e, frame, i32) = frame;
    field!(e, drawflags, i32) = flags;
    let base = &mut field!(e, baseline, Base).values;
    base.origin = origin;
    base.angles = angles;
    base.frame = frame as u8;
    base.drawflags = flags as u8;
    Host_TryAddEfrags(e);
}
