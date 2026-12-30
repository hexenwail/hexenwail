// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II save slots, worker commits and hub GIPs.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Each command, nested hub restore and worker commit has its own stack cursor.
// The listen host catches frame aborts beneath checked Rust operations.
// The worker borrows only its immutable snapshot, never live server state.
// The replay include!s this source at crate root, so put the unsafe-op lint
// on the adapters rather than using an inner attribute at the include site.

use core::ffi::{c_char, c_int, c_void, CStr};

#[cfg(all(not(test), feature = "engine_storage", feature = "sv_main_inv", not(feature = "h2ded_target")))]
pub(crate) use stream::commands::named;
#[cfg(all(not(test), feature = "sv_main_inv"))]
#[path = "host_gip.rs"]
pub(crate) mod gip;

const VERSION: i32 = 5;
const COMMENT: usize = 39;
const BLOCK: usize = 32768;
const CVARS: [&CStr; 5] = [c"deathmatch", c"coop", c"teamplay", c"randomclass", c"_cl_playerclass"];

// POD snapshot, never written as binary. h2ded omits the last line and keeps
// double precision; listen snapshots round their clock before submission.
#[repr(C)]
pub struct Snapshot {
    version: i32,
    comment: [c_char; COMMENT + 1],
    spawn: [f32; 16],
    skill: i32,
    map: [c_char; 64],
    time: f64,
    clients: i32,
    modes: [f32; 5],
    masks: [u32; 2],
    artifact: i32,
    destination: [c_char; 256],
    userdir: [c_char; 256],
}

#[forbid(unsafe_code)]
mod codec {
    use super::{c_char, Phase, BLOCK, COMMENT};
    use core::mem::MaybeUninit;

    pub(super) fn comment(level: &[u8], date: &[u8]) -> [u8; COMMENT + 1] {
        let mut text = [b'_'; COMMENT + 1];
        let copy = |out: &mut [u8], input: &[u8]| {
            for (dst, &src) in out.iter_mut().zip(input) {
                if src != b' ' { *dst = src; }
            }
        };
        copy(&mut text[..20], level);
        copy(&mut text[21..37], date);
        text[COMMENT] = 0;
        text
    }

    pub(super) fn title(out: &mut [MaybeUninit<u8>; COMMENT + 1], name: &[u8]) {
        let len = name.len().min(COMMENT);
        for (dst, &c) in out.iter_mut().zip(&name[..len]) {
            dst.write(if c == b'_' { b' ' } else { c });
        }
        out[len].write(0);
    }

    // Consume the closing brace, but not the following whitespace. A brace
    // in the last available byte is still an overflow in Raven's reader.
    pub(super) fn block(out: &mut [MaybeUninit<c_char>; BLOCK], mut next: impl FnMut() -> i32) -> Phase {
        let mut len = 0;
        while len < BLOCK - 1 {
            let c = next();
            if c <= 0 { break; }
            out[len].write(c as c_char);
            len += 1;
            if c == b'}' as i32 { break; }
        }
        if len == BLOCK - 1 { return Phase::BlockOverflow; }
        out[len].write(0);
        Phase::Token
    }

    #[cfg(all(not(test), feature = "sv_main_inv"))]
    pub(super) fn paths(sd: &mut super::Snapshot, dest: &[u8], user: &[u8]) -> bool {
        if dest.len() > sd.destination.len() || user.len() > sd.userdir.len() {
            return false;
        }
        for (out, &c) in sd.destination.iter_mut().zip(dest) { *out = c as c_char; }
        for (out, &c) in sd.userdir.iter_mut().zip(user) { *out = c as c_char; }
        true
    }
}

// Slot operations. The incoming `answer` is the result of the last callback.
// The two worker paths (native, web) differ only in reporting errors.
#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum Kind { Save, Named, Load, Delete, Commit }

#[repr(i32)]
#[derive(Clone, Copy)]
pub enum Action {
    Begin, Command, Usage, Inactive, Intermission, GetName, Invalid, Health, Dead,
    Saving, Wait, SaveLevel, Directory, LongPath, Mkdir, MkdirFailed, CleanSlot,
    UnlinkClients, Announce, Snapshot, Submit, Remember, CopyOut, InfoPath,
    OpenWrite, CannotWrite, Write, SaveFailed, Disconnect, ClearHub, GameKeys,
    Loading, OpenRead, BadVersion, Truncated, SetSkill, Reset, SetClients, SetMode,
    Masks, Artifact, Close, ClearAgain, CopyIn, CopyFailed, LoadLevel, Console,
    SpawnParms, RestoreClass, Pause, Connect, RemoveSlot,
    Overflow, Missing, Done, Failed,
}

#[repr(C)]
pub struct Slot {
    action: Action,
    kind: Kind,
    client: i32,
    quiet: i32,
    answer: i32,
    index: i32,
    limit: i32,
    version: i32,
    number: i32,
    value: f32,
    masks: [u32; 2],
    map: [c_char; 64],
    name: *const c_char,
    cvar: *const c_char,
}

#[forbid(unsafe_code)]
impl Slot {
    fn validate(&mut self, name: Option<&[u8]>) -> Action {
        use Action::*;
        let Some(name) = name else { return Invalid };
        if (self.client != 0 && self.kind != Kind::Delete && name.is_empty())
            || name.first() == Some(&b'.') || name.windows(2).any(|p| p == b"..") {
            return Invalid;
        }
        if self.kind == Kind::Delete { Directory } else { self.check_health() }
    }

    fn check_health(&self) -> Action {
        if self.index < self.limit { Action::Health }
        else if self.client != 0 && !cfg!(target_arch = "wasm32") { Action::Saving }
        else { Action::SaveLevel }
    }

    fn worker_error(&mut self, status: i32) -> Action {
        self.number = status;
        Action::Failed
    }

    fn snapshot_or_copy(&self) -> Action {
        if self.client != 0 { Action::Snapshot } else { Action::CopyOut }
    }

    fn next_mode(&mut self, file: &mut stream::File) -> Action {
        // Older saves can stop anywhere after the map. Failed conversions
        // leave the reset values and the running session's masks/selection.
        while let Some(name) = CVARS.get(self.index as usize) {
            self.index += 1;
            if let Some(value) = file.float() {
                if value >= 0.0 && (self.client != 0 || self.index < 5) {
                    self.value = value;
                    self.cvar = name.as_ptr();
                    return Action::SetMode;
                }
            }
        }
        file.masks(&mut self.masks);
        Action::Masks
    }

    fn read_info(&mut self, file: &mut stream::File) -> Action {
        self.version = file.version();
        if self.version != VERSION { return Action::BadVersion; }
        file.skip_comment();
        for _ in 0..16 { file.float(); } // SV_SaveSpawnparms refreshes these after load.
        let Some(skill) = file.float() else { return Action::Truncated };
        // 1.06 stored skill as a float. C promotes to double before adding 0.1.
        let skill = f64::from(skill) + 0.1;
        self.number = if skill < 2147483648.0 { skill as i32 } else { i32::MIN };
        Action::SetSkill
    }

    fn next(&mut self, file: &mut stream::File, name: Option<&[u8]>) -> Action {
        use Action::*;
        let client = self.client != 0;
        let worker = self.kind == Kind::Commit;
        let load = self.kind == Kind::Load;
        match self.action {
            Begin => match self.kind {
                Kind::Commit => CleanSlot,
                Kind::Named => self.validate(name),
                _ if self.answer == 0 => Failed,
                _ => Command,
            },
            Command if self.kind == Kind::Save && self.limit == 0 => Inactive,
            Command if self.kind == Kind::Save && client && self.number != 0 => Intermission,
            Command if self.answer != 2 => Usage,
            Command if load => if client { Disconnect } else { ClearHub },
            Command => GetName,
            GetName if load => Directory,
            GetName => self.validate(name),
            Health if self.answer != 0 && self.value <= 0.0 => Dead,
            Health => { self.index += 1; self.check_health() }
            Saving if self.answer != 0 => Wait,
            Saving | Wait => SaveLevel,
            SaveLevel if self.answer != 0 => Failed,
            SaveLevel => Directory,
            GameKeys => GetName,
            Directory if self.kind == Kind::Delete => if self.answer == 0 { RemoveSlot } else { Failed },
            Directory if self.answer != 0 => LongPath,
            Directory if load => Loading,
            Directory => Mkdir,
            Mkdir if self.answer != 0 => MkdirFailed,
            Mkdir if !client => CleanSlot,
            Mkdir | CleanSlot if !worker => UnlinkClients,
            CleanSlot => CopyOut,
            UnlinkClients if self.quiet == 0 => Announce,
            UnlinkClients | Announce => self.snapshot_or_copy(),
            Snapshot if client => Submit,
            Snapshot => Write,
            Submit => Remember,
            Remember if load && self.answer != 0 => Connect,
            Remember | Connect => Done,
            CopyOut if self.answer != 0 => if worker { self.worker_error(1) } else { SaveFailed },
            CopyOut | Loading => InfoPath,
            InfoPath if self.answer != 0 => if worker { self.worker_error(2) } else { Overflow },
            InfoPath => if load { OpenRead } else { OpenWrite },
            OpenWrite if self.answer == 0 => if worker { self.worker_error(3) } else { CannotWrite },
            CannotWrite => SaveFailed,
            OpenWrite => if worker { Write } else { Snapshot },
            Write if self.answer != 0 => if worker { self.worker_error(4) } else { SaveFailed },
            Write => Done,
            Disconnect => ClearHub,
            ClearHub => if client { GameKeys } else { GetName },
            OpenRead if self.answer == 0 => Missing,
            OpenRead => self.read_info(file),
            SetSkill | Reset if self.index < 4 => {
                self.cvar = CVARS[self.index as usize].as_ptr();
                self.index += 1;
                Reset
            }
            SetSkill | Reset => {
                if !file.map(&mut self.map) { return Truncated; }
                file.float(); // playtime is authoritative in the GIP
                self.index = 0;
                if let Some(clients @ 1..) = file.decimal() {
                    self.number = clients.min(self.limit);
                    SetClients
                } else { self.next_mode(file) }
            }
            SetClients | SetMode => self.next_mode(file),
            Masks if client => if let Some(id) = file.decimal() { self.number = id; Artifact } else { Close },
            Masks | Artifact => Close,
            Close => ClearAgain,
            ClearAgain => CopyIn,
            CopyIn if self.answer != 0 => CopyFailed,
            CopyIn => LoadLevel,
            LoadLevel if self.answer == 0 => SpawnParms,
            LoadLevel if client => Console,
            SpawnParms => RestoreClass,
            RestoreClass => Pause,
            Pause => if client { Remember } else { Done },
            RemoveSlot => Done,
            _ => Failed,
        }
    }
}

// Mode 0: changelevel2, 1: clients.gip, 2: load, 3: restart restore.
#[repr(i32)]
#[derive(Clone, Copy)]
pub enum Phase {
    Save, Load, Path, ShowPath, OpenRead, OpenWrite, CannotWrite,
    SaveFailed, Missing, BadVersion, Truncated, Overflow, Inactive, Header,
    SaveEffects, SavePages, WriteGlobals, BeginEdicts, Inspect, WriteEdict,
    Advance, Finish, Spawn, SpawnFailed, LoadEffects, LoadPages, ResetDropped,
    Token, BlockOverflow, BadBrace, Globals, ParseEdict, Restored, Extend,
    Link, Model, Correct, Close, Dropped, Warn, Clock, ServerFlags, Reenter,
    Corrected, Done, Failed,
}

#[repr(C)]
pub struct Gip {
    phase: Phase,
    mode: i32,
    client: i32,
    writing: i32,
    answer: i32,
    version: i32,
    index: i32,
    limit: i32,
    number: i32,
    free: i32,
    model: i32,
    corrected: i32,
    value: f32,
    skill: f32,
    time: f64,
    map: [c_char; 64],
}

#[forbid(unsafe_code)]
impl Gip {
    fn inspect(&self) -> Phase {
        if self.index < self.limit { Phase::Inspect } else { Phase::Finish }
    }

    fn advance(&mut self, clients: bool) -> Phase {
        self.index += 1;
        if clients { Phase::Advance } else { self.inspect() }
    }

    fn read_header(&mut self, file: &mut stream::File) -> Phase {
        self.version = file.version();
        if self.version != VERSION { return Phase::BadVersion; }
        if self.mode == 1 { return Phase::LoadPages; }
        file.skip_comment();
        let Some(skill) = file.float() else { return Phase::Truncated };
        if !file.map(&mut self.map) { return Phase::Truncated; }
        let Some(time) = file.float() else { return Phase::Truncated };
        self.skill = skill;
        self.time = time.into();
        Phase::Spawn
    }

    fn finish(&self) -> Phase {
        if self.mode != 1 && self.corrected != 0 { Phase::Corrected } else { Phase::Done }
    }

    fn next(&mut self, file: &mut stream::File) -> Phase {
        use Phase::*;
        let clients = self.mode == 1;
        match self.phase {
            Load if clients && self.answer == 0 => Inactive,
            Save | Load => Path,
            Path if self.answer != 0 => Overflow,
            Path if self.writing != 0 => OpenWrite,
            Path if self.mode == 0 => ShowPath,
            Path | ShowPath => OpenRead,
            OpenWrite if self.answer == 0 => CannotWrite,
            CannotWrite => SaveFailed,
            OpenWrite => {
                file.integer(VERSION);
                if clients { SavePages } else { Header }
            }
            Header => { file.write_header(self.skill, self.time); SaveEffects }
            SaveEffects => SavePages,
            SavePages if !clients => { file.integer(-1); WriteGlobals }
            SavePages | WriteGlobals => { self.index = 1; BeginEdicts }
            BeginEdicts | Advance => self.inspect(),
            // Archive overrides skip *both* the write and host_client++.
            Inspect if self.answer != 0 => self.advance(false),
            Inspect if clients && self.free != 0 => self.advance(true),
            Inspect => { file.integer(self.index); WriteEdict }
            WriteEdict => self.advance(clients),
            Finish if self.answer != 0 => SaveFailed,
            Finish | Corrected => Done,
            OpenRead if self.answer == 0 => if self.mode == 2 { Missing } else { Failed },
            OpenRead => self.read_header(file),
            Spawn if self.answer == 0 => SpawnFailed,
            Spawn => LoadEffects,
            LoadEffects => LoadPages,
            LoadPages if self.client != 0 => ResetDropped,
            LoadPages | ResetDropped | Globals | Correct => file.block(&mut self.number),
            Token if self.answer == 0 => Close,
            Token if self.answer < 0 => BadBrace,
            Token if self.number == -1 => Globals,
            Token => ParseEdict,
            ParseEdict if (1..=3).contains(&self.mode) => Restored,
            ParseEdict | Restored if self.free != 0 => file.block(&mut self.number),
            ParseEdict | Restored if self.number >= self.limit => Extend,
            ParseEdict | Restored | Extend => Link,
            Link if self.model != 0 && self.value != 0.0 => Model,
            Model if self.answer as f32 != self.value => { self.corrected = 1; Correct }
            Link | Model => file.block(&mut self.number),
            Close if self.client != 0 => Dropped,
            Dropped if self.answer > 0 => Warn,
            Close | Dropped | Warn => if clients { Done } else { Clock },
            Clock if self.mode == 0 || self.mode == 3 => ServerFlags,
            ServerFlags => Reenter,
            Clock | Reenter => self.finish(),
            _ => Failed,
        }
    }
}

// Restart restores playtime from this very map, so no hub travel elapsed.
#[forbid(unsafe_code)]
pub(crate) fn reentry_delta(mode: i32, time: f64, old_time: f64) -> f32 {
    if mode == 3 { 0.0 } else { (time - old_time) as f32 }
}

#[forbid(unsafe_code)]
pub(crate) fn restore_page(index: i32, limit: i32, read: impl Fn(i32) -> (i32, i32)) -> Option<i32> {
    (0..limit).find(|&slot| {
        let (id, owner) = read(slot);
        id == 0 || owner == index
    })
}

// Opaque libc streams share scan whitespace, float rounding, EOF and pushback
// with the effect, inventory and VM codecs. No FILE or engine pointer escapes.
#[cfg(not(test))]
#[cfg(all(feature = "engine_storage", not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
pub(crate) use stream::commit_save;

// The browser has no worker. Execute the same commit synchronously, including
// in the standalone host replay which exercises the browser warning policy.
#[cfg(not(test))]
#[cfg(all(not(feature = "h2ded_target"), any(target_arch = "wasm32", not(feature = "engine_storage"))))]
#[deny(unsafe_op_in_unsafe_fn)]
/// # Safety
/// The host owns a complete, immutable snapshot with terminated strings
/// and serializes this synchronous commit with other filesystem operations.
unsafe fn submit_save(data: *const Snapshot) {
    extern "C" { fn CON_Printf(flags: u32, fmt: *const c_char, ...); }
    // SAFETY: no worker runs on this path; the snapshot lives through commit.
    let warning = match unsafe { stream::commit_save(data) } {
        1 => c"Warning: save copy failed.\n",
        3 => c"Warning: could not write info.dat.\n",
        4 => c"Warning: save write error.\n",
        _ => return,
    };
    // SAFETY: these host-thread warnings contain no conversions.
    unsafe { CON_Printf(0, warning.as_ptr()) };
}

#[cfg(not(test))]
#[cfg(all(feature = "engine_storage", not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
use crate::host_async::submit_save;

#[deny(unsafe_op_in_unsafe_fn)]
mod stream {
    use super::*;
    use core::{ptr, slice};

    extern "C" {
        fn fprintf(f: *mut c_void, fmt: *const c_char, ...) -> c_int;
        fn fscanf(f: *mut c_void, fmt: *const c_char, ...) -> c_int;
        fn fgetc(f: *mut c_void) -> c_int;
        fn feof(f: *mut c_void) -> c_int;
    }

    // A non-owning view for one cursor transition only. No callbacks into
    // game code run during this step, and the view never escapes the adapter.
    pub(super) struct File {
        f: *mut c_void,
        block: *mut c_char,
        name: *const c_char,
        styles: *const *const c_char,
    }

    impl File {
        /// # Safety
        /// `f` is open for the operations selected by this transition, or
        /// null only for a step doing no I/O. No GIP header/block operations.
        unsafe fn new(f: *mut c_void) -> Self {
            Self { f, block: ptr::null_mut(), name: ptr::null(), styles: ptr::null() }
        }

        fn scan(&self, decimal: bool) -> Option<i32> {
            let fmt = if decimal { c"%d\n" } else { c"%i\n" };
            let mut n = 0;
            // SAFETY: either format consumes one int pointer on the live input.
            (unsafe { fscanf(self.f, fmt.as_ptr(), &mut n as *mut i32) } == 1).then_some(n)
        }

        pub(super) fn version(&self) -> i32 { self.scan(false).unwrap_or(-1) }
        pub(super) fn decimal(&self) -> Option<i32> { self.scan(true) }
        pub(super) fn skip_comment(&self) {
            // SAFETY: suppressed assignment consumes no output pointer.
            unsafe { fscanf(self.f, c"%*32767s\n".as_ptr()); }
        }
        pub(super) fn float(&self) -> Option<f32> {
            let mut n = 0.0;
            // SAFETY: %f without a length modifier writes a single float.
            (unsafe { fscanf(self.f, c"%f\n".as_ptr(), &mut n as *mut f32) } == 1).then_some(n)
        }
        pub(super) fn map(&self, map: &mut [c_char; 64]) -> bool {
            // SAFETY: room for the 63-byte field and its terminator.
            unsafe { fscanf(self.f, c"%63s\n".as_ptr(), map.as_mut_ptr()) == 1 }
        }
        pub(super) fn masks(&self, masks: &mut [u32; 2]) {
            for n in masks {
                // SAFETY: each %u writes one unsigned int, or leaves it alone.
                unsafe { fscanf(self.f, c"%u\n".as_ptr(), n as *mut u32); }
            }
        }
        pub(super) fn integer(&self, n: i32) {
            // SAFETY: one int on the active output stream.
            unsafe { fprintf(self.f, c"%i\n".as_ptr(), n); }
        }
        fn real(&self, n: f64) {
            // SAFETY: %f consumes a promoted double.
            unsafe { fprintf(self.f, c"%f\n".as_ptr(), n); }
        }
        fn string(&self, s: &CStr) {
            // SAFETY: %s consumes the terminated argument synchronously.
            unsafe { fprintf(self.f, c"%s\n".as_ptr(), s.as_ptr()); }
        }

        pub(super) fn write_header(&self, skill: f32, time: f64) {
            // SAFETY: the Header transition supplies a terminated comment,
            // map name and exactly 256 nullable lightstyle strings.
            let (comment, name, styles) = unsafe {
                (CStr::from_ptr(self.block), CStr::from_ptr(self.name), slice::from_raw_parts(self.styles, 256))
            };
            self.string(comment);
            self.real(skill.into());
            self.string(name);
            self.real(time);
            for &style in styles {
                // SAFETY: non-null entries are live through this write step.
                self.string(if style.is_null() { c"m" } else { unsafe { CStr::from_ptr(style) } });
            }
        }

        pub(super) fn block(&self, number: &mut i32) -> Phase {
            // SAFETY: only a read transition requests the next VM block.
            if unsafe { feof(self.f) } != 0 { return Phase::Close; }
            if let Some(n) = self.scan(false) { *number = n; }
            // SAFETY: this transition has exclusive BLOCK-byte scratch. No
            // initialized contents are assumed, even on the first block.
            let out = unsafe { &mut *self.block.cast() };
            codec::block(out, || {
                // SAFETY: the stream remains open until the caller regains control.
                unsafe { fgetc(self.f) }
            })
        }
    }

    #[cfg(not(test))]
    #[cfg(feature = "sv_main_inv")]
    /// # Safety
    /// The host has a live level name; `out` is private writable storage.
    pub(super) unsafe fn make_comment(out: *mut [u8; COMMENT + 1]) {
        extern "C" { fn Sys_DateTimeString(buf: *mut c_char) -> *mut c_char; }
        let mut date = [0; 20];
        // SAFETY: the level name survives the independent date formatter;
        // its 19-character timestamp and NUL fit the local date array.
        let level = unsafe { crate::sv_main_inv::SV_GetLevelname() };
        // SAFETY: date has the exact capacity required by the platform API.
        unsafe { Sys_DateTimeString(date.as_mut_ptr()) };
        // SAFETY: both inputs are terminated and disjoint from the output.
        unsafe { save_comment(out, level, date.as_ptr()) };
    }

    // Capture on the simulation thread. The worker must never follow pointers
    // back into a live server, even when a map change immediately follows.
    #[cfg(not(test))]
    #[cfg(feature = "sv_main_inv")]
    /// # Safety
    /// Capture on the simulation thread with a live first client and stable
    /// server state. The private snapshot must not yet have been submitted.
    unsafe fn snapshot(sd: &mut Snapshot) {
        use crate::server_client_h2::{current_skill, sv, svs};
        use crate::sv_settings_h2::{coop, deathmatch, info_mask, info_mask2};
        #[cfg(feature = "engine_storage")]
        use crate::host_rules::{randomclass, teamplay};
        #[cfg(not(feature = "engine_storage"))]
        extern "C" {
            static mut randomclass: crate::cvar::CvarC;
            static mut teamplay: crate::cvar::CvarC;
        }
        #[cfg(feature = "h2ded_target")]
        let (class, artifact) = (1.0, 0);
        #[cfg(not(feature = "h2ded_target"))]
        let (class, artifact) = {
            extern "C" {
                static cl_playerclass: crate::cvar::CvarC;
                fn SB_GetSelectedArtifact() -> c_int;
            }
            // SAFETY: the listen host publishes the selection and class.
            unsafe { (cl_playerclass.value, SB_GetSelectedArtifact()) }
        };
        sd.version = VERSION;
        // SAFETY: write only the private fixed-width comment field.
        unsafe { make_comment((&raw mut sd.comment).cast()) };
        // SAFETY: copy the current host values without callbacks; no pointers
        // into the live server or cvars are transferred to the worker.
        unsafe {
            sd.spawn = (*svs.clients).spawn_parms;
            sd.skill = current_skill;
            sd.map = sv.name;
            sd.time = if cfg!(feature = "h2ded_target") { sv.time } else { f64::from(sv.time as f32) };
            sd.clients = svs.maxclients;
            sd.modes = [deathmatch.value, coop.value, teamplay.value, randomclass.value, class];
            sd.masks = [info_mask, info_mask2];
        }
        sd.artifact = artifact;
    }

    /// # Safety
    /// `level` and `date` are readable C strings. `out` can receive a full
    /// comment and its terminator and does not overlap those strings.
    pub(super) unsafe fn save_comment(out: *mut [u8; COMMENT + 1], level: *const c_char, date: *const c_char) {
        // SAFETY: borrow the two terminated inputs only for formatting.
        let (level, date) = unsafe { (CStr::from_ptr(level), CStr::from_ptr(date)) };
        let text = codec::comment(level.to_bytes(), date.to_bytes());
        // SAFETY: the output slot has space for this entire array.
        unsafe { out.write(text) };
    }

    /// # Safety
    /// Borrow an open readable FILE, a 40-byte title output and separate
    /// scratch space of at least 80 bytes, initially terminated in case the
    /// comment conversion fails (the menu uses the existing save path).
    #[no_mangle]
    pub unsafe extern "C" fn Host_ReadSaveTitle(f: *mut c_void, title: *mut u8, scratch: *mut c_char) -> i32 {
        // SAFETY: the caller retains ownership of the input stream.
        if unsafe { File::new(f) }.version() != VERSION { return 0; }
        // SAFETY: at most 79 bytes plus a terminator fit in scratch.
        unsafe { fscanf(f, c"%79s\n".as_ptr(), scratch) };
        // SAFETY: failed conversion leaves the prior string; title can be
        // uninitialized and only the decoded prefix plus NUL is written.
        let (out, name) = unsafe { (&mut *title.cast(), CStr::from_ptr(scratch)) };
        codec::title(out, name.to_bytes());
        1
    }

    /// # Safety
    /// Borrow a writable stream and immutable initialized snapshot with
    /// terminated comment and map fields until serialization returns.
    pub(super) unsafe fn save_info(f: *mut c_void, data: *const Snapshot, client: i32) {
        // SAFETY: both borrows are private to this synchronous write.
        let (file, sd) = unsafe { (File::new(f), &*data) };
        // SAFETY: snapshot construction terminates both fixed-width strings.
        let (comment, map) = unsafe {
            (CStr::from_ptr(sd.comment.as_ptr()), CStr::from_ptr(sd.map.as_ptr()))
        };
        file.integer(sd.version);
        file.string(comment);
        for &v in &sd.spawn { file.real(v.into()); }
        file.integer(sd.skill);
        file.string(map);
        file.real(sd.time);
        file.integer(sd.clients);
        for &v in &sd.modes { file.real(v.into()); }
        for &mask in &sd.masks {
            // SAFETY: the output is open and %u consumes one unsigned int.
            unsafe { fprintf(f, c"%u\n".as_ptr(), mask); }
        }
        if client != 0 { file.integer(sd.artifact); }
    }

    #[cfg(not(test))]
    use crate::host_copy::{FS_GetUserdir, Host_DeleteSave, Host_RemoveGIPFiles};
    #[cfg(not(test))]
    use crate::quakestore::{join, Path, PATH_MAX};
    #[cfg(not(test))]
    #[cfg(feature = "engine_storage")]
    use crate::host_copy::copy_gips;
    #[cfg(not(test))]
    #[cfg(feature = "sys_files")]
    pub(super) use crate::sys_files::Sys_fopen;
    #[cfg(not(test))]
    extern "C" {
        #[cfg(not(feature = "engine_storage"))]
        fn Host_CopyFiles(src: *const c_char, pattern: *const c_char, dest: *const c_char) -> c_int;
        #[cfg(not(feature = "sys_files"))]
        pub(super) fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
        pub(super) fn ferror(file: *mut c_void) -> c_int;
        pub(super) fn fclose(file: *mut c_void) -> c_int;
    }

    #[cfg(not(test))]
    #[cfg(not(feature = "engine_storage"))]
    /// # Safety
    /// The standalone host owns both terminated directory strings and
    /// serializes the copy with all other save operations.
    unsafe fn copy_gips(source: *const c_char, dest: *const c_char) -> c_int {
        // SAFETY: the fixture consumes both paths and the fixed pattern now.
        unsafe { Host_CopyFiles(source, c"*.gip".as_ptr(), dest) }
    }

    #[cfg(not(test))]
    pub(super) struct Stream(*mut c_void);

    #[cfg(not(test))]
    impl Stream {
        pub(super) fn closed() -> Self { Self(ptr::null_mut()) }
        pub(super) fn raw(&self) -> *mut c_void { self.0 }

        /// # Safety
        /// Open a closed owner with a terminated platform path. Callers may
        /// lend the resulting FILE to codecs but must never close it directly.
        pub(super) unsafe fn open(&mut self, path: *const c_char, writing: bool) -> i32 {
            let mode = if writing { c"w" } else { c"r" };
            // SAFETY: both strings live through the open. A successful call
            // transfers sole responsibility for fclose to this owner.
            self.0 = unsafe { Sys_fopen(path, mode.as_ptr()) };
            i32::from(!self.0.is_null())
        }

        pub(super) fn close(&mut self) -> i32 {
            let f = core::mem::replace(&mut self.0, ptr::null_mut());
            if f.is_null() { return 0; }
            // SAFETY: take ownership before closing, including on flush error.
            unsafe { fclose(f) }
        }
    }

    #[cfg(not(test))]
    impl Drop for Stream {
        fn drop(&mut self) {
            // A checked VM cancellation returns through this frame.
            self.close();
        }
    }

    #[cfg(not(test))]
    /// # Safety
    /// `file` is open for writing, and `data` satisfies `save_info`.
    unsafe fn finish_info(file: &mut Stream, data: *const Snapshot, client: i32) -> i32 {
        // SAFETY: the codec borrows the still-open stream and snapshot.
        unsafe { save_info(file.raw(), data, client) };
        // SAFETY: the FILE is still live; account for close errors separately.
        let error = unsafe { ferror(file.raw()) };
        let closed = file.close();
        (error != 0 || closed != 0) as i32
    }

    // The worker borrows the submitted snapshot, never the active server.
    // The standalone host replay supplies its own filesystem and copy events.
    #[cfg(not(test))]
    #[cfg(not(feature = "h2ded_target"))]
    /// # Safety
    /// `data` is a complete, immutable snapshot (including both terminated
    /// paths) exclusively assigned to this commit until the worker returns.
    pub(crate) unsafe fn commit_save(data: *const Snapshot) -> c_int {
        // SAFETY: the submitter cannot modify or reclaim this job during commit.
        let sd = unsafe { &*data };
        // SAFETY: path admission copied a full destination including its NUL.
        let dest = unsafe { CStr::from_ptr(sd.destination.as_ptr()) };
        let mut path = [0; PATH_MAX];
        let mut file = Stream::closed();
        // SAFETY: zero is Begin/Save and valid for all scalar and pointer fields.
        let mut slot: Slot = unsafe { core::mem::zeroed() };
        slot.kind = Kind::Commit;
        slot.client = 1;
        loop {
            // SAFETY: Commit uses no name or input stream; all FILE operations
            // are handled by the output actions below.
            unsafe { slot_step_raw(&mut slot, file.raw()) };
            slot.answer = match slot.action {
                Action::CleanSlot => {
                    // SAFETY: workers use only their own destination, never null.
                    unsafe { Host_RemoveGIPFiles(dest.as_ptr()) };
                    0
                }
                // SAFETY: the snapshot owns both complete strings through copy.
                Action::CopyOut => unsafe { copy_gips(sd.userdir.as_ptr(), dest.as_ptr()) },
                Action::InfoPath => (!join(&mut path, &[dest.to_bytes(), b"/info.dat"])) as i32,
                // SAFETY: successful join terminated the path; the owner is closed.
                Action::OpenWrite => unsafe { file.open(path.as_ptr(), true) },
                // SAFETY: only a successful open enters Write.
                Action::Write => unsafe { finish_info(&mut file, data, 1) },
                Action::Done | Action::Failed => return slot.number,
                _ => unreachable!(),
            };
        }
    }

    /// # Safety
    /// `slot` is the exclusive current cursor, with its name readable during
    /// admission. The caller supplies the live input FILE for read steps.
    pub(super) unsafe fn slot_step_raw(slot: *mut Slot, f: *mut c_void) -> Action {
        // SAFETY: no aliases or callbacks into the caller during a transition.
        let s = unsafe { &mut *slot };
        let name = if matches!(s.action, Action::Begin | Action::GetName) && !s.name.is_null() {
            // SAFETY: only admission borrows the terminated command argument.
            Some(unsafe { CStr::from_ptr(s.name) }.to_bytes())
        } else { None };
        // SAFETY: the cursor protocol requests reads only while info.dat is open.
        let mut file = unsafe { File::new(f) };
        s.action = s.next(&mut file, name);
        s.action
    }

    #[cfg(all(not(test), feature = "sv_main_inv"))]
    pub(crate) mod commands {
        use super::*;
        use crate::vm_callback::VmResult;

        crate::vm_export!(Host_Savegame_f, Host_TrySavegame, save());
        crate::vm_export!(Host_Loadgame_f, Host_TryLoadgame, load());
        crate::vm_export!(Host_DeleteSave_f, Host_TryDeleteSave, delete());
        #[cfg(not(any(feature = "engine_storage", feature = "h2ded_target")))]
        crate::vm_export!(Host_SaveGameToName, Host_TrySaveGameToName,
            named(name: *const c_char, quiet: c_int) -> c_int);

        /// # Safety
        /// Execute on the host with the current command frame and server.
        unsafe fn save() -> VmResult<()> {
            // SAFETY: Save obtains the name from the command after validation.
            unsafe { run_slot(Kind::Save, ptr::null(), 0) }.map(drop)
        }
        /// # Safety
        /// Execute on the host with the current command frame and filesystem.
        unsafe fn load() -> VmResult<()> {
            // SAFETY: Load obtains the name after disconnecting.
            unsafe { run_slot(Kind::Load, ptr::null(), 0) }.map(drop)
        }
        /// # Safety
        /// Execute on the host with the current command frame and filesystem.
        unsafe fn delete() -> VmResult<()> {
            // SAFETY: Delete reads its argument only after checking argc.
            unsafe { run_slot(Kind::Delete, ptr::null(), 0) }.map(drop)
        }
        #[cfg(not(feature = "h2ded_target"))]
        /// # Safety
        /// The host owns the active server and keeps `name` null or a
        /// terminated immutable string through the entire nested save.
        pub(crate) unsafe fn named(name: *const c_char, quiet: c_int) -> VmResult<c_int> {
            // SAFETY: the caller supplies the name rather than a command frame.
            unsafe { run_slot(Kind::Named, name, quiet) }
        }
    }

    // The slot cursor and all scratch storage stay on this stack, including
    // across nested GIP operations. Checked callbacks unwind before Host_Error.
    #[cfg(all(not(test), feature = "sv_main_inv"))]
    /// # Safety
    /// Run on the host thread with initialized filesystem and command state,
    /// a live client array for active servers, and a stable named-save input.
    /// Checked calls must catch aborts below Rust; direct calls must return
    /// normally or terminate. No borrow of engine storage may span re-entry.
    unsafe fn run_slot(kind: Kind, name: *const c_char, quiet: c_int) -> crate::vm_callback::VmResult<c_int> {
        use crate::host_reentry::{load_level, save_level};
        #[cfg(not(feature = "h2ded_target"))]
        use crate::client_static::{cls, dedicated};
        use crate::server_client_h2::{current_skill, sv, sv_globals, svs, PRINT_NORMAL};
        use crate::sv_settings_h2::{info_mask, info_mask2};
        #[cfg(feature = "cmd")]
        use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
        #[cfg(feature = "cvar")]
        use crate::cvar::{Cvar_Set, Cvar_SetValue};
        use crate::fs_bases::MAKEPATH_USERDIR;
        #[cfg(feature = "quakefs")]
        use crate::quakefs::FS_MakePath_BUF;
        #[cfg(feature = "sys_unix")]
        use crate::sys_unix::{Sys_mkdir, Sys_unlink};
        #[cfg(feature = "sys_win")]
        use crate::sys_win::Sys_unlink;
        #[cfg(all(feature = "engine_storage", not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
        use crate::host_async::{Host_IsSaving, Host_WaitForSaveThread};
        #[cfg(all(not(feature = "engine_storage"), not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
        extern "C" {
            fn Host_IsSaving() -> c_int;
            fn Host_WaitForSaveThread();
        }
        #[cfg(all(feature = "strlcpy", not(feature = "h2ded_target")))]
        use crate::strlcpy::q_strlcpy;
        #[cfg(not(feature = "h2ded_target"))]
        extern "C" {
            #[cfg(not(feature = "engine_storage"))]
            fn Host_ClientIntermission() -> c_int;
            #[cfg(not(feature = "engine_storage"))]
            fn CL_Disconnect();
            #[cfg(not(feature = "engine_storage"))]
            fn CL_EstablishConnection(name: *const c_char);
            #[cfg(not(feature = "engine_storage"))]
            fn Host_Reconnect_f();
            #[cfg(not(feature = "strlcpy"))]
            fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
            fn Key_SetDest(dest: c_int);
            fn SB_SetSelectedArtifact(id: c_int);
        }
        extern "C" {
            #[cfg(not(feature = "cmd"))]
            static mut cmd_source: c_int;
            fn q_snprintf(buf: *mut c_char, len: usize, fmt: *const c_char, ...) -> c_int;
            fn EDICT_NUM(index: c_int) -> *mut u8;
            fn CON_Printf(flags: u32, fmt: *const c_char, ...);
            #[cfg(not(feature = "cmd"))]
            fn Cmd_Argc() -> c_int;
            #[cfg(not(feature = "quakefs"))]
            fn FS_MakePath_BUF(base: c_int, error: *mut c_int, buf: *mut c_char, size: usize, name: *const c_char) -> *mut c_char;
            #[cfg(not(feature = "sys_unix"))]
            fn Sys_mkdir(path: *const c_char, crash: c_int) -> c_int;
            #[cfg(not(any(feature = "sys_unix", feature = "sys_win")))]
            fn Sys_unlink(path: *const c_char) -> c_int;
            #[cfg(not(feature = "cmd"))]
            fn Cmd_Argv(index: c_int) -> *const c_char;
            #[cfg(not(feature = "cvar"))]
            fn Cvar_Set(name: *const c_char, value: *const c_char);
            #[cfg(not(feature = "cvar"))]
            fn Cvar_SetValue(name: *const c_char, value: f32);
        }
        #[cfg(not(feature = "cmd"))]
        const SRC_COMMAND: i32 = 1;
        // SAFETY: zero selects Begin/Save and initializes all scalar fields.
        let mut s: Slot = unsafe { core::mem::zeroed() };
        s.kind = kind;
        s.name = name;
        s.quiet = quiet;
        s.client = i32::from(!cfg!(feature = "h2ded_target"));
        // SAFETY: read host-owned command and server scalars before callbacks.
        (s.answer, s.limit) = unsafe { (i32::from(cmd_source == SRC_COMMAND), svs.maxclients) };
        #[cfg(all(not(feature = "h2ded_target"), feature = "engine_storage"))]
        // SAFETY: the listen host owns current client state.
        { s.number = unsafe { crate::cl_storage::cl.intermission }; }
        #[cfg(not(any(feature = "h2ded_target", feature = "engine_storage")))]
        // SAFETY: the isolated host supplies the corresponding client query.
        { s.number = unsafe { Host_ClientIntermission() }; }
        let caller = match kind {
            Kind::Load => c"Host_Loadgame_f",
            _ if s.client != 0 => c"Host_SaveGameToName",
            _ => c"Host_Savegame_f",
        };
        let mut dir: Path = [0; PATH_MAX];
        let mut path: Path = [0; PATH_MAX];
        // SAFETY: Snapshot is POD with only numeric fields and arrays.
        let mut data: Snapshot = unsafe { core::mem::zeroed() };
        let mut stream = Stream::closed();
        loop {
            // SAFETY: the cursor borrows the local stream only for one step;
            // command arguments are consumed before any re-entrant load.
            let action = unsafe { slot_step_raw(&mut s, stream.raw()) };
            match action {
                Action::Command => {
                    // SAFETY: command and server belong to the current host.
                    (s.answer, s.limit) = unsafe { (Cmd_Argc(), sv.active) };
                }
                Action::Usage => {
                    let usage = match s.kind {
                        Kind::Load => c"load <savename> : load a game\n",
                        Kind::Delete => c"deletesave <savename> : delete a saved game\n",
                        _ => c"save <savename> : save a game\n",
                    };
                    // SAFETY: usage is a literal without conversions.
                    unsafe { CON_Printf(PRINT_NORMAL, usage.as_ptr()) };
                }
                Action::Inactive => {
                    let text = if s.client != 0 { c"Not playing a local game.\n" } else { c"Server not active\n" };
                    // SAFETY: both diagnostics are literals without conversions.
                    unsafe { CON_Printf(PRINT_NORMAL, text.as_ptr()) };
                }
                // SAFETY: these fixed diagnostics need no variadic arguments.
                Action::Intermission => unsafe { CON_Printf(PRINT_NORMAL, c"Can't save in intermission.\n".as_ptr()) },
                // SAFETY: literal, no conversions.
                Action::Invalid => unsafe { CON_Printf(PRINT_NORMAL, c"Invalid save name.\n".as_ptr()) },
                // SAFETY: literal, no conversions.
                Action::Dead => unsafe { CON_Printf(PRINT_NORMAL, c"Can't savegame with a dead player\n".as_ptr()) },
                #[cfg(not(feature = "h2ded_target"))]
                // SAFETY: the host switches to the game destination after disconnect.
                Action::GameKeys => unsafe { Key_SetDest(0) },
                #[cfg(not(feature = "h2ded_target"))]
                // SAFETY: the host returns to the console on a failed load.
                Action::Console => unsafe { Key_SetDest(1) },
                #[cfg(not(feature = "h2ded_target"))]
                // SAFETY: the listen host consumes the parsed artifact id by value.
                Action::Artifact => unsafe { SB_SetSelectedArtifact(s.number) },
                // SAFETY: the active server passed admission; data is unsubmitted.
                Action::Snapshot => unsafe { snapshot(&mut data) },
                #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
                Action::Saving => {
                    #[cfg(feature = "engine_storage")]
                    { s.answer = Host_IsSaving(); }
                    #[cfg(not(feature = "engine_storage"))]
                    // SAFETY: the fixture supplies the synchronous worker query.
                    { s.answer = unsafe { Host_IsSaving() }; }
                }
                #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
                Action::Wait => {
                    // SAFETY: host-only wait; no borrowed live server state.
                    unsafe {
                        CON_Printf(PRINT_NORMAL, c"Save: waiting for previous save to finish...\n".as_ptr());
                        Host_WaitForSaveThread();
                    }
                }
                Action::LongPath => {
                    // SAFETY: caller is a terminated literal for %s.
                    unsafe { CON_Printf(PRINT_NORMAL, c"%s: save directory name too long\n".as_ptr(), caller.as_ptr()) };
                }
                // SAFETY: literal, no conversions.
                Action::MkdirFailed => unsafe { CON_Printf(PRINT_NORMAL, c"Unable to create save directory\n".as_ptr()) },
                // SAFETY: the directory was successfully constructed for %s.
                Action::Announce => unsafe { CON_Printf(PRINT_NORMAL, c"Saving game to %s...\n".as_ptr(), dir.as_ptr()) },
                // SAFETY: the directory was successfully constructed for %s.
                Action::Loading => unsafe { CON_Printf(PRINT_NORMAL, c"Loading game from %s...\n".as_ptr(), dir.as_ptr()) },
                // SAFETY: the failed open used this complete local path.
                Action::CannotWrite => unsafe { CON_Printf(PRINT_NORMAL, c"Host_Savegame_f: Unable to open %s for writing!\n".as_ptr(), path.as_ptr()) },
                Action::Directory => {
                    // SAFETY: s.name is the current argument or the caller's
                    // named input. The two local outputs are disjoint.
                    unsafe { FS_MakePath_BUF(MAKEPATH_USERDIR, &mut s.answer, dir.as_mut_ptr(), PATH_MAX, s.name) };
                    if s.answer == 0 && s.client != 0 && matches!(s.kind, Kind::Save | Kind::Named) {
                        // A worker must never purge a truncated slot name. Capture both
                        // paths before creating the directory or submitting the job.
                        // SAFETY: successful path construction and the userdir
                        // getter provide terminated strings for immediate capture.
                        let (dest, user) = unsafe {
                            (CStr::from_ptr(dir.as_ptr()), CStr::from_ptr(FS_GetUserdir()))
                        };
                        s.answer = i32::from(!codec::paths(
                            &mut data, dest.to_bytes_with_nul(), user.to_bytes_with_nul(),
                        ));
                    }
                }
                // SAFETY: only a complete directory reaches Mkdir.
                Action::Mkdir => s.answer = unsafe { Sys_mkdir(dir.as_ptr(), 0) },
                Action::UnlinkClients => {
                    let mut error = 0;
                    // SAFETY: the bounded host path builder fills local scratch.
                    unsafe { FS_MakePath_BUF(MAKEPATH_USERDIR, &mut error, path.as_mut_ptr(), PATH_MAX, c"clients.gip".as_ptr()) };
                    if error == 0 {
                        // SAFETY: never unlink a truncated name.
                        unsafe { Sys_unlink(path.as_ptr()) };
                    }
                }
                #[cfg(not(feature = "h2ded_target"))]
                // SAFETY: submission copies the complete job or commits inline.
                Action::Submit => unsafe { submit_save(&data) },
                // SAFETY: the host owns the validated, terminated directory.
                Action::RemoveSlot => unsafe { Host_DeleteSave(dir.as_ptr()) },
                // SAFETY: synchronous purge of the complete slot path.
                Action::CleanSlot => unsafe { Host_RemoveGIPFiles(dir.as_ptr()) },
                // SAFETY: both paths are stable during synchronous copies.
                Action::CopyIn => s.answer = unsafe { copy_gips(dir.as_ptr(), FS_GetUserdir()) },
                // SAFETY: the dedicated host needs no asynchronous handoff.
                Action::CopyOut => s.answer = unsafe { copy_gips(FS_GetUserdir(), dir.as_ptr()) },
                Action::InfoPath => {
                    // SAFETY: Directory succeeded before InfoPath.
                    let root = unsafe { CStr::from_ptr(dir.as_ptr()) };
                    s.answer = (!join(&mut path, &[root.to_bytes(), b"/info.dat"])) as i32;
                }
                Action::OpenRead | Action::OpenWrite => {
                    // SAFETY: InfoPath succeeded and this cursor owns no other FILE.
                    s.answer = unsafe { stream.open(path.as_ptr(), matches!(action, Action::OpenWrite)) };
                }
                // SAFETY: Write follows successful open and snapshot capture.
                Action::Write => s.answer = unsafe { finish_info(&mut stream, &data, s.client) },
                Action::Close => { stream.close(); }
                Action::GetName => {
                    // SAFETY: Command checked argc, and Load has disconnected.
                    (s.name, s.limit) = unsafe { (Cmd_Argv(1), svs.maxclients) };
                }
                Action::Health => {
                    // SAFETY: the cursor visits [0,maxclients); only active
                    // clients have an edict. No callback runs in this scan.
                    unsafe {
                        let player = svs.clients.add(s.index as usize);
                        s.answer = (*player).active;
                        if s.answer != 0 { s.value = (*(*player).edict).v.health; }
                    }
                }
                Action::SetSkill => {
                    // SAFETY: publish skill before the cvar callback, with no
                    // live borrow of host storage during that callback.
                    unsafe {
                        current_skill = s.number;
                        Cvar_SetValue(c"skill".as_ptr(), s.number as f32);
                    }
                }
                Action::Reset => {
                    // SAFETY: the cursor selects a static cvar name; reload
                    // host values only after the setter has returned.
                    unsafe {
                        Cvar_Set(s.cvar, c"0".as_ptr());
                        s.limit = svs.maxclientslimit;
                        s.masks = [info_mask, info_mask2];
                    }
                }
                // SAFETY: the cursor clamped the count to the host allocation.
                Action::SetClients => unsafe { svs.maxclients = s.number },
                Action::SetMode => {
                    // SAFETY: static name, scalar value, then fresh mask reads.
                    unsafe {
                        Cvar_SetValue(s.cvar, s.value);
                        s.masks = [info_mask, info_mask2];
                    }
                }
                // SAFETY: these globals are host-thread owned.
                Action::Masks => unsafe { [info_mask, info_mask2] = s.masks },
                // SAFETY: null selects the host's current user directory.
                Action::ClearHub | Action::ClearAgain => unsafe { Host_RemoveGIPFiles(ptr::null()) },
                // SAFETY: the GIP load succeeded and has released its cursor.
                Action::SpawnParms => unsafe { crate::sv_main_inv::SV_SaveSpawnparms() },
                Action::RestoreClass => {
                    // SAFETY: a successful load has installed client edict 1.
                    let class = unsafe { (*EDICT_NUM(1).cast::<crate::edict_h2::Edict>()).v.playerclass };
                    #[cfg(not(feature = "h2ded_target"))]
                    // SAFETY: no edict borrow survives this setter.
                    unsafe { Cvar_SetValue(c"_cl_playerclass".as_ptr(), class) };
                    // SAFETY: reacquire client and optional VM field after callbacks.
                    unsafe {
                        if !sv_globals.cl_playerclass.is_null() { *sv_globals.cl_playerclass = class; }
                        (*svs.clients).playerclass = class;
                    }
                }
                Action::Pause => {
                    // SAFETY: only this host thread updates the loaded map.
                    unsafe {
                        sv.loadgame = 1;
                        sv.paused = 1;
                    }
                }
                // SAFETY: save admission established the active host state.
                Action::SaveLevel => s.answer = i32::from(!unsafe { save_level(0) }?),
                // SAFETY: the cursor owns a terminated map; mode 2 needs no spot.
                Action::LoadLevel => s.answer = i32::from(!unsafe { load_level(s.map.as_ptr(), ptr::null(), 2) }?),
                #[cfg(not(feature = "h2ded_target"))]
                Action::Remember => {
                    // SAFETY: refetch the load argument after map re-entry.
                    // The save input remains live; lastsave is a full Path.
                    unsafe {
                        let slot = if kind == Kind::Load { Cmd_Argv(1) } else { s.name };
                        q_strlcpy((&raw mut sv.map.lastsave).cast(), slot, PATH_MAX);
                        s.answer = i32::from(!dedicated());
                    }
                }
                #[cfg(not(feature = "h2ded_target"))]
                Action::Disconnect => {
                    // SAFETY: stop playback before disconnecting the local client.
                    unsafe { cls.demonum = -1 };
                    #[cfg(feature = "engine_storage")]
                    // SAFETY: no borrowed client or map state spans disconnect.
                    unsafe { crate::host_client_commands::disconnect() }?;
                    #[cfg(not(feature = "engine_storage"))]
                    // SAFETY: isolated driver catches cancellation at this call.
                    unsafe { crate::vm_callback::invoke(CL_Disconnect) }?;
                    #[cfg(not(target_arch = "wasm32"))]
                    // SAFETY: only the host waits before replacing the hub.
                    unsafe { Host_WaitForSaveThread() };
                }
                #[cfg(not(feature = "h2ded_target"))]
                Action::Connect => {
                    #[cfg(feature = "engine_storage")]
                    // SAFETY: host-thread reconnect after load; no map borrows.
                    unsafe { crate::host_client_commands::connect_local() }?;
                    #[cfg(not(feature = "engine_storage"))]
                    // SAFETY: the fixture's synchronous client receives a literal.
                    unsafe {
                        CL_EstablishConnection(c"local".as_ptr());
                        Host_Reconnect_f();
                    }
                }
                Action::Done => return Ok(1),
                Action::Failed => return Ok(0),
                Action::SaveFailed | Action::Overflow | Action::Missing | Action::BadVersion
                | Action::Truncated | Action::CopyFailed => {
                    let mut message = [0; 128];
                    stream.close();
                    let fmt = match action {
                        Action::SaveFailed => c"%s: The game could not be saved properly!",
                        Action::Overflow => c"%s: %d: string buffer overflow!",
                        Action::Missing => c"%s: ERROR: couldn't open savefile",
                        Action::BadVersion => c"Savegame is version %i, not %i",
                        Action::Truncated => c"%s: ERROR: truncated savefile",
                        Action::CopyFailed => c"%s: The game could not be loaded properly!",
                        _ => unreachable!(),
                    };
                    // SAFETY: the version format consumes two ints; the other
                    // formats use the caller string and optionally a line int.
                    unsafe {
                        if matches!(action, Action::BadVersion) {
                            q_snprintf(message.as_mut_ptr(), message.len(), fmt.as_ptr(), s.version, VERSION);
                        } else {
                            q_snprintf(message.as_mut_ptr(), message.len(), fmt.as_ptr(), caller.as_ptr(), line!() as i32);
                        }
                    }
                    // SAFETY: stream closed; host copies the terminated message
                    // before cancellation propagates to the command driver.
                    unsafe { crate::vm_callback::host_error(message.as_ptr()) }?;
                    unreachable!();
                }
                _ => unreachable!(),
            }
        }
    }

    /// # Safety
    /// Supply the stream selected by the current phase (null outside I/O).
    /// For Header, `block` and `name` are C strings and `styles` points to
    /// 256 nullable strings. For block reads, `block` is exclusive BLOCK-byte
    /// scratch. All loans end before the next host callback.
    pub(super) unsafe fn step_gip(g: &mut Gip, f: *mut c_void, block: *mut c_char,
                                  name: *const c_char, styles: *const *const c_char) -> Phase {
        g.phase = g.next(&mut File { f, block, name, styles });
        g.phase
    }
}
