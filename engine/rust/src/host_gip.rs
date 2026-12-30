// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

// Hub files contain either one map or just the clients travelling between maps.
// Each invocation owns its stream and cursor: loading a map may spawn a server,
// load clients.gip and write it again before the outer operation returns.
use super::{
    stream::{fclose, ferror, make_comment, step_gip, Sys_fopen},
    Gip, Phase, BLOCK, COMMENT, VERSION,
};
use crate::c_cast::cvt_c;
use crate::edict_h2::Edict;
use crate::fs_bases::MAKEPATH_USERDIR;
use crate::host_reentry::reenter;
use crate::quakestore::{Path, PATH_MAX};
use crate::server_client_h2::{host_client, sv, sv_globals, svs, PRINT_DEVEL, PRINT_NORMAL};
use crate::sv_effect_h2::{SvEffect_Load, SvEffect_LoadLightstyles, SvEffect_Save};
use crate::sv_main_inv::{INV_SavePages, SV_TryLoadInventory};
use crate::vm_callback::{host_error, VmResult};
use core::ffi::{c_char, c_void, CStr};
use core::ptr;

#[cfg(feature = "cvar")]
use crate::cvar::Cvar_SetValue;
#[cfg(feature = "quakefs")]
use crate::quakefs::FS_MakePath_BUF;
#[cfg(feature = "sv_main_connect")]
use crate::sv_main_connect::SV_ModelIndex;
#[cfg(feature = "engine_storage")]
use crate::{host_restart::old_svtime, host_rules::skill};

const LISTEN: i32 = (!cfg!(feature = "h2ded_target")) as i32;
const FL_ARCHIVE_OVERRIDE: i32 = 1 << 20;

extern "C" {
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_snprintf(dst: *mut c_char, len: usize, fmt: *const c_char, ...) -> i32;
    fn fflush(file: *mut c_void) -> i32;
    #[cfg(not(feature = "quakefs"))]
    fn FS_MakePath_BUF(
        base: i32,
        error: *mut i32,
        buf: *mut c_char,
        size: usize,
        name: *const c_char,
    ) -> *mut c_char;
    #[cfg(not(feature = "cvar"))]
    fn Cvar_SetValue(name: *const c_char, value: f32);
    #[cfg(not(feature = "sv_main_connect"))]
    fn SV_ModelIndex(name: *const c_char) -> i32;
    #[cfg(not(feature = "sv_main_spawn"))]
    fn SV_SpawnServer(name: *const c_char, spot: *const c_char);
    #[cfg(not(feature = "world_link"))]
    fn SV_LinkEdict(ent: *mut Edict, touch: i32);
    #[cfg(not(feature = "engine_storage"))]
    static mut skill: crate::cvar::CvarC;
    #[cfg(not(feature = "engine_storage"))]
    static old_svtime: f64;
    fn EDICT_NUM(index: i32) -> *mut u8;
    #[cfg(not(feature = "vm_callbacks"))]
    fn PR_GetString(id: i32) -> *const c_char;
    fn PR_SetEngineString(name: *const c_char) -> i32;
    #[cfg_attr(not(feature = "engine_storage"), link_name = "save_token")]
    fn COM_Parse(text: *const c_char) -> *const c_char;
    static mut com_token: [c_char; 1024];
}

#[cfg(not(feature = "h2ded_target"))]
extern "C" {
    fn SCR_EndLoadingPlaque();
    fn ED_ResetDroppedFields();
    fn ED_DroppedFields() -> i32;
}

#[cfg(feature = "vm_callbacks")]
extern "C" {
    fn Host_TryWriteGlobals(file: *mut c_void) -> i32;
    fn Host_TryWriteEdict(file: *mut c_void, ent: *mut Edict) -> i32;
    fn Host_TryGetString(handle: i32, out: *mut *const c_char) -> i32;
    fn Host_TryParseGlobals(start: *const c_char) -> i32;
    fn Host_TryParseEdict(start: *const c_char, index: i32, ent: *mut *mut Edict) -> i32;
}
#[cfg(not(feature = "vm_callbacks"))]
extern "C" {
    fn ED_WriteGlobals(file: *mut c_void);
    fn ED_Write(file: *mut c_void, ent: *mut Edict);
    fn ED_ParseGlobals(start: *const c_char);
    fn ED_ParseEdict(start: *const c_char, ent: *mut Edict) -> *const c_char;
}

// A checked callback may cancel a frame. Close the stream on the way back
// rather than leaving it open until the next host error or process exit.
struct Stream(*mut c_void);
impl Stream {
    unsafe fn close(&mut self) {
        if !self.0.is_null() {
            fclose(core::mem::replace(&mut self.0, ptr::null_mut()));
        }
    }
}
impl Drop for Stream {
    fn drop(&mut self) {
        unsafe { self.close() }
    }
}

unsafe fn path_for(g: &mut Gip, path: &mut Path, level: *const c_char) {
    let clients = g.mode == 1;
    let name = if clients { c"clients.gip".as_ptr() } else { level };
    FS_MakePath_BUF(MAKEPATH_USERDIR, &mut g.answer, path.as_mut_ptr(), PATH_MAX, name);
    if !clients && g.answer == 0 {
        let len = CStr::from_ptr(path.as_ptr()).count_bytes();
        let suffix = c".gip".to_bytes_with_nul();
        if suffix.len() > PATH_MAX - len {
            g.answer = 1;
        } else {
            ptr::copy_nonoverlapping(suffix.as_ptr().cast(), path.as_mut_ptr().add(len), suffix.len());
        }
    }
}

unsafe fn overflow() -> VmResult<bool> {
    let mut text = [0; 96];
    q_snprintf(
        text.as_mut_ptr(),
        text.len(),
        c"Host_GIPPath: %d: string buffer overflow!".as_ptr(),
        line!() as i32,
    );
    fail(text.as_ptr())
}
unsafe fn fail(message: *const c_char) -> VmResult<bool> {
    host_error(message)?;
    unreachable!()
}

pub(crate) unsafe fn save_level(clients: i32) -> VmResult<bool> {
    let mut g: Gip = core::mem::zeroed();
    g.phase = Phase::Save;
    g.mode = clients;
    g.writing = 1;
    g.client = LISTEN;
    g.limit = if clients != 0 {
        svs.maxclients + 1
    } else {
        sv.map.num_edicts
    };
    let mut path = [0; PATH_MAX];
    let mut comment = [0; COMMENT + 1];
    let mut stream = Stream(ptr::null_mut());
    let mut ent: *mut Edict = ptr::null_mut();
    loop {
        let name = (&raw const sv.name).cast();
        match step_gip(
            &mut g,
            stream.0,
            comment.as_mut_ptr().cast(),
            name,
            (&raw const sv.map.lightstyles).cast(),
        ) {
            Phase::Path => path_for(&mut g, &mut path, name),
            Phase::Overflow => return overflow(),
            Phase::OpenWrite => {
                stream.0 = Sys_fopen(path.as_ptr(), c"w".as_ptr());
                g.answer = i32::from(!stream.0.is_null());
            }
            Phase::CannotWrite => CON_Printf(
                PRINT_NORMAL,
                c"SaveGamestate: Unable to open %s for writing!\n".as_ptr(),
                path.as_ptr(),
            ),
            Phase::SaveFailed => {
                return fail(c"SaveGamestate: The level could not be saved properly!".as_ptr())
            }
            Phase::Header => {
                make_comment(&mut comment);
                g.skill = skill.value;
                g.time = sv.time;
            }
            Phase::SaveEffects => {
                let result = SvEffect_Save(stream.0);
                check_effects(&mut stream, result, true)?;
            }
            Phase::SavePages => INV_SavePages(stream.0),
            Phase::WriteGlobals => {
                // SAFETY: The save owns this open stream until completion.
                unsafe { crate::vm_call!(ED_WriteGlobals, Host_TryWriteGlobals, stream.0) }?
            }
            Phase::BeginEdicts => host_client = svs.clients,
            Phase::Inspect => {
                ent = EDICT_NUM(g.index).cast();
                g.answer = cvt_c((*ent).v.flags) & FL_ARCHIVE_OVERRIDE;
                g.free = i32::from(clients != 0 && (*host_client).active == 0);
            }
            Phase::WriteEdict => {
                // SAFETY: This live edict and stream are borrowed only for the write.
                unsafe { crate::vm_call!(ED_Write, Host_TryWriteEdict, stream.0, ent) }?;
                fflush(stream.0);
            }
            Phase::Advance => host_client = host_client.add(1),
            Phase::Finish => {
                g.answer = ferror(stream.0);
                stream.close();
            }
            Phase::Done => return Ok(true),
            Phase::Failed => return Ok(false),
            _ => unreachable!(),
        }
    }
}

unsafe fn check_effects(
    file: &mut Stream,
    result: crate::sv_effect_h2::FileResult,
    writing: bool,
) -> VmResult<()> {
    let mut text = [0; 128];
    let message = crate::sv_effect_h2::effect_file_error(result, writing as i32, &mut text);
    if message.is_null() {
        return Ok(());
    }
    file.close();
    host_error(message)
}

unsafe fn parse_edict(start: *const c_char, number: i32) -> VmResult<*mut Edict> {
    #[cfg(feature = "vm_callbacks")]
    {
        // EDICT_NUM can reject a saved index before parsing starts.
        let mut ent = ptr::null_mut();
        crate::vm_callback::status(Host_TryParseEdict(start, number, &mut ent))?;
        Ok(ent)
    }
    #[cfg(not(feature = "vm_callbacks"))]
    {
        let ent = EDICT_NUM(number).cast::<Edict>();
        (*ent).free = 0;
        ED_ParseEdict(start, ent);
        Ok(ent)
    }
}

pub(crate) unsafe fn load_level(
    level: *const c_char,
    spot: *const c_char,
    mode: i32,
) -> VmResult<bool> {
    let mut g: Gip = core::mem::zeroed();
    g.phase = Phase::Load;
    g.mode = mode;
    g.client = LISTEN;
    g.answer = sv.active;
    let mut stream = Stream(ptr::null_mut());
    let mut path = [0; PATH_MAX];
    // Neither the style reader nor the VM parser reads past the terminator
    // written by the input codec. Avoid clearing a 32 KiB block on entry.
    let mut storage = core::mem::MaybeUninit::<[c_char; BLOCK]>::uninit();
    let block = storage.as_mut_ptr().cast::<c_char>();
    let mut start = ptr::null();
    let mut ent: *mut Edict = ptr::null_mut();
    loop {
        match step_gip(&mut g, stream.0, block, ptr::null(), ptr::null()) {
            Phase::Inactive => {
                CON_Printf(PRINT_NORMAL, c"LoadGamestate: server not active\n".as_ptr())
            }
            Phase::Path => path_for(&mut g, &mut path, level),
            Phase::Overflow => return overflow(),
            Phase::ShowPath => CON_Printf(
                PRINT_NORMAL,
                c"Loading game from %s...\n".as_ptr(),
                path.as_ptr(),
            ),
            Phase::OpenRead => {
                stream.0 = Sys_fopen(path.as_ptr(), c"r".as_ptr());
                g.answer = i32::from(!stream.0.is_null());
            }
            Phase::Missing => {
                return fail(c"LoadGamestate: ERROR: couldn't open savefile".as_ptr())
            }
            Phase::BadVersion => {
                stream.close();
                let mut text = [0; 96];
                q_snprintf(
                    text.as_mut_ptr(),
                    text.len(),
                    c"Savegame is version %i, not %i".as_ptr(),
                    g.version,
                    VERSION,
                );
                return fail(text.as_ptr());
            }
            Phase::Truncated | Phase::BlockOverflow | Phase::BadBrace => {
                stream.close();
                let text = match g.phase {
                    Phase::Truncated => c"LoadGamestate: ERROR: truncated savefile",
                    Phase::BlockOverflow => c"LoadGamestate: Loadgame buffer overflow",
                    _ => c"LoadGamestate: First token isn't a brace",
                };
                return fail(text.as_ptr());
            }
            Phase::Spawn => {
                Cvar_SetValue(c"skill".as_ptr(), g.skill);
                #[cfg(feature = "sv_main_spawn")]
                crate::sv_main_spawn::spawn_server(g.map.as_ptr(), spot)?;
                #[cfg(not(feature = "sv_main_spawn"))]
                SV_SpawnServer(g.map.as_ptr(), spot);
                g.answer = sv.active;
            }
            Phase::SpawnFailed => {
                stream.close();
                CON_Printf(PRINT_NORMAL, c"Couldn't load map\n".as_ptr());
                #[cfg(not(feature = "h2ded_target"))]
                crate::vm_callback::invoke(SCR_EndLoadingPlaque)?;
            }
            Phase::LoadEffects => {
                let styles = SvEffect_LoadLightstyles(stream.0, block);
                check_effects(&mut stream, styles, false)?;
                let effects = SvEffect_Load(stream.0);
                check_effects(&mut stream, effects, false)?;
            }
            Phase::LoadPages => {
                let error = SV_TryLoadInventory(stream.0);
                if !error.is_null() {
                    stream.close();
                    return fail(error);
                }
            }
            Phase::Token => {
                start = COM_Parse(block);
                g.answer = match CStr::from_ptr((&raw const com_token).cast()).to_bytes() {
                    b"" => 0,
                    b"{" => 1,
                    _ => -1,
                };
            }
            Phase::Globals => {
                // SAFETY: The current input block remains live through the parse.
                unsafe { crate::vm_call!(ED_ParseGlobals, Host_TryParseGlobals, start) }?;
                *sv_globals.startspot = PR_SetEngineString((&raw const sv.map.startspot).cast());
            }
            Phase::ParseEdict => {
                ent = parse_edict(start, g.number)?;
                g.free = (*ent).free;
                g.limit = sv.map.num_edicts;
            }
            Phase::Restored => (*ent).v.stats_restored = 1.0,
            Phase::Extend => {
                CON_Printf(
                    PRINT_DEVEL,
                    c"LoadGamestate: entnum %d >= sv.num_edicts (%d)\n".as_ptr(),
                    g.number,
                    sv.map.num_edicts,
                );
                sv.map.num_edicts = g.number + 1;
            }
            Phase::Link => {
                #[cfg(feature = "world_link")]
                crate::world_link::link_edict(ent.cast(), 0)?;
                #[cfg(not(feature = "world_link"))]
                SV_LinkEdict(ent, 0);
                g.model = (*ent).v.model;
                g.value = (*ent).v.modelindex;
            }
            Phase::Model => {
                #[cfg(feature = "vm_callbacks")]
                let name = {
                    let mut name = ptr::null();
                    crate::vm_callback::status(Host_TryGetString(g.model, &mut name))?;
                    name
                };
                #[cfg(not(feature = "vm_callbacks"))]
                let name = PR_GetString(g.model);
                g.answer = SV_ModelIndex(name);
            }
            Phase::Correct => (*ent).v.modelindex = g.answer as f32,
            Phase::Close => stream.close(),
            #[cfg(not(feature = "h2ded_target"))]
            Phase::ResetDropped => ED_ResetDroppedFields(),
            #[cfg(not(feature = "h2ded_target"))]
            Phase::Dropped => g.answer = ED_DroppedFields(),
            #[cfg(not(feature = "h2ded_target"))]
            Phase::Warn => {
                let suffix = if g.answer == 1 { c"" } else { c"s" };
                CON_Printf(PRINT_NORMAL, c"WARNING: %d saved field%s could not be restored.\nThis save was written by different gamecode; some entity state is lost.\n".as_ptr(), g.answer, suffix.as_ptr());
            }
            Phase::Clock => {
                sv.time = g.time;
                if mode == 0 {
                    sv.paused = 1;
                }
            }
            Phase::ServerFlags => *sv_globals.serverflags = svs.serverflags as f32,
            Phase::Reenter => reenter(mode, old_svtime, LISTEN)?,
            Phase::Corrected => {
                CON_Printf(PRINT_DEVEL, c"*** Auto-corrected model indexes!\n".as_ptr())
            }
            Phase::Done => return Ok(true),
            Phase::Failed => return Ok(false),
            _ => unreachable!(),
        }
    }
}

// The standalone save fixture also drives each GIP mode independently.
#[cfg(all(not(feature = "engine_storage"), feature = "vm_callbacks"))]
#[no_mangle]
pub unsafe extern "C" fn Host_TryGip(
    level: *const c_char,
    spot: *const c_char,
    mode: i32,
    writing: i32,
    result: *mut i32,
) -> i32 {
    let run = if writing != 0 {
        save_level(mode)
    } else {
        load_level(level, spot, mode)
    };
    match run {
        Ok(ok) => {
            *result = if ok { 0 } else { -1 };
            0
        }
        Err(_) => 1,
    }
}
