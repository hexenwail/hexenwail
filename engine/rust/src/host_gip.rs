// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

// Hub files contain either one map or just the clients travelling between maps.
// Each invocation owns its stream and cursor: loading a map may spawn a server,
// load clients.gip and write it again before the outer operation returns.
use super::{
    stream::{ferror, make_comment, step_gip, Stream},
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

#[forbid(unsafe_code)]
mod archive {
    use super::{c_char, Path};

    pub(super) fn append_extension(path: &mut Path) -> bool {
        let Some(end) = path.iter().position(|&c| c == 0) else { return false };
        let suffix = b".gip\0";
        let Some(out) = path.get_mut(end..end + suffix.len()) else { return false };
        for (dst, &c) in out.iter_mut().zip(suffix) { *dst = c as c_char; }
        true
    }

    pub(super) fn token(bytes: &[u8]) -> i32 {
        match bytes {
            b"" => 0,
            b"{" => 1,
            _ => -1,
        }
    }

    pub(super) fn limit(clients: i32, maxclients: i32, edicts: i32) -> i32 {
        if clients != 0 { maxclients + 1 } else { edicts }
    }
}

/// # Safety
/// The host filesystem is initialized; except for clients.gip, `level`
/// must be a terminated input separate from this cursor and path.
unsafe fn path_for(g: &mut Gip, path: &mut Path, level: *const c_char) {
    let clients = g.mode == 1;
    let name = if clients { c"clients.gip".as_ptr() } else { level };
    // SAFETY: the builder consumes the selected string synchronously and
    // receives disjoint, bounded stack outputs.
    unsafe { FS_MakePath_BUF(MAKEPATH_USERDIR, &mut g.answer, path.as_mut_ptr(), PATH_MAX, name) };
    if !clients && g.answer == 0 && !archive::append_extension(path) {
        g.answer = 1;
    }
}

/// # Safety
/// Run on the host thread with a checked error target or terminating host.
unsafe fn overflow() -> VmResult<bool> {
    let mut text = [0; 96];
    // SAFETY: the bounded formatter consumes one int in the literal format.
    unsafe {
        q_snprintf(
            text.as_mut_ptr(), text.len(),
            c"Host_GIPPath: %d: string buffer overflow!".as_ptr(), line!() as i32,
        );
    }
    // SAFETY: host_error consumes the local terminated message now.
    unsafe { fail(text.as_ptr()) }
}

/// # Safety
/// The host must copy `message`, a terminated string, before cancellation.
/// Without checked callbacks, host errors must terminate the process.
unsafe fn fail(message: *const c_char) -> VmResult<bool> {
    // SAFETY: no live stream or engine borrow is passed to error handling.
    unsafe { host_error(message) }?;
    unreachable!()
}

/// # Safety
/// The simulation thread owns the map, VM, edict arena and client array.
/// `clients` selects the client prefix (1) or whole level (0). Writers
/// borrow the FILE and may cancel but must not close it or unload the map.
/// Checked callbacks catch non-local exits beneath this frame.
pub(crate) unsafe fn save_level(clients: i32) -> VmResult<bool> {
    // SAFETY: Phase::Save is zero; the other fields are numeric or arrays.
    let mut g: Gip = unsafe { core::mem::zeroed() };
    g.phase = Phase::Save;
    g.mode = clients;
    g.writing = 1;
    g.client = LISTEN;
    // SAFETY: capture just the bounds, not any borrows into the active map.
    let (maxclients, edicts) = unsafe { (svs.maxclients, sv.map.num_edicts) };
    g.limit = archive::limit(clients, maxclients, edicts);
    let mut path = [0; PATH_MAX];
    let mut comment = [0; COMMENT + 1];
    let mut stream = Stream::closed();
    let mut ent: *mut Edict = ptr::null_mut();
    loop {
        // SAFETY: fetch current map pointers for this transition only. The
        // Header step consumes the completed comment and all 256 styles;
        // no write step treats the comment as a read-side BLOCK buffer.
        let name = unsafe { (&raw const sv.name).cast() };
        // SAFETY: only successful OpenWrite enables stream I/O.
        let phase = unsafe {
            step_gip(&mut g, stream.raw(), comment.as_mut_ptr().cast(), name,
                     (&raw const sv.map.lightstyles).cast())
        };
        match phase {
            // SAFETY: name is the live server's terminated map name.
            Phase::Path => unsafe { path_for(&mut g, &mut path, name) },
            // SAFETY: no file is open on path overflow.
            Phase::Overflow => return unsafe { overflow() },
            // SAFETY: path construction succeeded; this owner is still closed.
            Phase::OpenWrite => g.answer = unsafe { stream.open(path.as_ptr(), true) },
            // SAFETY: the failed open used this terminated local path.
            Phase::CannotWrite => unsafe {
                CON_Printf(PRINT_NORMAL, c"SaveGamestate: Unable to open %s for writing!\n".as_ptr(), path.as_ptr())
            },
            Phase::SaveFailed => {
                // SAFETY: failed open or Finish has left no FILE to close.
                return unsafe { fail(c"SaveGamestate: The level could not be saved properly!".as_ptr()) }
            }
            Phase::Header => {
                // SAFETY: comment is private and the current map has a name.
                unsafe { make_comment(&mut comment) };
                // SAFETY: sample the live host after the formatter returns.
                (g.skill, g.time) = unsafe { (skill.value, sv.time) };
            }
            Phase::SaveEffects => {
                // SAFETY: this writer borrows the open stream and live effects.
                let result = unsafe { SvEffect_Save(stream.raw()) };
                // SAFETY: process this result before any further stream use.
                unsafe { check_effects(&mut stream, result, true) }?;
            }
            // SAFETY: the inventory codec borrows this map and open stream.
            Phase::SavePages => unsafe { INV_SavePages(stream.raw()) },
            Phase::WriteGlobals => {
                // SAFETY: globals are live; no VM references cross the write.
                unsafe { crate::vm_call!(ED_WriteGlobals, Host_TryWriteGlobals, stream.raw()) }?
            }
            // SAFETY: publish the current client base only after writing globals.
            Phase::BeginEdicts => unsafe { host_client = svs.clients },
            Phase::Inspect => {
                // SAFETY: the cursor starts at one and stops at the captured
                // limit. Only the clients traversal dereferences host_client.
                ent = unsafe { EDICT_NUM(g.index).cast() };
                // SAFETY: both cursors are live through this callback-free read.
                unsafe {
                    g.answer = cvt_c((*ent).v.flags) & FL_ARCHIVE_OVERRIDE;
                    g.free = i32::from(clients != 0 && (*host_client).active == 0);
                }
            }
            Phase::WriteEdict => {
                // SAFETY: Inspect selected this edict with no intervening VM
                // calls. The writer borrows the stream and may cancel the save.
                unsafe { crate::vm_call!(ED_Write, Host_TryWriteEdict, stream.raw(), ent) }?;
                // SAFETY: the writer returned without consuming the FILE.
                unsafe { fflush(stream.raw()) };
            }
            // SAFETY: only client steps advance, at most to one past the
            // client array; archive overrides skip this phase too.
            Phase::Advance => unsafe { host_client = host_client.add(1) },
            Phase::Finish => {
                // SAFETY: the output is still open. GIP uses ferror alone,
                // unlike info.dat which also reports close failures.
                g.answer = unsafe { ferror(stream.raw()) };
                stream.close();
            }
            Phase::Done => return Ok(true),
            Phase::Failed => return Ok(false),
            _ => unreachable!(),
        }
    }
}

/// # Safety
/// The host owns this stream and the map used by the just-finished codec.
/// The error target must copy its diagnostic before returning or terminate.
unsafe fn check_effects(
    file: &mut Stream,
    result: crate::sv_effect_h2::FileResult,
    writing: bool,
) -> VmResult<()> {
    let mut text = [0; 128];
    // SAFETY: formatting uses exactly the local 128-byte output or a literal.
    let message = unsafe { crate::sv_effect_h2::effect_file_error(result, writing as i32, &mut text) };
    if message.is_null() {
        return Ok(());
    }
    file.close();
    // SAFETY: message is still live and the stream was closed before abort.
    unsafe { host_error(message) }
}

/// # Safety
/// `start` points into a terminated VM block through this call. The host
/// owns the map arena; an invalid number must cancel or terminate in C.
unsafe fn parse_edict(start: *const c_char, number: i32) -> VmResult<*mut Edict> {
    #[cfg(feature = "vm_callbacks")]
    {
        // EDICT_NUM can reject a saved index before parsing starts.
        let mut ent = ptr::null_mut();
        // SAFETY: the checked parser publishes the arena pointer on success.
        let status = unsafe { Host_TryParseEdict(start, number, &mut ent) };
        crate::vm_callback::status(status)?;
        Ok(ent)
    }
    #[cfg(not(feature = "vm_callbacks"))]
    {
        // SAFETY: direct hosts terminate on invalid indices.
        let ent = unsafe { EDICT_NUM(number).cast::<Edict>() };
        // SAFETY: the VM owns the validated slot; clear free before parsing
        // without holding a Rust reference into the arena during the call.
        unsafe {
            (*ent).free = 0;
            ED_ParseEdict(start, ent);
        }
        Ok(ent)
    }
}

/// # Safety
/// On the simulation thread, supply a terminated level (unused for mode 1)
/// and a null or terminated spot live through server spawn. The host must
/// own each installed map's VM, clients and edict arena. Codecs borrow the
/// FILE; checked callbacks catch aborts below Rust, direct failures terminate.
pub(crate) unsafe fn load_level(
    level: *const c_char,
    spot: *const c_char,
    mode: i32,
) -> VmResult<bool> {
    // SAFETY: zero is Phase::Save and valid for the remaining numeric fields.
    let mut g: Gip = unsafe { core::mem::zeroed() };
    g.phase = Phase::Load;
    g.mode = mode;
    g.client = LISTEN;
    // SAFETY: only the host thread accesses the current server here.
    g.answer = unsafe { sv.active };
    let mut stream = Stream::closed();
    let mut path = [0; PATH_MAX];
    // Neither the style reader nor the VM parser reads past the terminator
    // written by the input codec. Avoid clearing a 32 KiB block on entry.
    let mut storage = core::mem::MaybeUninit::<[c_char; BLOCK]>::uninit();
    let block = storage.as_mut_ptr().cast::<c_char>();
    let mut start = ptr::null();
    let mut ent: *mut Edict = ptr::null_mut();
    loop {
        // SAFETY: this read cursor owns BLOCK bytes, never requests a write
        // header, and uses the stream only between successful open and close.
        let phase = unsafe { step_gip(&mut g, stream.raw(), block, ptr::null(), ptr::null()) };
        match phase {
            Phase::Inactive => {
                // SAFETY: fixed host diagnostic with no conversions.
                unsafe { CON_Printf(PRINT_NORMAL, c"LoadGamestate: server not active\n".as_ptr()) }
            }
            // SAFETY: level is a live input except for the fixed clients path.
            Phase::Path => unsafe { path_for(&mut g, &mut path, level) },
            // SAFETY: no file is open on path overflow.
            Phase::Overflow => return unsafe { overflow() },
            // SAFETY: the path was successfully terminated for %s.
            Phase::ShowPath => unsafe {
                CON_Printf(PRINT_NORMAL, c"Loading game from %s...\n".as_ptr(), path.as_ptr())
            },
            // SAFETY: path is complete and this owner is still closed.
            Phase::OpenRead => g.answer = unsafe { stream.open(path.as_ptr(), false) },
            Phase::Missing => {
                // SAFETY: failed open; the literal survives error recording.
                return unsafe { fail(c"LoadGamestate: ERROR: couldn't open savefile".as_ptr()) }
            }
            Phase::BadVersion => {
                stream.close();
                let mut text = [0; 96];
                // SAFETY: bounded local output and two int arguments for %i.
                unsafe {
                    q_snprintf(text.as_mut_ptr(), text.len(),
                               c"Savegame is version %i, not %i".as_ptr(), g.version, VERSION);
                }
                // SAFETY: error recording consumes the local message immediately.
                return unsafe { fail(text.as_ptr()) };
            }
            Phase::Truncated | Phase::BlockOverflow | Phase::BadBrace => {
                stream.close();
                let text = match g.phase {
                    Phase::Truncated => c"LoadGamestate: ERROR: truncated savefile",
                    Phase::BlockOverflow => c"LoadGamestate: Loadgame buffer overflow",
                    _ => c"LoadGamestate: First token isn't a brace",
                };
                // SAFETY: the selected literal outlives error recording.
                return unsafe { fail(text.as_ptr()) };
            }
            Phase::Spawn => {
                // SAFETY: literal cvar name and scalar value; no server borrow.
                unsafe { Cvar_SetValue(c"skill".as_ptr(), g.skill) };
                #[cfg(feature = "sv_main_spawn")]
                // SAFETY: map belongs to this stack cursor; spot survives spawn.
                // A nested load has separate storage and can cancel this one.
                unsafe { crate::sv_main_spawn::spawn_server(g.map.as_ptr(), spot) }?;
                #[cfg(not(feature = "sv_main_spawn"))]
                // SAFETY: direct host uses the same stable strings and returns
                // normally or terminates the process on fatal errors.
                unsafe { SV_SpawnServer(g.map.as_ptr(), spot) };
                // SAFETY: reacquire the server after spawn, not before.
                g.answer = unsafe { sv.active };
            }
            Phase::SpawnFailed => {
                stream.close();
                // SAFETY: literal diagnostic with no conversions.
                unsafe { CON_Printf(PRINT_NORMAL, c"Couldn't load map\n".as_ptr()) };
                #[cfg(not(feature = "h2ded_target"))]
                // SAFETY: checked listen callback, no stream or map borrows.
                unsafe { crate::vm_callback::invoke(SCR_EndLoadingPlaque) }?;
            }
            Phase::LoadEffects => {
                // SAFETY: the installed map owns effect state. The style
                // reader has exclusive access to the full 32768-byte scratch.
                let styles = unsafe { SvEffect_LoadLightstyles(stream.raw(), block) };
                // SAFETY: stop before reading effects if the style reader failed.
                unsafe { check_effects(&mut stream, styles, false) }?;
                // SAFETY: the borrowed input is now at the effects header.
                let effects = unsafe { SvEffect_Load(stream.raw()) };
                // SAFETY: report errors before the next stream operation.
                unsafe { check_effects(&mut stream, effects, false) }?;
            }
            Phase::LoadPages => {
                // SAFETY: the inventory reader borrows the open input and map.
                let error = unsafe { SV_TryLoadInventory(stream.raw()) };
                if !error.is_null() {
                    stream.close();
                    // SAFETY: the inventory diagnostic survives file close.
                    return unsafe { fail(error) };
                }
            }
            Phase::Token => {
                // SAFETY: the completed block has a NUL. COM_Parse publishes
                // a terminated token and a cursor within this invocation's block.
                start = unsafe { COM_Parse(block) };
                // SAFETY: consume the token immediately before any other parse.
                let token = unsafe { CStr::from_ptr((&raw const com_token).cast()) };
                g.answer = archive::token(token.to_bytes());
            }
            Phase::Globals => {
                // SAFETY: Token identified an opening brace; the local block
                // is stable until the parser returns or cancels.
                unsafe { crate::vm_call!(ED_ParseGlobals, Host_TryParseGlobals, start) }?;
                // SAFETY: register the installed map's persistent spot, not
                // the temporary cursor, then reacquire its VM destination.
                let spot = unsafe { PR_SetEngineString((&raw const sv.map.startspot).cast()) };
                // SAFETY: the successful globals parse installed startspot.
                unsafe { *sv_globals.startspot = spot };
            }
            Phase::ParseEdict => {
                // SAFETY: the terminated block is still private to this cursor.
                ent = unsafe { parse_edict(start, g.number) }?;
                // SAFETY: success returned the current arena's validated slot.
                (g.free, g.limit) = unsafe { ((*ent).free, sv.map.num_edicts) };
            }
            // SAFETY: immediately follows a successful parse, even for free edicts.
            Phase::Restored => unsafe { (*ent).v.stats_restored = 1.0 },
            Phase::Extend => {
                // SAFETY: diagnostic receives the two int indices before the
                // validated slot is published in the map's high-water mark.
                unsafe {
                    CON_Printf(
                        PRINT_DEVEL,
                        c"LoadGamestate: entnum %d >= sv.num_edicts (%d)\n".as_ptr(),
                        g.number, sv.map.num_edicts,
                    );
                    sv.map.num_edicts = g.number + 1;
                }
            }
            Phase::Link => {
                #[cfg(feature = "world_link")]
                // SAFETY: link the parsed non-free slot without trigger touches;
                // no arena reference survives this call or cancellation.
                unsafe { crate::world_link::link_edict(ent.cast(), 0) }?;
                #[cfg(not(feature = "world_link"))]
                // SAFETY: the direct fixture links the same validated slot.
                unsafe { SV_LinkEdict(ent, 0) };
                // SAFETY: linking without touches preserves the arena slot.
                (g.model, g.value) = unsafe { ((*ent).v.model, (*ent).v.modelindex) };
            }
            Phase::Model => {
                #[cfg(feature = "vm_callbacks")]
                let name = {
                    let mut name = ptr::null();
                    // SAFETY: the checked VM publishes a string only on success.
                    let status = unsafe { Host_TryGetString(g.model, &mut name) };
                    crate::vm_callback::status(status)?;
                    name
                };
                #[cfg(not(feature = "vm_callbacks"))]
                // SAFETY: direct VM string lookup terminates on an invalid handle.
                let name = unsafe { PR_GetString(g.model) };
                // SAFETY: consume this VM string before another VM operation.
                g.answer = unsafe { SV_ModelIndex(name) };
            }
            // SAFETY: model lookup does not replace the linked arena slot.
            Phase::Correct => unsafe { (*ent).v.modelindex = g.answer as f32 },
            Phase::Close => { stream.close(); }
            #[cfg(not(feature = "h2ded_target"))]
            // SAFETY: the listen host owns the parser counter.
            Phase::ResetDropped => unsafe { ED_ResetDroppedFields() },
            #[cfg(not(feature = "h2ded_target"))]
            // SAFETY: read after parsing and closing this load's stream.
            Phase::Dropped => g.answer = unsafe { ED_DroppedFields() },
            #[cfg(not(feature = "h2ded_target"))]
            Phase::Warn => {
                let suffix = if g.answer == 1 { c"" } else { c"s" };
                // SAFETY: the count and static suffix match %d and %s.
                unsafe {
                    CON_Printf(PRINT_NORMAL, c"WARNING: %d saved field%s could not be restored.\nThis save was written by different gamecode; some entity state is lost.\n".as_ptr(), g.answer, suffix.as_ptr());
                }
            }
            Phase::Clock => {
                // SAFETY: publish the clock to the restored map before re-entry.
                unsafe {
                    sv.time = g.time;
                    if mode == 0 {
                        sv.paused = 1;
                    }
                }
            }
            // SAFETY: the restored VM owns the serverflags destination.
            Phase::ServerFlags => unsafe { *sv_globals.serverflags = svs.serverflags as f32 },
            // SAFETY: the stream is closed and no arena or VM borrows survive
            // the nested clients.gip load, client callbacks and resave.
            Phase::Reenter => unsafe { reenter(mode, old_svtime, LISTEN) }?,
            Phase::Corrected => {
                // SAFETY: fixed diagnostic with no conversions.
                unsafe { CON_Printf(PRINT_DEVEL, c"*** Auto-corrected model indexes!\n".as_ptr()) }
            }
            Phase::Done => return Ok(true),
            Phase::Failed => return Ok(false),
            _ => unreachable!(),
        }
    }
}

// The standalone save fixture also drives each GIP mode independently.
#[cfg(all(not(feature = "engine_storage"), feature = "vm_callbacks"))]
/// # Safety
/// The fixture must satisfy `save_level` or `load_level` for the selected
/// mode, with an independent writable result slot through all callbacks.
#[no_mangle]
pub unsafe extern "C" fn Host_TryGip(
    level: *const c_char,
    spot: *const c_char,
    mode: i32,
    writing: i32,
    result: *mut i32,
) -> i32 {
    let run = if writing != 0 {
        // SAFETY: the fixture selected a whole-map or clients writer.
        unsafe { save_level(mode) }
    } else {
        // SAFETY: level and spot satisfy the selected restore mode.
        unsafe { load_level(level, spot, mode) }
    };
    match run {
        Ok(ok) => {
            // SAFETY: publish only on normal completion, never cancellation.
            unsafe { *result = if ok { 0 } else { -1 } };
            0
        }
        Err(_) => 1,
    }
}
