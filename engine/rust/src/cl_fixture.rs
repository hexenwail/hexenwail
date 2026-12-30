// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Deterministic sprite and alias fixtures for the renderer sweeps (#340).

#![deny(unsafe_op_in_unsafe_fn)]

use super::{renderer_colormap, Model, Vec3, MAX_STATICS};
use crate::cl_storage::{cl, cl_static_entities};
use crate::client_static::cls;
use crate::cmd::{Cmd_Argc, Cmd_Argv};
use crate::host_rules::skill;
use crate::quakefs::{FS_OpenFileHandle, FS_fclose, FS_fread};
use crate::server_client_h2::{sv, sv_globals};
use core::{ffi::{c_char, CStr}, mem::MaybeUninit, ptr};

extern "C" {
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn Host_TryLoadModel(name: *const c_char, model: *mut Model) -> i32;
    fn Host_TryAddEfrags(entity: *mut u8) -> i32;
    fn atof(text: *const c_char) -> f64;
    fn atoi(text: *const c_char) -> i32;
    static cl_fixture_model_type: usize;
}

mod policy {
    #![forbid(unsafe_code)]

    use super::{Model, Vec3};
    use crate::cl_storage::RenderEntity;

    pub(super) struct Pose {
        pub origin: Vec3,
        pub angles: Vec3,
        pub frame: i32,
        pub flags: i32,
    }

    pub(super) fn place(entity: &mut RenderEntity, model: Model, colors: *mut u8, pose: Pose) {
        entity.model = model;
        entity.colormap = colors;
        entity.origin = pose.origin;
        entity.angles = pose.angles;
        entity.frame = pose.frame;
        entity.drawflags = pose.flags;
        let base = &mut entity.baseline.values;
        base.origin = pose.origin;
        base.angles = pose.angles;
        base.frame = pose.frame as u8;
        base.drawflags = pose.flags as u8;
    }
}

/// # Safety
/// Run in an engine command with initialized client state. An active local
/// server must have installed its live deathmatch and coop globals.
#[no_mangle]
pub unsafe extern "C" fn CL_TestFixtureAllowed() -> i32 {
    // SAFETY: the engine thread owns these fields. Short-circuit before
    // accessing VM globals when there is no active local server.
    if unsafe {
        cls.state != 2 || cl.world.is_null() || sv.active == 0
            || *sv_globals.deathmatch != 0.0 || *sv_globals.coop != 0.0 || skill.integer > 2
    } {
        // SAFETY: the dispatcher supplies a terminated command name for %s.
        unsafe { CON_Printf(0, c"%s: single player only, skill 2 or under\n".as_ptr(), Cmd_Argv(0)) };
        return 0;
    }
    1
}

/// # Safety
/// Read the pool count on the engine thread. Use the index before the
/// next callback, which can append another entity.
unsafe fn next_slot() -> Option<usize> {
    // SAFETY: the engine thread owns the static entity pool and count.
    let count = unsafe { cl.num_statics };
    if !(0..MAX_STATICS).contains(&count) {
        // SAFETY: static format with no substitutions.
        unsafe { CON_Printf(0, c"testentity: too many static entities\n".as_ptr()) };
        return None;
    }
    Some(count as usize)
}

/// # Safety
/// Engine command callback with initialized renderer, filesystem and server
/// state. Model loading must return a live model or null on normal return.
pub(crate) unsafe extern "C" fn test_entity() {
    // SAFETY: this callback owns the current command until retokenization.
    let argc = unsafe { Cmd_Argc() };
    if !matches!(argc, 5 | 8..=10) {
        // SAFETY: static format with no substitutions.
        unsafe {
            CON_Printf(0, c"usage: testentity <model> <x> <y> <z> [<pitch> <yaw> <roll> [<frame> [<drawflags>]]]\n".as_ptr());
        }
        return;
    }
    // SAFETY: check the live engine state before touching the pool or files.
    if unsafe { CL_TestFixtureAllowed() } == 0 { return; }
    if unsafe { next_slot() }.is_none() { return; }

    // Snapshot command tokens before filesystem and model callbacks can
    // replace them. The tokenizer duplicates a terminated 1024-byte com_token.
    let mut path = [0u8; 1024];
    // SAFETY: argument one is present and terminated, and we copy it immediately.
    let token = unsafe { CStr::from_ptr(Cmd_Argv(1)) }.to_bytes_with_nul();
    path[..token.len()].copy_from_slice(token);
    let name = path.as_ptr().cast::<c_char>();
    let xyz = |first| core::array::from_fn(|i| {
        // SAFETY: argc admits the entire triple and atof consumes each token now.
        unsafe { atof(Cmd_Argv(first + i as i32)) as f32 }
    });
    let pose = policy::Pose {
        origin: xyz(2),
        angles: if argc >= 8 { xyz(5) } else { [0.0; 3] },
        // SAFETY: the optional integer tokens are present under these guards.
        frame: if argc >= 9 { unsafe { atoi(Cmd_Argv(8)) } } else { 0 },
        flags: if argc >= 10 { unsafe { atoi(Cmd_Argv(9)) } } else { 0 },
    };

    // Check the file, not its extension. Loading a brush mid-map would
    // replace the inline submodels still referenced by the live world.
    let mut file = MaybeUninit::uninit();
    // SAFETY: name is a local C string and file is an exclusive unopened handle.
    if unsafe { FS_OpenFileHandle(name, file.as_mut_ptr(), ptr::null_mut()) } < 0 {
        // SAFETY: name is still live and terminated.
        unsafe { CON_Printf(0, c"testentity: can't find %s\n".as_ptr(), name) };
        return;
    }
    let mut id = [0u8; 4];
    // SAFETY: successful open initialized file. Read at most four bytes into
    // a disjoint buffer and close this handle exactly once, even on short reads.
    let n = unsafe { FS_fread(id.as_mut_ptr().cast(), 1, id.len(), file.as_mut_ptr()) };
    unsafe { FS_fclose(file.as_mut_ptr()) };
    if n != 4 || !matches!(&id, b"IDSP" | b"IDPO" | b"RAPO") {
        // SAFETY: name is still live and terminated.
        unsafe { CON_Printf(0, c"testentity: %s is not a sprite or an alias model\n".as_ptr(), name) };
        return;
    }
    let mut model = ptr::null_mut();
    // SAFETY: stack name and output slot live through the checked host callback.
    if unsafe { Host_TryLoadModel(name, &mut model) } != 0 { return; }
    // SAFETY: C exports the aligned type offset for this renderer's qmodel_t.
    if model.is_null() || !matches!(unsafe { *model.add(cl_fixture_model_type).cast::<i32>() }, 1 | 2) {
        // SAFETY: name is still live and terminated.
        unsafe { CON_Printf(0, c"testentity: can't load %s\n".as_ptr(), name) };
        return;
    }
    // SAFETY: recheck the count after model loading; the renderer's colormap
    // slot is live and reading it invokes no callback.
    let Some(index) = (unsafe { next_slot() }) else { return };
    let colors = unsafe { renderer_colormap() };
    // SAFETY: index is in the fixed array and its unused slot is exclusive.
    // RenderEntity's C reset state is all zeros on every renderer.
    let entity = unsafe { &raw mut cl_static_entities[index] };
    unsafe { entity.write_bytes(0, 1) };
    // SAFETY: the initialized slot is borrowed only for non-reentrant setup.
    policy::place(unsafe { &mut *entity }, model, colors, pose);
    // SAFETY: publish the completed entity before the renderer can reenter.
    unsafe { cl.num_statics += 1 };
    // SAFETY: the entity lives in the permanent pool; no Rust borrow remains.
    unsafe { Host_TryAddEfrags(entity.cast()) };
}
