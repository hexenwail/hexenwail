// SPDX-License-Identifier: GPL-2.0-or-later
// Background saves from hexen2/host_async.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::host_save::{commit_save, Snapshot};
use core::ffi::{c_char, c_int, c_void, CStr};
use core::mem::MaybeUninit;
use core::ptr::{null, null_mut};
use core::sync::atomic::{AtomicBool, Ordering};

type Handle = *mut c_void;
extern "C" {
    fn SDL_CreateMutex() -> Handle;
    fn SDL_DestroyMutex(mutex: Handle);
    fn SDL_LockMutex(mutex: Handle);
    fn SDL_UnlockMutex(mutex: Handle);
    fn SDL_CreateCondition() -> Handle;
    fn SDL_DestroyCondition(cond: Handle);
    fn SDL_WaitCondition(cond: Handle, mutex: Handle);
    fn SDL_SignalCondition(cond: Handle);
    fn SDL_CreateThreadRuntime(
        entry: unsafe extern "C" fn(Handle) -> c_int,
        name: *const c_char,
        data: Handle,
        begin: *const c_void,
        end: *const c_void,
    ) -> Handle;
    fn SDL_WaitThread(thread: Handle, result: *mut c_int);
    fn SDL_GetCurrentThreadID() -> u64;
    fn SDL_GetError() -> *const c_char;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
}

// Only the main thread starts, submits, waits and joins. The mutex protects
// the two wakeup predicates. BUSY also serves the autosave poll without a lock.
static mut MUTEX: Handle = null_mut();
static mut READY: Handle = null_mut();
static mut FINISHED: Handle = null_mut();
static mut THREAD: Handle = null_mut();
static mut MAIN: u64 = 0;
static mut STOP: bool = false;
static BUSY: AtomicBool = AtomicBool::new(false);
static mut PENDING: MaybeUninit<Snapshot> = MaybeUninit::uninit();

// Only one job can be outstanding. A failed copy stops at its first file, so
// the worker needs one diagnostic slot, not a blocking main-thread queue.
static mut DETAIL: [c_char; 4096] = [0; 4096];
static FAILED: AtomicBool = AtomicBool::new(false);

pub(crate) unsafe fn report(fmt: &CStr, from: *const c_char, to: *const c_char) {
    if SDL_GetCurrentThreadID() == MAIN {
        CON_Printf(0, fmt.as_ptr(), from, to);
    } else {
        q_snprintf((&raw mut DETAIL).cast(), 4096, fmt.as_ptr(), from, to);
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_DrainSaveError() {
    if FAILED.swap(false, Ordering::Acquire) {
        if DETAIL[0] != 0 {
            CON_Printf(0, c"%s".as_ptr(), (&raw const DETAIL).cast::<c_char>());
            DETAIL[0] = 0;
        }
        CON_Printf(0, c"Warning: background save failed.\n".as_ptr());
    }
}

unsafe extern "C" fn worker(_: Handle) -> c_int {
    SDL_LockMutex(MUTEX);
    loop {
        while !BUSY.load(Ordering::Relaxed) && !STOP {
            SDL_WaitCondition(READY, MUTEX);
        }
        if STOP {
            SDL_UnlockMutex(MUTEX);
            return 0;
        }
        SDL_UnlockMutex(MUTEX);
        // Submission cannot replace the snapshot until we clear BUSY.
        let result = commit_save((&raw const PENDING).cast());
        SDL_LockMutex(MUTEX);
        if result != 0 {
            FAILED.store(true, Ordering::Release);
        }
        BUSY.store(false, Ordering::Release);
        SDL_SignalCondition(FINISHED);
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_InitSave() {
    MAIN = SDL_GetCurrentThreadID();
    MUTEX = SDL_CreateMutex();
    READY = SDL_CreateCondition();
    FINISHED = SDL_CreateCondition();
    STOP = false;
    if MUTEX.is_null() || READY.is_null() || FINISHED.is_null() {
        Sys_Error(
            c"Host_InitSave: synchronization failed: %s".as_ptr(),
            SDL_GetError(),
        );
    }
    // Match SDL_CreateThread's macro: use the calling application's CRT.
    #[cfg(windows)]
    let (begin, end) = {
        extern "C" {
            fn _beginthreadex(
                security: Handle,
                stack: u32,
                start: unsafe extern "system" fn(Handle) -> u32,
                arg: Handle,
                flags: u32,
                id: *mut u32,
            ) -> usize;
            fn _endthreadex(status: u32);
        }
        (
            _beginthreadex as *const c_void,
            _endthreadex as *const c_void,
        )
    };
    #[cfg(not(windows))]
    let (begin, end) = (null(), null());
    THREAD = SDL_CreateThreadRuntime(worker, c"SaveThread".as_ptr(), null_mut(), begin, end);
    if THREAD.is_null() {
        Sys_Error(
            c"Host_InitSave: SDL_CreateThread failed: %s".as_ptr(),
            SDL_GetError(),
        );
    }
}

#[no_mangle]
pub extern "C" fn Host_IsSaving() -> c_int {
    BUSY.load(Ordering::Acquire) as c_int
}

#[no_mangle]
pub unsafe extern "C" fn Host_WaitForSaveThread() {
    if BUSY.load(Ordering::Acquire) {
        SDL_LockMutex(MUTEX);
        while BUSY.load(Ordering::Relaxed) {
            SDL_WaitCondition(FINISHED, MUTEX);
        }
        SDL_UnlockMutex(MUTEX);
    }
    Host_DrainSaveError();
}

#[no_mangle]
pub unsafe extern "C" fn Host_SubmitSave(data: *const Snapshot) {
    Host_WaitForSaveThread();
    SDL_LockMutex(MUTEX);
    (&raw mut PENDING)
        .cast::<Snapshot>()
        .copy_from_nonoverlapping(data, 1);
    BUSY.store(true, Ordering::Release);
    SDL_SignalCondition(READY);
    SDL_UnlockMutex(MUTEX);
}

#[no_mangle]
pub unsafe extern "C" fn Host_ShutdownSave() {
    if THREAD.is_null() {
        return;
    }
    Host_WaitForSaveThread();
    SDL_LockMutex(MUTEX);
    STOP = true;
    SDL_SignalCondition(READY);
    SDL_UnlockMutex(MUTEX);
    SDL_WaitThread(THREAD, null_mut());
    THREAD = null_mut();
    SDL_DestroyCondition(READY);
    SDL_DestroyCondition(FINISHED);
    SDL_DestroyMutex(MUTEX);
}
