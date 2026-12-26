// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! VM string handles and dictionary lookups. Each call borrows only the current
//! image. A bad name is reported to C, never via a nonlocal exit from Rust.

use crate::pr_exec::Function;
use crate::pr_image::Definition;
use core::ffi::{c_char, c_void};
use core::ptr::{self, null, null_mut};

extern "C" {
    fn strcmp(a: *const c_char, b: *const c_char) -> i32;
    fn q_strcasecmp(a: *const c_char, b: *const c_char) -> i32;
}

#[repr(C)]
pub(crate) struct Strings {
    image: *const c_char,
    known: *mut *const c_char,
    size: i32,
    count: i32,
    failed: i32,
    bad: i32,
}

impl Strings {
    unsafe fn get(&self, id: i32) -> *const c_char {
        if id >= 0 && id < self.size {
            self.image.add(id as usize)
        } else if id < 0 && !id < self.count {
            // Engine slot i has handle -1-i, including the first slot (-1).
            *self.known.add(!id as usize)
        } else {
            null()
        }
    }

    unsafe fn name(&mut self, id: i32) -> Option<*const c_char> {
        let text = self.get(id);
        if text.is_null() {
            self.failed = 1;
            self.bad = id;
            None
        } else {
            Some(text)
        }
    }
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_StringAt(strings: &Strings, id: i32) -> *const c_char {
    strings.get(id)
}

// A zero capacity means no insertion. Otherwise C grows the pointer table
// if needed, and (for owned strings) allocates bytes in the current hunk.
#[repr(C)]
pub(crate) struct Slot {
    handle: i32,
    capacity: i32,
}

impl Slot {
    fn existing(handle: i32) -> Self {
        Self { handle, capacity: 0 }
    }

    fn insert(i: i32, capacity: i32) -> Self {
        Self {
            handle: !i,
            capacity: if i >= capacity { capacity + 256 } else { capacity },
        }
    }
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_EngineString(
    strings: &Strings,
    capacity: i32,
    text: *const c_char,
) -> Slot {
    if text.is_null() {
        return Slot::existing(0);
    }
    // Precache entries can point into the image. The final byte itself was
    // never an eligible start, even when it holds an empty string.
    let offset = (text as usize).wrapping_sub(strings.image as usize);
    if strings.size >= 2 && offset <= (strings.size - 2) as usize {
        return Slot::existing(offset as i32);
    }
    for i in 0..strings.count {
        if *strings.known.add(i as usize) == text {
            return Slot::existing(!i);
        }
    }
    Slot::insert(strings.count, capacity)
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_AllocString(strings: &Strings, capacity: i32, size: i32) -> Slot {
    if size == 0 {
        return Slot::existing(0);
    }
    for i in 0..strings.count {
        if (*strings.known.add(i as usize)).is_null() {
            return Slot::insert(i, capacity);
        }
    }
    Slot::insert(strings.count, capacity)
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_StoreString(
    known: *mut *const c_char,
    handle: i32,
    text: *const c_char,
    out: *mut *mut c_char,
) -> i32 {
    *known.add(!handle as usize) = text;
    if !out.is_null() {
        *out = text.cast_mut();
    }
    handle
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_DefAt(defs: *mut Definition, count: i32, i: i32) -> *mut Definition {
    if i >= 0 && i < count {
        defs.add(i as usize)
    } else {
        null_mut()
    }
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_DefAtOfs(defs: *mut Definition, count: i32, ofs: i32) -> *mut Definition {
    for i in 0..count {
        let def = defs.add(i as usize);
        if (*def).ofs == ofs {
            return def;
        }
    }
    null_mut()
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_FindDef(
    strings: &mut Strings,
    defs: *mut Definition,
    count: i32,
    name: *const c_char,
) -> *mut Definition {
    for i in 0..count {
        let def = defs.add(i as usize);
        let Some(text) = strings.name((*def).name) else { break };
        if strcmp(text, name) == 0 {
            return def;
        }
    }
    null_mut()
}

const MAX_FIELD_LEN: usize = 64;
const FIELD_CACHE_SIZE: usize = 64;
const FUNCTION_BUCKETS: usize = 1024;

// Only hash a bounded prefix: long names in a program can overlap. Always
// compare the full string before accepting a match.
unsafe fn hash(name: *const c_char) -> (usize, usize) {
    let mut h = 2166136261u32;
    let mut len = 0;
    while len < MAX_FIELD_LEN {
        let c = *name.add(len) as u8;
        if c == 0 {
            break;
        }
        h = (h ^ u32::from(c)).wrapping_mul(16777619);
        len += 1;
    }
    (h as usize, len)
}

#[repr(C)]
pub(crate) struct FieldCache {
    owner: *const Definition,
    def: *mut Definition,
    field: [c_char; MAX_FIELD_LEN],
}

impl FieldCache {
    unsafe fn matches(&self, defs: *const Definition, name: *const c_char) -> bool {
        self.owner == defs && strcmp(self.field.as_ptr(), name) == 0
    }
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_FindField(
    strings: &mut Strings,
    defs: *mut Definition,
    count: i32,
    name: *const c_char,
    vars: *mut u8,
    cache: *mut FieldCache,
    last: &mut *mut FieldCache,
    previous: &mut *mut FieldCache,
) -> *mut c_void {
    if !vars.is_null() && *name == 0 {
        return null_mut();
    }
    // The last two slots cover repeated alpha and alternating gravity/maxspeed
    // queries. Their owner matters when switching between server and CSQC.
    let def = if (**last).matches(defs, name) {
        (**last).def
    } else if (**previous).matches(defs, name) {
        (**previous).def
    } else {
        let (h, len) = hash(name);
        if len == MAX_FIELD_LEN {
            VM_FindDef(strings, defs, count, name)
        } else {
            let entry = cache.add(h % FIELD_CACHE_SIZE);
            *previous = *last;
            *last = entry;
            if !(*entry).matches(defs, name) {
                let found = VM_FindDef(strings, defs, count, name);
                if strings.failed != 0 {
                    return null_mut();
                }
                // Cache misses too. The parser reuses its input buffer.
                (*entry).owner = defs;
                (*entry).def = found;
                ptr::copy_nonoverlapping(name, (*entry).field.as_mut_ptr(), len + 1);
            }
            (*entry).def
        }
    };
    if vars.is_null() || def.is_null() {
        def.cast()
    } else {
        vars.wrapping_offset((*def).ofs as isize * 4).cast()
    }
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_IndexFunctions(
    strings: &Strings,
    functions: *const Function,
    count: i32,
    heads: &mut [i32; FUNCTION_BUCKETS],
    next: *mut i32,
) -> i32 {
    heads.fill(-1);
    // Reverse insertion gives the first definition priority (H2 before
    // appended Quake). Mutable engine strings preclude indexing this image.
    for i in (0..count).rev() {
        let id = (*functions.add(i as usize)).name;
        if id < 0 || id >= strings.size {
            return 0;
        }
        let bucket = hash(strings.image.add(id as usize)).0 % FUNCTION_BUCKETS;
        *next.add(i as usize) = heads[bucket];
        heads[bucket] = i;
    }
    1
}

#[no_mangle]
pub(crate) unsafe extern "C" fn VM_FindFunction(
    strings: &mut Strings,
    functions: *mut Function,
    count: i32,
    name: *const c_char,
    heads: *const i32,
    next: *const i32,
    insensitive: i32,
) -> *mut Function {
    if !heads.is_null() {
        let mut i = *heads.add(hash(name).0 % FUNCTION_BUCKETS);
        while i >= 0 {
            let function = functions.add(i as usize);
            if strcmp(strings.image.add((*function).name as usize), name) == 0 {
                return function;
            }
            i = *next.add(i as usize);
        }
    } else {
        for i in 0..count {
            let function = functions.add(i as usize);
            let Some(text) = strings.name((*function).name) else { break };
            let cmp = if insensitive != 0 { q_strcasecmp } else { strcmp };
            if cmp(text, name) == 0 {
                return function;
            }
        }
    }
    null_mut()
}
