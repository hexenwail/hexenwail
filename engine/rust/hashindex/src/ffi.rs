// SPDX-License-Identifier: GPL-3.0-or-later
//
// The `extern "C"` boundary: five functions that replace hashindex.c.
//
// Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.
// Copyright (C) 2026 Hexenwail contributors.
//
// # Why the exported names are not prefixed
//
// 61 call sites across seven files call these functions directly, and
// `engine/h2shared/hashindex.h` is not modified by this port.  The exported
// names must therefore be byte-identical to the C originals.  What keeps the
// link free of duplicate symbols is that no engine target compiles
// `hashindex.c` (see engine/CMakeLists.txt) -- not a name prefix.
//
// # Why only five functions are here
//
// `Hash_First`, `Hash_Next`, `Hash_GenerateKeyString` and
// `Hash_GenerateKeyInt` are `static inline` in the header (hashindex.h:47,59,70,90).
// They have no symbol, so they cannot cross an FFI boundary at all: each C
// caller already has its own copy compiled in.  They stay in C.  This crate
// only has to keep the struct layout identical, which `#[repr(C)]` gives us.
//
// # Why the struct is not owned by Rust
//
// Models, textures, sound effects and mounted archives embed hashindex_t
// by value. Both C and Rust callers own that storage, either static or in
// a larger zone allocation; the hash operations only borrow it.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void};

// --- C surface, declared rather than depended on ----------------------------
//
// Declaring these by hand instead of depending on the `libc` crate keeps the
// build hermetic: cargo never contacts crates.io, which would fail in a
// network-less nix sandbox.
extern "C" {
    pub fn malloc(size: usize) -> *mut c_void;
    pub fn free(p: *mut c_void);
    pub fn memset(dst: *mut c_void, c: c_int, n: usize) -> *mut c_void;
    pub fn abort() -> !;

    /// `engine/h2shared/sys.h:98`:
    /// `FUNC_NORETURN void Sys_Error (const char *error, ...) FUNC_PRINTF(1,2);`
    ///
    /// This is the C original's only failure path, and it never returns.  There
    /// is no error channel in the public API to translate into a `Result`.
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

/// `#define NULL_INDEX (-1)` -- hashindex.c:24
const NULL_INDEX: c_int = -1;

/// `typedef struct hashindex_s` -- hashindex.h:27-32, field for field.
///
/// Field order, names and types must match exactly.  The compile-time
/// assertions below pin the resulting offsets.
#[repr(C)]
pub struct HashIndexC {
    pub hash_size: c_int,
    pub hash: *mut c_int,
    pub index_chain: *mut c_int,
    pub hash_mask: c_int,
}

const PTR_SIZE: usize = core::mem::size_of::<*mut c_int>();
const PTR_ALIGN: usize = core::mem::align_of::<*mut c_int>();

const fn align_up(x: usize, a: usize) -> usize {
    (x + a - 1) & !(a - 1)
}

// Compile-time layout pin.  The expected offsets are written symbolically in
// terms of pointer size/alignment so the same assertion holds on ILP32 and
// LP64 -- a hardcoded 8 would silently be wrong on a 32-bit target.
//
// Two fields follow `hash_size` (a 4-byte int), so the first pointer lands on
// the next pointer-aligned boundary.  Reordering or retyping a field, or
// swapping the two pointers, breaks this at build time rather than corrupting
// memory in one of the eight by-value sites at run time.
const _: () = {
    assert!(core::mem::offset_of!(HashIndexC, hash_size) == 0);
    assert!(core::mem::offset_of!(HashIndexC, hash) == PTR_ALIGN);
    assert!(core::mem::offset_of!(HashIndexC, index_chain) == PTR_ALIGN + PTR_SIZE);
    assert!(core::mem::offset_of!(HashIndexC, hash_mask) == PTR_ALIGN + 2 * PTR_SIZE);
    assert!(
        core::mem::size_of::<HashIndexC>() == align_up(PTR_ALIGN + 2 * PTR_SIZE + 4, PTR_ALIGN)
    );
};

// --- ABI cross-check surface ------------------------------------------------
//
// Exported so C can assert that its own `offsetof(hashindex_t, ...)` agrees
// with what Rust computed.  A constant cannot be read from C as a compile-time
// value, so these are accessors.  The frozen `layout` fixture record
// (tests/fixtures/hashindex.txt) pins the same numbers, and the replay
// (tests/replay.rs) checks them before any behavioural record.

#[no_mangle]
pub extern "C" fn HashIndexC_sizeof() -> usize {
    core::mem::size_of::<HashIndexC>()
}

#[no_mangle]
pub extern "C" fn HashIndexC_offsetof_hash_size() -> usize {
    core::mem::offset_of!(HashIndexC, hash_size)
}

#[no_mangle]
pub extern "C" fn HashIndexC_offsetof_hash() -> usize {
    core::mem::offset_of!(HashIndexC, hash)
}

#[no_mangle]
pub extern "C" fn HashIndexC_offsetof_index_chain() -> usize {
    core::mem::offset_of!(HashIndexC, index_chain)
}

#[no_mangle]
pub extern "C" fn HashIndexC_offsetof_hash_mask() -> usize {
    core::mem::offset_of!(HashIndexC, hash_mask)
}

/// `Hash_IsPowerOfTwo` -- hashindex.c:31-34.
#[forbid(unsafe_code)]
#[inline]
fn is_power_of_two(x: c_int) -> bool {
    x > 0 && (x & (x - 1)) == 0
}

/// # Safety
/// Call on the engine thread with the fatal error handler installed.
unsafe fn out_of_memory(hash_size: c_int) -> ! {
    let fmt = c"Hash_Allocate: out of memory for %d entries";
    // SAFETY: the static format has exactly one int argument.
    unsafe { Sys_Error(fmt.as_ptr(), hash_size) }
}

/// `Hash_Allocate` -- hashindex.c:42-68.
///
/// `hashSize` must be a power of two.  Allocates with `malloc`, not `Z_Malloc`
/// (see the long note in the C original, uhexen2-mm4l): the zone is a small
/// fixed pool and `Z_Malloc` aborts rather than returning NULL, while two call
/// sites size this table from an archive's entry count.
///
/// # Safety
/// `hi` must be exclusively writable, aligned storage with an initialized
/// `hash` pointer (null for a fresh table). Call on the engine thread with
/// `Sys_Error` available. The caller owns both allocations until `Hash_Free`.
#[no_mangle]
pub unsafe extern "C" fn Hash_Allocate(hi: *mut HashIndexC, hash_size: c_int) {
    // Power-of-two is checked *before* the already-initialised check, in the
    // same order as the C original, so the two error paths agree.
    if !is_power_of_two(hash_size) {
        // SAFETY: this static format consumes one C int.
        unsafe {
            Sys_Error(
                c"Hash_Allocate: has size %d is not power of two".as_ptr(),
                hash_size,
            )
        }
    }

    // SAFETY: only this field must be initialized before allocation.
    let hash = unsafe { (*hi).hash };
    if !hash.is_null() {
        // SAFETY: the literal is terminated and has no conversion specifiers.
        unsafe { Sys_Error(c"Hash_Allocate: hash is already initialized".as_ptr()) }
    }

    // Each array must fit a single addressable allocation, including on ILP32.
    if hash_size as usize > isize::MAX as usize / core::mem::size_of::<c_int>() {
        // SAFETY: the caller provides the engine error handler.
        unsafe { out_of_memory(hash_size) }
    }
    let bytes = hash_size as usize * core::mem::size_of::<c_int>();
    // SAFETY: hi is writable, malloc accepts the checked byte count, and
    // neither pointer is dereferenced until both have been checked. Publish
    // each field in C order, including on the non-returning failure path.
    let (hash, index_chain) = unsafe {
        (*hi).hash_size = hash_size;
        (*hi).hash = malloc(bytes).cast::<c_int>();
        (*hi).index_chain = malloc(bytes).cast::<c_int>();
        ((*hi).hash, (*hi).index_chain)
    };
    if hash.is_null() || index_chain.is_null() {
        // SAFETY: the caller provides the engine error handler.
        unsafe { out_of_memory(hash_size) }
    }

    // SAFETY: each successful malloc supplies the requested writable range.
    // All-bits-one is -1 for c_int on the engine's targets.
    unsafe {
        memset(hash.cast::<c_void>(), -1, bytes);
        memset(index_chain.cast::<c_void>(), -1, bytes);
        (*hi).hash_mask = hash_size - 1;
    }
}

/// `Hash_Free` -- hashindex.c:75-87.
///
/// Note what it does *not* do: `hash_size` and `hash_mask` are left untouched,
/// and only the two pointers are nulled.  The frozen fixtures
/// (tests/replay.rs) record that, so it is preserved rather than "tidied up".
///
/// # Safety
/// `hi` must be an exclusive, aligned header with both pointers initialized.
/// Each non-null pointer must own a distinct live malloc allocation with no
/// outstanding users.
#[no_mangle]
pub unsafe extern "C" fn Hash_Free(hi: *mut HashIndexC) {
    // SAFETY: both fields are initialized, even on a previously freed table.
    let (hash, chain) = unsafe { ((*hi).hash, (*hi).index_chain) };
    if !hash.is_null() {
        // SAFETY: ownership permits freeing the allocation and clearing its slot.
        unsafe {
            free(hash.cast());
            (*hi).hash = core::ptr::null_mut();
        }
    }
    if !chain.is_null() {
        // SAFETY: the chain allocation is distinct from the freed bucket array.
        unsafe {
            free(chain.cast());
            (*hi).index_chain = core::ptr::null_mut();
        }
    }
}

impl HashIndexC {
    /// # Safety
    /// The header must own the disjoint, initialized arrays from Hash_Allocate
    /// exclusively for the borrow. `bucket` must be masked to the table size.
    unsafe fn bucket(&mut self, bucket: usize) -> (&mut c_int, &mut [c_int]) {
        let size = self.hash_size as usize;
        // SAFETY: bucket is in bounds and disjoint from the chain array.
        let head = unsafe { &mut *self.hash.add(bucket) };
        // SAFETY: the chain contains exactly size initialized, exclusive ints.
        let chain = unsafe { core::slice::from_raw_parts_mut(self.index_chain, size) };
        (head, chain)
    }
}

#[forbid(unsafe_code)]
fn add(head: &mut c_int, chain: &mut [c_int], index: c_int) -> bool {
    if index < 0 || index as usize >= chain.len() {
        return false;
    }
    chain[index as usize] = *head;
    *head = index;
    true
}

/// `Hash_Add` -- hashindex.c:95-108.
///
/// # Safety
/// `hi` must be an exclusive, aligned header, either zeroed, freed, or still
/// owning the initialized arrays and mask from `Hash_Allocate`. Call on the
/// engine thread with `Sys_Error` available.
#[no_mangle]
pub unsafe extern "C" fn Hash_Add(hi: *mut HashIndexC, key: c_int, index: c_int) {
    // SAFETY: the header is initialized and exclusively accessible.
    let table = unsafe { &mut *hi };
    if table.hash.is_null() {
        // SAFETY: no format arguments and no further access to table.
        unsafe { Sys_Error(c"Hash_Add: hash not initialized".as_ptr()) }
    }

    let h = (key & table.hash_mask) as usize;
    // SAFETY: the allocated table's size-minus-one mask bounds the bucket.
    let (head, chain) = unsafe { table.bucket(h) };
    if !add(head, chain, index) {
        // SAFETY: both array borrows have ended; the format expects one int.
        unsafe { Sys_Error(c"Hash_Add: hash index out of range %d".as_ptr(), index) }
    }
}

#[forbid(unsafe_code)]
fn remove(head: &mut c_int, chain: &mut [c_int], index: c_int) {
    let Some(&next) = chain.get(index as usize) else { return };
    if *head == index {
        *head = next;
    } else {
        let mut i = *head;
        // NULL_INDEX, cast to usize, is outside the chain.
        while let Some(link) = chain.get_mut(i as usize) {
            if *link == index {
                *link = next;
                break;
            }
            i = *link;
        }
    }
    // Clear even if the index was absent from this bucket.
    chain[index as usize] = NULL_INDEX;
}

/// `Hash_Remove` -- hashindex.c:115-137.
///
/// # Safety
/// The caller must meet `Hash_Add`'s header, ownership and engine-thread
/// requirements. A live table's links must form terminating chains.
#[no_mangle]
pub unsafe extern "C" fn Hash_Remove(hi: *mut HashIndexC, key: c_int, index: c_int) {
    // SAFETY: the header is initialized and exclusively accessible. C masks
    // the key before checking for an uninitialized table.
    let table = unsafe { &mut *hi };
    let k = (key & table.hash_mask) as usize;
    if table.hash.is_null() {
        // SAFETY: the literal has no conversions and the table borrow ends here.
        unsafe { Sys_Error(c"Hash_Remove: hash not initialized".as_ptr()) }
    }

    // SAFETY: the allocated table's size-minus-one mask bounds the bucket.
    let (head, chain) = unsafe { table.bucket(k) };
    remove(head, chain, index);
}

/// `Hash_Clear` -- hashindex.c:144-152.
///
/// Clears `hash[]` only.  `indexChain[]` is deliberately left alone -- the
/// original's comment says it is not needed, because nothing reaches the chain
/// except through `hash[]`.  Preserved as-is.
///
/// # Safety
/// `hi` must be an aligned, exclusive header with a null `hash` or the
/// writable bucket array and size supplied by `Hash_Allocate`.
#[no_mangle]
pub unsafe extern "C" fn Hash_Clear(hi: *mut HashIndexC) {
    // SAFETY: the hash field is initialized even after Hash_Free.
    let hash = unsafe { (*hi).hash };
    if hash.is_null() {
        return;
    }

    // SAFETY: a live table has its original size and exclusive bucket storage.
    let size = unsafe { (*hi).hash_size } as usize;
    let bytes = size * core::mem::size_of::<c_int>();
    // SAFETY: the write covers exactly the bucket allocation, not index_chain.
    unsafe { memset(hash.cast::<c_void>(), -1, bytes); }
}
