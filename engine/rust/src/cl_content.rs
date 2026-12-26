// SPDX-License-Identifier: GPL-2.0-or-later
// Client model loading (gl_model.c and model.c).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// A load and its continuations live on the caller's stack. Only C owns the
// file, registry slot, hunk/cache addresses, renderer resources and callbacks.
// No engine call (including Cache_Check or a nested load) runs with a Rust
// frame live. A Host_Error discards the continuation before it can commit.

use core::ffi::{c_char, CStr};
use core::slice;

mod alias;
mod brush;
mod texture;

#[repr(C)]
pub struct Load {
    name: *const c_char,
    priority: *const c_char,
    data: *mut u8,
    len: usize,
    cursor: usize,
    gl: i32,
    crash: i32,
    enhanced: i32,
    alias: i32,
    hunk: i32,
    present: i32,
    placeholder: i32,
    have_world: i32,
    changed: i32,
    old_dirs: u32,
    dirs: u32,
    path_id: u32,
    candidate_id: u32,
    md5: i32,
    flags: i32,
    sync: i32,
}

#[repr(i32)]
#[derive(Clone, Copy)]
pub enum Action {
    Start,
    Cache,
    Read,
    Prepare,
    Placeholder,
    Alias,
    Sprite,
    Brush,
    World,
    Invalidate,
    Textures,
    Probe,
    Substitute,
    Inherit,
    Mesh,
    Present,
    Absent,
    Missing,
    Precache,
    Warn,
    Unsupported,
    BadMesh,
}

fn word(data: &[u8], offset: usize) -> Option<i32> {
    Some(i32::from_le_bytes(data.get(offset..offset + 4)?.try_into().ok()?))
}

impl Load {
    // Ignore unknown tokens, including overlong ones. Spaces *inside* a
    // comma-delimited field end its token, not start a new field.
    fn candidate(&mut self, priority: &[u8]) -> Action {
        while self.cursor < priority.len() {
            let tail = &priority[self.cursor..];
            let len = tail.iter().position(|&c| c == b',').unwrap_or(tail.len());
            self.cursor += len + 1;
            let mut words = tail[..len].split(|&c| c == b' ');
            let Some(token) = words.find(|s| !s.is_empty()) else {
                continue;
            };
            if token.eq_ignore_ascii_case(b"md5") {
                self.md5 = 1;
            } else if token.eq_ignore_ascii_case(b"md3") {
                self.md5 = 0;
            } else {
                continue;
            }
            return Action::Probe;
        }
        Action::Alias
    }

    fn dispatch(&mut self, name: &[u8], data: &[u8], priority: &[u8]) -> Action {
        if self.gl != 0 && name.ends_with(b".md5mesh") {
            self.md5 = 1;
            return Action::Mesh;
        }
        match data.get(..4) {
            Some(b"IDPO" | b"RAPO") => {
                // mdl_t and newmdl_t share this prefix. A short image must
                // go to the native alias reader, not bypass it via a sibling.
                let header_size = if data.starts_with(b"RAPO") { 88 } else { 84 };
                if self.enhanced == 1 && !priority.is_empty() && data.len() >= header_size {
                    self.sync = word(data, 72).unwrap();
                    self.flags = word(data, 76).unwrap();
                    self.candidate(priority)
                } else {
                    Action::Alias
                }
            }
            Some(b"IDP3") if self.gl == 0 => Action::Unsupported,
            Some(b"IDP3") => Action::Mesh,
            Some(b"IDSP") => Action::Sprite,
            _ if self.gl != 0 && self.have_world == 0
                && name.get(..5).is_some_and(|p| p.eq_ignore_ascii_case(b"maps/")) => Action::World,
            _ => Action::Brush,
        }
    }
}

// SAFETY: C supplies an initialized Load. The name and optional priority
// are live C strings; data is borrowed only on Prepare, before any reader
// can invalidate the temporary file buffer.
#[no_mangle]
pub unsafe extern "C" fn HW_ModelLoad(load: &mut Load, last: Action, ok: i32) -> Action {
    use Action::*;
    let priority = || {
        if load.priority.is_null() { &[][..] } else { CStr::from_ptr(load.priority).to_bytes() }
    };
    match last {
        Precache if ok == 0 && load.placeholder == 0 => Warn,
        Precache if ok == 0 => Absent,
        Start if load.alias != 0 && load.hunk == 0 => Cache,
        Start if load.present != 0 => Present,
        Cache if ok != 0 => Present,
        Start | Cache => Read,
        Read if !load.data.is_null() => Prepare,
        Read if load.placeholder != 0 => Placeholder,
        Read if load.crash != 0 => Missing,
        Read => Absent,
        Prepare => load.dispatch(
            CStr::from_ptr(load.name).to_bytes(),
            slice::from_raw_parts(load.data, load.len),
            priority(),
        ),
        Probe if ok != 0 && load.candidate_id >= load.path_id => Substitute,
        Substitute if ok != 0 => Inherit,
        // A bad candidate breaks the old inner loader-table loop only;
        // continue with the next token from the user's priority string.
        Probe | Substitute => load.candidate(priority()),
        Mesh if ok == 0 && load.crash != 0 => BadMesh,
        Mesh if ok == 0 => Absent,
        // IMG_MAP_MODELS and IMG_MAP_TEXTEFF, respectively. Check the old
        // directory too when *leaving* a map with its own text effects.
        World if load.changed != 0 || load.dirs & 1 != 0 => Invalidate,
        World | Invalidate if (load.old_dirs | load.dirs) & 2 != 0 => Textures,
        _ => Present,
    }
}

#[repr(i32)]
pub enum Reload {
    Skip,
    MeshSkin,
    Sprite,
    Alias,
    ResidentAlias,
}

// The restart's brush texture and player skin passes are renderer calls.
// Only the middle pass may re-enter the model loaders. Hunk-resident meshes
// are never reparsed, and unseen streamed MDLs have no GL names to replace.
#[no_mangle]
pub extern "C" fn HW_ModelReload(
    alias: i32, sprite: i32, hunk: i32, present: i32,
    unreferenced: i32, pending: i32, stream: i32,
) -> Reload {
    if alias != 0 && hunk != 0 && present != 0 {
        Reload::MeshSkin
    } else if unreferenced != 0 {
        Reload::Skip
    } else if sprite != 0 {
        Reload::Sprite
    } else if alias == 0 || hunk != 0 || (pending != 0 && stream != 0) {
        Reload::Skip
    } else if present != 0 {
        Reload::ResidentAlias
    } else {
        Reload::Alias
    }
}

// The MD5 parser supplies animated bounds (equal corners if absent). Extend
// them by the rest pose, then pad once, as for native alias models.
fn mesh_bounds(vertices: impl Iterator<Item = [f32; 3]>, lo: &mut [f32; 3], hi: &mut [f32; 3]) -> bool {
    let anim_lo = *lo;
    let anim_hi = *hi;
    let have_anim = anim_lo != anim_hi;
    let mut empty = true;
    for point in vertices {
        if empty {
            *lo = point;
            *hi = point;
            empty = false;
        } else {
            for i in 0..3 {
                if point[i] < lo[i] { lo[i] = point[i]; }
                if point[i] > hi[i] { hi[i] = point[i]; }
            }
        }
    }
    if empty && !have_anim {
        *lo = [-16.0; 3];
        *hi = [16.0; 3];
        return false;
    }
    for i in 0..3 {
        if have_anim && anim_lo[i] < lo[i] { lo[i] = anim_lo[i]; }
        if have_anim && anim_hi[i] > hi[i] { hi[i] = anim_hi[i]; }
        lo[i] -= 10.0;
        hi[i] += 10.0;
    }
    true
}

// SAFETY: the mesh parser has produced count vertices of stride bytes,
// xyz first. Read just those three floats, not any struct padding.
#[no_mangle]
pub unsafe extern "C" fn HW_MD5Bounds(
    vertices: *const u8, count: i32, stride: usize, lo: &mut [f32; 3], hi: &mut [f32; 3],
) -> i32 {
    let count = if vertices.is_null() { 0 } else { count };
    let points = (0..count).map(|i| vertices.add(i as usize * stride).cast::<[f32; 3]>().read_unaligned());
    mesh_bounds(points, lo, hi) as i32
}

#[repr(C)]
pub struct Sprite {
    pos: usize,
    pixels: usize,
    kind: i32,
    width: i32,
    height: i32,
    count: i32,
    sync: i32,
    beam: f32,
    radius: i32,
    half_height: i32,
    slot: i32,
    frame_type: i32,
    group: i32,
    member: i32,
    number: i32,
    up: i32,
    down: i32,
    left: i32,
    right: i32,
}

#[repr(i32)]
pub enum SpriteStep {
    Header,
    Group,
    Frame,
    Done,
    BadVersion,
    BadCount,
    BadGroup,
    BadInterval,
    Truncated,
}

impl Sprite {
    fn next(&mut self, data: &[u8]) -> Option<i32> {
        let v = word(data, self.pos)?;
        self.pos += 4;
        Some(v)
    }

    fn read(&mut self, data: &[u8], intervals: Option<&mut [f32]>) -> Option<SpriteStep> {
        use SpriteStep::*;
        if self.pos == 0 {
            self.pos = 4;
            let version = self.next(data)?;
            if version != 1 {
                self.kind = version;
                return Some(BadVersion);
            }
            self.kind = self.next(data)?;
            self.pos += 4; // unused boundingradius
            self.width = self.next(data)?;
            self.height = self.next(data)?;
            self.count = self.next(data)?;
            if !(1..=32767).contains(&self.count) { return Some(BadCount); }
            self.beam = f32::from_bits(self.next(data)? as u32);
            self.sync = self.next(data)?;
            // msprite_t stores shorts; the half extents are integer divisions.
            self.radius = i32::from(self.width as i16) / 2;
            self.half_height = i32::from(self.height as i16) / 2;
            self.slot = -1;
            return Some(Header);
        }
        if let Some(times) = intervals {
            for t in times {
                *t = f32::from_bits(self.next(data)? as u32);
                if *t <= 0.0 { return Some(BadInterval); }
            }
        } else if self.group != 0 && self.member + 1 < self.group {
            self.member += 1;
        } else {
            self.slot += 1;
            if self.slot == self.count { return Some(Done); }
            self.frame_type = self.next(data)?;
            self.group = 0;
            if self.frame_type != 0 {
                self.group = self.next(data)?;
                self.member = 0;
                return Some(if (1..=32767).contains(&self.group) { Group } else { BadGroup });
            }
        }
        self.number = if self.group == 0 { self.slot } else { self.slot * 100 + self.member };
        self.left = self.next(data)?;
        self.up = self.next(data)?;
        self.width = self.next(data)?;
        self.height = self.next(data)?;
        self.down = self.up.wrapping_sub(self.height);
        self.right = self.left.wrapping_add(self.width);
        self.pixels = self.pos;
        let size = self.width.checked_mul(self.height)?;
        self.pos = self.pos.checked_add(usize::try_from(size).ok()?)?;
        (self.pos <= data.len()).then_some(Frame)
    }
}

// SAFETY: the file remains live throughout this synchronous loop. Only a
// Group result is resumed with a non-null, count-sized hunk allocation.
#[no_mangle]
pub unsafe extern "C" fn HW_LoadSprite(
    sprite: &mut Sprite, data: *const u8, len: usize, intervals: *mut f32,
) -> SpriteStep {
    let times = (!intervals.is_null()).then(|| slice::from_raw_parts_mut(intervals, sprite.group as usize));
    sprite.read(slice::from_raw_parts(data, len), times).unwrap_or(SpriteStep::Truncated)
}
