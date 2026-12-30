// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! VM string handles and dictionary lookups. Each call borrows only the current
//! image. A bad name is reported to C, never via a nonlocal exit from Rust.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::pr_exec::Function;
use crate::pr_image::Definition;
use core::ffi::{c_char, c_void};
use core::ptr::{self, null, null_mut};
use core::slice;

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

/// # Safety
/// The table has `count` initialized records readable for the chosen lifetime.
/// Before the first allocation a zero count can come with a null base.
unsafe fn rows<'a, T>(base: *const T, count: i32) -> &'a [T] {
    if count == 0 {
        return &[];
    }
    // SAFETY: only a populated, stable table reaches this conversion.
    unsafe { slice::from_raw_parts(base, count as usize) }
}

#[forbid(unsafe_code)]
impl Strings {
    fn get(&self, known: &[*const c_char], id: i32) -> *const c_char {
        if id >= 0 && id < self.size {
            self.image.wrapping_add(id as usize)
        } else if id < 0 && !id < self.count {
            // Engine slot i has handle -1-i, including the first slot (-1).
            known[!id as usize]
        } else {
            null()
        }
    }

    fn name(&mut self, known: &[*const c_char], id: i32) -> Option<*const c_char> {
        let text = self.get(known, id);
        if text.is_null() {
            self.failed = 1;
            self.bad = id;
            None
        } else {
            Some(text)
        }
    }
}

/// # Safety
/// The active table describes `size` image bytes and `count` readable known
/// slots, including any null holes. The returned pointer borrows host storage.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_StringAt(strings: &Strings, id: i32) -> *const c_char {
    // SAFETY: the current table is stable until this lookup returns.
    let known = unsafe { rows(strings.known, strings.count) };
    strings.get(known, id)
}

// A zero capacity means no insertion. Otherwise C grows the pointer table
// if needed, and (for owned strings) allocates bytes in the current hunk.
#[repr(C)]
pub(crate) struct Slot {
    handle: i32,
    capacity: i32,
}

#[forbid(unsafe_code)]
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

mod slots {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn image(strings: &Strings, text: *const c_char) -> Option<Slot> {
        if text.is_null() {
            return Some(Slot::existing(0));
        }
        // Precache entries can point into the image. The final byte itself
        // was never an eligible start, even when it holds an empty string.
        let offset = (text as usize).wrapping_sub(strings.image as usize);
        if strings.size >= 2 && offset <= (strings.size - 2) as usize {
            return Some(Slot::existing(offset as i32));
        }
        None
    }

    pub(super) fn allocate(known: &[*const c_char], capacity: i32, size: i32) -> Slot {
        if size == 0 {
            return Slot::existing(0);
        }
        for (i, entry) in known.iter().enumerate() {
            if entry.is_null() {
                return Slot::insert(i as i32, capacity);
            }
        }
        Slot::insert(known.len() as i32, capacity)
    }
}

/// # Safety
/// The table has `count` readable slots; capacity is their allocation limit
/// and can grow by 256. `text` is compared by address only.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_EngineString(
    strings: &Strings,
    capacity: i32,
    text: *const c_char,
) -> Slot {
    if let Some(slot) = slots::image(strings, text) {
        return slot;
    }
    // SAFETY: C cannot grow or replace the table until the plan is returned.
    let known = unsafe { rows(strings.known, strings.count) };
    if let Some(i) = known.iter().position(|&entry| entry == text) {
        return Slot::existing(!(i as i32));
    }
    Slot::insert(strings.count, capacity)
}

/// # Safety
/// The table and capacity obey VM_EngineString's contract.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_AllocString(strings: &Strings, capacity: i32, size: i32) -> Slot {
    // SAFETY: the host supplies the initialized prefix, including null holes.
    let known = unsafe { rows(strings.known, strings.count) };
    slots::allocate(known, capacity, size)
}

/// # Safety
/// `handle` is a pending negative slot returned above. The host has grown
/// `known` to cover it and keeps `text` alive. Non-null `out` is writable.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_StoreString(
    known: *mut *const c_char,
    handle: i32,
    text: *const c_char,
    out: *mut *mut c_char,
) -> i32 {
    // SAFETY: the complemented handle indexes the newly reserved slot.
    unsafe { known.add(!handle as usize).write(text) };
    if !out.is_null() {
        // SAFETY: the optional output points to a writable pointer slot.
        unsafe { out.write(text.cast_mut()) };
    }
    handle
}

/// # Safety
/// `defs` denotes `count` loaded definitions for the returned pointer.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_DefAt(defs: *mut Definition, count: i32, i: i32) -> *mut Definition {
    if i >= 0 && i < count {
        defs.wrapping_add(i as usize)
    } else {
        null_mut()
    }
}

/// # Safety
/// `defs` contains `count` initialized definitions in load order.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_DefAtOfs(defs: *mut Definition, count: i32, ofs: i32) -> *mut Definition {
    // SAFETY: this lookup only reads the declared definition table.
    let table = unsafe { rows(defs, count) };
    for (i, def) in table.iter().enumerate() {
        if def.ofs == ofs {
            return defs.wrapping_add(i);
        }
    }
    null_mut()
}

/// # Safety
/// `defs` contains `count` initialized definitions, `name` is terminated,
/// and the exclusive lookup descriptor points to the current stable image
/// and known slots. All non-null resolved names must be terminated.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_FindDef(
    strings: &mut Strings,
    defs: *mut Definition,
    count: i32,
    name: *const c_char,
) -> *mut Definition {
    // SAFETY: the host holds both immutable tables through the lookup.
    let table = unsafe { rows(defs, count) };
    let known = unsafe { rows(strings.known, strings.count) };
    for (i, def) in table.iter().enumerate() {
        let Some(text) = strings.name(known, def.name) else { break };
        // SAFETY: both the resolved name and the search key are terminated.
        if unsafe { strcmp(text, name) } == 0 {
            return defs.wrapping_add(i);
        }
    }
    null_mut()
}

const MAX_FIELD_LEN: usize = 64;
const FIELD_CACHE_SIZE: usize = 64;
const FUNCTION_BUCKETS: usize = 1024;

/// Only hash a bounded prefix: long names in a program can overlap. Always
/// compare the full string before accepting a match.
///
/// # Safety
/// `name` is readable through its terminator or MAX_FIELD_LEN bytes.
unsafe fn hash(name: *const c_char) -> (usize, usize) {
    let mut h = 2166136261u32;
    let mut len = 0;
    while len < MAX_FIELD_LEN {
        // SAFETY: the loop stops at the first NUL or the prefix limit.
        let c = unsafe { *name.add(len) } as u8;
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
    /// # Safety
    /// `name` and the initialized cache entry contain terminated strings.
    unsafe fn matches(&self, defs: *const Definition, name: *const c_char) -> bool {
        // SAFETY: only a matching owner's cached name is compared. Cache
        // writes include the terminator and empty entries start zeroed.
        self.owner == defs && unsafe { strcmp(self.field.as_ptr(), name) } == 0
    }
}

/// # Safety
/// VM_FindDef's inputs are valid. The host exclusively lends its initialized
/// 64-entry cache, separate from `name`, and two distinct cursor slots into
/// it (which may select the same entry). Cached definitions stay live for
/// their owner. Non-null `vars` is the corresponding edict's field base.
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
    // SAFETY: the search key includes at least its terminating byte.
    if !vars.is_null() && unsafe { *name } == 0 {
        return null_mut();
    }
    // The last two slots cover repeated alpha and alternating gravity/maxspeed
    // queries. Their owner matters when switching between server and CSQC.
    // SAFETY: both cursors select initialized slots. Use shared access even
    // when they coincide; neither borrow is used while updating the cache.
    let recent = unsafe { &**last };
    let prior = unsafe { &**previous };
    let def = if unsafe { recent.matches(defs, name) } {
        recent.def
    } else if unsafe { prior.matches(defs, name) } {
        prior.def
    } else {
        // SAFETY: name is terminated and stable for the lookup.
        let (h, len) = unsafe { hash(name) };
        if len == MAX_FIELD_LEN {
            // SAFETY: the same validated lookup inputs apply on a cache miss.
            unsafe { VM_FindDef(strings, defs, count, name) }
        } else {
            let entry = cache.wrapping_add(h % FIELD_CACHE_SIZE);
            *previous = *last;
            *last = entry;
            // SAFETY: modulo selects one exclusive initialized cache entry.
            let entry = unsafe { &mut *entry };
            // SAFETY: the stable search key is separate from this cache.
            if !unsafe { entry.matches(defs, name) } {
                // SAFETY: the cache and lookup tables are distinct.
                let found = unsafe { VM_FindDef(strings, defs, count, name) };
                if strings.failed != 0 {
                    return null_mut();
                }
                // Cache misses too. The parser reuses its input buffer.
                entry.owner = defs;
                entry.def = found;
                // SAFETY: len < MAX_FIELD_LEN and includes space for NUL;
                // the key and cache storage do not overlap.
                unsafe { ptr::copy_nonoverlapping(name, entry.field.as_mut_ptr(), len + 1) };
            }
            entry.def
        }
    };
    if vars.is_null() || def.is_null() {
        def.cast()
    } else {
        // SAFETY: a non-null result belongs to the still-live owner table.
        let ofs = unsafe { (*def).ofs };
        vars.wrapping_offset(ofs as isize * 4).cast()
    }
}

/// # Safety
/// `functions` has `count` initialized entries. Valid image names are
/// terminated. `heads` and `next` are separate writable bucket and link
/// arrays, with one link per function. Use the index only on success.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_IndexFunctions(
    strings: &Strings,
    functions: *const Function,
    count: i32,
    heads: &mut [i32; FUNCTION_BUCKETS],
    next: *mut i32,
) -> i32 {
    heads.fill(-1);
    // SAFETY: the loaded function table stays fixed throughout indexing.
    let functions = unsafe { rows(functions, count) };
    // Reverse insertion gives the first definition priority (H2 before
    // appended Quake). Mutable engine strings preclude indexing this image.
    for i in (0..count).rev() {
        let id = functions[i as usize].name;
        if id < 0 || id >= strings.size {
            return 0;
        }
        // SAFETY: this is a checked image offset into a terminated name.
        let bucket = unsafe { hash(strings.image.add(id as usize)) }.0 % FUNCTION_BUCKETS;
        // SAFETY: i is a function index, so has a dedicated output link.
        unsafe { next.add(i as usize).write(heads[bucket]) };
        heads[bucket] = i;
    }
    1
}

/// # Safety
/// The active descriptor and terminated key obey VM_FindDef's contract,
/// with `count` initialized functions. Non-null `heads` and `next` are the
/// unchanged successful VM_IndexFunctions outputs for this exact image.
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
    // SAFETY: the loaded function table is stable during the lookup.
    let table = unsafe { rows(functions, count) };
    if !heads.is_null() {
        // SAFETY: this is a complete index for the current image. The hash
        // reads a bounded prefix and the bucket number is reduced modulo 1024.
        let heads = unsafe { &*heads.cast::<[i32; FUNCTION_BUCKETS]>() };
        let next = unsafe { rows(next, count) };
        let mut i = heads[unsafe { hash(name) }.0 % FUNCTION_BUCKETS];
        while i >= 0 {
            let id = table[i as usize].name;
            // SAFETY: indexing succeeded only for terminated image names.
            if unsafe { strcmp(strings.image.add(id as usize), name) } == 0 {
                return functions.wrapping_add(i as usize);
            }
            i = next[i as usize];
        }
    } else {
        // SAFETY: the host supplies the current, stable known slot table.
        let known = unsafe { rows(strings.known, strings.count) };
        for (i, function) in table.iter().enumerate() {
            let Some(text) = strings.name(known, function.name) else { break };
            let cmp = if insensitive != 0 { q_strcasecmp } else { strcmp };
            // SAFETY: both comparators only read the two terminated names.
            if unsafe { cmp(text, name) } == 0 {
                return functions.wrapping_add(i);
            }
        }
    }
    null_mut()
}
