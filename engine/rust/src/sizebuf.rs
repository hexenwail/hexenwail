// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/sizebuf.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
//
// The sizebuf is deliberately still caller-owned.  C allocates the structure
// (often as a global) and Rust only mutates the fields and backing storage
// supplied through the existing ABI.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};
#[cfg(feature = "sizebuf")]
use core::ffi::{c_uint, c_void};

// This module is compiled whenever either the sizebuf or the msg_io feature is
// on, because msg_io needs SizeBufC.  Only the struct, its layout assertions
// and the accessors below are unconditional: the SZ_* entry points stay behind
// the sizebuf feature, so a harness that links msg_io against the C
// sizebuf.c keeps that as the single definition.  (The engine always builds
// both features.)  The consolidated crate lands in one codegen unit, so an
// accidental second definition would be a link error in every target, not a
// silently preferred one.
#[cfg(feature = "sizebuf")]
use crate::print_flags::PRINT_TERMONLY;

#[cfg(feature = "sizebuf")]
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::Hunk_AllocName;
#[cfg(feature = "sizebuf")]
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void;
}

#[cfg(feature = "sizebuf")]
extern "C" {
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn memcpy(dst: *mut c_void, src: *const c_void, n: usize) -> *mut c_void;
    fn strlen(s: *const c_char) -> usize;
}

#[cfg(feature = "sizebuf")]
#[forbid(unsafe_code)]
mod policy {
    use super::{c_char, c_int, SizeBufC};

    pub(super) fn hunk_size(length: c_int) -> c_int {
        length.max(256)
    }

    pub(super) fn clear(buf: &mut SizeBufC) {
        buf.cursize = 0;
        buf.overflowed = 0;
    }

    pub(super) enum Overflow {
        Forbidden,
        TooLarge,
        Restart,
    }

    // Return just the diagnostic arguments, never a borrow across CON_Printf.
    pub(super) fn overflow(
        buf: &SizeBufC,
        length: c_int,
    ) -> Option<(Overflow, *const c_char, c_int, c_int)> {
        if buf.cursize.wrapping_add(length) <= buf.maxsize {
            return None;
        }
        let kind = if buf.allowoverflow == 0 {
            Overflow::Forbidden
        } else if length > buf.maxsize {
            Overflow::TooLarge
        } else {
            Overflow::Restart
        };
        let name = if buf.name.is_null() {
            c"unnamed buffer".as_ptr()
        } else {
            buf.name
        };
        Some((kind, name, buf.cursize, buf.maxsize))
    }

    pub(super) fn reserve(buf: &mut SizeBufC, length: c_int, restart: bool) -> *mut u8 {
        if restart {
            clear(buf);
            buf.overflowed = 1;
        }
        let data = buf.data.wrapping_offset(buf.cursize as isize);
        buf.cursize = buf.cursize.wrapping_add(length);
        data
    }
}

/// `sizebuf_t` from engine/h2shared/sizebuf.h.
///
/// qboolean is a four-byte C int in this engine; Rust's `bool` is not ABI
/// compatible and must not be used for either flag.
#[repr(C)]
pub struct SizeBufC {
    pub allowoverflow: c_int,
    pub overflowed: c_int,
    pub data: *mut u8,
    pub maxsize: c_int,
    pub cursize: c_int,
    pub name: *const c_char,
}

const PTR_SIZE: usize = core::mem::size_of::<*mut u8>();
const PTR_ALIGN: usize = core::mem::align_of::<*mut u8>();

const fn align_up(x: usize, align: usize) -> usize {
    (x + align - 1) & !(align - 1)
}

// The offsets are derived the way a C compiler lays the struct out, so they
// hold on every target the engine builds for: LP64 Linux, LLP64 MinGW and
// the ILP32 wasm32-unknown-emscripten client.  The two leading ints take 8
// bytes whatever the pointer width, so `data` sits at align_up(8, PTR_ALIGN)
// -- 8 on both, never "PTR_ALIGN", which is only the same number on 64-bit.
const DATA_OFFSET: usize = align_up(8, PTR_ALIGN);
const NAME_OFFSET: usize = align_up(DATA_OFFSET + PTR_SIZE + 8, PTR_ALIGN);

const _: () = {
    assert!(core::mem::offset_of!(SizeBufC, allowoverflow) == 0);
    assert!(core::mem::offset_of!(SizeBufC, overflowed) == 4);
    assert!(core::mem::offset_of!(SizeBufC, data) == DATA_OFFSET);
    assert!(core::mem::offset_of!(SizeBufC, maxsize) == DATA_OFFSET + PTR_SIZE);
    assert!(core::mem::offset_of!(SizeBufC, cursize) == DATA_OFFSET + PTR_SIZE + 4);
    assert!(core::mem::offset_of!(SizeBufC, name) == NAME_OFFSET);
    assert!(core::mem::size_of::<SizeBufC>() == align_up(NAME_OFFSET + PTR_SIZE, PTR_ALIGN));
};

// The replay checks the complete ABI against the C layout records.
#[no_mangle]
pub extern "C" fn SizeBufC_sizeof() -> usize {
    core::mem::size_of::<SizeBufC>()
}

#[no_mangle]
pub extern "C" fn SizeBufC_alignof() -> usize {
    core::mem::align_of::<SizeBufC>()
}

#[no_mangle]
pub extern "C" fn SizeBufC_offsetof_allowoverflow() -> usize {
    core::mem::offset_of!(SizeBufC, allowoverflow)
}

#[no_mangle]
pub extern "C" fn SizeBufC_offsetof_overflowed() -> usize {
    core::mem::offset_of!(SizeBufC, overflowed)
}

#[no_mangle]
pub extern "C" fn SizeBufC_offsetof_data() -> usize {
    core::mem::offset_of!(SizeBufC, data)
}

#[no_mangle]
pub extern "C" fn SizeBufC_offsetof_maxsize() -> usize {
    core::mem::offset_of!(SizeBufC, maxsize)
}

#[no_mangle]
pub extern "C" fn SizeBufC_offsetof_cursize() -> usize {
    core::mem::offset_of!(SizeBufC, cursize)
}

#[no_mangle]
pub extern "C" fn SizeBufC_offsetof_name() -> usize {
    core::mem::offset_of!(SizeBufC, name)
}

/// `SZ_Init` -- preserve the caller-owned structure and allocation boundary.
///
/// # Safety
/// `buf` must be aligned and writable, including across any hunk allocation.
/// Supply disjoint storage for `length` bytes, or null on the engine thread
/// with the hunk allocator available. No previous contents are required.
#[cfg(feature = "sizebuf")]
#[no_mangle]
pub unsafe extern "C" fn SZ_Init(
    buf: *mut SizeBufC,
    data: *mut u8,
    mut length: c_int,
) {
    // SAFETY: the entire descriptor is writable, including its padding.
    // The allocator can observe the cleared state; retain no borrow over it.
    unsafe { buf.write_bytes(0, 1) };
    let data = if data.is_null() {
        length = policy::hunk_size(length);
        // SAFETY: the hunk is available and the label has static storage.
        unsafe { Hunk_AllocName(length, c"sizebuf".as_ptr()).cast::<u8>() }
    } else {
        data
    };
    // SAFETY: the caller keeps the descriptor live through allocation.
    unsafe {
        (*buf).data = data;
        (*buf).maxsize = length;
    }
}

/// `SZ_Clear` -- clear logical contents, not the backing bytes.
///
/// # Safety
/// `buf` must be an initialized, aligned, exclusively accessible descriptor.
#[cfg(feature = "sizebuf")]
#[no_mangle]
pub unsafe extern "C" fn SZ_Clear(buf: *mut SizeBufC) {
    // SAFETY: the descriptor is exclusively accessible; no data bytes are read.
    policy::clear(unsafe { &mut *buf });
}

/// `SZ_GetSpace` -- return an interior pointer into the caller's buffer.
///
/// # Safety
/// On the engine thread, provide a live initialized descriptor with a cursor
/// within its writable backing store. `length` must be nonnegative and the
/// cursor sum representable as a C int. A non-null name must be a C string.
/// Grant exclusive descriptor access outside diagnostics; any returning
/// callback must leave a valid buffer with room for the restart.
#[cfg(feature = "sizebuf")]
#[no_mangle]
pub unsafe extern "C" fn SZ_GetSpace(buf: *mut SizeBufC, length: c_int) -> *mut c_void {
    use policy::Overflow;

    // SAFETY: the descriptor is readable until this inspection finishes.
    let overflow = policy::overflow(unsafe { &*buf }, length);
    let restart = overflow.is_some();
    if let Some((kind, name, used, capacity)) = overflow {
        // SAFETY: name is terminated; the remaining varargs are C ints in
        // format order. No descriptor or storage borrow spans a callback.
        unsafe {
            match kind {
                Overflow::Forbidden => Sys_Error(
                    c"SZ_GetSpace: overflow without allowoverflow set\n%s: currently %d of %d, requested %d"
                        .as_ptr(),
                    name, used, capacity, length,
                ),
                Overflow::TooLarge => Sys_Error(
                    c"SZ_GetSpace: %i is > full buffer size (%s, %d)".as_ptr(),
                    length, name, capacity,
                ),
                Overflow::Restart => CON_Printf(
                    PRINT_TERMONLY,
                    c"SZ_GetSpace: overflow\n%s: currently %d of %d, requested %d\n".as_ptr(),
                    name, used, capacity, length,
                ),
            }
        }
    }
    // SAFETY: exclusive descriptor access resumes after any diagnostic.
    policy::reserve(unsafe { &mut *buf }, length, restart).cast()
}

/// `SZ_Write` -- copy bytes into the space returned by SZ_GetSpace.
///
/// # Safety
/// Uphold `SZ_GetSpace`'s contract. `data` supplies `length` readable bytes
/// disjoint from the destination, still live after any overflow diagnostic.
#[cfg(feature = "sizebuf")]
#[no_mangle]
pub unsafe extern "C" fn SZ_Write(
    buf: *mut SizeBufC,
    data: *const c_void,
    length: c_int,
) {
    // SAFETY: the caller supplies a valid descriptor and reservation size.
    let dst = unsafe { SZ_GetSpace(buf, length) };
    if length != 0 {
        // SAFETY: the reservation and disjoint input cover the same byte count.
        unsafe { memcpy(dst, data, length as usize) };
    }
}

/// `SZ_Print` -- append a C string, replacing an existing trailing NUL.
///
/// # Safety
/// Uphold `SZ_GetSpace`'s contract for the appended bytes. The last used
/// byte, if any, must be initialized. `data` must be a disjoint, stable C
/// string whose size including the terminator fits a C int.
#[cfg(feature = "sizebuf")]
#[no_mangle]
pub unsafe extern "C" fn SZ_Print(buf: *mut SizeBufC, data: *const c_char) {
    // SAFETY: data is terminated and the descriptor's cursor is in bounds.
    let len = (unsafe { strlen(data) } as c_int).wrapping_add(1);
    let (base, used) = unsafe { ((*buf).data, (*buf).cursize) };
    // SAFETY: a nonempty buffer has an initialized final byte.
    let replace = used != 0 && unsafe { *base.add(used as usize - 1) == 0 };
    if !replace {
        // SAFETY: the whole string including NUL is a valid SZ_Write input.
        unsafe { SZ_Write(buf, data.cast(), len) };
        return;
    }
    // SAFETY: reuse the last NUL, so the reservation excludes one byte.
    let dst = unsafe { SZ_GetSpace(buf, len - 1) }.cast::<u8>();
    // SAFETY: reload the live base after the potentially reentrant diagnostic.
    if dst == unsafe { (*buf).data } {
        // A restart discarded the old terminator. C backs up before the
        // buffer here. Keep its in-buffer bytes, warning and cursor only.
        // SAFETY: the suffix and reservation both cover len - 1 bytes.
        unsafe { memcpy(dst.cast(), data.add(1).cast(), (len - 1) as usize) };
    } else {
        // SAFETY: the old NUL and new reservation form one writable span.
        unsafe { memcpy(dst.sub(1).cast(), data.cast(), len as usize) };
    }
}
