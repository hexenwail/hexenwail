// SPDX-License-Identifier: GPL-2.0-or-later
// Client background music from engine/h2shared/bgmusic.c and midi_drv.h.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2010-2018 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::super::{
    atoi,
    dma_client::{
        bgmtype, bgmvolume, paintedtime, s_rawend, s_rawsamples, shm, PRINT_DEVEL, PRINT_DIAG_SND,
    },
};
use super::*;
use crate::{cvar::CvarC, quakefs::FSHandleC};
use core::{ffi::c_void, mem::MaybeUninit, ptr};

type Text = *const c_char;
use super::midi::*;

// snd_codec.h. Only the type at the head of snd_codec_t is read here.
#[repr(C)]
struct Codec {
    kind: u32,
}

#[repr(C)]
struct Info {
    rate: i32,
    bits: i32,
    width: i32,
    channels: i32,
    samples: i32,
    blocksize: i32,
    size: i32,
    dataofs: i32,
}

#[repr(C)]
pub struct Stream {
    fh: FSHandleC,
    pak: i32,
    name: [c_char; 64],
    info: Info,
    status: i32,
    codec: *const Codec,
    looping: i32,
    private: *mut c_void,
}

extern "C" {
    static mut developer: CvarC;
    fn Cvar_RegisterVariable(var: *mut CvarC);
    fn Cmd_AddCommand(name: Text, command: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> i32;
    fn Cmd_Argv(index: i32) -> Text;
    fn COM_CheckParm(name: Text) -> i32;
    fn COM_FileGetExtension(name: Text) -> Text;
    fn CON_Printf(flags: u32, format: Text, ...);
    fn q_snprintf(buffer: *mut c_char, size: usize, format: Text, ...) -> i32;
    fn q_strlcpy(dst: *mut c_char, src: Text, size: usize) -> usize;

    fn hw_bgm_disconnected() -> i32;
    fn hw_bgm_world_path(id: *mut u32) -> i32;
    fn FS_GetPortalsPathID() -> u32;
    fn FS_QuakeMode() -> i32;
    fn FS_ListSearchSubdirs(dir: Text, subdirs: *mut [c_char; 64], max: i32) -> i32;
    fn FS_FileExists(name: Text, id: *mut u32) -> i32;
    fn CDAudio_Play(track: u8, looping: i32) -> i32;
    fn CDAudio_Stop();
    fn S_CodecIsAvailable(kind: u32) -> i32;
    fn S_CodecOpenStreamType(name: Text, kind: u32, looping: i32) -> *mut Stream;
    fn S_CodecCloseStream(stream: *mut Stream);
    fn S_CodecJumpToOrder(stream: *mut Stream, order: i32) -> i32;
    fn S_CodecReadStream(stream: *mut Stream, bytes: i32, buffer: *mut c_void) -> i32;
    fn S_CodecRewindStream(stream: *mut Stream) -> i32;
}

#[no_mangle]
pub static mut bgmloop: i32 = 0;
#[no_mangle]
pub static mut bgm_extmusic: CvarC = CvarC::new(c"bgm_extmusic", c"1", 1); // CVAR_ARCHIVE
#[no_mangle]
pub static mut bgmstream: *mut Stream = ptr::null_mut();
#[no_mangle]
pub static mut bgm_remap_names: [[c_char; 32]; 256] = [[0; 32]; 256];

static mut REGISTERED: i32 = 0;
static mut NO_EXTMUSIC: bool = false;
static mut STARTUP: i32 = PENDING;
static mut QUIET: bool = false;

// A map can name two sources. While trying them, send individual misses to
// developer output. Preserve the original bounded, preformatted warning.
macro_rules! warn {
    ($fmt:expr $(, $arg:expr)* $(,)?) => {{
        let mut msg = [0; 64 + 128];
        q_snprintf(msg.as_mut_ptr(), msg.len(), $fmt.as_ptr() $(, $arg)*);
        CON_Printf(if QUIET { PRINT_DEVEL } else { 0 }, c"%s".as_ptr(), msg.as_ptr());
    }};
}

mod client_policy {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn external(disabled: bool, value: f32) -> i32 {
        (!disabled && value != 0.0) as i32
    }

    pub(super) fn label(mode: i32, external: i32) -> &'static CStr {
        match mode {
            CD => c"CD ONLY",
            MUSIC_PACK => c"MUSIC PACK",
            _ if external != 0 => c"ALL CODECS",
            _ => c"MIDI ONLY",
        }
    }

    // At most four letters and a separator per entry, plus a trailing NUL.
    pub(super) fn formats<'a>(out: &'a mut [u8; HANDLER_COUNT * 6 + 1],
        handlers: &[Handler; HANDLER_COUNT], suffix: impl Fn(usize) -> &'static [u8]) -> &'a CStr {
        let mut used = 0;
        for (index, h) in handlers.iter().enumerate() {
            if h.codec == DRIVER || h.available != 1 {
                continue;
            }
            if used != 0 {
                out[used..used + 2].copy_from_slice(b", ");
                used += 2;
            }
            for (i, &b) in suffix(index).iter().enumerate() {
                out[used] = if i == 0 || !matches!(h.codec, VORBIS | OPUS) {
                    b.to_ascii_uppercase()
                } else {
                    b
                };
                used += 1;
            }
        }
        if used == 0 {
            c"none"
        } else {
            out[used] = 0;
            CStr::from_bytes_with_nul(&out[..=used]).unwrap()
        }
    }
}

/// # Safety
/// The client must serialize access to startup flags and music cvars.
unsafe fn external() -> i32 {
    // SAFETY: snapshot the two client-owned scalars; no borrow escapes.
    let (disabled, value) = unsafe { (NO_EXTMUSIC, bgm_extmusic.value) };
    client_policy::external(disabled, value)
}

/// # Safety
/// Run during client command dispatch with stable, terminated arguments.
unsafe extern "C" fn play_command() {
    // SAFETY: the command dispatcher owns playback and the argument list.
    unsafe { QUIET = false };
    if unsafe { Cmd_Argc() } == 2 {
        // SAFETY: argument one exists and is live through this play request.
        unsafe { BGM_Play(Cmd_Argv(1)) };
    } else {
        // SAFETY: literal format has no conversions.
        unsafe { CON_Printf(0, c"music <musicfile>\n".as_ptr()) };
    }
}

/// # Safety
/// Run on the client thread with live command arguments and sole control
/// of playback. A non-null stream must be open and writable.
#[no_mangle]
pub unsafe extern "C" fn BGM_Loop_f() {
    // SAFETY: the dispatcher's argument list is stable for this command.
    if unsafe { Cmd_Argc() } == 2 {
        // SAFETY: argv[1] exists; the client owns the loop flag and stream.
        let looping = unsafe { hw_bgm_loop(bgmloop, Cmd_Argv(1)) };
        let stream = unsafe {
            bgmloop = looping;
            bgmstream
        };
        if !stream.is_null() {
            // SAFETY: no callback intervenes between the snapshot and write.
            unsafe { (*stream).looping = looping };
        }
    }
    // SAFETY: read only client-owned diagnostics and playback flags.
    let (level, looping) = unsafe { (developer.value, bgmloop) };
    if level >= 2.0 {
        let msg = if looping != 0 {
            c"Music will be looped\n"
        } else {
            c"Music will not be looped\n"
        };
        // SAFETY: both literal messages have no conversions.
        unsafe { CON_Printf(0, msg.as_ptr()) };
    }
}

/// # Safety
/// Run during command dispatch with stable arguments and exclusive control
/// of any open codec stream.
unsafe extern "C" fn jump_command() {
    // SAFETY: dispatch supplies a live argument list.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: literal format has no conversions.
        unsafe { CON_Printf(0, c"music_jump <ordernum>\n".as_ptr()) };
    } else if !unsafe { bgmstream }.is_null() {
        // SAFETY: the stream is open and argv[1] is a live C string.
        unsafe { S_CodecJumpToOrder(bgmstream, atoi(Cmd_Argv(1))) };
    }
}

/// # Safety
/// Dispatch with stable arguments separate from the client-owned remap
/// table. Each table row must contain a NUL terminator.
unsafe extern "C" fn remap_command() {
    // SAFETY: dispatch supplies a live argument list.
    let argc = unsafe { Cmd_Argc() };
    if argc < 2 {
        // SAFETY: these literal formats require no arguments.
        unsafe {
            CON_Printf(0, c"usage: bgm_remap <track> <name|->\n".as_ptr());
            CON_Printf(0, c"       bgm_remap reset    (clears all remaps)\n".as_ptr());
            CON_Printf(0, c"       bgm_remap list     (show active remaps)\n".as_ptr());
        }
        return;
    }
    // SAFETY: argc guarantees a terminated first argument.
    let arg = unsafe { Cmd_Argv(1) };
    if argc == 2 {
        // SAFETY: the string is live until command dispatch returns.
        let command = unsafe { bytes(arg) };
        if command.eq_ignore_ascii_case(b"reset") {
            // SAFETY: the client exclusively owns the entire byte array.
            unsafe { (&raw mut bgm_remap_names).write_bytes(0, 1) };
            // SAFETY: literal format has no conversions.
            unsafe { CON_Printf(0, c"bgm_remap: cleared\n".as_ptr()) };
        } else if command.eq_ignore_ascii_case(b"list") {
            let mut any = false;
            for i in 0..=u8::MAX {
                // SAFETY: every u8 indexes a complete, terminated row.
                let name = unsafe { (&raw const bgm_remap_names[i as usize]).cast::<c_char>() };
                if unsafe { *name } != 0 {
                    // SAFETY: %d receives a promoted track and %s a live row.
                    unsafe { CON_Printf(0, c"  %3d -> %s\n".as_ptr(), i as i32, name) };
                    any = true;
                }
            }
            if !any {
                // SAFETY: literal format has no conversions.
                unsafe { CON_Printf(0, c"(no remaps)\n".as_ptr()) };
            }
        } else {
            // SAFETY: the original argument is still live for %s.
            unsafe { CON_Printf(0, c"bgm_remap: unknown subcommand '%s'\n".as_ptr(), arg) };
        }
        return;
    }
    // SAFETY: the track argument is terminated.
    let track = unsafe { atoi(arg) };
    if !(0..=u8::MAX as i32).contains(&track) {
        // SAFETY: the limit is promoted to int for %d.
        unsafe { CON_Printf(0, c"bgm_remap: track must be 0-%d\n".as_ptr(), u8::MAX as i32) };
        return;
    }
    // SAFETY: the checked track indexes a writable row; argc is at least 3.
    let name = unsafe { (&raw mut bgm_remap_names[track as usize]).cast::<c_char>() };
    if unsafe { bytes(Cmd_Argv(2)) } == b"-" {
        // SAFETY: the row has room for the NUL; track is a C int.
        unsafe { *name = 0 };
        unsafe { CON_Printf(0, c"bgm_remap: %d cleared\n".as_ptr(), track) };
    } else {
        // SAFETY: the disjoint source is terminated; strlcpy terminates the
        // 32-byte destination before %s reads it.
        unsafe { q_strlcpy(name, Cmd_Argv(2), 32) };
        unsafe { CON_Printf(0, c"bgm_remap: %d -> %s\n".as_ptr(), track, name) };
    }
}

// Order breaks ties between files at the same search-path priority. Try
// native MIDI before the streaming codec even for an explicit .mid name.
const MOD: u32 = 1 << 1;
const FLAC: u32 = 1 << 2;
const WAV: u32 = 1 << 3;
const OPUS: u32 = 1 << 6;
const UMX: u32 = 1 << 7;
const FFMPEG: u32 = 1 << 8;
const HANDLER_COUNT: usize = 16;
const fn handler(codec: u32, ext: &'static CStr) -> Handler {
    Handler {
        codec,
        available: -1,
        ext: ext.as_ptr(),
    }
}
static mut HANDLERS: [Handler; HANDLER_COUNT] = [
    handler(VORBIS, c"ogg"),
    handler(OPUS, c"opus"),
    handler(MP3, c"mp3"),
    handler(FLAC, c"flac"),
    handler(WAV, c"wav"),
    handler(MOD, c"it"),
    handler(MOD, c"s3m"),
    handler(MOD, c"xm"),
    handler(MOD, c"mod"),
    handler(UMX, c"umx"),
    handler(FFMPEG, c"m4a"),
    handler(FFMPEG, c"aac"),
    handler(FFMPEG, c"ac3"),
    handler(FFMPEG, c"wma"),
    handler(DRIVER, c"mid"),
    handler(MID, c"mid"),
];

/// # Safety
/// Called by the client after driver registration and handler discovery.
unsafe fn report_formats() {
    // SAFETY: initialization owns the driver list, codec registry and DMA.
    let missing = unsafe { DRIVERS.is_null() && S_CodecIsAvailable(MID) != 1 && !shm.is_null() };
    if missing {
        // SAFETY: the command line is live and the switch is static.
        let msg = if unsafe { COM_CheckParm(c"-nomidi".as_ptr()) } != 0 {
            c"MIDI: disabled (-nomidi)\n"
        } else {
            c"MIDI: no driver or codec available\n"
        };
        // SAFETY: neither diagnostic has format conversions.
        unsafe { CON_Printf(PRINT_DIAG_SND, msg.as_ptr()) };
    }
    let mut formats = [0u8; HANDLER_COUNT * 6 + 1];
    // SAFETY: discovery is complete; no callback runs while the table is
    // borrowed and all suffixes are immutable C literals from handler().
    let handlers = unsafe { &*(&raw const HANDLERS) };
    let list = client_policy::formats(&mut formats, handlers, |i| unsafe { bytes(handlers[i].ext) });
    // SAFETY: the formatted list remains NUL-terminated through printing.
    unsafe { CON_Printf(PRINT_DIAG_SND, c"Music formats: %s\n".as_ptr(), list.as_ptr()) };
    // SAFETY: only client initialization sets this flag.
    if unsafe { NO_EXTMUSIC } {
        // SAFETY: literal format has no conversions.
        unsafe { CON_Printf(PRINT_DIAG_SND, c"External music: disabled (-noextmusic)\n".as_ptr()) };
    }
}

/// # Safety
/// Initialize once on the client thread with no live playback. The command,
/// cvar and codec registries must be ready and any MIDI drivers registered.
#[no_mangle]
pub unsafe extern "C" fn BGM_Init() -> i32 {
    // SAFETY: the client owns the empty handle and permanent cvar storage.
    unsafe { reset_midi() };
    unsafe { Cvar_RegisterVariable(&raw mut bgm_extmusic) };
    // SAFETY: names and C callbacks are static. The client dispatcher
    // invokes these only on its thread with a live argument list.
    unsafe {
        Cmd_AddCommand(c"music".as_ptr(), Some(play_command));
        Cmd_AddCommand(c"music_pause".as_ptr(), Some(BGM_Pause));
        Cmd_AddCommand(c"music_resume".as_ptr(), Some(BGM_Resume));
        Cmd_AddCommand(c"music_loop".as_ptr(), Some(BGM_Loop_f));
        Cmd_AddCommand(c"music_stop".as_ptr(), Some(BGM_Stop));
        Cmd_AddCommand(c"music_jump".as_ptr(), Some(jump_command));
        Cmd_AddCommand(c"bgm_remap".as_ptr(), Some(remap_command));
    }
    // SAFETY: the startup command line and music flags belong to this thread.
    if unsafe { COM_CheckParm(c"-noextmusic".as_ptr()) } != 0 {
        unsafe { NO_EXTMUSIC = true };
    }
    // SAFETY: discovery has exclusive access to the registry counters.
    unsafe {
        bgmloop = 1;
        REGISTERED = 0;
    }
    for i in 0..HANDLER_COUNT {
        // SAFETY: the loop stays in bounds. Copy the kind before calling out.
        let codec = unsafe { HANDLERS[i].codec };
        let available = if codec == DRIVER {
            // SAFETY: the driver list is stable during discovery.
            if unsafe { DRIVERS.is_null() } {
                -1
            } else {
                1
            }
        } else {
            // SAFETY: the codec registry is live and accepts this type ID.
            unsafe { S_CodecIsAvailable(codec) }
        };
        // SAFETY: initialization exclusively updates the table and count.
        unsafe { HANDLERS[i].available = available };
        if available != -1 {
            unsafe { REGISTERED += 1 };
        }
    }
    // SAFETY: discovery is complete and the registries remain live.
    unsafe { report_formats() };
    1
}

/// # Safety
/// Shut down on the owning thread before releasing any driver or codec.
#[no_mangle]
pub unsafe extern "C" fn BGM_Shutdown() {
    // SAFETY: registered drivers are still available to close their handles.
    unsafe { BGM_Stop() };
    // SAFETY: no playback or callbacks remain when detaching the registry.
    unsafe {
        REGISTERED = 0;
        DRIVERS = ptr::null_mut();
    }
}

/// # Safety
/// The client must own idle playback and the live VFS and registries. For
/// named/direct playback `name` must be a stable C string; otherwise null.
unsafe fn search(kind: i32, name: Text, track: i32, looping: i32) -> i32 {
    // The search cursor starts with no probes, best match or retry pending.
    let mut s = Search {
        kind,
        track,
        name,
        // SAFETY: the client owns the startup flags and music cvars.
        external: unsafe { external() },
        // SAFETY: the cursor contains only integers, bytes and nullable
        // pointers. Zero is the initial state specified by snd_music.h.
        ..unsafe { core::mem::zeroed() }
    };
    if !name.is_null() {
        // SAFETY: the VFS returns a terminated extension (possibly empty)
        // for the caller's stable path, valid during this search.
        s.extension = unsafe { COM_FileGetExtension(name) };
        if unsafe { *s.extension } != 0 {
            s.kind = DIRECT;
        }
    }
    if matches!(s.kind, RIP | PACK) {
        let mut path_id = 0;
        // SAFETY: the client world and VFS are live; the out pointer is
        // exclusive for the query and not retained.
        unsafe { hw_bgm_world_path(&mut path_id) };
        let (portals, disconnected) = unsafe { (FS_GetPortalsPathID(), hw_bgm_disconnected()) };
        s.portal = hw_bgm_portal(portals, disconnected, path_id);
    }
    if matches!(s.kind, NAMED | RIP) {
        // SAFETY: subdirs has exactly the advertised number of 64-byte
        // rows. The VFS fills at most that many and retains no pointer.
        s.ndirs = unsafe {
            FS_ListSearchSubdirs(
                c"music".as_ptr(),
                s.subdirs.as_mut_ptr().cast(),
                s.subdirs.len() as i32,
            )
        };
    }

    let mut id = 0;
    let action = loop {
        // SAFETY: the initialized cursor is resumed unchanged between steps.
        // Handler suffixes are static, and name/extension outlive the loop.
        let action = unsafe {
            hw_bgm_search(&mut s, (&raw const HANDLERS).cast(), HANDLER_COUNT as i32, id)
        };
        let path = s.path.as_ptr().cast::<c_char>();
        if action == PROBE {
            // SAFETY: each probe yields a terminated local path. The VFS
            // accepts a null ID or a writable, non-retained u32 slot.
            if s.kind == QUAKE {
                id = unsafe { FS_FileExists(path, ptr::null_mut()) } as u32;
            } else if unsafe { FS_FileExists(path, &mut id) } == 0 {
                id = 0;
            }
            continue;
        }
        if action != OPEN {
            break action;
        }
        if s.kind == RIP {
            // SAFETY: OPEN yields a terminated path for %s.
            unsafe { CON_Printf(PRINT_DEVEL, c"BGM: opening %s\n".as_ptr(), path) };
        }
        if s.codec == DRIVER {
            // SAFETY: no previous open succeeded and the path is still live.
            if !unsafe { open_midi(path) } {
                continue;
            }
        } else {
            // SAFETY: the selected codec borrows the path only for open.
            let stream = unsafe { S_CodecOpenStreamType(path, s.codec, looping) };
            // SAFETY: the client owns the empty slot and takes the new stream.
            unsafe { bgmstream = stream };
            if stream.is_null() {
                // SAFETY: the path is still valid for %s. warn! bounds its
                // stack message and reads the client-owned quiet flag.
                match s.kind {
                    PACK | MENU => unsafe {
                        CON_Printf(PRINT_DEVEL, c"BGM: couldn't decode %s\n".as_ptr(), path)
                    },
                    QUAKE | RIP => unsafe { warn!(c"BGM: couldn't decode %s\n", path) },
                    _ => (),
                }
                continue;
            }
        }
        // SAFETY: both %s conversions borrow the current terminated path.
        if s.kind == QUAKE {
            unsafe { CON_Printf(PRINT_DEVEL, c"BGM: playing Quake's %s\n".as_ptr(), path) };
        } else if s.kind != DIRECT {
            unsafe { CON_Printf(PRINT_DEVEL, c"BGM: playing %s\n".as_ptr(), path) };
        }
        return 1;
    };
    if action == UNHANDLED {
        // SAFETY: only a named file can have an unhandled extension.
        unsafe { warn!(c"Unhandled extension for %s\n", name) };
    } else if matches!(s.kind, DIRECT | NAMED) {
        let file = if s.best != 0 { s.path.as_ptr().cast() } else { name };
        // SAFETY: either the winning path or original name is live for %s.
        unsafe { warn!(c"Couldn't handle music file %s\n", file) };
    } else if s.kind == QUAKE {
        // SAFETY: both track conversions receive C ints.
        unsafe {
            warn!(c"BGM: no Quake music file for track %d (music/track%02d.* in the Quake mode's folder or Quake's id1)\n", track, track);
        }
    } else if s.kind == RIP && s.best == 0 {
        // SAFETY: both track conversions receive C ints.
        unsafe {
            warn!(c"BGM: no music file for track %d (looked in music/ for track%02d.{ogg,mp3,flac,wav,...})\n", track, track);
        }
    }
    0
}

/// # Safety
/// The client must control playback. A non-null filename must stay readable
/// and terminated across stopping the previous track and searching the VFS.
unsafe fn play_file(filename: Text, kind: i32) -> i32 {
    // SAFETY: registration changes only on this client thread.
    if kind == NAMED && unsafe { REGISTERED } == 0 {
        return 0;
    }
    // SAFETY: the client owns the old stream. Recheck after close callbacks.
    unsafe { BGM_Stop() };
    if unsafe { REGISTERED } == 0 {
        return 0;
    }
    // SAFETY: a non-null filename has a readable first byte.
    if filename.is_null() || unsafe { *filename } == 0 {
        // SAFETY: literal format has no conversions.
        unsafe { CON_Printf(PRINT_DEVEL, c"null music file name\n".as_ptr()) };
        return 0;
    }
    // SAFETY: playback is idle and the caller's path outlives the search.
    unsafe { search(kind, filename, 0, bgmloop) }
}

/// # Safety
/// Call on the owning client thread with the VFS and registries live.
/// A non-null filename must be a stable C string independent of playback.
#[no_mangle]
pub unsafe extern "C" fn BGM_Play(filename: Text) -> i32 {
    // SAFETY: forward the client and path guarantees to direct selection.
    unsafe { play_file(filename, DIRECT) }
}

/// # Safety
/// As for BGM_Play, including validity through stop and open callbacks.
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMIDIorMusic(filename: Text) -> i32 {
    // SAFETY: forward the client and path guarantees to named selection.
    unsafe { play_file(filename, NAMED) }
}

/// # Safety
/// The client must own the startup state and initialized music cvars.
unsafe fn startup(update: i32) -> bool {
    // SAFETY: the cvar string is terminated or null; the mode parser does
    // not retain it. Snapshot inputs before borrowing the startup state.
    let mode = unsafe { hw_bgm_mode(bgmtype.string) };
    let (enabled, volume) = unsafe { (external(), bgmvolume.value) };
    // SAFETY: exclusive state borrow ends before any playback calls.
    let state = unsafe { &mut *(&raw mut STARTUP) };
    hw_bgm_startup(state, mode, enabled, volume, update) != 0
}

/// # Safety
/// Call during client startup with music initialized and playback idle.
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayStartupMusic() {
    // SAFETY: startup owns the state, and the menu search needs no name.
    if unsafe { startup(0) } && unsafe { search(MENU, ptr::null(), 0, 1) } != 0 {
        // SAFETY: publish playback flags only after the successful open.
        unsafe {
            bgmloop = 1;
            STARTUP = PLAYING;
        }
    }
}

/// # Safety
/// The client must exclusively control playback, disc and VFS services.
/// The selected remap row must be terminated and stable during selection.
unsafe fn play_track(track: u8, looping: i32, mut disc: bool, pack: bool) -> i32 {
    // SAFETY: every u8 indexes a permanent remap row.
    let remap = unsafe { (&raw const bgm_remap_names[track as usize]).cast::<c_char>() };
    // SAFETY: the old playback belongs to this client.
    unsafe { BGM_Stop() };
    // SAFETY: both format arguments are promoted C ints.
    unsafe {
        CON_Printf(PRINT_DEVEL, c"BGM: PlayCDtrack %d (loop=%d)\n".as_ptr(), track as i32, looping);
    }
    // SAFETY: the client owns the loop flag and current world. The path
    // query borrows the local ID only for the duration of the call.
    unsafe { bgmloop = looping };
    let mut id = 0;
    let have_world = unsafe { hw_bgm_world_path(&mut id) } != 0;
    let quake = have_world && id == 0 && unsafe { FS_QuakeMode() } != 0;
    loop {
        // SAFETY: sample the live row and registration flags anew after
        // any failed disc attempt, without retaining references across it.
        let (remapped, registered, enabled) = unsafe { (*remap, REGISTERED, external()) };
        match hw_bgm_track(quake as i32, remapped as i32, disc as i32, registered, enabled, pack as i32) {
            REMAP => {
                // SAFETY: track is promoted to int and the row is terminated.
                unsafe {
                    CON_Printf(PRINT_DEVEL, c"BGM: remap track %d -> %s\n".as_ptr(), track as i32, remap);
                }
                // SAFETY: the client owns disc playback; stopping it does not
                // invalidate the remap row used for the subsequent search.
                unsafe { CDAudio_Stop() };
                return unsafe { BGM_PlayMIDIorMusic(remap) };
            }
            DISC => {
                // SAFETY: disc playback is serialized on the client thread.
                if unsafe { CDAudio_Play(track, looping) } == 0 {
                    return 1;
                }
                if !quake {
                    // SAFETY: literal format has no conversions.
                    unsafe {
                        CON_Printf(PRINT_DEVEL, c"BGM: CD audio failed, trying file fallback\n".as_ptr());
                    }
                }
                disc = false;
            }
            NO_HANDLERS => {
                // SAFETY: no conversions; the client owns the warning flag.
                unsafe { warn!(c"BGM: no music handlers registered\n") };
                return 0;
            }
            DISABLED => {
                // SAFETY: promote live client settings to double and int
                // respectively for the two variadic conversions.
                unsafe {
                    warn!(
                        c"BGM: external music disabled (bgm_extmusic=%g, no_extmusic=%d)\n",
                        bgm_extmusic.value as f64, NO_EXTMUSIC as i32
                    );
                }
                return 0;
            }
            SKIP => return 0,
            // SAFETY: idle client, registered handlers, numbered search.
            kind => return unsafe { search(kind, ptr::null(), track as i32, looping) },
        }
    }
}

/// # Safety
/// Call on the owning client thread with live music and disc services and
/// a terminated, stable remap table.
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayCDtrack(track: u8, looping: i32) -> i32 {
    // SAFETY: forward the client's playback and remap guarantees.
    unsafe { play_track(track, looping, true, false) }
}

/// # Safety
/// The client must own playback, cvars, remaps, VFS and disc services.
/// Non-null `midi_name` and remap rows must remain terminated and live
/// across stop, lookup and playback callbacks.
#[no_mangle]
pub unsafe extern "C" fn BGM_PlayMapMusic(midi_name: Text, cdtrack: u8, looping: i32) {
    // SAFETY: the client cvar is null or terminated; a non-null map song
    // has a readable first byte.
    let mode = unsafe { hw_bgm_mode(bgmtype.string) };
    let have_name = !midi_name.is_null() && unsafe { *midi_name } != 0;
    let name = if have_name { midi_name } else { c"".as_ptr() };
    let track = cdtrack as i32;
    let mut map = MapMusic {
        mode,
        have_name: have_name as i32,
        track,
        stage: 0,
    };
    let mut ok = 0;
    loop {
        match hw_bgm_map(&mut map, ok) {
            // SAFETY: the client controls both playback services.
            STOP_DISC => unsafe { CDAudio_Stop() },
            STOP_PLAYER => unsafe { BGM_Stop() },
            TRY_TRACK => {
                // SAFETY: the client owns the quiet flag and remap table
                // throughout the synchronous track attempt.
                unsafe { QUIET = true };
                ok = unsafe { play_track(cdtrack, looping, mode == CD, mode == MUSIC_PACK) };
                unsafe { QUIET = false };
                if ok != 0 && mode == MIDI {
                    // SAFETY: name is terminated and track is a C int.
                    unsafe {
                        CON_Printf(PRINT_DEVEL, c"BGM: no music named \"%s\", playing CD track %d\n".as_ptr(), name, track);
                    }
                }
            }
            TRY_NAME => {
                // SAFETY: the client owns both flags. TRY_NAME implies a
                // live map song, independent of the old playback.
                unsafe {
                    bgmloop = looping;
                    QUIET = true;
                }
                ok = unsafe { BGM_PlayMIDIorMusic(midi_name) };
                unsafe { QUIET = false };
                if ok != 0 && mode != MIDI {
                    // SAFETY: track is a C int and name stays live for %s.
                    if track != 0 {
                        unsafe {
                            CON_Printf(PRINT_DEVEL, c"BGM: CD track %d has no music, playing \"%s\"\n".as_ptr(), track, name);
                        }
                    } else {
                        unsafe {
                            CON_Printf(PRINT_DEVEL, c"BGM: map names no CD track, playing \"%s\"\n".as_ptr(), name);
                        }
                    }
                }
            }
            FAILED => {
                // SAFETY: the client owns the external-music settings.
                let label = client_policy::label(mode, unsafe { external() });
                // SAFETY: both strings are terminated and track is a C int.
                unsafe {
                    CON_Printf(
                        0,
                        c"BGM: no music for this map (MIDI \"%s\", CD track %d, Music Type %s)\n".as_ptr(),
                        name,
                        track,
                        label.as_ptr(),
                    );
                }
                return;
            }
            _ => return,
        }
    }
}

/// # Safety
/// The client must own the raw ring, music state and any open stream.
/// Driver and codec callbacks must not reenter playback control.
unsafe fn control(command: i32) {
    // SAFETY: a non-null stream is open and its status initialized.
    let stream = unsafe { bgmstream };
    let old = if stream.is_null() { -1 } else { unsafe { (*stream).status } };
    // SAFETY: the two distinct globals are exclusively borrowed for the
    // policy call only. Neither reference survives into MIDI callbacks.
    let (startup, end) = unsafe { (&mut *(&raw mut STARTUP), &mut *(&raw mut s_rawend)) };
    let status = hw_bgm_control(command, old, startup, end);
    // SAFETY: the client owns the MIDI state outside driver callbacks.
    unsafe { control_midi(command) };
    // SAFETY: fetch the current stream after dispatch, not a saved borrow.
    let stream = unsafe { bgmstream };
    if !stream.is_null() {
        // SAFETY: the client has exclusive access to the open stream.
        unsafe { (*stream).status = status };
        if command == CLOSE {
            // SAFETY: transfer ownership to close once and clear the slot
            // without touching the released stream.
            unsafe { S_CodecCloseStream(stream) };
            unsafe { bgmstream = ptr::null_mut() };
        }
    }
}

/// # Safety
/// Call on the client thread owning the raw ring and playback, outside
/// driver or codec callbacks. Any open stream must still be live.
#[no_mangle]
pub unsafe extern "C" fn BGM_Stop() {
    // SAFETY: the caller grants exclusive control including stream release.
    unsafe { control(CLOSE) };
}

/// # Safety
/// As for BGM_Stop, with any open driver's pause callback available.
#[no_mangle]
pub unsafe extern "C" fn BGM_Pause() {
    // SAFETY: the client owns all active playback handles.
    unsafe { control(PAUSE) };
}

/// # Safety
/// As for BGM_Stop, with any open driver's resume callback available.
#[no_mangle]
pub unsafe extern "C" fn BGM_Resume() {
    // SAFETY: the client owns all active playback handles.
    unsafe { control(RESUME) };
}

/// # Safety
/// The client must own an open stream with live codec, terminated name,
/// initialized DMA descriptor, music cvars and exclusive raw ring. Codec
/// calls must preserve the stream, respect the requested byte capacity,
/// initialize the reported prefix and never retain the scratch pointer.
#[no_mangle]
pub unsafe extern "C" fn BGM_UpdateStream() {
    // SAFETY: snapshot the open stream, live DMA and client cvars before
    // any codec callback. No stream or DMA reference crosses a callback.
    let stream = unsafe { bgmstream };
    let mut fill = unsafe {
        Fill {
            rate: (*stream).info.rate,
            width: (*stream).info.width,
            channels: (*stream).info.channels,
            speed: (*shm).speed,
            status: (*stream).status,
            looping: bgmloop,
            codec: (*(*stream).codec).kind,
            music: bgmvolume.value,
            midi: midi_gain(),
            requested: 0,
            rewound: 0,
        }
    };
    // Opus writes i16 samples directly. Keep byte counts and offsets for
    // all codecs, including those that return a partial final frame.
    let mut raw = MaybeUninit::<[i16; READ_BYTES / 2]>::uninit();
    let data = raw.as_mut_ptr().cast::<u8>();
    let mut result = 0;
    loop {
        // SAFETY: the ring and end are distinct and exclusively borrowed
        // for one step. Only a positive read supplies data, initialized up
        // to the reported count and capped by the preceding request.
        let action = unsafe {
            hw_bgm_next(
                &mut fill,
                &mut *(&raw mut s_rawsamples),
                &mut *(&raw mut s_rawend),
                paintedtime,
                result,
                data,
            )
        };
        match action {
            FILLED => return,
            REWIND => {
                // SAFETY: the stream is open; no ring borrow spans rewind.
                result = unsafe { S_CodecRewindStream(stream) };
                continue;
            }
            // SAFETY: the open stream owns a terminated name, and the
            // remaining format arguments are all C ints.
            BAD_FORMAT => unsafe {
                CON_Printf(
                    0,
                    c"Stream %s has unsupported format (%d Hz, %d channels, %d-bit), stopping.\n".as_ptr(),
                    (&raw const (*stream).name).cast::<c_char>(),
                    fill.rate,
                    fill.channels,
                    fill.width.wrapping_mul(8),
                )
            },
            // SAFETY: errors supply one C int, repeated EOF no arguments.
            READ_ERROR => unsafe { CON_Printf(0, c"Stream read error (%i), stopping.\n".as_ptr(), result) },
            SEEK_ERROR => unsafe { CON_Printf(0, c"Stream seek error (%i), stopping.\n".as_ptr(), result) },
            REPEAT_EOF => unsafe { CON_Printf(0, c"Stream keeps returning EOF.\n".as_ptr()) },
            FINISH => (),
            bytes => {
                // SAFETY: positive requests are at most READ_BYTES. The
                // aligned scratch is exclusively writable until read returns.
                result = unsafe { S_CodecReadStream(stream, bytes, data.cast()) };
                continue;
            }
        }
        // SAFETY: all codec calls have returned and the client owns the
        // stream. Stop consumes it, so do not access it again.
        unsafe { BGM_Stop() };
        return;
    }
}

/// # Safety
/// Run on the client thread owning initialized playback and cvars, outside
/// driver callbacks. Any active stream must satisfy BGM_UpdateStream.
#[no_mangle]
pub unsafe extern "C" fn BGM_Update() {
    // SAFETY: the startup state and its policy inputs are client-owned.
    if unsafe { STARTUP } == PLAYING && unsafe { startup(1) } {
        // SAFETY: the startup stream belongs to this client.
        unsafe { BGM_Stop() };
    }
    // SAFETY: no driver call is in flight. Advance may retire its handle.
    unsafe { advance_midi() };
    // SAFETY: query the current slot after callbacks; a non-null stream
    // has its codec and DMA descriptor live for the fill.
    if !unsafe { bgmstream }.is_null() {
        unsafe { BGM_UpdateStream() };
    }
}
