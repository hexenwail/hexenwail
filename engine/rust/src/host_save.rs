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

fn comment(level: &[u8], date: &[u8]) -> [u8; COMMENT + 1] {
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
pub(crate) fn reentry_delta(mode: i32, time: f64, old_time: f64) -> f32 {
    if mode == 3 { 0.0 } else { (time - old_time) as f32 }
}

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
unsafe fn submit_save(data: *const Snapshot) {
    extern "C" { fn CON_Printf(flags: u32, fmt: *const c_char, ...); }
    let warning = match stream::commit_save(data) {
        1 => c"Warning: save copy failed.\n",
        3 => c"Warning: could not write info.dat.\n",
        4 => c"Warning: save write error.\n",
        _ => return,
    };
    CON_Printf(0, warning.as_ptr());
}

#[cfg(not(test))]
#[cfg(all(feature = "engine_storage", not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
use crate::host_async::submit_save;

mod stream {
    use super::*;
    use core::{ptr, slice};

    extern "C" {
        fn fprintf(f: *mut c_void, fmt: *const c_char, ...) -> c_int;
        fn fscanf(f: *mut c_void, fmt: *const c_char, ...) -> c_int;
        fn fgetc(f: *mut c_void) -> c_int;
        fn feof(f: *mut c_void) -> c_int;
    }

    pub(super) struct File {
        f: *mut c_void,
        block: *mut c_char,
        name: *const c_char,
        styles: *const *const c_char,
    }

    impl File {
        fn new(f: *mut c_void) -> Self {
            Self { f, block: ptr::null_mut(), name: ptr::null(), styles: ptr::null() }
        }

        fn scan(&self, fmt: &CStr) -> Option<i32> {
            let mut n = 0;
            (unsafe { fscanf(self.f, fmt.as_ptr(), &mut n as *mut i32) } == 1).then_some(n)
        }

        pub(super) fn version(&self) -> i32 { self.scan(c"%i\n").unwrap_or(-1) }
        pub(super) fn decimal(&self) -> Option<i32> { self.scan(c"%d\n") }
        pub(super) fn skip_comment(&self) { unsafe { fscanf(self.f, c"%*32767s\n".as_ptr()); } }
        pub(super) fn float(&self) -> Option<f32> {
            let mut n = 0.0;
            (unsafe { fscanf(self.f, c"%f\n".as_ptr(), &mut n as *mut f32) } == 1).then_some(n)
        }
        pub(super) fn map(&self, map: &mut [c_char; 64]) -> bool {
            unsafe { fscanf(self.f, c"%63s\n".as_ptr(), map.as_mut_ptr()) == 1 }
        }
        pub(super) fn masks(&self, masks: &mut [u32; 2]) {
            for n in masks { unsafe { fscanf(self.f, c"%u\n".as_ptr(), n as *mut u32); } }
        }
        pub(super) fn integer(&self, n: i32) { unsafe { fprintf(self.f, c"%i\n".as_ptr(), n); } }
        fn real(&self, n: f64) { unsafe { fprintf(self.f, c"%f\n".as_ptr(), n); } }
        unsafe fn string(&self, s: *const c_char) { fprintf(self.f, c"%s\n".as_ptr(), s); }

        pub(super) fn write_header(&self, skill: f32, time: f64) {
            unsafe {
                self.string(self.block);
                self.real(skill.into());
                self.string(self.name);
                self.real(time);
                for &style in slice::from_raw_parts(self.styles, 256) {
                    self.string(if style.is_null() { c"m".as_ptr() } else { style });
                }
            }
        }

        pub(super) fn block(&self, number: &mut i32) -> Phase {
            unsafe {
                if feof(self.f) != 0 { return Phase::Close; }
                if let Some(n) = self.scan(c"%i\n") { *number = n; }
                let mut len = 0;
                while len < BLOCK - 1 {
                    let c = fgetc(self.f);
                    if c <= 0 { break; }
                    *self.block.add(len) = c as c_char;
                    len += 1;
                    if c == b'}' as i32 { break; }
                }
                if len == BLOCK - 1 { return Phase::BlockOverflow; }
                *self.block.add(len) = 0;
                Phase::Token
            }
        }
    }

    #[cfg(not(test))]
    #[cfg(feature = "sv_main_inv")]
    pub(super) unsafe fn make_comment(out: *mut [u8; COMMENT + 1]) {
        extern "C" { fn Sys_DateTimeString(buf: *mut c_char) -> *mut c_char; }
        let mut date = [0; 20];
        let level = crate::sv_main_inv::SV_GetLevelname();
        Sys_DateTimeString(date.as_mut_ptr());
        save_comment(out, level, date.as_ptr());
    }

    // Capture on the simulation thread. The worker must never follow pointers
    // back into a live server, even when a map change immediately follows.
    #[cfg(not(test))]
    #[cfg(feature = "sv_main_inv")]
    unsafe fn snapshot(data: *mut Snapshot) {
        use crate::server_client_h2::{current_skill, sv, svs};
        use crate::sv_settings_h2::{coop, deathmatch, info_mask, info_mask2};
        #[cfg(feature = "engine_storage")]
        use crate::host_rules::{randomclass, teamplay};
        #[cfg(not(feature = "engine_storage"))]
        extern "C" {
            static mut randomclass: crate::cvar::CvarC;
            static mut teamplay: crate::cvar::CvarC;
        }
        let sd = &mut *data;
        #[cfg(feature = "h2ded_target")]
        let (class, artifact) = (1.0, 0);
        #[cfg(not(feature = "h2ded_target"))]
        let (class, artifact) = {
            extern "C" {
                static cl_playerclass: crate::cvar::CvarC;
                fn SB_GetSelectedArtifact() -> c_int;
            }
            (cl_playerclass.value, SB_GetSelectedArtifact())
        };
        sd.version = VERSION;
        make_comment((&raw mut sd.comment).cast());
        sd.spawn = (*svs.clients).spawn_parms;
        sd.skill = current_skill;
        sd.map = sv.name;
        sd.time = if cfg!(feature = "h2ded_target") { sv.time } else { f64::from(sv.time as f32) };
        sd.clients = svs.maxclients;
        sd.modes = [deathmatch.value, coop.value, teamplay.value, randomclass.value, class];
        sd.masks = [info_mask, info_mask2];
        sd.artifact = artifact;
    }

    pub(super) unsafe fn save_comment(out: *mut [u8; COMMENT + 1], level: *const c_char, date: *const c_char) {
        out.write(comment(CStr::from_ptr(level).to_bytes(), CStr::from_ptr(date).to_bytes()));
    }

    #[no_mangle]
    pub unsafe extern "C" fn Host_ReadSaveTitle(f: *mut c_void, title: *mut u8, scratch: *mut c_char) -> i32 {
        if File::new(f).version() != VERSION { return 0; }
        fscanf(f, c"%79s\n".as_ptr(), scratch);
        let name = CStr::from_ptr(scratch).to_bytes();
        let len = name.len().min(COMMENT);
        for (i, &c) in name[..len].iter().enumerate() {
            *title.add(i) = if c == b'_' { b' ' } else { c };
        }
        *title.add(len) = 0;
        1
    }

    pub(super) unsafe fn save_info(f: *mut c_void, data: *const Snapshot, client: i32) {
        let file = File::new(f);
        let sd = &*data;
        file.integer(sd.version);
        file.string(sd.comment.as_ptr());
        for &v in &sd.spawn { file.real(v.into()); }
        file.integer(sd.skill);
        file.string(sd.map.as_ptr());
        file.real(sd.time);
        file.integer(sd.clients);
        for &v in &sd.modes { file.real(v.into()); }
        for &mask in &sd.masks { fprintf(f, c"%u\n".as_ptr(), mask); }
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
    unsafe fn copy_gips(source: *const c_char, dest: *const c_char) -> c_int {
        Host_CopyFiles(source, c"*.gip".as_ptr(), dest)
    }

    #[cfg(not(test))]
    unsafe fn finish_info(file: &mut *mut c_void, data: *const Snapshot, client: i32) -> i32 {
        let f = core::mem::replace(file, ptr::null_mut());
        save_info(f, data, client);
        let error = ferror(f);
        let closed = fclose(f);
        (error != 0 || closed != 0) as i32
    }

    // The worker borrows the submitted snapshot, never the active server.
    // The standalone host replay supplies its own filesystem and copy events.
    #[cfg(not(test))]
    #[cfg(not(feature = "h2ded_target"))]
    pub(crate) unsafe fn commit_save(data: *const Snapshot) -> c_int {
        let sd = &*data;
        let dest = sd.destination.as_ptr();
        let mut path = [0; PATH_MAX];
        let mut file = ptr::null_mut();
        // Zero selects Begin and clears the status, as in the host cursor.
        let mut slot: Slot = core::mem::zeroed();
        slot.kind = Kind::Commit;
        slot.client = 1;
        loop {
            slot.action = slot.next(&mut File::new(file), None);
            slot.answer = match slot.action {
                Action::CleanSlot => { Host_RemoveGIPFiles(dest); 0 }
                Action::CopyOut => copy_gips(sd.userdir.as_ptr(), dest),
                Action::InfoPath => (!join(&mut path, &[CStr::from_ptr(dest).to_bytes(), b"/info.dat"])) as i32,
                Action::OpenWrite => {
                    file = Sys_fopen(path.as_ptr(), c"w".as_ptr());
                    (!file.is_null()) as i32
                }
                Action::Write => finish_info(&mut file, data, 1),
                Action::Done | Action::Failed => return slot.number,
                _ => unreachable!(),
            };
        }
    }

    pub(super) unsafe fn slot_step_raw(slot: *mut Slot, f: *mut c_void) -> Action {
        let s = &mut *slot;
        let name = if matches!(s.action, Action::Begin | Action::GetName) && !s.name.is_null() {
            Some(CStr::from_ptr(s.name).to_bytes())
        } else { None };
        s.action = s.next(&mut File::new(f), name);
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

        unsafe fn save() -> VmResult<()> { run_slot(Kind::Save, ptr::null(), 0).map(drop) }
        unsafe fn load() -> VmResult<()> { run_slot(Kind::Load, ptr::null(), 0).map(drop) }
        unsafe fn delete() -> VmResult<()> { run_slot(Kind::Delete, ptr::null(), 0).map(drop) }
        #[cfg(not(feature = "h2ded_target"))]
        pub(crate) unsafe fn named(name: *const c_char, quiet: c_int) -> VmResult<c_int> {
            run_slot(Kind::Named, name, quiet)
        }
    }

    // The slot cursor and all scratch storage stay on this stack, including
    // across nested GIP operations. Checked callbacks unwind before Host_Error.
    #[cfg(all(not(test), feature = "sv_main_inv"))]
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
        let mut s: Slot = core::mem::zeroed();
        s.kind = kind;
        s.name = name;
        s.quiet = quiet;
        s.client = i32::from(!cfg!(feature = "h2ded_target"));
        s.answer = i32::from(cmd_source == SRC_COMMAND);
        s.limit = svs.maxclients;
        #[cfg(all(not(feature = "h2ded_target"), feature = "engine_storage"))]
        { s.number = crate::cl_storage::cl.intermission; }
        #[cfg(not(any(feature = "h2ded_target", feature = "engine_storage")))]
        { s.number = Host_ClientIntermission(); }
        let caller = match kind {
            Kind::Load => c"Host_Loadgame_f",
            _ if s.client != 0 => c"Host_SaveGameToName",
            _ => c"Host_Savegame_f",
        };
        let mut dir: Path = [0; PATH_MAX];
        let mut path: Path = [0; PATH_MAX];
        let mut data: Snapshot = core::mem::zeroed();
        let mut stream = ptr::null_mut();
        loop {
            let action = slot_step_raw(&mut s, stream);
            match action {
                Action::Command => {
                    s.answer = Cmd_Argc();
                    s.limit = sv.active;
                }
                Action::Usage => {
                    let usage = match s.kind {
                        Kind::Load => c"load <savename> : load a game\n",
                        Kind::Delete => c"deletesave <savename> : delete a saved game\n",
                        _ => c"save <savename> : save a game\n",
                    };
                    CON_Printf(PRINT_NORMAL, usage.as_ptr());
                }
                Action::Inactive => {
                    let text = if s.client != 0 { c"Not playing a local game.\n" } else { c"Server not active\n" };
                    CON_Printf(PRINT_NORMAL, text.as_ptr());
                }
                Action::Intermission => CON_Printf(PRINT_NORMAL, c"Can't save in intermission.\n".as_ptr()),
                Action::Invalid => CON_Printf(PRINT_NORMAL, c"Invalid save name.\n".as_ptr()),
                Action::Dead => CON_Printf(PRINT_NORMAL, c"Can't savegame with a dead player\n".as_ptr()),
                #[cfg(not(feature = "h2ded_target"))]
                Action::GameKeys => Key_SetDest(0),
                #[cfg(not(feature = "h2ded_target"))]
                Action::Console => Key_SetDest(1),
                #[cfg(not(feature = "h2ded_target"))]
                Action::Artifact => SB_SetSelectedArtifact(s.number),
                Action::Snapshot => snapshot(&mut data),
                #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
                Action::Saving => s.answer = Host_IsSaving(),
                #[cfg(not(any(feature = "h2ded_target", target_arch = "wasm32")))]
                Action::Wait => {
                    CON_Printf(PRINT_NORMAL, c"Save: waiting for previous save to finish...\n".as_ptr());
                    Host_WaitForSaveThread();
                }
                Action::LongPath => {
                    CON_Printf(PRINT_NORMAL, c"%s: save directory name too long\n".as_ptr(), caller.as_ptr());
                }
                Action::MkdirFailed => CON_Printf(PRINT_NORMAL, c"Unable to create save directory\n".as_ptr()),
                Action::Announce => CON_Printf(PRINT_NORMAL, c"Saving game to %s...\n".as_ptr(), dir.as_ptr()),
                Action::Loading => CON_Printf(PRINT_NORMAL, c"Loading game from %s...\n".as_ptr(), dir.as_ptr()),
                Action::CannotWrite => CON_Printf(PRINT_NORMAL, c"Host_Savegame_f: Unable to open %s for writing!\n".as_ptr(), path.as_ptr()),
                Action::Directory => {
                    FS_MakePath_BUF(MAKEPATH_USERDIR, &mut s.answer, dir.as_mut_ptr(), PATH_MAX, s.name);
                    if s.answer == 0 && s.client != 0 && matches!(s.kind, Kind::Save | Kind::Named) {
                        // A worker must never purge a truncated slot name. Capture both
                        // paths before creating the directory or submitting the job.
                        let sd = &mut data;
                        let dest = CStr::from_ptr(dir.as_ptr()).to_bytes_with_nul();
                        let user = CStr::from_ptr(FS_GetUserdir()).to_bytes_with_nul();
                        if dest.len() > sd.destination.len() || user.len() > sd.userdir.len() {
                            s.answer = 1;
                        } else {
                            ptr::copy_nonoverlapping(dest.as_ptr().cast(), sd.destination.as_mut_ptr(), dest.len());
                            ptr::copy_nonoverlapping(user.as_ptr().cast(), sd.userdir.as_mut_ptr(), user.len());
                        }
                    }
                }
                Action::Mkdir => s.answer = Sys_mkdir(dir.as_ptr(), 0),
                Action::UnlinkClients => {
                    let mut error = 0;
                    FS_MakePath_BUF(MAKEPATH_USERDIR, &mut error, path.as_mut_ptr(), PATH_MAX, c"clients.gip".as_ptr());
                    if error == 0 { Sys_unlink(path.as_ptr()); }
                }
                #[cfg(not(feature = "h2ded_target"))]
                Action::Submit => submit_save(&data),
                Action::RemoveSlot => Host_DeleteSave(dir.as_ptr()),
                Action::CleanSlot => Host_RemoveGIPFiles(dir.as_ptr()),
                Action::CopyIn => s.answer = copy_gips(dir.as_ptr(), FS_GetUserdir()),
                Action::CopyOut => s.answer = copy_gips(FS_GetUserdir(), dir.as_ptr()),
                Action::InfoPath => {
                    s.answer = (!join(&mut path, &[CStr::from_ptr(dir.as_ptr()).to_bytes(), b"/info.dat"])) as i32;
                }
                Action::OpenRead | Action::OpenWrite => {
                    let mode = if matches!(action, Action::OpenRead) { c"r" } else { c"w" };
                    stream = Sys_fopen(path.as_ptr(), mode.as_ptr());
                    s.answer = (!stream.is_null()) as i32;
                }
                Action::Write => s.answer = finish_info(&mut stream, &data, s.client),
                Action::Close => { fclose(stream); stream = ptr::null_mut(); }
                Action::GetName => {
                    s.name = Cmd_Argv(1);
                    s.limit = svs.maxclients;
                }
                Action::Health => {
                    let player = svs.clients.add(s.index as usize);
                    s.answer = (*player).active;
                    if s.answer != 0 { s.value = (*(*player).edict).v.health; }
                }
                Action::SetSkill => {
                    current_skill = s.number;
                    Cvar_SetValue(c"skill".as_ptr(), current_skill as f32);
                }
                Action::Reset => {
                    Cvar_Set(s.cvar, c"0".as_ptr());
                    s.limit = svs.maxclientslimit;
                    s.masks = [info_mask, info_mask2];
                }
                Action::SetClients => svs.maxclients = s.number,
                Action::SetMode => {
                    Cvar_SetValue(s.cvar, s.value);
                    s.masks = [info_mask, info_mask2];
                }
                Action::Masks => [info_mask, info_mask2] = s.masks,
                Action::ClearHub | Action::ClearAgain => crate::host_copy::Host_RemoveGIPFiles(ptr::null()),
                Action::SpawnParms => crate::sv_main_inv::SV_SaveSpawnparms(),
                Action::RestoreClass => {
                    let class = (*EDICT_NUM(1).cast::<crate::edict_h2::Edict>()).v.playerclass;
                    #[cfg(not(feature = "h2ded_target"))]
                    Cvar_SetValue(c"_cl_playerclass".as_ptr(), class);
                    if !sv_globals.cl_playerclass.is_null() { *sv_globals.cl_playerclass = class; }
                    (*svs.clients).playerclass = class;
                }
                Action::Pause => {
                    sv.loadgame = 1;
                    sv.paused = 1;
                }
                Action::SaveLevel => s.answer = i32::from(!save_level(0)?),
                Action::LoadLevel => s.answer = i32::from(!load_level(s.map.as_ptr(), ptr::null(), 2)?),
                #[cfg(not(feature = "h2ded_target"))]
                Action::Remember => {
                    let slot = if kind == Kind::Load { Cmd_Argv(1) } else { s.name };
                    q_strlcpy((&raw mut sv.map.lastsave).cast(), slot, PATH_MAX);
                    s.answer = i32::from(!dedicated());
                }
                #[cfg(not(feature = "h2ded_target"))]
                Action::Disconnect => {
                    cls.demonum = -1;
                    #[cfg(feature = "engine_storage")]
                    crate::host_client_commands::disconnect()?;
                    #[cfg(not(feature = "engine_storage"))]
                    crate::vm_callback::invoke(CL_Disconnect)?;
                    #[cfg(not(target_arch = "wasm32"))]
                    Host_WaitForSaveThread();
                }
                #[cfg(not(feature = "h2ded_target"))]
                Action::Connect => {
                    #[cfg(feature = "engine_storage")]
                    crate::host_client_commands::connect_local()?;
                    #[cfg(not(feature = "engine_storage"))]
                    {
                        CL_EstablishConnection(c"local".as_ptr());
                        Host_Reconnect_f();
                    }
                }
                Action::Done => return Ok(1),
                Action::Failed => return Ok(0),
                Action::SaveFailed | Action::Overflow | Action::Missing | Action::BadVersion
                | Action::Truncated | Action::CopyFailed => {
                    let mut message = [0; 128];
                    if matches!(action, Action::BadVersion | Action::Truncated) { fclose(stream); }
                    let fmt = match action {
                        Action::SaveFailed => c"%s: The game could not be saved properly!",
                        Action::Overflow => c"%s: %d: string buffer overflow!",
                        Action::Missing => c"%s: ERROR: couldn't open savefile",
                        Action::BadVersion => c"Savegame is version %i, not %i",
                        Action::Truncated => c"%s: ERROR: truncated savefile",
                        Action::CopyFailed => c"%s: The game could not be loaded properly!",
                        _ => unreachable!(),
                    };
                    if matches!(action, Action::BadVersion) {
                        q_snprintf(message.as_mut_ptr(), message.len(), fmt.as_ptr(), s.version, VERSION);
                    } else {
                        q_snprintf(message.as_mut_ptr(), message.len(), fmt.as_ptr(), caller.as_ptr(), line!() as i32);
                    }
                    crate::vm_callback::host_error(message.as_ptr())?;
                    unreachable!();
                }
                _ => unreachable!(),
            }
        }
    }

    pub(super) unsafe fn step_gip(g: &mut Gip, f: *mut c_void, block: *mut c_char,
                                  name: *const c_char, styles: *const *const c_char) -> Phase {
        g.phase = g.next(&mut File { f, block, name, styles });
        g.phase
    }
}
